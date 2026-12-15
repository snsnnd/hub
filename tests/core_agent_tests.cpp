#include "core_test_support.hpp"

#include <algorithm>

namespace hub::tests {

namespace {

std::int64_t InDays(int days) {
    return hub::platform::NowMs() + static_cast<std::int64_t>(days) * 24 * 60 * 60 * 1000;
}

bool Has(const std::vector<std::string>& values, const std::string& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

} // namespace

void TestAgentTokens() {
    TempDirectory temp;
    hub::Application app(temp.path);
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin_token = app.Login("admin", "test-admin-password").access_token;
    const auto project = app.CreateProject(admin_token, "agent-demo", "Agent demo", "");
    const auto other = app.CreateProject(admin_token, "agent-other", "Other", "");
    const auto repository = app.CreateRepository(admin_token, project.id, "agent-repo", "Agent repo", "", "main");
    const auto sibling = app.CreateRepository(admin_token, project.id, "agent-sibling", "Agent sibling", "", "main");
    const auto hidden = app.CreateRepository(admin_token, other.id, "hidden-repo", "Hidden", "", "main");

    const auto account = app.CreateServiceAccount(admin_token, "docs-agent", "Read-only agent");
    Check(app.ListServiceAccounts(admin_token, 50, std::nullopt).items.size() == 1,
          "Service account listing failed");
    app.CreateGrant(admin_token, project.id, "service_account", account.id, "viewer");

    const auto created = app.CreateAgentToken(admin_token, account.id, "read-project",
                                              {"project.read", "repository.read"}, {project.id}, {},
                                              InDays(7));
    Check(created.access_token.rfind("hub_agent_", 0) == 0 && created.access_token.size() == 74,
          "Agent token format is invalid");
    Check(created.token.scopes.size() == 2 && created.token.project_ids.size() == 1,
          "Agent token metadata is incomplete");

    // The secret only exists in the create response; the database stores a digest.
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        hub::platform::Statement query(database.Get(),
            "SELECT token_hash,length(token_hash) FROM iam_agent_tokens WHERE id=?");
        query.Bind(1, created.token.id);
        Check(query.Step(), "Agent token row is missing");
        Check(query.Text(0) != created.access_token && query.Int64(1) == 64,
              "Agent token secret was stored or digest is not SHA-256 hex");
    }

    ExpectError(403, "PERMISSION_DENIED", [&] { app.Authenticate(created.access_token); });
    Check(app.GetProject(created.access_token, project.id).id == project.id,
          "Agent token cannot read its project");
    Check(app.GetRepository(created.access_token, repository.id).id == repository.id,
          "Agent token cannot read its repository");
    const auto projects = app.ListProjects(created.access_token, 50, std::nullopt);
    Check(projects.items.size() == 1 && projects.items.front().id == project.id,
          "Agent project listing leaked or lost resources");
    Check(app.ListRepositories(created.access_token, project.id, 50, std::nullopt).items.size() == 2,
          "Agent repository listing failed");
    ExpectError(404, "NOT_FOUND", [&] { app.GetProject(created.access_token, other.id); });
    ExpectError(404, "NOT_FOUND", [&] { app.GetRepository(created.access_token, hidden.id); });

