#include "app/application_internal.hpp"
#include "platform/observability.hpp"

namespace hub {

using namespace app_detail;

namespace {

constexpr std::size_t kMaxAttachmentSize = 100 * 1024 * 1024;         // Legacy single-POST ceiling
constexpr std::int64_t kMaxChunkedAttachmentSize = 512LL * 1024 * 1024; // Resumable chunked ceiling (512 MiB)
constexpr std::int64_t kDefaultChunkSize = 4LL * 1024 * 1024;           // 4 MiB per chunk
constexpr std::int64_t kUploadSessionLifetimeMs = 24LL * 60 * 60 * 1000;

bool IsUploadOwner(const Principal& actor, const attachment::UploadSession& upload) {
    if (actor.human) return upload.creator_kind == "user" && upload.creator_id == actor.human->id;
    return upload.creator_kind == "service_account" &&
           upload.creator_id == actor.agent->service_account_id;
}

bool IsValidUtf8(std::string_view input) {
    for (std::size_t offset = 0; offset < input.size();) {
        const auto first = static_cast<unsigned char>(input[offset++]);
        if (first < 0x80) continue;
        const int remaining = first >= 0xC2 && first <= 0xDF ? 1 :
                              first >= 0xE0 && first <= 0xEF ? 2 :
                              first >= 0xF0 && first <= 0xF4 ? 3 : -1;
        if (remaining < 0 || input.size() - offset < static_cast<std::size_t>(remaining)) return false;
        std::uint32_t point = first & ((1U << (6 - remaining)) - 1);
        for (int index = 0; index < remaining; ++index) {
            const auto next = static_cast<unsigned char>(input[offset++]);
            if ((next & 0xC0) != 0x80) return false;
            point = (point << 6) | (next & 0x3F);
        }
        const std::uint32_t minimum = remaining == 1 ? 0x80 : remaining == 2 ? 0x800 : 0x10000;
        if (point < minimum || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) return false;
    }
    return true;
}

void ValidateAttachmentDisplayName(std::string_view name) {
    if (name.empty() || name.size() > 255 || !IsValidUtf8(name)) {
        Invalid("display_name must be 1 to 255 bytes of UTF-8");
    }
    bool blank = true;
    for (const unsigned char byte : name) {
        if (byte < 0x20 || byte == 0x7f) Invalid("display_name contains control characters");
        if (byte != ' ') blank = false;
    }
    if (blank) Invalid("display_name must not be blank");
}

void ValidateAttachmentContentType(std::string_view type) {
    if (type.empty() || type.size() > 255) Invalid("content_type must be 1 to 255 bytes");
    for (const unsigned char byte : type) {
        if (byte < 0x20 || byte > 0x7e) Invalid("content_type must be printable ASCII");
    }
}

} // namespace

int Application::Impl::PurgeExpiredAttachments(std::int64_t cutoff) {
    int purged = 0;
    for (const auto& attachment : attachments.ExpiredDeleted(cutoff)) {
        objects.Remove(attachment.object_key);
        attachments.Remove(attachment.id);
        ++purged;
    }
    return purged;
}

void Application::Impl::RequireAttachmentAccess(const Principal& actor, const Repository& repository,
                                                 const std::string& action) {
    // Attachment scopes are independent of Git/repository scopes. Humans keep
    // their existing repository role permissions; Agent writes require an exact repository.
    const auto permission = actor.human
        ? (action == "attachment.write" ? "repository.write" : "repository.read") : action;
    if (!CanRepositoryAction(actor, repository, permission)) {
        throw ApiError(404, "NOT_FOUND", "Attachment not found");
    }
}

Attachment Application::AccessAttachment(const std::string& token, const std::string& id,
                                         const std::string& action, Repository* repository) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        // Deletion remains human-only, even for an Agent with read/write scopes.
        const auto actor = impl_->AuthenticatePrincipal(token);
        if (action == "project.manage" && actor.agent) {
            throw ApiError(403, "PERMISSION_DENIED", "Attachment deletion requires a human");
        }
        const auto attachment = impl_->attachments.Find(id);
        if (!attachment) throw ApiError(404, "NOT_FOUND", "Attachment not found");
        const auto owner = impl_->repositories.Find(attachment->repository_id);
        if (!owner || owner->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Attachment not found");
        }
        if (action == "project.manage") impl_->RequireAccess(actor, owner->project_id, action);
        else impl_->RequireAttachmentAccess(actor, *owner, action);
        if (repository) *repository = *owner;
        return *attachment;
    });
}

