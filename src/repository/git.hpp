#pragma once

#include "contracts/models.hpp"
#include "platform/process.hpp"
#include "repository/store.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hub::platform { class Database; }

namespace hub::repository {

struct GitHttpRequest {
    std::string method;
    std::string path_info;
    std::string query;
    std::string content_type;
    std::string git_protocol;
    std::string remote_address;
    // Borrowed until the synchronous Serve/ServeGit call returns (including process I/O joins).
    std::string_view body;
    std::filesystem::path hook_executable;
    std::string request_id;
};

struct GitHttpResponse {
    int status{200};
    std::vector<std::pair<std::string, std::string>> headers;
    // File-backed, single-consumer pull stream. A null buffer releases this callback's
    // shared file reference; destruction also releases it, including for unsent responses.
    std::function<std::size_t(char*, std::size_t)> read_body;
    std::size_t body_size{};
    bool refs_changed{};
};

struct GitActor {
    std::string id;
    std::string name;
};

class PreparedRepository {
public:
    PreparedRepository(std::filesystem::path staging, std::filesystem::path final);
    ~PreparedRepository();
    PreparedRepository(const PreparedRepository&) = delete;
    PreparedRepository& operator=(const PreparedRepository&) = delete;
    PreparedRepository(PreparedRepository&& other) noexcept;
    PreparedRepository& operator=(PreparedRepository&& other) noexcept;

    void Publish();
    void Commit();

private:
    void Cleanup() noexcept;
    std::filesystem::path staging_;
    std::filesystem::path final_;
    bool published_{};
    bool committed_{};
};

class GitService {
public:
    GitService(const std::filesystem::path& data_dir, platform::Database& database, Store& store);
    bool Available();
    PreparedRepository Prepare(const std::string& id, const std::string& default_branch);
    void CleanupStaging(const std::string& id);
    void MoveToTrash(const std::string& id);
    void RestoreFromTrash(const std::string& id);
    void PurgeTrash(const std::string& id);
    void SetDefaultBranch(const std::string& id, const std::string& branch);
    void RecoverOperations();
    RepositoryReconcile ReconcileRepository(const std::string& repository_id, bool accept_current);
    GitHttpResponse Serve(const Repository& repository, const std::string& actor_id,
                          const std::string& token_digest, bool write,
                          const GitHttpRequest& request);

    std::vector<GitRef> ListRefs(const Repository& repository);
    CommitPage ListCommits(const Repository& repository, const std::optional<std::string>& ref,
                           int limit, std::int64_t offset);
    CommitDetail GetCommit(const Repository& repository, const std::string& oid);
    TreeListing GetTree(const Repository& repository, const std::optional<std::string>& ref,
                        const std::string& path);
    BlobContent GetBlob(const Repository& repository, const std::string& oid);
    DiffResult GetDiff(const Repository& repository, const std::string& base, const std::string& head);
    std::optional<std::string> ReadFile(const Repository& repository, const std::string& commit_oid,
                                        const std::string& path, std::size_t max_size);
    std::string Archive(const Repository& repository, const std::string& commit_oid);

    std::optional<std::string> ResolveCommit(const Repository& repository,
                                             const std::optional<std::string>& ref);
    std::optional<std::string> DefaultBranchOid(const Repository& repository);
    GitRef CreateRef(const Repository& repository, const GitActor& actor,
                     const std::string& name, const std::string& oid);
    void DeleteRef(const Repository& repository, const GitActor& actor,
                   const std::string& name, const std::string& expected_oid);
    CommitReceipt CommitChanges(const Repository& repository, const GitActor& actor,
                                const CommitCommand& command);

    const std::filesystem::path& Root() const noexcept { return root_; }
    std::shared_ptr<std::mutex> LockRepository(const std::string& id);

private:
    std::shared_ptr<std::mutex> MutationMutex(const std::string& id);
    void Reconcile(const std::string& operation_id);
    OperationResolution Evaluate(const Repository& repository, const GitOperation& operation,
                                 bool accept_current);
    std::optional<std::string> RefValue(const Repository& repository, const std::string& name);
    std::filesystem::path Bare(const Repository& repository) const;
    platform::ProcessResult RunGit(const std::filesystem::path& bare,
                                   std::vector<std::string> arguments, std::size_t limit,
                                   std::chrono::milliseconds timeout = std::chrono::seconds(30),
                                   const std::map<std::string, std::string>& environment = {},
                                   std::string_view input = {}) const;
    std::string Resolve(const Repository& repository, const std::optional<std::string>& ref,
                        const char* peel) const;

    std::filesystem::path root_;
    std::filesystem::path data_dir_;
    std::filesystem::path database_path_;
    platform::Database& database_;
    Store& store_;
    std::mutex mutex_map_mutex_;
    std::map<std::string, std::weak_ptr<std::mutex>> mutexes_;
    std::once_flag availability_once_;
    bool available_{};
};

}
