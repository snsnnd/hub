#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <optional>

namespace hub::transport {
namespace {

std::optional<std::int64_t> OptionalInt64(const Json::Value& body, const char* name) {
    if (!body.isMember(name)) return std::nullopt;
    if (!body[name].isInt64()) {
        Invalid(std::string("Field must be an integer: ") + name);
    }
    return body[name].asInt64();
}

} // namespace

std::optional<drogon::HttpResponsePtr> DispatchSshRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::vector<std::string>& parts) {
    const auto method = request->method();
    if (parts.size() < 4 || parts[0] != "api" || parts[1] != "v1") return std::nullopt;

    if (parts.size() == 4 && parts[2] == "ssh" && parts[3] == "ca" && method == drogon::Get) {
        return JsonResponse(SshCaJson(application.GetSshCa(Token(request))), 200, request_id);
    }

    if (parts.size() < 5 || parts[2] != "environments") return std::nullopt;
    const auto& environment_id = parts[3];
    if (!IsUuid(environment_id)) Invalid("Environment id must be a UUID");

    if (parts.size() == 5 && parts[4] == "ssh") {
        const auto token = Token(request);
        if (method == drogon::Get) {
            return EntityResponse(application.GetEnvironmentSshConfig(token, environment_id),
                                  EnvironmentSshConfigJson, 200, request_id);
        }
        if (method == drogon::Post) {
            const auto body = ParseObject(request, {"host", "port", "username", "enabled"});
            const auto config = application.CreateEnvironmentSshConfig(
                token, environment_id, RequiredString(body, "host"),
                OptionalInt64(body, "port").value_or(22),
                RequiredString(body, "username"), OptionalBool(body, "enabled").value_or(true));
            auto response = EntityResponse(config, EnvironmentSshConfigJson, 201, request_id);
            response->addHeader("Location", "/api/v1/environments/" + environment_id + "/ssh");
            return response;
        }
        if (method == drogon::Patch) {
            const auto version = Version(request);
            const auto body =
                ParseObject(request, {"host", "port", "username", "enabled"});
            return EntityResponse(
                application.UpdateEnvironmentSshConfig(
                    token, environment_id, version, OptionalString(body, "host"),
                    OptionalInt64(body, "port"), OptionalString(body, "username"),
                    OptionalBool(body, "enabled")),
                EnvironmentSshConfigJson, 200, request_id);
        }
        if (method == drogon::Delete) {
            application.DeleteEnvironmentSshConfig(token, environment_id, Version(request));
            return NoContent(request_id);
        }
    }

    if (parts.size() == 6 && parts[4] == "ssh" && parts[5] == "certificates") {
        const auto token = Token(request);
        if (method == drogon::Get) {
            return JsonResponse(
                PageJson(application.ListEnvironmentSshCertificates(
                             token, environment_id, Limit(request), Cursor(request)),
                         SshCertificateJson),
                200, request_id);
        }
        if (method == drogon::Post) {
            const auto body = ParseObject(request, {"public_key", "ttl_seconds"});
            const auto issued = application.IssueEnvironmentSshCertificate(
                token, environment_id, RequiredString(body, "public_key"),
                OptionalInt64(body, "ttl_seconds"));
            auto response = JsonResponse(IssuedSshCertificateJson(issued), 201, request_id);
            response->addHeader("Location", "/api/v1/environments/" + environment_id +
                                                "/ssh/certificates/" + issued.record.id);
            return response;
        }
    }

    return std::nullopt;
}

} // namespace hub::transport
