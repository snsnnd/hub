#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

namespace hub::repository {

using git_detail::PathString;
using git_detail::GitUnavailable;
using git_detail::TrimLine;
using git_detail::IsOid;
using git_detail::LowerOid;

CommitReceipt GitService::CommitChanges(const Repository& repository, const GitActor& actor,
                                        const CommitCommand& command) {
    if (!Available()) GitUnavailable();
    auto mutex = MutationMutex(repository.id);
    std::lock_guard lock(*mutex);
    const auto current = store_.Find(repository.id);
    if (!current || current->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    const auto bare = Bare(repository);
    const auto head = RefValue(repository, command.branch);
    if (command.expected_head_oid.has_value() != head.has_value() ||
        (head && *command.expected_head_oid != *head)) {
        throw ApiError(409, "REF_CONFLICT", "目标分支已更新，请重新读取后提交");
    }

    const auto index_path = data_dir_ / "tmp" / ("index-" + platform::NewId());
    std::filesystem::create_directories(index_path.parent_path());
    struct IndexFile {
        std::filesystem::path path;
        ~IndexFile() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } index_file{index_path};
    const std::map<std::string, std::string> index_environment{
        {"GIT_INDEX_FILE", PathString(index_path)}, {"GIT_TERMINAL_PROMPT", "0"}};

    auto require = [](platform::ProcessResult& result, const char* message) {
        if (result.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", message);
    };
    if (head) {
        auto read = RunGit(bare, {"read-tree", *head}, 64 * 1024, std::chrono::seconds(30),
                           index_environment);
        require(read, "Unable to read the base tree");
    } else {
        auto read = RunGit(bare, {"read-tree", "--empty"}, 64 * 1024, std::chrono::seconds(30),
                           index_environment);
        require(read, "Unable to initialize an empty tree");
    }

    auto entry_at = [&](const std::string& path) -> std::optional<std::pair<std::string, std::string>> {
        if (!head) return std::nullopt;
        auto listed = RunGit(bare, {"ls-tree", "-z", *head, "--", path}, 64 * 1024);
        if (listed.exit_code != 0 || listed.output.empty()) return std::nullopt;
        const auto tab = listed.output.find('\t');
        if (tab == std::string::npos) return std::nullopt;
        const std::string_view meta(listed.output.data(), tab);
        const auto first = meta.find(' ');
        const auto second = first == std::string_view::npos ? std::string_view::npos
                                                            : meta.find(' ', first + 1);
        if (first == std::string_view::npos || second == std::string_view::npos) return std::nullopt;
        const std::string mode(meta.substr(0, first));
        const std::string type(meta.substr(first + 1, second - first - 1));
        auto rest = meta.substr(second + 1);
        if (type != "blob" || rest.size() < 40) return std::nullopt;
        return std::make_pair(mode, LowerOid(std::string(rest.substr(0, 40))));
    };

    auto remove_entry = [&](const std::string& path) {
        const std::string record = "0 " + std::string(40, '0') + "\t" + path + "\n";
        auto removed = RunGit(bare, {"update-index", "--index-info"}, 64 * 1024,
                              std::chrono::seconds(30), index_environment, record);
        require(removed, "Unable to stage the deletion");
    };

    for (const auto& change : command.changes) {
        if (change.op == "upsert") {
            auto blob = RunGit(bare, {"hash-object", "-w", "--stdin"}, 64 * 1024,
                               std::chrono::seconds(30), {}, change.content);
            require(blob, "Unable to write the file content");
            const auto oid = TrimLine(blob.output);
            if (!IsOid(oid)) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to write the file content");
            auto updated = RunGit(bare,
                                  {"update-index", "--add", "--cacheinfo", "100644", LowerOid(oid),
                                   change.path},
                                  64 * 1024, std::chrono::seconds(30), index_environment);
            require(updated, "Unable to stage the file");
        } else if (change.op == "delete") {
            remove_entry(change.path);
        } else {
            const auto source = entry_at(change.from);
            if (!source) throw ApiError(400, "INVALID_ARGUMENT", "rename 源路径不存在");
            remove_entry(change.from);
            auto added = RunGit(bare,
                                {"update-index", "--add", "--cacheinfo", source->first,
                                 source->second, change.path},
                                64 * 1024, std::chrono::seconds(30), index_environment);
            require(added, "Unable to stage the rename");
        }
    }

    auto written = RunGit(bare, {"write-tree"}, 64 * 1024, std::chrono::seconds(30), index_environment);
    require(written, "Unable to write the tree");
    const auto tree = TrimLine(written.output);
    if (!IsOid(tree)) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to write the tree");

    const std::map<std::string, std::string> identity{
        {"GIT_AUTHOR_NAME", actor.name},
        {"GIT_AUTHOR_EMAIL", actor.name + "@hub.invalid"},
        {"GIT_COMMITTER_NAME", "Hub"},
        {"GIT_COMMITTER_EMAIL", "hub@hub.invalid"},
        {"GIT_TERMINAL_PROMPT", "0"}};
    std::vector<std::string> commit_arguments{"commit-tree", LowerOid(tree)};
    if (head) {
        commit_arguments.push_back("-p");
        commit_arguments.push_back(*head);
    }
    commit_arguments.push_back("-m");
    commit_arguments.push_back(command.message);
    auto committed = RunGit(bare, std::move(commit_arguments), 64 * 1024,
                            std::chrono::seconds(30), identity);
    require(committed, "Unable to write the commit");
    const auto commit_oid = LowerOid(TrimLine(committed.output));
    if (!IsOid(commit_oid)) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to write the commit");

    const auto operation_id = platform::NewId();
    store_.InsertOperation(GitOperation{operation_id, repository.id, "prepared", actor.id,
                                        platform::NowMs(),
                                        {{command.branch, head.value_or(std::string(40, '0')),
                                          commit_oid}}});
    std::vector<std::string> update{"update-ref", command.branch, commit_oid,
                                    head.value_or(std::string(40, '0'))};
    auto updated = RunGit(bare, std::move(update), 64 * 1024);
    if (updated.exit_code != 0) {
        Reconcile(operation_id);
        throw ApiError(409, "REF_CONFLICT", "目标分支已更新，请重新读取后提交");
    }
    Reconcile(operation_id);
    return CommitReceipt{operation_id, commit_oid, commit_oid};
}

} // namespace hub::repository
