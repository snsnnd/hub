#include "core_test_support.hpp"
#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include <array>
#include <cstdio>
#include <type_traits>

#include <fstream>
#include <iostream>

namespace hub::tests {

void TestGitHttpStreaming() {
    static_assert(std::is_same_v<decltype(hub::repository::GitHttpRequest::body), std::string_view>);
    std::string request_bytes("borrowed\0body", 13);
    hub::repository::GitHttpRequest request;
    request.body = request_bytes;
    const auto copied_request = request;
    Check(copied_request.body.data() == request_bytes.data(), "Git request copy did not borrow input");

    const auto spool = [](std::string_view bytes) {
        auto* raw = std::tmpfile();
        Check(raw != nullptr, "Could not create test spool");
        auto file = std::shared_ptr<std::FILE>(raw, std::fclose);
        Check(std::fwrite(bytes.data(), 1, bytes.size(), file.get()) == bytes.size(), "Could not write test spool");
        return file;
    };
    const auto parse = [&](std::string_view bytes) {
        return hub::repository::git_detail::ParseGitHttpResponse(spool(bytes), bytes.size());
    };
    ExpectError(503, "GIT_UNAVAILABLE", [&] {
        hub::repository::git_detail::ParseGitHttpResponse({}, 0);
    });
    const std::string body("PACK\0\r\n\xff", 8);
    for (const auto* newline : {"\r\n", "\n"}) {
        const std::string nl = newline;
        const auto headers = "Status: 403 Forbidden" + nl + "Content-Type: application/x-git-upload-pack-result" + nl +
            "Cache-Control: no-cache" + nl + "Content-Length: 9999" + nl + "Transfer-Encoding: chunked" + nl +
            "Connection: close" + nl + nl;
        auto response = parse(headers + body);
        Check(response.status == 403 && response.body_size == body.size(), "CGI status or length changed");
        Check(response.headers == std::vector<std::pair<std::string, std::string>>{
                  {"Content-Type", "application/x-git-upload-pack-result"}, {"Cache-Control", "no-cache"}},
              "CGI headers or framing filter changed");
        char buffer[3];
        std::string received;
        while (const auto size = response.read_body(buffer, sizeof(buffer))) received.append(buffer, size);
        Check(received == body, "File-backed binary body changed");
        response.read_body(nullptr, 0);
        response.read_body(nullptr, 0);
        Check(response.read_body(buffer, sizeof(buffer)) == 0, "Closed stream remained readable");
    }
    for (const auto& invalid : {std::string{}, std::string("Content-Type: text/plain\r\n"),
            std::string("Bad Header: x\r\n\r\n"), std::string("X: bad\rvalue\n\n"),
            std::string("Status: nope\n\n"), "X: " + std::string(65534, 'x') + "\r\n\r\n"}) {
        ExpectError(503, "GIT_UNAVAILABLE", [&] { parse(invalid); });
    }
    const auto boundary = "X: " + std::string(65533, 'x') + "\r\n\r\n";
    Check(parse(boundary).body_size == 0, "CGI header limit boundary rejected");
    Check(parse("Content-Type: text/plain\n\n").body_size == 0, "Empty CGI body rejected");
    Check(parse("Content-Type: text/plain\n\nPACK\r\n\r\n").body_size == 8,
          "Binary body delimiter was mistaken for the CGI header terminator");

    const std::string headers = "Content-Type: application/octet-stream\r\n\r\n";
    auto file = spool(headers);
    std::weak_ptr<std::FILE> lifetime = file;
    std::array<char, 8192> block{};
    for (std::size_t index = 0; index < block.size(); ++index) block[index] = static_cast<char>(index % 251);
    constexpr std::size_t blocks = 1024;
    for (std::size_t index = 0; index < blocks; ++index) {
        Check(std::fwrite(block.data(), 1, block.size(), file.get()) == block.size(), "Large spool write failed");
    }
    std::function<std::size_t(char*, std::size_t)> reader;
    {
        auto response = hub::repository::git_detail::ParseGitHttpResponse(
            std::move(file), headers.size() + blocks * block.size());
        Check(response.body_size == blocks * block.size(), "Large response size changed");
        reader = response.read_body;
        // Drogon copies the callback into its connection; releasing another copy must not close it.
        response.read_body(nullptr, 0);
    }
    Check(!lifetime.expired(), "Response destruction closed an active stream copy");
    std::array<char, 8192> received{};
    for (std::size_t index = 0; index < blocks; ++index) {
        Check(reader(received.data(), received.size()) == received.size() && received == block,
              "Large response was truncated or corrupted");
    }
    Check(reader(received.data(), received.size()) == 0, "Large stream did not end");
    reader(nullptr, 0);
    Check(lifetime.expired(), "Completed stream leaked its temporary file");
    {
        auto unsent_file = spool(headers);
        lifetime = unsent_file;
        auto unsent = hub::repository::git_detail::ParseGitHttpResponse(std::move(unsent_file), headers.size());
    }
    Check(lifetime.expired(), "Unsent response leaked its temporary file");
}

void TestRepositoryLifecycle() {
    TempDirectory temp;
    std::string alice_token;
    std::string repository_id;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
        alice_token = app.Login("alice", "test-alice-password").access_token;
        const auto bob_token = app.Login("bob", "test-bob-password").access_token;
        const auto project = app.CreateProject(alice_token, "repo-demo", "Repo demo", "");
        if (!app.Ready().git) {
            std::cout << "SKIP: git is unavailable for repository lifecycle tests\n";
            return;
        }
        const auto repository = app.CreateRepository(alice_token, project.id, "demo", "Demo", "", "main");
        repository_id = repository.id;
        Check(repository.state == "ready" && repository.version == 1 && repository.default_branch == "main",
              "Repository creation state is invalid");
        const auto bare = temp.path / "repositories" / (repository.id + ".git");
        Check(std::filesystem::is_directory(bare), "Bare repository was not published");
        Check(std::filesystem::is_regular_file(bare / "hooks" / "pre-receive"), "Pre-receive hook is missing");
        Check(std::filesystem::is_regular_file(bare / "hooks" / "post-receive"), "Post-receive hook is missing");
        Check(app.GetRepository(admin_token, repository.id).id == repository.id,
              "Administrator cannot read repository");
        Check(app.ListRepositories(alice_token, project.id, 50, std::nullopt).items.size() == 1,
              "Repository listing failed");
        ExpectError(404, "NOT_FOUND", [&] { app.GetRepository(bob_token, repository.id); });
        ExpectError(404, "NOT_FOUND", [&] {
            app.CreateRepository(bob_token, project.id, "other", "Other", "", "main");
        });
        ExpectError(409, "ALREADY_EXISTS", [&] {
            app.CreateRepository(alice_token, project.id, "demo", "Duplicate", "", "main");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateRepository(alice_token, project.id, "branch", "Branch", "", "bad..name");
        });
        app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
        Check(app.GetRepository(bob_token, repository.id).id == repository.id, "Viewer cannot read repository");
        ExpectError(404, "NOT_FOUND", [&] {
            app.CreateRepository(bob_token, project.id, "viewer", "Viewer", "", "main");
        });
        Check(app.ProjectCapabilities(bob_token, project.id) ==
                  std::vector<std::string>{"project.read", "repository.read"},
              "Viewer repository capabilities are invalid");
    }
    {
        hub::Application reopened(temp.path);
        Check(reopened.GetRepository(alice_token, repository_id).state == "ready",
              "Repository did not survive restart");
    }
    SqlConnection inspect(temp.path / "db" / "hub.db");
    Check(inspect.Count("SELECT COUNT(*) FROM repository_repositories WHERE state='ready'") == 1,
          "Repository state was not persisted");
    Check(inspect.Count("SELECT COUNT(*) FROM repository_repositories WHERE state='provisioning'") == 0,
          "Provisioning repository rows were left behind");
}