    // Scope cannot be widened by the request: writes remain human-only.
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.CreateProject(created.access_token, "agent-project", "Agent project", "");
    });
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.UpdateProject(created.access_token, project.id, project.version, "renamed", std::nullopt);
    });

    // Repository-only restriction never exposes parent project metadata.
    const auto repo_token = app.CreateAgentToken(admin_token, account.id, "read-repo",
                                                 {"repository.read"}, {}, {repository.id}, InDays(7));
    ExpectError(404, "NOT_FOUND", [&] { app.GetProject(repo_token.access_token, project.id); });
    Check(app.ListProjects(repo_token.access_token, 50, std::nullopt).items.empty(),
          "Repository-only token listed projects");
    Check(app.GetRepository(repo_token.access_token, repository.id).id == repository.id,
          "Repository-only token cannot read its repository");
    const auto filtered = app.ListRepositories(repo_token.access_token, project.id, 50, std::nullopt);
    Check(filtered.items.size() == 1 && filtered.items.front().id == repository.id,
          "Repository-only listing was not filtered");
    ExpectError(404, "NOT_FOUND", [&] { app.GetRepository(repo_token.access_token, hidden.id); });

    // A service account without a grant cannot receive a token for that project.
    const auto ungranted = app.CreateServiceAccount(admin_token, "no-grant", "");
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateAgentToken(admin_token, ungranted.id, "invalid", {"repository.read"}, {},
                             {repository.id}, InDays(7));
    });

    // Write-capable service accounts use explicit repository resources and Agent branches only.
    app.CreateGrant(admin_token, project.id, "service_account", account.id, "maintainer");
    const auto writer = app.CreateAgentToken(admin_token, account.id, "write-repo",
                                             {"repository.read", "repository.write", "repository.refs.manage"}, {},
                                             {repository.id}, InDays(7));
    CommitCommand seed;
    seed.branch = "refs/heads/main";
    seed.message = "seed";
    seed.changes = {{"upsert", "seed.txt", "", "seed"}};
    const auto seed_receipt = app.CommitRepositoryChanges(admin_token, repository.id, seed);
    ExpectError(404, "NOT_FOUND", [&] {
        app.CreateRepositoryRef(writer.access_token, sibling.id, "refs/heads/agent/leak", seed_receipt.commit_oid);
    });
    const auto initial = app.CreateRepositoryRef(writer.access_token, repository.id,
                                                  "refs/heads/agent/topic", seed_receipt.commit_oid);
    Check(initial.oid == seed_receipt.commit_oid, "Agent ref creation failed");
    CommitCommand change;
    change.branch = "refs/heads/agent/topic";
    change.expected_head_oid = seed_receipt.commit_oid;
    change.message = "agent change";
    change.changes = {{"upsert", "agent.txt", "", "agent"}};
    const auto receipt = app.CommitRepositoryChanges(writer.access_token, repository.id, change);
    Check(app.GetRepositoryCommit(writer.access_token, repository.id, receipt.commit_oid).commit.oid == receipt.commit_oid,
          "Agent commit was not readable");
    ExpectError(403, "AGENT_BRANCH_PROTECTED", [&] {
        auto invalid = change;
        invalid.branch = "refs/heads/main";
        app.CommitRepositoryChanges(writer.access_token, repository.id, invalid);
    });
    const auto secondary = app.CreateRepositoryRef(writer.access_token, repository.id,
                                                    "refs/heads/agent/secondary", receipt.commit_oid);
    Check(secondary.oid == receipt.commit_oid, "Agent ref creation failed");
    app.DeleteRepositoryRef(writer.access_token, repository.id, secondary.name, secondary.oid);
    ExpectError(403, "AGENT_REF_PROTECTED", [&] {
        app.CreateRepositoryRef(writer.access_token, repository.id, "refs/tags/release", receipt.commit_oid);
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateAgentToken(admin_token, account.id, "project-write", {"repository.write"},
                             {project.id}, {}, InDays(7));
    });

    // Revocation and expiry invalidate the credential immediately.
    app.RevokeAgentToken(admin_token, account.id, created.token.id);
    ExpectError(401, "UNAUTHENTICATED", [&] { app.GetProject(created.access_token, project.id); });
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        hub::platform::Statement update(database.Get(),
            "UPDATE iam_agent_tokens SET expires_at=1 WHERE id=?");
        update.Bind(1, repo_token.token.id);
        update.Step();
    }
    ExpectError(401, "UNAUTHENTICATED", [&] { app.GetRepository(repo_token.access_token, repository.id); });

    // Deleting input validation: unknown scopes and empty resources are rejected.
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateAgentToken(admin_token, account.id, "bad", {"repository.write"}, {project.id}, {},
                             InDays(7));
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.CreateAgentToken(admin_token, account.id, "bad", {"repository.read"}, {}, {}, InDays(7));
    });
}

