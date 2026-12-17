#pragma once

#include "contracts/models.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::platform { class Database; }

namespace hub::project {

struct Cursor {
    std::int64_t created_at;
    std::string id;
};

class Store {
public:
    explicit Store(platform::Database& database);
    void Insert(const Project& project);
    std::optional<Project> Find(const std::string& id);
    std::optional<Project> FindDeleted(const std::string& id);
    std::vector<Project> ListAfter(const std::optional<Cursor>& cursor, const std::string& q = "",
                                   bool deleted = false);
    bool Update(const Project& project, std::int64_t expected_version);
    bool MarkDeleted(const std::string& id, std::int64_t expected_version);
    bool Restore(const std::string& id, std::int64_t expected_version);
    bool Purge(const std::string& id);
    void MarkCascadeRepository(const std::string& project_id, const std::string& repository_id);
    std::vector<std::string> CascadeRepositories(const std::string& project_id);
    void ClearCascadeRepository(const std::string& project_id, const std::string& repository_id);

private:
    platform::Database& database_;
};

}
