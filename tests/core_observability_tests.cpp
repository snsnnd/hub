#include "core_test_support.hpp"
#include "platform/observability.hpp"

#include <future>
#include <iostream>
#include <sstream>

namespace hub::tests {
void TestObservability() {
    using namespace hub::platform;
    const auto prior = CurrentRequestContext();
    {
        RequestScope outer({"request-outer", "actor-outer"});
        {
            RequestScope inner({"request-inner", "actor-inner"});
            const auto line = FormatLogEvent("info", "test.event", {
                {"error_code", "SAFE\n\"value"}, {"Authorization", "never-log-this"},
                {"password", "secret-password"}, {"body", "attachment-body"}});
            Check(line.find("request-inner") != std::string::npos && line.back() == '\n', "Missing log context or JSONL delimiter");
            Check(line.find("SAFE\\u000a\\\"value") != std::string::npos, "Log fields are not JSON escaped");
            Check(line.find("never-log-this") == std::string::npos && line.find("secret-password") == std::string::npos &&
                  line.find("attachment-body") == std::string::npos, "Logger accepted sensitive fields");
            Check(line.find('\n') == line.size() - 1, "Log injection escaped its JSON line");
        }
        Check(CurrentRequestContext().request_id == "request-outer", "Nested request scope did not restore context");
        auto worker = std::async(std::launch::async, [] {
            Check(CurrentRequestContext().request_id.empty(), "Request context leaked into another thread");
            RequestScope scope({"worker", ""});
            return CurrentRequestContext().request_id;
        });
        Check(worker.get() == "worker" && CurrentRequestContext().request_id == "request-outer", "Context is not thread-local");
    }
    Check(CurrentRequestContext().request_id == prior.request_id && CurrentRequestContext().actor_id == prior.actor_id,
          "Request scope leaked context");

    RecordHttpStarted();
    RecordHttpCompleted("arbitrary-user-label", 201, 0.02);
    RecordQueueRejected(false);
    RecordProcessFailure();
    const auto metrics = PrometheusMetrics();
    Check(metrics.find("# TYPE hub_http_request_duration_seconds histogram") != std::string::npos &&
          metrics.find("hub_http_request_duration_seconds_bucket{transport=\"other\",le=\"+Inf\"} 1") != std::string::npos,
          "Prometheus histogram is invalid");
    Check(metrics.find("arbitrary-user-label") == std::string::npos && metrics.find("request-outer") == std::string::npos,
          "High-cardinality values escaped into metrics");

    {
        struct Capture {
            std::ostringstream text;
            std::streambuf* previous{std::cerr.rdbuf(text.rdbuf())};
            ~Capture() { std::cerr.rdbuf(previous); }
        } capture;
        RequestScope scope({"process-request", "process-actor"});
        ExpectError(500, "PROCESS_INVALID", [&] {
            RunProcess({{}, {{"TOKEN", "process-secret"}}, "private-input", 100, std::chrono::seconds(1)});
        });
        const auto failed = RunProcess({{"git", "--hub-invalid-option-process-secret"}, {}, "private-input", 4096,
                                        std::chrono::seconds(10)});
        Check(failed.exit_code != 0, "Process failure probe unexpectedly succeeded");
        const auto logs = capture.text.str();
        Check(logs.find("process.failed") != std::string::npos && logs.find("process-request") != std::string::npos &&
              logs.find("PROCESS_INVALID") != std::string::npos && logs.find("PROCESS_EXIT_NONZERO") != std::string::npos,
              "Process failures were not logged with request context");
        Check(logs.find("process-secret") == std::string::npos && logs.find("private-input") == std::string::npos,
              "Process arguments/environment/input leaked to logs");
    }

    TempDirectory temp;
    Database database(temp.path / "audit.db");
    const auto append = [&](const char* action, const char* target) {
        database.AppendAudit({0, NewId(), "audit-request", "actor", action, "success", target, 123});
    };
    append("Created", "one"); append("Created", "two"); append("Changed", "one");
    AuditQuery query;
    query.limit = 1;
    auto first = database.ListAudit(query);
    Check(first.items.size() == 1 && first.next_cursor.has_value(), "Audit pagination did not produce a cursor");
    append("Created", "concurrent");
    query.cursor = first.next_cursor;
    auto second = database.ListAudit(query);
    query.cursor = second.next_cursor;
    auto third = database.ListAudit(query);
    Check(second.items.size() == 1 && third.items.size() == 1 && !third.next_cursor &&
          first.items[0].sequence < second.items[0].sequence && second.items[0].sequence < third.items[0].sequence,
          "Audit cursor duplicated, omitted or included post-snapshot inserts");
    query.cursor = first.next_cursor;
    query.action = "Created";
    ExpectError(400, "INVALID_ARGUMENT", [&] { database.ListAudit(query); });
    query.cursor.reset();
    query.actor = "actor"; query.outcome = "success"; query.target = "one";
    Check(database.ListAudit(query).items.size() == 1, "Combined audit filters failed");
    query.target = "' OR 1=1 --";
    Check(database.ListAudit(query).items.empty(), "Audit filters were not SQL-bound");
    query = {}; query.cursor = "a1:999:1:bad";
    ExpectError(400, "INVALID_ARGUMENT", [&] { database.ListAudit(query); });
    query = {}; query.limit = 201;
    ExpectError(400, "INVALID_ARGUMENT", [&] { database.ListAudit(query); });
    query = {}; query.outcome = "unknown";
    ExpectError(400, "INVALID_ARGUMENT", [&] { database.ListAudit(query); });

    const auto rollback_id = NewId();
    try {
        RequestScope scope({"rolled-back", "actor"});
        database.Transaction([&] {
            database.AppendEvent({rollback_id, "RollbackEvent", "target", 1, "actor", NowMs(), "{\"secret\":true}"});
            throw std::runtime_error("rollback");
        });
    } catch (const std::runtime_error&) {}
    query = {}; query.action = "RollbackEvent";
    Check(database.ListAudit(query).items.empty(), "Audit survived a rolled-back domain mutation");
    {
        RequestScope scope({"committed-request", "actor"});
        database.AppendEvent({NewId(), "CommittedEvent", "target", 1, "actor", NowMs(), "{\"secret\":true}"});
    }
    query.action = "CommittedEvent";
    const auto committed = database.ListAudit(query);
    Check(committed.items.size() == 1 && committed.items[0].request_id == "committed-request", "Outbox/audit atomic linkage failed");
    database.WithConnection([&](sqlite3* db) {
        Check(sqlite3_exec(db, "UPDATE audit_events SET target='changed'", nullptr, nullptr, nullptr) != SQLITE_OK,
              "Audit records can be updated");
        Check(sqlite3_exec(db, "DELETE FROM audit_events", nullptr, nullptr, nullptr) != SQLITE_OK,
              "Audit records can be deleted");
        Statement count(db, "SELECT COUNT(*) FROM outbox_events WHERE type='RollbackEvent'");
        Check(count.Step() && count.Int64(0) == 0, "Outbox survived rollback");
        Check(sqlite3_exec(db, "CREATE TRIGGER audit_force_failure BEFORE INSERT ON audit_events "
            "WHEN NEW.action='FailingEvent' BEGIN SELECT RAISE(ABORT,'forced'); END", nullptr, nullptr, nullptr) == SQLITE_OK,
            "Cannot inject audit storage failure");
    });
    ExpectError(503, "STORAGE_UNAVAILABLE", [&] {
        database.AppendEvent({NewId(), "FailingEvent", "target", 1, "actor", NowMs(), "{}"});
    });
    database.WithConnection([](sqlite3* db) {
        Statement count(db, "SELECT COUNT(*) FROM outbox_events WHERE type='FailingEvent'");
        Check(count.Step() && count.Int64(0) == 0, "Failed audit left a committed outbox event");
    });

    // Simulate an existing v6 installation: upgrade adds an empty audit log,
    // preserves all six migration rows and never copies historical outbox data.
    TempDirectory legacy;
    const auto legacy_path = legacy.path / "v6.db";
    { Database initial(legacy_path); }
    {
        SqlConnection connection(legacy_path);
        connection.Execute("DROP TABLE audit_events;"
            "DROP TABLE file_attachments;"
            "CREATE TABLE file_attachments ("
            "id TEXT PRIMARY KEY NOT NULL,repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
            "kind TEXT NOT NULL CHECK(kind IN ('attachment')),display_name TEXT NOT NULL,object_key TEXT NOT NULL UNIQUE,"
            "content_type TEXT NOT NULL,size INTEGER NOT NULL CHECK(size>=0),sha256 TEXT NOT NULL,"
            "state TEXT NOT NULL CHECK(state IN ('ready','deleted')),creator_id TEXT NOT NULL REFERENCES iam_users(id),"
            "created_at INTEGER NOT NULL,deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0),"
            "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1));"
            "DROP TABLE iam_agent_token_repositories; DROP TABLE iam_agent_token_projects;"
            "DROP TABLE iam_agent_token_scopes; DROP TABLE iam_agent_tokens;"
            "DROP TABLE iam_service_accounts;"
            "DROP TABLE attachment_upload_sessions;"
            "DROP TABLE platform_ssh_certificates; DROP TABLE platform_environment_ssh_configs;"
            "DROP TABLE platform_deployment_events; DROP TABLE platform_deployments;"
            "DROP TABLE platform_release_artifacts; DROP TABLE platform_environments;"
            "DROP TABLE platform_releases;"
            "DROP TABLE job_artifacts; DROP TABLE job_logs; DROP TABLE job_attempts;"
            "DROP TABLE job_jobs; DROP TABLE job_runners;"
            "DELETE FROM schema_migrations WHERE version>=7;"
            "INSERT INTO outbox_events VALUES('legacy','LegacyEvent','target',1,'actor',0,'{}');");
    }
    {
        Database upgraded(legacy_path);
        Check(upgraded.ListAudit({}).items.empty(), "Migration fabricated audit history from outbox");
        upgraded.WithConnection([](sqlite3* db) {
            Statement versions(db, "SELECT COUNT(*) FROM schema_migrations WHERE version BETWEEN 1 AND 7");
            Check(versions.Step() && versions.Int64(0) == 7, "Migration history was changed");
            Statement outbox(db, "SELECT COUNT(*) FROM outbox_events WHERE id='legacy'");
            Check(outbox.Step() && outbox.Int64(0) == 1, "v6 outbox data was lost");
        });
    }
    {
        SqlConnection connection(legacy_path);
        connection.Execute("INSERT INTO schema_migrations VALUES(19,0)");
    }
    ExpectError(503, "SCHEMA_VERSION_UNSUPPORTED", [&] { Database future(legacy_path); });

    TempDirectory app_temp;
    Application app(app_temp.path);
    const auto admin = app.InitializeAdmin("admin", "audit-admin-password");
    const auto login = app.Login("admin", "audit-admin-password");
    const auto user = app.CreateUser(login.access_token, "member", "audit-member-password");
    const auto member = app.Login("member", "audit-member-password");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.ListAudit("invalid", {}); });
    ExpectError(403, "PERMISSION_DENIED", [&] { app.ListAudit(member.access_token, {}); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("admin", "incorrect-password"); });
    AuditQuery denied; denied.action = "Login"; denied.outcome = "denied";
    const auto denial = app.ListAudit(login.access_token, denied);
    Check(denial.items.size() == 1 && denial.items[0].actor_id.empty(), "Failed login was not audited anonymously");
    AuditQuery created; created.actor = admin.id; created.target = user.id; created.action = "UserCreated";
    Check(app.ListAudit(login.access_token, created).items.size() == 1, "Application mutation is missing its audit record");
    app.Logout(member.access_token);
}
} // namespace hub::tests
