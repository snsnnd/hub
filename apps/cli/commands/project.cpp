#include "commands.hpp"
#include "../cli_error.hpp"
#include "../cli_output.hpp"

#include <iostream>

namespace hub::cli::commands {
using namespace hub::cli;

// ---------------------------------------------------------------------------

int ProjectCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 0, "hub-cli project list [--limit N] [--cursor C]");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery("/api/v1/projects", {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({Cell("id"), Cell("slug"), Cell("name"), Cell("state"), Cell("version"),
                    Cell("created_at")},
                   page["items"]);
        PrintPaging(page, "next_cursor");
        return 0;
    }
    if (action == "create") {
        Args args = ParseArgs(tokens, 2, {"slug", "name", "description"}, {});
        ExpectPositionals(args, 0, "hub-cli project create --slug S --name N [--description TEXT]");
        Json::Value body = Object();
        body["slug"] = args.Require("slug");
        body["name"] = args.Require("name");
        if (args.Has("description")) {
            body["description"] = args.Get("description");
        }
        Api api(globals, config, true);
        OutputObject(globals, api.Request("POST", "/api/v1/projects", &body, {201}));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli project get <id>");
        Api api(globals, config, true);
        OutputObject(globals,
                     api.Request("GET", "/api/v1/projects/" + PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(tokens, 2, {"name", "description", "version"}, {});
        ExpectPositionals(args, 1, "hub-cli project update <id> [--name N] [--description TEXT]");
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
        const std::string route = "/api/v1/projects/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals,
                     api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}}));
        return 0;
    }
    if (action == "capabilities") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli project capabilities <id>");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", "/api/v1/projects/" + PercentEncode(args.positional[0]) + "/capabilities");
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value payload = ParseBody(response);
        for (const auto& action_name : payload["actions"]) {
            std::cout << action_name.asString() << '\n';
        }
        return 0;
    }
    Usage("Usage: hub-cli project <list|create|get|update|capabilities>");
}


}  // namespace hub::cli::commands
