

class IdentityAccessTests(object):
    def test_01_health_and_identity(self):
        self.request("GET", "/health/live")
        _, ready, _ = self.request("GET", "/health/ready")
        self.assertTrue(all(ready[field] for field in ("database", "fts5", "initialized")))
        _, admin, _ = self.request("GET", "/api/v1/me", self.admin_token)
        self.assertTrue(admin["is_admin"])
        self.assertNotIn("password_hash", admin)
        self.request("GET", "/api/v1/me", expected=401)
        self.request("GET", "/api/v1/me", "invalid-token", expected=401)
        self.request("POST", "/api/v1/auth/login",
                     body={"username": "not_found", "password": self.password}, expected=401)
        self.request("POST", "/api/v1/auth/login",
                     body={"username": "admin", "password": "incorrect-password"}, expected=401)
        self.request("POST", "/api/v1/users", self.alice_token,
                     {"username": "denied", "password": self.password}, expected=403)
        self.request("POST", "/api/v1/users", self.admin_token,
                     {"username": "alice", "password": self.password}, expected=409)

    def test_07_logout_revocation(self):
        token = self.login("alice")
        self.request("POST", "/api/v1/auth/logout", token, expected=204)
        self.request("GET", "/api/v1/me", token, expected=401)
        self.request("POST", "/api/v1/auth/logout", token, expected=401)

    def test_10_utf8_password_contract(self):
        password = "测试密码"
        self.assertEqual(len(password.encode("utf-8")), 12)
        request_body = {"username": "unicode_user", "password": password}
        self.validate_schema(request_body, self.spec["components"]["schemas"]["CreateUserRequest"])
        self.request("POST", "/api/v1/users", self.admin_token, request_body, expected=201)
        _, login, _ = self.request("POST", "/api/v1/auth/login", body=request_body)
        _, user, _ = self.request("GET", "/api/v1/me", login["access_token"])
        self.assertEqual(user["username"], "unicode_user")
        short = {"username": "short_password", "password": "测测测ab"}
        self.assertEqual(len(short["password"].encode("utf-8")), 11)
        self.request("POST", "/api/v1/users", self.admin_token, short, expected=400)
        long_password = {"username": "long_password", "password": "测" * 342}
        self.request("POST", "/api/v1/users", self.admin_token, long_password, expected=400)
        self.request("POST", "/api/v1/auth/login", body=long_password, expected=400)
        boundary = {"username": "boundary_password", "password": "a" * 1021 + "测"}
        self.assertEqual(len(boundary["password"].encode("utf-8")), 1024)
        self.validate_schema(boundary, self.spec["components"]["schemas"]["CreateUserRequest"])
        self.request("POST", "/api/v1/users", self.admin_token, boundary, expected=201)
        self.request("POST", "/api/v1/auth/login", body=boundary)
        self.request("POST", "/api/v1/auth/login", body={"username": "admin", "password": ""}, expected=400)

    def test_11_account_lifecycle(self):
        _, admin, _ = self.request("GET", "/api/v1/me", self.admin_token)
        self.request("PATCH", "/api/v1/users/" + admin["id"], self.admin_token,
                     {"is_admin": False}, headers={"If-Match": '"v1"'}, expected=409)
        _, user, headers = self.request(
            "POST", "/api/v1/users", self.admin_token,
            {"username": "lifecycle_user", "password": self.password}, expected=201)
        self.assertEqual(headers["ETag"], '"v1"')
        old_token = self.login("lifecycle_user")
        route = "/api/v1/users/" + user["id"]
        self.request("GET", "/api/v1/users?limit=1", self.admin_token)
        self.request("GET", "/api/v1/users", self.alice_token, expected=403)
        self.request("GET", route, self.admin_token)
        _, user, headers = self.request(
            "PATCH", route, self.admin_token, {"username": "lifecycle_renamed"},
            headers={"If-Match": '"v1"'})
        self.assertEqual((user["version"], headers["ETag"]), (2, '"v2"'))
        self.request("GET", "/api/v1/me", old_token, expected=401)
        self.request("POST", "/api/v1/auth/login",
                     body={"username": "lifecycle_user", "password": self.password}, expected=401)

        replacement = "replacement-password-2026"
        _, user, _ = self.request(
            "POST", route + "/password", self.admin_token, {"password": replacement},
            headers={"If-Match": '"v2"'})
        self.assertEqual(user["version"], 3)
        self.request("POST", "/api/v1/auth/login",
                     body={"username": "lifecycle_renamed", "password": self.password}, expected=401)
        token = self.login("lifecycle_renamed", replacement)
        _, user, _ = self.request(
            "POST", route + "/sessions/revoke", self.admin_token,
            headers={"If-Match": '"v3"'})
        self.assertEqual(user["version"], 4)
        self.request("GET", "/api/v1/me", token, expected=401)
        _, user, _ = self.request(
            "PATCH", route, self.admin_token, {"active": False},
            headers={"If-Match": '"v4"'})
        self.assertFalse(user["active"])
        self.request("POST", "/api/v1/auth/login",
                     body={"username": "lifecycle_renamed", "password": replacement}, expected=401)
        _, user, _ = self.request(
            "PATCH", route, self.admin_token, {"active": True},
            headers={"If-Match": '"v5"'})
        self.assertTrue(user["active"])
        token = self.login("lifecycle_renamed", replacement)
        final_password = "self-changed-password-2026"
        self.request("POST", "/api/v1/me/password", token,
                     {"current_password": replacement, "new_password": final_password}, expected=204)
        self.request("GET", "/api/v1/me", token, expected=401)
        self.assertTrue(self.login("lifecycle_renamed", final_password))
        _, user, _ = self.request("GET", route, self.admin_token)
        self.assertEqual(user["version"], 7)
        self.request("DELETE", route, self.admin_token,
                     headers={"If-Match": '"v7"'}, expected=204)
        _, deleted, _ = self.request("GET", route, self.admin_token)
        self.assertTrue(deleted["deleted"])
        self.assertFalse(deleted["active"])
        _, visible_deleted, _ = self.request(
            "GET", "/api/v1/users?q=lifecycle_renamed&include_deleted=true", self.admin_token)
        self.assertEqual([item["id"] for item in visible_deleted["items"]], [user["id"]])
        _, hidden_deleted, _ = self.request(
            "GET", "/api/v1/users?q=lifecycle_renamed", self.admin_token)
        self.assertEqual(hidden_deleted["items"], [])
        self.request("GET", "/api/v1/users?include_deleted=invalid", self.admin_token, expected=400)
        self.request("POST", "/api/v1/auth/login",
                     body={"username": "lifecycle_renamed", "password": final_password}, expected=401)
        self.request("DELETE", route + "/permanent", self.admin_token, expected=204)
        self.request("GET", route, self.admin_token, expected=404)

    def test_12_team_roles_and_owner_guards(self):
        _, member, _ = self.request(
            "POST", "/api/v1/users", self.admin_token,
            {"username": "role_member", "password": self.password}, expected=201)
        member_token = self.login("role_member")
        project = self.new_project()
        project_route = "/api/v1/projects/" + project["id"]
        self.request("POST", "/api/v1/teams", member_token,
                     {"name": "denied-team"}, expected=403)
        _, team, headers = self.request(
            "POST", "/api/v1/teams", self.admin_token,
            {"name": "http-developers", "description": "HTTP role test"}, expected=201)
        self.assertEqual(headers["ETag"], '"v1"')
        team_route = "/api/v1/teams/" + team["id"]
        member_route = team_route + "/members/" + member["id"]
        _, team, _ = self.request("PUT", member_route, self.admin_token,
                                  headers={"If-Match": '"v1"'})
        self.assertEqual(team["version"], 2)
        _, members, headers = self.request("GET", team_route + "/members", self.admin_token)
        self.assertEqual([item["id"] for item in members["items"]], [member["id"]])
        self.assertEqual(headers["ETag"], '"v2"')

        grants_route = project_route + "/grants"
        _, developer, _ = self.request(
            "POST", grants_route, self.alice_token,
            {"subject_type": "team", "subject_id": team["id"], "role": "developer"}, expected=201)
        self.request("GET", project_route, member_token)
        _, capabilities, _ = self.request("GET", project_route + "/capabilities", member_token)
        self.assertEqual(capabilities["actions"],
                         ["project.read", "repository.read", "repository.write"])
        self.request("PATCH", project_route, member_token, {"name": "forbidden"},
                     headers={"If-Match": '"v1"'}, expected=404)
        self.request("GET", grants_route, member_token, expected=404)
        _, page, _ = self.request("GET", "/api/v1/projects", member_token)
        self.assertIn(project["id"], {item["id"] for item in page["items"]})

        _, team, _ = self.request("DELETE", member_route, self.admin_token,
                                  headers={"If-Match": '"v2"'})
        self.assertEqual(team["version"], 3)
        self.request("GET", project_route, member_token, expected=404)
        _, team, _ = self.request("PUT", member_route, self.admin_token,
                                  headers={"If-Match": '"v3"'})
        self.request("DELETE", "/api/v1/grants/" + developer["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        _, team_owner, _ = self.request(
            "POST", grants_route, self.alice_token,
            {"subject_type": "team", "subject_id": team["id"], "role": "owner"}, expected=201)
        _, grants, _ = self.request("GET", grants_route, self.alice_token)
        initial_owner = next(item for item in grants["items"]
                             if item["role"] == "owner" and item["subject_type"] == "user")
        self.request("DELETE", "/api/v1/grants/" + initial_owner["id"], self.admin_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        _, capabilities, _ = self.request("GET", project_route + "/capabilities", member_token)
        self.assertEqual(set(capabilities["actions"]),
                         {"project.read", "project.manage", "project.members.manage",
                          "repository.read", "repository.write",
                          "repository.create", "repository.refs.manage"})
        self.request("PATCH", project_route, member_token, {"name": "team owned"},
                     headers={"If-Match": '"v1"'})
        self.request("DELETE", member_route, self.admin_token,
                     headers={"If-Match": '"v4"'}, expected=409)
        self.request("DELETE", "/api/v1/grants/" + team_owner["id"], self.admin_token,
                     headers={"If-Match": '"v1"'}, expected=409)
