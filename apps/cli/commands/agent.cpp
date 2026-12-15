#include "commands.hpp"
#include "../cli_error.hpp"
#include "../cli_output.hpp"

#include <iostream>

namespace hub::cli::commands {
using namespace hub::cli;

namespace {

std::vector<std::string> SplitList(const std::string& text) {
    std::vector<std::string> values;
    std::size_t start{};
    for (;;) {
        const auto end = text.find(',', start);
        const auto value = text.substr(start, end == std::string::npos ? end : end - start);
        if (!value.empty()) values.push_back(value);
        if (end == std::string::npos) return values;
        start = end + 1;
    }
}

Json::Value StringList(const std::vector<std::string>& values) {
    Json::Value array(Json::arrayValue);
    for (const auto& value : values) array.append(value);
    return array;
}

void PrintAccounts(Globals& globals, const ApiResponse& response) {
    if (globals.json) {
        OutputRaw(response);
        return;
    }
    const Json::Value page = ParseBody(response);
    PrintTable({Cell("id"), Cell("name"), Cell("description"), Cell("active"), Cell("version"),
                Cell("created_at")},
               page["items"]);
    PrintPaging(page, "next_cursor");
}

void PrintTokens(Globals& globals, const ApiResponse& response) {
    if (globals.json) {
        OutputRaw(response);
        return;
    }
    const Json::Value page = ParseBody(response);
    PrintTable({Cell("id"), Cell("name"), Cell("expires_at"), Cell("revoked_at")}, page["items"]);
    PrintPaging(page, "next_cursor");
}

} // namespace

int ServiceAccountCommand(Globals& globals, const Config& config,
                          const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "create") {
        Args args = ParseArgs(tokens, 2, {"name", "description"}, {});
        ExpectPositionals(args, 0,
                          "hub-cli service-account create --name N [--description TEXT]");
        Json::Value body = Object();
        body["name"] = args.Require("name");
        if (args.Has("description")) body["description"] = args.Get("description");
        Api api(globals, config, true);
        OutputObject(globals, api.Request("POST", "/api/v1/service-accounts", &body, {201}));
        return 0;
    }
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 0, "hub-cli service-account list [--limit N] [--cursor C]");
        Api api(globals, config, true);
        PrintAccounts(globals, api.Request(
            "GET", WithQuery("/api/v1/service-accounts",
                             {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}})));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli service-account get <id>");
        Api api(globals, config, true);
        OutputObject(globals,
                     api.Request("GET", "/api/v1/service-accounts/" +
                                            PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(tokens, 2, {"name", "description", "active", "version"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli service-account update <id> [--name N] [--description TEXT] "
                          "[--active true|false] [--version N]");
        Json::Value body = Object();
        if (args.Has("name")) body["name"] = args.Require("name");
        if (args.Has("description")) body["description"] = args.Get("description");
        if (args.Has("active")) body["active"] = ParseBool(args.Get("active"), "active");
        if (body.size() == 0) Usage("Provide at least one of --name, --description, --active");
        Api api(globals, config, true);
        const std::string route = "/api/v1/service-accounts/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals,
                     api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}}));
        return 0;
    }
    if (action == "revoke-tokens") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli service-account revoke-tokens <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/service-accounts/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals, api.Request("POST", route + "/tokens/revoke", nullptr, {200}, nullptr,
                                          {{"if-match", etag}}));
        return 0;
    }
    if (action == "token") {
        const std::string token_action = tokens.size() > 2 ? tokens[2] : "";
        if (token_action == "create") {
            Args args = ParseArgs(tokens, 3, {"name", "scopes", "projects", "repos", "days"}, {});
            ExpectPositionals(
                args, 1,
                "hub-cli service-account token create <account> --name N --scopes S "
                "[--projects IDS] [--repos IDS] [--days N]");
            Json::Value body = Object();
            body["name"] = args.Require("name");
            body["scopes"] = StringList(SplitList(args.Require("scopes")));
            if (args.Has("projects")) body["project_ids"] = StringList(SplitList(args.Get("projects")));
            if (args.Has("repos")) body["repository_ids"] = StringList(SplitList(args.Get("repos")));
            body["expires_in_days"] = static_cast<Json::Int64>(
                ParseInt(args.Has("days") ? args.Get("days") : "7", "days", 1, 365));
            Api api(globals, config, true);
            OutputObject(globals, api.Request(
                "POST", "/api/v1/service-accounts/" + PercentEncode(args.positional[0]) + "/tokens",
                &body, {201}));
            return 0;
        }
        if (token_action == "list") {
            Args args = ParseArgs(tokens, 3, {"limit", "cursor"}, {});
            ExpectPositionals(args, 1,
                              "hub-cli service-account token list <account> [--limit N]");
            Api api(globals, config, true);
            PrintTokens(globals, api.Request(
                "GET", WithQuery("/api/v1/service-accounts/" +
                                     PercentEncode(args.positional[0]) + "/tokens",
                                 {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}})));
            return 0;
        }
        if (token_action == "rotate") {
            Args args = ParseArgs(tokens, 3, {"version"}, {});
            ExpectPositionals(args, 2,
                              "hub-cli service-account token rotate <account> <token> [--version N]");
            Api api(globals, config, true);
            const std::string route = "/api/v1/service-accounts/" + PercentEncode(args.positional[0]);
            const std::string etag = ResolveEtag(api, args, route);
            OutputObject(globals, api.Request(
                "POST", route + "/tokens/" + PercentEncode(args.positional[1]) + "/rotate",
                nullptr, {200}, nullptr, {{"if-match", etag}}));
            return 0;
        }
        if (token_action == "revoke") {
            Args args = ParseArgs(tokens, 3, {}, {});
            ExpectPositionals(args, 2, "hub-cli service-account token revoke <account> <token>");
            Api api(globals, config, true);
            api.Request("DELETE", "/api/v1/service-accounts/" + PercentEncode(args.positional[0]) +
                                      "/tokens/" + PercentEncode(args.positional[1]),
                        nullptr, {204});
            if (!globals.json) std::cout << "Revoked " << args.positional[1] << '\n';
            return 0;
        }
    }
    Usage("hub-cli service-account create|list|get|update|revoke-tokens|token");
}

int RunnerCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "list" || action == "attempts") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, action == "list" ? 0 : 1,
                          "hub-cli runner list | attempts <id> [--limit N] [--cursor C]");
        if (args.Has("limit")) ParseInt(args.Get("limit"), "limit", 1, 200);
        const std::string route = action == "list" ? "/api/v1/runners"
            : "/api/v1/runners/" + PercentEncode(args.positional[0]) + "/attempts";
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery(route, {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        if (action == "list") {
            PrintTable({Cell("id"), Cell("name"), Cell("status"), Cell("platform"),
                        Cell("max_concurrency"), Cell("version")}, page["items"]);
        } else {
            PrintTable({Cell("id"), Cell("job_id"), Cell("attempt_no"), Cell("state"),
                        Cell("lease_expires_at")}, page["items"]);
        }
        PrintPaging(page, "next_cursor");
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli runner get <id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request("GET", "/api/v1/runners/" + PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "create" || action == "update") {
        Args args = action == "create"
            ? ParseArgs(tokens, 2, {"name", "platform", "labels"}, {})
            : ParseArgs(tokens, 2, {"name", "platform", "labels", "max-concurrency", "status", "version"}, {});
        ExpectPositionals(args, action == "create" ? 0 : 1,
                          "hub-cli runner create --name N [--platform P] [--labels JSON] | "
                          "update <id> [--name N] [--platform P] [--labels JSON] "
                          "[--max-concurrency N] [--status ready|draining|disabled] [--version N]");
        Json::Value body = Object();
        if (action == "create" || args.Has("name")) body["name"] = args.Require("name");
        if (args.Has("platform")) body["platform"] = args.Get("platform");
        if (args.Has("labels")) {
            Json::Value labels;
            try {
                labels = ParseJson(args.Get("labels"), "labels");
            } catch (const CliError&) {
                Usage("--labels must be a JSON object with string values");
            }
            if (!labels.isObject()) Usage("--labels must be a JSON object with string values");
            for (const auto& key : labels.getMemberNames()) {
                if (!labels[key].isString()) Usage("--labels must be a JSON object with string values");
            }
            body["labels"] = labels;
        }
        if (args.Has("max-concurrency")) {
            body["max_concurrency"] = static_cast<Json::Int64>(
                ParseInt(args.Get("max-concurrency"), "max-concurrency", 1, 64));
        }
        if (args.Has("status")) {
            const std::string status = args.Get("status");
            if (status != "ready" && status != "draining" && status != "disabled") {
                Usage("--status must be ready, draining or disabled");
            }
            body["status"] = status;
        }
        if (body.size() == 0) {
            Usage("Provide at least one of --name, --platform, --labels, --max-concurrency, --status");
        }
        Api api(globals, config, true);
        if (action == "create") {
            OutputObject(globals, api.Request("POST", "/api/v1/runners", &body, {201}));
        } else {
            const std::string route = "/api/v1/runners/" + PercentEncode(args.positional[0]);
            const std::string etag = ResolveEtag(api, args, route);
            OutputObject(globals,
                         api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}}));
        }
        return 0;
    }
    if (action == "rotate-credentials") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli runner rotate-credentials <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/runners/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals, api.Request("POST", route + "/credentials/rotate", nullptr, {200}, nullptr,
                                          {{"if-match", etag}}));
        return 0;
    }
    Usage("hub-cli runner create|list|get|update|rotate-credentials|attempts");
}

} // namespace hub::cli::commands