void TestRepositoryRefWrites() {
    TempDirectory temp;
    std::string alice_token;
    std::string bob_token;
    {
        hub::Application app(temp.path);
        const auto admin = app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
        alice_token = app.Login("alice", "test-alice-password").access_token;
        bob_token = app.Login("bob", "test-bob-password").access_token;
        const auto project = app.CreateProject(alice_token, "refs", "Refs", "");
        const auto repository = app.CreateRepository(alice_token, project.id, "refs", "Refs", "", "main");
        const auto bare = temp.path / "repositories" / (repository.id + ".git");
        const auto oid = SeedRevision(bare);

        Check(app.CreateRepositoryRef(alice_token, repository.id, "refs/heads/feature", oid).type == "branch",
              "Branch ref creation failed");
        Check(app.CreateRepositoryRef(alice_token, repository.id, "refs/tags/v1", oid).type == "tag",
              "Tag ref creation failed");
        ExpectError(409, "ALREADY_EXISTS", [&] {
            app.CreateRepositoryRef(alice_token, repository.id, "refs/heads/feature", oid);
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateRepositoryRef(alice_token, repository.id, "refs/remotes/origin/x", oid);
        });
        ExpectError(409, "REF_NOT_FOUND", [&] {
            app.CreateRepositoryRef(alice_token, repository.id, "refs/heads/missing", std::string(40, 'f'));
        });
        ExpectError(404, "NOT_FOUND", [&] {
            app.CreateRepositoryRef(bob_token, repository.id, "refs/heads/denied", oid);
        });

        app.CreateGrant(alice_token, project.id, "user", bob.id, "developer");
        ExpectError(404, "NOT_FOUND", [&] {
            app.CreateRepositoryRef(bob_token, repository.id, "refs/heads/developer-denied", oid);
        });

        WriteRef(bare, "refs/heads/main", oid);
        ExpectError(409, "DEFAULT_BRANCH_PROTECTED", [&] {
            app.DeleteRepositoryRef(alice_token, repository.id, "refs/heads/main", oid);
        });
        ExpectError(409, "REF_CONFLICT", [&] {
            app.DeleteRepositoryRef(alice_token, repository.id, "refs/heads/feature", std::string(40, 'a'));
        });
        app.DeleteRepositoryRef(alice_token, repository.id, "refs/heads/feature", oid);
        app.DeleteRepositoryRef(alice_token, repository.id, "refs/tags/v1", oid);
        ExpectError(409, "REF_NOT_FOUND", [&] {
            app.DeleteRepositoryRef(alice_token, repository.id, "refs/heads/feature", oid);
        });

        const auto refs = app.ListRepositoryRefs(alice_token, repository.id);
        Check(refs.size() == 1 && refs[0].name == "refs/heads/main",
              "Ref list did not reflect create/delete operations");
    }
    SqlConnection inspect(temp.path / "db" / "hub.db");
    Check(inspect.Count("SELECT COUNT(*) FROM git_operations WHERE state='confirmed'") == 4,
          "Ref writes were not confirmed in git_operations");
}

