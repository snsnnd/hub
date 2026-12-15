#include "core_test_support.hpp"
#include "automation/store.hpp"

#include <fstream>
#include <future>
#include <iostream>

namespace hub::tests {

void TestJobs() {
    TempDirectory temp;
    hub::Application app(temp.path);
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin_token = app.Login("admin", "test-admin-password").access_token;
    app.CreateUser(admin_token, "alice", "test-alice-password");
    const auto alice_token = app.Login("alice", "test-alice-password").access_token;
    if (!app.Ready().git) {
        std::cout << "SKIP: git is unavailable for job tests\n";
        return;
    }
    const auto project = app.CreateProject(alice_token, "jobs", "Jobs", "");
    auto repository = app.CreateRepository(alice_token, project.id, "build", "Build", "", "main");

    const std::string pipeline =
        "{\"version\":1,\"steps\":[{\"executable\":\"true\",\"args\":[]}],"
        "\"artifact_paths\":[\"dist\"]}";
    hub::CommitCommand commit;
    commit.branch = "refs/heads/main";
    commit.message = "pipeline";
    commit.changes = {{"upsert", ".hub/pipeline.json", "", pipeline}};
    const auto receipt = app.CommitRepositoryChanges(alice_token, repository.id, commit);

    const auto created_runner = app.CreateJobRunner(admin_token, "local-runner");
    Check(created_runner.access_token.rfind("hub_runner_", 0) == 0 &&
              created_runner.access_token.size() == 75,
          "Runner token format is invalid");
    Check(app.ListJobRunners(admin_token, 50, std::nullopt).items.size() == 1,
          "Runner listing failed");
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.ListJobRunners(alice_token, 50, std::nullopt);
    });

    const auto job = app.CreateBuildJob(alice_token, repository.id, receipt.commit_oid,
                                        ".hub/pipeline.json", pipeline);
    Check(job.state == "queued" && job.commit_oid == receipt.commit_oid,
          "Build job creation failed");
    Check(app.ListRepositoryJobs(alice_token, repository.id, 50, std::nullopt).items.size() == 1,
          "Repository job listing failed");
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.GetJob(created_runner.access_token, job.id);
    });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.ClaimJob(alice_token); });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateBuildJob(alice_token, repository.id, receipt.commit_oid, "../escape.json", pipeline);
    });
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateBuildJob(alice_token, repository.id, std::string(40, 'a'),
                           ".hub/pipeline.json", pipeline);
    });
    ExpectError(409, "PIPELINE_CHANGED", [&] {
        app.CreateBuildJob(alice_token, repository.id, receipt.commit_oid,
                           ".hub/pipeline.json", "{\"version\":1}");
    });

    auto claimed = app.ClaimJob(created_runner.access_token);
    Check(claimed.has_value() && claimed->job.id == job.id && claimed->attempt.attempt_no == 1 &&
              claimed->attempt.fencing_token == 1 && claimed->pipeline_json == pipeline,
          "Runner claim failed");
    Check(!app.ClaimJob(created_runner.access_token).has_value(), "Runner claimed the same job twice");
    ExpectError(409, "STALE_ATTEMPT", [&] {
        app.StartJobAttempt(created_runner.access_token, claimed->attempt.id, 99);
    });
    app.StartJobAttempt(created_runner.access_token, claimed->attempt.id,
                        claimed->attempt.fencing_token);
    Check(!app.HeartbeatJobAttempt(created_runner.access_token, claimed->attempt.id,
                                   claimed->attempt.fencing_token),
          "Heartbeat reported an unexpected cancellation");
    ExpectError(409, "STALE_ATTEMPT", [&] {
        app.HeartbeatJobAttempt(created_runner.access_token, claimed->attempt.id, 99);
    });

    app.AppendJobLog(created_runner.access_token, claimed->attempt.id,
                     claimed->attempt.fencing_token, {1, "stdout", "hello\n", 0});
    Check(app.ListJobLogs(alice_token, job.id, 0, 100).items.size() == 1,
          "Job log listing failed");
    ExpectError(409, "STALE_ATTEMPT", [&] {
        app.AppendJobLog(created_runner.access_token, claimed->attempt.id, 99,
                         {2, "stdout", "stale\n", 0});
    });

    const auto archive = app.ArchiveJobSource(created_runner.access_token, claimed->attempt.id);
    Check(archive.size() > 0, "Source archive is empty");

    const auto artifact = app.StoreJobArtifact(created_runner.access_token, claimed->attempt.id,
                                               claimed->attempt.fencing_token, "dist/out.txt",
                                               "artifact-bytes");
    Check(artifact.size == 14 && artifact.sha256.size() == 64, "Artifact metadata is invalid");
    const auto stored = app.GetJobArtifact(alice_token, artifact.id);
    std::ifstream input(stored.path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    Check(bytes == "artifact-bytes", "Artifact content is invalid");
    Check(app.ListJobArtifacts(alice_token, job.id).items.size() == 1, "Artifact listing failed");
    ExpectError(409, "ALREADY_EXISTS", [&] {
        app.StoreJobArtifact(created_runner.access_token, claimed->attempt.id,
                             claimed->attempt.fencing_token, "dist/out.txt", "duplicate");
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.StoreJobArtifact(created_runner.access_token, claimed->attempt.id,
                             claimed->attempt.fencing_token, "../escape", "x");
    });

    const auto canceled = app.CancelJob(alice_token, job.id);
    Check(canceled.cancel_requested, "Job cancellation was not recorded");
    Check(app.HeartbeatJobAttempt(created_runner.access_token, claimed->attempt.id,
                                  claimed->attempt.fencing_token),
          "Heartbeat did not report cancellation");
    app.FinishJobAttempt(created_runner.access_token, claimed->attempt.id,
                         claimed->attempt.fencing_token, "canceled", 0, "", "", "{}");
    Check(app.GetJob(alice_token, job.id).state == "canceled", "Canceled job state is invalid");
    ExpectError(409, "STALE_ATTEMPT", [&] {
        app.FinishJobAttempt(created_runner.access_token, claimed->attempt.id,
                             claimed->attempt.fencing_token, "succeeded", 0, "", "", "{}");
    });

    // A lease that expires is swept on the next claim and fails the job.
    const auto second = app.CreateBuildJob(alice_token, repository.id, receipt.commit_oid,
                                           ".hub/pipeline.json", pipeline);
    const auto lease = app.ClaimJob(created_runner.access_token);
    Check(lease && lease->job.id == second.id, "Second claim failed");
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        hub::platform::Statement update(database.Get(),
            "UPDATE job_attempts SET lease_expires_at=1 WHERE id=?");
        update.Bind(1, lease->attempt.id);
        update.Step();
    }
    Check(!app.ClaimJob(created_runner.access_token).has_value(), "Expired lease was not swept");
    const auto failed = app.GetJob(alice_token, second.id);
    Check(failed.state == "failed" && failed.error_code == "LEASE_EXPIRED",
          "Expired lease did not fail the job");

    const auto windows = app.CreateJobRunner(admin_token, "windows", "windows-x64",
                                             R"({"toolchain":"msvc","arch":"x64"})");
    const auto linux = app.CreateJobRunner(admin_token, "linux", "linux-x64",
                                           R"({"toolchain":"gcc","arch":"x64","extra":"yes"})");
    const auto missing = app.CreateJobRunner(admin_token, "missing-label", "linux-x64",
                                             R"({"arch":"x64"})");
    const auto listed = app.ListJobRunners(admin_token, 50, std::nullopt);
    bool found_linux = false;
    for (const auto& runner : listed.items) {
        if (runner.id == linux.runner.id) {
            found_linux = runner.platform == "linux-x64" &&
                          runner.labels_json == linux.runner.labels_json;
        }
    }
    Check(found_linux, "Runner capabilities did not round-trip");
    for (const auto& invalid : {"[]", "null", R"({"toolchain":1})", R"({"a":true})",
                                R"({"a":{}})", R"({"a":["x"]})", R"({"": "x"})",
                                R"({"bad key":"x"})", R"({"a":"x\u0000y"})",
                                R"({"a\u0000b":"x"})", R"({"a":"x","a":"y"})"}) {
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateJobRunner(admin_token, "invalid-labels", "linux-x64", invalid);
        });
    }
    const auto escaped = app.CreateJobRunner(admin_token, "literal-escape", "",
                                              R"({"note":"literal \\u0000"})");
    Check(escaped.runner.labels_json == R"({"note":"literal \\u0000"})",
          "Literal escaped backslash text was rejected as a decoded NUL");
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateJobRunner(admin_token, "invalid-platform", "linux x64");
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateJobRunner(admin_token, "long-platform", std::string(65, 'a'));
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateJobRunner(admin_token, "long-value", "", "{\"a\":\"" + std::string(257, 'x') + "\"}");
    });

    hub::platform::Database database(temp.path / "db" / "hub.db");
    hub::automation::Store store(database);
    auto order = hub::platform::NowMs();
    const auto enqueue = [&](const std::string& snapshot) {
        hub::Job queued;
        queued.id = hub::platform::NewId();
        queued.repository_id = repository.id;
        queued.actor_id = app.Authenticate(alice_token).id;
        queued.commit_oid = receipt.commit_oid;
        queued.pipeline_path = ".hub/pipeline.json";
        queued.created_at = ++order;
        store.InsertJob(queued, snapshot);
        return queued;
    };
    const auto win_job = enqueue(R"({"platform":"windows-x64","labels":{"toolchain":"msvc"}})");
    const auto linux_job = enqueue(R"({"platform":"linux-x64","labels":{"toolchain":"gcc","arch":"x64"}})");
    const auto platform_job = enqueue(R"({"platform":"linux-x64"})");
    const auto label_job = enqueue(R"({"labels":{"toolchain":"gcc"}})");
    const auto case_job = enqueue(R"({"platform":"Linux-x64"})");
    const auto legacy_job = enqueue(pipeline);
    auto match = app.ClaimJob(missing.access_token);
    Check(match && match->job.id == platform_job.id,
          "Missing runner label did not skip earlier jobs or blocked the queue");
    app.FinishJobAttempt(missing.access_token, match->attempt.id, match->attempt.fencing_token,
                         "succeeded", 0, "", "", "{}");
    auto linux_attempt = app.ClaimJob(linux.access_token);
    Check(linux_attempt && linux_attempt->job.id == linux_job.id,
          "Platform and labels were not matched together as a subset");
    match = app.ClaimJob(created_runner.access_token);
    Check(match && match->job.id == legacy_job.id, "Legacy runner lost unconstrained pipeline compatibility");
    app.FinishJobAttempt(created_runner.access_token, match->attempt.id, match->attempt.fencing_token,
                         "succeeded", 0, "", "", "{}");
    Check(store.FindJob(win_job.id)->state == "queued" &&
              store.FindJob(win_job.id)->attempt == 0 &&
              store.FindJob(win_job.id)->fencing_token == 0,
          "Mismatched jobs were modified by claim");
    Check(!app.ClaimJob(missing.access_token), "Missing label runner claimed a constrained job");

    // Drain blocks only new claims, not any of the existing attempt reporting paths.
    database.WithConnection([&](sqlite3* db) {
        hub::platform::Statement drain(db, "UPDATE job_runners SET status='draining' WHERE id=?");
        drain.Bind(1, linux.runner.id); drain.Step();
    });
    Check(!app.ClaimJob(linux.access_token), "Draining runner claimed new work");
    const auto& attempt = linux_attempt->attempt;
    app.StartJobAttempt(linux.access_token, attempt.id, attempt.fencing_token);
    Check(!app.HeartbeatJobAttempt(linux.access_token, attempt.id, attempt.fencing_token),
          "Draining runner could not heartbeat its existing attempt");
    app.AppendJobLog(linux.access_token, attempt.id, attempt.fencing_token,
                     {1, "stdout", "draining\n", 0});
    app.StoreJobArtifact(linux.access_token, attempt.id, attempt.fencing_token, "drain.txt", "ok");
    Check(!app.ArchiveJobSource(linux.access_token, attempt.id).empty(),
          "Draining runner could not fetch source for an existing attempt");
    app.FinishJobAttempt(linux.access_token, attempt.id, attempt.fencing_token,
                         "succeeded", 0, "", "", "{}");
    database.WithConnection([&](sqlite3* db) {
        hub::platform::Statement ready(db, "UPDATE job_runners SET status='ready' WHERE id=?");
        ready.Bind(1, linux.runner.id); ready.Step();
    });
    match = app.ClaimJob(linux.access_token);
    Check(match && match->job.id == label_job.id, "Label-only pipeline matching failed");
    Check(!app.ClaimJob(linux.access_token), "Platform matching was not case-sensitive");
    app.FinishJobAttempt(linux.access_token, match->attempt.id, match->attempt.fencing_token,
                         "succeeded", 0, "", "", "{}");
    match = app.ClaimJob(windows.access_token);
    Check(match && match->job.id == win_job.id, "Windows runner did not receive its queued job");
    app.CancelJob(alice_token, case_job.id);
    Check(!store.Claim(hub::platform::NewId(), hub::platform::NowMs(), 600000),
          "Unknown runner was allowed to claim");

    for (const auto& invalid : {"null", "[]", "not json", R"({"platform":null})",
                                R"({"platform":1})", R"({"platform":""})",
                                R"({"platform":"linux x64"})", R"({"labels":[]})",
                                R"({"labels":null})", R"({"labels":{"a":false}})",
                                R"({"labels":{"a":"x\ny"}})",
                                R"({"platform":"linux","platform":"windows"})"}) {
        ExpectError(400, "INVALID_ARGUMENT", [&] { enqueue(invalid); });
    }

    // A legacy/corrupt snapshot also must not cause head-of-line blocking.
    const auto corrupt_job = enqueue("{}");
    database.WithConnection([&](sqlite3* db) {
        hub::platform::Statement corrupt(db, "UPDATE job_jobs SET pipeline_json='broken' WHERE id=?");
        corrupt.Bind(1, corrupt_job.id); corrupt.Step();
    });
    const auto after_corrupt = enqueue(pipeline);
    match = app.ClaimJob(created_runner.access_token);
    Check(match && match->job.id == after_corrupt.id, "Corrupt snapshot blocked later queued work");
    app.FinishJobAttempt(created_runner.access_token, match->attempt.id, match->attempt.fencing_token,
                         "succeeded", 0, "", "", "{}");
    app.CancelJob(alice_token, corrupt_job.id);

    const auto contested = enqueue(pipeline);
    hub::platform::Database other_database(temp.path / "db" / "hub.db");
    hub::automation::Store other_store(other_database);
    auto first_claim = std::async(std::launch::async, [&] {
        return store.Claim(created_runner.runner.id, hub::platform::NowMs(), 600000);
    });
    auto second_claim = std::async(std::launch::async, [&] {
        return other_store.Claim(linux.runner.id, hub::platform::NowMs(), 600000);
    });
    const auto first_result = first_claim.get();
    const auto second_result = second_claim.get();
    Check(first_result.has_value() != second_result.has_value(),
          "Competing routing claims did not preserve single-claim atomicity");
    const auto winner = first_result ? first_result : second_result;
    Check(winner->job.id == contested.id && winner->job.attempt == 1 &&
              winner->job.fencing_token == 1,
          "Competing claims modified the attempt or fencing token more than once");

    // Agent owner APIs use dedicated scopes, current grants and the exact repository.
    const auto account = app.CreateServiceAccount(admin_token, "job-agent", "");
    auto grant = app.CreateGrant(alice_token, project.id, "service_account", account.id, "developer");
    const auto expires = hub::platform::NowMs() + 86400000;
    const auto issue = [&](const std::vector<std::string>& scopes,
                           const std::vector<std::string>& projects = {},
                           const std::vector<std::string>& repos = {}) {
        return app.CreateAgentToken(admin_token, account.id, "job-token", scopes, projects, repos, expires);
    };
    const std::vector<std::string> scopes{"repository.read", "job.read", "job.run", "job.cancel", "artifact.read"};
    const auto agent = issue(scopes, {}, {repository.id});
    const auto agent_job = app.CreateBuildJob(agent.access_token, repository.id, receipt.commit_oid,
                                              ".hub/pipeline.json", pipeline);
    Check(agent_job.actor_kind == "service_account" && agent_job.actor_id == account.id &&
              app.GetJob(alice_token, agent_job.id).actor_kind == "service_account",
          "Job service-account actor did not persist");
    Check(job.actor_kind == "user" && job.actor_id == app.Authenticate(alice_token).id,
          "Human Job actor changed");
    Check(app.ReadRepositoryFile(agent.access_token, repository.id, receipt.commit_oid,
                                 ".hub/pipeline.json") == pipeline &&
              app.GetJob(agent.access_token, job.id).id == job.id &&
              !app.ListRepositoryJobs(agent.access_token, repository.id, 200, std::nullopt).items.empty() &&
              app.ListJobLogs(agent.access_token, job.id, 0, 100).items.size() == 1 &&
              app.ListJobArtifacts(agent.access_token, job.id).items.size() == 1 &&
              app.GetJobArtifact(agent.access_token, artifact.id).id == artifact.id,
          "Agent owner reads failed");
    AuditQuery audit;
    audit.action = "JobCreated"; audit.target = agent_job.id;
    const auto events = app.ListAudit(admin_token, audit).items;
    Check(events.size() == 1 && events.front().actor_id == "service_account:" + account.id,
          "Agent Job audit actor was disguised as a user");
    ExpectError(404, "NOT_FOUND", [&] { app.CancelJob(agent.access_token, job.id); });
    const auto second_account = app.CreateServiceAccount(admin_token, "other-job-agent", "");
    app.CreateGrant(alice_token, project.id, "service_account", second_account.id, "developer");
    const auto other_agent = app.CreateAgentToken(admin_token, second_account.id, "other-token", scopes,
                                                  {}, {repository.id}, expires);
    ExpectError(404, "NOT_FOUND", [&] { app.CancelJob(other_agent.access_token, agent_job.id); });

    const auto repository_only = issue({"repository.read", "repository.write"}, {}, {repository.id});
    ExpectError(404, "NOT_FOUND", [&] { app.GetJob(repository_only.access_token, job.id); });
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateBuildJob(repository_only.access_token, repository.id, receipt.commit_oid, ".hub/pipeline.json", pipeline);
    });
    const auto no_repository_scope = issue({"job.read", "job.run", "artifact.read"}, {}, {repository.id});
    ExpectError(404, "NOT_FOUND", [&] { app.GetJob(no_repository_scope.access_token, job.id); });
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateBuildJob(no_repository_scope.access_token, repository.id, receipt.commit_oid, ".hub/pipeline.json", pipeline);
    });
    const auto reader = issue({"repository.read", "job.read"}, {project.id});
    Check(app.GetJob(reader.access_token, agent_job.id).id == agent_job.id, "Project-scoped Job read failed");
    ExpectError(404, "NOT_FOUND", [&] { app.ListJobArtifacts(reader.access_token, job.id); });
    ExpectError(404, "NOT_FOUND", [&] { app.GetJobArtifact(reader.access_token, artifact.id); });
    ExpectError(404, "NOT_FOUND", [&] { app.CancelJob(reader.access_token, agent_job.id); });
    const auto artifact_only = issue({"repository.read", "artifact.read"}, {}, {repository.id});
    ExpectError(404, "NOT_FOUND", [&] { app.GetJobArtifact(artifact_only.access_token, artifact.id); });
    for (const auto& scope : {"job.run", "job.cancel"}) {
        ExpectError(400, "INVALID_ARGUMENT", [&] { issue({scope}, {project.id}); });
    }

    const auto sibling = app.CreateRepository(alice_token, project.id, "sibling-jobs", "Sibling", "", "main");
    const auto sibling_token = issue(scopes, {project.id}, {sibling.id});
    // Even project-wide reads do not widen execution/cancellation resources.
    const auto deny_all_reads = [&](const std::string& token, int status, const std::string& code) {
        ExpectError(status, code, [&] { app.ListRepositoryJobs(token, repository.id, 50, std::nullopt); });
        ExpectError(status, code, [&] { app.GetJob(token, agent_job.id); });
        ExpectError(status, code, [&] { app.ListJobLogs(token, job.id, 0, 100); });
        ExpectError(status, code, [&] { app.ListJobArtifacts(token, job.id); });
        ExpectError(status, code, [&] { app.GetJobArtifact(token, artifact.id); });
        ExpectError(status, code, [&] { app.CancelJob(token, agent_job.id); });
        ExpectError(status, code, [&] { app.ReadRepositoryFile(token, repository.id, receipt.commit_oid, ".hub/pipeline.json"); });
        ExpectError(status, code, [&] { app.CreateBuildJob(token, repository.id, receipt.commit_oid, ".hub/pipeline.json", pipeline); });
    };
    deny_all_reads(issue(scopes, {}, {sibling.id}).access_token, 404, "NOT_FOUND");
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateBuildJob(sibling_token.access_token, repository.id, receipt.commit_oid, ".hub/pipeline.json", pipeline);
    });
    ExpectError(404, "NOT_FOUND", [&] { app.CancelJob(sibling_token.access_token, agent_job.id); });

    // Every execution endpoint remains runner-only, even for a fully scoped Agent.
    ExpectError(401, "UNAUTHENTICATED", [&] { app.ClaimJob(agent.access_token); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.StartJobAttempt(agent.access_token, attempt.id, attempt.fencing_token); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.HeartbeatJobAttempt(agent.access_token, attempt.id, attempt.fencing_token); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.AppendJobLog(agent.access_token, attempt.id, attempt.fencing_token, {2,"stdout","x",0}); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.FinishJobAttempt(agent.access_token, attempt.id, attempt.fencing_token, "succeeded", 0, "", "", "{}"); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.ArchiveJobSource(agent.access_token, attempt.id); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.StoreJobArtifact(agent.access_token, attempt.id, attempt.fencing_token, "x.txt", "x"); });
    ExpectError(403, "PERMISSION_DENIED", [&] { app.CreateJobRunner(agent.access_token, "forbidden"); });
    ExpectError(403, "PERMISSION_DENIED", [&] { app.ListJobRunners(agent.access_token, 50, std::nullopt); });

    app.DeleteGrant(alice_token, grant.id, grant.version);
    grant = app.CreateGrant(alice_token, project.id, "service_account", account.id, "viewer");
    Check(app.GetJob(agent.access_token, agent_job.id).id == agent_job.id, "Viewer lost Job reads");
    ExpectError(404, "NOT_FOUND", [&] { app.CancelJob(agent.access_token, agent_job.id); });
    ExpectError(400, "INVALID_ARGUMENT", [&] { issue({"job.run"}, {}, {repository.id}); });
    app.DeleteGrant(alice_token, grant.id, grant.version);
    deny_all_reads(agent.access_token, 404, "NOT_FOUND");
    grant = app.CreateGrant(alice_token, project.id, "service_account", account.id, "developer");
    const auto canceller = issue({"repository.read", "job.cancel"}, {}, {repository.id});
    Check(app.CancelJob(canceller.access_token, agent_job.id).state == "canceled",
          "Same-account cancellation with a separate cancel-only token failed");
    app.RevokeAgentToken(admin_token, account.id, agent.token.id);
    deny_all_reads(agent.access_token, 401, "UNAUTHENTICATED");
    database.WithConnection([&](sqlite3* db) {
        hub::platform::Statement expire(db, "UPDATE iam_agent_tokens SET expires_at=1 WHERE id=?");
        expire.Bind(1, canceller.token.id); expire.Step();
    });
    deny_all_reads(canceller.access_token, 401, "UNAUTHENTICATED");
}

