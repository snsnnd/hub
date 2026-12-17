#include "platform/database.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/observability.hpp"

#include <limits>

namespace hub::platform {
namespace {

[[noreturn]] void Fail(sqlite3* database, int result) {
    const int primary = result & 0xff;
    if (primary == SQLITE_BUSY || primary == SQLITE_LOCKED) {
        throw ApiError(503, "DATABASE_BUSY", "数据库繁忙，请稍后重试");
    }
    if (primary == SQLITE_CONSTRAINT) {
        const int extended = sqlite3_extended_errcode(database);
        if (extended == SQLITE_CONSTRAINT_UNIQUE || extended == SQLITE_CONSTRAINT_PRIMARYKEY) {
            throw ApiError(409, "ALREADY_EXISTS", "资源已存在");
        }
    }
    throw ApiError(503, "STORAGE_UNAVAILABLE", "数据库操作失败");
}

}

Statement::Statement(sqlite3* database, std::string_view sql) : database_(database) {
    if (sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw ApiError(500, "STORAGE_UNAVAILABLE", "数据库操作失败");
    }
    const int result = sqlite3_prepare_v2(database_, sql.data(), static_cast<int>(sql.size()),
                                         &statement_, nullptr);
    if (result != SQLITE_OK) {
        if (statement_) {
            sqlite3_finalize(statement_);
            statement_ = nullptr;
        }
        Fail(database_, result);
    }
}

Statement::~Statement() {
    sqlite3_finalize(statement_);
}

void Statement::Bind(int index, std::string_view value) {
    const char* bytes = value.empty() ? "" : value.data();
    const int result = sqlite3_bind_text64(statement_, index, bytes,
                                           static_cast<sqlite3_uint64>(value.size()),
                                           SQLITE_TRANSIENT, SQLITE_UTF8);
    if (result != SQLITE_OK) {
        Fail(database_, result);
    }
}

void Statement::Bind(int index, std::int64_t value) {
    const int result = sqlite3_bind_int64(statement_, index, value);
    if (result != SQLITE_OK) {
        Fail(database_, result);
    }
}

bool Statement::Step() {
    if (done_) {
        return false;
    }
    const int result = sqlite3_step(statement_);
    if (result == SQLITE_ROW) {
        return true;
    }
    if (result == SQLITE_DONE) {
        done_ = true;
        return false;
    }
    Fail(database_, result);
}

std::string Statement::Text(int column) const {
    const auto* text = sqlite3_column_text(statement_, column);
    const int length = sqlite3_column_bytes(statement_, column);
    return text ? std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(length))
                : std::string{};
}

std::int64_t Statement::Int64(int column) const {
    return sqlite3_column_int64(statement_, column);
}

double Statement::Real(int column) const {
    return sqlite3_column_double(statement_, column);
}

Database::Database(const std::filesystem::path& database_file) {
    const auto path = database_file.u8string();
    const int opened = sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &database_,
                                      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                                      nullptr);
    if (opened != SQLITE_OK) {
        sqlite3_close(database_);
        database_ = nullptr;
        throw ApiError(503, "STORAGE_UNAVAILABLE", "无法打开数据库");
    }
    try {
        sqlite3_extended_result_codes(database_, 1);
        const int busy = sqlite3_busy_timeout(database_, 5000);
        if (busy != SQLITE_OK) {
            Fail(database_, busy);
        }
        Execute("PRAGMA foreign_keys=ON");
        Execute("PRAGMA journal_mode=WAL");
        Execute("PRAGMA synchronous=FULL");
        Migrate();
    } catch (...) {
        sqlite3_close(database_);
        database_ = nullptr;
        throw;
    }
}

Database::~Database() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_close(database_);
}

void Database::Execute(std::string_view sql) {
    const std::string statement(sql);
    const int result = sqlite3_exec(database_, statement.c_str(), nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        Fail(database_, result);
    }
}

