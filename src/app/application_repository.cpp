#include "app/application_internal.hpp"

#include <algorithm>

namespace hub {

using namespace app_detail;

namespace {

void ValidateDefaultBranch(std::string_view branch) {
    if (branch.empty() || branch.size() > 255 || branch.front() == '-') Invalid("Invalid default branch");
}

} // namespace

Repository Application::CreateRepository(const std::string& token, const std::string& project_id,
                                         const std::string& slug, const std::string& name,
                                         const std::string& description, const std::string& default_branch) {
    ValidateId(project_id);
    ValidateSlug(slug);
    ValidateName(name);
    ValidateDescription(description);
    ValidateDefaultBranch(default_branch);
    const auto actor = impl_->Authenticate(token);
    impl_->RequireAccess(actor, project_id, "repository.create");
    if (!impl_->projects.Find(project_id)) throw ApiError(404, "NOT_FOUND", "Project not found");

    Repository repository{platform::NewId(), project_id, slug, name, description, default_branch,
                          "sha1", "provisioning", 1, actor.id, platform::NowMs()};
    auto prepared = impl_->git.Prepare(repository.id, repository.default_branch);
    bool inserted{};
    try {
        impl_->database.Transaction([&] {
            const auto current = impl_->Authenticate(token);
            impl_->RequireAccess(current, project_id, "repository.create");
            if (!impl_->projects.Find(project_id)) throw ApiError(404, "NOT_FOUND", "Project not found");
            impl_->repositories.Insert(repository);
        });
        inserted = true;
        prepared.Publish();
        impl_->database.Transaction([&] {
            impl_->repositories.MarkReady(repository.id);
            impl_->database.AppendEvent({platform::NewId(), "RepositoryCreated", repository.id,
                                         repository.version, actor.id, platform::NowMs(), "{}"});
        });
        repository.state = "ready";
        prepared.Commit();
        return repository;
    } catch (...) {
        if (inserted) {
            try {
                impl_->database.Transaction([&] { impl_->repositories.DeleteProvisioning(repository.id); });
            } catch (...) {}
        }
        throw;
    }
}

Page<Repository> Application::ListRepositories(const std::string& token, const std::string& project_id,
                                               int limit, const std::optional<std::string>& cursor) {
    ValidateId(project_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, project_id, "repository.read");
        if (!impl_->projects.Find(project_id)) throw ApiError(404, "NOT_FOUND", "Project not found");
        auto items = impl_->repositories.List(project_id, after, limit + 1);
        if (actor.agent) {
            items.erase(std::remove_if(items.begin(), items.end(), [&](const Repository& repository) {
                return !impl_->CanReadRepository(actor, repository);
            }), items.end());
        }
        return MakePage(std::move(items), limit);
    });
}

Page<Repository> Application::ListDeletedRepositories(const std::string& token, const std::string& project_id,
                                                      int limit, const std::optional<std::string>& cursor) {
    ValidateId(project_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, project_id, "project.manage");
        if (!impl_->projects.Find(project_id)) throw ApiError(404, "NOT_FOUND", "Project not found");
        return MakePage(impl_->repositories.ListDeleted(project_id, after, limit + 1), limit);
    });
}

Repository Application::GetRepository(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        impl_->RequireRepositoryAccess(actor, *repository);
        return *repository;
    });
}

