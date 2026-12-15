#pragma once

#include "cli_config.hpp"

#include <drogon/HttpClient.h>
#include <json/json.h>
#include <trantor/net/EventLoopThread.h>

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hub::cli {

struct Url {
    std::string scheme;
    std::string host;
    std::uint16_t port{};
    std::string prefix;
};

struct Globals {
    std::optional<std::string> server;
    std::optional<std::string> token;
    std::optional<std::string> config;
    bool json{};
    bool help{};
    int timeout{30};
};

struct Args {
    std::vector<std::string> positional;
    std::map<std::string, std::string> options;
    std::set<std::string> flags;

    bool Has(const char* name) const;
    bool Flag(const char* name) const;
    std::string Get(const char* name) const;
    std::string Require(const char* name) const;
};

struct ApiResponse {
    int status{};
    std::string body;
    std::string etag;
};

bool DefaultPort(const Url& url);
std::string Origin(const Url& url);
Url ParseUrl(const std::string& text);
std::string PercentEncode(std::string_view value);
std::string WithQuery(const std::string& path,
                      const std::vector<std::pair<std::string, std::string>>& parameters);

std::int64_t ParseInt(const std::string& text, const char* name, std::int64_t minimum,
                      std::int64_t maximum);
bool ParseBool(const std::string& text, const char* name);
Args ParseArgs(const std::vector<std::string>& tokens, std::size_t start,
               std::initializer_list<const char*> value_options,
               std::initializer_list<const char*> flag_options);
void ExpectPositionals(const Args& args, std::size_t count, const char* usage);
std::optional<std::int64_t> VersionOption(const Args& args);
std::string ReadPassword();

[[noreturn]] void Usage(const std::string& message);
int ExitCodeForStatus(int status);

class Api {
  public:
    Api(const Globals& globals, const Config& config, bool authenticated);

    const Url& base() const;
    std::string GitUrl(const std::string& clone_url, bool with_token) const;
    ApiResponse Request(const std::string& method, const std::string& path,
                        const Json::Value* body = nullptr,
                        std::initializer_list<int> accepted = {200}, std::string* etag = nullptr,
                        const std::map<std::string, std::string>& headers = {});
    ApiResponse Send(const std::string& method, const std::string& path, const std::string& body,
                     const std::string& content_type,
                     std::initializer_list<int> accepted = {200});

  private:
    ApiResponse Execute(const drogon::HttpRequestPtr& request,
                        std::initializer_list<int> accepted, std::string* etag);
    void EnsureTransport();
    [[noreturn]] static void ThrowApiError(const ApiResponse& response);

    const Globals& globals_;
    Url base_;
    std::string token_;
    bool from_config_{};
    std::unique_ptr<trantor::EventLoopThread> loop_;
    drogon::HttpClientPtr client_;
};

void OutputRaw(const ApiResponse& response);
Json::Value ParseBody(const ApiResponse& response);
void PrintObject(const Json::Value& value);
void OutputObject(const Globals& globals, const ApiResponse& response);
std::string EtagVersionText(const std::string& etag);
std::string ResolveEtag(Api& api, const Args& args, const std::string& route);

}  // namespace hub::cli
