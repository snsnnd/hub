#pragma once

#include "contracts/models.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::platform { class Database; }

namespace hub::repository {

struct RefUpdate {
    std::string name;
    std::string old_oid;
    std::string new_oid;
};

struct GitOperation {
    std::string id;
    std::string repository_id;
    std::string state;
    std::string actor_id;
    std::int64_t created_at{};
    std::vector<RefUpdate> refs;
};

struct RefResolution {
    std::string name;
    std::string old_oid;
    std::string new_oid;
    std::optional<std::string> actual_oid;
    std::string outcome;
};

struct OperationResolution {
    std::string operation_id;
    std::string state;
    bool accepted{};
    std::vector<RefResolution> refs;
};

struct RepositoryReconcile {
    std::string repository_id;
    std::string state;
    std::vector<OperationResolution> operations;
};

class Store {
public:
    explicit Store(platform::Database& database);
    void Insert(const Repository& repository);
    std::optional<Repository> Find(const std::string& id);
    std::optional<Repository> FindDeleted(const std::string& id);
    std::vector<Repository> List(const std::string& project_id, const std::string& after, int count);
    std::vector<Repository> ListDeleted(const std::string& project_id, const std::string& after, int count);
    std::vector<Repository> ListByState(const std::string& state);
    std::vector<Repository> ListSearchCandidates();
    void SetState(const std::string& id, const std::string& state);
    bool Update(const Repository& repository, std::int64_t expected_version);
    bool SetLifecycle(const std::string& id, const std::string& from, const std::string& to,
                      std::int64_t expected_version);
    bool MarkDeleted(const std::string& id, std::int64_t deleted_at, std::int64_t expected_version);
    bool ClearDeleted(const std::string& id, std::int64_t expected_version);
    std::vector<std::string> DeletedBefore(std::int64_t cutoff);
    void Purge(const std::string& id);
    void MarkReady(const std::string& id);
    void DeleteProvisioning(const std::string& id);
    void InsertOperation(const GitOperation& operation);
    std::optional<GitOperation> FindOperation(const std::string& id);
    std::vector<GitOperation> PendingOperations();
    std::vector<GitOperation> PendingOperationsFor(const std::string& repository_id);
    int CountPendingOperations(const std::string& repository_id);
    void SetOperationState(const std::string& id, const std::string& state, std::int64_t confirmed_at);
    void SetRefNewOid(const std::string& operation_id, const std::string& ref_name, const std::string& new_oid);

private:
    platform::Database& database_;
};

}
