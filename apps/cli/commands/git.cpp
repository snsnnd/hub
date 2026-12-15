#include "../cli_runtime.hpp"
#include "../git_process.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace hub::cli::commands {

using namespace hub::cli;

int GitCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "clone") {
        Args args = ParseArgs(tokens, 2, {"dir"}, {});
        ExpectPositionals(args, 1, "hub-cli git clone <repo> [--dir DIR]");
        Api api(globals, config, true);
        const Json::Value repository =
            ParseBody(api.Request("GET", "/api/v1/repositories/" + PercentEncode(args.positional[0])));
        const std::string directory =
            args.Has("dir") ? args.Get("dir") : repository["slug"].asString();
        const std::string clone_url = repository["clone_url"].asString();
        const int code = RunGit({"git", "clone", api.GitUrl(clone_url, true), directory});
        if (code != 0) {
            return code;
        }
        RunGit({"git", "-C", directory, "remote", "set-url", "origin",
                api.GitUrl(clone_url, false)});
        std::cout << "cloned: " << directory << '\n';
        std::cout << "origin: " << api.GitUrl(clone_url, false) << '\n';
        return 0;
    }
    if (action == "fetch") {
        Args args = ParseArgs(tokens, 2, {"dir"}, {});
        ExpectPositionals(args, 1, "hub-cli git fetch <repo> [--dir DIR]");
        Api api(globals, config, true);
        const Json::Value repository =
            ParseBody(api.Request("GET", "/api/v1/repositories/" + PercentEncode(args.positional[0])));
        const std::string directory = args.Has("dir") ? args.Get("dir") : ".";
        const int code = RunGit({"git", "-C", directory, "fetch",
                                 api.GitUrl(repository["clone_url"].asString(), true),
                                 "+refs/heads/*:refs/remotes/hub/*"});
        if (code != 0) {
            return code;
        }
        std::cout << "fetched into: " << directory << " (refs/remotes/hub/*)\n";
        return 0;
    }
    if (action == "push") {
        Args args = ParseArgs(tokens, 2, {"dir", "branch"}, {});
        ExpectPositionals(args, 1, "hub-cli git push <repo> [--dir DIR] [--branch B]");
        Api api(globals, config, true);
        const Json::Value repository =
            ParseBody(api.Request("GET", "/api/v1/repositories/" + PercentEncode(args.positional[0])));
        const std::string directory = args.Has("dir") ? args.Get("dir") : ".";
        const std::string source =
            args.Has("branch") ? args.Get("branch") + ":refs/heads/" + args.Get("branch") : "HEAD";
        return RunGit({"git", "-C", directory, "push",
                       api.GitUrl(repository["clone_url"].asString(), true), source});
    }
    Usage("Usage: hub-cli git <clone|fetch|push> ...");
}

}  // namespace hub::cli::commands
