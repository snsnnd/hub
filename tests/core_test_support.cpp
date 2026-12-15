#include "core_test_support.hpp"

#include <chrono>

namespace hub::tests {

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void ExpectError(int status, const std::string& code, const std::function<void()>& action,
                 const std::source_location& location) {
    try {
        action();
    } catch (const hub::ApiError& error) {
        Check(error.status() == status,
              "Unexpected error status " + std::to_string(error.status()) + " (" + error.code() +
                  ") expected " + std::to_string(status) + " at line " +
                  std::to_string(location.line()));
        Check(error.code() == code, "Unexpected error code: " + error.code());
        return;
    }
    throw std::runtime_error("Expected error: " + code + " at line " +
                             std::to_string(location.line()));
}

std::string SeedRevision(const std::filesystem::path& bare) {
    const auto tree = hub::platform::RunProcess(
        {{"git", "--git-dir", bare.string(), "mktree"}, {}, {}, 64 * 1024, std::chrono::seconds(30)});
    Check(tree.exit_code == 0 && tree.output.size() >= 40, "Unable to write a Git tree");
    const std::map<std::string, std::string> identity{
        {"GIT_AUTHOR_NAME", "Hub Test"}, {"GIT_AUTHOR_EMAIL", "hub@example.test"},
        {"GIT_COMMITTER_NAME", "Hub Test"}, {"GIT_COMMITTER_EMAIL", "hub@example.test"}};
    const auto commit = hub::platform::RunProcess(
        {{"git", "--git-dir", bare.string(), "commit-tree", tree.output.substr(0, 40), "-m", "seed"},
         identity, {}, 64 * 1024, std::chrono::seconds(30)});
    Check(commit.exit_code == 0, "Unable to write a Git commit: " + commit.error);
    Check(commit.output.size() >= 40, "Git object id is invalid");
    return commit.output.substr(0, 40);
}

void WriteRef(const std::filesystem::path& bare, const std::string& name, const std::string& oid) {
    const auto reference = hub::platform::RunProcess(
        {{"git", "--git-dir", bare.string(), "update-ref", name, oid}, {}, {}, 64 * 1024,
         std::chrono::seconds(30)});
    Check(reference.exit_code == 0, "Unable to write a Git ref: " + reference.error);
}

std::string WriteBlob(const std::filesystem::path& bare, const std::string& content) {
    const auto result = hub::platform::RunProcess(
        {{"git", "--git-dir", bare.string(), "hash-object", "-w", "--stdin"}, {}, content, 64 * 1024,
         std::chrono::seconds(30)});
    Check(result.exit_code == 0 && result.output.size() >= 40, "Unable to write a Git blob");
    return result.output.substr(0, 40);
}

std::string WriteTree(const std::filesystem::path& bare,
                      const std::map<std::string, std::string>& entries) {
    std::string input;
    for (const auto& [name, meta] : entries) {
        input += meta + "\t" + name + "\n";
    }
    const auto result = hub::platform::RunProcess(
        {{"git", "--git-dir", bare.string(), "mktree"}, {}, input, 64 * 1024, std::chrono::seconds(30)});
    Check(result.exit_code == 0 && result.output.size() >= 40,
          "Unable to write a Git tree: " + result.error);
    return result.output.substr(0, 40);
}

std::string WriteCommit(const std::filesystem::path& bare, const std::string& tree,
                        const std::string& parent, const std::string& message,
                        const std::string& date) {
    std::vector<std::string> arguments{"git", "--git-dir", bare.string(), "commit-tree", tree};
    if (!parent.empty()) {
        arguments.push_back("-p");
        arguments.push_back(parent);
    }
    arguments.push_back("-m");
    arguments.push_back(message);
    const std::map<std::string, std::string> identity{
        {"GIT_AUTHOR_NAME", "Hub Test"}, {"GIT_AUTHOR_EMAIL", "hub@example.test"},
        {"GIT_COMMITTER_NAME", "Hub Test"}, {"GIT_COMMITTER_EMAIL", "hub@example.test"},
        {"GIT_AUTHOR_DATE", date}, {"GIT_COMMITTER_DATE", date}};
    const auto result = hub::platform::RunProcess(
        {arguments, identity, {}, 64 * 1024, std::chrono::seconds(30)});
    Check(result.exit_code == 0, "Unable to write a Git commit: " + result.error);
    return result.output.substr(0, 40);
}

void InsertPreparedOperation(SqlConnection& database, const std::string& id,
                             const std::string& repository_id, const std::string& actor_id,
                             const std::string& name, const std::string& from, const std::string& to,
                             std::int64_t created_at) {
    hub::platform::Statement operation(database.Get(),
        "INSERT INTO git_operations(id,repository_id,state,actor_id,created_at) VALUES(?,?,'prepared',?,?)");
    operation.Bind(1, id);
    operation.Bind(2, repository_id);
    operation.Bind(3, actor_id);
    operation.Bind(4, created_at);
    operation.Step();
    hub::platform::Statement update(database.Get(),
        "INSERT INTO git_operation_refs(operation_id,ref_name,old_oid,new_oid) VALUES(?,?,?,?)");
    update.Bind(1, id);
    update.Bind(2, name);
    update.Bind(3, from);
    update.Bind(4, to);
    update.Step();
}

}  // namespace hub::tests
