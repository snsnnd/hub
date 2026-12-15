#include "commands.hpp"
#include "../cli_error.hpp"
#include "../cli_output.hpp"

#include <iostream>

namespace hub::cli::commands {
using namespace hub::cli;

// ---------------------------------------------------------------------------

int UserCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 0, "hub-cli user list [--limit N] [--cursor C]");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery("/api/v1/users", {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({Cell("id"), Cell("username"), Cell("is_admin"), Cell("active"), Cell("deleted"),
                    Cell("version"), Cell("created_at")},
                   page["items"]);
        PrintPaging(page, "next_cursor");
        return 0;
    }
    if (action == "create") {
        Args args = ParseArgs(tokens, 2, {"username"}, {"password-stdin"});
        ExpectPositionals(args, 0, "hub-cli user create --username NAME --password-stdin");
        const std::string username = args.Require("username");
        if (!args.Flag("password-stdin")) {
            Usage("Provide --password-stdin");
        }
        const std::string password = ReadPassword();
        Api api(globals, config, true);
        Json::Value body = Object();
        body["username"] = username;
        body["password"] = password;
        OutputObject(globals, api.Request("POST", "/api/v1/users", &body, {201}));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli user get <id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request("GET", "/api/v1/users/" + PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(tokens, 2, {"username", "admin", "active", "version"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli user update <id> [--username N] [--admin true|false] "
                          "[--active true|false]");
        Json::Value body = Object();
        if (args.Has("username")) {
            body["username"] = args.Get("username");
        }
        if (args.Has("admin")) {
            body["is_admin"] = ParseBool(args.Get("admin"), "admin");
        }
        if (args.Has("active")) {
            body["active"] = ParseBool(args.Get("active"), "active");
        }
        if (body.size() == 0) {
            Usage("Provide at least one of --username, --admin, --active");
        }
        Api api(globals, config, true);
        const std::string route = "/api/v1/users/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals,
                     api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}}));
        return 0;
    }
    if (action == "delete") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli user delete <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/users/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        api.Request("DELETE", route, nullptr, {204}, nullptr, {{"if-match", etag}});
        if (!globals.json) {
            std::cout << "deleted: " << args.positional[0] << '\n';
        }
        return 0;
    }
    if (action == "reset-password") {
        Args args = ParseArgs(tokens, 2, {"version"}, {"password-stdin"});
        ExpectPositionals(args, 1, "hub-cli user reset-password <id> --password-stdin");
        if (!args.Flag("password-stdin")) {
            Usage("Provide --password-stdin");
        }
        const std::string password = ReadPassword();
        Api api(globals, config, true);
        const std::string route = "/api/v1/users/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        Json::Value body = Object();
        body["password"] = password;
        OutputObject(globals,
                     api.Request("POST", route + "/password", &body, {200}, nullptr, {{"if-match", etag}}));
        return 0;
    }
    if (action == "revoke-sessions") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli user revoke-sessions <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/users/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals, api.Request("POST", route + "/sessions/revoke", nullptr, {200}, nullptr,
                                          {{"if-match", etag}}));
        return 0;
    }
    Usage("Usage: hub-cli user <list|create|get|update|delete|reset-password|revoke-sessions>");
}

// ---------------------------------------------------------------------------
// Group: team
// ---------------------------------------------------------------------------

int TeamCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 0, "hub-cli team list [--limit N] [--cursor C]");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery("/api/v1/teams", {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({Cell("id"), Cell("name"), Cell("description"), Cell("version"), Cell("created_at")},
                   page["items"]);
        PrintPaging(page, "next_cursor");
        return 0;
    }
    if (action == "create") {
        Args args = ParseArgs(tokens, 2, {"name", "description"}, {});
        ExpectPositionals(args, 0, "hub-cli team create --name NAME [--description TEXT]");
        Json::Value body = Object();
        body["name"] = args.Require("name");
        if (args.Has("description")) {
            body["description"] = args.Get("description");
        }
        Api api(globals, config, true);
        OutputObject(globals, api.Request("POST", "/api/v1/teams", &body, {201}));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli team get <id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request("GET", "/api/v1/teams/" + PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(tokens, 2, {"name", "description", "version"}, {});
        ExpectPositionals(args, 1, "hub-cli team update <id> [--name N] [--description TEXT]");
        Json::Value body = Object();
        if (args.Has("name")) {
            body["name"] = args.Get("name");
        }
        if (args.Has("description")) {
            body["description"] = args.Get("description");
        }
        if (body.size() == 0) {
            Usage("Provide at least one of --name, --description");
        }
        Api api(globals, config, true);
        const std::string route = "/api/v1/teams/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals,
                     api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}}));
        return 0;
    }
    if (action == "delete") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli team delete <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/teams/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        api.Request("DELETE", route, nullptr, {204}, nullptr, {{"if-match", etag}});
        if (!globals.json) {
            std::cout << "deleted: " << args.positional[0] << '\n';
        }
        return 0;
    }
    if (action == "members") {
        const std::string sub = tokens.size() > 2 ? tokens[2] : "";
        if (sub == "list") {
            Args args = ParseArgs(tokens, 3, {"limit", "cursor"}, {});
            ExpectPositionals(args, 1, "hub-cli team members list <team> [--limit N] [--cursor C]");
            Api api(globals, config, true);
            std::string etag;
            const ApiResponse response = api.Request(
                "GET",
                WithQuery("/api/v1/teams/" + PercentEncode(args.positional[0]) + "/members",
                          {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}),
                nullptr, {200}, &etag);
            if (globals.json) {
                OutputRaw(response);
                return 0;
            }
            const Json::Value page = ParseBody(response);
            PrintTable({Cell("id"), Cell("username"), Cell("is_admin"), Cell("active"), Cell("version")},
                       page["items"]);
            PrintPaging(page, "next_cursor");
            std::cout << "team_version: " << EtagVersionText(etag) << '\n';
            return 0;
        }
        if (sub == "add" || sub == "remove") {
            Args args = ParseArgs(tokens, 3, {"version"}, {});
            ExpectPositionals(args, 2, "hub-cli team members <add|remove> <team> <user> [--version N]");
            Api api(globals, config, true);
            const std::string team_route = "/api/v1/teams/" + PercentEncode(args.positional[0]);
            const std::string etag = ResolveEtag(api, args, team_route);
            const std::string route = team_route + "/members/" + PercentEncode(args.positional[1]);
            OutputObject(globals, api.Request(sub == "add" ? "PUT" : "DELETE", route, nullptr, {200}, nullptr,
                                              {{"if-match", etag}}));
            return 0;
        }
        Usage("Usage: hub-cli team members <list|add|remove> ...");
    }
    Usage("Usage: hub-cli team <list|create|get|update|delete|members>");
}

