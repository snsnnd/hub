#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <string>
#include <vector>

namespace hub::transport {

namespace {

std::vector<std::string> StringArray(const Json::Value& body, const char* name) {
    if (!body.isMember(name)) return {};
    const auto& value = body[name];
    if (!value.isArray()) Invalid(std::string("Field must be an array: ") + name);
    std::vector<std::string> result;
    for (const auto& item : value) {
        if (!item.isString()) Invalid(std::string("Array items must be strings: ") + name);
        result.push_back(item.asString());
    }
    return result;
}

std::int64_t ExpiresAt(const Json::Value& body) {
    if (body.isMember("never_expires") && body["never_expires"].isBool() &&
        body["never_expires"].asBool()) {
        return 0;
    }
    if (!body.isMember("expires_in_days") || !body["expires_in_days"].isInt()) {
        Invalid("expires_in_days is required");
    }
    const auto days = body["expires_in_days"].asInt();
    if (days == 0) return 0;
    if (days < 1 || days > 365) Invalid("expires_in_days must be 0 (never expires) or from 1 to 365");
    return platform::NowMs() + static_cast<std::int64_t>(days) * 24 * 60 * 60 * 1000;
}

} // namespace

std::optional<drogon::HttpResponsePtr> DispatchAgentRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts) {
    if (path != "/api/v1/service-accounts" &&
        path.rfind("/api/v1/service-accounts/", 0) != 0) {
        return std::nullopt;
    }
    const auto method = request->method();
    if (path == "/api/v1/service-accounts" && method == drogon::Post) {
        const auto token = Token(request);
        const auto body = ParseObject(request, {"name", "description"});
        const auto account = application.CreateServiceAccount(
            token, RequiredString(body, "name"), OptionalString(body, "description").value_or(""));
        auto response = EntityResponse(account, ServiceAccountJson, 201, request_id);
        response->addHeader("Location", "/api/v1/service-accounts/" + account.id);
        return response;
    }
    if (path == "/api/v1/service-accounts" && method == drogon::Get) {
        const auto token = Token(request);
        const auto limit = Limit(request);
        return JsonResponse(PageJson(application.ListServiceAccounts(token, limit, Cursor(request)),
                                     ServiceAccountJson),
                            200, request_id);
    }
    if (parts.size() < 4 || parts[2] != "service-accounts") {
        throw ApiError(404, "NOT_FOUND", "Route not found");
    }
    const auto& id = parts[3];
    if (!IsUuid(id)) Invalid("Service account id must be a UUID");
    if (parts.size() == 4 && method == drogon::Get) {
        return EntityResponse(application.GetServiceAccount(Token(request), id),
                              ServiceAccountJson, 200, request_id);
    }
    if (parts.size() == 4 && method == drogon::Patch) {
        const auto token = Token(request);
        const auto version = Version(request);
        const auto body = ParseObject(request, {"name", "description", "active"});
        return EntityResponse(application.UpdateServiceAccount(token, id, version,
            OptionalString(body,"name"), OptionalString(body,"description"), OptionalBool(body,"active")),
            ServiceAccountJson, 200, request_id);
    }
    if (parts.size() == 5 && parts[4] == "restore" && method == drogon::Post) {
        return EntityResponse(application.RestoreServiceAccount(Token(request), id, Version(request)),
                              ServiceAccountJson, 200, request_id);
    }
    if (parts.size() == 5 && parts[4] == "permanent" && method == drogon::Delete) {
        application.PurgeServiceAccount(Token(request), id);
        return NoContent(request_id);
    }
    if (parts.size() == 6 && parts[4] == "tokens" && parts[5] == "revoke" && method == drogon::Post) {
        const auto token = Token(request);
        const auto version = Version(request);
        if (!request->body().empty()) ParseObject(request, {});
        return EntityResponse(application.RevokeAllAgentTokens(token,id,version),
                              ServiceAccountJson, 200, request_id);
    }
    if (parts.size() == 7 && parts[4] == "tokens" && parts[6] == "rotate" && method == drogon::Post) {
        const auto token = Token(request);
        const auto version = Version(request);
        if (!IsUuid(parts[5])) Invalid("Token id must be a UUID");
        if (!request->body().empty()) ParseObject(request, {});
        const auto created = application.RotateAgentToken(token,id,parts[5],version);
        auto response = JsonResponse(CreatedAgentTokenJson(created),200,request_id);
        response->addHeader("ETag", "\"v" + std::to_string(created.account_version) + "\"");
        response->addHeader("Location", "/api/v1/service-accounts/" + id + "/tokens/" + created.token.id);
        return response;
    }
    if (parts.size() == 5 && parts[4] == "tokens") {
        if (method == drogon::Post) {
            const auto token = Token(request);
            const auto body = ParseObject(
                request, {"name", "scopes", "project_ids", "repository_ids", "expires_in_days", "never_expires"});
            const auto created = application.CreateAgentToken(
                token, id, RequiredString(body, "name"), StringArray(body, "scopes"),
                StringArray(body, "project_ids"), StringArray(body, "repository_ids"),
                ExpiresAt(body));
            auto response = JsonResponse(CreatedAgentTokenJson(created), 201, request_id);
            response->addHeader("Location", "/api/v1/service-accounts/" + id + "/tokens/" +
                                               created.token.id);
            response->addHeader("Cache-Control", "no-store");
            return response;
        }
        if (method == drogon::Get) {
            const auto token = Token(request);
            const auto limit = Limit(request);
            return JsonResponse(PageJson(
                                    application.ListAgentTokens(token, id, limit, Cursor(request)),
                                    AgentTokenJson),
                                200, request_id);
        }
    }
    if (parts.size() == 6 && parts[4] == "tokens" && method == drogon::Delete) {
        const auto& token_id = parts[5];
        if (!IsUuid(token_id)) Invalid("Token id must be a UUID");
        application.RevokeAgentToken(Token(request), id, token_id);
        return NoContent(request_id);
    }
    throw ApiError(404, "NOT_FOUND", "Route not found");
}

} // namespace hub::transport
