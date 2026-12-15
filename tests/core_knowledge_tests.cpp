#include "core_test_support.hpp"

#include <iostream>

namespace hub::tests {

void TestKnowledgeReindex() {
    TempDirectory temp;
    hub::Application app(temp.path);
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin_token = app.Login("admin", "test-admin-password").access_token;
    app.CreateUser(admin_token, "alice", "test-alice-password");
    const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
    const auto alice_token = app.Login("alice", "test-alice-password").access_token;
    const auto bob_token = app.Login("bob", "test-bob-password").access_token;
    if (!app.Ready().git) {
        std::cout << "SKIP: git is unavailable for knowledge reindex tests\n";
        return;
    }
    const auto project = app.CreateProject(alice_token, "knowledge-reindex", "Reindex", "");
    auto repository = app.CreateRepository(alice_token, project.id, "kb", "KB", "", "main");

    hub::CommitCommand main_commit;
    main_commit.branch = "refs/heads/main";
    main_commit.message = "main knowledge";
    main_commit.changes = {
        {"upsert", ".hub/knowledge/main.md", "", "# Main\n\nmain-branch-token\n"}};
    const auto main = app.CommitKnowledgeChanges(alice_token, repository.id, main_commit);

    const auto docs_ref = app.CreateRepositoryRef(alice_token, repository.id, "refs/heads/docs", main.commit_oid);
    Check(docs_ref.name == "refs/heads/docs", "Docs branch creation failed");
    hub::CommitCommand docs_commit;
    docs_commit.branch = "refs/heads/docs";
    docs_commit.expected_head_oid = main.commit_oid;
    docs_commit.message = "docs knowledge";
    docs_commit.changes = {
        {"upsert", ".hub/knowledge/docs.md", "", "# Docs\n\ndocs-branch-token\n"},
        {"delete", ".hub/knowledge/main.md", "", ""}};
    const auto docs = app.CommitRepositoryChanges(alice_token, repository.id, docs_commit);

    repository = app.UpdateRepository(alice_token, repository.id, repository.version,
                                      std::nullopt, std::nullopt, std::nullopt,
                                      std::string("docs"));
    Check(repository.default_branch == "docs" && repository.version == 2,
          "Default branch update failed");
    const auto switched = app.GetKnowledgeStatus(alice_token, repository.id);
    Check(switched.status == "ready" && switched.indexed_oid && *switched.indexed_oid == docs.commit_oid,
          "Default branch switch did not refresh the index");
    Check(!app.SearchKnowledge(alice_token, repository.id, "docs-branch-token", 20).hits.empty(),
          "Switched index does not contain the new branch content");
    Check(app.SearchKnowledge(alice_token, repository.id, "main-branch-token", 20).hits.empty(),
          "Switched index retained the old branch content");

    const auto first = app.ReindexKnowledge(alice_token, repository.id);
    const auto second = app.ReindexKnowledge(alice_token, repository.id);
    Check(first.status == "ready" && first.indexed_oid == second.indexed_oid &&
              first.page_count == 1 && second.page_count == 1,
          "Synchronous reindex is not idempotent");

    app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
    ExpectError(404, "NOT_FOUND", [&] { app.ReindexKnowledge(bob_token, repository.id); });
    ExpectError(401, "UNAUTHENTICATED", [&] { app.ReindexKnowledge("invalid", repository.id); });
}

void TestKnowledge() {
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
            std::cout << "SKIP: git is unavailable for knowledge tests\n";
            return;
        }
        const auto project = app.CreateProject(alice_token, "knowledge", "Knowledge", "");
        Check(project.slug == "knowledge" && !alice.id.empty() && !bob.id.empty(),
              "Knowledge fixtures are invalid");
        const auto repository = app.CreateRepository(alice_token, project.id, "kb", "KB", "", "main");

