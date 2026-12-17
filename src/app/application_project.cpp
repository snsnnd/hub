#include "app/application_internal.hpp"

#include <algorithm>
#include <charconv>

namespace hub {

using namespace app_detail;

namespace {

std::optional<project::Cursor> DecodeCursor(const std::optional<std::string>& cursor) {
    if (!cursor) return std::nullopt;
    const auto separator = cursor->find(':');
    if (separator == std::string::npos || separator == 0 || separator > 19) Invalid("Invalid cursor");
    std::int64_t timestamp{};
    const auto* begin = cursor->data();
    const auto [end, error] = std::from_chars(begin, begin + separator, timestamp);
    if (error != std::errc{} || end != begin + separator || timestamp < 0) Invalid("Invalid cursor");
    const auto id = cursor->substr(separator + 1);
    ValidateId(id);
    return project::Cursor{timestamp, id};
}

} // namespace

void Application::Impl::Event(const std::string& type, const Project& project, const User& actor) {
    database.AppendEvent(DomainEvent{platform::NewId(), type, project.id, project.version,
                                    actor.id, platform::NowMs(), "{}"});
}

std::vector<std::string> Application::ProjectCapabilities(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, id);
        if (!impl_->projects.Find(id)) throw ApiError(404, "NOT_FOUND", "工程不存在");
        return impl_->Capabilities(actor, id);
    });
}

Project Application::CreateProject(const std::string& token, const std::string& slug,
                                   const std::string& name, const std::string& description) {
    ValidateSlug(slug);
    ValidateName(name);
    ValidateDescription(description);
    Project project{platform::NewId(), slug, name, description, "active", 1, platform::NowMs()};
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->projects.Insert(project);
        impl_->identities.GrantOwner(actor.id, project.id);
        impl_->Event("ProjectCreated", project, actor);
    });
    return project;
}

Project Application::GetProject(const std::string& token, const std::string& id) {
    const auto actor = impl_->AuthenticatePrincipal(token);
    ValidateId(id);
    impl_->RequireAccess(actor, id);
    const auto project = impl_->projects.Find(id);
    if (!project) throw ApiError(404, "NOT_FOUND", "工程不存在");
    return *project;
}

ProjectPage Application::ListProjects(const std::string& token, int limit,
                                      const std::optional<std::string>& cursor,
                                      const std::string& q, bool deleted) {
    const auto actor = impl_->AuthenticatePrincipal(token);
    if (limit < 1 || limit > 200) Invalid("Limit must be between 1 and 200");
    const auto after = DecodeCursor(cursor);
    ProjectPage page;
    for (const auto& project : impl_->projects.ListAfter(after, q, deleted)) {
        const auto capabilities = impl_->Capabilities(actor, project.id);
        if (std::find(capabilities.begin(), capabilities.end(), "project.read") == capabilities.end()) {
            continue;
        }
        if (page.items.size() == static_cast<std::size_t>(limit)) {
            const auto& last = page.items.back();
            page.next_cursor = std::to_string(last.created_at) + ":" + last.id;
            break;
        }
        page.items.push_back(project);
    }
    return page;
}

Project Application::UpdateProject(const std::string& token, const std::string& id,
                                   std::int64_t expected_version,
                                   const std::optional<std::string>& name,
                                   const std::optional<std::string>& description) {
    ValidateId(id);
    if (!name && !description) Invalid("Provide name or description");
    if (name) ValidateName(*name);
    if (description) ValidateDescription(*description);
    ValidateVersion(expected_version);
    Project updated;
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, id, "project.manage");
        const auto current = impl_->projects.Find(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "工程不存在");
        if (current->version != expected_version) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        updated = *current;
        if (name) updated.name = *name;
        if (description) updated.description = *description;
        ++updated.version;
        if (!impl_->projects.Update(updated, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        impl_->Event("ProjectChanged", updated, actor);
    });
    return updated;
}