Repository Application::UpdateRepository(const std::string& token, const std::string& id,
                                          std::int64_t expected_version,
                                          const std::optional<std::string>& name,
                                          const std::optional<std::string>& slug,
                                          const std::optional<std::string>& description,
                                          const std::optional<std::string>& default_branch) {
    ValidateId(id);
    if (!name && !slug && !description && !default_branch) {
        Invalid("At least one repository field is required");
    }
    if (name) ValidateName(*name);
    if (slug) ValidateSlug(*slug);
    if (description) ValidateDescription(*description);
    if (default_branch) ValidateDefaultBranch(*default_branch);
    const auto actor = impl_->Authenticate(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireAccess(actor, repository->project_id, "repository.write");
    if (default_branch) impl_->RequireAccess(actor, repository->project_id, "repository.refs.manage");
    if (repository->state == "reconciling") {
        throw ApiError(409, "REPOSITORY_RECONCILING", "Reconcile the repository before changing it");
    }
    if (default_branch && repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_ARCHIVED", "Restore the repository before changing its default branch");
    }
    MatchVersion(repository->version, expected_version);
    auto updated = *repository;
    if (name) updated.name = *name;
    if (slug) updated.slug = *slug;
    if (description) updated.description = *description;
    const bool branch_changed = default_branch && *default_branch != repository->default_branch;
    if (default_branch) updated.default_branch = *default_branch;
    ++updated.version;
    if (branch_changed) impl_->git.SetDefaultBranch(id, updated.default_branch);
    try {
        impl_->database.Transaction([&] {
            const auto current = impl_->repositories.Find(id);
            if (!current || current->state == "provisioning") {
                throw ApiError(404, "NOT_FOUND", "Repository not found");
            }
            MatchVersion(current->version, expected_version);
            if (!impl_->repositories.Update(updated, expected_version)) {
                throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
            }
            impl_->database.AppendEvent({platform::NewId(), "RepositoryChanged", id, updated.version,
                                         actor.id, platform::NowMs(), "{}"});
        });
    } catch (...) {
        if (branch_changed) {
            try {
                impl_->git.SetDefaultBranch(id, repository->default_branch);
            } catch (...) {}
        }
        throw;
    }
    if (branch_changed) {
        try {
            impl_->knowledge_index.Refresh(updated);
        } catch (...) {
            // The metadata change already succeeded; index status reports the failure.
        }
    }
    return updated;
}

Repository Application::ArchiveRepository(const std::string& token, const std::string& id,
                                          std::int64_t expected_version) {
    ValidateId(id);
    const auto actor = impl_->Authenticate(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireAccess(actor, repository->project_id, "project.manage");
    if (repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_STATE_CONFLICT", "Only a ready repository can be archived");
    }
    MatchVersion(repository->version, expected_version);
    impl_->database.Transaction([&] {
        if (!impl_->repositories.SetLifecycle(id, "ready", "archived", expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendEvent({platform::NewId(), "RepositoryArchived", id, expected_version + 1,
                                     actor.id, platform::NowMs(), "{}"});
    });
    auto updated = *repository;
    updated.state = "archived";
    updated.version = expected_version + 1;
    return updated;
}

Repository Application::RestoreRepository(const std::string& token, const std::string& id,
                                          std::int64_t expected_version) {
    ValidateId(id);
    const auto actor = impl_->Authenticate(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireAccess(actor, repository->project_id, "project.manage");
    if (repository->state != "archived") {
        throw ApiError(409, "REPOSITORY_STATE_CONFLICT", "Only an archived repository can be restored");
    }
    MatchVersion(repository->version, expected_version);
    impl_->database.Transaction([&] {
        if (!impl_->repositories.SetLifecycle(id, "archived", "ready", expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendEvent({platform::NewId(), "RepositoryRestored", id, expected_version + 1,
                                     actor.id, platform::NowMs(), "{}"});
    });
    auto updated = *repository;
    updated.state = "ready";
    updated.version = expected_version + 1;
    return updated;
}

void Application::DeleteRepository(const std::string& token, const std::string& id,
                                   std::int64_t expected_version) {
    ValidateId(id);
    const auto mutation = impl_->git.LockRepository(id);
    std::lock_guard lock(*mutation);
    const auto actor = impl_->Authenticate(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireAccess(actor, repository->project_id, "project.manage");
    if (repository->state != "ready" && repository->state != "archived") {
        throw ApiError(409, "REPOSITORY_RECONCILING", "Reconcile the repository before deleting it");
    }
    MatchVersion(repository->version, expected_version);
    if (impl_->repositories.CountPendingOperations(id) > 0) {
        throw ApiError(409, "REPOSITORY_RECONCILING", "Reconcile the repository before deleting it");
    }
    impl_->git.MoveToTrash(id);
    try {
        impl_->database.Transaction([&] {
            if (!impl_->repositories.MarkDeleted(id, platform::NowMs(), expected_version)) {
                throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
            }
            impl_->database.AppendEvent({platform::NewId(), "RepositoryDeleted", id, expected_version + 1,
                                         actor.id, platform::NowMs(), "{}"});
        });
    } catch (...) {
        impl_->git.RestoreFromTrash(id);
        throw;
    }
}

Repository Application::RecoverRepository(const std::string& token, const std::string& id,
                                          std::int64_t expected_version) {
    ValidateId(id);
    const auto mutation = impl_->git.LockRepository(id);
    std::lock_guard lock(*mutation);
    const auto actor = impl_->Authenticate(token);
    const auto repository = impl_->repositories.FindDeleted(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Deleted repository not found");
    }
    impl_->RequireAccess(actor, repository->project_id, "project.manage");
    MatchVersion(repository->version, expected_version);
    impl_->git.RestoreFromTrash(id);
    try {
        impl_->database.Transaction([&] {
            if (!impl_->repositories.ClearDeleted(id, expected_version)) {
                throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
            }
            impl_->database.AppendEvent({platform::NewId(), "RepositoryRecovered", id, expected_version + 1,
                                         actor.id, platform::NowMs(), "{}"});
        });
    } catch (...) {
        try {
            impl_->git.MoveToTrash(id);
        } catch (...) {}
        throw;
    }
    auto recovered = *repository;
    recovered.version = expected_version + 1;
    try {
        impl_->knowledge_index.Refresh(recovered);
    } catch (...) {}
    return recovered;
}

void Application::Impl::PurgeRepositoryData(const Repository& repository) {
    const auto mutation = git.LockRepository(repository.id);
    std::lock_guard lock(*mutation);
    const auto keys = attachments.KeysForRepository(repository.id);
    git.PurgeTrash(repository.id);
    knowledge_index.Purge(repository.id);
    for (const auto& upload : attachments.ListUploads()) {
        if (upload.repository_id == repository.id) objects.RemoveUploadTemp(upload.id);
    }
    database.Transaction([&] { repositories.Purge(repository.id); });
    for (const auto& key : keys) objects.Remove(key);
}

int Application::PurgeDeletedRepositories(std::int64_t cutoff_ms) {
    if (cutoff_ms < 0) Invalid("Invalid retention cutoff");
    int purged = 0;
    for (const auto& id : impl_->repositories.DeletedBefore(cutoff_ms)) {
        const auto repository = impl_->repositories.FindDeleted(id);
        if (!repository) continue;
        impl_->PurgeRepositoryData(*repository);
        ++purged;
    }
    return purged;
}

repository::RepositoryReconcile Application::ReconcileRepository(const std::string& id,
                                                                 bool accept_current) {
    ValidateId(id);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    return impl_->git.ReconcileRepository(id, accept_current);
}

} // namespace hub
