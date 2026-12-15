#include "commands.hpp"
#include "../cli_error.hpp"
#include "../cli_output.hpp"

#include <iostream>

namespace hub::cli::commands {
using namespace hub::cli;

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------

int AuthCommand(Globals& globals, const Config& config, const fs::path& config_path,
                const std::vector<std::string>& tokens) {
    const std::string action = tokens.size() > 1 ? tokens[1] : "";
    if (action == "login") {
        Args args = ParseArgs(tokens, 2, {"username"}, {"password-stdin"});
        ExpectPositionals(args, 0, "hub-cli auth login --username NAME --password-stdin");
        const std::string username = args.Require("username");
        if (!args.Flag("password-stdin")) {
            Usage("Provide --password-stdin");
        }
        const std::string password = ReadPassword();
        Api api(globals, config, false);
        Json::Value body = Object();
        body["username"] = username;
        body["password"] = password;
        const ApiResponse response = api.Request("POST", "/api/v1/auth/login", &body);
        const Json::Value payload = ParseBody(response);
        Config updated = config;
        updated.server_url = Origin(api.base()) + api.base().prefix;
        updated.username = payload["user"]["username"].asString();
        updated.token = payload["access_token"].asString();
        updated.token_expires_at = payload["expires_at"].asString();
        StoreConfig(config_path, updated);
        if (globals.json) {
            OutputRaw(response);
        } else {
            std::cout << "logged in as " << updated.username << " (expires " << updated.token_expires_at
                      << ")\n";
        }
        return 0;
    }
    if (action == "logout") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 0, "hub-cli auth logout");
        Config updated = config;
        bool revoked = false;
        const char* environment_token = std::getenv("HUB_TOKEN");
        const bool has_token = globals.token.has_value() ||
                               (environment_token != nullptr && *environment_token != '\0') ||
                               !config.token.empty();
        if (has_token) {
            try {
                Api api(globals, config, true);
                api.Request("POST", "/api/v1/auth/logout", nullptr, {204});
                revoked = true;
            } catch (const CliError& error) {
                std::cerr << "hub-cli: warning: " << error.code << ": " << error.what() << '\n';
            }
        }
        updated.username.clear();
        updated.token.clear();
        updated.token_expires_at.clear();
        StoreConfig(config_path, updated);
        std::cout << (revoked ? "logged out\n" : "local session cleared\n");
        return 0;
    }
    if (action == "whoami") {
        Args args = ParseArgs(tokens, 2, {}, {});
        ExpectPositionals(args, 0, "hub-cli auth whoami");
        Api api(globals, config, true);
        const ApiResponse response = api.Request("GET", "/api/v1/me");
        OutputObject(globals, response);
        return 0;
    }
    Usage("Usage: hub-cli auth <login|logout|whoami>");
}


}  // namespace hub::cli::commands
