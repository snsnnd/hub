#include "transport/server.hpp"
#include "transport/server_git.hpp"
#include "transport/server_json.hpp"
#include "transport/server_internal.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/observability.hpp"

#include <drogon/drogon.h>

#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace hub::transport {

constexpr std::size_t kMaxBodySize = 1024 * 1024;
constexpr std::size_t kMaxGitBodySize = 128 * 1024 * 1024;

[[noreturn]] void Invalid(const std::string& message) {
    throw ApiError(400, "INVALID_ARGUMENT", message);
}

drogon::HttpResponsePtr NoContent(const std::string& request_id) {
    auto response = drogon::HttpResponse::newHttpResponse();
    response->setStatusCode(static_cast<drogon::HttpStatusCode>(204));
    response->addHeader("X-Request-Id", request_id);
    response->addHeader("Cache-Control", "no-store");
    return response;
}

bool ValidUtf8(std::string_view input) {
    for (std::size_t offset = 0; offset < input.size();) {
        const auto first = static_cast<unsigned char>(input[offset++]);
        if (first < 0x80) {
            continue;
        }
        const int remaining = first >= 0xC2 && first <= 0xDF ? 1 :
                              first >= 0xE0 && first <= 0xEF ? 2 :
                              first >= 0xF0 && first <= 0xF4 ? 3 : -1;
        if (remaining < 0 || input.size() - offset < static_cast<std::size_t>(remaining)) {
            return false;
        }
        std::uint32_t point = first & ((1U << (6 - remaining)) - 1);
        for (int index = 0; index < remaining; ++index) {
            const auto next = static_cast<unsigned char>(input[offset++]);
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            point = (point << 6) | (next & 0x3F);
        }
        const std::uint32_t minimum = remaining == 1 ? 0x80 : remaining == 2 ? 0x800 : 0x10000;
        if (point < minimum || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) {
            return false;
        }
    }
    return true;
}

Json::Value ParseObject(const drogon::HttpRequestPtr& request,
                        std::initializer_list<std::string_view> allowed_fields) {
    std::string content_type = request->getHeader("content-type");
    content_type = content_type.substr(0, content_type.find(';'));
    while (!content_type.empty() && std::isspace(static_cast<unsigned char>(content_type.back()))) {
        content_type.pop_back();
    }
    std::transform(content_type.begin(), content_type.end(), content_type.begin(),
                   [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    if (content_type != "application/json") {
        throw ApiError(415, "UNSUPPORTED_MEDIA_TYPE", "Content-Type must be application/json");
    }
    const auto input = request->body();
    if (input.size() > kMaxBodySize) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "JSON body exceeds 1 MiB");
    }
    if (!ValidUtf8(input)) {
        Invalid("JSON body must be valid UTF-8");
    }
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["allowComments"] = false;
    builder["allowTrailingCommas"] = false;
    builder["strictRoot"] = true;
    builder["failIfExtra"] = true;
    builder["rejectDupKeys"] = true;
    builder["stackLimit"] = 64;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value body;
    std::string errors;
    bool valid{};
    try {
        valid = reader->parse(input.data(), input.data() + input.size(), &body, &errors);
    } catch (const Json::Exception&) {
        Invalid("Request body must be a valid JSON object");
    }
    if (!valid || !body.isObject()) {
        Invalid("Request body must be a valid JSON object");
    }
    for (const auto& field : body.getMemberNames()) {
        if (std::find(allowed_fields.begin(), allowed_fields.end(), field) == allowed_fields.end()) {
            Invalid("Unknown request field: " + field);
        }
    }
    return body;
}

std::string RequiredString(const Json::Value& body, const char* name) {
    if (!body.isMember(name) || !body[name].isString()) {
        Invalid(std::string("Field must be a string: ") + name);
    }
    return body[name].asString();
}

std::optional<std::string> OptionalString(const Json::Value& body, const char* name) {
    if (!body.isMember(name)) {
        return std::nullopt;
    }
    return RequiredString(body, name);
}

std::optional<bool> OptionalBool(const Json::Value& body, const char* name) {
    if (!body.isMember(name)) {
        return std::nullopt;
    }
    if (!body[name].isBool()) {
        Invalid(std::string("Field must be a boolean: ") + name);
    }
    return body[name].asBool();
}

