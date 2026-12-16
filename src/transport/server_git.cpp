#include "transport/server_git.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string_view>

namespace hub::transport {
namespace {

constexpr std::size_t kMaxGitBodySize = 128ULL * 1024 * 1024;

std::optional<std::string> Base64Decode(std::string_view input) {
    const auto value = [](char byte) -> int {
        if (byte >= 'A' && byte <= 'Z') return byte - 'A';
        if (byte >= 'a' && byte <= 'z') return byte - 'a' + 26;
        if (byte >= '0' && byte <= '9') return byte - '0' + 52;
        if (byte == '+') return 62;
        if (byte == '/') return 63;
        return -1;
    };
    std::string output;
    std::uint32_t accumulator{};
    int bits{};
    for (const char byte : input) {
        if (byte == '=') break;
        const int decoded = value(byte);
        if (decoded < 0) return std::nullopt;
        accumulator = (accumulator << 6) | static_cast<std::uint32_t>(decoded);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(static_cast<char>((accumulator >> bits) & 0xff));
        }
    }
    return output;
}

std::optional<std::string> BasicToken(const drogon::HttpRequestPtr& request) {
    const std::string& header = request->getHeader("authorization");
    constexpr std::string_view prefix = "basic ";
    if (header.size() <= prefix.size()) return std::nullopt;
    std::string scheme = header.substr(0, prefix.size());
    std::transform(scheme.begin(), scheme.end(), scheme.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    if (scheme != "basic ") return std::nullopt;
    const auto decoded = Base64Decode(std::string_view(header).substr(prefix.size()));
    if (!decoded) return std::nullopt;
    const auto separator = decoded->find(':');
    if (separator == std::string::npos) return std::nullopt;
    return decoded->substr(separator + 1);
}

drogon::HttpResponsePtr BasicChallenge(const std::string& request_id) {
    auto response = drogon::HttpResponse::newHttpResponse();
    response->setStatusCode(drogon::k401Unauthorized);
    response->setContentTypeString("text/plain");
    response->addHeader("WWW-Authenticate", "Basic realm=\"hub\"");
    response->addHeader("X-Request-Id", request_id);
    response->setBody("Authentication required\n");
    return response;
}

bool IsUuid(std::string_view id) {
    if (id.size() != 36) return false;
    for (std::size_t index = 0; index < id.size(); ++index) {
        if (index == 8 || index == 13 || index == 18 || index == 23) {
            if (id[index] != '-') return false;
        } else if (std::isxdigit(static_cast<unsigned char>(id[index])) == 0) {
            return false;
        }
    }
    return true;
}

bool SameHeader(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (std::tolower(static_cast<unsigned char>(left[index])) !=
            std::tolower(static_cast<unsigned char>(right[index]))) {
            return false;
        }
    }
    return true;
}

}

drogon::HttpResponsePtr DispatchGit(Application& application,
                                     const drogon::HttpRequestPtr& request,
                                     const std::string& request_id) {
    const std::string_view path = request->path();
    const auto rest = path.substr(5);
    const auto slash = rest.find('/');
    if (slash == std::string_view::npos || rest.size() - slash < 2) {
        throw ApiError(404, "NOT_FOUND", "Git route not found");
    }
    const auto name = rest.substr(0, slash);
    if (name.size() != 40 || name.substr(36) != ".git" || !IsUuid(name.substr(0, 36))) {
        throw ApiError(404, "NOT_FOUND", "Git route not found");
    }
    const std::string id(name.substr(0, 36));
    const auto suffix = rest.substr(slash);
    const auto method = request->method();
    bool write{};
    if (method == drogon::Get && suffix == "/info/refs") {
        const auto& service = request->getParameter("service");
        if (service == "git-receive-pack") {
            write = true;
        } else if (service != "git-upload-pack") {
            throw ApiError(404, "NOT_FOUND", "Git route not found");
        }
    } else if (method == drogon::Post && suffix == "/git-upload-pack") {
        write = false;
    } else if (method == drogon::Post && suffix == "/git-receive-pack") {
        write = true;
    } else {
        throw ApiError(404, "NOT_FOUND", "Git route not found");
    }
    if (request->body().size() > kMaxGitBodySize) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "Git request exceeds 128 MiB");
    }
    const auto token = BasicToken(request);
    if (!token) return BasicChallenge(request_id);
    repository::GitHttpRequest git_request;
    git_request.method = method == drogon::Get ? "GET" : "POST";
    git_request.path_info = "/" + id + ".git" + std::string(suffix);
    git_request.query = request->query();
    git_request.content_type = request->getHeader("content-type");
    git_request.git_protocol = request->getHeader("git-protocol");
    git_request.remote_address = request->peerAddr().toIp();
    git_request.body = request->body();
    git_request.request_id = request_id;
    repository::GitHttpResponse result;
    try {
        result = application.ServeGit(*token, id, write, git_request);
    } catch (const ApiError& error) {
        if (error.status() == 401) return BasicChallenge(request_id);
        throw;
    }
    auto response = drogon::HttpResponse::newStreamResponse(result.read_body);
    response->setStatusCode(static_cast<drogon::HttpStatusCode>(result.status));
    std::string content_type = "application/octet-stream";
    for (auto& [name, value] : result.headers) {
        if (SameHeader(name, "Content-Type")) {
            content_type = value;
            continue;
        }
        response->addHeader(name, value);
    }
    response->setContentTypeString(content_type);
    // Use our measured length, never the backend's untrusted framing headers.
    response->addHeader("Content-Length", std::to_string(result.body_size));
    response->addHeader("X-Request-Id", request_id);
    return response;
}

}
