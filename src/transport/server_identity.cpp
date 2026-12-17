#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <optional>

namespace hub::transport {

std::optional<drogon::HttpResponsePtr> DispatchIdentityRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts) {
    const auto method = request->method();
    const auto resource = parts.size() >= 4 ? parts[2] : std::string{};
    const auto id = parts.size() >= 4 ? parts[3] : std::string{};
if (path == "/api/v1/users" && method == drogon::Post) {
    const auto token = Token(request);
    const auto body = ParseObject(request, {"username", "password"});
    const auto user = application.CreateUser(token, RequiredString(body, "username"), RequiredString(body, "password"));
    auto response = EntityResponse(user, UserJson, 201, request_id);
    response->addHeader("Location", "/api/v1/users/" + user.id);
    return response;
}
if (path == "/api/v1/users" && method == drogon::Get) {
    const auto token = Token(request);
    const auto limit = Limit(request, {"q", "include_deleted"});
    const auto& params = request->getParameters();
    const auto q_it = params.find("q");
    const std::string q = q_it != params.end() ? q_it->second : std::string{};
    const auto inc_it = params.find("include_deleted");
    if (inc_it != params.end() && inc_it->second != "0" && inc_it->second != "1" &&
        inc_it->second != "false" && inc_it->second != "true") {
        Invalid("include_deleted must be true or false");
    }
    const bool include_deleted = inc_it != params.end() &&
        (inc_it->second == "1" || inc_it->second == "true");
    return JsonResponse(PageJson(application.ListUsers(token, limit, Cursor(request), q, include_deleted), UserJson),
                        200, request_id);
}
if (path == "/api/v1/teams" && method == drogon::Post) {
    const auto token = Token(request);
    const auto body = ParseObject(request, {"name", "description"});
    const auto team = application.CreateTeam(token, RequiredString(body, "name"),
                                            OptionalString(body, "description").value_or(""));
    auto response = EntityResponse(team, TeamJson, 201, request_id);
    response->addHeader("Location", "/api/v1/teams/" + team.id);
    return response;
}
if (path == "/api/v1/teams" && method == drogon::Get) {
    const auto token = Token(request);
    const auto limit = Limit(request, {"q"});
    const auto& params = request->getParameters();
    const auto q_it = params.find("q");
    const std::string q = q_it != params.end() ? q_it->second : std::string{};
    return JsonResponse(PageJson(application.ListTeams(token, limit, Cursor(request), q), TeamJson),
                        200, request_id);
}
if (resource == "users" &&
    ((parts.size() == 4 && (method == drogon::Get || method == drogon::Patch || method == drogon::Delete)) ||
     (parts.size() == 5 && (parts[4] == "password" || parts[4] == "restore") &&
      ((parts[4] == "password" && method == drogon::Post) || (parts[4] == "restore" && method == drogon::Post))) ||
     (parts.size() == 5 && parts[4] == "permanent" && method == drogon::Delete) ||
     (parts.size() == 6 && parts[4] == "sessions" && parts[5] == "revoke" && method == drogon::Post))) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("User id must be a UUID");
    }
    if (method == drogon::Get) {
        return EntityResponse(application.GetUser(token, id), UserJson, 200, request_id);
    }
    if (parts.size() == 5 && parts[4] == "permanent") {
        application.PurgeUser(token, id);
        return NoContent(request_id);
    }
    const auto version = Version(request);
    if (parts.size() == 5 && parts[4] == "restore") {
        return EntityResponse(application.RestoreUser(token, id, version), UserJson, 200, request_id);
    }
    if (method == drogon::Delete) {
        application.DeleteUser(token, id, version);
        return NoContent(request_id);
    }
    if (method == drogon::Patch) {
        const auto body = ParseObject(request, {"username", "is_admin", "active"});
        const auto username = OptionalString(body, "username");
        const auto is_admin = OptionalBool(body, "is_admin");
        const auto active = OptionalBool(body, "active");
        if (!username && !is_admin && !active) {
            Invalid("At least one user field is required");
        }
        return EntityResponse(application.UpdateUser(token, id, version, username, is_admin, active),
                              UserJson, 200, request_id);
    }
    if (parts[4] == "password") {
        const auto body = ParseObject(request, {"password"});
        return EntityResponse(application.ResetPassword(token, id, version, RequiredString(body, "password")),
                              UserJson, 200, request_id);
    }
    return EntityResponse(application.RevokeSessions(token, id, version), UserJson, 200, request_id);
}
if (resource == "teams" &&
    ((parts.size() == 4 && (method == drogon::Get || method == drogon::Patch || method == drogon::Delete)) ||
     (parts.size() == 5 && parts[4] == "members" && method == drogon::Get) ||
     (parts.size() == 6 && parts[4] == "members" && (method == drogon::Put || method == drogon::Delete)))) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Team id must be a UUID");
    }
    if (parts.size() == 5) {
        const auto limit = Limit(request);
        const auto cursor = Cursor(request);
        const auto team = application.GetTeam(token, id);
        auto response = JsonResponse(PageJson(application.ListTeamMembers(token, id, limit, cursor), UserJson),
                                     200, request_id);
        response->addHeader("ETag", Etag(team));
        return response;
    }
    if (parts.size() == 6) {
        if (!IsUuid(parts[5])) {
            Invalid("User id must be a UUID");
        }
        const auto version = Version(request);
        return EntityResponse(application.SetTeamMember(token, id, parts[5], version, method == drogon::Put),
                              TeamJson, 200, request_id);
    }
    if (method == drogon::Get) {
        return EntityResponse(application.GetTeam(token, id), TeamJson, 200, request_id);
    }
    const auto version = Version(request);
    if (method == drogon::Delete) {
        application.DeleteTeam(token, id, version);
        return NoContent(request_id);
    }
    const auto body = ParseObject(request, {"name", "description"});
    const auto name = OptionalString(body, "name");
    const auto description = OptionalString(body, "description");
    if (!name && !description) {
        Invalid("At least one team field is required");
    }
    return EntityResponse(application.UpdateTeam(token, id, version, name, description), TeamJson, 200, request_id);
}
    return std::nullopt;
}

}  // namespace hub::transport
