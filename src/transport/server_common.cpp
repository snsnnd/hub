#include "transport/server_internal.hpp"

#include <drogon/drogon.h>

namespace hub::transport {

drogon::HttpResponsePtr JsonResponse(const Json::Value& value, int status,
                                     const std::string& request_id) {
    auto response = drogon::HttpResponse::newHttpJsonResponse(value);
    response->setStatusCode(static_cast<drogon::HttpStatusCode>(status));
    response->addHeader("X-Request-Id", request_id);
    response->addHeader("Cache-Control", "no-store");
    return response;
}

drogon::HttpResponsePtr ErrorResponse(int status, const std::string& code,
                                      const std::string& message,
                                      const std::string& request_id) {
    Json::Value body(Json::objectValue);
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    body["error"]["request_id"] = request_id;
    body["error"]["details"] = Json::Value(Json::objectValue);
    auto response = JsonResponse(body, status, request_id);
    if (status == 401) {
        response->addHeader("WWW-Authenticate", "Bearer");
    }
    if (status == 429) {
        response->addHeader("Retry-After", "1");
    }
    return response;
}

}  // namespace hub::transport
