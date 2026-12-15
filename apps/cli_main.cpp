#include "cli/cli_config.hpp"
#include "cli/cli_error.hpp"
#include "cli/cli_output.hpp"
#include "cli/cli_runtime.hpp"
#include "cli/commands/commands.hpp"

#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using hub::cli::Config;
using hub::cli::CliError;
using hub::cli::Globals;
using hub::cli::LoadConfig;
using hub::cli::Object;
using hub::cli::ParseArgs;
using hub::cli::ParseBody;
using hub::cli::ParseInt;
using hub::cli::PrettyJson;
using hub::cli::Render;
using hub::cli::ResolveConfigPath;
using hub::cli::Api;
using hub::cli::ApiResponse;
using hub::cli::Args;
using hub::cli::ExpectPositionals;
using hub::cli::OutputRaw;
using hub::cli::Usage;

using hub::cli::commands::AttachmentCommand;
using hub::cli::commands::AuthCommand;
using hub::cli::commands::GitCommand;
using hub::cli::commands::GrantCommand;
using hub::cli::commands::ProjectCommand;
using hub::cli::commands::RepoCommand;
using hub::cli::commands::ServiceAccountCommand;
using hub::cli::commands::RunnerCommand;
using hub::cli::commands::TeamCommand;
using hub::cli::commands::UserCommand;
using hub::cli::commands::ReleaseCommand;
using hub::cli::commands::EnvironmentCommand;
using hub::cli::commands::DeploymentCommand;
using hub::cli::commands::SshCommand;

namespace fs = std::filesystem;

constexpr const char* kCliVersion = "hub-cli 0.1.0";

constexpr const char* kUsage =
    "Usage: hub-cli [global options] <group> <command> [options]\n"
    "\n"
    "Groups:\n"
    "  auth      login, logout, whoami\n"
    "  health    liveness and readiness\n"
    "  user      account administration\n"
    "  team      teams and members\n"
    "  grant     project role grants\n"
    "  service-account  accounts, tokens and credential lifecycle\n"
    "  runner    registration, lifecycle, credentials and active attempts\n"
    "  release   publish, list and read immutable releases\n"
    "  environment  target environments for deployments\n"
    "  deployment  queue, inspect, cancel, roll back and reconcile deployments\n"
    "  ssh       SSH CA, per-environment configuration and user certificates\n"
    "  project   projects and capabilities\n"
    "  repo      repositories, refs, commits, tree, blobs, diff, knowledge\n"
    "  attachment  upload, read, download and delete attachments\n"
    "  git       clone, fetch and push through the Hub Git endpoint\n"
    "  help      show help for a group\n"
    "  version   print the CLI version\n"
    "\n"
    "Global options:\n"
    "  --server URL         Hub base URL (env HUB_URL)\n"
    "  --token TOKEN        session token (env HUB_TOKEN)\n"
    "  --config PATH        config file (env HUB_CONFIG)\n"
    "  --json               print the raw JSON response\n"
    "  --timeout SECONDS    HTTP timeout, 1-300 (default 30)\n"
    "  -h, --help           show help\n";

// ---------------------------------------------------------------------------
// Group: health
// ---------------------------------------------------------------------------

int HealthCommand(Globals& globals, const Config& config, const std::vector<std::string>& tokens) {
    Args args = ParseArgs(tokens, 1, {}, {});
    ExpectPositionals(args, 0, "hub-cli health");
    Api api(globals, config, false);
    const ApiResponse live = api.Request("GET", "/health/live");
    const ApiResponse ready = api.Request("GET", "/health/ready", nullptr, {200, 503});
    const Json::Value ready_body = ParseBody(ready);
    if (globals.json) {
        Json::Value combined = Object();
        combined["live"] = ParseBody(live);
        combined["ready"] = ready_body;
        std::cout << PrettyJson(combined) << '\n';
    } else {
        std::cout << "live: ok\n";
        std::cout << "ready: " << (ready.status == 200 ? "ok" : "not_ready") << '\n';
        for (const auto& name : ready_body.getMemberNames()) {
            if (name != "status") {
                std::cout << name << ": " << Render(ready_body[name]) << '\n';
            }
        }
    }
    return ready.status == 200 ? 0 : 1;
}

// ---------------------------------------------------------------------------
using hub::cli::commands::AttachmentCommand;
using hub::cli::commands::AuthCommand;
using hub::cli::commands::GitCommand;
using hub::cli::commands::GrantCommand;
using hub::cli::commands::ProjectCommand;
using hub::cli::commands::RepoCommand;
using hub::cli::commands::ServiceAccountCommand;
using hub::cli::commands::RunnerCommand;
using hub::cli::commands::TeamCommand;
using hub::cli::commands::UserCommand;
using hub::cli::commands::ReleaseCommand;
using hub::cli::commands::EnvironmentCommand;
using hub::cli::commands::DeploymentCommand;
using hub::cli::commands::SshCommand;

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