void TestServiceAccountLifecycle() {
    TempDirectory temp;
    auto owned = std::make_unique<hub::Application>(temp.path);
    auto& app = *owned;
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin = app.Login("admin", "test-admin-password").access_token;
    app.CreateUser(admin,"ordinary","test-user-password");
    const auto human = app.Login("ordinary","test-user-password").access_token;
    const auto project = app.CreateProject(admin,"lifecycle","Lifecycle","");
    auto account = app.CreateServiceAccount(admin,"lifecycle-agent","original");
    const auto other = app.CreateServiceAccount(admin,"other-agent","");
    app.CreateGrant(admin,project.id,"service_account",account.id,"viewer");
    const auto issue = [&] {
        return app.CreateAgentToken(admin,account.id,"reader",{"project.read"},{project.id},{},InDays(1));
    };
    const auto first = issue();
    const auto runner = app.CreateJobRunner(admin,"management-test");
    for (const auto& forbidden : {human,first.access_token,runner.access_token}) {
        ExpectError(403,"PERMISSION_DENIED",[&] { app.GetServiceAccount(forbidden,account.id); });
        ExpectError(403,"PERMISSION_DENIED",[&] {
            app.UpdateServiceAccount(forbidden,account.id,1,"forbidden",std::nullopt,std::nullopt);
        });
        ExpectError(403,"PERMISSION_DENIED",[&] { app.RevokeAllAgentTokens(forbidden,account.id,1); });
        ExpectError(403,"PERMISSION_DENIED",[&] { app.RotateAgentToken(forbidden,account.id,first.token.id,1); });
    }
    ExpectError(400,"INVALID_ARGUMENT",[&] {
        app.UpdateServiceAccount(admin,account.id,1,std::nullopt,std::nullopt,std::nullopt);
    });
    account = app.UpdateServiceAccount(admin,account.id,1,"renamed","updated",std::nullopt);
    Check(account.version == 2 && account.name == "renamed" && account.description == "updated" && account.active,
          "Service account PATCH did not persist metadata and version");
    ExpectError(409,"VERSION_CONFLICT",[&] {
        app.UpdateServiceAccount(admin,account.id,1,"stale",std::nullopt,false);
    });
    const auto rotated = app.RotateAgentToken(admin,account.id,first.token.id,2);
    Check(rotated.token.id != first.token.id && rotated.access_token != first.access_token &&
              rotated.account_version == 3 && rotated.token.expires_at == first.token.expires_at &&
              rotated.token.scopes == first.token.scopes && rotated.token.project_ids == first.token.project_ids &&
              rotated.token.repository_ids == first.token.repository_ids && rotated.token.name == first.token.name,
          "Agent rotation widened scope, extended lifetime or reused credentials");
    ExpectError(401,"UNAUTHENTICATED",[&] { app.GetProject(first.access_token,project.id); });
    Check(app.GetProject(rotated.access_token,project.id).id == project.id,"Rotated Agent token is unusable");
    ExpectError(409,"VERSION_CONFLICT",[&] { app.RotateAgentToken(admin,account.id,first.token.id,2); });
    ExpectError(409,"TOKEN_NOT_ROTATABLE",[&] { app.RotateAgentToken(admin,account.id,first.token.id,3); });
    ExpectError(404,"NOT_FOUND",[&] { app.RotateAgentToken(admin,other.id,rotated.token.id,1); });
    Check(app.GetServiceAccount(admin,account.id).version == 3 &&
              app.ListAgentTokens(admin,account.id,50,std::nullopt).items.size() == 2,
          "Failed rotation changed account or created a token");
    const auto second = issue();
    account = app.UpdateServiceAccount(admin,account.id,3,std::nullopt,std::nullopt,false);
    for (const auto& secret : {rotated.access_token,second.access_token})
        ExpectError(401,"UNAUTHENTICATED",[&] { app.GetProject(secret,project.id); });
    ExpectError(404,"NOT_FOUND",[&] { issue(); });
    account = app.UpdateServiceAccount(admin,account.id,4,std::nullopt,std::nullopt,true);
    ExpectError(401,"UNAUTHENTICATED",[&] { app.GetProject(rotated.access_token,project.id); });
    const auto third = issue();
    const auto fourth = issue();
    account = app.RevokeAllAgentTokens(admin,account.id,5);
    Check(account.version == 6 && account.active,"Revoke-all unexpectedly disabled account");
    ExpectError(401,"UNAUTHENTICATED",[&] { app.GetProject(third.access_token,project.id); });
    ExpectError(401,"UNAUTHENTICATED",[&] { app.GetProject(fourth.access_token,project.id); });
    for (const auto& item : app.ListAgentTokens(admin,account.id,50,std::nullopt).items)
        Check(item.revoked_at > 0,"Revoke-all left an unrevoked token");
    const auto expired = issue();
    {
        SqlConnection db(temp.path / "db" / "hub.db");
        hub::platform::Statement expire(db.Get(),"UPDATE iam_agent_tokens SET expires_at=1 WHERE id=?");
        expire.Bind(1,expired.token.id); expire.Step();
    }
    ExpectError(409,"TOKEN_NOT_ROTATABLE",[&] { app.RotateAgentToken(admin,account.id,expired.token.id,6); });
    // Credentials remain hashed and audit records never carry returned secrets.
    SqlConnection db(temp.path / "db" / "hub.db");
    Check(db.Count("SELECT COUNT(*) FROM iam_agent_tokens WHERE length(token_hash)!=64 OR token_hash LIKE 'hub_agent_%'") == 0,
          "A lifecycle operation persisted a plaintext Agent token");
    AuditQuery query;
    query.action = "AgentTokenRotated";
    Check(app.ListAudit(admin,query).items.size() == 1,"Agent rotation audit missing or duplicate");
    owned.reset();
    hub::Application reopened(temp.path);
    Check(reopened.GetServiceAccount(admin,account.id).version == 6,
          "Service account metadata/version did not survive restart");
    ExpectError(401,"UNAUTHENTICATED",[&] { reopened.GetProject(rotated.access_token,project.id); });
}

} // namespace hub::tests
