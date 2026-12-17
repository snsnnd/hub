#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <optional>

namespace hub::transport {

std::optional<drogon::HttpResponsePtr> DispatchProjectRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts) {
    const auto method = request->method();
    const auto resource = parts.size() >= 3 ? parts[2] : std::string{};
    const auto id = parts.size() >= 4 ? parts[3] : std::string{};
    if (resource == "grants" && parts.size() == 4 && method == drogon::Delete) {
        const auto token = Token(request);
        if (!IsUuid(id)) {
            Invalid("Grant id must be a UUID");
        }
        application.DeleteGrant(token, id, Version(request));
        return NoContent(request_id);
    }
    if (resource == "projects" && parts.size() == 5 &&
        ((parts[4] == "grants" && (method == drogon::Get || method == drogon::Post)) ||
         (parts[4] == "capabilities" && method == drogon::Get))) {
        const auto token = Token(request);
        if (!IsUuid(id)) {
            Invalid("Project id must be a UUID");
        }
        if (parts[4] == "capabilities") {
            Json::Value body(Json::objectValue);
            body["actions"] = Json::Value(Json::arrayValue);
            for (const auto& action : application.ProjectCapabilities(token, id)) {
                body["actions"].append(action);
            }
            return JsonResponse(body, 200, request_id);
        }
        if (method == drogon::Get) {
            const auto limit = Limit(request);
            return JsonResponse(PageJson(application.ListGrants(token, id, limit, Cursor(request)), GrantJson),
                                200, request_id);
        }
        const auto body = ParseObject(request, {"subject_type", "subject_id", "role"});
        const auto subject_type = RequiredString(body, "subject_type");
        const auto subject_id = RequiredString(body, "subject_id");
        const auto role = RequiredString(body, "role");
        if (!IsUuid(subject_id)) {
            Invalid("Subject id must be a UUID");
        }
        const auto grant = application.CreateGrant(token, id, subject_type, subject_id, role);
        auto response = EntityResponse(grant, GrantJson, 201, request_id);
        response->addHeader("Location", "/api/v1/grants/" + grant.id);
        return response;
    }
if (path == "/api/v1/projects" && method == drogon::Post) {
    const auto token = Token(request);
    const auto body = ParseObject(request, {"slug", "name", "description"});
    const auto project = application.CreateProject(token, RequiredString(body, "slug"),
        RequiredString(body, "name"), OptionalString(body, "description").value_or(""));
    auto response = EntityResponse(project, ProjectJson, 201, request_id);
    response->addHeader("Location", "/api/v1/projects/" + project.id);
    return response;
}
if (path == "/api/v1/projects" && method == drogon::Get) {
    const auto token = Token(request);
    const int limit = Limit(request, {"q", "deleted"});
    std::optional<std::string> cursor;
    const auto& parameters = request->getParameters();
    if (const auto iterator = parameters.find("cursor"); iterator != parameters.end()) {
        if (iterator->second.empty()) {
            Invalid("cursor cannot be empty");
        }
        cursor = iterator->second;
    }
    const auto q_it = parameters.find("q");
    const std::string q = q_it != parameters.end() ? q_it->second : std::string{};
    const auto deleted_it = parameters.find("deleted");
    if (deleted_it != parameters.end() && deleted_it->second != "true" && deleted_it->second != "false") {
        Invalid("deleted must be true or false");
    }
    const bool deleted = deleted_it != parameters.end() && deleted_it->second == "true";
    return JsonResponse(PageJson(application.ListProjects(token, limit, cursor, q, deleted), ProjectJson), 200, request_id);
}
constexpr std::string_view project_prefix = "/api/v1/projects/";
    if (path.compare(0, project_prefix.size(), project_prefix) == 0) {
        const auto suffix = path.substr(project_prefix.size());
        const auto restore_suffix = suffix.find("/restore");
        const auto permanent_suffix = suffix.find("/permanent");
        if ((restore_suffix != std::string::npos || permanent_suffix != std::string::npos) &&
            ((restore_suffix != std::string::npos && restore_suffix + 8 == suffix.size()) ||
             (permanent_suffix != std::string::npos && permanent_suffix + 10 == suffix.size()))) {
            const auto split = restore_suffix != std::string::npos ? restore_suffix : permanent_suffix;
            const auto id = suffix.substr(0, split);
            const auto token = Token(request);
            if (!IsUuid(id)) Invalid("Project id must be a UUID");
            if (restore_suffix != std::string::npos && method == drogon::Post) {
                return EntityResponse(application.RestoreProject(token, id, Version(request)), ProjectJson, 200,
                                      request_id);
            }
            if (permanent_suffix != std::string::npos && method == drogon::Delete) {
                application.PurgeProject(token, id);
                return NoContent(request_id);
            }
        }
    }
    if (path.compare(0, project_prefix.size(), project_prefix) == 0 &&
    (method == drogon::Get || method == drogon::Patch || method == drogon::Delete)) {
    const auto id = path.substr(project_prefix.size());
    if (!id.empty() && id.find('/') == std::string::npos) {
        const auto token = Token(request);
        if (!IsUuid(id)) {
            Invalid("Project id must be a UUID");
        }
        if (method == drogon::Delete) {
            application.DeleteProject(token, id, Version(request));
            return NoContent(request_id);
        }
        Project project;
        if (method == drogon::Get) {
            project = application.GetProject(token, id);
        } else {
            const auto version = Version(request);
            const auto body = ParseObject(request, {"name", "description"});
            const auto name = OptionalString(body, "name");
            const auto description = OptionalString(body, "description");
            if (!name && !description) {
                Invalid("At least one project field is required");
            }
            project = application.UpdateProject(token, id, version, name, description);
        }
        return EntityResponse(project, ProjectJson, 200, request_id);
    }
}
    return std::nullopt;
}

}  // namespace hub::transport