void RejectUnknown(const Json::Value& value, std::initializer_list<std::string_view> allowed) {
    for (const auto& field : value.getMemberNames()) {
        if (std::find(allowed.begin(), allowed.end(), field) == allowed.end()) {
            Invalid("Unknown request field: " + field);
        }
    }
}

CommitCommand ParseCommitCommand(const Json::Value& body) {
    CommitCommand command;
    command.branch = RequiredString(body, "branch");
    if (!body.isMember("expected_head_oid")) {
        Invalid("expected_head_oid is required; use null for a new branch");
    }
    if (body["expected_head_oid"].isNull()) {
        command.expected_head_oid = std::nullopt;
    } else if (body["expected_head_oid"].isString()) {
        command.expected_head_oid = body["expected_head_oid"].asString();
    } else {
        Invalid("expected_head_oid must be a string or null");
    }
    command.message = RequiredString(body, "message");
    if (!body.isMember("changes") || !body["changes"].isArray()) {
        Invalid("changes must be an array");
    }
    const auto& changes = body["changes"];
    if (changes.empty() || changes.size() > 100) {
        Invalid("changes must contain 1 to 100 items");
    }
    for (const auto& item : changes) {
        if (!item.isObject()) {
            Invalid("changes items must be objects");
        }
        const auto op = RequiredString(item, "op");
        CommitChange change;
        change.op = op;
        if (op == "upsert") {
            RejectUnknown(item, {"op", "path", "text", "content_base64"});
            change.path = RequiredString(item, "path");
            const bool has_text = item.isMember("text");
            const bool has_base64 = item.isMember("content_base64");
            if (has_text == has_base64) {
                Invalid("upsert requires exactly one of text or content_base64");
            }
            if (has_text) {
                if (!item["text"].isString()) {
                    Invalid("text must be a string");
                }
                change.content = item["text"].asString();
                if (!ValidUtf8(change.content)) {
                    Invalid("text must be valid UTF-8");
                }
            } else {
                if (!item["content_base64"].isString()) {
                    Invalid("content_base64 must be a string");
                }
                const auto decoded = platform::Base64Decode(item["content_base64"].asString());
                if (!decoded) {
                    Invalid("content_base64 is not valid base64");
                }
                change.content = std::move(*decoded);
            }
        } else if (op == "delete") {
            RejectUnknown(item, {"op", "path"});
            change.path = RequiredString(item, "path");
        } else if (op == "rename") {
            RejectUnknown(item, {"op", "from", "to"});
            change.from = RequiredString(item, "from");
            change.path = RequiredString(item, "to");
        } else {
            Invalid("op must be upsert, delete or rename");
        }
        command.changes.push_back(std::move(change));
    }
    return command;
}

std::string Token(const drogon::HttpRequestPtr& request) {
    const std::string& header = request->getHeader("authorization");
    constexpr std::string_view prefix = "Bearer ";
    if (header.size() <= prefix.size() || header.compare(0, prefix.size(), prefix) != 0) {
        throw ApiError(401, "UNAUTHENTICATED", "A Bearer token is required");
    }
    std::string token = header.substr(prefix.size());
    if (token.size() > 512 || std::any_of(token.begin(), token.end(), [](unsigned char value) {
            return std::isspace(value) != 0;
        })) {
        throw ApiError(401, "UNAUTHENTICATED", "Invalid Bearer token");
    }
    return token;
}

std::int64_t Version(const drogon::HttpRequestPtr& request) {
    const std::string& value = request->getHeader("if-match");
    if (value.empty()) {
        throw ApiError(428, "PRECONDITION_REQUIRED", "If-Match is required");
    }
    if (value.size() < 4 || value.front() != '"' || value[1] != 'v' ||
        value[2] == '0' || value.back() != '"') {
        Invalid("If-Match must contain one version ETag");
    }
    std::int64_t version{};
    const char* begin = value.data() + 2;
    const char* end = value.data() + value.size() - 1;
    const auto [position, error] = std::from_chars(begin, end, version);
    if (error != std::errc{} || position != end || version < 1 ||
        version == std::numeric_limits<std::int64_t>::max()) {
        Invalid("Invalid If-Match version");
    }
    return version;
}

