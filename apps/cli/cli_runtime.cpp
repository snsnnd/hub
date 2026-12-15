#include "cli_runtime.hpp"

#include "cli_error.hpp"
#include "cli_output.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include <trantor/net/EventLoopThread.h>

namespace hub::cli {

namespace {

drogon::HttpMethod ToMethod(const std::string& method) {
    if (method == "GET") return drogon::Get;
    if (method == "POST") return drogon::Post;
    if (method == "PUT") return drogon::Put;
    if (method == "PATCH") return drogon::Patch;
    if (method == "DELETE") return drogon::Delete;
    throw CliError(1, "INTERNAL", "Unsupported HTTP method");
}

std::string ResolveServer(const Globals& globals, const Config& config) {
    if (globals.server.has_value()) {
        return *globals.server;
    }
    if (const char* value = std::getenv("HUB_URL"); value != nullptr && *value != '\0') {
        return value;
    }
    if (!config.server_url.empty()) {
        return config.server_url;
    }
    Usage("No server URL; pass --server URL or run 'hub-cli auth login'");
}

}  // namespace

[[noreturn]] void Usage(const std::string& message) {
    throw CliError(2, "USAGE", message);
}

int ExitCodeForStatus(int status) {
    if (status == 401) return 3;
    if (status == 404) return 4;
    if (status == 409 || status == 412 || status == 428) return 5;
    if (status >= 400 && status < 500) return 6;
    return 1;
}

bool DefaultPort(const Url& url) {
    return (url.scheme == "http" && url.port == 80) || (url.scheme == "https" && url.port == 443);
}

std::string Origin(const Url& url) {
    return url.scheme + "://" + url.host + (DefaultPort(url) ? "" : ":" + std::to_string(url.port));
}

Url ParseUrl(const std::string& text) {
    std::string work = text;
    if (work.find("://") == std::string::npos) {
        work = "http://" + work;
    }
    Url url;
    const auto scheme_end = work.find("://");
    url.scheme = work.substr(0, scheme_end);
    std::transform(url.scheme.begin(), url.scheme.end(), url.scheme.begin(),
                   [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    if (url.scheme != "http" && url.scheme != "https") {
        Usage("Server URL must use http or https");
    }
    std::string rest = work.substr(scheme_end + 3);
    const auto slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    url.prefix = slash == std::string::npos ? "" : rest.substr(slash);
    while (url.prefix.size() > 1 && url.prefix.back() == '/') {
        url.prefix.pop_back();
    }
    if (url.prefix == "/") {
        url.prefix.clear();
    }
    if (!authority.empty() && authority.front() == '[') {
        const auto closing = authority.find(']');
        if (closing == std::string::npos) {
            Usage("Invalid IPv6 server URL");
        }
        url.host = authority.substr(0, closing + 1);
        rest = authority.substr(closing + 1);
        if (!rest.empty() && rest.front() == ':') {
            url.port = static_cast<std::uint16_t>(std::stoi(rest.substr(1)));
        }
    } else {
        const auto colon = authority.rfind(':');
        if (colon == std::string::npos) {
            url.host = authority;
        } else {
            url.host = authority.substr(0, colon);
            url.port = static_cast<std::uint16_t>(std::stoi(authority.substr(colon + 1)));
        }
    }
    if (url.host.empty()) {
        Usage("Server URL is missing a host");
    }
    if (url.port == 0) {
        url.port = url.scheme == "https" ? 443 : 80;
    }
    return url;
}

std::string PercentEncode(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string output;
    output.reserve(value.size());
    for (const unsigned char byte : value) {
        const bool unreserved = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
                                (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' ||
                                byte == '_' || byte == '~';
        if (unreserved) {
            output.push_back(static_cast<char>(byte));
        } else {
            output.push_back('%');
            output.push_back(kHex[byte >> 4]);
            output.push_back(kHex[byte & 0x0F]);
        }
    }
    return output;
}

std::string WithQuery(const std::string& path,
                      const std::vector<std::pair<std::string, std::string>>& parameters) {
    std::string output = path;
    bool first = true;
    for (const auto& [name, value] : parameters) {
        if (value.empty()) {
            continue;
        }
        output += first ? "?" : "&";
        output += PercentEncode(name) + "=" + PercentEncode(value);
        first = false;
    }
    return output;
}

bool Args::Has(const char* name) const { return options.find(name) != options.end(); }
bool Args::Flag(const char* name) const { return flags.find(name) != flags.end(); }
std::string Args::Get(const char* name) const {
    const auto iterator = options.find(name);
    return iterator == options.end() ? std::string{} : iterator->second;
}
std::string Args::Require(const char* name) const {
    const auto iterator = options.find(name);
    if (iterator == options.end() || iterator->second.empty()) {
        Usage(std::string("Missing --") + name);
    }
    return iterator->second;
}

std::int64_t ParseInt(const std::string& text, const char* name, std::int64_t minimum,
                      std::int64_t maximum) {
    std::int64_t value{};
    const auto [position, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || position != text.data() + text.size() || value < minimum ||
        value > maximum) {
        Usage(std::string("--") + name + " must be between " + std::to_string(minimum) + " and " +
              std::to_string(maximum));
    }
    return value;
}

bool ParseBool(const std::string& text, const char* name) {
    if (text == "true") return true;
    if (text == "false") return false;
    Usage(std::string("--") + name + " must be true or false");
}

Args ParseArgs(const std::vector<std::string>& tokens, std::size_t start,
               std::initializer_list<const char*> value_options,
               std::initializer_list<const char*> flag_options) {
    Args args;
    for (std::size_t index = start; index < tokens.size(); ++index) {
        const std::string& token = tokens[index];
        if (token.size() > 2 && token[0] == '-' && token[1] == '-') {
            const std::string name = token.substr(2);
            const bool wants_value = std::any_of(value_options.begin(), value_options.end(),
                                                 [&](const char* option) { return name == option; });
            if (wants_value) {
                if (index + 1 >= tokens.size()) Usage("Missing value for --" + name);
                args.options[name] = tokens[++index];
                continue;
            }
            const bool is_flag = std::any_of(flag_options.begin(), flag_options.end(),
                                             [&](const char* option) { return name == option; });
            if (is_flag) {
                args.flags.insert(name);
                continue;
            }
            Usage("Unknown option: --" + name);
        }
        args.positional.push_back(token);
    }
    return args;
}

void ExpectPositionals(const Args& args, std::size_t count, const char* usage) {
    if (args.positional.size() != count) Usage(std::string("Usage: ") + usage);
}

std::optional<std::int64_t> VersionOption(const Args& args) {
    if (!args.Has("version")) return std::nullopt;
    return ParseInt(args.Get("version"), "version", 1, 1000000000);
}

std::string ReadPassword() {
    std::string line;
    if (!std::getline(std::cin, line)) Usage("Password must be provided on stdin");
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) Usage("Password must not be empty");
    return line;
}

Api::Api(const Globals& globals, const Config& config, bool authenticated)
    : globals_(globals), base_(ParseUrl(ResolveServer(globals, config))) {
    if (!authenticated) return;
    if (globals.token.has_value()) {
        token_ = *globals.token;
    } else if (const char* value = std::getenv("HUB_TOKEN"); value != nullptr && *value != '\0') {
        token_ = value;
    } else {
        token_ = config.token;
        from_config_ = true;
    }
    if (token_.empty()) {
        throw CliError(3, "UNAUTHENTICATED", "No access token; run 'hub-cli auth login' or pass --token");
    }
    if (from_config_ && !config.token_expires_at.empty() && config.token_expires_at <= NowIso()) {
        throw CliError(3, "SESSION_EXPIRED", "Stored session expired; run 'hub-cli auth login'");
    }
}

const Url& Api::base() const { return base_; }

std::string Api::GitUrl(const std::string& clone_url, bool with_token) const {
    std::string url = Origin(base_);
    if (with_token) url.insert(url.find("://") + 3, "hub:" + token_ + "@");
    return url + base_.prefix + clone_url;
}

ApiResponse Api::Request(const std::string& method, const std::string& path, const Json::Value* body,
                         std::initializer_list<int> accepted, std::string* etag,
                         const std::map<std::string, std::string>& headers) {
    auto request = drogon::HttpRequest::newHttpRequest();
    request->setMethod(ToMethod(method));
    request->setPathEncode(false);
    request->setPath(path);
    request->addHeader("accept", "application/json");
    if (!token_.empty()) request->addHeader("authorization", "Bearer " + token_);
    for (const auto& [name, value] : headers) request->addHeader(name, value);
    if (body != nullptr) {
        request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        request->setBody(Serialize(*body));
    }
    return Execute(request, accepted, etag);
}

ApiResponse Api::Send(const std::string& method, const std::string& path, const std::string& body,
                      const std::string& content_type, std::initializer_list<int> accepted) {
    auto request = drogon::HttpRequest::newHttpRequest();
    request->setMethod(ToMethod(method));
    request->setPathEncode(false);
    request->setPath(path);
    request->addHeader("accept", "*/*");
    if (!token_.empty()) request->addHeader("authorization", "Bearer " + token_);
    if (!content_type.empty()) request->setContentTypeString(content_type);
    if (!body.empty()) request->setBody(body);
    return Execute(request, accepted, nullptr);
}

ApiResponse Api::Execute(const drogon::HttpRequestPtr& request, std::initializer_list<int> accepted,
                         std::string* etag) {
    EnsureTransport();
    auto [result, response] = client_->sendRequest(request, static_cast<double>(globals_.timeout));
    if (result != drogon::ReqResult::Ok || response == nullptr) {
        throw CliError(1, "NETWORK", "HTTP request failed: " + std::string(drogon::to_string_view(result)));
    }
    ApiResponse output;
    output.status = static_cast<int>(response->statusCode());
    output.body = std::string(response->body());
    output.etag = response->getHeader("etag");
    if (std::find(accepted.begin(), accepted.end(), output.status) == accepted.end()) ThrowApiError(output);
    if (etag != nullptr) *etag = output.etag;
    return output;
}

void Api::EnsureTransport() {
    if (client_ != nullptr) return;
    loop_ = std::make_unique<trantor::EventLoopThread>("hub-cli");
    loop_->run();
    client_ = drogon::HttpClient::newHttpClient(base_.host, base_.port, base_.scheme == "https",
                                                loop_->getLoop());
}

[[noreturn]] void Api::ThrowApiError(const ApiResponse& response) {
    std::string code = "HTTP_" + std::to_string(response.status);
    std::string message = "Request failed with status " + std::to_string(response.status);
    std::string request_id;
    if (!response.body.empty()) {
        try {
            const Json::Value payload = ParseJson(response.body, "error");
            if (payload.isObject() && payload["error"].isObject()) {
                const Json::Value& error = payload["error"];
                if (error["code"].isString()) code = error["code"].asString();
                if (error["message"].isString()) message = error["message"].asString();
                if (error["request_id"].isString()) request_id = error["request_id"].asString();
            }
        } catch (const CliError&) {
        }
    }
    if (response.status == 401 && message.find("auth login") == std::string::npos) {
        message += " (run 'hub-cli auth login')";
    }
    throw CliError(ExitCodeForStatus(response.status), code, message, request_id);
}

void OutputRaw(const ApiResponse& response) {
    if (response.body.empty()) return;
    std::cout << response.body;
    if (response.body.back() != '\n') std::cout << '\n';
}

Json::Value ParseBody(const ApiResponse& response) {
    if (response.body.empty()) return Json::Value();
    return ParseJson(response.body, "response");
}

void PrintObject(const Json::Value& value) {
    for (const auto& name : value.getMemberNames()) std::cout << name << ": " << Render(value[name]) << '\n';
}

void OutputObject(const Globals& globals, const ApiResponse& response) {
    if (globals.json) {
        OutputRaw(response);
        return;
    }
    if (!response.body.empty()) PrintObject(ParseBody(response));
}

std::string EtagVersionText(const std::string& etag) {
    if (etag.size() >= 4 && etag.front() == '"' && etag[1] == 'v' && etag.back() == '"') {
        return etag.substr(2, etag.size() - 3);
    }
    return "-";
}

std::string ResolveEtag(Api& api, const Args& args, const std::string& route) {
    if (const auto version = VersionOption(args); version.has_value()) {
        return "\"v" + std::to_string(*version) + "\"";
    }
    std::string etag;
    api.Request("GET", route, nullptr, {200}, &etag);
    if (etag.empty()) throw CliError(1, "BAD_RESPONSE", "Server response has no ETag");
    return etag;
}

}  // namespace hub::cli
