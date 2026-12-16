#include "app/application_internal.hpp"

#include <algorithm>
#include <cctype>
#include <limits>

namespace hub {
namespace app_detail {

void Invalid(const std::string& message) {
    throw ApiError(400, "INVALID_ARGUMENT", message);
}

bool IsHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

void ValidateId(std::string_view id) {
    if (id.size() != 36) Invalid("Invalid resource ID");
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
        if ((separator && id[i] != '-') || (!separator && !IsHex(id[i]))) {
            Invalid("Invalid resource ID");
        }
    }
}

void ValidateSlug(std::string_view slug) {
    const auto alnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (slug.empty() || slug.size() > 63 || !alnum(slug.front()) || !alnum(slug.back())) {
        Invalid("Invalid project slug");
    }
    for (const char c : slug) {
        if (!alnum(c) && c != '-') Invalid("Invalid project slug");
    }
}

void ValidateName(std::string_view name) {
    if (name.empty() || name.size() > 128 ||
        std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isspace(c) != 0; })) {
        Invalid("Name must be 1 to 128 bytes and not blank");
    }
}

void ValidateDescription(std::string_view description) {
    if (description.size() > 8192) Invalid("Description is too long");
}

void ValidateVersion(std::int64_t version) {
    if (version < 1 || version == std::numeric_limits<std::int64_t>::max()) Invalid("Invalid version");
}

void MatchVersion(std::int64_t current, std::int64_t expected) {
    ValidateVersion(expected);
    if (current != expected) throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
}

std::string ValidateOid(std::string_view oid) {
    if (oid.size() != 40 || !std::all_of(oid.begin(), oid.end(), IsHex)) Invalid("Invalid object id");
    std::string value(oid);
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    return value;
}

std::string ListCursor(int limit, const std::optional<std::string>& cursor) {
    if (limit < 1 || limit > 200) Invalid("Limit must be between 1 and 200");
    if (cursor) ValidateId(*cursor);
    return cursor.value_or("");
}

} // namespace app_detail

using namespace app_detail;

namespace {

constexpr std::int64_t kDayMs = 24 * 60 * 60 * 1000;
constexpr std::int64_t kAttachmentTempRetentionMs = kDayMs;
constexpr std::int64_t kAttachmentDeletedRetentionMs = 7 * kDayMs;

std::filesystem::path PrepareDirectory(const std::filesystem::path& path) {
    if (path.empty()) Invalid("Data directory is required");
    const auto absolute = std::filesystem::absolute(path);
    std::filesystem::create_directories(absolute / "db");
    return absolute;
}

} // namespace

Application::Impl::Impl(const std::filesystem::path& path, const std::filesystem::path& hook,
     const knowledge::Options& knowledge_options, const std::filesystem::path& ssh_ca_key)
    : data_dir(PrepareDirectory(path)), instance_lock(data_dir / ".hub.lock"),
      database(data_dir / "db" / "hub.db"), identities(database), projects(database),
      repositories(database), git(data_dir, database, repositories),
      knowledge_index(database, git), attachments(database), objects(data_dir / "objects"),
      jobs(database), deployments(database), ssh(database), hook_executable(hook),
      dummy_hash(platform::HashPassword(platform::NewToken())) {
    if (!ssh_ca_key.empty()) {
        ssh_ca = std::make_unique<ssh::CertificateAuthority>(
            ssh::CertificateAuthority::Load(ssh_ca_key));
    }
    knowledge_index.Configure(knowledge_options);
    for (const auto& repository : repositories.ListByState("provisioning")) {
        git.CleanupStaging(repository.id);
        const bool published = std::filesystem::is_directory(git.Root() / (repository.id + ".git"));
        database.Transaction([&] {
            if (published) {
                repositories.MarkReady(repository.id);
                database.AppendEvent({platform::NewId(), "RepositoryCreated", repository.id,
                                      repository.version, repository.created_by,
                                      platform::NowMs(), "{}"});
            } else {
                repositories.DeleteProvisioning(repository.id);
            }
        });
    }
    git.RecoverOperations();
    const auto now = platform::NowMs();
    try {
        // SQLite records the acknowledged prefix. An interrupted append may
        // have written extra bytes before its offset was committed; discard
        // that unacknowledged tail when recovering under the instance lock.
        for (const auto& upload : attachments.ListUploads()) {
            const auto size = objects.StagedUploadSize(upload.id);
            if (upload.expires_at <= now || size < upload.uploaded_size) {
                objects.RemoveUploadTemp(upload.id);
                attachments.RemoveUpload(upload.id);
            } else if (size > upload.uploaded_size) {
                objects.TruncateUpload(upload.id, upload.uploaded_size);
            }
        }
        objects.CleanupTemporary(now - kAttachmentTempRetentionMs);
    } catch (...) {
    }
    try {
        PurgeExpiredAttachments(now - kAttachmentDeletedRetentionMs);
    } catch (...) {
    }
}

Application::Application(const std::filesystem::path& data_dir,
                         const std::filesystem::path& hook_executable,
                         const knowledge::Options& knowledge_options,
                         const std::filesystem::path& ssh_ca_key)
    : impl_(std::make_unique<Impl>(data_dir, hook_executable, knowledge_options, ssh_ca_key)) {}

Application::~Application() = default;

Readiness Application::Ready() {
    Readiness result;
    try { result.database = impl_->database.Ping(); } catch (const ApiError&) { result.database = false; }
    try { result.fts5 = impl_->database.Fts5Available(); } catch (const ApiError&) { result.fts5 = false; }
    try { result.initialized = impl_->identities.HasAdmin(); } catch (const ApiError&) { result.initialized = false; }
    try { result.git = impl_->git.Available(); } catch (const ApiError&) { result.git = false; }
    return result;
}

} // namespace hub