void PrintGroupUsage(const std::string& group) {
    static const std::map<std::string, const char*> kGroups = {
        {"auth",
         "Usage: hub-cli auth <login|logout|whoami>\n"
         "  login --username NAME --password-stdin\n"
         "  logout\n"
         "  whoami\n"},
        {"health", "Usage: hub-cli health\n"},
        {"user",
         "Usage: hub-cli user <command>\n"
         "  list [--limit N] [--cursor C]\n"
         "  create --username NAME --password-stdin\n"
         "  get <id>\n"
         "  update <id> [--username N] [--admin true|false] [--active true|false] [--version N]\n"
         "  delete <id> [--version N]\n"
         "  reset-password <id> --password-stdin [--version N]\n"
         "  revoke-sessions <id> [--version N]\n"},
        {"team",
         "Usage: hub-cli team <command>\n"
         "  list|create|get|update|delete ...\n"
         "  members <list|add|remove> <team> [<user>] [--version N]\n"},
        {"grant",
         "Usage: hub-cli grant <command>\n"
         "  list --project P [--limit N] [--cursor C]\n"
         "  add --project P (--user U | --team T) --role R\n"
         "  remove --project P <grant-id> [--version N]\n"},
        {"service-account",
         "Usage: hub-cli service-account <command>\n"
         "  create --name N [--description TEXT]\n"
         "  list [--limit N] [--cursor C] | get <id>\n"
         "  update <id> [--name N] [--description TEXT] [--active true|false] [--version N]\n"
         "  revoke-tokens <id> [--version N]\n"
         "  token create <account> --name N --scopes S [--projects IDS] [--repos IDS] [--days N]\n"
         "  token list <account> [--limit N] [--cursor C]\n"
         "  token revoke <account> <token>\n"
         "  token rotate <account> <token> [--version N]\n"},
        {"runner",
         "Usage: hub-cli runner <command>\n"
         "  create --name N [--platform P] [--labels JSON]\n"
         "  list [--limit N] [--cursor C] | get <id>\n"
         "  update <id> [--name N] [--platform P] [--labels JSON] [--max-concurrency N]\n"
         "              [--status ready|draining|disabled] [--version N]\n"
         "  rotate-credentials <id> [--version N]\n"
         "  attempts <id> [--limit N] [--cursor C]\n"},
        {"release",
         "Usage: hub-cli release <command>\n"
         "  publish <repository-id> --job JOB --version-label LABEL\n"
         "  list <repository-id> [--limit N] [--cursor C]\n"
         "  get <release-id>\n"},
        {"environment",
         "Usage: hub-cli environment <command>\n"
         "  create <project-id> --slug S --name N [--description TEXT]\n"
         "         [--target-platform P] [--target-labels JSON]\n"
         "  list <project-id> [--limit N] [--cursor C] | get <id>\n"
         "  update <id> [--name N] [--description TEXT] [--target-platform P]\n"
         "         [--target-labels JSON] [--state active|blocked] [--version N]\n"
         "  delete <id> [--version N]\n"},
        {"deployment",
         "Usage: hub-cli deployment <command>\n"
         "  create <environment-id> --release RELEASE\n"
         "  get <id> | list <environment-id> [--limit N] [--cursor C]\n"
         "  cancel <id> [--version N] | rollback <id> [--version N]\n"
         "  reconcile <id> --observed succeeded|failed|rolled_back [--release RELEASE]\n"
         "            [--version N]\n"},
        {"ssh",
         "Usage: hub-cli ssh <command>\n"
         "  ca\n"
         "  config get <environment-id>\n"
         "  config create <environment-id> --host H [--port N] --user U [--disabled]\n"
         "  config update <environment-id> [--host H] [--port N] [--user U]\n"
         "                [--enabled true|false] [--version N]\n"
         "  config delete <environment-id> [--version N]\n"
         "  certificate issue <environment-id> --public-key PATH [--ttl N] [--output PATH]\n"
         "  certificate list <environment-id> [--limit N] [--cursor C]\n"},
        {"project",
         "Usage: hub-cli project <command>\n"
         "  list|create|get|update|capabilities ...\n"},
        {"repo",
         "Usage: hub-cli repo <command>\n"
         "  list --project P | create --project P --slug S --name N | get | update | archive |\n"
         "  restore | delete\n"
         "  refs <repo> | commits <repo> [--ref R] [--limit N] [--offset N]\n"
         "  commit <repo> <oid> | tree <repo> [--ref R] [--path P]\n"
         "  blob <repo> <oid> [--output FILE] | diff <repo> --base B --head H [--patch]\n"
         "  knowledge <tree|page|search|status> <repo> [--ref R] [--oid O] [--path P]\n"
         "            [--q TEXT] [--limit N]\n"},
        {"attachment",
         "Usage: hub-cli attachment <command>\n"
         "  upload <repo> --file PATH [--name N] [--content-type T]\n"
         "  get <attachment>\n"
         "  download <attachment> [--output FILE]\n"
         "  delete <attachment> [--version N]\n"},
        {"git",
         "Usage: hub-cli git <command>\n"
         "  clone <repo> [--dir DIR]\n"
         "  fetch <repo> [--dir DIR]\n"
         "  push <repo> [--dir DIR] [--branch B]\n"},
    };
    const auto iterator = kGroups.find(group);
    if (iterator == kGroups.end()) {
        Usage("Unknown group: " + group);
    }
    std::cout << iterator->second;
}

