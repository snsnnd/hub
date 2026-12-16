#pragma once

#include "contracts/models.hpp"

#include <drogon/drogon.h>
#include <json/value.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hub {
class Application;
}

namespace hub::transport {

constexpr std::size_t kMaxTransportBodySize = 128 * 1024 * 1024;
constexpr std::size_t kMaxMemoryBodySize = 4 * 1024 * 1024;   // Cap per-request RAM buffer at 4 MiB
constexpr std::size_t kMaxChunkBodySize = 8 * 1024 * 1024;    // Max single chunk size for resumable upload

drogon::HttpResponsePtr JsonResponse(const Json::Value& value, int status,
                                     const std::string& request_id);
drogon::HttpResponsePtr ErrorResponse(int status, const std::string& code,
                                      const std::string& message,
                                      const std::string& request_id);
drogon::HttpResponsePtr LivenessResponse(const std::string& request_id);
drogon::HttpResponsePtr Dispatch(Application& application,
                                  const drogon::HttpRequestPtr& request,
                                  const std::string& request_id);

[[noreturn]] void Invalid(const std::string& message);
Json::Value ParseObject(const drogon::HttpRequestPtr& request,
                        std::initializer_list<std::string_view> allowed_fields);
std::string RequiredString(const Json::Value& body, const char* name);
std::optional<std::string> OptionalString(const Json::Value& body, const char* name);
std::optional<bool> OptionalBool(const Json::Value& body, const char* name);
CommitCommand ParseCommitCommand(const Json::Value& body);

std::string Token(const drogon::HttpRequestPtr& request);
std::int64_t Version(const drogon::HttpRequestPtr& request);
bool IsUuid(std::string_view id);
int Limit(const drogon::HttpRequestPtr& request,
          std::initializer_list<std::string_view> extra_allowed = {});
std::optional<std::string> Cursor(const drogon::HttpRequestPtr& request);
std::map<std::string, std::string> QueryParams(
    const drogon::HttpRequestPtr& request,
    std::initializer_list<std::string_view> allowed);
std::int64_t IntegerParam(const std::map<std::string, std::string>& query, const char* name,
                          std::int64_t fallback, std::int64_t minimum,
                          std::int64_t maximum);
std::optional<std::string> QueryString(const std::map<std::string, std::string>& query,
                                       const char* name);
std::vector<std::string> PathParts(std::string_view path);
drogon::HttpResponsePtr NoContent(const std::string& request_id);

template<typename Entity>
std::string Etag(const Entity& entity) {
    return "\"v" + std::to_string(entity.version) + "\"";
}

template<typename Entity, typename Serializer>
drogon::HttpResponsePtr EntityResponse(const Entity& entity, Serializer serialize,
                                        int status, const std::string& request_id) {
    auto response = JsonResponse(serialize(entity), status, request_id);
    response->addHeader("ETag", Etag(entity));
    return response;
}

template<typename PageType, typename Serializer>
Json::Value PageJson(const PageType& page, Serializer serialize) {
    Json::Value body(Json::objectValue);
    body["items"] = Json::Value(Json::arrayValue);
    for (const auto& item : page.items) {
        body["items"].append(serialize(item));
    }
    body["next_cursor"] = page.next_cursor ? Json::Value(*page.next_cursor) : Json::Value();
    return body;
}

std::optional<drogon::HttpResponsePtr> DispatchAuthRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path);
bool IsAttachmentUploadPath(std::string_view path);
std::optional<drogon::HttpResponsePtr> DispatchAttachmentRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts);
std::optional<drogon::HttpResponsePtr> DispatchRepositoryRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::vector<std::string>& parts,
    const std::string& resource, const std::string& id);
bool IsJobUploadPath(std::string_view path);
std::optional<drogon::HttpResponsePtr> DispatchJobRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts);
std::optional<drogon::HttpResponsePtr> DispatchAgentRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts);
std::optional<drogon::HttpResponsePtr> DispatchIdentityRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts);
std::optional<drogon::HttpResponsePtr> DispatchProjectRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts);
std::optional<drogon::HttpResponsePtr> DispatchDeploymentRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::vector<std::string>& parts);
std::optional<drogon::HttpResponsePtr> DispatchSshRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::vector<std::string>& parts);

}  // namespace hub::transport
