#include "commands.hpp"
#include "../cli_error.hpp"
#include "../cli_output.hpp"
#include "../cli_payload.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace hub::cli::commands {
using namespace hub::cli;

namespace {

std::string EnvironmentRoute(const std::string& environment_id) {
    return "/api/v1/environments/" + PercentEncode(environment_id);
}

std::string ReadPublicKey(const std::string& path) {
    std::string content;
    if (path == "-") {
        content.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
    } else {
        content = ReadFileBytes(path);
    }
    while (!content.empty() && (content.back() == '\n' || content.back() == '\r')) {
        content.pop_back();
    }
    if (content.empty()) {
        Usage("SSH public key is empty");
    }
    return content;
}

ApiResponse ConditionalRequest(Api& api, const std::string& method, const std::string& route,
                               const Json::Value* body, std::initializer_list<int> accepted,
                               const std::string& etag) {
    try {
        return api.Request(method, route, body, accepted, nullptr, {{"if-match", etag}});
    } catch (const CliError& error) {
        if (error.code == "PRECONDITION_REQUIRED") {
            throw CliError(5, error.code,
                           "Server requires If-Match; pass --version N or re-read the SSH "
                           "configuration before retrying",
                           error.request_id);
        }
        throw;
    }
}

int SshCa(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    Args args = ParseArgs(tokens, 2, {}, {});
    ExpectPositionals(args, 0, "hub-cli ssh ca");
    Api api(globals, config, true);
    const ApiResponse response = api.Request("GET", "/api/v1/ssh/ca");
    if (globals.json) {
        OutputRaw(response);
        return 0;
    }
    const Json::Value payload = ParseBody(response);
    std::cout << "public_key: " << Render(payload["public_key"]) << '\n';
    std::cout << "fingerprint: " << Render(payload["fingerprint"]) << '\n';
    return 0;
}

int SshConfig(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 2 ? tokens[2] : "";
    if (action == "get") {
        Args args = ParseArgs(tokens, 3, {}, {});
        ExpectPositionals(args, 1, "hub-cli ssh config get <environment-id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request("GET", EnvironmentRoute(args.positional[0]) + "/ssh"));
        return 0;
    }
    if (action == "create") {
        Args args = ParseArgs(tokens, 3, {"host", "port", "user"}, {"disabled"});
        ExpectPositionals(args, 1,
                          "hub-cli ssh config create <environment-id> --host H [--port N] "
                          "--user U [--disabled]");
        Json::Value body = Object();
        body["host"] = args.Require("host");
        body["username"] = args.Require("user");
        if (args.Has("port")) {
            body["port"] = Json::Int64(ParseInt(args.Get("port"), "port", 1, 65535));
        }
        body["enabled"] = !args.Flag("disabled");
        Api api(globals, config, true);
        OutputObject(globals,
                     api.Request("POST", EnvironmentRoute(args.positional[0]) + "/ssh", &body, {201}));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(tokens, 3, {"host", "port", "user", "enabled", "version"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli ssh config update <environment-id> [--host H] [--port N] "
                          "[--user U] [--enabled true|false] [--version N]");
        Json::Value body = Object();
        if (args.Has("host")) {
            body["host"] = args.Get("host");
        }
        if (args.Has("port")) {
            body["port"] = Json::Int64(ParseInt(args.Get("port"), "port", 1, 65535));
        }
        if (args.Has("user")) {
            body["username"] = args.Get("user");
        }
        if (args.Has("enabled")) {
            body["enabled"] = ParseBool(args.Get("enabled"), "enabled");
        }
        if (body.size() == 0) {
            Usage("Provide at least one of --host, --port, --user, --enabled");
        }
        Api api(globals, config, true);
        const std::string route = EnvironmentRoute(args.positional[0]) + "/ssh";
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals, ConditionalRequest(api, "PATCH", route, &body, {200}, etag));
        return 0;
    }
    if (action == "delete") {
        Args args = ParseArgs(tokens, 3, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli ssh config delete <environment-id> [--version N]");
        Api api(globals, config, true);
        const std::string route = EnvironmentRoute(args.positional[0]) + "/ssh";
        const std::string etag = ResolveEtag(api, args, route);
        ConditionalRequest(api, "DELETE", route, nullptr, {204}, etag);
        if (!globals.json) {
            std::cout << "deleted: " << args.positional[0] << '\n';
        }
        return 0;
    }
    Usage("Usage: hub-cli ssh config <get|create|update|delete> ...");
}

int SshCertificate(Globals& globals, const Config& config,
                   const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 2 ? tokens[2] : "";
    if (action == "issue") {
        Args args = ParseArgs(tokens, 3, {"public-key", "ttl", "output"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli ssh certificate issue <environment-id> --public-key PATH "
                          "[--ttl N] [--output PATH]");
        const std::string public_key = ReadPublicKey(args.Require("public-key"));
        const std::int64_t ttl = args.Has("ttl")
                                     ? ParseInt(args.Get("ttl"), "ttl", 1, 1800)
                                     : 600;
        Json::Value body = Object();
        body["public_key"] = public_key;
        body["ttl_seconds"] = Json::Int64(ttl);
        Api api(globals, config, true);
        const ApiResponse response =
            api.Request("POST", EnvironmentRoute(args.positional[0]) + "/ssh/certificates", &body,
                        {201});
        if (args.Has("output")) {
            const Json::Value payload = ParseBody(response);
            const std::string certificate = payload["certificate"].asString();
            if (certificate.empty()) {
                throw CliError(1, "BAD_RESPONSE", "Server response has no certificate");
            }
            std::ofstream output(args.Get("output"), std::ios::binary | std::ios::trunc);
            if (!output) {
                throw CliError(1, "IO", "Cannot write file: " + args.Get("output"));
            }
            output << certificate << '\n';
            if (!output) {
                throw CliError(1, "IO", "Cannot write file: " + args.Get("output"));
            }
            return 0;
        }
        if (globals.json) {
            OutputRaw(response);
        } else {
            std::cout << PrettyJson(ParseBody(response)) << '\n';
        }
        return 0;
    }
    if (action == "list") {
        Args args = ParseArgs(tokens, 3, {"limit", "cursor"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli ssh certificate list <environment-id> [--limit N] [--cursor C]");
        if (args.Has("limit")) {
            ParseInt(args.Get("limit"), "limit", 1, 200);
        }
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET",
            WithQuery(EnvironmentRoute(args.positional[0]) + "/ssh/certificates",
                      {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({Cell("id"), Cell("serial"), Cell("key_id"), Cell("principal"),
                    Cell("public_key_fingerprint"), Cell("valid_after"), Cell("valid_before"),
                    Cell("issued_by_id"), Cell("created_at")},
                   page["items"]);
        PrintPaging(page, "next_cursor");
        return 0;
    }
    Usage("Usage: hub-cli ssh certificate <issue|list> ...");
}

} // namespace

int SshCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "ca") return SshCa(globals, config, tokens);
    if (action == "config") return SshConfig(globals, config, tokens);
    if (action == "certificate") return SshCertificate(globals, config, tokens);
    Usage("Usage: hub-cli ssh <ca|config|certificate> ...");
}

} // namespace hub::cli::commands
