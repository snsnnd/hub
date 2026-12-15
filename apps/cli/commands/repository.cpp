#include "../cli_runtime.hpp"
#include "../cli_output.hpp"
#include "../cli_error.hpp"
#include "../cli_payload.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace hub::cli::commands {

using namespace hub::cli;
namespace fs = std::filesystem;

// Group: repo
// ---------------------------------------------------------------------------

void PrintRepository(const Api& api, const Json::Value& repository) {
    PrintObject(repository);
    if (repository["clone_url"].isString()) {
        std::cout << "clone_url_absolute: " << api.GitUrl(repository["clone_url"].asString(), false)
                  << '\n';
    }
}

int RepoBrowse(const Globals& globals, Api& api, const std::string& action, const Args& args,
               const std::string& base_path) {
    if (action == "refs") {
        const ApiResponse response = api.Request("GET", base_path + "/refs");
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value payload = ParseBody(response);
        PrintTable({Cell("type"), Cell("name"), Cell("oid")}, payload["items"]);
        return 0;
    }
    if (action == "commits") {
        const std::string limit = args.Get("limit");
        const std::string offset = args.Get("offset");
        if (!limit.empty()) {
            ParseInt(limit, "limit", 1, 100);
        }
        if (!offset.empty()) {
            ParseInt(offset, "offset", 0, 1000000);
        }
        const ApiResponse response = api.Request(
            "GET", WithQuery(base_path + "/commits",
                             {{"ref", args.Get("ref")}, {"limit", limit}, {"offset", offset}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({{"OID",
                     [](const Json::Value& item) {
                         const std::string oid = item["oid"].asString();
                         return oid.size() > 12 ? oid.substr(0, 12) : oid;
                     }},
                    Cell("author_name"), Cell("committed_at"), Cell("subject")},
                   page["items"]);
        PrintPaging(page, "next_offset");
        return 0;
    }
    if (action == "commit") {
        ExpectPositionals(args, 2, "hub-cli repo commit <repo> <oid>");
        const ApiResponse response =
            api.Request("GET", base_path + "/commits/" + PercentEncode(args.positional[1]));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value commit = ParseBody(response);
        std::cout << "oid: " << commit["oid"].asString() << '\n';
        std::cout << "parents: " << Render(commit["parents"]) << '\n';
        std::cout << "author: " << commit["author_name"].asString() << " <"
                  << commit["author_email"].asString() << "> " << commit["authored_at"].asString()
                  << '\n';
        std::cout << "committer: " << commit["committer_name"].asString() << " <"
                  << commit["committer_email"].asString() << "> " << commit["committed_at"].asString()
                  << '\n';
        std::cout << "subject: " << commit["subject"].asString() << '\n';
        const Json::Value& stats = commit["stats"];
        std::cout << "stats: " << stats["files_changed"].asInt64() << " files, +"
                  << stats["insertions"].asInt64() << " -" << stats["deletions"].asInt64() << '\n';
        if (commit["files"].size() > 0) {
            PrintTable({Cell("status"), Cell("path"), Cell("old_path"), Cell("insertions"),
                        Cell("deletions"), Cell("binary")},
                       commit["files"]);
        }
        std::cout << "message:\n" << commit["message"].asString();
        if (commit["message"].asString().empty() || commit["message"].asString().back() != '\n') {
            std::cout << '\n';
        }
        return 0;
    }
    if (action == "tree") {
        const ApiResponse response = api.Request(
            "GET", WithQuery(base_path + "/tree", {{"ref", args.Get("ref")}, {"path", args.Get("path")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value listing = ParseBody(response);
        std::cout << "ref: " << Render(listing["ref"]) << '\n';
        std::cout << "path: " << (listing["path"].asString().empty() ? "/" : listing["path"].asString())
                  << '\n';
        PrintTable({Cell("type"), Cell("size"), Cell("mode"), Cell("name")}, listing["items"]);
        std::cout << "truncated: " << Render(listing["truncated"]) << '\n';
        return 0;
    }
    if (action == "blob") {
        ExpectPositionals(args, 2, "hub-cli repo blob <repo> <oid> [--output FILE]");
        const ApiResponse response =
            api.Request("GET", base_path + "/blobs/" + PercentEncode(args.positional[1]));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value blob = ParseBody(response);
        const std::string content = Base64Decode(blob["content"].asString());
        if (args.Has("output")) {
            std::ofstream output(args.Get("output"), std::ios::binary | std::ios::trunc);
            if (!output) {
                throw CliError(1, "IO", "Cannot write file: " + args.Get("output"));
            }
            output.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!output) {
                throw CliError(1, "IO", "Cannot write file: " + args.Get("output"));
            }
            std::cout << "wrote: " << args.Get("output") << " (" << content.size() << " bytes)\n";
        } else {
            std::cout.write(content.data(), static_cast<std::streamsize>(content.size()));
            std::cout.flush();
        }
        return 0;
    }
    if (action == "diff") {
        const ApiResponse response = api.Request(
            "GET", WithQuery(base_path + "/diff",
                             {{"base", args.Require("base")}, {"head", args.Require("head")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value diff = ParseBody(response);
        std::cout << "base: " << Render(diff["base"]) << '\n';
        std::cout << "head: " << Render(diff["head"]) << '\n';
        const Json::Value& stats = diff["stats"];
        std::cout << "stats: " << stats["files_changed"].asInt64() << " files, +"
                  << stats["insertions"].asInt64() << " -" << stats["deletions"].asInt64() << '\n';
        if (diff["files"].size() > 0) {
            PrintTable({Cell("status"), Cell("path"), Cell("old_path"), Cell("insertions"),
                        Cell("deletions"), Cell("binary")},
                       diff["files"]);
        }
        if (args.Flag("patch")) {
            std::cout << diff["patch"].asString();
            if (!diff["patch"].asString().empty() && diff["patch"].asString().back() != '\n') {
                std::cout << '\n';
            }
        }
        return 0;
    }
    return -1;
}

int KnowledgeBrowse(const Globals& globals, Api& api, const std::string& action, const Args& args,
                    const std::string& base_path) {
    if (action == "tree") {
        const ApiResponse response =
            api.Request("GET", WithQuery(base_path + "/knowledge/tree", {{"ref", args.Get("ref")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value tree = ParseBody(response);
        std::cout << "ref: " << Render(tree["ref"]) << '\n';
        std::cout << "resolved_oid: " << Render(tree["resolved_oid"]) << '\n';
        PrintTable({Cell("type"), Cell("size"), Cell("path")}, tree["items"]);
        std::cout << "truncated: " << Render(tree["truncated"]) << '\n';
        return 0;
    }
    if (action == "page") {
        const std::string path = args.Require("path");
        const ApiResponse response = api.Request(
            "GET", WithQuery(base_path + "/knowledge/page",
                             {{"path", path}, {"ref", args.Get("ref")}, {"oid", args.Get("oid")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        std::cout << "title: " << page["title"].asString() << '\n';
        std::cout << "path: " << page["path"].asString() << '\n';
        std::cout << "source_oid: " << page["source_oid"].asString() << '\n';
        std::cout << "blob_oid: " << page["blob_oid"].asString() << '\n';
        const std::string content = page["content"].asString();
        std::cout.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (content.empty() || content.back() != '\n') {
            std::cout << '\n';
        }
        return 0;
    }
    if (action == "search") {
        const std::string query = args.Require("q");
        const std::string limit = args.Get("limit");
        if (!limit.empty()) {
            ParseInt(limit, "limit", 1, 50);
        }
        const ApiResponse response = api.Request(
            "GET", WithQuery(base_path + "/knowledge/search", {{"q", query}, {"limit", limit}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value result = ParseBody(response);
        std::cout << "status: " << result["status"].asString() << '\n';
        std::cout << "indexed_oid: " << Render(result["indexed_oid"]) << '\n';
        PrintTable({Cell("path"), Cell("title"), Cell("score")}, result["hits"]);
        return 0;
    }
    if (action == "status") {
        const ApiResponse response = api.Request("GET", base_path + "/knowledge/index-status");
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value status = ParseBody(response);
        std::cout << "status: " << status["status"].asString() << '\n';
        std::cout << "root: " << status["root"].asString() << '\n';
        std::cout << "indexed_oid: " << Render(status["indexed_oid"]) << '\n';
        std::cout << "current_oid: " << Render(status["current_oid"]) << '\n';
        std::cout << "page_count: " << status["page_count"].asInt64() << '\n';
        std::cout << "indexed_at: " << Render(status["indexed_at"]) << '\n';
        if (!status["last_error"].asString().empty()) {
            std::cout << "last_error: " << status["last_error"].asString() << '\n';
        }
        return 0;
    }
    return -1;
}

int AttachmentCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "upload") {
        Args args = ParseArgs(tokens, 2, {"file", "name", "content-type"}, {});
        ExpectPositionals(
            args, 1,
            "hub-cli attachment upload <repo> --file PATH [--name N] [--content-type T]");
        const std::string source = args.Require("file");
        const std::string content = ReadFileBytes(source);
        const std::string filename = args.Has("name") ? args.Get("name") : FileNameOf(source);
        const std::string content_type =
            args.Has("content-type") ? args.Get("content-type") : "application/octet-stream";
        const std::string boundary =
            "hub-cli-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const std::string payload = MultipartBody(boundary, filename, content_type, content);
        Api api(globals, config, true);
        const ApiResponse response =
            api.Send("POST",
                     "/api/v1/repositories/" + PercentEncode(args.positional[0]) + "/attachments",
                     payload, "multipart/form-data; boundary=" + boundary, {201});
        OutputObject(globals, response);
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli attachment get <attachment>");
        Api api(globals, config, true);
        const ApiResponse response =
            api.Request("GET", "/api/v1/attachments/" + PercentEncode(args.positional[0]));
        OutputObject(globals, response);
        return 0;
    }
    if (action == "download") {
        Args args = ParseArgs(tokens, 2, {"output"}, {});
        ExpectPositionals(args, 1, "hub-cli attachment download <attachment> [--output FILE]");
        Api api(globals, config, true);
        const ApiResponse response =
            api.Send("GET",
                     "/api/v1/attachments/" + PercentEncode(args.positional[0]) + "/content",
                     "", "", {200});
        if (args.Has("output")) {
            std::ofstream output(args.Get("output"), std::ios::binary | std::ios::trunc);
            if (!output) {
                throw CliError(1, "OUTPUT", "Cannot write file: " + args.Get("output"));
            }
            output.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
            if (!output) {
                throw CliError(1, "OUTPUT", "Cannot write file: " + args.Get("output"));
            }
            std::cout << "wrote: " << args.Get("output") << " (" << response.body.size()
                      << " bytes)\n";
        } else {
            std::cout.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
            std::cout.flush();
        }
        return 0;
    }
    if (action == "delete") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli attachment delete <attachment> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/attachments/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        api.Request("DELETE", route, nullptr, {204}, nullptr, {{"If-Match", etag}});
        if (!globals.json) {
            std::cout << "deleted: " << args.positional[0] << '\n';
        }
        return 0;
    }
    return -1;
}

int RepoCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "refs" && tokens.size() > 2 &&
        (tokens[2] == "create" || tokens[2] == "delete")) {
        const std::string mutation = tokens[2];
        Args args = ParseArgs(tokens, 3, {"name", "oid", "expected-oid"}, {});
        ExpectPositionals(args, 1,
                          mutation == "create"
                              ? "hub-cli repo refs create <repo> --name REF --oid OID"
                              : "hub-cli repo refs delete <repo> --name REF --expected-oid OID");
        Api api(globals, config, true);
        const std::string route = "/api/v1/repositories/" + PercentEncode(args.positional[0]) + "/refs";
        Json::Value body = Object();
        body["name"] = args.Require("name");
        if (mutation == "create") {
            body["oid"] = args.Require("oid");
            const ApiResponse response = api.Request("POST", route, &body, {201});
            OutputObject(globals, response);
        } else {
            body["expected_oid"] = args.Require("expected-oid");
            api.Request("DELETE", route, &body, {204});
            if (!globals.json) {
                std::cout << "deleted: " << args.Get("name") << '\n';
            }
        }
        return 0;
    }
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"project", "limit", "cursor"}, {});
        ExpectPositionals(args, 0, "hub-cli repo list --project P [--limit N] [--cursor C]");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery("/api/v1/projects/" + PercentEncode(args.Require("project")) + "/repositories",
                             {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        const Json::Value page = ParseBody(response);
        PrintTable({Cell("id"), Cell("slug"), Cell("name"), Cell("state"), Cell("default_branch"),
                    Cell("version")},
                   page["items"]);
        PrintPaging(page, "next_cursor");
        return 0;
    }
    if (action == "create") {
        Args args = ParseArgs(tokens, 2,
                              {"project", "slug", "name", "description", "default-branch"}, {});
        ExpectPositionals(
            args, 0,
            "hub-cli repo create --project P --slug S --name N [--description TEXT] "
            "[--default-branch B]");
        Json::Value body = Object();
        body["slug"] = args.Require("slug");
        body["name"] = args.Require("name");
        if (args.Has("description")) {
            body["description"] = args.Get("description");
        }
        if (args.Has("default-branch")) {
            body["default_branch"] = args.Get("default-branch");
        }
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "POST", "/api/v1/projects/" + PercentEncode(args.Require("project")) + "/repositories",
            &body, {201});
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        PrintRepository(api, ParseBody(response));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli repo get <id>");
        Api api(globals, config, true);
        const ApiResponse response =
            api.Request("GET", "/api/v1/repositories/" + PercentEncode(args.positional[0]));
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        PrintRepository(api, ParseBody(response));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(
            tokens, 2, {"slug", "name", "description", "default-branch", "version"}, {});
        ExpectPositionals(
            args, 1,
            "hub-cli repo update <id> [--slug S] [--name N] [--description TEXT] "
            "[--default-branch B]");
        Json::Value body = Object();
        if (args.Has("slug")) {
            body["slug"] = args.Get("slug");
        }
        if (args.Has("name")) {
            body["name"] = args.Get("name");
        }
        if (args.Has("description")) {
            body["description"] = args.Get("description");
        }
        if (args.Has("default-branch")) {
            body["default_branch"] = args.Get("default-branch");
        }
        if (body.size() == 0) {
            Usage("Provide at least one repository field");
        }
        Api api(globals, config, true);
        const std::string route = "/api/v1/repositories/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        const ApiResponse response =
            api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}});
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        PrintRepository(api, ParseBody(response));
        return 0;
    }
    if (action == "archive" || action == "restore") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli repo <archive|restore> <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/repositories/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        const ApiResponse response = api.Request("POST", route + "/" + action, nullptr, {200}, nullptr,
                                                 {{"if-match", etag}});
        if (globals.json) {
            OutputRaw(response);
            return 0;
        }
        PrintRepository(api, ParseBody(response));
        return 0;
    }
    if (action == "delete") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli repo delete <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/repositories/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        api.Request("DELETE", route, nullptr, {204}, nullptr, {{"if-match", etag}});
        if (!globals.json) {
            std::cout << "deleted: " << args.positional[0] << '\n';
        }
        return 0;
    }
    if (action == "knowledge") {
        const std::string sub = tokens.size() > 2 ? tokens[2] : "";
        Args args = ParseArgs(tokens, 3, {"ref", "oid", "path", "q", "limit"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli repo knowledge <tree|page|search|status> <repo> [--ref R] "
                          "[--oid O] [--path P] [--q TEXT] [--limit N]");
        Api api(globals, config, true);
        const int result =
            KnowledgeBrowse(globals, api, sub, args,
                            "/api/v1/repositories/" + PercentEncode(args.positional[0]));
        if (result < 0) {
            Usage("Unknown repo knowledge command");
        }
        return result;
    }
    if (action == "refs" || action == "commits" || action == "commit" || action == "tree" ||
        action == "blob" || action == "diff") {
        Args args = ParseArgs(tokens, 2, {"ref", "limit", "offset", "path", "output", "base", "head"},
                              {"patch"});
        ExpectPositionals(args, action == "commit" || action == "blob" ? 2 : 1,
                          "hub-cli repo <refs|commits|commit|tree|blob|diff> ...");
        Api api(globals, config, true);
        const std::string base_path =
            "/api/v1/repositories/" + PercentEncode(args.positional[0]);
        const int result = RepoBrowse(globals, api, action, args, base_path);
        if (result < 0) {
            Usage("Unknown repo command");
        }
        return result;
    }
    Usage("Usage: hub-cli repo <list|create|get|update|archive|restore|delete|refs|commits|commit|tree|blob|diff|knowledge>");
}

// Group: release / environment / deployment
// ---------------------------------------------------------------------------

namespace {

Json::Value LabelsOption(const Args& args, const char* name) {
    Json::Value labels;
    try {
        labels = ParseJson(args.Get(name), name);
    } catch (const CliError&) {
        Usage(std::string("--") + name + " must be a JSON object with string values");
    }
    if (!labels.isObject()) {
        Usage(std::string("--") + name + " must be a JSON object with string values");
    }
    for (const auto& key : labels.getMemberNames()) {
        if (!labels[key].isString()) {
            Usage(std::string("--") + name + " must be a JSON object with string values");
        }
    }
    return labels;
}

void ValidateLimit(const Args& args) {
    if (args.Has("limit")) ParseInt(args.Get("limit"), "limit", 1, 200);
}

void PrintReleases(const Globals& globals, const ApiResponse& response) {
    if (globals.json) {
        OutputRaw(response);
        return;
    }
    const Json::Value page = ParseBody(response);
    PrintTable({Cell("id"), Cell("version_label"), Cell("state"), Cell("commit_oid"),
                Cell("build_job_id"), Cell("created_at")},
               page["items"]);
    PrintPaging(page, "next_cursor");
}

void PrintEnvironments(const Globals& globals, const ApiResponse& response) {
    if (globals.json) {
        OutputRaw(response);
        return;
    }
    const Json::Value page = ParseBody(response);
    PrintTable({Cell("id"), Cell("slug"), Cell("name"), Cell("state"),
                Cell("current_release_id"), Cell("target_platform"), Cell("version")},
               page["items"]);
    PrintPaging(page, "next_cursor");
}

void PrintDeployments(const Globals& globals, const ApiResponse& response) {
    if (globals.json) {
        OutputRaw(response);
        return;
    }
    const Json::Value page = ParseBody(response);
    PrintTable({Cell("id"), Cell("environment_id"), Cell("release_id"), Cell("action"),
                Cell("state"), Cell("job_id"), Cell("version"), Cell("created_at")},
               page["items"]);
    PrintPaging(page, "next_cursor");
}

}  // namespace

int ReleaseCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "publish") {
        Args args = ParseArgs(tokens, 2, {"job", "version-label"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli release publish <repository-id> --job JOB --version-label LABEL");
        Json::Value body = Object();
        body["build_job_id"] = args.Require("job");
        body["version_label"] = args.Require("version-label");
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "POST", "/api/v1/repositories/" + PercentEncode(args.positional[0]) + "/releases",
            &body, {201});
        OutputObject(globals, response);
        return 0;
    }
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli release list <repository-id> [--limit N] [--cursor C]");
        ValidateLimit(args);
        Api api(globals, config, true);
        const ApiResponse response = api.Request(
            "GET", WithQuery("/api/v1/repositories/" + PercentEncode(args.positional[0]) +
                                 "/releases",
                             {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}}));
        PrintReleases(globals, response);
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli release get <release-id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request(
            "GET", "/api/v1/releases/" + PercentEncode(args.positional[0])));
        return 0;
    }
    Usage("hub-cli release publish|list|get");
}

int EnvironmentCommand(Globals& globals, const Config& config,
                       const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "create") {
        Args args = ParseArgs(
            tokens, 2, {"slug", "name", "description", "target-platform", "target-labels"}, {});
        ExpectPositionals(
            args, 1,
            "hub-cli environment create <project-id> --slug S --name N [--description TEXT] "
            "[--target-platform P] [--target-labels JSON]");
        Json::Value body = Object();
        body["slug"] = args.Require("slug");
        body["name"] = args.Require("name");
        if (args.Has("description")) body["description"] = args.Get("description");
        if (args.Has("target-platform")) body["target_platform"] = args.Get("target-platform");
        if (args.Has("target-labels")) body["target_labels"] = LabelsOption(args, "target-labels");
        Api api(globals, config, true);
        OutputObject(globals, api.Request(
            "POST", "/api/v1/projects/" + PercentEncode(args.positional[0]) + "/environments",
            &body, {201}));
        return 0;
    }
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli environment list <project-id> [--limit N] [--cursor C]");
        ValidateLimit(args);
        Api api(globals, config, true);
        PrintEnvironments(globals, api.Request(
            "GET", WithQuery("/api/v1/projects/" + PercentEncode(args.positional[0]) +
                                 "/environments",
                             {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}})));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli environment get <id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request(
            "GET", "/api/v1/environments/" + PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "update") {
        Args args = ParseArgs(
            tokens, 2,
            {"name", "description", "target-platform", "target-labels", "state", "version"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli environment update <id> [--name N] [--description TEXT] "
                          "[--target-platform P] [--target-labels JSON] [--state active|blocked] "
                          "[--version N]");
        Json::Value body = Object();
        if (args.Has("name")) body["name"] = args.Get("name");
        if (args.Has("description")) body["description"] = args.Get("description");
        if (args.Has("target-platform")) body["target_platform"] = args.Get("target-platform");
        if (args.Has("target-labels")) body["target_labels"] = LabelsOption(args, "target-labels");
        if (args.Has("state")) {
            const std::string state = args.Get("state");
            if (state != "active" && state != "blocked") {
                Usage("--state must be active or blocked");
            }
            body["state"] = state;
        }
        if (body.size() == 0) Usage("Provide at least one environment field");
        Api api(globals, config, true);
        const std::string route = "/api/v1/environments/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals,
                     api.Request("PATCH", route, &body, {200}, nullptr, {{"if-match", etag}}));
        return 0;
    }
    if (action == "delete") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, "hub-cli environment delete <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/environments/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        api.Request("DELETE", route, nullptr, {204}, nullptr, {{"if-match", etag}});
        if (!globals.json) {
            std::cout << "deleted: " << args.positional[0] << '\n';
        }
        return 0;
    }
    Usage("hub-cli environment create|list|get|update|delete");
}

int DeploymentCommand(Globals& globals, const Config& config,
                      const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "create") {
        Args args = ParseArgs(tokens, 2, {"release"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli deployment create <environment-id> --release RELEASE");
        Json::Value body = Object();
        body["release_id"] = args.Require("release");
        Api api(globals, config, true);
        OutputObject(globals, api.Request(
            "POST", "/api/v1/environments/" + PercentEncode(args.positional[0]) + "/deployments",
            &body, {201}));
        return 0;
    }
    if (action == "get") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 1, "hub-cli deployment get <id>");
        Api api(globals, config, true);
        OutputObject(globals, api.Request(
            "GET", "/api/v1/deployments/" + PercentEncode(args.positional[0])));
        return 0;
    }
    if (action == "list") {
        Args args = ParseArgs(tokens, 2, {"limit", "cursor"}, {});
        ExpectPositionals(args, 1,
                          "hub-cli deployment list <environment-id> [--limit N] [--cursor C]");
        ValidateLimit(args);
        Api api(globals, config, true);
        PrintDeployments(globals, api.Request(
            "GET", WithQuery("/api/v1/environments/" + PercentEncode(args.positional[0]) +
                                 "/deployments",
                             {{"limit", args.Get("limit")}, {"cursor", args.Get("cursor")}})));
        return 0;
    }
    if (action == "cancel" || action == "rollback") {
        Args args = ParseArgs(tokens, 2, {"version"}, {});
        ExpectPositionals(args, 1, action == "cancel"
                                       ? "hub-cli deployment cancel <id> [--version N]"
                                       : "hub-cli deployment rollback <id> [--version N]");
        Api api(globals, config, true);
        const std::string route = "/api/v1/deployments/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        const ApiResponse response = api.Request(
            "POST", route + "/" + action, nullptr, action == "cancel" ? std::initializer_list<int>{200}
                                                                     : std::initializer_list<int>{201},
            nullptr, {{"if-match", etag}});
        OutputObject(globals, response);
        return 0;
    }
    if (action == "reconcile") {
        Args args = ParseArgs(tokens, 2, {"observed", "release", "version"}, {});
        ExpectPositionals(
            args, 1,
            "hub-cli deployment reconcile <id> --observed succeeded|failed|rolled_back "
            "[--release RELEASE] [--version N]");
        const std::string observed = args.Require("observed");
        if (observed != "succeeded" && observed != "failed" && observed != "rolled_back") {
            Usage("--observed must be succeeded, failed or rolled_back");
        }
        if (observed == "failed" && args.Has("release")) {
            Usage("--release is not accepted when --observed failed");
        }
        Json::Value body = Object();
        body["observed"] = observed;
        if (args.Has("release")) body["release_id"] = args.Get("release");
        Api api(globals, config, true);
        const std::string route = "/api/v1/deployments/" + PercentEncode(args.positional[0]);
        const std::string etag = ResolveEtag(api, args, route);
        OutputObject(globals,
                     api.Request("POST", route + "/reconcile", &body, {200}, nullptr,
                                 {{"if-match", etag}}));
        return 0;
    }
    Usage("hub-cli deployment create|get|list|cancel|rollback|reconcile");
}

// ---------------------------------------------------------------------------

}  // namespace hub::cli::commands