bool IsUuid(std::string_view id) {
    if (id.size() != 36) {
        return false;
    }
    for (std::size_t index = 0; index < id.size(); ++index) {
        if (index == 8 || index == 13 || index == 18 || index == 23) {
            if (id[index] != '-') {
                return false;
            }
        } else if (std::isxdigit(static_cast<unsigned char>(id[index])) == 0) {
            return false;
        }
    }
    return true;
}

int Limit(const drogon::HttpRequestPtr& request,
          std::initializer_list<std::string_view> extra_allowed) {
    const auto& parameters = request->getParameters();
    for (const auto& [name, value] : parameters) {
        if (name != "limit" && name != "cursor" &&
            std::find(extra_allowed.begin(), extra_allowed.end(), name) == extra_allowed.end()) {
            Invalid("Unknown query parameter: " + name);
        }
    }
    auto iterator = parameters.find("limit");
    if (iterator == parameters.end()) {
        return 50;
    }
    const auto& value = iterator->second;
    int limit{};
    const auto [position, error] = std::from_chars(value.data(), value.data() + value.size(), limit);
    if (error != std::errc{} || position != value.data() + value.size() || limit < 1 || limit > 200) {
        Invalid("limit must be an integer from 1 to 200");
    }
    return limit;
}

std::optional<std::string> Cursor(const drogon::HttpRequestPtr& request) {
    const auto& parameters = request->getParameters();
    const auto iterator = parameters.find("cursor");
    if (iterator == parameters.end()) {
        return std::nullopt;
    }
    if (!IsUuid(iterator->second)) {
        Invalid("cursor must be a UUID");
    }
    return iterator->second;
}

std::map<std::string, std::string> QueryParams(const drogon::HttpRequestPtr& request,
                                               std::initializer_list<std::string_view> allowed) {
    std::map<std::string, std::string> values;
    for (const auto& [name, value] : request->getParameters()) {
        if (std::find(allowed.begin(), allowed.end(), name) == allowed.end()) {
            Invalid("Unknown query parameter: " + name);
        }
        if (!values.emplace(name, value).second) {
            Invalid("Duplicate query parameter: " + name);
        }
    }
    return values;
}

std::int64_t IntegerParam(const std::map<std::string, std::string>& query, const char* name,
                          std::int64_t fallback, std::int64_t minimum, std::int64_t maximum) {
    const auto iterator = query.find(name);
    if (iterator == query.end()) return fallback;
    std::int64_t value{};
    const auto& text = iterator->second;
    const auto [position, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || position != text.data() + text.size() ||
        value < minimum || value > maximum) {
        Invalid(std::string(name) + " is out of range");
    }
    return value;
}

std::optional<std::string> QueryString(const std::map<std::string, std::string>& query,
                                       const char* name) {
    const auto iterator = query.find(name);
    if (iterator == query.end()) return std::nullopt;
    return iterator->second;
}

std::vector<std::string> PathParts(std::string_view path) {
    std::vector<std::string> parts;
    std::size_t start = !path.empty() && path.front() == '/' ? 1 : 0;
    for (;;) {
        const auto end = path.find('/', start);
        parts.emplace_back(path.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) {
            return parts;
        }
        start = end + 1;
    }
}