void Database::Transaction(const std::function<void()>& work) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    Execute("BEGIN IMMEDIATE");
    try {
        work();
        Execute("COMMIT");
    } catch (...) {
        sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

void Database::Migrate() {
    Transaction([&] {
        Execute("CREATE TABLE IF NOT EXISTS schema_migrations ("
                "version INTEGER PRIMARY KEY, applied_at INTEGER NOT NULL)");
        std::int64_t version{};
        {
            Statement query(database_, "SELECT COALESCE(MAX(version),0) FROM schema_migrations");
            if (query.Step()) {
                version = query.Int64(0);
            }
        }
        if (version > 18) {
            throw ApiError(503, "SCHEMA_VERSION_UNSUPPORTED", "数据库版本高于当前程序支持范围");
        }
        if (version < 1) {
            Execute(
                "CREATE TABLE iam_users ("
            "id TEXT PRIMARY KEY NOT NULL, username TEXT UNIQUE NOT NULL,"
            "password_hash TEXT NOT NULL, is_admin INTEGER NOT NULL CHECK(is_admin IN (0,1)),"
            "active INTEGER NOT NULL CHECK(active IN (0,1)), created_at INTEGER NOT NULL);"
            "CREATE TABLE iam_sessions ("
            "token_hash TEXT PRIMARY KEY NOT NULL, user_id TEXT NOT NULL REFERENCES iam_users(id) ON DELETE CASCADE,"
            "expires_at INTEGER NOT NULL);"
            "CREATE INDEX iam_sessions_expiry ON iam_sessions(expires_at);"
            "CREATE TABLE iam_grants ("
            "id TEXT PRIMARY KEY NOT NULL, user_id TEXT NOT NULL REFERENCES iam_users(id) ON DELETE CASCADE,"
            "resource_type TEXT NOT NULL, resource_id TEXT NOT NULL, role TEXT NOT NULL,"
            "UNIQUE(user_id,resource_type,resource_id,role));"
            "CREATE INDEX iam_grants_resource ON iam_grants(resource_type,resource_id);"
            "CREATE TABLE project_projects ("
            "id TEXT PRIMARY KEY NOT NULL, slug TEXT UNIQUE NOT NULL, name TEXT NOT NULL,"
            "description TEXT NOT NULL, state TEXT NOT NULL, version INTEGER NOT NULL CHECK(version>=1),"
            "created_at INTEGER NOT NULL);"
            "CREATE INDEX project_projects_page ON project_projects(created_at,id);"
            "CREATE TABLE outbox_events ("
            "id TEXT PRIMARY KEY NOT NULL, type TEXT NOT NULL, aggregate_id TEXT NOT NULL,"
            "aggregate_version INTEGER NOT NULL, actor_id TEXT NOT NULL, occurred_at INTEGER NOT NULL,"
            "payload_json TEXT NOT NULL);"
                "CREATE INDEX outbox_events_order ON outbox_events(occurred_at,id);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(1,?)");
            record.Bind(1, NowMs());
            record.Step();
            version = 1;
        }
        if (version < 2) {
            Execute(
                "ALTER TABLE iam_users ADD COLUMN version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1);"
                "ALTER TABLE iam_users ADD COLUMN deleted INTEGER NOT NULL DEFAULT 0 CHECK(deleted IN (0,1));"
                "CREATE TABLE iam_teams ("
                "id TEXT PRIMARY KEY NOT NULL, name TEXT UNIQUE NOT NULL, description TEXT NOT NULL,"
                "version INTEGER NOT NULL CHECK(version>=1), created_at INTEGER NOT NULL);"
                "CREATE TABLE iam_team_memberships ("
                "team_id TEXT NOT NULL REFERENCES iam_teams(id) ON DELETE CASCADE,"
                "user_id TEXT NOT NULL REFERENCES iam_users(id) ON DELETE CASCADE,"
                "PRIMARY KEY(team_id,user_id));"
                "CREATE INDEX iam_memberships_user ON iam_team_memberships(user_id,team_id);"
                "ALTER TABLE iam_grants RENAME TO iam_grants_v1;"
                "DROP INDEX iam_grants_resource;"
                "CREATE TABLE iam_grants ("
                "id TEXT PRIMARY KEY NOT NULL, subject_type TEXT NOT NULL CHECK(subject_type IN ('user','team')),"
                "subject_id TEXT NOT NULL, resource_type TEXT NOT NULL CHECK(resource_type='project'),"
                "resource_id TEXT NOT NULL, role TEXT NOT NULL CHECK(role IN ('owner','maintainer','developer','reporter','viewer')),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1), created_at INTEGER NOT NULL DEFAULT 0,"
                "UNIQUE(subject_type,subject_id,resource_type,resource_id,role));"
                "INSERT INTO iam_grants(id,subject_type,subject_id,resource_type,resource_id,role) "
                "SELECT id,'user',user_id,resource_type,resource_id,role FROM iam_grants_v1;"
                "DROP TABLE iam_grants_v1;"
                "CREATE INDEX iam_grants_resource ON iam_grants(resource_type,resource_id);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(2,?)");
            record.Bind(1, NowMs());
            record.Step();
            version = 2;
        }
        if (version < 3) {
            Execute(
                "CREATE TABLE repository_repositories ("
                "id TEXT PRIMARY KEY NOT NULL, project_id TEXT NOT NULL REFERENCES project_projects(id) ON DELETE CASCADE,"
                "slug TEXT NOT NULL, name TEXT NOT NULL, description TEXT NOT NULL, default_branch TEXT NOT NULL,"
                "object_format TEXT NOT NULL CHECK(object_format IN ('sha1')),"
                "state TEXT NOT NULL CHECK(state IN ('provisioning','ready','reconciling','archived')),"
                "version INTEGER NOT NULL CHECK(version>=1), created_by TEXT NOT NULL REFERENCES iam_users(id),"
                "created_at INTEGER NOT NULL, UNIQUE(project_id,slug));"
                "CREATE INDEX repository_project_page ON repository_repositories(project_id,id);"
                "CREATE TABLE git_operations ("
                "id TEXT PRIMARY KEY NOT NULL, repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "state TEXT NOT NULL CHECK(state IN ('prepared','confirmed','rejected','uncertain')),"
                "actor_id TEXT NOT NULL REFERENCES iam_users(id), created_at INTEGER NOT NULL, confirmed_at INTEGER);"
                "CREATE INDEX git_operations_pending ON git_operations(state,repository_id,created_at);"
                "CREATE TABLE git_operation_refs ("
                "operation_id TEXT NOT NULL REFERENCES git_operations(id) ON DELETE CASCADE,"
                "ref_name TEXT NOT NULL, old_oid TEXT NOT NULL, new_oid TEXT NOT NULL,"
                "PRIMARY KEY(operation_id,ref_name));"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(3,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 4) {
            Execute(
                "ALTER TABLE repository_repositories ADD COLUMN deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0);"
                "CREATE INDEX repository_deleted ON repository_repositories(deleted_at);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(4,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 5) {
            Execute(
                "CREATE TABLE kb_index_state ("
                "repository_id TEXT PRIMARY KEY NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "indexed_oid TEXT NOT NULL DEFAULT '', root TEXT NOT NULL DEFAULT '',"
                "page_count INTEGER NOT NULL DEFAULT 0 CHECK(page_count>=0),"
                "status TEXT NOT NULL CHECK(status IN ('empty','ready','error')),"
                "last_error TEXT NOT NULL DEFAULT '', updated_at INTEGER NOT NULL);"
                "CREATE TABLE kb_documents ("
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "path TEXT NOT NULL, title TEXT NOT NULL, blob_oid TEXT NOT NULL,"
                "size INTEGER NOT NULL CHECK(size>=0), PRIMARY KEY(repository_id,path));"
                "CREATE VIRTUAL TABLE kb_search USING fts5("
                "repository_id UNINDEXED, path UNINDEXED, title, body, tokenize='trigram');"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(5,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 6) {
            Execute(
                "CREATE TABLE file_attachments ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "kind TEXT NOT NULL CHECK(kind IN ('attachment')),"
                "display_name TEXT NOT NULL,"
                "object_key TEXT NOT NULL UNIQUE,"
                "content_type TEXT NOT NULL,"
                "size INTEGER NOT NULL CHECK(size>=0),"
                "sha256 TEXT NOT NULL,"
                "state TEXT NOT NULL CHECK(state IN ('ready','deleted')),"
                "creator_id TEXT NOT NULL REFERENCES iam_users(id),"
                "created_at INTEGER NOT NULL,"
                "deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1));"
                "CREATE INDEX file_attachments_repository ON file_attachments(repository_id,created_at,id);"
                "CREATE INDEX file_attachments_deleted ON file_attachments(deleted_at);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(6,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 7) {
            Execute(
                "CREATE TABLE audit_events ("
                "sequence INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT NOT NULL UNIQUE,"
                "request_id TEXT NOT NULL, actor_id TEXT NOT NULL, action TEXT NOT NULL,"
                "outcome TEXT NOT NULL CHECK(outcome IN ('success','denied','failure')),"
                "target TEXT NOT NULL, occurred_at INTEGER NOT NULL);"
                "CREATE INDEX audit_actor_page ON audit_events(actor_id,sequence);"
                "CREATE INDEX audit_action_page ON audit_events(action,sequence);"
                "CREATE INDEX audit_outcome_page ON audit_events(outcome,sequence);"
                "CREATE INDEX audit_target_page ON audit_events(target,sequence);"
                "CREATE TRIGGER audit_no_update BEFORE UPDATE ON audit_events BEGIN "
                "SELECT RAISE(ABORT,'audit events are append-only'); END;"
                "CREATE TRIGGER audit_no_delete BEFORE DELETE ON audit_events BEGIN "
                "SELECT RAISE(ABORT,'audit events are append-only'); END;"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(7,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 8) {
            Execute(
                "CREATE TABLE iam_service_accounts ("
                "id TEXT PRIMARY KEY NOT NULL, name TEXT UNIQUE NOT NULL, description TEXT NOT NULL,"
                "active INTEGER NOT NULL DEFAULT 1 CHECK(active IN (0,1)), created_at INTEGER NOT NULL);"
                "ALTER TABLE iam_grants RENAME TO iam_grants_v7;"
                "DROP INDEX iam_grants_resource;"
                "CREATE TABLE iam_grants ("
                "id TEXT PRIMARY KEY NOT NULL, subject_type TEXT NOT NULL CHECK(subject_type IN ('user','team','service_account')),"
                "subject_id TEXT NOT NULL, resource_type TEXT NOT NULL CHECK(resource_type='project'),"
                "resource_id TEXT NOT NULL, role TEXT NOT NULL CHECK(role IN ('owner','maintainer','developer','reporter','viewer')),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1), created_at INTEGER NOT NULL DEFAULT 0,"
                "CHECK(subject_type!='service_account' OR role IN ('reporter','viewer')),"
                "UNIQUE(subject_type,subject_id,resource_type,resource_id,role));"
                "INSERT INTO iam_grants SELECT * FROM iam_grants_v7;"
                "DROP TABLE iam_grants_v7;"
                "CREATE INDEX iam_grants_resource ON iam_grants(resource_type,resource_id);"
                "CREATE TABLE iam_agent_tokens ("
                "id TEXT PRIMARY KEY NOT NULL, service_account_id TEXT NOT NULL REFERENCES iam_service_accounts(id),"
                "name TEXT NOT NULL, token_hash TEXT UNIQUE NOT NULL CHECK(length(token_hash)=64),"
                "expires_at INTEGER NOT NULL, revoked_at INTEGER NOT NULL DEFAULT 0 CHECK(revoked_at>=0),"
                "created_at INTEGER NOT NULL);"
                "CREATE INDEX iam_agent_tokens_account ON iam_agent_tokens(service_account_id,id);"
                "CREATE TABLE iam_agent_token_scopes ("
                "token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
                "scope TEXT NOT NULL CHECK(scope IN ('project.read','repository.read')), PRIMARY KEY(token_id,scope));"
                "CREATE TABLE iam_agent_token_projects ("
                "token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
                "project_id TEXT NOT NULL REFERENCES project_projects(id) ON DELETE CASCADE, PRIMARY KEY(token_id,project_id));"
                "CREATE TABLE iam_agent_token_repositories ("
                "token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE, PRIMARY KEY(token_id,repository_id));"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(8,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 9) {
            Execute(
                "CREATE TABLE job_runners ("
                "id TEXT PRIMARY KEY NOT NULL, name TEXT UNIQUE NOT NULL,"
                "credential_hash TEXT UNIQUE NOT NULL CHECK(length(credential_hash)=64),"
                "status TEXT NOT NULL DEFAULT 'ready' CHECK(status IN ('ready','draining','disabled')),"
                "labels_json TEXT NOT NULL DEFAULT '{}',"
                "max_concurrency INTEGER NOT NULL DEFAULT 1 CHECK(max_concurrency>=1),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1),"
                "last_seen_at INTEGER NOT NULL DEFAULT 0, created_at INTEGER NOT NULL);"
                "CREATE TABLE job_jobs ("
                "id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL DEFAULT 'build' CHECK(kind IN ('build')),"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "actor_id TEXT NOT NULL REFERENCES iam_users(id),"
                "commit_oid TEXT NOT NULL CHECK(length(commit_oid)=40),"
                "pipeline_path TEXT NOT NULL, pipeline_json TEXT NOT NULL,"
                "state TEXT NOT NULL DEFAULT 'queued' CHECK(state IN ('queued','claimed','running','succeeded','failed','canceled','unknown')),"
                "attempt INTEGER NOT NULL DEFAULT 0 CHECK(attempt>=0),"
                "max_attempts INTEGER NOT NULL DEFAULT 1 CHECK(max_attempts>=1),"
                "lease_owner TEXT NOT NULL DEFAULT '', lease_expires_at INTEGER NOT NULL DEFAULT 0,"
                "fencing_token INTEGER NOT NULL DEFAULT 0, cancel_requested INTEGER NOT NULL DEFAULT 0 CHECK(cancel_requested IN (0,1)),"
                "error_code TEXT NOT NULL DEFAULT '', error_message TEXT NOT NULL DEFAULT '',"
                "created_at INTEGER NOT NULL, started_at INTEGER NOT NULL DEFAULT 0, finished_at INTEGER NOT NULL DEFAULT 0);"
                "CREATE INDEX job_queue ON job_jobs(state,created_at,id);"
                "CREATE INDEX job_repository ON job_jobs(repository_id,created_at,id);"
                "CREATE INDEX job_lease ON job_jobs(lease_expires_at,state);"
                "CREATE TABLE job_attempts ("
                "id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs(id) ON DELETE CASCADE,"
                "attempt_no INTEGER NOT NULL CHECK(attempt_no>=1),"
                "runner_id TEXT NOT NULL REFERENCES job_runners(id),"
                "state TEXT NOT NULL CHECK(state IN ('leased','running','succeeded','failed','canceled','expired','unknown')),"
                "fencing_token INTEGER NOT NULL, leased_at INTEGER NOT NULL, lease_expires_at INTEGER NOT NULL,"
                "last_heartbeat_at INTEGER NOT NULL DEFAULT 0, started_at INTEGER NOT NULL DEFAULT 0,"
                "finished_at INTEGER NOT NULL DEFAULT 0, exit_code INTEGER NOT NULL DEFAULT -1,"
                "error_code TEXT NOT NULL DEFAULT '', result_json TEXT NOT NULL DEFAULT '{}',"
                "UNIQUE(job_id,attempt_no));"
                "CREATE INDEX job_attempt_page ON job_attempts(job_id,attempt_no);"
                "CREATE TABLE job_logs ("
                "attempt_id TEXT NOT NULL REFERENCES job_attempts(id) ON DELETE CASCADE,"
                "sequence INTEGER NOT NULL CHECK(sequence>=0),"
                "stream TEXT NOT NULL CHECK(stream IN ('stdout','stderr','system')),"
                "text TEXT NOT NULL, created_at INTEGER NOT NULL, PRIMARY KEY(attempt_id,sequence));"
                "CREATE TABLE job_artifacts ("
                "id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs(id) ON DELETE CASCADE,"
                "attempt_id TEXT NOT NULL REFERENCES job_attempts(id) ON DELETE CASCADE,"
                "name TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0),"
                "sha256 TEXT NOT NULL CHECK(length(sha256)=64), created_at INTEGER NOT NULL,"
                "UNIQUE(job_id,name));"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(9,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 10) {
            Execute(
                "ALTER TABLE iam_grants RENAME TO iam_grants_v9;"
                "DROP INDEX iam_grants_resource;"
                "DROP INDEX git_operations_pending;"
                "ALTER TABLE git_operation_refs RENAME TO git_operation_refs_v9;"
                "ALTER TABLE git_operations RENAME TO git_operations_v9;"
                "CREATE TABLE git_operations ("
                "id TEXT PRIMARY KEY NOT NULL, repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "state TEXT NOT NULL CHECK(state IN ('prepared','confirmed','rejected','uncertain')),"
                "actor_id TEXT NOT NULL, created_at INTEGER NOT NULL, confirmed_at INTEGER);"
                "CREATE INDEX git_operations_pending ON git_operations(state,repository_id,created_at);"
                "CREATE TABLE git_operation_refs ("
                "operation_id TEXT NOT NULL REFERENCES git_operations(id) ON DELETE CASCADE,"
                "ref_name TEXT NOT NULL, old_oid TEXT NOT NULL, new_oid TEXT NOT NULL,"
                "PRIMARY KEY(operation_id,ref_name));"
                "INSERT INTO git_operations SELECT * FROM git_operations_v9;"
                "INSERT INTO git_operation_refs SELECT * FROM git_operation_refs_v9;"
                "DROP TABLE git_operation_refs_v9;"
                "DROP TABLE git_operations_v9;"
                "CREATE TABLE iam_grants ("
                "id TEXT PRIMARY KEY NOT NULL, subject_type TEXT NOT NULL CHECK(subject_type IN ('user','team','service_account')),"
                "subject_id TEXT NOT NULL, resource_type TEXT NOT NULL CHECK(resource_type='project'),"
                "resource_id TEXT NOT NULL, role TEXT NOT NULL CHECK(role IN ('owner','maintainer','developer','reporter','viewer')),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1), created_at INTEGER NOT NULL DEFAULT 0,"
                "CHECK(subject_type!='service_account' OR role IN ('maintainer','developer','reporter','viewer')),"
                "UNIQUE(subject_type,subject_id,resource_type,resource_id,role));"
                "INSERT INTO iam_grants SELECT * FROM iam_grants_v9;"
                "DROP TABLE iam_grants_v9;"
                "CREATE INDEX iam_grants_resource ON iam_grants(resource_type,resource_id);"
                "ALTER TABLE iam_agent_token_scopes RENAME TO iam_agent_token_scopes_v9;"
                "CREATE TABLE iam_agent_token_scopes ("
                "token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
                "scope TEXT NOT NULL CHECK(scope IN ('project.read','repository.read','repository.write','repository.refs.manage')),"
                "PRIMARY KEY(token_id,scope));"
                "INSERT INTO iam_agent_token_scopes SELECT * FROM iam_agent_token_scopes_v9;"
                "DROP TABLE iam_agent_token_scopes_v9;"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(10,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 11) {
            Execute("ALTER TABLE job_runners ADD COLUMN platform TEXT NOT NULL DEFAULT '';");
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(11,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 12) {
            // Keep both actor identities as real foreign keys, with exactly one
            // populated. Rebuild the dependent graph without disabling FK checks
            // or cascading away historical attempts, logs or artifacts.
            Execute(
                "CREATE TABLE job_jobs_v12 ("
                "id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL CHECK(kind='build'),"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "actor_id TEXT REFERENCES iam_users(id),"
                "actor_service_account_id TEXT REFERENCES iam_service_accounts(id),"
                "commit_oid TEXT NOT NULL CHECK(length(commit_oid)=40),"
                "pipeline_path TEXT NOT NULL, pipeline_json TEXT NOT NULL,"
                "state TEXT NOT NULL DEFAULT 'queued' CHECK(state IN ('queued','claimed','running','succeeded','failed','canceled','unknown')),"
                "attempt INTEGER NOT NULL DEFAULT 0 CHECK(attempt>=0),"
                "max_attempts INTEGER NOT NULL DEFAULT 1 CHECK(max_attempts>=1),"
                "lease_owner TEXT NOT NULL DEFAULT '', lease_expires_at INTEGER NOT NULL DEFAULT 0,"
                "fencing_token INTEGER NOT NULL DEFAULT 0, cancel_requested INTEGER NOT NULL DEFAULT 0 CHECK(cancel_requested IN (0,1)),"
                "error_code TEXT NOT NULL DEFAULT '', error_message TEXT NOT NULL DEFAULT '',"
                "created_at INTEGER NOT NULL, started_at INTEGER NOT NULL DEFAULT 0, finished_at INTEGER NOT NULL DEFAULT 0,"
                "CHECK((actor_id IS NOT NULL) != (actor_service_account_id IS NOT NULL)));"
                "CREATE TABLE job_attempts_v12 ("
                "id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs_v12(id) ON DELETE CASCADE,"
                "attempt_no INTEGER NOT NULL CHECK(attempt_no>=1),"
                "runner_id TEXT NOT NULL REFERENCES job_runners(id),"
                "state TEXT NOT NULL CHECK(state IN ('leased','running','succeeded','failed','canceled','expired','unknown')),"
                "fencing_token INTEGER NOT NULL, leased_at INTEGER NOT NULL, lease_expires_at INTEGER NOT NULL,"
                "last_heartbeat_at INTEGER NOT NULL DEFAULT 0, started_at INTEGER NOT NULL DEFAULT 0,"
                "finished_at INTEGER NOT NULL DEFAULT 0, exit_code INTEGER NOT NULL DEFAULT -1,"
                "error_code TEXT NOT NULL DEFAULT '', result_json TEXT NOT NULL DEFAULT '{}',"
                "UNIQUE(job_id,attempt_no));"
                "CREATE TABLE job_logs_v12 ("
                "attempt_id TEXT NOT NULL REFERENCES job_attempts_v12(id) ON DELETE CASCADE,"
                "sequence INTEGER NOT NULL CHECK(sequence>=0),"
                "stream TEXT NOT NULL CHECK(stream IN ('stdout','stderr','system')),"
                "text TEXT NOT NULL, created_at INTEGER NOT NULL, PRIMARY KEY(attempt_id,sequence));"
                "CREATE TABLE job_artifacts_v12 ("
                "id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs_v12(id) ON DELETE CASCADE,"
                "attempt_id TEXT NOT NULL REFERENCES job_attempts_v12(id) ON DELETE CASCADE,"
                "name TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0),"
                "sha256 TEXT NOT NULL CHECK(length(sha256)=64), created_at INTEGER NOT NULL,"
                "UNIQUE(job_id,name));"
                "INSERT INTO job_jobs_v12(id,kind,repository_id,actor_id,commit_oid,pipeline_path,pipeline_json,"
                "state,attempt,max_attempts,lease_owner,lease_expires_at,fencing_token,cancel_requested,"
                "error_code,error_message,created_at,started_at,finished_at) SELECT * FROM job_jobs;"
                "INSERT INTO job_attempts_v12 SELECT * FROM job_attempts;"
                "INSERT INTO job_logs_v12 SELECT * FROM job_logs;"
                "INSERT INTO job_artifacts_v12 SELECT * FROM job_artifacts;"
                "DROP TABLE job_artifacts; DROP TABLE job_logs; DROP TABLE job_attempts; DROP TABLE job_jobs;"
                "ALTER TABLE job_jobs_v12 RENAME TO job_jobs;"
                "ALTER TABLE job_attempts_v12 RENAME TO job_attempts;"
                "ALTER TABLE job_logs_v12 RENAME TO job_logs;"
                "ALTER TABLE job_artifacts_v12 RENAME TO job_artifacts;"
                "CREATE INDEX job_queue ON job_jobs(state,created_at,id);"
                "CREATE INDEX job_repository ON job_jobs(repository_id,created_at,id);"
                "CREATE INDEX job_lease ON job_jobs(lease_expires_at,state);"
                "CREATE INDEX job_attempt_page ON job_attempts(job_id,attempt_no);"
                "ALTER TABLE iam_agent_token_scopes RENAME TO iam_agent_token_scopes_v11;"
                "CREATE TABLE iam_agent_token_scopes ("
                "token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
                "scope TEXT NOT NULL CHECK(scope IN ('project.read','repository.read','repository.write','repository.refs.manage',"
                "'job.read','job.run','job.cancel','artifact.read')), PRIMARY KEY(token_id,scope));"
                "INSERT INTO iam_agent_token_scopes SELECT * FROM iam_agent_token_scopes_v11;"
                "DROP TABLE iam_agent_token_scopes_v11;"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(12,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 13) {
            // Attachment creators use the same exclusive, FK-backed actor model as Jobs.
            // Preserve every historical human row, including deleted objects awaiting purge.
            Execute(
                "CREATE TABLE file_attachments_v13 ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "kind TEXT NOT NULL CHECK(kind IN ('attachment')),"
                "display_name TEXT NOT NULL, object_key TEXT NOT NULL UNIQUE, content_type TEXT NOT NULL,"
                "size INTEGER NOT NULL CHECK(size>=0), sha256 TEXT NOT NULL,"
                "state TEXT NOT NULL CHECK(state IN ('ready','deleted')),"
                "creator_id TEXT REFERENCES iam_users(id),"
                "creator_service_account_id TEXT REFERENCES iam_service_accounts(id),"
                "created_at INTEGER NOT NULL, deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1),"
                "CHECK((creator_id IS NOT NULL) != (creator_service_account_id IS NOT NULL)));"
                "INSERT INTO file_attachments_v13(id,repository_id,kind,display_name,object_key,content_type,"
                "size,sha256,state,creator_id,created_at,deleted_at,version) SELECT * FROM file_attachments;"
                "DROP TABLE file_attachments;"
                "ALTER TABLE file_attachments_v13 RENAME TO file_attachments;"
                "CREATE INDEX file_attachments_repository ON file_attachments(repository_id,state,id);"
                "CREATE INDEX file_attachments_deleted ON file_attachments(deleted_at);"
                "ALTER TABLE iam_agent_token_scopes RENAME TO iam_agent_token_scopes_v12;"
                "CREATE TABLE iam_agent_token_scopes ("
                "token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
                "scope TEXT NOT NULL CHECK(scope IN ('project.read','repository.read','repository.write','repository.refs.manage',"
                "'job.read','job.run','job.cancel','artifact.read','attachment.read','attachment.write')),"
                "PRIMARY KEY(token_id,scope));"
                "INSERT INTO iam_agent_token_scopes SELECT * FROM iam_agent_token_scopes_v12;"
                "DROP TABLE iam_agent_token_scopes_v12;"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(13,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 14) {
            Execute(
                "ALTER TABLE iam_service_accounts ADD COLUMN version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1);"
                "CREATE INDEX job_attempt_runner_active ON job_attempts(runner_id,state,id,lease_expires_at);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(14,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 15) {
            // Rebuild the Job graph only to widen kind from build to build|deploy.
            // Every historical row keeps its identity and children. Environment and
            // release tables are appended without touching earlier migrations.
            Execute(
                "CREATE TABLE job_jobs_v15 ("
                "id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL CHECK(kind IN ('build','deploy')),"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "actor_id TEXT REFERENCES iam_users(id),"
                "actor_service_account_id TEXT REFERENCES iam_service_accounts(id),"
                "commit_oid TEXT NOT NULL CHECK(length(commit_oid)=40),"
                "pipeline_path TEXT NOT NULL, pipeline_json TEXT NOT NULL,"
                "state TEXT NOT NULL DEFAULT 'queued' CHECK(state IN ('queued','claimed','running','succeeded','failed','canceled','unknown')),"
                "attempt INTEGER NOT NULL DEFAULT 0 CHECK(attempt>=0),"
                "max_attempts INTEGER NOT NULL DEFAULT 1 CHECK(max_attempts>=1),"
                "lease_owner TEXT NOT NULL DEFAULT '', lease_expires_at INTEGER NOT NULL DEFAULT 0,"
                "fencing_token INTEGER NOT NULL DEFAULT 0, cancel_requested INTEGER NOT NULL DEFAULT 0 CHECK(cancel_requested IN (0,1)),"
                "error_code TEXT NOT NULL DEFAULT '', error_message TEXT NOT NULL DEFAULT '',"
                "created_at INTEGER NOT NULL, started_at INTEGER NOT NULL DEFAULT 0, finished_at INTEGER NOT NULL DEFAULT 0,"
                "CHECK((actor_id IS NOT NULL) != (actor_service_account_id IS NOT NULL)));"
                "CREATE TABLE job_attempts_v15 ("
                "id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs_v15(id) ON DELETE CASCADE,"
                "attempt_no INTEGER NOT NULL CHECK(attempt_no>=1),"
                "runner_id TEXT NOT NULL REFERENCES job_runners(id),"
                "state TEXT NOT NULL CHECK(state IN ('leased','running','succeeded','failed','canceled','expired','unknown')),"
                "fencing_token INTEGER NOT NULL, leased_at INTEGER NOT NULL, lease_expires_at INTEGER NOT NULL,"
                "last_heartbeat_at INTEGER NOT NULL DEFAULT 0, started_at INTEGER NOT NULL DEFAULT 0,"
                "finished_at INTEGER NOT NULL DEFAULT 0, exit_code INTEGER NOT NULL DEFAULT -1,"
                "error_code TEXT NOT NULL DEFAULT '', result_json TEXT NOT NULL DEFAULT '{}',"
                "UNIQUE(job_id,attempt_no));"
                "CREATE TABLE job_logs_v15 ("
                "attempt_id TEXT NOT NULL REFERENCES job_attempts_v15(id) ON DELETE CASCADE,"
                "sequence INTEGER NOT NULL CHECK(sequence>=0),"
                "stream TEXT NOT NULL CHECK(stream IN ('stdout','stderr','system')),"
                "text TEXT NOT NULL, created_at INTEGER NOT NULL, PRIMARY KEY(attempt_id,sequence));"
                "CREATE TABLE job_artifacts_v15 ("
                "id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs_v15(id) ON DELETE CASCADE,"
                "attempt_id TEXT NOT NULL REFERENCES job_attempts_v15(id) ON DELETE CASCADE,"
                "name TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0),"
                "sha256 TEXT NOT NULL CHECK(length(sha256)=64), created_at INTEGER NOT NULL,"
                "UNIQUE(job_id,name));"
                "INSERT INTO job_jobs_v15(id,kind,repository_id,actor_id,actor_service_account_id,commit_oid,"
                "pipeline_path,pipeline_json,state,attempt,max_attempts,lease_owner,lease_expires_at,fencing_token,"
                "cancel_requested,error_code,error_message,created_at,started_at,finished_at) "
                "SELECT id,kind,repository_id,actor_id,actor_service_account_id,commit_oid,pipeline_path,pipeline_json,"
                "state,attempt,max_attempts,lease_owner,lease_expires_at,fencing_token,cancel_requested,error_code,"
                "error_message,created_at,started_at,finished_at FROM job_jobs;"
                "INSERT INTO job_attempts_v15 SELECT * FROM job_attempts;"
                "INSERT INTO job_logs_v15 SELECT * FROM job_logs;"
                "INSERT INTO job_artifacts_v15 SELECT * FROM job_artifacts;"
                "DROP TABLE job_artifacts; DROP TABLE job_logs; DROP TABLE job_attempts; DROP TABLE job_jobs;"
                "ALTER TABLE job_jobs_v15 RENAME TO job_jobs;"
                "ALTER TABLE job_attempts_v15 RENAME TO job_attempts;"
                "ALTER TABLE job_logs_v15 RENAME TO job_logs;"
                "ALTER TABLE job_artifacts_v15 RENAME TO job_artifacts;"
                "CREATE INDEX job_queue ON job_jobs(state,created_at,id);"
                "CREATE INDEX job_repository ON job_jobs(repository_id,created_at,id);"
                "CREATE INDEX job_lease ON job_jobs(lease_expires_at,state);"
                "CREATE INDEX job_attempt_page ON job_attempts(job_id,attempt_no);"
                "CREATE INDEX job_attempt_runner_active ON job_attempts(runner_id,state,id,lease_expires_at);"

                "CREATE TABLE platform_releases ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "commit_oid TEXT NOT NULL CHECK(length(commit_oid)=40),"
                "build_job_id TEXT NOT NULL REFERENCES job_jobs(id),"
                "version_label TEXT NOT NULL,"
                "state TEXT NOT NULL CHECK(state IN ('published','revoked')),"
                "manifest_json TEXT NOT NULL,"
                "created_by_kind TEXT NOT NULL CHECK(created_by_kind IN ('user','service_account')),"
                "created_by_id TEXT NOT NULL, created_at INTEGER NOT NULL,"
                "UNIQUE(repository_id,version_label));"
                "CREATE INDEX platform_releases_repository_page ON platform_releases(repository_id,id);"

                "CREATE TABLE platform_environments ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "project_id TEXT NOT NULL REFERENCES project_projects(id) ON DELETE CASCADE,"
                "slug TEXT NOT NULL, name TEXT NOT NULL, description TEXT NOT NULL,"
                "state TEXT NOT NULL CHECK(state IN ('active','blocked','unknown')),"
                "version INTEGER NOT NULL CHECK(version>=1),"
                "target_platform TEXT NOT NULL DEFAULT '', target_labels_json TEXT NOT NULL DEFAULT '{}',"
                "current_release_id TEXT REFERENCES platform_releases(id),"
                "previous_release_id TEXT REFERENCES platform_releases(id),"
                "created_by_kind TEXT NOT NULL CHECK(created_by_kind IN ('user','service_account')),"
                "created_by_id TEXT NOT NULL, created_at INTEGER NOT NULL,"
                "UNIQUE(project_id,slug));"
                "CREATE INDEX platform_environments_project_page ON platform_environments(project_id,id);"

                "CREATE TABLE platform_release_artifacts ("
                "release_id TEXT NOT NULL REFERENCES platform_releases(id) ON DELETE CASCADE,"
                "artifact_id TEXT NOT NULL, name TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0),"
                "sha256 TEXT NOT NULL CHECK(length(sha256)=64),"
                "PRIMARY KEY(release_id,artifact_id));"

                "CREATE TABLE platform_deployments ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "environment_id TEXT NOT NULL REFERENCES platform_environments(id) ON DELETE CASCADE,"
                "release_id TEXT NOT NULL REFERENCES platform_releases(id),"
                "previous_release_id TEXT REFERENCES platform_releases(id),"
                "action TEXT NOT NULL CHECK(action IN ('deploy','rollback')),"
                "state TEXT NOT NULL CHECK(state IN ('queued','claimed','running','succeeded','failed','canceled','unknown')),"
                "job_id TEXT REFERENCES job_jobs(id),"
                "requested_by_kind TEXT NOT NULL CHECK(requested_by_kind IN ('user','service_account')),"
                "requested_by_id TEXT NOT NULL,"
                "error_code TEXT NOT NULL DEFAULT '', error_message TEXT NOT NULL DEFAULT '',"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1),"
                "created_at INTEGER NOT NULL, started_at INTEGER NOT NULL DEFAULT 0,"
                "finished_at INTEGER NOT NULL DEFAULT 0);"
                "CREATE INDEX platform_deployments_environment_page ON platform_deployments(environment_id,created_at,id);"
                "CREATE INDEX platform_deployments_job ON platform_deployments(job_id);"
                "CREATE INDEX platform_deployments_state ON platform_deployments(state,created_at,id);"

                "CREATE TABLE platform_deployment_events ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "deployment_id TEXT NOT NULL REFERENCES platform_deployments(id) ON DELETE CASCADE,"
                "sequence INTEGER NOT NULL CHECK(sequence>=1),"
                "type TEXT NOT NULL, message TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL,"
                "UNIQUE(deployment_id,sequence));"
                "CREATE INDEX platform_deployment_events_page ON platform_deployment_events(deployment_id,sequence);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(15,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 16) {
            // Per-environment SSH access configuration and certificate issue
            // metadata. Certificate blobs are intentionally not persisted.
            Execute(
                "CREATE TABLE platform_environment_ssh_configs ("
                "environment_id TEXT PRIMARY KEY NOT NULL REFERENCES platform_environments(id) ON DELETE CASCADE,"
                "enabled INTEGER NOT NULL DEFAULT 1 CHECK(enabled IN (0,1)),"
                "host TEXT NOT NULL CHECK(length(host) BETWEEN 1 AND 255),"
                "port INTEGER NOT NULL DEFAULT 22 CHECK(port BETWEEN 1 AND 65535),"
                "username TEXT NOT NULL CHECK(length(username) BETWEEN 1 AND 64),"
                "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1),"
                "updated_by_kind TEXT NOT NULL CHECK(updated_by_kind IN ('user','service_account')),"
                "updated_by_id TEXT NOT NULL,"
                "created_at INTEGER NOT NULL CHECK(created_at>=0),"
                "updated_at INTEGER NOT NULL CHECK(updated_at>=0)"
                ");"
                "CREATE TABLE platform_ssh_certificates ("
                "serial INTEGER PRIMARY KEY AUTOINCREMENT,"
                "id TEXT NOT NULL UNIQUE,"
                "environment_id TEXT NOT NULL REFERENCES platform_environments(id) ON DELETE CASCADE,"
                "key_id TEXT NOT NULL CHECK(length(key_id) BETWEEN 1 AND 255),"
                "principal TEXT NOT NULL CHECK(length(principal) BETWEEN 1 AND 256),"
                "public_key_fingerprint TEXT NOT NULL CHECK(length(public_key_fingerprint) BETWEEN 1 AND 128),"
                "valid_after INTEGER NOT NULL CHECK(valid_after>=0),"
                "valid_before INTEGER NOT NULL CHECK(valid_before>valid_after),"
                "issued_by_kind TEXT NOT NULL CHECK(issued_by_kind IN ('user','service_account')),"
                "issued_by_id TEXT NOT NULL,"
                "issued_by_token_id TEXT NOT NULL DEFAULT '',"
                "request_id TEXT NOT NULL DEFAULT '',"
                "created_at INTEGER NOT NULL CHECK(created_at>=0)"
                ");"
                "CREATE INDEX platform_ssh_certificates_environment_page "
                "ON platform_ssh_certificates(environment_id,id);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(16,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 17) {
            Execute(
                "CREATE TABLE attachment_upload_sessions ("
                "id TEXT PRIMARY KEY NOT NULL,"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "display_name TEXT NOT NULL CHECK(length(display_name) BETWEEN 1 AND 255),"
                "content_type TEXT NOT NULL CHECK(length(content_type) BETWEEN 1 AND 255),"
                "total_size INTEGER NOT NULL CHECK(total_size BETWEEN 0 AND 536870912),"
                "uploaded_size INTEGER NOT NULL DEFAULT 0 CHECK(uploaded_size BETWEEN 0 AND total_size),"
                "creator_kind TEXT NOT NULL CHECK(creator_kind IN ('user','service_account')),"
                "creator_id TEXT NOT NULL,"
                "created_at INTEGER NOT NULL CHECK(created_at>=0),"
                "updated_at INTEGER NOT NULL CHECK(updated_at>=created_at),"
                "expires_at INTEGER NOT NULL CHECK(expires_at>=updated_at)"
                ");"
                "CREATE INDEX attachment_upload_sessions_expiry ON attachment_upload_sessions(expires_at);"
                "CREATE INDEX attachment_upload_sessions_repository ON attachment_upload_sessions(repository_id,id);"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(17,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
        if (version < 18) {
            Execute(
                "CREATE TABLE IF NOT EXISTS project_cascade_repositories ("
                "project_id TEXT NOT NULL REFERENCES project_projects(id) ON DELETE CASCADE,"
                "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
                "PRIMARY KEY(project_id,repository_id)"
                ");"
            );
            Statement record(database_, "INSERT INTO schema_migrations(version,applied_at) VALUES(18,?)");
            record.Bind(1, NowMs());
            record.Step();
        }
    });
}

bool Database::Ping() {
    return WithConnection([](sqlite3* database) {
        Statement query(database, "SELECT 1");
        return query.Step() && query.Int64(0) == 1;
    });
}

bool Database::Fts5Available() {
    return WithConnection([&](sqlite3*) {
        if (fts5_checked_) return fts5_available_;
        fts5_checked_ = true;
        try {
            Execute("CREATE VIRTUAL TABLE temp.hub_fts_probe USING fts5(content, tokenize='trigram')");
            Execute("DROP TABLE temp.hub_fts_probe");
            fts5_available_ = true;
        } catch (const ApiError&) {
            sqlite3_exec(database_, "DROP TABLE IF EXISTS temp.hub_fts_probe", nullptr, nullptr, nullptr);
            fts5_available_ = false;
        }
        return fts5_available_;
    });
}

void Database::AppendEvent(const hub::DomainEvent& event) {
    WithConnection([&](sqlite3* database) {
        const auto append = [&] {
            Statement insert(database,
                "INSERT INTO outbox_events(id,type,aggregate_id,aggregate_version,actor_id,occurred_at,payload_json) "
                "VALUES(?,?,?,?,?,?,?)");
            insert.Bind(1, event.id);
            insert.Bind(2, event.type);
            insert.Bind(3, event.aggregate_id);
            insert.Bind(4, event.aggregate_version);
            insert.Bind(5, event.actor_id);
            insert.Bind(6, event.occurred_at);
            insert.Bind(7, event.payload_json);
            insert.Step();
            // Independent, durable audit metadata, not the outbox payload. Both
            // inserts belong to the caller's transaction and roll back together.
            AppendAudit({0, NewId(), CurrentRequestContext().request_id, event.actor_id,
                         event.type, "success", event.aggregate_id, event.occurred_at});
        };
        if (sqlite3_get_autocommit(database)) Transaction(append);
        else append();
    });
}

}
