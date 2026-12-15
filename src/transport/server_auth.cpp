#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "platform/crypto.hpp"

#include <optional>

namespace hub::transport {

std::optional<drogon::HttpResponsePtr> DispatchAuthRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path) {
    const auto method = request->method();
    if (path == "/api/v1/auth/login" && method == drogon::Post) {
        const auto body = ParseObject(request, {"username", "password"});
        const auto login = application.Login(RequiredString(body, "username"),
                                             RequiredString(body, "password"));
        Json::Value output(Json::objectValue);
        output["access_token"] = login.access_token;
        output["token_type"] = "Bearer";
        output["expires_at"] = platform::FormatTime(login.expires_at);
        output["user"] = UserJson(login.user);
        return JsonResponse(output, 200, request_id);
    }
    if (path == "/api/v1/me" && method == drogon::Get) {
        return EntityResponse(application.Authenticate(Token(request)), UserJson, 200, request_id);
    }
    if (path == "/api/v1/me/password" && method == drogon::Post) {
        const auto token = Token(request);
        const auto body = ParseObject(request, {"current_password", "new_password"});
        application.ChangePassword(token, RequiredString(body, "current_password"),
                                   RequiredString(body, "new_password"));
        return NoContent(request_id);
    }
    if (path == "/api/v1/auth/logout" && method == drogon::Post) {
        application.Logout(Token(request));
        return NoContent(request_id);
    }
    return std::nullopt;
}

}  // namespace hub::transport