Attachment Application::CreateAttachment(const std::string& token, const std::string& repository_id,
                                         const std::string& kind, const std::string& display_name,
                                         const std::string& content_type, std::string_view content) {
    ValidateId(repository_id);
    // Serialize authorization and publication against in-process revoke/grant changes.
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto authorize = [&] {
            const auto actor = impl_->AuthenticatePrincipal(token);
            const auto repository = impl_->repositories.Find(repository_id);
            if (!repository || repository->state == "provisioning") {
                throw ApiError(404, "NOT_FOUND", "Repository not found");
            }
            impl_->RequireAttachmentAccess(actor, *repository, "attachment.write");
            if (repository->state != "ready") {
                throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
            }
            return actor;
        };
        const auto actor = authorize();
        const auto actual_kind = kind.empty() ? std::string("attachment") : kind;
        if (actual_kind != "attachment") Invalid("kind must be attachment");
        ValidateAttachmentDisplayName(display_name);
        ValidateAttachmentContentType(content_type);
        if (content.size() > kMaxAttachmentSize) {
            throw ApiError(413, "PAYLOAD_TOO_LARGE", "附件超过 100 MiB");
        }
        Attachment attachment;
        attachment.id = platform::NewId();
        attachment.repository_id = repository_id;
        attachment.kind = actual_kind;
        attachment.display_name = display_name;
        attachment.object_key = attachment::ObjectStore::NewKey();
        attachment.content_type = content_type;
        attachment.size = static_cast<std::int64_t>(content.size());
        attachment.sha256 = attachment::ObjectStore::Sha256Hex(content);
        attachment.state = "ready";
        attachment.creator_kind = actor.human ? "user" : "service_account";
        attachment.creator_id = actor.human ? actor.human->id : actor.agent->service_account_id;
        attachment.created_at = platform::NowMs();
        attachment.version = 1;
        const auto staged = impl_->objects.Stage(content);
        impl_->objects.Publish(staged, attachment.object_key);
        try {
            impl_->database.Transaction([&] {
                // A token may have expired while hashing/staging the buffered body.
                const auto current_actor = authorize();
                impl_->attachments.Insert(attachment);
                impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
                    current_actor.ActorId(), "AttachmentCreated", "success", attachment.id, platform::NowMs()});
            });
        } catch (...) {
            impl_->objects.Remove(attachment.object_key);
            throw;
        }
        return attachment;
    });
}

Page<Attachment> Application::ListAttachments(const std::string& token, const std::string& repository_id,
                                               int limit, const std::optional<std::string>& cursor,
                                               bool deleted) {
    ValidateId(repository_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        if (deleted && actor.agent) throw ApiError(403, "PERMISSION_DENIED", "Attachment trash requires a human");
        if (deleted) impl_->RequireAccess(actor, repository->project_id, "project.manage");
        else impl_->RequireAttachmentAccess(actor, *repository, "attachment.read");
        return MakePage(impl_->attachments.List(repository_id, after, limit + 1, deleted), limit);
    });
}

Attachment Application::GetAttachment(const std::string& token, const std::string& id) {
    return AccessAttachment(token, id, "attachment.read");
}

