#include "contracts/error.hpp"
#include "identity_access/store.hpp"
#include "platform/crypto.hpp"
#include "platform/database.hpp"
#include "platform/observability.hpp"
#include "platform/process.hpp"
#include "repository/store.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::string RequiredEnvironment(const char* name) {
    const char* value = std::getenv(name);
    if (!value || !*value) throw hub::ApiError(500, "HOOK_ENVIRONMENT_INVALID", "Git hook environment is incomplete");
    return value;
}

const char* HookErrorCode(const hub::ApiError& error) noexcept {
    for (const char* code : {"HOOK_ENVIRONMENT_INVALID", "HOOK_INPUT_INVALID", "PUSH_REJECTED",
                             "HOOK_ARGUMENT_INVALID", "HOOK_STATE_INVALID"}) {
        if (error.code() == code) return code;
    }
    return "HOOK_FAILED";
}

void AuditHookFailure(const char* mode) noexcept {
    try {
        const char* path = std::getenv("HUB_DB_PATH");
        const char* target = std::getenv("HUB_REPOSITORY_ID");
        if (!path || !*path || !target || !*target) return;
        hub::platform::Database database(path);
        const auto& context = hub::platform::CurrentRequestContext();
        database.AppendAudit({0, hub::platform::NewId(), context.request_id, context.actor_id,
            "GitHookRejected", std::string_view(mode) == "pre-receive" ? "denied" : "failure",
            target, hub::platform::NowMs()});
    } catch (...) { hub::platform::LogEvent("error", "audit.write_failed"); }
}

void LogHookResult(const char* mode, const char* error_code = nullptr) noexcept {
    try {
        std::map<std::string, std::string> fields{
            {"hook_mode", mode}, {"exit_code", error_code ? "1" : "0"}};
        if (error_code) fields.emplace("error_code", error_code);
        hub::platform::LogEvent(error_code ? "error" : "info",
                                error_code ? "hook.failed" : "hook.succeeded", fields);
    } catch (...) {
        // Hook acceptance and rejection must not depend on log field allocation.
    }
}


bool HexOid(std::string_view value) {
    return (value.size() == 40 || value.size() == 64) &&
           std::all_of(value.begin(), value.end(), [](unsigned char byte) {
               return std::isxdigit(byte) != 0;
           });
}