struct Invocation {
    Globals globals;
    std::vector<std::string> tokens;
};

Invocation ExtractGlobals(int argc, char** argv) {
    Invocation invocation;
    for (int index = 1; index < argc; ++index) {
        const std::string token = argv[index];
        const auto take = [&](const char* name) {
            if (index + 1 >= argc) {
                Usage(std::string("Missing value for ") + name);
            }
            return std::string(argv[++index]);
        };
        if (token == "--server") {
            invocation.globals.server = take("--server");
        } else if (token == "--token") {
            invocation.globals.token = take("--token");
        } else if (token == "--config") {
            invocation.globals.config = take("--config");
        } else if (token == "--timeout") {
            invocation.globals.timeout = static_cast<int>(ParseInt(take("--timeout"), "timeout", 1, 300));
        } else if (token == "--json") {
            invocation.globals.json = true;
        } else if (token == "--help" || token == "-h") {
            invocation.globals.help = true;
        } else {
            invocation.tokens.push_back(token);
        }
    }
    return invocation;
}

int Run(Globals& globals, std::vector<std::string>& tokens) {
    if (tokens.empty()) {
        if (globals.help) {
            std::cout << kUsage;
            return 0;
        }
        std::cerr << kUsage;
        return 2;
    }
    const std::string group = tokens[0];
    if (group == "help") {
        if (tokens.size() > 1) {
            PrintGroupUsage(tokens[1]);
        } else {
            std::cout << kUsage;
        }
        return 0;
    }
    if (group == "version") {
        std::cout << kCliVersion << '\n';
        return 0;
    }
    if (globals.help) {
        PrintGroupUsage(group);
        return 0;
    }
    if (group != "auth" && group != "health" && group != "user" && group != "team" &&
        group != "grant" && group != "project" && group != "repo" && group != "git" &&
        group != "attachment" && group != "service-account" && group != "runner" &&
        group != "release" && group != "environment" && group != "deployment" &&
        group != "ssh") {
        Usage("Unknown group: " + group + " (see 'hub-cli --help')");
    }
    const fs::path config_path = ResolveConfigPath(globals.config);
    const Config config = LoadConfig(config_path);
    if (group == "auth") return AuthCommand(globals, config, config_path, tokens);
    if (group == "health") return HealthCommand(globals, config, tokens);
    if (group == "user") return UserCommand(globals, config, tokens);
    if (group == "team") return TeamCommand(globals, config, tokens);
    if (group == "grant") return GrantCommand(globals, config, tokens);
    if (group == "project") return ProjectCommand(globals, config, tokens);
    if (group == "repo") return RepoCommand(globals, config, tokens);
    if (group == "attachment") return AttachmentCommand(globals, config, tokens);
    if (group == "git") return GitCommand(globals, config, tokens);
    if (group == "service-account") return ServiceAccountCommand(globals, config, tokens);
    if (group == "runner") return RunnerCommand(globals, config, tokens);
    if (group == "release") return ReleaseCommand(globals, config, tokens);
    if (group == "environment") return EnvironmentCommand(globals, config, tokens);
    if (group == "deployment") return DeploymentCommand(globals, config, tokens);
    if (group == "ssh") return SshCommand(globals, config, tokens);
    Usage("Unknown group: " + group + " (see 'hub-cli --help')");
}

}

int main(int argc, char** argv) {
    try {
        Invocation invocation = ExtractGlobals(argc, argv);
        return Run(invocation.globals, invocation.tokens);
    } catch (const CliError& error) {
        std::cerr << "hub-cli: " << error.code << ": " << error.what();
        if (!error.request_id.empty()) {
            std::cerr << " (request_id=" << error.request_id << ")";
        }
        std::cerr << '\n';
        return error.exit_code;
    } catch (const std::exception& error) {
        std::cerr << "hub-cli: INTERNAL: " << error.what() << '\n';
        return 1;
    }
}