drogon::HttpResponsePtr DispatchImpl(Application& application,
                                  const drogon::HttpRequestPtr& request,
                                  const std::string& request_id) {
    const auto& path = request->path();
    const auto method = request->method();
    if (path == "/metrics" && method == drogon::Get) {
        auto response = drogon::HttpResponse::newHttpResponse();
        response->setContentTypeString("text/plain; version=0.0.4; charset=utf-8");
        response->addHeader("X-Request-Id", request_id);
        response->addHeader("Cache-Control", "no-store");
        response->setBody(platform::PrometheusMetrics());
        return response;
    }
    if (path == "/api/v1/audit" && method == drogon::Get) {
        // Authenticate before parsing so even malformed audit queries remain private.
        const auto token = Token(request);
        const auto actor = application.Authenticate(token);
        if (!actor.is_admin) throw ApiError(403, "PERMISSION_DENIED", "Administrator permission required");
        const auto parameters = QueryParams(request, {"limit", "cursor", "actor", "action", "outcome", "target"});
        AuditQuery query;
        query.limit = static_cast<int>(IntegerParam(parameters, "limit", 50, 1, 200));
        query.cursor = QueryString(parameters, "cursor");
        query.actor = QueryString(parameters, "actor");
        query.action = QueryString(parameters, "action");
        query.outcome = QueryString(parameters, "outcome");
        query.target = QueryString(parameters, "target");
        const auto page = application.ListAudit(token, query);
        Json::Value body(Json::objectValue);
        body["items"] = Json::Value(Json::arrayValue);
        for (const auto& event : page.items) {
            Json::Value item(Json::objectValue);
            item["sequence"] = Json::Int64(event.sequence);
            item["id"] = event.id;
            item["request_id"] = event.request_id;
            item["actor_id"] = event.actor_id;
            item["action"] = event.action;
            item["outcome"] = event.outcome;
            item["target"] = event.target;
            item["occurred_at"] = platform::FormatTime(event.occurred_at);
            body["items"].append(item);
        }
        body["next_cursor"] = page.next_cursor ? Json::Value(*page.next_cursor) : Json::Value(Json::nullValue);
        return JsonResponse(body, 200, request_id);
    }
    if (std::string_view(path).rfind("/git/", 0) == 0) {
        return DispatchGit(application, request, request_id);
    }
    if (method == drogon::Post && IsAttachmentUploadPath(path)) {
        if (const auto response = DispatchAttachmentRoutes(
                application, request, request_id, path, PathParts(path))) {
            return *response;
        }
    }
    if (method == drogon::Post && IsJobUploadPath(path)) {
        if (const auto response = DispatchJobRoutes(
                application, request, request_id, path, PathParts(path))) {
            return *response;
        }
    }
    if (method == drogon::Patch) {
        const auto parts = PathParts(path);
        if (parts.size() == 7 && parts[2] == "repositories" && IsUuid(parts[3]) &&
            parts[4] == "attachments" && parts[5] == "uploads" && IsUuid(parts[6])) {
            if (const auto response = DispatchAttachmentRoutes(application, request, request_id, path, parts)) {
                return *response;
            }
        }
    }
    if (request->body().size() > kMaxBodySize) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "JSON body exceeds 1 MiB");
    }
    if (const auto response = DispatchAttachmentRoutes(
            application, request, request_id, path, PathParts(path))) {
        return *response;
    }
    if (path == "/health/live" && method == drogon::Get) {
        return LivenessResponse(request_id);
    }
    if (path == "/health/ready" && method == drogon::Get) {
        const auto ready = application.Ready();
        const bool healthy = ready.database && ready.fts5 && ready.initialized;
        Json::Value body(Json::objectValue);
        body["status"] = healthy ? "ready" : "not_ready";
        body["database"] = ready.database;
        body["fts5"] = ready.fts5;
        body["initialized"] = ready.initialized;
        body["git"] = ready.git;
        return JsonResponse(body, healthy ? 200 : 503, request_id);
    }
    if (path == "/api/v1/auth/login" && method == drogon::Post) {
        const auto body = ParseObject(request, {"username", "password"});
        const auto login = application.Login(RequiredString(body, "username"), RequiredString(body, "password"));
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
    const auto parts = PathParts(path);
    if (const auto response = DispatchJobRoutes(
            application, request, request_id, path, parts)) {
        return *response;
    }
    if (const auto response = DispatchAgentRoutes(
            application, request, request_id, path, parts)) {
        return *response;
    }
    if (const auto response = DispatchIdentityRoutes(
            application, request, request_id, path, parts)) {
        return *response;
    }
    if (const auto response = DispatchSshRoutes(
            application, request, request_id, parts)) {
        return *response;
    }
    if (const auto response = DispatchDeploymentRoutes(
            application, request, request_id, parts)) {
        return *response;
    }
    if (const auto response = DispatchProjectRoutes(
            application, request, request_id, path, parts)) {
        return *response;
    }
    if (parts.size() >= 4 && parts[0] == "api" && parts[1] == "v1") {
        const auto& resource = parts[2];
        const auto& id = parts[3];
        if (const auto response = DispatchRepositoryRoutes(
                application, request, request_id, parts, resource, id)) {
            return *response;
        }
    }
    throw ApiError(404, "NOT_FOUND", "Route not found");
}


drogon::HttpResponsePtr Dispatch(Application& application,
                                  const drogon::HttpRequestPtr& request,
                                  const std::string& request_id) {
    return DispatchImpl(application, request, request_id);
}

}  // namespace hub::transport
