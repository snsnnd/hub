#include "core_test_support.hpp"

#include <atomic>
#include <thread>

namespace hub::tests {

void TestAccountManagement() {
    TempDirectory temp;
    hub::Application app(temp.path);
    const auto admin = app.InitializeAdmin("admin", "test-admin-password");
    const auto admin_token = app.Login("admin", "test-admin-password").access_token;
    const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
    const auto alice_token = app.Login("alice", "test-alice-password").access_token;

    ExpectError(409, "LAST_ADMIN", [&] {
        app.UpdateUser(admin_token, admin.id, admin.version, std::nullopt, false, std::nullopt);
    });
    ExpectError(409, "LAST_ADMIN", [&] { app.DeleteUser(admin_token, admin.id, admin.version); });
    Check(app.Authenticate(admin_token).is_admin, "Last-admin rollback revoked the administrator");
    ExpectError(403, "PERMISSION_DENIED", [&] { app.ListUsers(alice_token, 50, std::nullopt); });
    Check(app.ListUsers(admin_token, 50, std::nullopt).items.size() == 2, "User listing failed");

    auto changed = app.UpdateUser(admin_token, alice.id, 1, "alice-renamed", std::nullopt, std::nullopt);
    Check(changed.version == 2 && changed.username == "alice-renamed", "Username update failed");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Authenticate(alice_token); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("alice", "test-alice-password"); });
    auto session = app.Login("alice-renamed", "test-alice-password").access_token;

    changed = app.ResetPassword(admin_token, alice.id, 2, "replacement-password");
    Check(changed.version == 3, "Password reset did not advance user version");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Authenticate(session); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("alice-renamed", "test-alice-password"); });
    session = app.Login("alice-renamed", "replacement-password").access_token;
    for (int attempt = 0; attempt < 5; ++attempt) {
        ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("rate-limited", "wrong-password"); });
    }
    ExpectError(429, "AUTH_RATE_LIMITED", [&] { app.Login("rate-limited", "wrong-password"); });
    app.ChangePassword(session, "replacement-password", "self-changed-password");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Authenticate(session); });
    Check(app.GetUser(admin_token, alice.id).version == 4, "Self password change did not advance version");

    session = app.Login("alice-renamed", "self-changed-password").access_token;
    changed = app.RevokeSessions(admin_token, alice.id, 4);
    Check(changed.version == 5, "Session revocation did not advance version");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Authenticate(session); });
    changed = app.UpdateUser(admin_token, alice.id, 5, std::nullopt, std::nullopt, false);
    Check(!changed.active && changed.version == 6, "User deactivation failed");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("alice-renamed", "self-changed-password"); });
    changed = app.UpdateUser(admin_token, alice.id, 6, std::nullopt, std::nullopt, true);
    Check(changed.active && changed.version == 7, "User reactivation failed");
    Check(!app.Login("alice-renamed", "self-changed-password").access_token.empty(), "Reactivated user cannot log in");

    app.DeleteUser(admin_token, alice.id, 7);
    const auto deleted = app.GetUser(admin_token, alice.id);
    Check(deleted.deleted && !deleted.active && deleted.version == 8, "Soft-deleted user was not retained");
    ExpectError(401, "UNAUTHENTICATED", [&] { app.Login("alice-renamed", "self-changed-password"); });
    ExpectError(404, "NOT_FOUND", [&] { app.DeleteUser(admin_token, alice.id, 8); });
    ExpectError(404, "NOT_FOUND", [&] { app.ResetPassword(admin_token, alice.id, 8, "another-password"); });
}

