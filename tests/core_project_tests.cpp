#include "core_test_support.hpp"

#include <atomic>
#include <thread>

namespace hub::tests {

void TestApplication() {
    TempDirectory temp;
    std::string admin_token;
    std::string alice_token;
    std::string bob_token;
    std::string project_id;
    {
        hub::Application app(temp.path);
        Check(!app.Ready().initialized, "Fresh database is already initialized");
        const auto admin = app.InitializeAdmin("admin", "test-admin-password");
        Check(admin.is_admin && app.Ready().initialized, "Admin initialization failed");
        ExpectError(409, "ALREADY_INITIALIZED", [&] { app.InitializeAdmin("second", "second-admin-password"); });
        ExpectError(409, "INSTANCE_IN_USE", [&] { hub::Application other(temp.path); });
        ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("admin", "wrong-password"); });
        ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("unknown", "wrong-password"); });
        admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
        Check(!alice.is_admin && !bob.is_admin, "New users gained administrator access");
        ExpectError(409, "ALREADY_EXISTS", [&] { app.CreateUser(admin_token, "alice", "test-alice-password"); });
        alice_token = app.Login("alice", "test-alice-password").access_token;
        bob_token = app.Login("bob", "test-bob-password").access_token;
        ExpectError(403, "PERMISSION_DENIED", [&] { app.CreateUser(alice_token, "other", "test-other-password"); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.CreateUser(admin_token, "short", "tiny"); });
        ExpectError(401, "UNAUTHENTICATED", [&] { app.CreateProject("missing", "demo", "Demo", ""); });
        const auto project = app.CreateProject(alice_token, "demo", "演示工程", "initial");
        project_id = project.id;
        Check(app.GetProject(alice_token, project.id).name == "演示工程", "Owner cannot read project");
        Check(app.GetProject(admin_token, project.id).id == project.id, "Administrator cannot read project");
        ExpectError(404, "NOT_FOUND", [&] { app.GetProject(bob_token, project.id); });
        ExpectError(404, "NOT_FOUND", [&] { app.UpdateProject(bob_token, project.id, 1, "Bad", std::nullopt); });
        ExpectError(409, "ALREADY_EXISTS", [&] { app.CreateProject(bob_token, "demo", "Duplicate", ""); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.CreateProject(alice_token, "../bad", "Invalid", ""); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.CreateProject(alice_token, "blank", " \t", ""); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.GetProject(alice_token, "bad-id"); });
        const auto updated = app.UpdateProject(alice_token, project.id, 1, "Updated", std::nullopt);
        Check(updated.version == 2 && updated.description == "initial", "Partial update failed");
        ExpectError(409, "VERSION_CONFLICT", [&] { app.UpdateProject(alice_token, project.id, 1, "Old", std::nullopt); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.UpdateProject(alice_token, project.id, 2, std::nullopt, std::nullopt); });
        const auto lifecycle_project = app.CreateProject(alice_token, "lifecycle-project", "Lifecycle", "");
        const auto lifecycle_repository = app.CreateRepository(
            alice_token, lifecycle_project.id, "cascade-repo", "Cascade repo", "", "main");
        app.DeleteProject(alice_token, lifecycle_project.id, 1);
        ExpectError(404, "NOT_FOUND", [&] { app.GetRepository(alice_token, lifecycle_repository.id); });
        ExpectError(404, "NOT_FOUND", [&] { app.GetProject(alice_token, lifecycle_project.id); });
        const auto restored_project = app.RestoreProject(alice_token, lifecycle_project.id, 2);
        Check(restored_project.state == "active" && restored_project.version == 3,
              "Project restore did not advance the version");
        Check(app.GetRepository(alice_token, lifecycle_repository.id).state == "ready",
              "Project restore did not recover its cascade-deleted repository");
        app.DeleteProject(alice_token, lifecycle_project.id, 3);
        app.PurgeProject(alice_token, lifecycle_project.id);
        ExpectError(404, "NOT_FOUND", [&] { app.RestoreProject(alice_token, lifecycle_project.id, 4); });
        Check(app.CreateProject(alice_token, "lifecycle-project", "Reused", "").slug == "lifecycle-project",
              "Purged project slug cannot be reused");
        std::atomic<int> successful{};
        std::atomic<int> conflicting{};
        std::atomic<int> unexpected{};
        auto write = [&] {
            try {
                app.UpdateProject(alice_token, project.id, 2, "Concurrent", std::nullopt);
                ++successful;
            } catch (const hub::ApiError& error) {
                if (error.code() == "VERSION_CONFLICT") ++conflicting;
                else ++unexpected;
            } catch (...) { ++unexpected; }
        };
        std::thread first(write);
        std::thread second(write);
        first.join();
        second.join();
        Check(successful == 1 && conflicting == 1 && unexpected == 0, "Concurrent CAS failed");
        app.CreateProject(alice_token, "demo-two", "Second", "");
        app.CreateProject(bob_token, "bob-demo", "Bob", "");
        const auto page1 = app.ListProjects(alice_token, 1, std::nullopt);
        Check(page1.items.size() == 1 && page1.next_cursor.has_value(), "First cursor page failed");
        const auto page2 = app.ListProjects(alice_token, 1, page1.next_cursor);
        Check(page2.items.size() == 1 && page2.next_cursor && page2.items[0].id != page1.items[0].id,
              "Cursor page duplicated or leaked projects");
        const auto page3 = app.ListProjects(alice_token, 1, page2.next_cursor);
        Check(page3.items.size() == 1 && !page3.next_cursor && page3.items[0].id != page2.items[0].id &&
                  page3.items[0].id != page1.items[0].id,
              "Cursor page did not consume the final project");
        Check(app.ListProjects(bob_token, 50, std::nullopt).items.size() == 1, "Bob can see Alice's projects");
        Check(app.ListProjects(admin_token, 50, std::nullopt).items.size() == 4, "Administrator project listing failed");
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.ListProjects(alice_token, 0, std::nullopt); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.ListProjects(alice_token, 20, "broken"); });
        SqlConnection inspect(temp.path / "db" / "hub.db");
        const auto project_events = inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type LIKE 'Project%'");
        Check(project_events >= 10, "Project lifecycle events were not recorded");
        inspect.Execute("CREATE TRIGGER fail_owner BEFORE INSERT ON iam_grants BEGIN SELECT RAISE(ABORT,'test'); END");
        ExpectError(503, "STORAGE_UNAVAILABLE", [&] { app.CreateProject(alice_token, "rollback", "Rollback", ""); });
        inspect.Execute("DROP TRIGGER fail_owner");
        Check(inspect.Count("SELECT COUNT(*) FROM project_projects WHERE slug='rollback'") == 0,
              "Owner grant failure left an orphan project");
        Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type LIKE 'Project%'") == project_events, "Failed create left an event");
        Check(inspect.Count("SELECT COUNT(*) FROM iam_users WHERE password_hash LIKE 'scrypt$%'") == 3,
              "Passwords are not scrypt encoded");
        Check(inspect.Count("SELECT COUNT(*) FROM iam_sessions WHERE length(token_hash)=64") == 3,
              "Sessions do not contain token digests");
        app.Logout(bob_token);
        ExpectError(401, "UNAUTHENTICATED", [&] { app.Authenticate(bob_token); });
        inspect.Execute("UPDATE iam_sessions SET expires_at=0 WHERE user_id=(SELECT id FROM iam_users WHERE username='admin')");
        ExpectError(401, "UNAUTHENTICATED", [&] { app.Authenticate(admin_token); });
    }
    {
        hub::Application reopened(temp.path);
        Check(reopened.Authenticate(alice_token).username == "alice", "Session did not persist across restart");
        Check(reopened.GetProject(alice_token, project_id).version == 3, "Project did not persist across restart");
    }
    {
        SqlConnection inspect(temp.path / "db" / "hub.db");
        inspect.Execute("INSERT INTO schema_migrations(version,applied_at) VALUES(999,0)");
    }
    ExpectError(503, "SCHEMA_VERSION_UNSUPPORTED", [&] { hub::Application newer(temp.path); });
}

}  // namespace hub::tests
