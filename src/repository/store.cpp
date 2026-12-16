#include "repository/store.hpp"

#include "platform/database.hpp"

namespace hub::repository {
namespace {

Repository ReadRepository(platform::Statement& query) {
    return Repository{query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
                      query.Text(5), query.Text(6), query.Text(7), query.Int64(8), query.Text(9),
                      query.Int64(10)};
}

GitOperation ReadOperation(platform::Statement& query) {
    return GitOperation{query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Int64(4), {}};
}

void ReadRefs(sqlite3* database, GitOperation& operation) {
    platform::Statement refs(database,
        "SELECT ref_name,old_oid,new_oid FROM git_operation_refs WHERE operation_id=? ORDER BY ref_name");
    refs.Bind(1, operation.id);
    while (refs.Step()) operation.refs.push_back({refs.Text(0), refs.Text(1), refs.Text(2)});
}

}

Store::Store(platform::Database& database) : database_(database) {}

void Store::Insert(const Repository& repository) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement insert(database,
            "INSERT INTO repository_repositories(id,project_id,slug,name,description,default_branch,object_format,"
            "state,version,created_by,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
        insert.Bind(1, repository.id);
        insert.Bind(2, repository.project_id);
        insert.Bind(3, repository.slug);
        insert.Bind(4, repository.name);
        insert.Bind(5, repository.description);
        insert.Bind(6, repository.default_branch);
        insert.Bind(7, repository.object_format);
        insert.Bind(8, repository.state);
        insert.Bind(9, repository.version);
        insert.Bind(10, repository.created_by);
        insert.Bind(11, repository.created_at);
        insert.Step();
    });
}

std::optional<Repository> Store::Find(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<Repository> {
        platform::Statement query(database,
            "SELECT id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at "
            "FROM repository_repositories WHERE id=? AND deleted_at=0");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadRepository(query);
    });
}

std::optional<Repository> Store::FindDeleted(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<Repository> {
        platform::Statement query(database,
            "SELECT id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at "
            "FROM repository_repositories WHERE id=? AND deleted_at>0");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadRepository(query);
    });
}

std::vector<Repository> Store::List(const std::string& project_id, const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at "
            "FROM repository_repositories WHERE project_id=? AND state!='provisioning' AND deleted_at=0 AND id>? ORDER BY id LIMIT ?");
        query.Bind(1, project_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Repository> result;
        while (query.Step()) result.push_back(ReadRepository(query));
        return result;
    });
}

std::vector<Repository> Store::ListDeleted(const std::string& project_id, const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at "
            "FROM repository_repositories WHERE project_id=? AND state!='provisioning' AND deleted_at>0 AND id>? ORDER BY id LIMIT ?");
        query.Bind(1, project_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Repository> result;
        while (query.Step()) result.push_back(ReadRepository(query));
        return result;
    });
}

std::vector<Repository> Store::ListSearchCandidates() {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at "
            "FROM repository_repositories WHERE state!='provisioning' AND deleted_at=0 ORDER BY id");
        std::vector<Repository> result;
        while (query.Step()) result.push_back(ReadRepository(query));
        return result;
    });
}

std::vector<Repository> Store::ListByState(const std::string& state) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at "
            "FROM repository_repositories WHERE state=? ORDER BY id");
        query.Bind(1, state);
        std::vector<Repository> result;
        while (query.Step()) result.push_back(ReadRepository(query));
        return result;
    });
}

void Store::SetState(const std::string& id, const std::string& state) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE repository_repositories SET state=?,version=version+1 WHERE id=?");
        update.Bind(1, state);
        update.Bind(2, id);
        update.Step();
    });
}

bool Store::Update(const Repository& repository, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE repository_repositories SET slug=?,name=?,description=?,default_branch=?,version=? "
            "WHERE id=? AND version=? AND deleted_at=0");
        update.Bind(1, repository.slug);
        update.Bind(2, repository.name);
        update.Bind(3, repository.description);
        update.Bind(4, repository.default_branch);
        update.Bind(5, repository.version);
        update.Bind(6, repository.id);
        update.Bind(7, expected_version);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

bool Store::SetLifecycle(const std::string& id, const std::string& from, const std::string& to,
                         std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE repository_repositories SET state=?,version=version+1 "
            "WHERE id=? AND state=? AND version=? AND deleted_at=0");
        update.Bind(1, to);
        update.Bind(2, id);
        update.Bind(3, from);
        update.Bind(4, expected_version);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

