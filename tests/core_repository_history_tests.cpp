#include "core_test_support.hpp"

#include <iostream>

namespace hub::tests {

void TestRepositoryReadOnlyHistory() {
    TempDirectory temp;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
        const auto alice_token = app.Login("alice", "test-alice-password").access_token;
        const auto bob_token = app.Login("bob", "test-bob-password").access_token;
        if (!app.Ready().git) {
            std::cout << "SKIP: git is unavailable for read-only history tests\n";
            return;
        }
        const auto project = app.CreateProject(alice_token, "history", "History", "");
        const auto repository = app.CreateRepository(alice_token, project.id, "demo", "Demo", "", "main");
        const auto bare = temp.path / "repositories" / (repository.id + ".git");

        Check(app.ListRepositoryRefs(alice_token, repository.id).empty(),
              "An empty repository must have no refs");
        const auto empty_page = app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 30, 0);
        Check(empty_page.items.empty() && !empty_page.next_offset,
              "An empty repository must have no commits");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetRepositoryTree(alice_token, repository.id, std::nullopt, "");
        });

        const auto blob_a = WriteBlob(bare, "one\n");
        const auto blob_b = WriteBlob(bare, "x\n");
        const auto tree1 = WriteTree(bare, {{"a.txt", "100644 blob " + blob_a},
                                            {"b.txt", "100644 blob " + blob_b}});
        const auto commit1 = WriteCommit(bare, tree1, "", "initial", "2026-01-01T00:00:00+0000");
        const auto blob_a2 = WriteBlob(bare, "two\n");
        const auto blob_c = WriteBlob(bare, "z\n");
        const auto dir_tree = WriteTree(bare, {{"c.txt", "100644 blob " + blob_c}});
        const auto tree2 = WriteTree(bare, {{"a.txt", "100644 blob " + blob_a2},
                                            {"b.txt", "100644 blob " + blob_b},
                                            {"dir", "040000 tree " + dir_tree}});
        const auto commit2 = WriteCommit(bare, tree2, commit1, "second", "2026-01-02T00:00:00+0000");
        const auto tree3 = WriteTree(bare, {{"b.txt", "100644 blob " + blob_b},
                                            {"dir", "040000 tree " + dir_tree},
                                            {"renamed.txt", "100644 blob " + blob_a2}});
        const auto commit3 = WriteCommit(bare, tree3, commit2, "rename", "2026-01-03T00:00:00+0000");
        WriteRef(bare, "refs/heads/main", commit3);
        WriteRef(bare, "refs/tags/v1", commit1);

        const auto refs = app.ListRepositoryRefs(alice_token, repository.id);
        Check(refs.size() == 2, "Repository refs are incomplete");
        bool branch_seen{};
        bool tag_seen{};
        for (const auto& ref : refs) {
            if (ref.name == "refs/heads/main" && ref.type == "branch" && ref.oid == commit3) branch_seen = true;
            if (ref.name == "refs/tags/v1" && ref.type == "tag" && ref.oid == commit1) tag_seen = true;
        }
        Check(branch_seen && tag_seen, "Repository refs are invalid");

        const auto page = app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 30, 0);
        Check(page.items.size() == 3 && !page.next_offset, "Commit page is invalid");
        Check(page.items.front().oid == commit3 && page.items.back().oid == commit1,
              "Commits are not ordered newest first");
        Check(page.items.front().subject == "rename", "Commit subject is invalid");
        const auto first_page = app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 1, 0);
        Check(first_page.items.size() == 1 && first_page.next_offset && *first_page.next_offset == 1,
              "Commit pagination is invalid");
        const auto second_page = app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 1, 1);
        Check(second_page.items.size() == 1 && second_page.items.front().oid == commit2,
              "Commit offset is invalid");
        const auto tail_page = app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 30, 2);
        Check(tail_page.items.size() == 1 && !tail_page.next_offset, "Commit tail page is invalid");
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 101, 0);
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 30, -1);
        });
        ExpectError(409, "REF_NOT_FOUND", [&] {
            app.ListRepositoryCommits(alice_token, repository.id, "refs/heads/missing", 30, 0);
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.ListRepositoryCommits(alice_token, repository.id, "refs/heads/../x", 30, 0);
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.ListRepositoryCommits(alice_token, repository.id, "main", 30, 0);
        });

        const auto detail = app.GetRepositoryCommit(alice_token, repository.id, commit3);
        Check(detail.commit.oid == commit3 && detail.commit.parents.size() == 1 &&
                  detail.commit.parents.front() == commit2, "Commit detail parents are invalid");
        Check(detail.message == "rename\n", "Commit message is invalid: " + detail.message);
        Check(detail.stats.files_changed == 1 && detail.files.size() == 1,
              "Commit change stats are invalid");
        Check(detail.files.front().status == "renamed" && detail.files.front().old_path &&
                  *detail.files.front().old_path == "a.txt" &&
                  detail.files.front().path == "renamed.txt",
              "Rename detection failed");
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.GetRepositoryCommit(alice_token, repository.id, "not-an-oid");
        });
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetRepositoryCommit(alice_token, repository.id, std::string(40, '0'));
        });

        const auto root = app.GetRepositoryTree(alice_token, repository.id, std::nullopt, "");
        Check(root.oid.size() == 40 && root.items.size() == 3 && !root.truncated, "Root tree is invalid");
        bool file_seen{};
        bool dir_seen{};
        for (const auto& entry : root.items) {
            if (entry.name == "b.txt" && entry.type == "blob" && entry.size && *entry.size == 2 &&
                entry.path == "b.txt") {
                file_seen = true;
            }
            if (entry.name == "dir" && entry.type == "tree" && !entry.size && entry.path == "dir") {
                dir_seen = true;
            }
        }
        Check(file_seen && dir_seen, "Root tree entries are invalid");
        const auto nested = app.GetRepositoryTree(alice_token, repository.id, std::nullopt, "dir");
        Check(nested.items.size() == 1 && nested.items.front().name == "c.txt" &&
                  nested.items.front().path == "dir/c.txt", "Nested tree is invalid");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetRepositoryTree(alice_token, repository.id, std::nullopt, "b.txt");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.GetRepositoryTree(alice_token, repository.id, std::nullopt, "../x");
        });
        ExpectError(409, "REF_NOT_FOUND", [&] {
            app.GetRepositoryTree(alice_token, repository.id, "refs/heads/missing", "");
        });

        const auto blob = app.GetRepositoryBlob(alice_token, repository.id, blob_b);
        Check(blob.size == 2 && blob.content_base64 == "eAo=", "Blob content is invalid");
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.GetRepositoryBlob(alice_token, repository.id, tree3);
        });
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetRepositoryBlob(alice_token, repository.id, std::string(40, '1'));
        });

        const auto diff = app.GetRepositoryDiff(alice_token, repository.id, commit1, commit3);
        Check(!diff.files.empty() && !diff.patch.empty(), "Diff is empty");
        Check(diff.base_oid == commit1 && diff.head_oid == commit3, "Diff sides are invalid");
        const auto identical = app.GetRepositoryDiff(alice_token, repository.id, commit3, "refs/heads/main");
        Check(identical.files.empty() && identical.patch.empty() && identical.stats.files_changed == 0,
              "Identical diff must be empty");
        ExpectError(409, "REF_NOT_FOUND", [&] {
            app.GetRepositoryDiff(alice_token, repository.id, "refs/heads/missing", commit3);
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.GetRepositoryDiff(alice_token, repository.id, "", commit3);
        });

        ExpectError(404, "NOT_FOUND", [&] { app.ListRepositoryRefs(bob_token, repository.id); });
        app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
        Check(app.ListRepositoryRefs(bob_token, repository.id).size() == 2,
              "A Viewer cannot list repository refs");

        app.ArchiveRepository(alice_token, repository.id, 1);
        Check(app.ListRepositoryRefs(alice_token, repository.id).size() == 2,
              "Archived repositories must stay readable");
        Check(app.GetRepositoryTree(alice_token, repository.id, std::nullopt, "").items.size() == 3,
              "Archived trees must stay readable");
        app.DeleteRepository(alice_token, repository.id, 2);
        ExpectError(404, "NOT_FOUND", [&] { app.ListRepositoryRefs(alice_token, repository.id); });
        ExpectError(404, "NOT_FOUND", [&] {
            app.ListRepositoryCommits(alice_token, repository.id, std::nullopt, 30, 0);
        });
    }
}

}  // namespace hub::tests