AttachmentContent Application::OpenAttachmentContent(const std::string& token, const std::string& id) {
    auto attachment = AccessAttachment(token, id, "attachment.read");
    AttachmentContent content;
    content.path = impl_->objects.PathFor(attachment.object_key);
    if (!impl_->objects.Exists(attachment.object_key)) {
        throw ApiError(503, "STORAGE_UNAVAILABLE", "附件对象不存在");
    }
    content.attachment = std::move(attachment);
    return content;
}

void Application::DeleteAttachment(const std::string& token, const std::string& id,
                                   std::int64_t expected_version) {
    Repository repository;
    const auto attachment = AccessAttachment(token, id, "project.manage", &repository);
    if (repository.state == "reconciling") {
        throw ApiError(409, "REPOSITORY_RECONCILING", "Reconcile the repository before deleting attachments");
    }
    MatchVersion(attachment.version, expected_version);
    impl_->database.Transaction([&] {
        if (!impl_->attachments.MarkDeleted(id, platform::NowMs(), expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        const auto& context = platform::CurrentRequestContext();
        impl_->database.AppendAudit({0, platform::NewId(), context.request_id, context.actor_id,
            "AttachmentDeleted", "success", id, platform::NowMs()});
    });
}

Attachment Application::RestoreAttachment(const std::string& token, const std::string& id,
                                            std::int64_t expected_version) {
    ValidateId(id); ValidateVersion(expected_version);
    Attachment restored;
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        const auto current = impl_->attachments.FindDeleted(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Deleted attachment not found");
        MatchVersion(current->version, expected_version);
        const auto repository = impl_->repositories.Find(current->repository_id);
        if (!repository) throw ApiError(404, "NOT_FOUND", "Repository not found");
        impl_->RequireAccess(actor, repository->project_id, "project.manage");
        restored = *current;
        restored.state = "ready";
        restored.deleted_at = 0;
        ++restored.version;
        if (!impl_->attachments.Restore(id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
            actor.id, "AttachmentRestored", "success", id, platform::NowMs()});
    });
    return restored;
}

void Application::PurgeAttachment(const std::string& token, const std::string& id) {
    ValidateId(id);
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        const auto current = impl_->attachments.FindDeleted(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Deleted attachment not found");
        const auto repository = impl_->repositories.Find(current->repository_id);
        if (!repository) throw ApiError(404, "NOT_FOUND", "Repository not found");
        impl_->RequireAccess(actor, repository->project_id, "project.manage");
        impl_->objects.Remove(current->object_key);
        if (!impl_->attachments.Purge(id)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
            actor.id, "AttachmentPurged", "success", id, platform::NowMs()});
    });
}

int Application::PurgeDeletedAttachments(std::int64_t cutoff_ms) {
    if (cutoff_ms < 0) Invalid("Invalid retention cutoff");
    return impl_->PurgeExpiredAttachments(cutoff_ms);
}

Application::ChunkedUploadSession Application::InitAttachmentUpload(
    const std::string& token, const std::string& repository_id,
    const std::string& display_name, const std::string& content_type,
    std::int64_t total_size) {
    ValidateId(repository_id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        impl_->RequireAttachmentAccess(actor, *repository, "attachment.write");
        if (repository->state != "ready") {
            throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
        }
        ValidateAttachmentDisplayName(display_name);
        ValidateAttachmentContentType(content_type);
        if (total_size < 0 || total_size > kMaxChunkedAttachmentSize) {
            throw ApiError(413, "PAYLOAD_TOO_LARGE", "分片上传单文件上限为 512 MiB");
        }
        const auto now = platform::NowMs();
        for (const auto& expired : impl_->attachments.ListUploads(now)) {
            impl_->objects.RemoveUploadTemp(expired.id);
            impl_->attachments.RemoveUpload(expired.id);
        }
        attachment::UploadSession upload;
        upload.id = platform::NewId();
        upload.repository_id = repository_id;
        upload.display_name = display_name;
        upload.content_type = content_type;
        upload.total_size = total_size;
        upload.creator_kind = actor.human ? "user" : "service_account";
        upload.creator_id = actor.human ? actor.human->id : actor.agent->service_account_id;
        upload.created_at = now;
        upload.updated_at = now;
        upload.expires_at = now + kUploadSessionLifetimeMs;
        impl_->objects.CreateUploadTemp(upload.id);
        try {
            impl_->attachments.InsertUpload(upload);
        } catch (...) {
            impl_->objects.RemoveUploadTemp(upload.id);
            throw;
        }
        return ChunkedUploadSession{
            upload.id, 0, total_size, kDefaultChunkSize, kMaxChunkedAttachmentSize
        };
    });
}