        const auto empty_tree = app.GetKnowledgeTree(alice_token, repository.id, std::nullopt);
        Check(empty_tree.items.empty() && !empty_tree.resolved_oid,
              "An empty repository must expose an empty knowledge tree");
        Check(empty_tree.root == ".hub/knowledge", "Knowledge root is invalid");
        const auto empty_status = app.GetKnowledgeStatus(alice_token, repository.id);
        Check(empty_status.status == "empty" && !empty_status.indexed_oid,
              "An empty repository must report an empty index");
        const auto empty_search = app.SearchKnowledge(alice_token, repository.id, "架构", 20);
        Check(empty_search.hits.empty() && empty_search.status == "empty",
              "Search must be empty before indexing");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetKnowledgePage(alice_token, repository.id, std::nullopt, std::nullopt,
                                 ".hub/knowledge/index.md");
        });

        hub::CommitCommand command;
        command.branch = "refs/heads/main";
        command.message = "初始化知识库";
        command.changes = {
            {"upsert", ".hub/knowledge/index.md", "", "# 首页\n\n欢迎使用 Hub 知识库。\n"},
            {"upsert", ".hub/knowledge/architecture/overview.md", "",
             "# 架构总览\n\n模块化单体与知识检索设计。\n"}};
        const auto receipt = app.CommitRepositoryChanges(alice_token, repository.id, command);
        Check(receipt.commit_oid.size() == 40 && receipt.head_oid == receipt.commit_oid &&
                  receipt.operation_id.size() == 36, "Commit receipt is invalid");

        auto stale = command;
        stale.changes = {{"upsert", ".hub/knowledge/index.md", "", "# 冲突\n"}};
        ExpectError(409, "REF_CONFLICT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, stale);
        });
        auto wrong_head = command;
        wrong_head.expected_head_oid = std::string(40, '1');
        ExpectError(409, "REF_CONFLICT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, wrong_head);
        });

        const auto tree = app.GetKnowledgeTree(alice_token, repository.id, std::nullopt);
        Check(tree.items.size() == 2 && tree.resolved_oid && *tree.resolved_oid == receipt.commit_oid,
              "Knowledge tree is invalid");
        Check(tree.items.front().path == ".hub/knowledge/architecture/overview.md",
              "Knowledge tree is not sorted by path");

        const auto page = app.GetKnowledgePage(alice_token, repository.id, std::nullopt, std::nullopt,
                                               ".hub/knowledge/index.md");
        Check(page.title == "首页" && page.content.find("欢迎") != std::string::npos &&
                  page.source_oid == receipt.commit_oid,
              "Knowledge page content is invalid");
        Check(page.blob_oid.size() == 40 && page.size > 0, "Knowledge page identity is invalid");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetKnowledgePage(alice_token, repository.id, std::nullopt, std::nullopt,
                                 ".hub/knowledge/missing.md");
        });
        ExpectError(400, "INVALID_PATH", [&] {
            app.GetKnowledgePage(alice_token, repository.id, std::nullopt, std::nullopt, "README.md");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.GetKnowledgePage(alice_token, repository.id, "refs/heads/main", receipt.commit_oid,
                                 ".hub/knowledge/index.md");
        });

        const auto status = app.GetKnowledgeStatus(alice_token, repository.id);
        Check(status.status == "ready" && status.indexed_oid && *status.indexed_oid == receipt.commit_oid &&
                  status.page_count == 2,
              "Knowledge index status is invalid");
        Check(status.current_oid && *status.current_oid == receipt.commit_oid,
              "Knowledge index current oid is invalid");

        const auto hits = app.SearchKnowledge(alice_token, repository.id, "知识检索", 20);
        Check(hits.status == "ready" && hits.hits.size() == 1 &&
                  hits.hits.front().path == ".hub/knowledge/architecture/overview.md" &&
                  hits.hits.front().source_oid == receipt.commit_oid,
              "Trigram search did not find the Chinese page");
        Check(hits.hits.front().snippet.find("知识检索") != std::string::npos,
              "Search snippet is invalid: " + hits.hits.front().snippet);
        const auto ascii = app.SearchKnowledge(alice_token, repository.id, "Hub", 20);
        Check(!ascii.hits.empty() && ascii.hits.front().path == ".hub/knowledge/index.md",
              "ASCII trigram search failed");
        const auto single = app.SearchKnowledge(alice_token, repository.id, "架", 20);
        Check(single.hits.size() == 1, "Single character LIKE search failed");

        hub::CommitCommand facade;
        facade.branch = "refs/heads/main";
        facade.expected_head_oid = receipt.commit_oid;
        facade.message = "新增部署页";
        facade.changes = {{"upsert", ".hub/knowledge/ops/deploy.md", "", "# 部署\n\n持续部署流程。\n"}};
        const auto second = app.CommitKnowledgeChanges(alice_token, repository.id, facade);
        Check(second.commit_oid != receipt.commit_oid && second.head_oid == second.commit_oid,
              "Knowledge facade commit failed");
        Check(app.GetKnowledgeStatus(alice_token, repository.id).page_count == 3,
              "Knowledge index was not refreshed after a commit");

        auto outside = facade;
        outside.expected_head_oid = second.commit_oid;
        outside.changes = {{"upsert", "README.md", "", "# readme\n"}};
        ExpectError(400, "INVALID_PATH", [&] {
            app.CommitKnowledgeChanges(alice_token, repository.id, outside);
        });
        auto wrong_extension = outside;
        wrong_extension.changes = {{"upsert", ".hub/knowledge/note.txt", "", "text\n"}};
        ExpectError(400, "INVALID_PATH", [&] {
            app.CommitKnowledgeChanges(alice_token, repository.id, wrong_extension);
        });

        hub::CommitCommand mutate;
        mutate.branch = "refs/heads/main";
        mutate.expected_head_oid = second.commit_oid;
        mutate.message = "重命名并删除";
        mutate.changes = {
            {"rename", ".hub/knowledge/ops/release.md", ".hub/knowledge/ops/deploy.md", ""},
            {"delete", ".hub/knowledge/index.md", "", ""}};
        const auto third = app.CommitRepositoryChanges(alice_token, repository.id, mutate);
        const auto head_tree = app.GetKnowledgeTree(alice_token, repository.id, std::nullopt);
        Check(head_tree.items.size() == 2, "Rename or delete did not update the knowledge tree");
        bool renamed{};
        for (const auto& item : head_tree.items) {
            if (item.path == ".hub/knowledge/ops/release.md") renamed = true;
            Check(item.path != ".hub/knowledge/index.md", "Deleted page is still listed");
        }
        Check(renamed, "Renamed page is missing");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetKnowledgePage(alice_token, repository.id, std::nullopt, std::nullopt,
                                 ".hub/knowledge/index.md");
        });
        const auto historical = app.GetKnowledgePage(alice_token, repository.id, second.commit_oid,
                                                     std::nullopt, ".hub/knowledge/index.md");
        Check(historical.title == "首页" && historical.source_oid == second.commit_oid,
              "Historical page must stay readable by commit oid");

        hub::CommitCommand invalid = facade;
        invalid.expected_head_oid = third.commit_oid;
        invalid.changes = {{"upsert", ".hub/knowledge/../escape.md", "", "x"}};
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, invalid);
        });
        invalid.changes = {{"upsert", ".hub/knowledge/a.md", "", "x"},
                           {"upsert", ".hub/knowledge/a.md", "", "y"}};
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, invalid);
        });
        invalid.changes = {{"replace", ".hub/knowledge/a.md", "", "x"}};
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, invalid);
        });
        invalid.changes = {{"delete", ".hub/knowledge/a.md", "", ""},
                           {"delete", ".hub/knowledge/a.md/x.md", "", ""}};
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, invalid);
        });
        invalid.changes = {{"upsert", ".hub/knowledge/a.md", "", "x"}};
        invalid.branch = "refs/tags/v1";
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CommitRepositoryChanges(alice_token, repository.id, invalid);
        });

        ExpectError(404, "NOT_FOUND", [&] {
            app.GetKnowledgeTree(bob_token, repository.id, std::nullopt);
        });
        ExpectError(404, "NOT_FOUND", [&] {
            app.CommitRepositoryChanges(bob_token, repository.id, command);
        });
        app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
        Check(app.GetKnowledgeTree(bob_token, repository.id, std::nullopt).items.size() == 2,
              "A Viewer cannot read the knowledge tree");
        Check(!app.SearchKnowledge(bob_token, repository.id, "部署", 20).hits.empty(),
              "A Viewer cannot search the knowledge base");
        hub::CommitCommand denied;
        denied.branch = "refs/heads/main";
        denied.expected_head_oid = third.commit_oid;
        denied.message = "denied";
        denied.changes = {{"upsert", ".hub/knowledge/denied.md", "", "# denied\n"}};
        ExpectError(404, "NOT_FOUND", [&] {
            app.CommitRepositoryChanges(bob_token, repository.id, denied);
        });

        app.DeleteRepository(alice_token, repository.id, repository.version);
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetKnowledgeTree(alice_token, repository.id, std::nullopt);
        });
        app.PurgeDeletedRepositories(hub::platform::NowMs() + 1000);
        SqlConnection database(temp.path / "db" / "hub.db");
        Check(database.Count("SELECT COUNT(*) FROM kb_search") == 0, "Knowledge search rows were not purged");
        Check(database.Count("SELECT COUNT(*) FROM kb_documents") == 0, "Knowledge documents were not purged");
        Check(database.Count("SELECT COUNT(*) FROM kb_index_state") == 0, "Knowledge state was not purged");
    }
}