bool Store::MarkDeleted(const std::string& id, std::int64_t deleted_at, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE repository_repositories SET deleted_at=?,version=version+1 "
            "WHERE id=? AND version=? AND deleted_at=0");
        update.Bind(1, deleted_at);
        update.Bind(2, id);
        update.Bind(3, expected_version);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

bool Store::ClearDeleted(const std::string& id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE repository_repositories SET deleted_at=0,version=version+1 "
            "WHERE id=? AND version=? AND deleted_at>0");
        update.Bind(1, id);
        update.Bind(2, expected_version);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

std::vector<std::string> Store::DeletedBefore(std::int64_t cutoff) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id FROM repository_repositories WHERE deleted_at>0 AND deleted_at<=? ORDER BY deleted_at");
        query.Bind(1, cutoff);
        std::vector<std::string> result;
        while (query.Step()) result.push_back(query.Text(0));
        return result;
    });
}

void Store::Purge(const std::string& id) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement remove(database,
            "DELETE FROM repository_repositories WHERE id=? AND deleted_at>0");
        remove.Bind(1, id);
        remove.Step();
    });
}

void Store::MarkReady(const std::string& id) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE repository_repositories SET state='ready' WHERE id=? AND state='provisioning'");
        update.Bind(1, id);
        update.Step();
    });
}

void Store::DeleteProvisioning(const std::string& id) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement remove(database,
            "DELETE FROM repository_repositories WHERE id=? AND state='provisioning'");
        remove.Bind(1, id);
        remove.Step();
    });
}

void Store::InsertOperation(const GitOperation& operation) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement insert(database,
            "INSERT INTO git_operations(id,repository_id,state,actor_id,created_at) VALUES(?,?,?,?,?)");
        insert.Bind(1, operation.id);
        insert.Bind(2, operation.repository_id);
        insert.Bind(3, operation.state);
        insert.Bind(4, operation.actor_id);
        insert.Bind(5, operation.created_at);
        insert.Step();
        for (const auto& update : operation.refs) {
            platform::Statement ref(database,
                "INSERT INTO git_operation_refs(operation_id,ref_name,old_oid,new_oid) VALUES(?,?,?,?)");
            ref.Bind(1, operation.id);
            ref.Bind(2, update.name);
            ref.Bind(3, update.old_oid);
            ref.Bind(4, update.new_oid);
            ref.Step();
        }
    });
}

std::optional<GitOperation> Store::FindOperation(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<GitOperation> {
        platform::Statement query(database,
            "SELECT id,repository_id,state,actor_id,created_at FROM git_operations WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        auto operation = ReadOperation(query);
        ReadRefs(database, operation);
        return operation;
    });
}

std::vector<GitOperation> Store::PendingOperations() {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,repository_id,state,actor_id,created_at FROM git_operations "
            "WHERE state IN ('prepared','uncertain') ORDER BY created_at,id");
        std::vector<GitOperation> result;
        while (query.Step()) result.push_back(ReadOperation(query));
        for (auto& operation : result) ReadRefs(database, operation);
        return result;
    });
}

void Store::SetOperationState(const std::string& id, const std::string& state, std::int64_t confirmed_at) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE git_operations SET state=?,confirmed_at=? WHERE id=?");
        update.Bind(1, state);
        update.Bind(2, confirmed_at);
        update.Bind(3, id);
        update.Step();
    });
}

std::vector<GitOperation> Store::PendingOperationsFor(const std::string& repository_id) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,repository_id,state,actor_id,created_at FROM git_operations "
            "WHERE repository_id=? AND state IN ('prepared','uncertain') ORDER BY created_at,id");
        query.Bind(1, repository_id);
        std::vector<GitOperation> result;
        while (query.Step()) result.push_back(ReadOperation(query));
        for (auto& operation : result) ReadRefs(database, operation);
        return result;
    });
}

int Store::CountPendingOperations(const std::string& repository_id) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT COUNT(*) FROM git_operations WHERE repository_id=? AND state IN ('prepared','uncertain')");
        query.Bind(1, repository_id);
        return query.Step() ? static_cast<int>(query.Int64(0)) : 0;
    });
}

void Store::SetRefNewOid(const std::string& operation_id, const std::string& ref_name,
                         const std::string& new_oid) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE git_operation_refs SET new_oid=? WHERE operation_id=? AND ref_name=?");
        update.Bind(1, new_oid);
        update.Bind(2, operation_id);
        update.Bind(3, ref_name);
        update.Step();
    });
}

}