std::int64_t Application::GetAttachmentUploadOffset(const std::string& token,
                                                    const std::string& repository_id,
                                                    const std::string& upload_id) {
    ValidateId(repository_id);
    ValidateId(upload_id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        impl_->RequireAttachmentAccess(actor, *repository, "attachment.write");
        const auto upload = impl_->attachments.FindUpload(upload_id);
        if (!upload || upload->repository_id != repository_id || !IsUploadOwner(actor, *upload)) {
            throw ApiError(404, "NOT_FOUND", "Upload session not found");
        }
        if (upload->expires_at <= platform::NowMs()) {
            impl_->objects.RemoveUploadTemp(upload_id);
            impl_->attachments.RemoveUpload(upload_id);
            throw ApiError(404, "NOT_FOUND", "Upload session not found");
        }
        const auto stored = impl_->objects.StagedUploadSize(upload_id);
        if (stored < 0 || stored != upload->uploaded_size) {
            throw ApiError(503, "STORAGE_UNAVAILABLE", "Upload session storage is inconsistent");
        }
        return upload->uploaded_size;
    });
}

std::int64_t Application::AppendAttachmentUploadChunk(const std::string& token,
                                                      const std::string& repository_id,
                                                      const std::string& upload_id,
                                                      std::int64_t offset,
                                                      std::string_view chunk) {
    ValidateId(repository_id);
    ValidateId(upload_id);
    if (chunk.empty()) Invalid("Upload chunk must not be empty");
    if (chunk.size() > 8 * 1024 * 1024) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "Upload chunk exceeds 8 MiB");
    }
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        impl_->RequireAttachmentAccess(actor, *repository, "attachment.write");
        if (repository->state != "ready") {
            throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
        }
        const auto upload = impl_->attachments.FindUpload(upload_id);
        if (!upload || upload->repository_id != repository_id || !IsUploadOwner(actor, *upload)) {
            throw ApiError(404, "NOT_FOUND", "Upload session not found");
        }
        const auto now = platform::NowMs();
        if (upload->expires_at <= now) {
            impl_->objects.RemoveUploadTemp(upload_id);
            impl_->attachments.RemoveUpload(upload_id);
            throw ApiError(404, "NOT_FOUND", "Upload session not found");
        }
        if (offset != upload->uploaded_size) {
            throw ApiError(409, "UPLOAD_OFFSET_MISMATCH",
                           "分片偏移量不匹配，当前已接收 " +
                           std::to_string(upload->uploaded_size) + " 字节");
        }
        const auto chunk_size = static_cast<std::int64_t>(chunk.size());
        if (chunk_size > upload->total_size - offset) {
            throw ApiError(413, "PAYLOAD_TOO_LARGE", "分片累计大小超过初始化声明的文件大小");
        }
        if (impl_->objects.StagedUploadSize(upload_id) != upload->uploaded_size) {
            throw ApiError(503, "STORAGE_UNAVAILABLE", "Upload session storage is inconsistent");
        }
        const auto uploaded = impl_->objects.AppendUploadChunk(upload_id, offset, chunk);
        try {
            if (!impl_->attachments.AdvanceUpload(upload_id, offset, uploaded, now,
                                                   now + kUploadSessionLifetimeMs)) {
                throw ApiError(409, "UPLOAD_OFFSET_MISMATCH", "Upload session changed concurrently");
            }
        } catch (...) {
            impl_->objects.TruncateUpload(upload_id, offset);
            throw;
        }
        return uploaded;
    });
}