void TestGlobalKnowledgeSearch() {
    TempDirectory temp;
    hub::Application app(temp.path);
    app.InitializeAdmin("admin", "test-admin-password");
    const auto admin = app.Login("admin", "test-admin-password").access_token;
    const auto reader = app.CreateUser(admin, "reader", "test-reader-password");
    const auto token = app.Login("reader", "test-reader-password").access_token;
    ExpectError(401, "UNAUTHENTICATED", [&] { app.SearchAllKnowledge("invalid", "global-marker"); });
    ExpectError(400, "INVALID_ARGUMENT", [&] { app.SearchAllKnowledge(admin, " \t\n"); });
    ExpectError(400, "INVALID_ARGUMENT", [&] { app.SearchAllKnowledge(admin, std::string(201, 'x')); });
    for (const auto limit : {0, 51}) {
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.SearchAllKnowledge(admin, "query", limit); });
    }
    Check(app.SearchAllKnowledge(admin, "global-marker").hits.empty(), "Empty global index is not empty");
    if (!app.Ready().git) {
        std::cout << "SKIP: git is unavailable for global knowledge tests\n";
        return;
    }
    const auto a = app.CreateProject(admin, "search-a", "A", "");
    const auto b = app.CreateProject(admin, "search-b", "B", "");
    const auto hidden = app.CreateProject(admin, "search-hidden", "Hidden", "");
    const auto first = app.CreateRepository(admin, a.id, "first", "First", "", "main");
    const auto sibling = app.CreateRepository(admin, a.id, "sibling", "Sibling", "", "main");
    const auto other = app.CreateRepository(admin, b.id, "other", "Other", "", "main");
    const auto secret = app.CreateRepository(admin, hidden.id, "secret", "Secret", "", "main");
    app.CreateRepository(admin, a.id, "empty", "Empty", "", "main");
    std::map<std::string, std::string> sources;
    for (const auto& repository : {first, sibling, other, secret}) {
        CommitCommand command;
        command.branch = "refs/heads/main";
        command.message = "seed " + repository.slug;
        command.changes = {{"upsert", ".hub/knowledge/a.md", "",
                            "# Same\n\nglobal-marker 知识检索 % _ \\ a\"b\n"}};
        if (repository.id == first.id) {
            command.changes.push_back({"upsert", ".hub/knowledge/b.md", "", command.changes[0].content});
        }
        sources[repository.id] = app.CommitKnowledgeChanges(admin, repository.id, command).commit_oid;
    }
    Check(app.SearchAllKnowledge(token, "global-marker").hits.empty(), "Human search leaked ungranted repositories");
    const auto grant = app.CreateGrant(admin, a.id, "user", reader.id, "viewer");
    const auto check_hits = [&](const std::string& credential, std::size_t count) {
        const auto result = app.SearchAllKnowledge(credential, "  global-marker  ");
        Check(result.query == "global-marker" && result.limit == 20 && result.hits.size() == count,
              "Global query normalization, limit or ACL filtering failed");
        std::string previous;
        for (const auto& hit : result.hits) {
            const auto key = hit.repository_id + hit.path;
            Check(previous.empty() || previous < key, "Equal-score global ordering is unstable");
            previous = key;
            Check(hit.source_oid == sources.at(hit.repository_id), "Hit references the wrong indexed commit");
            const auto page = app.GetKnowledgePage(credential, hit.repository_id, std::nullopt,
                                                   hit.source_oid, hit.path);
            Check(hit.blob_oid == page.blob_oid && hit.title == "Same" &&
                      hit.snippet.find("global-marker") != std::string::npos &&
                      !hit.repository_slug.empty() && !hit.repository_name.empty() && !hit.project_id.empty(),
                  "Global hit lacks metadata or immutable blob identity");
        }
        return result;
    };
    const auto readable = check_hits(token, 3);
    const auto limited = app.SearchAllKnowledge(token, "global-marker", 1);
    Check(limited.hits.size() == 1 && limited.hits[0].repository_id == readable.hits[0].repository_id &&
              limited.hits[0].path == readable.hits[0].path, "Global limit was applied before stable ranking");
    Check(app.SearchAllKnowledge(token, "知识检索").hits.size() == 3, "Global Chinese trigram failed");
    Check(app.SearchAllKnowledge(token, "知", 3).hits.size() == 3, "Hidden short matches affected broad-query guard");
    ExpectError(400, "QUERY_TOO_BROAD", [&] { app.SearchAllKnowledge(token, "知", 2); });
    for (const std::string query : {"%", "_", "\\", "a\"b"}) {
        Check(app.SearchAllKnowledge(token, query).hits.size() == 3, "Literal FTS/LIKE escaping failed");
    }
    Check(app.SearchAllKnowledge(token, "\" OR global-marker").hits.empty(), "FTS syntax was interpreted");
    Check(app.SearchAllKnowledge(token, "' OR 1=1 --").hits.empty(), "SQL search parameters were not literal");

    const auto team = app.CreateTeam(admin, "search-team", "");
    app.SetTeamMember(admin, team.id, reader.id, team.version, true);
    const auto team_grant = app.CreateGrant(admin, b.id, "team", team.id, "viewer");
    check_hits(token, 4);
    app.DeleteGrant(admin, team_grant.id, team_grant.version);
    check_hits(token, 3);

    const auto account = app.CreateServiceAccount(admin, "search-agent", "");
    const auto agent_grant = app.CreateGrant(admin, a.id, "service_account", account.id, "viewer");
    app.CreateGrant(admin, b.id, "service_account", account.id, "viewer");
    const auto expires = platform::NowMs() + 3600000;
    const auto repo_agent = app.CreateAgentToken(admin, account.id, "repo", {"repository.read"}, {}, {first.id}, expires);
    const auto project_agent = app.CreateAgentToken(admin, account.id, "project", {"repository.read"}, {a.id}, {}, expires);
    const auto mixed_agent = app.CreateAgentToken(admin, account.id, "mixed", {"repository.read"}, {b.id}, {first.id}, expires);
    const auto no_read = app.CreateAgentToken(admin, account.id, "no-read", {"project.read"}, {a.id}, {}, expires);
    check_hits(repo_agent.access_token, 2);
    check_hits(project_agent.access_token, 3);
    check_hits(mixed_agent.access_token, 3);
    Check(app.SearchAllKnowledge(repo_agent.access_token, "知", 2).hits.size() == 2,
          "Repository-only Agent broad-query guard counted sibling hits");
    Check(app.SearchAllKnowledge(no_read.access_token, "global-marker").hits.empty(), "Missing repository.read scope was ignored");
    ExpectError(404, "NOT_FOUND", [&] { app.GetProject(repo_agent.access_token, a.id); });
    app.DeleteGrant(admin, agent_grant.id, agent_grant.version);
    check_hits(repo_agent.access_token, 0);
    check_hits(project_agent.access_token, 0);
    check_hits(mixed_agent.access_token, 1);
    app.RevokeAgentToken(admin, account.id, repo_agent.token.id);
    ExpectError(401, "UNAUTHENTICATED", [&] { app.SearchAllKnowledge(repo_agent.access_token, "global-marker"); });

    const auto archived = app.ArchiveRepository(admin, sibling.id, sibling.version);
    check_hits(token, 3);
    app.DeleteRepository(admin, sibling.id, archived.version);
    check_hits(token, 2);
    // A generation remains usable after refresh failure; identity comes from stored index state.
    {
        SqlConnection database(temp.path / "db" / "hub.db");
        platform::Statement update(database.Get(), "UPDATE kb_index_state SET status='error' WHERE repository_id=?");
        update.Bind(1, first.id);
        update.Step();
    }
    check_hits(token, 2);
    app.DeleteGrant(admin, grant.id, grant.version);
    check_hits(token, 0);
    Check(app.SearchAllKnowledge(admin, "global-marker").hits.size() == 4,
          "Administrator global search lost readable repositories");
}

}  // namespace hub::tests
