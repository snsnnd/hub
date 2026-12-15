import uuid


class AgentTokenTests(object):
    def test_21_agent_tokens(self):
        project = self.new_project()
        repositories = "/api/v1/projects/" + project["id"] + "/repositories"
        _, repository, _ = self.request(
            "POST", repositories, self.alice_token,
            {"slug": "agent-" + uuid.uuid4().hex[:12], "name": "Agent demo"}, expected=201)
        repository_route = "/api/v1/repositories/" + repository["id"]

        self.request("POST", "/api/v1/service-accounts", self.alice_token,
                     {"name": "forbidden-agent"}, expected=403, declared=False)
        _, account, _ = self.request(
            "POST", "/api/v1/service-accounts", self.admin_token,
            {"name": "docs-" + uuid.uuid4().hex[:12]}, expected=201, declared=False)
        self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/grants", self.alice_token,
            {"subject_type": "service_account", "subject_id": account["id"], "role": "viewer"},
            expected=201)

        self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/grants", self.alice_token,
            {"subject_type": "service_account", "subject_id": account["id"], "role": "maintainer"},
            expected=201)

        # Seed the default branch with a human commit; Agent writes must use an explicit Agent branch.
        token_route = "/api/v1/service-accounts/" + account["id"] + "/tokens"
        _, seed, _ = self.request(
            "POST", repository_route + "/commits", self.alice_token,
            {"branch": "refs/heads/main", "expected_head_oid": None, "message": "seed",
             "changes": [{"op": "upsert", "path": "seed.txt", "text": "seed"}]},
            expected=201, declared=False)

        _, created, headers = self.request(
            "POST", token_route, self.admin_token,
            {"name": "read-only", "scopes": ["project.read", "repository.read"],
             "project_ids": [project["id"]], "expires_in_days": 7},
            expected=201, declared=False)
        token = created["access_token"]
        self.assertTrue(token.startswith("hub_agent_"))
        self.assertEqual(headers["Cache-Control"], "no-store")
        _, writer_created, _ = self.request(
            "POST", token_route, self.admin_token,
            {"name": "writer", "scopes": ["repository.read", "repository.write", "repository.refs.manage"],
             "repository_ids": [repository["id"]], "expires_in_days": 7},
            expected=201, declared=False)
        writer_token = writer_created["access_token"]


        _, page, _ = self.request("GET", token_route, self.admin_token, declared=False)
        self.assertEqual(len(page["items"]), 2)
        self.assertNotIn("access_token", page["items"][0])

        self.request("GET", "/api/v1/projects/" + project["id"], token, declared=False)
        self.request("GET", repository_route, token, declared=False)
        self.request("GET", repository_route + "/refs", token, declared=False)
        other = self.new_project()
        self.request("GET", "/api/v1/projects/" + other["id"], token, expected=404,
                     declared=False)

        # Scope and read-only enforcement: agents cannot create or modify anything.
        self.request("POST", "/api/v1/projects", token,
                     {"slug": "agent-forbidden", "name": "Forbidden"}, expected=403,
                     declared=False)
        self.request(
            "POST", repository_route + "/commits", token,
            {"branch": "refs/heads/main", "expected_head_oid": None, "message": "agent",
             "changes": [{"op": "upsert", "path": "a.txt", "text": "agent"}]},
            expected=404, declared=False)

        self.request(
            "POST", repository_route + "/refs", writer_token,
            {"name": "refs/heads/agent/api", "oid": seed["head_oid"]},
            expected=201, declared=False)
        _, writer_receipt, _ = self.request(
            "POST", repository_route + "/commits", writer_token,
            {"branch": "refs/heads/agent/api", "expected_head_oid": seed["head_oid"],
             "message": "agent api", "changes": [{"op": "upsert", "path": "api.txt", "text": "agent"}]},
            expected=201, declared=False)
        self.assertEqual(writer_receipt["head_oid"], writer_receipt["commit_oid"])

        work = self.root / "agent-work"
        self.git("clone", self.git_url(repository["id"], token), str(work))
        (work / "a.txt").write_text("agent\n", encoding="utf-8")
        self.git("add", "a.txt", cwd=work)
        self.git("commit", "-m", "agent commit", cwd=work)
        pushed = self.git("push", "origin", "HEAD:refs/heads/agent/topic", cwd=work, check=False)
        self.assertNotEqual(pushed.returncode, 0)

        writer_work = self.root / "agent-writer-work"
        self.git("clone", self.git_url(repository["id"], writer_token), str(writer_work))
        (writer_work / "push.txt").write_text("agent push\n", encoding="utf-8")
        self.git("add", "push.txt", cwd=writer_work)
        self.git("commit", "-m", "agent push", cwd=writer_work)
        pushed = self.git("push", "origin", "HEAD:refs/heads/agent/push", cwd=writer_work)
        self.assertEqual(pushed.returncode, 0, pushed.stderr)
        rejected_default = self.git("push", "origin", "HEAD:refs/heads/main", cwd=writer_work, check=False)
        self.assertNotEqual(rejected_default.returncode, 0)

        self.request("DELETE", token_route + "/" + created["id"], self.admin_token,
                     expected=204, declared=False)
        self.request("GET", "/api/v1/projects/" + project["id"], token, expected=401,
                     declared=False)
        cloned = self.git("clone", self.git_url(repository["id"], token),
                          str(self.root / "agent-work-revoked"), check=False)
        self.assertNotEqual(cloned.returncode, 0)

    def test_27_service_account_lifecycle(self):
        project = self.new_project()
        _, account, created_headers = self.request(
            "POST", "/api/v1/service-accounts", self.admin_token,
            {"name": "lifecycle-" + uuid.uuid4().hex[:8], "description": "original"}, expected=201)
        route = "/api/v1/service-accounts/" + account["id"]
        tokens = route + "/tokens"
        self.assertEqual(created_headers["ETag"], '"v1"')
        self.request("POST", "/api/v1/projects/" + project["id"] + "/grants", self.alice_token,
                     {"subject_type": "service_account", "subject_id": account["id"], "role": "viewer"},
                     expected=201)

        def issue():
            return self.request("POST", tokens, self.admin_token,
                                {"name": "read", "scopes": ["project.read"],
                                 "project_ids": [project["id"]], "expires_in_days": 1}, expected=201)[1]

        first = issue()
        for credential in (self.alice_token, first["access_token"]):
            self.request("GET", route, credential, expected=403)
            self.request("PATCH", route, credential, {"name": "forbidden"},
                         headers={"If-Match": '"v1"'}, expected=403)
            self.request("POST", tokens + "/revoke", credential,
                         headers={"If-Match": '"v1"'}, expected=403)
            self.request("POST", tokens + "/" + first["id"] + "/rotate", credential,
                         headers={"If-Match": '"v1"'}, expected=403)
        _, read, headers = self.request("GET", route, self.admin_token)
        self.assertEqual(read["version"], 1)
        self.request("PATCH", route, self.admin_token, {"name": "renamed"}, expected=428)
        for invalid in ({}, {"active": 1}, {"description": None}, {"name": ""}, {"version": 4}):
            self.request("PATCH", route, self.admin_token, invalid,
                         headers={"If-Match": headers["ETag"]}, expected=400)
        _, updated, headers = self.request("PATCH", route, self.admin_token,
                                           {"name": "renamed", "description": "updated"},
                                           headers={"If-Match": headers["ETag"]})
        self.assertEqual((updated["name"], updated["description"], updated["version"]),
                         ("renamed", "updated", 2))
        self.request("PATCH", route, self.admin_token, {"active": False},
                     headers={"If-Match": '"v1"'}, expected=409)
        rotate = tokens + "/" + first["id"] + "/rotate"
        self.request("POST", rotate, self.admin_token, expected=428)
        self.request("POST", rotate, self.admin_token, {"scopes": ["job.run"]},
                     headers={"If-Match": headers["ETag"]}, expected=400)
        _, rotated, headers = self.request("POST", rotate, self.admin_token,
                                           headers={"If-Match": headers["ETag"]})
        self.assertEqual(headers["Cache-Control"], "no-store")
        self.assertEqual(headers["ETag"], '"v3"')
        self.assertNotEqual(first["access_token"], rotated["access_token"])
        self.assertNotEqual(first["id"], rotated["id"])
        for field in ("scopes", "project_ids", "repository_ids", "expires_at", "name"):
            self.assertEqual(first[field], rotated[field])
        project_route = "/api/v1/projects/" + project["id"]
        self.request("GET", project_route, first["access_token"], expected=401)
        self.request("GET", project_route, rotated["access_token"])
        self.request("POST", rotate, self.admin_token,
                     headers={"If-Match": '"v2"'}, expected=409)
        self.request("POST", rotate, self.admin_token,
                     headers={"If-Match": headers["ETag"]}, expected=409)
        second = issue()
        _, disabled, headers = self.request("PATCH", route, self.admin_token, {"active": False},
                                            headers={"If-Match": headers["ETag"]})
        self.assertFalse(disabled["active"])
        for token in (rotated["access_token"], second["access_token"]):
            self.request("GET", project_route, token, expected=401)
        self.request("POST", tokens, self.admin_token,
                     {"name": "blocked", "scopes": ["project.read"],
                      "project_ids": [project["id"]], "expires_in_days": 1}, expected=404)
        _, _, headers = self.request("PATCH", route, self.admin_token, {"active": True},
                                     headers={"If-Match": headers["ETag"]})
        self.request("GET", project_route, rotated["access_token"], expected=401)
        third = issue()
        self.request("POST", tokens + "/revoke", self.admin_token, expected=428)
        _, revoked, headers = self.request("POST", tokens + "/revoke", self.admin_token,
                                           headers={"If-Match": headers["ETag"]})
        self.assertEqual(revoked["version"], 6)
        self.assertTrue(revoked["active"])
        self.request("GET", project_route, third["access_token"], expected=401)
        _, page, _ = self.request("GET", tokens, self.admin_token)
        self.assertTrue(all(item["revoked_at"] for item in page["items"]))
        self.assertTrue(all("access_token" not in item for item in page["items"]))
