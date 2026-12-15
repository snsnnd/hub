#include "core_test_support.hpp"
#include "automation/store.hpp"


namespace hub::tests {

void TestV1Migration() {
    TempDirectory temp;
    std::filesystem::create_directories(temp.path / "db");
    const auto database_path = temp.path / "db" / "hub.db";
    const auto user_id = hub::platform::NewId();
    const auto project_id = hub::platform::NewId();
    const auto password_hash = hub::platform::HashPassword("legacy-admin-password");
    {
        SqlConnection legacy(database_path);
        legacy.Execute(
            "CREATE TABLE schema_migrations(version INTEGER PRIMARY KEY,applied_at INTEGER NOT NULL);"
            "INSERT INTO schema_migrations VALUES(1,0);"
            "CREATE TABLE iam_users(id TEXT PRIMARY KEY NOT NULL,username TEXT UNIQUE NOT NULL,password_hash TEXT NOT NULL,is_admin INTEGER NOT NULL,active INTEGER NOT NULL,created_at INTEGER NOT NULL);"
            "CREATE TABLE iam_sessions(token_hash TEXT PRIMARY KEY NOT NULL,user_id TEXT NOT NULL REFERENCES iam_users(id) ON DELETE CASCADE,expires_at INTEGER NOT NULL);"
            "CREATE INDEX iam_sessions_expiry ON iam_sessions(expires_at);"
            "CREATE TABLE iam_grants(id TEXT PRIMARY KEY NOT NULL,user_id TEXT NOT NULL REFERENCES iam_users(id) ON DELETE CASCADE,resource_type TEXT NOT NULL,resource_id TEXT NOT NULL,role TEXT NOT NULL,UNIQUE(user_id,resource_type,resource_id,role));"
            "CREATE INDEX iam_grants_resource ON iam_grants(resource_type,resource_id);"
            "CREATE TABLE project_projects(id TEXT PRIMARY KEY NOT NULL,slug TEXT UNIQUE NOT NULL,name TEXT NOT NULL,description TEXT NOT NULL,state TEXT NOT NULL,version INTEGER NOT NULL,created_at INTEGER NOT NULL);"
            "CREATE INDEX project_projects_page ON project_projects(created_at,id);"
            "CREATE TABLE outbox_events(id TEXT PRIMARY KEY NOT NULL,type TEXT NOT NULL,aggregate_id TEXT NOT NULL,aggregate_version INTEGER NOT NULL,actor_id TEXT NOT NULL,occurred_at INTEGER NOT NULL,payload_json TEXT NOT NULL);"
            "CREATE INDEX outbox_events_order ON outbox_events(occurred_at,id);"
        );
        hub::platform::Statement user(legacy.Get(),
            "INSERT INTO iam_users(id,username,password_hash,is_admin,active,created_at) VALUES(?,?,?,1,1,0)");
        user.Bind(1, user_id);
        user.Bind(2, "legacy-admin");
        user.Bind(3, password_hash);
        user.Step();
        hub::platform::Statement project(legacy.Get(),
            "INSERT INTO project_projects(id,slug,name,description,state,version,created_at) VALUES(?,'legacy','Legacy','','active',1,0)");
        project.Bind(1, project_id);
        project.Step();
        hub::platform::Statement grant(legacy.Get(),
            "INSERT INTO iam_grants(id,user_id,resource_type,resource_id,role) VALUES(?,?,'project',?,'owner')");
        grant.Bind(1, hub::platform::NewId());
        grant.Bind(2, user_id);
        grant.Bind(3, project_id);
        grant.Step();
    }
    {
        hub::Application app(temp.path);
        const auto token = app.Login("legacy-admin", "legacy-admin-password").access_token;
        Check(app.GetProject(token, project_id).name == "Legacy", "Migrated Owner cannot read project");
        Check(app.GetUser(token, user_id).version == 1, "Migrated user version is invalid");
    }
    SqlConnection inspect(database_path);
    Check(inspect.Count("SELECT MAX(version) FROM schema_migrations") == 17, "Database did not migrate to v17");
    Check(inspect.Count("SELECT COUNT(*) FROM iam_service_accounts") == 0,
          "Service account table was not created by the v8 migration");
    Check(inspect.Count("SELECT COUNT(*) FROM job_jobs") == 0,
          "Job table was not created by the v9 migration");
    Check(inspect.Count("SELECT COUNT(*) FROM audit_events") >= 1,
          "Audit table was not created/populated after v1 migration");
    Check(inspect.Count("SELECT COUNT(*) FROM file_attachments") == 0,
          "Attachment table was not created by the v6 migration");
    Check(inspect.Count("SELECT COUNT(*) FROM iam_grants WHERE subject_type='user' AND role='owner'") == 1,
          "Legacy Owner grant was not preserved");
    Check(inspect.Count("SELECT COUNT(*) FROM repository_repositories") == 0,
          "Repository table was not created by the v3 migration");

    // Reconstruct the historical v10 Job graph and scope constraint, not just
    // the migration version. v11 appends platform; v12 preserves all child rows.
    inspect.Execute(
        "DROP TABLE job_artifacts; DROP TABLE job_logs; DROP TABLE job_attempts; DROP TABLE job_jobs;"
        "CREATE TABLE job_jobs ("
        "id TEXT PRIMARY KEY NOT NULL, kind TEXT NOT NULL CHECK(kind='build'),"
        "repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
        "actor_id TEXT NOT NULL REFERENCES iam_users(id), commit_oid TEXT NOT NULL CHECK(length(commit_oid)=40),"
        "pipeline_path TEXT NOT NULL, pipeline_json TEXT NOT NULL,"
        "state TEXT NOT NULL DEFAULT 'queued' CHECK(state IN ('queued','claimed','running','succeeded','failed','canceled','unknown')),"
        "attempt INTEGER NOT NULL DEFAULT 0 CHECK(attempt>=0), max_attempts INTEGER NOT NULL DEFAULT 1 CHECK(max_attempts>=1),"
        "lease_owner TEXT NOT NULL DEFAULT '', lease_expires_at INTEGER NOT NULL DEFAULT 0,"
        "fencing_token INTEGER NOT NULL DEFAULT 0, cancel_requested INTEGER NOT NULL DEFAULT 0 CHECK(cancel_requested IN (0,1)),"
        "error_code TEXT NOT NULL DEFAULT '', error_message TEXT NOT NULL DEFAULT '',"
        "created_at INTEGER NOT NULL, started_at INTEGER NOT NULL DEFAULT 0, finished_at INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX job_queue ON job_jobs(state,created_at,id);"
        "CREATE INDEX job_repository ON job_jobs(repository_id,created_at,id);"
        "CREATE INDEX job_lease ON job_jobs(lease_expires_at,state);"
        "CREATE TABLE job_attempts (id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs(id) ON DELETE CASCADE,"
        "attempt_no INTEGER NOT NULL CHECK(attempt_no>=1), runner_id TEXT NOT NULL REFERENCES job_runners(id),"
        "state TEXT NOT NULL CHECK(state IN ('leased','running','succeeded','failed','canceled','expired','unknown')),"
        "fencing_token INTEGER NOT NULL, leased_at INTEGER NOT NULL, lease_expires_at INTEGER NOT NULL,"
        "last_heartbeat_at INTEGER NOT NULL DEFAULT 0, started_at INTEGER NOT NULL DEFAULT 0,"
        "finished_at INTEGER NOT NULL DEFAULT 0, exit_code INTEGER NOT NULL DEFAULT -1,"
        "error_code TEXT NOT NULL DEFAULT '', result_json TEXT NOT NULL DEFAULT '{}', UNIQUE(job_id,attempt_no));"
        "CREATE INDEX job_attempt_page ON job_attempts(job_id,attempt_no);"
        "CREATE TABLE job_logs (attempt_id TEXT NOT NULL REFERENCES job_attempts(id) ON DELETE CASCADE,"
        "sequence INTEGER NOT NULL CHECK(sequence>=0), stream TEXT NOT NULL CHECK(stream IN ('stdout','stderr','system')),"
        "text TEXT NOT NULL, created_at INTEGER NOT NULL, PRIMARY KEY(attempt_id,sequence));"
        "CREATE TABLE job_artifacts (id TEXT PRIMARY KEY NOT NULL, job_id TEXT NOT NULL REFERENCES job_jobs(id) ON DELETE CASCADE,"
        "attempt_id TEXT NOT NULL REFERENCES job_attempts(id) ON DELETE CASCADE, name TEXT NOT NULL,"
        "size INTEGER NOT NULL CHECK(size>=0), sha256 TEXT NOT NULL CHECK(length(sha256)=64),"
        "created_at INTEGER NOT NULL, UNIQUE(job_id,name));"
        "DROP TABLE iam_agent_token_scopes;"
        "CREATE TABLE iam_agent_token_scopes (token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
        "scope TEXT NOT NULL CHECK(scope IN ('project.read','repository.read','repository.write','repository.refs.manage')),"
        "PRIMARY KEY(token_id,scope));"
        "DROP TABLE file_attachments;"
        "CREATE TABLE file_attachments ("
        "id TEXT PRIMARY KEY NOT NULL, repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
        "kind TEXT NOT NULL CHECK(kind IN ('attachment')), display_name TEXT NOT NULL, object_key TEXT NOT NULL UNIQUE,"
        "content_type TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0), sha256 TEXT NOT NULL,"
        "state TEXT NOT NULL CHECK(state IN ('ready','deleted')), creator_id TEXT NOT NULL REFERENCES iam_users(id),"
        "created_at INTEGER NOT NULL, deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0),"
        "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1));"
        "ALTER TABLE job_runners DROP COLUMN platform;"
        "ALTER TABLE iam_service_accounts DROP COLUMN version;"
        "DROP TABLE attachment_upload_sessions;"
        "DROP TABLE platform_ssh_certificates; DROP TABLE platform_environment_ssh_configs;"
        "DROP TABLE platform_deployment_events; DROP TABLE platform_deployments;"
        "DROP TABLE platform_release_artifacts; DROP TABLE platform_environments;"
        "DROP TABLE platform_releases;"
        "DELETE FROM schema_migrations WHERE version>=11;");
    const auto runner_id = hub::platform::NewId();
    const auto digest = hub::platform::TokenDigest("legacy-runner-credential");
    {
        hub::platform::Statement runner(inspect.Get(),
            "INSERT INTO job_runners(id,name,credential_hash,status,labels_json,max_concurrency,"
            "version,last_seen_at,created_at) VALUES(?,'legacy-runner',?,'draining',"
            "'{\"toolchain\":\"gcc\"}',2,4,123,100)");
        runner.Bind(1, runner_id); runner.Bind(2, digest); runner.Step();
    }
    // This is a genuine v11 input with a legacy human actor and dependent rows.
    inspect.Execute(
        "ALTER TABLE job_runners ADD COLUMN platform TEXT NOT NULL DEFAULT '';"
        "INSERT INTO schema_migrations VALUES(11,0);"
        "INSERT INTO repository_repositories(id,project_id,slug,name,description,default_branch,object_format,state,version,created_by,created_at) "
        "SELECT 'legacy-repo',id,'legacy-repo','Legacy repo','','main','sha1','ready',1,"
        "(SELECT id FROM iam_users LIMIT 1),0 FROM project_projects LIMIT 1;"
        "INSERT INTO job_jobs(id,kind,repository_id,actor_id,commit_oid,pipeline_path,pipeline_json,state,attempt,"
        "lease_owner,lease_expires_at,fencing_token,created_at,started_at) "
        "SELECT 'legacy-job','build','legacy-repo',id,'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
        "'.hub/pipeline.json','{}','running',1,(SELECT id FROM job_runners LIMIT 1),9999999999999,7,10,20 FROM iam_users LIMIT 1;"
        "INSERT INTO job_attempts(id,job_id,attempt_no,runner_id,state,fencing_token,leased_at,lease_expires_at) "
        "SELECT 'legacy-attempt','legacy-job',1,id,'running',7,10,9999999999999 FROM job_runners LIMIT 1;"
        "INSERT INTO job_logs VALUES('legacy-attempt',1,'stdout','legacy log',30);"
        "INSERT INTO job_artifacts VALUES('legacy-artifact','legacy-job','legacy-attempt','out.txt',3,"
        "'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',40);"
        "INSERT INTO iam_service_accounts VALUES('legacy-account','Legacy account','',1,0);"
        "INSERT INTO iam_agent_tokens(id,service_account_id,name,token_hash,expires_at,revoked_at,created_at) "
        "VALUES('legacy-token','legacy-account','Legacy token','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',9999999999999,0,0);"
        "INSERT INTO iam_agent_token_scopes VALUES('legacy-token','repository.read');");
    for (int reopen = 0; reopen < 2; ++reopen) {
        hub::platform::Database upgraded(database_path);
        hub::automation::Store jobs(upgraded);
        const auto runner = jobs.AuthenticateRunner(digest);
        Check(runner && runner->id == runner_id && runner->platform.empty() &&
                  runner->status == "draining" && runner->labels_json == R"({"toolchain":"gcc"})" &&
                  runner->max_concurrency == 2 && runner->version == 4 &&
                  runner->last_seen_at == 123 && runner->created_at == 100,
              "v11 migration did not preserve the existing runner and empty platform default");
        Check(inspect.Count("SELECT MAX(version) FROM schema_migrations") == 17 &&
                  inspect.Count("SELECT COUNT(*) FROM schema_migrations") == 17,
              "v12-v17 migration is not idempotent or changed migration history");
        Check(inspect.Count("SELECT COUNT(*) FROM platform_environment_ssh_configs") == 0 &&
                  inspect.Count("SELECT COUNT(*) FROM platform_ssh_certificates") == 0,
              "v16 migration did not start with empty SSH tables");
        const auto job = jobs.FindJob("legacy-job");
        Check(job && job->actor_kind == "user" && job->actor_id == user_id &&
                  job->state == "running" && job->fencing_token == 7 && job->attempt == 1 &&
                  job->started_at == 20 && job->lease_expires_at == 9999999999999,
              "v12 migration did not preserve the historical human Job actor or state");
        Check(jobs.FindAttempt("legacy-attempt")->fencing_token == 7 &&
                  jobs.ListLogs("legacy-job", 0, 10).front().text == "legacy log" &&
                  jobs.ListArtifacts("legacy-job").front().name == "out.txt" &&
                  inspect.Count("SELECT COUNT(*) FROM iam_agent_token_scopes WHERE token_id='legacy-token' AND scope='repository.read'") == 1 &&
                  inspect.Count("SELECT COUNT(*) FROM pragma_foreign_key_check") == 0 &&
                  inspect.Count("SELECT COUNT(*) FROM platform_environment_ssh_configs") == 0 &&
                  inspect.Count("SELECT COUNT(*) FROM platform_ssh_certificates") == 0,
              "v12-v16 migration lost Job children, scopes or foreign key integrity");
        upgraded.WithConnection([&](sqlite3* db) {
            Check(sqlite3_exec(db, "UPDATE job_jobs SET actor_service_account_id='legacy-account' WHERE id='legacy-job'",
                              nullptr, nullptr, nullptr) == SQLITE_CONSTRAINT_CHECK,
                  "Job accepted two actor identities");
            Check(sqlite3_exec(db, "UPDATE job_jobs SET actor_id=NULL WHERE id='legacy-job'",
                              nullptr, nullptr, nullptr) == SQLITE_CONSTRAINT_CHECK,
                  "Job accepted no actor identity");
            Check(sqlite3_exec(db, "UPDATE job_jobs SET actor_id=NULL,actor_service_account_id='missing-account' WHERE id='legacy-job'",
                              nullptr, nullptr, nullptr) == SQLITE_CONSTRAINT_FOREIGNKEY,
                  "Job accepted a nonexistent service-account actor");
        });
        Check(inspect.Count("SELECT COUNT(*) FROM pragma_table_info('job_jobs') "
                            "WHERE name IN ('platform','labels_json')") == 0,
              "Routing added redundant job metadata columns");
    }
}

}  // namespace hub::tests
