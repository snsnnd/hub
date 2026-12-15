#include "core_test_support.hpp"

#include <fstream>
#include <iostream>

namespace hub::tests {

void TestDeployments() {
    TempDirectory temp;
    hub::Application app(temp.path);
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin = app.Login("admin", "test-admin-password").access_token;
    app.CreateUser(admin, "alice", "test-alice-password");
    app.CreateUser(admin, "bobby", "test-bob-password");
    const auto alice = app.Login("alice", "test-alice-password").access_token;
    const auto bob = app.Login("bobby", "test-bob-password").access_token;
    if (!app.Ready().git) {
        std::cout << "SKIP: git is unavailable for deployment tests\n";
        return;
    }
    const auto project = app.CreateProject(alice, "deployments", "Deployments", "");
    auto repository = app.CreateRepository(alice, project.id, "app", "App", "", "main");

    const std::string pipeline =
        R"({"version":1,"steps":[{"executable":"true"}],"artifact_paths":["dist"]})";
    const std::string deploy_manifest =
        R"({"version":1,"steps":[{"executable":"true","args":[]}],)"
        R"("health_check":{"executable":"true","args":[],"timeout_seconds":30}})";
    hub::CommitCommand commit;
    commit.branch = "refs/heads/main";
    commit.message = "pipeline and deploy manifest";
    commit.changes = {{"upsert", ".hub/pipeline.json", "", pipeline},
                      {"upsert", ".hub/deploy.json", "", deploy_manifest}};
    const auto receipt = app.CommitRepositoryChanges(alice, repository.id, commit);
    const auto oid = receipt.commit_oid;

    const auto build_runner = app.CreateJobRunner(admin, "build-runner");
    const auto deploy_runner = app.CreateJobRunner(admin, "deploy-runner", "linux-x64",
                                                   R"({"pool":"prod"})");
    const auto wrong_runner = app.CreateJobRunner(admin, "wrong-runner");

    const auto build_release = [&](const std::string& label) {
        const auto job = app.CreateBuildJob(alice, repository.id, oid, ".hub/pipeline.json",
                                            pipeline);
        const auto claimed = app.ClaimJob(build_runner.access_token);
        Check(claimed && claimed->job.id == job.id, "Build runner did not claim its job");
        app.StartJobAttempt(build_runner.access_token, claimed->attempt.id,
                            claimed->attempt.fencing_token);
        app.StoreJobArtifact(build_runner.access_token, claimed->attempt.id,
                             claimed->attempt.fencing_token, "dist/out.txt",
                             "content-" + label);
        app.FinishJobAttempt(build_runner.access_token, claimed->attempt.id,
                             claimed->attempt.fencing_token, "succeeded", 0, "", "", "{}");
        return app.CreateRelease(alice, repository.id, job.id, label);
    };

    const auto release1 = build_release("v1");
    Check(release1.state == "published" && release1.commit_oid == oid &&
              release1.artifacts.size() == 1 && release1.artifacts[0].name == "dist/out.txt" &&
              release1.manifest_json.find("\"version_label\":\"v1\"") != std::string::npos,
          "Release was not snapshotted from the build job");
    Check(app.GetRelease(alice, release1.id).id == release1.id, "Release read failed");
    Check(app.ListRepositoryReleases(alice, repository.id, 50, std::nullopt).items.size() == 1,
          "Release listing failed");
    ExpectError(409, "ALREADY_EXISTS", [&] {
        app.CreateRelease(alice, repository.id, release1.build_job_id, "v1");
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateRelease(alice, repository.id, release1.build_job_id, "");
    });
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateRelease(alice, repository.id, "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "v2");
    });