void TestRunnerManagement() {
    TempDirectory temp;
    auto owned = std::make_unique<hub::Application>(temp.path);
    auto& app = *owned;
    app.InitializeAdmin("admin","test-admin-password");
    const auto admin = app.Login("admin","test-admin-password").access_token;
    const auto user = app.CreateUser(admin,"ordinary","test-user-password");
    const auto human = app.Login("ordinary","test-user-password").access_token;
    const auto project = app.CreateProject(admin,"runner-management","Runner management","");
    const auto repository = app.CreateRepository(admin,project.id,"build","Build","","main");
    const auto account = app.CreateServiceAccount(admin,"runner-agent","");
    app.CreateGrant(admin,project.id,"service_account",account.id,"viewer");
    const auto agent = app.CreateAgentToken(admin,account.id,"reader",{"project.read"},{project.id},{},
                                            hub::platform::NowMs()+86400000);
    const auto created = app.CreateJobRunner(admin,"managed");
    auto runner = app.GetJobRunner(admin,created.runner.id);
    for (const auto& forbidden : {human,agent.access_token,created.access_token}) {
        ExpectError(403,"PERMISSION_DENIED",[&] { app.GetJobRunner(forbidden,runner.id); });
        ExpectError(403,"PERMISSION_DENIED",[&] {
            app.UpdateJobRunner(forbidden,runner.id,1,"forbidden",std::nullopt,std::nullopt,std::nullopt,std::nullopt);
        });
        ExpectError(403,"PERMISSION_DENIED",[&] { app.RotateJobRunnerCredential(forbidden,runner.id,1); });
        ExpectError(403,"PERMISSION_DENIED",[&] { app.ListRunnerAttempts(forbidden,runner.id,50,std::nullopt); });
    }
    ExpectError(400,"INVALID_ARGUMENT",[&] {
        app.UpdateJobRunner(admin,runner.id,1,std::nullopt,std::nullopt,std::nullopt,std::nullopt,std::nullopt);
    });
    for (const auto concurrency : {0,65}) ExpectError(400,"INVALID_ARGUMENT",[&] {
        app.UpdateJobRunner(admin,runner.id,1,std::nullopt,std::nullopt,std::nullopt,concurrency,std::nullopt);
    });
    ExpectError(400,"INVALID_ARGUMENT",[&] {
        app.UpdateJobRunner(admin,runner.id,1,std::nullopt,std::nullopt,std::nullopt,std::nullopt,"busy");
    });
    for (const auto& labels : {"[]",R"({"bad":1})",R"({"bad key":"x"})"})
        ExpectError(400,"INVALID_ARGUMENT",[&] {
            app.UpdateJobRunner(admin,runner.id,1,std::nullopt,std::nullopt,labels,std::nullopt,std::nullopt);
        });
    ExpectError(400,"INVALID_ARGUMENT",[&] {
        app.UpdateJobRunner(admin,runner.id,1,std::nullopt,"bad platform",std::nullopt,std::nullopt,std::nullopt);
    });
    runner = app.UpdateJobRunner(admin,runner.id,1,"renamed","linux-x64",R"({"pool":"build"})",1,"ready");
    Check(runner.version == 2 && runner.name == "renamed" && runner.platform == "linux-x64" &&
              runner.labels_json == R"({"pool":"build"})", "Runner metadata PATCH failed");
    ExpectError(409,"VERSION_CONFLICT",[&] {
        app.UpdateJobRunner(admin,runner.id,1,"stale",std::nullopt,std::nullopt,std::nullopt,std::nullopt);
    });
    hub::platform::Database database(temp.path / "db" / "hub.db");
    hub::platform::Database other_database(temp.path / "db" / "hub.db");
    hub::automation::Store store(database), other_store(other_database);
    const auto enqueue = [&] {
        hub::Job job;
        job.id = hub::platform::NewId(); job.repository_id = repository.id; job.actor_id = user.id;
        job.commit_oid = std::string(40,'a'); job.pipeline_path = ".hub/pipeline.json";
        job.created_at = hub::platform::NowMs();
        store.InsertJob(job,"{}");
        return job;
    };
    enqueue(); enqueue(); enqueue();
    auto claim1 = std::async(std::launch::async,[&] { return store.Claim(runner.id,hub::platform::NowMs(),600000); });
    auto claim2 = std::async(std::launch::async,[&] { return other_store.Claim(runner.id,hub::platform::NowMs(),600000); });
    const auto result1 = claim1.get(), result2 = claim2.get();
    Check(result1.has_value() != result2.has_value(),"Concurrent claims oversubscribed max_concurrency=1");
    const auto first = result1 ? *result1 : *result2;
    Check(app.ListRunnerAttempts(admin,runner.id,50,std::nullopt).items.size() == 1,
          "Active attempt visibility is incorrect");
    runner = app.UpdateJobRunner(admin,runner.id,2,std::nullopt,std::nullopt,std::nullopt,2,std::nullopt);
    const auto second = app.ClaimJob(created.access_token);
    Check(second && !app.ClaimJob(created.access_token),"max_concurrency=2 was not enforced");
    auto page = app.ListRunnerAttempts(admin,runner.id,1,std::nullopt);
    Check(page.items.size() == 1 && page.next_cursor.has_value(),"Runner attempt pagination missing cursor");
    const auto tail = app.ListRunnerAttempts(admin,runner.id,1,page.next_cursor);
    Check(tail.items.size() == 1 && tail.items[0].id != page.items[0].id && !tail.next_cursor,
          "Runner attempt pagination repeated an attempt");
    runner = app.UpdateJobRunner(admin,runner.id,3,std::nullopt,std::nullopt,std::nullopt,1,std::nullopt);
    Check(!app.ClaimJob(created.access_token),"Lowering capacity did not block new claims");
    runner = app.UpdateJobRunner(admin,runner.id,4,std::nullopt,std::nullopt,std::nullopt,std::nullopt,"draining");
    Check(!app.ClaimJob(created.access_token),"Draining runner received a new claim");
    app.StartJobAttempt(created.access_token,first.attempt.id,first.attempt.fencing_token);
    Check(!app.HeartbeatJobAttempt(created.access_token,first.attempt.id,first.attempt.fencing_token),
          "Draining runner lost heartbeat permission");
    app.FinishJobAttempt(created.access_token,first.attempt.id,first.attempt.fencing_token,"succeeded",0,"","","{}");
    const auto rotated = app.RotateJobRunnerCredential(admin,runner.id,5);
    Check(rotated.access_token != created.access_token && rotated.runner.version == 6 && rotated.runner.status == "draining",
          "Runner rotation reused credential or changed status");
    ExpectError(401,"UNAUTHENTICATED",[&] { app.ClaimJob(created.access_token); });
    ExpectError(401,"UNAUTHENTICATED",[&] {
        app.HeartbeatJobAttempt(created.access_token,second->attempt.id,second->attempt.fencing_token);
    });
    // A caller authenticated before rotation must be rechecked inside the claim transaction.
    ExpectError(401,"UNAUTHENTICATED",[&] {
        store.Claim(runner.id,hub::platform::NowMs(),600000,hub::platform::TokenDigest(created.access_token));
    });
    Check(!app.ClaimJob(rotated.access_token),"Rotation enabled a draining runner");
    app.StartJobAttempt(rotated.access_token,second->attempt.id,second->attempt.fencing_token);
    ExpectError(409,"VERSION_CONFLICT",[&] { app.RotateJobRunnerCredential(admin,runner.id,5); });
    runner = app.UpdateJobRunner(admin,runner.id,6,std::nullopt,std::nullopt,std::nullopt,std::nullopt,"disabled");
    ExpectError(401,"UNAUTHENTICATED",[&] {
        app.HeartbeatJobAttempt(rotated.access_token,second->attempt.id,second->attempt.fencing_token);
    });
    Check(app.ListRunnerAttempts(admin,runner.id,50,std::nullopt).items.size() == 1,
          "Disabling silently dropped the active attempt");
    const auto disabled_rotation = app.RotateJobRunnerCredential(admin,runner.id,7);
    ExpectError(401,"UNAUTHENTICATED",[&] { app.ClaimJob(disabled_rotation.access_token); });
    runner = app.UpdateJobRunner(admin,runner.id,8,std::nullopt,std::nullopt,std::nullopt,std::nullopt,"ready");
    ExpectError(401,"UNAUTHENTICATED",[&] { app.ClaimJob(rotated.access_token); });
    app.HeartbeatJobAttempt(disabled_rotation.access_token,second->attempt.id,second->attempt.fencing_token);
    app.FinishJobAttempt(disabled_rotation.access_token,second->attempt.id,second->attempt.fencing_token,
                         "succeeded",0,"","","{}");
    Check(app.ListRunnerAttempts(admin,runner.id,50,std::nullopt).items.empty(),"Finished attempts remained active");
    const auto third = app.ClaimJob(disabled_rotation.access_token);
    Check(third.has_value(),"Finishing did not release runner capacity");
    enqueue();
    database.WithConnection([&](sqlite3* db) {
        hub::platform::Statement expire(db,"UPDATE job_attempts SET lease_expires_at=1 WHERE id=?");
        expire.Bind(1,third->attempt.id); expire.Step();
    });
    Check(app.ListRunnerAttempts(admin,runner.id,50,std::nullopt).items.empty(),"Expired lease remained visible as active");
    const auto fourth = app.ClaimJob(disabled_rotation.access_token);
    Check(fourth && app.GetJob(admin,third->job.id).state == "failed", "Expired lease did not free runner capacity");
    Check(app.GetJobRunner(admin,runner.id).version == 9,"Heartbeat unexpectedly invalidated management ETag");
    SqlConnection inspect(temp.path / "db" / "hub.db");
    Check(inspect.Count("SELECT COUNT(*) FROM job_runners WHERE length(credential_hash)!=64 OR credential_hash LIKE 'hub_runner_%'") == 0,
          "Runner rotation persisted a plaintext credential");
    AuditQuery audit; audit.action = "JobRunnerCredentialRotated";
    Check(app.ListAudit(admin,audit).items.size() == 2,"Runner rotation audit missing or duplicated");
    owned.reset();
    hub::Application reopened(temp.path);
    Check(reopened.GetJobRunner(admin,runner.id).version == 9,"Runner version did not survive restart");
    ExpectError(401,"UNAUTHENTICATED",[&] { reopened.ClaimJob(created.access_token); });
    Check(!reopened.ClaimJob(disabled_rotation.access_token),"Runner restart lost capacity enforcement");
}

} // namespace hub::tests