// ---------------------------------------------------------------------------
// Group: grant
// ---------------------------------------------------------------------------

int GrantCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"project", "limit", "cursor"}, {});
        ExpectPositionals(args, 0, "hub-cli grant list --project P [--limit N] [--cursor C]");
        const std::string project = args.Require("project");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery("/api/v1/projects/" + PercentEncode(project) + "/grants",
                             {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({Cell("id"), Cell("subject_type"), Cell("subject_id"), Cell("role"), Cell("version"),
                    Cell("created_at")},
                   page["items"]);
        PrintPaging(page, "next_cursor");
        return 0;
    }
    if (action == "add") {
        Args args = ParseArgs(tokens, 2, {"project", "user", "team", "service-account", "role"}, {});
        ExpectPositionals(args, 0,
                          "hub-cli grant add --project P (--user U | --team T | "
                          "--service-account ID) --role R");
        const std::string project = args.Require("project");
        const std::string role = args.Require("role");
        const int subjects = (args.Has("user") ? 1 : 0) + (args.Has("team") ? 1 : 0) +
                             (args.Has("service-account") ? 1 : 0);
        if (subjects != 1) {
            Usage("Provide exactly one of --user, --team or --service-account");
        }
        Json::Value body = Object();
        body["subject_type"] = args.Has("user") ? "user"
                              : args.Has("team") ? "team" : "service_account";
        body["subject_id"] = args.Has("user") ? args.Get("user")
                            : args.Has("team") ? args.Get("team") : args.Get("service-account");
        body["role"] = role;
        Api api(globals, config, true);
        OutputObject(globals, api.Request("POST", "/api/v1/projects/" + PercentEncode(project) + "/grants",
                                         &body, {201}));
        return 0;
    }
    if (action == "remove") {
        Args args = ParseArgs(tokens, 2, {"project", "version"}, {});
        ExpectPositionals(args, 1, "hub-cli grant remove --project P <grant-id> [--version N]");
        const std::string project = args.Require("project");
        const std::string grant = args.positional[0];
        Api api(globals, config, true);
        std::string etag;
        if (const auto version = VersionOption(args); version.has_value()) {
            etag = "\"v" + std::to_string(*version) + "\"";
        } else {
            bool found = false;
            std::string cursor;
            for (int page = 0; page < 50 && !found; ++page) {
                const ApiResponse response = api.Request(
                    "GET", WithQuery("/api/v1/projects/" + PercentEncode(project) + "/grants",
                                     {{"limit", "200"}, {"cursor", cursor}}));
                const Json::Value payload = ParseBody(response);
                for (const auto& item : payload["items"]) {
                    if (item["id"].asString() == grant) {
                        etag = "\"v" + std::to_string(item["version"].asInt64()) + "\"";
                        found = true;
                        break;
                    }
                }
                if (!payload["next_cursor"].isString()) {
                    break;
                }
                cursor = payload["next_cursor"].asString();
            }
            if (!found) {
                throw CliError(4, "NOT_FOUND", "Grant is not part of the project: " + grant);
            }
        }
        api.Request("DELETE", "/api/v1/grants/" + PercentEncode(grant), nullptr, {204}, nullptr,
                    {{"if-match", etag}});
        if (!globals.json) {
            std::cout << "deleted: " << grant << '\n';
        }
        return 0;
    }
    Usage("Usage: hub-cli grant <list|add|remove>");
}


}  // namespace hub::cli::commands
