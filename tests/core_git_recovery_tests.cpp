#include "core_test_support.hpp"

#include <iostream>

namespace hub::tests {

void TestGitOperationRecovery() {
    TempDirectory temp;
    std::string alice_token;
    std::string alice_id;
    std::string repository_id;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        alice_id = alice.id;
        alice_token = app.Login("alice", "test-alice-password").access_token;
        const auto project = app.CreateProject(alice_token, "recovery", "Recovery", "");
        if (!app.Ready().git) {
            std::cout << "SKIP: git is unavailable for operation recovery tests\n";
            return;
        }
        repository_id = app.CreateRepository(alice_token, project.id, "recovery", "Recovery", "", "main").id;
    }
    const auto bare = temp.path / "repositories" / (repository_id + ".git");
    const auto oid = SeedRevision(bare);
    WriteRef(bare, "refs/heads/feature", oid);
    const std::string zeros(40, '0');
    const auto confirmed_id = hub::platform::NewId();
    const auto uncertain_id = hub::platform::NewId();
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        InsertPreparedOperation(database, confirmed_id, repository_id, alice_id,
                                "refs/heads/feature", zeros, oid, 1);
        InsertPreparedOperation(database, uncertain_id, repository_id, alice_id,
                                "refs/heads/ghost", std::string(40, 'a'), std::string(40, 'b'), 2);
    }
    {
        hub::Application app(temp.path);
        Check(app.GetRepository(alice_token, repository_id).state == "reconciling",
              "Mixed Git operations did not freeze repository writes");
    }
    SqlConnection inspect(temp.path / "db" / "hub.db");
    hub::platform::Statement states(inspect.Get(),
        "SELECT id,state FROM git_operations ORDER BY created_at");
    Check(states.Step() && states.Text(0) == confirmed_id && states.Text(1) == "confirmed",
          "Applied Git operation was not confirmed during recovery");
    Check(states.Step() && states.Text(0) == uncertain_id && states.Text(1) == "uncertain",
          "Unverifiable Git operation was not marked uncertain");
    Check(!states.Step(), "Unexpected Git operations were recorded");
    Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type='RepositoryRefsChanged'") == 1,
          "Recovered Git operation did not append a refs event");
    {
        hub::Application app(temp.path);
        Check(app.GetRepository(alice_token, repository_id).state == "reconciling",
              "Repository must stay frozen before an explicit unfreeze");
        const auto observed = app.ReconcileRepository(repository_id, false);
        Check(observed.state == "reconciling" && observed.operations.size() == 1 &&
                  observed.operations[0].state == "uncertain" &&
                  observed.operations[0].refs.size() == 1 && !observed.operations[0].refs[0].actual_oid,
              "Reconcile without accept-current must report the uncertain operation");
        const auto accepted = app.ReconcileRepository(repository_id, true);
        Check(accepted.state == "ready" && accepted.operations.size() == 1 &&
                  accepted.operations[0].state == "confirmed" && accepted.operations[0].accepted,
              "accept-current did not confirm the uncertain operation");
        Check(accepted.operations[0].refs[0].new_oid == zeros,
              "accept-current did not record the absent ref as a deletion");
        Check(app.GetRepository(alice_token, repository_id).state == "ready",
              "Repository stayed frozen after accept-current");
        const auto repeated = app.ReconcileRepository(repository_id, true);
        Check(repeated.operations.empty() && repeated.state == "ready",
              "Reconcile is not idempotent");
    }
    Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type='RepositoryRefsChanged'") == 2,
          "Accepted Git operation did not append a refs event");
}

void TestInterruptedPushRecovery() {
    TempDirectory temp;
    std::string alice_token;
    std::string alice_id;
    std::string repository_id;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        alice_id = alice.id;
        alice_token = app.Login("alice", "test-alice-password").access_token;
        const auto project = app.CreateProject(alice_token, "interrupted", "Interrupted", "");
        if (!app.Ready().git) {
            std::cout << "SKIP: git is unavailable for interrupted push tests\n";
            return;
        }
        repository_id =
            app.CreateRepository(alice_token, project.id, "interrupted", "Interrupted", "", "main").id;
    }
    const auto bare = temp.path / "repositories" / (repository_id + ".git");
    const auto oid = SeedRevision(bare);
    WriteRef(bare, "refs/heads/feature", oid);
    const std::string zeros(40, '0');
    const std::string missing(40, 'f');
    const auto applied_id = hub::platform::NewId();
    const auto untouched_id = hub::platform::NewId();
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        InsertPreparedOperation(database, applied_id, repository_id, alice_id, "refs/heads/feature",
                                zeros, oid, 1);
        InsertPreparedOperation(database, untouched_id, repository_id, alice_id, "refs/heads/feature",
                                oid, missing, 2);
    }
    {
        hub::Application app(temp.path);
        Check(app.GetRepository(alice_token, repository_id).state == "ready",
              "Interrupted pushes froze a repository that needs no manual decision");
    }
    SqlConnection inspect(temp.path / "db" / "hub.db");
    hub::platform::Statement states(inspect.Get(),
        "SELECT id,state FROM git_operations ORDER BY created_at");
    Check(states.Step() && states.Text(0) == applied_id && states.Text(1) == "confirmed",
          "A push whose refs landed was not confirmed after restart");
    Check(states.Step() && states.Text(0) == untouched_id && states.Text(1) == "rejected",
          "A push whose refs never landed was not rejected after restart");
    Check(!states.Step(), "Unexpected Git operations were recorded");
    Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type='RepositoryRefsChanged'") == 1,
          "Interrupted push recovery appended an unexpected refs event");
}

}  // namespace hub::tests
