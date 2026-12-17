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
        if (!impl_->projects.Find(id)) throw ApiError(404, "NOT_FOUND", "Project not found");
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
    if (!project) throw ApiError(404, "NOT_FOUND", "Project not found");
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
        if (!current) throw ApiError(404, "NOT_FOUND", "Project not found");
        if (current->version != expected_version) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        updated = *current;
        if (name) updated.name = *name;
        if (description) updated.description = *description;
        ++updated.version;
        if (!impl_->projects.Update(updated, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        impl_->Event("ProjectChanged", updated, actor);
    });
    return updated;
}

void Application::DeleteProject(const std::string& token, const std::string& id,
                                std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, id, "project.manage");
        const auto current = impl_->projects.Find(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Project not found");
        if (current->version != expected_version) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        if (!impl_->repositories.List(id, "", 1).empty()) {
            throw ApiError(409, "PROJECT_NOT_EMPTY",
                           "Delete all repositories in this project before deleting the project");
        }
        if (!impl_->repositories.ListDeleted(id, "", 1).empty()) {
            throw ApiError(409, "PROJECT_NOT_EMPTY",
                           "Recover or purge trashed repositories in this project before deleting the project");
        }
        if (!impl_->deployments.ListEnvironments(id, "", 1).empty()) {
            throw ApiError(409, "PROJECT_NOT_EMPTY",
                           "Delete all deployment environments in this project before deleting the project");
        }
        if (!impl_->projects.MarkDeleted(id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        auto deleted = *current;
        deleted.state = "deleted";
        ++deleted.version;
        impl_->Event("ProjectDeleted", deleted, actor);
    });
}
Project Application::RestoreProject(const std::string& token, const std::string& id,
                                     std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    Project restored;
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, id, "project.manage");
        const auto current = impl_->projects.FindDeleted(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Deleted project not found");
        if (current->version != expected_version) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        restored = *current;
        restored.state = "active";
        ++restored.version;
        if (!impl_->projects.Restore(id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        impl_->Event("ProjectRestored", restored, actor);
    });
    return restored;
}

void Application::PurgeProject(const std::string& token, const std::string& id) {
    ValidateId(id);
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, id, "project.manage");
        const auto current = impl_->projects.FindDeleted(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Deleted project not found");
        if (!impl_->repositories.List(id, "", 1).empty() ||
            !impl_->repositories.ListDeleted(id, "", 1).empty() ||
            !impl_->deployments.ListEnvironments(id, "", 1).empty()) {
            throw ApiError(409, "PROJECT_NOT_EMPTY", "Remove all project resources before permanent deletion");
        }
        if (!impl_->projects.Purge(id)) {
            throw ApiError(409, "VERSION_CONFLICT", "Project changed; read the latest version");
        }
        auto deleted = *current;
        deleted.state = "purged";
        ++deleted.version;
        impl_->Event("ProjectPurged", deleted, actor);
    });
}

} // namespace hub