void TestTeamsAndRoles() {
    TempDirectory temp;
    hub::Application app(temp.path);
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin_token = app.Login("admin", "test-admin-password").access_token;
    const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
    const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
    const auto charlie = app.CreateUser(admin_token, "charlie", "test-charlie-password");
    const auto alice_token = app.Login("alice", "test-alice-password").access_token;
    const auto bob_token = app.Login("bob", "test-bob-password").access_token;
    const auto charlie_token = app.Login("charlie", "test-charlie-password").access_token;
    const auto project = app.CreateProject(alice_token, "role-demo", "Role demo", "");

    auto team = app.CreateTeam(admin_token, "developers", "Project developers");
    team = app.SetTeamMember(admin_token, team.id, bob.id, team.version, true);
    team = app.SetTeamMember(admin_token, team.id, charlie.id, team.version, true);
    Check(app.ListTeamMembers(admin_token, team.id, 50, std::nullopt).items.size() == 2,
          "Team membership listing failed");
    const auto developer = app.CreateGrant(alice_token, project.id, "team", team.id, "developer");
    Check(app.GetProject(bob_token, project.id).id == project.id, "Team Developer cannot read project");
    Check(app.GetProject(charlie_token, project.id).id == project.id, "Second team member cannot read project");
    Check(app.ProjectCapabilities(bob_token, project.id) ==
              std::vector<std::string>{"project.read", "repository.read", "repository.write"},
          "Developer advertised capabilities that are not implemented");
    ExpectError(404, "NOT_FOUND", [&] {
        app.UpdateProject(bob_token, project.id, 1, "Forbidden", std::nullopt);
    });
    ExpectError(404, "NOT_FOUND", [&] { app.ListGrants(bob_token, project.id, 50, std::nullopt); });

    const auto viewer = app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
    team = app.SetTeamMember(admin_token, team.id, bob.id, team.version, false);
    Check(app.GetProject(bob_token, project.id).id == project.id,
          "Direct Viewer was lost with team membership removal");
    app.DeleteGrant(alice_token, viewer.id, viewer.version);
    ExpectError(404, "NOT_FOUND", [&] { app.GetProject(bob_token, project.id); });

    app.DeleteGrant(alice_token, developer.id, developer.version);
    const auto bob_owner = app.CreateGrant(alice_token, project.id, "user", bob.id, "owner");
    const auto owners = app.ListGrants(admin_token, project.id, 50, std::nullopt).items;
    std::string alice_owner_id;
    for (const auto& grant : owners) {
        if (grant.role == "owner" && grant.subject_type == "user" && grant.subject_id == alice.id) {
            alice_owner_id = grant.id;
        }
    }
    Check(!alice_owner_id.empty(), "Initial Owner grant is missing");
    std::atomic<int> removed{};
    std::atomic<int> last_owner{};
    auto remove_owner = [&](const std::string& id) {
        try {
            app.DeleteGrant(admin_token, id, 1);
            ++removed;
        } catch (const hub::ApiError& error) {
            if (error.code() == "LAST_OWNER") ++last_owner;
        }
    };
    std::thread first(remove_owner, alice_owner_id);
    std::thread second(remove_owner, bob_owner.id);
    first.join();
    second.join();
    Check(removed == 1 && last_owner == 1, "Concurrent Owner removal did not preserve one Owner");

    const auto remaining = app.ListGrants(admin_token, project.id, 50, std::nullopt).items;
    std::string remaining_owner_id;
    std::string remaining_owner_user;
    for (const auto& grant : remaining) {
        if (grant.role == "owner") {
            remaining_owner_id = grant.id;
            remaining_owner_user = grant.subject_id;
        }
    }
    Check(!remaining_owner_id.empty(), "Project lost every Owner");
    ExpectError(409, "LAST_OWNER", [&] {
        app.UpdateUser(admin_token, remaining_owner_user, 1, std::nullopt, std::nullopt, false);
    });

    const auto team_owner = app.CreateGrant(admin_token, project.id, "team", team.id, "owner");
    app.DeleteGrant(admin_token, remaining_owner_id, 1);
    ExpectError(409, "LAST_OWNER", [&] {
        app.SetTeamMember(admin_token, team.id, charlie.id, team.version, false);
    });
    Check(app.GetTeam(admin_token, team.id).version == team.version,
          "Rejected last-Owner membership change was not rolled back");
    ExpectError(409, "LAST_OWNER", [&] { app.DeleteGrant(admin_token, team_owner.id, 1); });
    ExpectError(409, "LAST_OWNER", [&] { app.DeleteTeam(admin_token, team.id, team.version); });
    ExpectError(409, "LAST_OWNER", [&] { app.DeleteUser(admin_token, charlie.id, 1); });
}

}  // namespace hub::tests