bool SafeRef(std::string_view value) {
    if (value.size() <= 5 || value.size() > 1024 || value.rfind("refs/", 0) != 0 ||
        value == "@" || value.find("//") != std::string_view::npos ||
        value.find("..") != std::string_view::npos || value.find("@{") != std::string_view::npos ||
        value.back() == '/' || value.back() == '.') {
        return false;
    }
    std::size_t start = 5;
    while (start < value.size()) {
        const auto end = value.find('/', start);
        const auto component = value.substr(start, end == std::string_view::npos ?
                                                   value.size() - start : end - start);
        if (component.empty() || component.front() == '.' || component.back() == '.' ||
            (component.size() >= 5 && component.substr(component.size() - 5) == ".lock")) {
            return false;
        }
        for (const unsigned char byte : component) {
            if (byte <= 0x20 || byte == 0x7f || byte == '~' || byte == '^' || byte == ':' ||
                byte == '?' || byte == '*' || byte == '[' || byte == '\\') {
                return false;
            }
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return true;
}

std::vector<hub::repository::RefUpdate> ReadUpdates() {
    std::vector<hub::repository::RefUpdate> updates;
    std::string line;
    std::size_t total{};
    std::set<std::string> names;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        total += line.size() + 1;
        if (total > 4 * 1024 * 1024 || updates.size() >= 10000) {
            throw hub::ApiError(400, "HOOK_INPUT_INVALID", "Push updates exceed the supported limit");
        }
        const auto first = line.find(' ');
        const auto second = first == std::string::npos ? first : line.find(' ', first + 1);
        if (first == std::string::npos || second == std::string::npos ||
            line.find(' ', second + 1) != std::string::npos) {
            throw hub::ApiError(400, "HOOK_INPUT_INVALID", "Push update is malformed");
        }
        hub::repository::RefUpdate update{line.substr(second + 1), line.substr(0, first),
                                          line.substr(first + 1, second - first - 1)};
        if (!HexOid(update.old_oid) || !HexOid(update.new_oid) || !SafeRef(update.name)) {
            throw hub::ApiError(400, "HOOK_INPUT_INVALID", "Push update is invalid");
        }
        if (!names.insert(update.name).second) {
            throw hub::ApiError(400, "HOOK_INPUT_INVALID", "Push contains duplicate refs");
        }
        updates.push_back(std::move(update));
    }
    if (!std::cin.eof() || updates.empty()) {
        throw hub::ApiError(400, "HOOK_INPUT_INVALID", "Push did not contain ref updates");
    }
    return updates;
}

bool Zero(std::string_view value) {
    return std::all_of(value.begin(), value.end(), [](char byte) { return byte == '0'; });
}

bool Has(const std::vector<std::string>& actions, const char* action) {
    return std::find(actions.begin(), actions.end(), action) != actions.end();
}

bool Contains(const std::vector<std::string>& values, const std::string& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

void Reject(const std::string& message) {
    throw hub::ApiError(403, "PUSH_REJECTED", message);
}

void PreReceive() {
    const auto database_path = RequiredEnvironment("HUB_DB_PATH");
    const auto token_digest = RequiredEnvironment("HUB_TOKEN_DIGEST");
    const auto actor_id = RequiredEnvironment("HUB_ACTOR_ID");
    const auto project_id = RequiredEnvironment("HUB_PROJECT_ID");
    const auto repository_id = RequiredEnvironment("HUB_REPOSITORY_ID");
    const auto default_branch = RequiredEnvironment("HUB_DEFAULT_BRANCH");
    const auto operation_id = RequiredEnvironment("HUB_OPERATION_ID");
    const auto updates = ReadUpdates();

    hub::platform::Database database(database_path);
    hub::identity::Store identities(database);
    hub::repository::Store repositories(database);
    database.Transaction([&] {
        const auto repository = repositories.Find(repository_id);
        if (!repository || repository->project_id != project_id || repository->state != "ready") {
            Reject("Repository is not writable");
        }
        const char* principal_kind = std::getenv("HUB_PRINCIPAL_KIND");
        std::vector<std::string> actions;
        if (principal_kind && std::string_view(principal_kind) == "human") {
            const auto actor = identities.SessionUser(token_digest, hub::platform::NowMs());
            if (!actor || actor->id != actor_id) Reject("Authentication expired before refs were updated");
            actions = actor->is_admin
                ? std::vector<std::string>{"repository.write", "repository.refs.manage"}
                : identities.Capabilities(actor->id, project_id);
        } else if (principal_kind && std::string_view(principal_kind) == "agent") {
            const auto agent = identities.AuthenticateAgentToken(token_digest, hub::platform::NowMs());
            const auto expected_actor = agent
                ? "service_account:" + agent->service_account_id : std::string{};
            if (!agent || expected_actor != actor_id || !Contains(agent->repository_ids, repository_id)) {
                Reject("Authentication expired before refs were updated");
            }
            const auto granted = identities.ServiceAccountCapabilities(agent->service_account_id, project_id);
            for (const auto& scope : agent->scopes) {
                if (Contains(granted, scope)) actions.push_back(scope);
            }
        } else {
            Reject("Git hook principal kind is invalid");
        }
        if (!Has(actions, "repository.write")) Reject("Repository write permission is required");

        const auto protected_ref = "refs/heads/" + default_branch;
        for (const auto& update : updates) {
            if (principal_kind && std::string_view(principal_kind) == "agent" &&
                update.name.rfind("refs/heads/agent/", 0) != 0) {
                Reject("Agents may update refs/heads/agent/* branches only");
            }
            if (!Has(actions, "repository.refs.manage") && update.name.rfind("refs/heads/", 0) != 0) {
                Reject("Developers may update branches only");
            }
            if (update.name == protected_ref) {
                if (Zero(update.new_oid)) Reject("The default branch cannot be deleted");
                if (!Zero(update.old_oid)) {
                    const auto result = hub::platform::RunProcess({
                        {"git", "merge-base", "--is-ancestor", update.old_oid, update.new_oid},
                        {}, {}, 64 * 1024, std::chrono::seconds(30)});
                    if (result.exit_code != 0) Reject("Non-fast-forward updates to the default branch are not allowed");
                }
            }
        }
        repositories.InsertOperation({operation_id, repository_id, "prepared", actor_id,
                                      hub::platform::NowMs(), updates});
    });
}

void PostReceive() {
    const auto database_path = RequiredEnvironment("HUB_DB_PATH");
    const auto actor_id = RequiredEnvironment("HUB_ACTOR_ID");
    const auto repository_id = RequiredEnvironment("HUB_REPOSITORY_ID");
    const auto operation_id = RequiredEnvironment("HUB_OPERATION_ID");
    const auto updates = ReadUpdates();

    hub::platform::Database database(database_path);
    hub::repository::Store repositories(database);
    database.Transaction([&] {
        const auto operation = repositories.FindOperation(operation_id);
        if (!operation || operation->state != "prepared" || operation->repository_id != repository_id ||
            operation->actor_id != actor_id || operation->refs.size() != updates.size()) {
            throw hub::ApiError(500, "HOOK_STATE_INVALID", "Git operation state is inconsistent");
        }
        for (std::size_t index = 0; index < updates.size(); ++index) {
            const auto& actual = updates[index];
            const auto found = std::find_if(operation->refs.begin(), operation->refs.end(), [&](const auto& prepared) {
                return prepared.name == actual.name && prepared.old_oid == actual.old_oid && prepared.new_oid == actual.new_oid;
            });
            if (found == operation->refs.end()) {
                throw hub::ApiError(500, "HOOK_STATE_INVALID", "Git operation refs are inconsistent");
            }
        }
        const auto repository = repositories.Find(repository_id);
        if (!repository) throw hub::ApiError(500, "HOOK_STATE_INVALID", "Repository metadata is missing");
        repositories.SetOperationState(operation_id, "confirmed", hub::platform::NowMs());
        database.AppendEvent({hub::platform::NewId(), "RepositoryRefsChanged", repository_id,
                              repository->version, actor_id, hub::platform::NowMs(), "{}"});
    });
}

}

int main(int argc, char** argv) {
    // Git forwards hook stderr to its client. Keep operational JSON out of the
    // sideband/CGI stream while preserving existing human-readable rejections.
    hub::platform::UseLogFile({});
    if (const char* database = std::getenv("HUB_DB_PATH")) {
        try {
            hub::platform::UseLogFile(std::filesystem::path(database).parent_path().parent_path() /
                                      "logs" / "hooks.jsonl");
        } catch (...) { /* An unavailable log sink must not reject a push. */ }
    }
    std::optional<hub::platform::RequestScope> request_scope;
    const char* hook_mode = "unknown";
    try {
        const char* request_id = std::getenv("HUB_REQUEST_ID");
        const char* actor_id = std::getenv("HUB_ACTOR_ID");
        request_scope.emplace(hub::platform::RequestContext{
            request_id ? request_id : "", actor_id ? actor_id : ""});
        if (argc != 2) throw hub::ApiError(400, "HOOK_ARGUMENT_INVALID", "Git hook mode is required");
        const std::string mode = argv[1];
        if (mode == "pre-receive") {
            hook_mode = "pre-receive";
            PreReceive();
        } else if (mode == "post-receive") {
            hook_mode = "post-receive";
            PostReceive();
        } else {
            throw hub::ApiError(400, "HOOK_ARGUMENT_INVALID", "Unknown Git hook mode");
        }
        LogHookResult(hook_mode);
        return 0;
    } catch (const hub::ApiError& error) {
        LogHookResult(hook_mode, HookErrorCode(error));
        AuditHookFailure(hook_mode);
        std::cerr << "hub: " << error.what() << '\n';
    } catch (const std::exception&) {
        LogHookResult(hook_mode, "HOOK_FAILED");
        AuditHookFailure(hook_mode);
        std::cerr << "hub: Git hook failed\n";
    }
    return 1;
}