    // A tampered or missing artifact snapshot must never be published.
    const auto artifact = app.ListJobArtifacts(alice, release1.build_job_id).items.front();
    const auto artifact_path = app.GetJobArtifact(alice, artifact.id).path;
    {
        std::ofstream output(artifact_path, std::ios::binary | std::ios::trunc);
        output << "tampered";
    }
    ExpectError(409, "ARTIFACT_HASH_MISMATCH", [&] {
        app.CreateRelease(alice, repository.id, release1.build_job_id, "tampered");
    });
    {
        std::ofstream output(artifact_path, std::ios::binary | std::ios::trunc);
        output << "content-v1";
    }
    const auto release2 = app.CreateRelease(alice, repository.id, release1.build_job_id, "v2");
    Check(release2.version_label == "v2", "Second release from the same job failed");

    // Environment CRUD, CAS and human-only authorization.
    const auto environment = app.CreateEnvironment(
        alice, project.id, "prod", "Production", "", "linux-x64", R"({"pool":"prod"})");
    Check(environment.state == "active" && environment.version == 1 &&
              environment.target_platform == "linux-x64",
          "Environment creation failed");
    Check(app.ListProjectEnvironments(alice, project.id, 50, std::nullopt).items.size() == 1,
          "Environment listing failed");
    ExpectError(409, "ALREADY_EXISTS", [&] {
        app.CreateEnvironment(alice, project.id, "prod", "Other", "", "", "{}");
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateEnvironment(alice, project.id, "bad-slug-", "Bad", "", "", "{}");
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateEnvironment(alice, project.id, "bad-labels", "Bad", "", "", "[]");
    });
    const auto renamed = app.UpdateEnvironment(alice, environment.id, 1, "Production EU",
                                               std::nullopt, std::nullopt, std::nullopt,
                                               std::nullopt);
    Check(renamed.name == "Production EU" && renamed.version == 2, "Environment PATCH failed");
    ExpectError(409, "VERSION_CONFLICT", [&] {
        app.UpdateEnvironment(alice, environment.id, 1, "Stale", std::nullopt, std::nullopt,
                              std::nullopt, std::nullopt);
    });
    const auto bob_project = app.CreateProject(bob, "bob-deployments", "Bob", "");
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateEnvironment(bob, project.id, "stolen", "Stolen", "", "", "{}");
    });
    ExpectError(404, "NOT_FOUND", [&] { app.GetEnvironment(bob, environment.id); });
    ExpectError(404, "NOT_FOUND", [&] { app.GetRelease(bob, release1.id); });

    const auto account = app.CreateServiceAccount(admin, "deploy-agent", "");
    app.CreateGrant(alice, project.id, "service_account", account.id, "viewer");
    const auto agent = app.CreateAgentToken(
        admin, account.id, "deploy-read", {"project.read"}, {project.id}, {},
        hub::platform::NowMs() + 86400000);
    Check(app.GetEnvironment(agent.access_token, environment.id).id == environment.id,
          "Agent project.read could not read an environment");
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.CreateEnvironment(agent.access_token, project.id, "agent-env", "Agent", "", "", "{}");
    });
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.UpdateEnvironment(agent.access_token, environment.id, 2, "Agent", std::nullopt,
                              std::nullopt, std::nullopt, std::nullopt);
    });
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.CreateDeployment(agent.access_token, environment.id, release1.id);
    });

    // Routing uses the environment target, not the deploy manifest's own fields.
    auto deployment = app.CreateDeployment(alice, environment.id, release1.id);
    Check(deployment.state == "queued" && deployment.action == "deploy" &&
              deployment.previous_release_id.has_value() == false && deployment.job_id,
          "Deployment was not queued");
    Check(app.ListEnvironmentDeployments(alice, environment.id, 50, std::nullopt).items.size() == 1,
          "Deployment listing failed");
    ExpectError(409, "ENVIRONMENT_STATE_CONFLICT", [&] {
        app.CreateDeployment(alice, environment.id, release1.id);
    });
    Check(!app.ClaimJob(wrong_runner.access_token).has_value(),
          "A runner that misses the environment target claimed a deploy job");
    auto claimed = app.ClaimJob(deploy_runner.access_token);
    Check(claimed && claimed->job.id == *deployment.job_id &&
              claimed->job.kind == "deploy" && claimed->pipeline_json == deploy_manifest,
          "Deploy runner did not claim the deploy job with its manifest snapshot");
    Check(app.GetDeployment(alice, deployment.id).state == "claimed",
          "Claim did not propagate to the deployment");
    app.StartJobAttempt(deploy_runner.access_token, claimed->attempt.id,
                        claimed->attempt.fencing_token);
    Check(app.GetDeployment(alice, deployment.id).state == "running",
          "Runner start did not propagate to the deployment");
    app.FinishJobAttempt(deploy_runner.access_token, claimed->attempt.id,
                         claimed->attempt.fencing_token, "succeeded", 0, "", "", "{}");
    deployment = app.GetDeployment(alice, deployment.id);
    auto current_environment = app.GetEnvironment(alice, environment.id);
    Check(deployment.state == "succeeded" && current_environment.current_release_id &&
              *current_environment.current_release_id == release1.id &&
              !current_environment.previous_release_id,
          "Successful deploy did not switch the environment");

    // Cancel a queued deployment; the linked job must end canceled too.
    auto cancel = app.CreateDeployment(alice, environment.id, release2.id);
    const auto canceled = app.CancelDeployment(alice, cancel.id, cancel.version);
    Check(canceled.state == "canceled" && app.GetJob(alice, *cancel.job_id).state == "canceled",
          "Queued deployment cancellation did not propagate");
    ExpectError(409, "DEPLOYMENT_STATE_CONFLICT", [&] {
        app.CancelDeployment(alice, canceled.id, canceled.version);
    });

    // Second successful deploy makes release1 the previous release.
    auto second = app.CreateDeployment(alice, environment.id, release2.id);
    claimed = app.ClaimJob(deploy_runner.access_token);
    Check(claimed && claimed->job.id == *second.job_id, "Second deploy was not claimed");
    app.StartJobAttempt(deploy_runner.access_token, claimed->attempt.id,
                        claimed->attempt.fencing_token);
    app.FinishJobAttempt(deploy_runner.access_token, claimed->attempt.id,
                         claimed->attempt.fencing_token, "succeeded", 0, "", "", "{}");
    second = app.GetDeployment(alice, second.id);
    current_environment = app.GetEnvironment(alice, environment.id);
    Check(*current_environment.current_release_id == release2.id &&
              current_environment.previous_release_id &&
              *current_environment.previous_release_id == release1.id,
          "Second deploy did not retain the previous release");

    ExpectError(409, "VERSION_CONFLICT", [&] {
        app.RollbackDeployment(alice, second.id, second.version - 1);
    });
    auto rollback = app.RollbackDeployment(alice, second.id, second.version);
    Check(rollback.action == "rollback" && rollback.release_id == release1.id &&
              rollback.state == "queued" &&
              *app.GetEnvironment(alice, environment.id).current_release_id == release2.id,
          "Rollback must pin the previous release and not switch early");
    claimed = app.ClaimJob(deploy_runner.access_token);
    Check(claimed && claimed->job.id == *rollback.job_id, "Rollback was not claimed");
    app.StartJobAttempt(deploy_runner.access_token, claimed->attempt.id,
                        claimed->attempt.fencing_token);
    app.FinishJobAttempt(deploy_runner.access_token, claimed->attempt.id,
                         claimed->attempt.fencing_token, "succeeded", 0, "", "", "{}");
    rollback = app.GetDeployment(alice, rollback.id);
    current_environment = app.GetEnvironment(alice, environment.id);
    Check(rollback.state == "succeeded" && *current_environment.current_release_id == release1.id &&
              *current_environment.previous_release_id == release2.id,
          "Successful rollback did not switch the environment");
    ExpectError(409, "VERSION_CONFLICT", [&] {
        app.RollbackDeployment(alice, rollback.id, rollback.version - 1);
    });

    // Lease expiry of a deploy job is unknown, not failed, and blocks the environment.
    auto unknown = app.CreateDeployment(alice, environment.id, release2.id);
    claimed = app.ClaimJob(deploy_runner.access_token);
    Check(claimed && claimed->job.id == *unknown.job_id, "Unknown-path deploy was not claimed");
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        hub::platform::Statement expire(database.Get(),
            "UPDATE job_attempts SET lease_expires_at=1 WHERE id=?");
        expire.Bind(1, claimed->attempt.id);
        expire.Step();
    }
    // Trigger the lease sweep through the ordinary claim path.
    app.ClaimJob(wrong_runner.access_token);
    unknown = app.GetDeployment(alice, unknown.id);
    current_environment = app.GetEnvironment(alice, environment.id);
    Check(unknown.state == "unknown" && unknown.error_code == "LEASE_EXPIRED" &&
              current_environment.state == "unknown",
          "Expired deploy lease must become unknown and block the environment");
    Check(app.GetJob(alice, *unknown.job_id).state == "unknown",
          "Expired deploy job must not be reported failed");
    ExpectError(409, "ENVIRONMENT_STATE_CONFLICT", [&] {
        app.CreateDeployment(alice, environment.id, release1.id);
    });
    ExpectError(409, "VERSION_CONFLICT", [&] {
        app.ReconcileDeployment(alice, unknown.id, unknown.version + 5, "failed", std::nullopt);
    });
    const auto reconciled = app.ReconcileDeployment(alice, unknown.id, unknown.version, "failed",
                                                    std::nullopt);
    current_environment = app.GetEnvironment(alice, environment.id);
    Check(reconciled.state == "failed" && reconciled.error_code == "RECONCILED_FAILED" &&
              current_environment.state == "active" &&
              *current_environment.current_release_id == release1.id,
          "Reconcile(failed) did not restore an active environment without switching");
    ExpectError(409, "DEPLOYMENT_STATE_CONFLICT", [&] {
        app.ReconcileDeployment(alice, unknown.id, reconciled.version, "succeeded", std::nullopt);
    });

    // Reconcile(succeeded) adopts the observed deployment and only then switches.
    auto observed = app.CreateDeployment(alice, environment.id, release2.id);
    claimed = app.ClaimJob(deploy_runner.access_token);
    Check(claimed && claimed->job.id == *observed.job_id, "Observed deploy was not claimed");
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        hub::platform::Statement expire(database.Get(),
            "UPDATE job_attempts SET lease_expires_at=1 WHERE id=?");
        expire.Bind(1, claimed->attempt.id);
        expire.Step();
    }
    app.ClaimJob(wrong_runner.access_token);
    observed = app.GetDeployment(alice, observed.id);
    Check(observed.state == "unknown", "Second lease expiry did not become unknown");
    ExpectError(409, "RELEASE_MISMATCH", [&] {
        app.ReconcileDeployment(alice, observed.id, observed.version, "succeeded", release1.id);
    });
    const auto adopted = app.ReconcileDeployment(alice, observed.id, observed.version, "succeeded",
                                                 observed.release_id);
    current_environment = app.GetEnvironment(alice, environment.id);
    Check(adopted.state == "succeeded" &&
              *current_environment.current_release_id == release2.id &&
              *current_environment.previous_release_id == release1.id &&
              current_environment.state == "active",
          "Reconcile(succeeded) did not adopt the release");

    // Active deployments block environment deletion.
    auto active = app.CreateDeployment(alice, environment.id, release1.id);
    ExpectError(409, "ENVIRONMENT_STATE_CONFLICT", [&] {
        app.DeleteEnvironment(alice, environment.id,
                              app.GetEnvironment(alice, environment.id).version);
    });
    const auto active_canceled = app.CancelDeployment(alice, active.id, active.version);
    Check(active_canceled.state == "canceled", "Pre-delete cancellation failed");
    app.DeleteEnvironment(alice, environment.id,
                          app.GetEnvironment(alice, environment.id).version);
    ExpectError(404, "NOT_FOUND", [&] { app.GetEnvironment(alice, environment.id); });
    Check(bob_project.id != project.id, "Cross-project isolation fixture is invalid");
}

} // namespace hub::tests
