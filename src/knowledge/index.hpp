#pragma once

#include "contracts/models.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace hub::platform { class Database; }
namespace hub::repository { class GitService; }

namespace hub::knowledge {

struct Options {
    std::string root{".hub/knowledge"};
    std::vector<std::string> extensions{"md"};
};

class KnowledgeIndex {
public:
    KnowledgeIndex(platform::Database& database, repository::GitService& git);

    void Configure(const Options& options);
    const Options& Configuration() const noexcept { return options_; }
    bool Includes(const std::string& path) const;

    void Refresh(const Repository& repository);
    KnowledgeTree Tree(const Repository& repository, const std::optional<std::string>& ref);
    KnowledgePage Page(const Repository& repository, const std::optional<std::string>& ref,
                       const std::optional<std::string>& oid, const std::string& path);
    KnowledgeSearch Search(const Repository& repository, const std::string& query, int limit);
    // The application supplies only repositories authorized for the current Principal.
    GlobalKnowledgeSearch SearchAcrossRepositories(const std::vector<Repository>& repositories,
                                                   const std::string& query, int limit);
    KnowledgeStatus Status(const Repository& repository);
    void Purge(const std::string& repository_id);

private:
    struct StoredState {
        std::string indexed_oid;
        std::string root;
        std::int64_t page_count{};
        std::string status;
        std::string last_error;
        std::int64_t updated_at{};
    };

    std::optional<StoredState> ReadState(const std::string& repository_id);
    void RecordError(const std::string& repository_id, const std::string& message);

    platform::Database& database_;
    repository::GitService& git_;
    Options options_;
    std::mutex refresh_mutex_;
};

}