void Application::DeleteProject(const std::string& token, const std::string& id,
                                std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    // Project is an aggregate root: the first delete recursively moves active child
    // resources out of service. Each child operation is retry-safe, so a partial
    // filesystem failure can be resolved by retrying the project deletion.
    const auto actor = impl_->Authenticate(token);
    impl_->RequireAccess(actor, id, "project.manage");
    const auto current = impl_->projects.Find(id);
    if (!current) throw ApiError(404, "NOT_FOUND", "工程不存在");
    if (current->version != expected_version) {
        throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
    }
    // Environments stay attached to the soft-deleted project and become
    // unreachable with it; this preserves them for project restoration.
    for (const auto& repository : impl_->repositories.List(id, "", 1000000)) {
        impl_->projects.MarkCascadeRepository(id, repository.id);
        DeleteRepository(token, repository.id, repository.version);
    }
    impl_->database.Transaction([&] {
        const auto transaction_actor = impl_->Authenticate(token);
        impl_->RequireAccess(transaction_actor, id, "project.manage");
        const auto latest = impl_->projects.Find(id);
        if (!latest) throw ApiError(404, "NOT_FOUND", "工程不存在");
        if (latest->version != expected_version) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        if (!impl_->repositories.List(id, "", 1).empty()) {
            throw ApiError(409, "PROJECT_NOT_EMPTY", "工程子资源正在变化，请稍后重试删除");
        }
        if (!impl_->projects.MarkDeleted(id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        auto deleted = *latest;
        deleted.state = "deleted";
        ++deleted.version;
        impl_->Event("ProjectDeleted", deleted, transaction_actor);
    });
}
Project Application::RestoreProject(const std::string& token, const std::string& id,
                                     std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    const auto actor = impl_->Authenticate(token);
    impl_->RequireAccess(actor, id, "project.manage");
    const auto deleted_project = impl_->projects.FindDeleted(id);
    if (!deleted_project) throw ApiError(404, "NOT_FOUND", "已删除的工程不存在");
    if (deleted_project->version != expected_version) {
        throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
    }
    // Restore only repositories recorded as part of this project cascade. Items
    // already in the repository trash before project deletion remain deleted.
    for (const auto& repository_id : impl_->projects.CascadeRepositories(id)) {
        const auto repository = impl_->repositories.FindDeleted(repository_id);
        if (repository) RecoverRepository(token, repository_id, repository->version);
        impl_->projects.ClearCascadeRepository(id, repository_id);
    }
    Project restored;
    impl_->database.Transaction([&] {
        const auto transaction_actor = impl_->Authenticate(token);
        impl_->RequireAccess(transaction_actor, id, "project.manage");
        const auto current = impl_->projects.FindDeleted(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "已删除的工程不存在");
        if (current->version != expected_version) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        restored = *current;
        restored.state = "active";
        ++restored.version;
        if (!impl_->projects.Restore(id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        impl_->Event("ProjectRestored", restored, transaction_actor);
    });
    return restored;
}

void Application::PurgeProject(const std::string& token, const std::string& id) {
    ValidateId(id);
    const auto actor = impl_->Authenticate(token);
    impl_->RequireAccess(actor, id, "project.manage");
    const auto current = impl_->projects.FindDeleted(id);
    if (!current) throw ApiError(404, "NOT_FOUND", "已删除的工程不存在");
    // Permanent deletion recursively purges every repository already in the
    // project's trash, including repositories deleted before the project.
    // Permanent deletion removes the complete aggregate. Environments with an
    // active deployment still refuse deletion so running work is never hidden.
    for (const auto& environment : impl_->deployments.ListEnvironments(id, "", 1000000)) {
        DeleteEnvironment(token, environment.id, environment.version);
    }
    for (const auto& repository : impl_->repositories.ListDeleted(id, "", 1000000)) {
        impl_->PurgeRepositoryData(repository);
    }
    impl_->database.Transaction([&] {
        const auto transaction_actor = impl_->Authenticate(token);
        impl_->RequireAccess(transaction_actor, id, "project.manage");
        if (!impl_->repositories.List(id, "", 1).empty() ||
            !impl_->repositories.ListDeleted(id, "", 1).empty() ||
            !impl_->deployments.ListEnvironments(id, "", 1).empty()) {
            throw ApiError(409, "PROJECT_NOT_EMPTY", "工程子资源正在变化，请稍后重试永久删除");
        }
        if (!impl_->projects.Purge(id)) {
            throw ApiError(409, "VERSION_CONFLICT", "工程已被其他操作修改，请刷新后重试");
        }
        auto deleted = *current;
        deleted.state = "purged";
        ++deleted.version;
        impl_->Event("ProjectPurged", deleted, transaction_actor);
    });
}

} // namespace hub