void TestRepositoryLifecycleManagement() {
    TempDirectory temp;
    std::string alice_token;
    std::string bob_token;
    std::string project_id;
    std::string repository_id;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
        const auto maintainer = app.CreateUser(admin_token, "maint", "test-maint-password");
        alice_token = app.Login("alice", "test-alice-password").access_token;
        bob_token = app.Login("bob", "test-bob-password").access_token;
        const auto maintainer_token = app.Login("maint", "test-maint-password").access_token;
        const auto project = app.CreateProject(alice_token, "lifecycle", "Lifecycle", "");
        project_id = project.id;
        if (!app.Ready().git) {
            std::cout << "SKIP: git is unavailable for lifecycle management tests\n";
            return;
        }
        const auto repository = app.CreateRepository(alice_token, project.id, "demo", "Demo", "", "main");
        repository_id = repository.id;
        const auto second = app.CreateRepository(alice_token, project.id, "second", "Second", "", "main");
        const auto bare = temp.path / "repositories" / (repository.id + ".git");

        const auto renamed = app.UpdateRepository(alice_token, repository.id, 1, "Renamed", "renamed",
                                                   "details", std::nullopt);
        Check(renamed.name == "Renamed" && renamed.slug == "renamed" && renamed.description == "details" &&
                  renamed.version == 2, "Repository rename did not advance the version");
        Check(app.GetRepository(alice_token, repository.id).slug == "renamed", "Renamed slug was not persisted");
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.UpdateRepository(alice_token, repository.id, 2, std::nullopt, std::nullopt,
                                 std::nullopt, std::nullopt);
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.UpdateRepository(alice_token, repository.id, 2, " ", std::nullopt, std::nullopt, std::nullopt);
        });
        ExpectError(409, "VERSION_CONFLICT", [&] {
            app.UpdateRepository(alice_token, repository.id, 1, "Stale", std::nullopt, std::nullopt,
                                 std::nullopt);
        });
        ExpectError(409, "ALREADY_EXISTS", [&] {
            app.UpdateRepository(alice_token, second.id, 1, std::nullopt, "renamed", std::nullopt,
                                 std::nullopt);
        });
        app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
        ExpectError(404, "NOT_FOUND", [&] {
            app.UpdateRepository(bob_token, repository.id, 2, "Denied", std::nullopt, std::nullopt,
                                 std::nullopt);
        });

        ExpectError(409, "REF_NOT_FOUND", [&] {
            app.UpdateRepository(alice_token, repository.id, 2, std::nullopt, std::nullopt,
                                 std::nullopt, "trunk");
        });
        const auto oid = SeedRevision(bare);
        WriteRef(bare, "refs/heads/trunk", oid);
        const auto branched = app.UpdateRepository(alice_token, repository.id, 2, std::nullopt, std::nullopt,
                                                   std::nullopt, "trunk");
        Check(branched.default_branch == "trunk" && branched.version == 3,
              "Default branch change did not advance the version");
        {
            std::ifstream head(bare / "HEAD");
            std::string line;
            std::getline(head, line);
            Check(line == "ref: refs/heads/trunk", "Bare repository HEAD was not updated");
        }

        app.CreateGrant(alice_token, project.id, "user", maintainer.id, "maintainer");
        ExpectError(404, "NOT_FOUND", [&] {
            app.ArchiveRepository(maintainer_token, repository.id, 3);
        });
        const auto archived = app.ArchiveRepository(alice_token, repository.id, 3);
        Check(archived.state == "archived" && archived.version == 4, "Archive did not advance the version");
        Check(app.GetRepository(bob_token, repository.id).state == "archived",
              "Archived repository must stay readable");
        ExpectError(409, "REPOSITORY_STATE_CONFLICT", [&] {
            app.ArchiveRepository(alice_token, repository.id, 4);
        });
        ExpectError(409, "REPOSITORY_ARCHIVED", [&] {
            app.UpdateRepository(alice_token, repository.id, 4, std::nullopt, std::nullopt,
                                 std::nullopt, "main");
        });
        const auto archived_rename = app.UpdateRepository(alice_token, repository.id, 4, "Archived name",
                                                          std::nullopt, std::nullopt, std::nullopt);
        Check(archived_rename.state == "archived" && archived_rename.version == 5,
              "Archived repository metadata must stay editable");
        const auto restored = app.RestoreRepository(alice_token, repository.id, 5);
        Check(restored.state == "ready" && restored.version == 6, "Restore did not advance the version");
        ExpectError(409, "REPOSITORY_STATE_CONFLICT", [&] {
            app.RestoreRepository(alice_token, repository.id, 6);
        });

        ExpectError(404, "NOT_FOUND", [&] { app.DeleteRepository(bob_token, repository.id, 6); });
        app.DeleteRepository(alice_token, repository.id, 6);
        ExpectError(404, "NOT_FOUND", [&] { app.GetRepository(alice_token, repository.id); });
        ExpectError(404, "NOT_FOUND", [&] { app.DeleteRepository(alice_token, repository.id, 7); });
        Check(!std::filesystem::exists(bare), "Deleted repository was left in the live directory");
        Check(std::filesystem::is_directory(temp.path / "trash" / (repository.id + ".git")),
              "Deleted repository was not moved into trash");
        for (const auto& item : app.ListRepositories(alice_token, project.id, 50, std::nullopt).items) {
            Check(item.id != repository.id, "Deleted repository is still listed");
        }
        ExpectError(409, "ALREADY_EXISTS", [&] {
            app.CreateRepository(alice_token, project.id, "renamed", "Reuse", "", "main");
        });
        Check(app.PurgeDeletedRepositories(hub::platform::NowMs() + 1) == 1,
              "Purge did not remove the deleted repository");
        Check(!std::filesystem::exists(temp.path / "trash" / (repository.id + ".git")),
              "Purge left the trash directory behind");
        const auto reused = app.CreateRepository(alice_token, project.id, "renamed", "Reuse", "", "main");
        Check(reused.state == "ready", "Slug was not reusable after purge");
    }
    SqlConnection inspect(temp.path / "db" / "hub.db");
    const std::string purged_row = "SELECT COUNT(*) FROM repository_repositories WHERE id='" + repository_id + "'";
    Check(inspect.Count(purged_row.c_str()) == 0, "Purge did not remove the repository row");
    Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type='RepositoryDeleted'") == 1,
          "RepositoryDeleted event was not appended");
    Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type='RepositoryArchived'") == 1,
          "RepositoryArchived event was not appended");
    Check(inspect.Count("SELECT COUNT(*) FROM outbox_events WHERE type='RepositoryRestored'") == 1,
          "RepositoryRestored event was not appended");
    Check(inspect.Count("SELECT MAX(version) FROM schema_migrations") == 18, "Database did not migrate to v18");
    const std::string retained_audit = "SELECT COUNT(*) FROM audit_events WHERE action='RepositoryDeleted' AND target='" + repository_id + "'";
    Check(inspect.Count(retained_audit.c_str()) == 1, "Physical repository purge erased its audit history");
}

}  // namespace hub::tests
