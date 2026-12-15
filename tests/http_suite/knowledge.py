import urllib.parse
import uuid


class KnowledgeTests(object):
    def test_17_global_knowledge_search(self):
        route = "/api/v1/knowledge/search"
        query = "crossrepo-http-marker"
        search = route + "?q=" + query
        first_project = self.new_project()
        second_project = self.new_project()
        _, hidden_project, _ = self.request(
            "POST", "/api/v1/projects", self.admin_token,
            {"slug": "hidden-kb-" + uuid.uuid4().hex[:12], "name": "Hidden KB"}, expected=201)
        repositories = []
        sources = {}
        for project, owner, slug in [(first_project, self.alice_token, "first"),
                                     (first_project, self.alice_token, "sibling"),
                                     (second_project, self.alice_token, "other"),
                                     (hidden_project, self.admin_token, "hidden")]:
            _, repository, _ = self.request(
                "POST", "/api/v1/projects/" + project["id"] + "/repositories", owner,
                {"slug": slug, "name": "KB " + slug}, expected=201)
            repositories.append(repository)
            _, receipt, _ = self.request(
                "POST", "/api/v1/repositories/" + repository["id"] + "/knowledge/commits", owner,
                {"branch": "refs/heads/main", "expected_head_oid": None, "message": "seed " + slug,
                 "changes": [{"op": "upsert", "path": ".hub/knowledge/same.md",
                              "text": "# Shared\n\n" + query + ' 跨库知识 % _ \\ a"b\n'}]}, expected=201)
            sources[repository["id"]] = receipt["commit_oid"]

        self.request("GET", search, expected=401)
        self.request("GET", search, "invalid", expected=401)
        for suffix in ["", "?q=", "?q=%20%09", "?q=" + "x" * 201,
                       "?q=" + urllib.parse.quote("汉" * 68),
                       "?q=test&limit=0", "?q=test&limit=51", "?q=test&limit=no",
                       "?q=test&cursor=fake", "?q=test&offset=1", "?q=test&extra=1"]:
            self.request("GET", route + suffix, self.alice_token, expected=400)
        _, denied, _ = self.request("GET", search, self.bob_token)
        self.assertEqual(denied["hits"], [])
        _, users, _ = self.request("GET", "/api/v1/users", self.admin_token)
        bob_id = next(user["id"] for user in users["items"] if user["username"] == "bobby")
        _, grant, _ = self.request(
            "POST", "/api/v1/projects/" + first_project["id"] + "/grants", self.alice_token,
            {"subject_type": "user", "subject_id": bob_id, "role": "viewer"}, expected=201)

        def find(token, expected_ids, suffix=""):
            _, result, _ = self.request("GET", search + suffix, token)
            self.assertEqual(result["query"], query)
            self.assertEqual(result["limit"], 20)
            self.assertEqual({hit["repository_id"] for hit in result["hits"]}, set(expected_ids))
            self.assertEqual(len(result["hits"]), len(expected_ids))
            self.assertEqual([hit["repository_id"] for hit in result["hits"]], sorted(expected_ids))
            for hit in result["hits"]:
                repository = next(repo for repo in repositories if repo["id"] == hit["repository_id"])
                self.assertEqual(hit["project_id"], repository["project_id"])
                self.assertEqual(hit["repository_slug"], repository["slug"])
                self.assertEqual(hit["repository_name"], repository["name"])
                self.assertEqual(hit["path"], ".hub/knowledge/same.md")
                self.assertEqual(hit["title"], "Shared")
                self.assertEqual(hit["source_oid"], sources[hit["repository_id"]])
                self.assertIn(query, hit["snippet"])
                _, page, _ = self.request(
                    "GET", "/api/v1/repositories/" + hit["repository_id"] + "/knowledge/page?oid="
                    + hit["source_oid"] + "&path=" + hit["path"], token)
                self.assertEqual(hit["blob_oid"], page["blob_oid"])
            return result

        first, sibling, other, hidden = [repo["id"] for repo in repositories]
        full = find(self.alice_token, [first, sibling, other])
        find(self.bob_token, [first, sibling])
        find(self.admin_token, [first, sibling, other, hidden])
        _, limited, _ = self.request("GET", search + "&limit=1", self.alice_token)
        self.assertEqual(limited["limit"], 1)
        self.assertEqual(limited["hits"], full["hits"][:1])
        _, repeat, _ = self.request("GET", search, self.alice_token)
        self.assertEqual(repeat, full)
        _, trimmed, _ = self.request("GET", route + "?q=%20" + query + "%20", self.alice_token)
        self.assertEqual(trimmed, full)
        _, broad, _ = self.request("GET", route + "?q=" + urllib.parse.quote("跨") + "&limit=1",
                                   self.bob_token, expected=400)
        self.assertEqual(broad["error"]["code"], "QUERY_TOO_BROAD")
        _, short, _ = self.request("GET", route + "?q=" + urllib.parse.quote("跨") + "&limit=2", self.bob_token)
        self.assertEqual({hit["repository_id"] for hit in short["hits"]}, {first, sibling})
        _, chinese, _ = self.request("GET", route + "?q=" + urllib.parse.quote("跨库知识"), self.bob_token)
        self.assertEqual(len(chinese["hits"]), 2)
        for literal in ['" OR ' + query, "' OR 1=1 --"]:
            _, result, _ = self.request("GET", route + "?q=" + urllib.parse.quote(literal), self.bob_token)
            self.assertEqual(result["hits"], [])

        _, account, _ = self.request("POST", "/api/v1/service-accounts", self.admin_token,
                                      {"name": "kb-" + uuid.uuid4().hex[:12]}, expected=201)
        grants = []
        for project in (first_project, second_project):
            _, agent_grant, _ = self.request(
                "POST", "/api/v1/projects/" + project["id"] + "/grants", self.alice_token,
                {"subject_type": "service_account", "subject_id": account["id"], "role": "viewer"}, expected=201)
            grants.append(agent_grant)
        token_route = "/api/v1/service-accounts/" + account["id"] + "/tokens"

        def issue(name, scopes, projects, repos):
            return self.request("POST", token_route, self.admin_token,
                                {"name": name, "scopes": scopes, "project_ids": projects,
                                 "repository_ids": repos, "expires_in_days": 1}, expected=201)[1]

        repo_agent = issue("repo", ["repository.read"], [], [first])
        project_agent = issue("project", ["repository.read"], [first_project["id"]], [])
        mixed_agent = issue("mixed", ["repository.read"], [second_project["id"]], [first])
        no_read = issue("no-read", ["project.read"], [first_project["id"]], [])
        find(repo_agent["access_token"], [first])
        find(project_agent["access_token"], [first, sibling])
        find(mixed_agent["access_token"], [first, other])
        find(no_read["access_token"], [])
        self.request("GET", "/api/v1/projects/" + first_project["id"], repo_agent["access_token"], expected=404)
        for literal in ["%", "_", "\\", 'a"b']:
            _, result, _ = self.request("GET", route + "?q=" + urllib.parse.quote(literal) + "&limit=1",
                                        repo_agent["access_token"])
            self.assertEqual([hit["repository_id"] for hit in result["hits"]], [first])
        self.request("DELETE", "/api/v1/grants/" + grants[0]["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        find(project_agent["access_token"], [])
        find(mixed_agent["access_token"], [other])
        self.request("DELETE", token_route + "/" + repo_agent["id"], self.admin_token, expected=204)
        self.request("GET", search, repo_agent["access_token"], expected=401)
        self.request("DELETE", "/api/v1/grants/" + grant["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        find(self.bob_token, [])
        self.request("POST", "/api/v1/repositories/" + sibling + "/archive", self.alice_token,
                     headers={"If-Match": '"v1"'})
        find(self.alice_token, [first, sibling, other])
        self.request("DELETE", "/api/v1/repositories/" + sibling, self.alice_token,
                     headers={"If-Match": '"v2"'}, expected=204)
        find(self.alice_token, [first, other])

    def test_17_knowledge(self):
        (self.root / "home").mkdir(exist_ok=True)
        project = self.new_project()
        repositories = "/api/v1/projects/" + project["id"] + "/repositories"
        _, repo, _ = self.request(
            "POST", repositories, self.alice_token,
            {"slug": "knowledge-demo", "name": "Knowledge demo"}, expected=201)
        route = "/api/v1/repositories/" + repo["id"]

        _, empty_tree, _ = self.request("GET", route + "/knowledge/tree", self.alice_token)
        self.assertIsNone(empty_tree["resolved_oid"])
        self.assertEqual(empty_tree["items"], [])
        self.assertEqual(empty_tree["root"], ".hub/knowledge")
        _, empty_status, _ = self.request("GET", route + "/knowledge/index-status", self.alice_token)
        self.assertEqual(empty_status["status"], "empty")
        self.assertIsNone(empty_status["indexed_oid"])
        _, empty_search, _ = self.request(
            "GET", route + "/knowledge/search?q=" + urllib.parse.quote("知识"), self.alice_token)
        self.assertEqual(empty_search["status"], "empty")
        self.assertEqual(empty_search["hits"], [])

        work = self.root / "knowledge-work"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(work))
        pages = work / ".hub" / "knowledge" / "guide"
        pages.mkdir(parents=True)
        (work / ".hub" / "knowledge" / "index.md").write_text(
            "# 首页\n\n欢迎使用 Hub 知识库。\n", encoding="utf-8")
        (pages / "install.md").write_text(
            "# 安装指南\n\n模块化单体与知识检索设计说明。\n", encoding="utf-8")
        (work / "README.md").write_text("# readme\n", encoding="utf-8")
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", "seed knowledge", cwd=work)
        self.git("push", "origin", "HEAD:main", cwd=work)
        head_oid = self.git("rev-parse", "HEAD", cwd=work).stdout.strip()

        _, tree, _ = self.request("GET", route + "/knowledge/tree", self.alice_token)
        self.assertEqual(tree["resolved_oid"], head_oid)
        self.assertEqual([item["path"] for item in tree["items"]],
                         [".hub/knowledge/guide/install.md", ".hub/knowledge/index.md"])
        self.assertEqual(tree["items"][0]["type"], "page")
        self.assertFalse(tree["truncated"])

        _, page, _ = self.request(
            "GET", route + "/knowledge/page?path=" + urllib.parse.quote(".hub/knowledge/index.md"),
            self.alice_token)
        self.assertEqual(page["title"], "首页")
        self.assertEqual(page["source_oid"], head_oid)
        self.assertIn("欢迎使用", page["content"])
        self.assertEqual(page["ref"], "refs/heads/main")
        _, history_page, _ = self.request(
            "GET", route + "/knowledge/page?ref=" + head_oid + "&path="
            + urllib.parse.quote(".hub/knowledge/guide/install.md"), self.alice_token)
        self.assertEqual(history_page["title"], "安装指南")

        _, status, _ = self.request("GET", route + "/knowledge/index-status", self.alice_token)
        self.assertEqual(status["status"], "ready")
        self.assertEqual(status["indexed_oid"], head_oid)
        self.assertEqual(status["current_oid"], head_oid)
        self.assertEqual(status["page_count"], 2)
        self.assertIsNotNone(status["indexed_at"])
        self.assertEqual(status["last_error"], "")

        _, hits, _ = self.request(
            "GET", route + "/knowledge/search?q=" + urllib.parse.quote("知识检索"), self.alice_token)
        self.assertEqual(hits["status"], "ready")
        self.assertEqual(len(hits["hits"]), 1)
        self.assertEqual(hits["hits"][0]["path"], ".hub/knowledge/guide/install.md")
        self.assertEqual(hits["hits"][0]["source_oid"], head_oid)
        self.assertIn("知识检索", hits["hits"][0]["snippet"])
        _, short_hits, _ = self.request(
            "GET", route + "/knowledge/search?q=" + urllib.parse.quote("知识"), self.alice_token)
        self.assertEqual(len(short_hits["hits"]), 2)
        self.assertEqual({hit["title"] for hit in short_hits["hits"]}, {"首页", "安装指南"})
        _, ascii_hits, _ = self.request(
            "GET", route + "/knowledge/search?q=Hub&limit=5", self.alice_token)
        self.assertEqual(len(ascii_hits["hits"]), 1)
        _, none_hits, _ = self.request(
            "GET", route + "/knowledge/search?q=" + urllib.parse.quote("没有这个词"), self.alice_token)
        self.assertEqual(none_hits["hits"], [])

        self.request("GET", route + "/knowledge/search?q=", self.alice_token, expected=400)
        self.request("GET", route + "/knowledge/search?q=Hub&limit=51", self.alice_token, expected=400)
        self.request("GET", route + "/knowledge/search?q=Hub&unknown=1", self.alice_token, expected=400)
        self.request("GET", route + "/knowledge/page?path=README.md", self.alice_token, expected=400)
        self.request("GET", route + "/knowledge/page", self.alice_token, expected=400)
        self.request("GET", route + "/knowledge/page?path=" + urllib.parse.quote(".hub/knowledge/index.md")
                     + "&ref=refs/heads/main&oid=" + head_oid, self.alice_token, expected=400)
        self.request("GET", route + "/knowledge/page?path=" + urllib.parse.quote(".hub/knowledge/none.md"),
                     self.alice_token, expected=404)
        self.request("GET", route + "/knowledge/tree?ref=refs/heads/missing", self.alice_token, expected=409)
        self.request("GET", route + "/knowledge/tree", self.bob_token, expected=404)
        self.request("GET", route + "/knowledge/tree?extra=1", self.alice_token, expected=400)

        commit_body = {
            "branch": "refs/heads/main",
            "expected_head_oid": head_oid,
            "message": "新增部署页",
            "changes": [{"op": "upsert", "path": ".hub/knowledge/ops/deploy.md",
                         "text": "# 部署\n\n发布流程说明。\n"}],
        }
        _, receipt, headers = self.request("POST", route + "/knowledge/commits", self.alice_token,
                                           commit_body, expected=201)
        self.assertEqual(receipt["head_oid"], receipt["commit_oid"])
        self.assertEqual(headers["Location"], route + "/commits/" + receipt["commit_oid"])
        _, after_status, _ = self.request("GET", route + "/knowledge/index-status", self.alice_token)
        self.assertEqual(after_status["status"], "ready")
        self.assertEqual(after_status["indexed_oid"], receipt["commit_oid"])
        self.assertEqual(after_status["page_count"], 3)

        stale_body = dict(commit_body)
        stale_body["changes"] = [{"op": "upsert", "path": ".hub/knowledge/ops/stale.md", "text": "# x\n"}]
        self.request("POST", route + "/knowledge/commits", self.alice_token, stale_body, expected=409)

        outside = dict(commit_body)
        outside["expected_head_oid"] = receipt["commit_oid"]
        outside["changes"] = [{"op": "upsert", "path": "README.md", "text": "# nope\n"}]
        self.request("POST", route + "/knowledge/commits", self.alice_token, outside, expected=400)
        self.request("POST", route + "/commits", self.alice_token, outside, expected=201)
        _, generic_page, _ = self.request(
            "GET", route + "/knowledge/page?path=" + urllib.parse.quote(".hub/knowledge/ops/deploy.md"),
            self.alice_token)
        self.assertEqual(generic_page["title"], "部署")

        binary = dict(commit_body)
        binary["expected_head_oid"] = receipt["commit_oid"]
        binary["changes"] = [{"op": "upsert", "path": ".hub/knowledge/ops/deploy.md",
                              "text": "# 部署\n", "content_base64": "aGVsbG8="}]
        self.request("POST", route + "/knowledge/commits", self.alice_token, binary, expected=400)
        missing_head = dict(commit_body)
        missing_head.pop("expected_head_oid")
        self.request("POST", route + "/knowledge/commits", self.alice_token, missing_head, expected=400)
        invalid_head = dict(commit_body)
        invalid_head["expected_head_oid"] = "not-an-oid"
        self.request("POST", route + "/knowledge/commits", self.alice_token, invalid_head, expected=400)
        self.request("POST", route + "/knowledge/commits", self.bob_token, commit_body, expected=404)

        _, reindexed, _ = self.request("POST", route + "/knowledge/reindex", self.alice_token)
        self.assertEqual(reindexed["status"], "ready")
        self.assertIsNotNone(reindexed["indexed_oid"])
        _, again, _ = self.request("POST", route + "/knowledge/reindex", self.alice_token)
        self.assertEqual(again["indexed_oid"], reindexed["indexed_oid"])
        self.request("POST", route + "/knowledge/reindex", self.bob_token, expected=404)
        self.request("GET", route + "/knowledge/reindex", self.alice_token, expected=404,
                     declared=False)

        self.request("POST", route + "/archive", self.alice_token, headers={"If-Match": '"v1"'})
        self.request("POST", route + "/knowledge/commits", self.alice_token, commit_body, expected=409)
        self.request("GET", route + "/knowledge/tree", self.alice_token)