Attachment Application::CompleteAttachmentUpload(const std::string& token,
                                                 const std::string& repository_id,
                                                 const std::string& upload_id,
                                                 const std::string& display_name,
                                                 const std::string& content_type,
                                                 std::int64_t expected_size) {
    ValidateId(repository_id);
    ValidateId(upload_id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto authorize = [&] {
            const auto actor = impl_->AuthenticatePrincipal(token);
            const auto repository = impl_->repositories.Find(repository_id);
            if (!repository || repository->state == "provisioning") {
                throw ApiError(404, "NOT_FOUND", "Repository not found");
            }
            impl_->RequireAttachmentAccess(actor, *repository, "attachment.write");
            if (repository->state != "ready") {
                throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
            }
            return actor;
        };
        const auto actor = authorize();
        const auto upload = impl_->attachments.FindUpload(upload_id);
        if (!upload || upload->repository_id != repository_id || !IsUploadOwner(actor, *upload)) {
            throw ApiError(404, "NOT_FOUND", "Upload session not found");
        }
        if (upload->expires_at <= platform::NowMs()) {
            impl_->objects.RemoveUploadTemp(upload_id);
            impl_->attachments.RemoveUpload(upload_id);
            throw ApiError(404, "NOT_FOUND", "Upload session not found");
        }
        if (display_name != upload->display_name || content_type != upload->content_type ||
            expected_size != upload->total_size) {
            throw ApiError(409, "UPLOAD_METADATA_MISMATCH",
                           "Completion metadata differs from the initialized upload session");
        }
        const auto actual_size = impl_->objects.StagedUploadSize(upload_id);
        if (actual_size < 0 || actual_size != upload->uploaded_size ||
            actual_size != upload->total_size) {
            throw ApiError(409, "UPLOAD_INCOMPLETE",
                           "分片未完整上传：已接收 " + std::to_string(upload->uploaded_size) +
                           " 字节，期望 " + std::to_string(upload->total_size) + " 字节");
        }
        const auto staged = impl_->objects.UploadTempPath(upload_id);
        Attachment attachment;
        attachment.id = platform::NewId();
        attachment.repository_id = repository_id;
        attachment.kind = "attachment";
        attachment.display_name = upload->display_name;
        attachment.object_key = attachment::ObjectStore::NewKey();
        attachment.content_type = upload->content_type;
        attachment.size = actual_size;
        attachment.sha256 = attachment::ObjectStore::Sha256File(staged);
        attachment.state = "ready";
        attachment.creator_kind = upload->creator_kind;
        attachment.creator_id = upload->creator_id;
        attachment.created_at = platform::NowMs();
        attachment.version = 1;
        impl_->objects.PublishCopy(staged, attachment.object_key);
        try {
            impl_->database.Transaction([&] {
                const auto current_actor = authorize();
                const auto current = impl_->attachments.FindUpload(upload_id);
                if (!current || current->repository_id != repository_id ||
                    !IsUploadOwner(current_actor, *current) ||
                    current->uploaded_size != current->total_size) {
                    throw ApiError(409, "UPLOAD_SESSION_CHANGED", "Upload session changed concurrently");
                }
                impl_->attachments.Insert(attachment);
                impl_->attachments.RemoveUpload(upload_id);
                impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
                    current_actor.ActorId(), "AttachmentCreated", "success", attachment.id, platform::NowMs()});
            });
        } catch (...) {
            impl_->objects.Remove(attachment.object_key);
            throw;
        }
        impl_->objects.RemoveUploadTemp(upload_id);
        return attachment;
    });
}

} // namespace hub