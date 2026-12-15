import uuid


class SshTests(object):
    def ssh_environment(self, slug):
        project = self.new_project()
        _, environment, _ = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/environments", self.alice_token,
            {"slug": slug, "name": "SSH " + slug}, expected=201)
        return project, environment

    def test_31_ssh_ca_and_config(self):
        _, ca, _ = self.request("GET", "/api/v1/ssh/ca", self.alice_token)
        self.assertTrue(ca["public_key"].startswith("ssh-ed25519 "))
        self.assertTrue(ca["fingerprint"].startswith("SHA256:"))
        self.assertIn("created_at", ca)
        self.request("GET", "/api/v1/ssh/ca", expected=401)

        project, environment = self.ssh_environment("ssh-config")
        route = "/api/v1/environments/" + environment["id"] + "/ssh"

        self.request("GET", route, self.alice_token, expected=404)
        _, config, headers = self.request(
            "POST", route, self.alice_token,
            {"host": "10.20.30.40", "port": 2222, "username": "deploy"}, expected=201)
        self.assertEqual(headers["ETag"], '"v1"')
        self.assertEqual(headers["Location"], route)
        self.assertTrue(config["enabled"])
        self.assertEqual(config["port"], 2222)
        self.assertEqual(config["host"], "10.20.30.40")
        self.assertEqual(config["username"], "deploy")

        self.request("POST", route, self.alice_token,
                     {"host": "10.20.30.41", "username": "other"}, expected=409)
        self.request("POST", route, self.alice_token,
                     {"host": "10.20.30.41", "port": 0, "username": "other"}, expected=400)
        self.request("GET", route, self.bob_token, expected=404)
        self.request("POST", route, self.bob_token,
                     {"host": "10.20.30.42", "username": "stolen"}, expected=404)

        self.request("PATCH", route, self.alice_token,
                     {"host": "10.20.30.50"}, expected=428)
        _, updated, headers = self.request(
            "PATCH", route, self.alice_token, {"host": "10.20.30.50"},
            headers={"If-Match": '"v1"'}, expected=200)
        self.assertEqual(updated["version"], 2)
        self.assertEqual(updated["host"], "10.20.30.50")
        self.assertEqual(headers["ETag"], '"v2"')
        self.request("PATCH", route, self.alice_token, {"host": "10.20.30.60"},
                     headers={"If-Match": '"v1"'}, expected=409)
        self.request("PATCH", route, self.alice_token, {"port": 70000},
                     headers={"If-Match": '"v2"'}, expected=400)
        self.request("PATCH", route, self.alice_token, {},
                     headers={"If-Match": '"v2"'}, expected=400)

    def test_32_ssh_certificates_and_agent(self):
        _, ca, _ = self.request("GET", "/api/v1/ssh/ca", self.alice_token)
        project, environment = self.ssh_environment("ssh-certs")
        base = "/api/v1/environments/" + environment["id"] + "/ssh"
        certificates = base + "/certificates"
        _, config, config_headers = self.request(
            "POST", base, self.alice_token,
            {"host": "10.20.40.10", "port": 22, "username": "deploy"}, expected=201)

        _, empty, _ = self.request("GET", certificates, self.alice_token)
        self.assertEqual(empty["items"], [])

        _, issued, headers = self.request(
            "POST", certificates, self.alice_token, {"public_key": ca["public_key"]},
            expected=201)
        self.assertTrue(issued["certificate"].startswith("ssh-ed25519-cert-v01@openssh.com "))
        self.assertEqual(issued["ca_public_key"], ca["public_key"])
        self.assertEqual(issued["host"], "10.20.40.10")
        self.assertEqual(issued["port"], 22)
        self.assertEqual(issued["username"], "deploy")
        self.assertEqual(issued["ttl_seconds"], 600)
        self.assertEqual(issued["principal"], "deploy")
        self.assertIn(":user:", issued["key_id"])
        self.assertIn("expires_at", issued)
        self.assertEqual(headers["Location"],
                         certificates + "/" + issued["id"])
        self.assertNotIn("issued_by_token_id", issued)
        self.assertNotIn("request_id", issued)

        _, page, _ = self.request("GET", certificates, self.alice_token)
        self.assertEqual(len(page["items"]), 1)
        self.assertNotIn("certificate", page["items"][0])
        self.assertEqual(page["items"][0]["serial"], issued["serial"])

        self.request("POST", certificates, self.alice_token,
                     {"public_key": "ssh-rsa AAAAB3NzaC1yc2E="}, expected=400)
        self.request("POST", certificates, self.alice_token,
                     {"public_key": ca["public_key"], "ttl_seconds": 0}, expected=400)
        self.request("POST", certificates, self.alice_token,
                     {"public_key": ca["public_key"], "ttl_seconds": 1801}, expected=400)
        self.request("POST", certificates, self.bob_token,
                     {"public_key": ca["public_key"]}, expected=404)

        # Agent tokens may read configuration, read the CA and issue
        # certificates with project.read, but cannot write configuration.
        _, account, _ = self.request(
            "POST", "/api/v1/service-accounts", self.admin_token,
            {"name": "ssh-" + uuid.uuid4().hex[:12]}, expected=201, declared=False)
        self.request("POST", "/api/v1/projects/" + project["id"] + "/grants",
                     self.alice_token,
                     {"subject_type": "service_account", "subject_id": account["id"],
                      "role": "viewer"}, expected=201)
        _, agent, _ = self.request(
            "POST", "/api/v1/service-accounts/" + account["id"] + "/tokens",
            self.admin_token,
            {"name": "ssh-reader", "scopes": ["project.read"],
             "project_ids": [project["id"]], "expires_in_days": 1},
            expected=201, declared=False)
        agent_token = agent["access_token"]

        self.request("GET", "/api/v1/ssh/ca", agent_token)
        _, agent_config, _ = self.request("GET", base, agent_token)
        self.assertEqual(agent_config["host"], "10.20.40.10")
        _, agent_issued, _ = self.request(
            "POST", certificates, agent_token, {"public_key": ca["public_key"]},
            expected=201)
        self.assertIn(":service_account:" + account["id"] + ":", agent_issued["key_id"])
        self.request("POST", base, agent_token,
                     {"host": "10.20.40.11", "username": "agent"}, expected=403)
        self.request("PATCH", base, agent_token, {"host": "10.20.40.12"},
                     headers={"If-Match": config_headers["ETag"]}, expected=403)
        self.request("DELETE", base, agent_token,
                     headers={"If-Match": config_headers["ETag"]}, expected=403)

        _, disabled, disabled_headers = self.request(
            "PATCH", base, self.alice_token, {"enabled": False},
            headers={"If-Match": config_headers["ETag"]}, expected=200)
        self.assertFalse(disabled["enabled"])
        self.request("POST", certificates, self.alice_token,
                     {"public_key": ca["public_key"]}, expected=409)
        self.request("PATCH", base, self.alice_token, {"enabled": True},
                     headers={"If-Match": disabled_headers["ETag"]}, expected=200)

        _, certificate_page, _ = self.request(
            "GET", "/api/v1/audit?action=SshCertificateIssued", self.admin_token)
        self.assertTrue(certificate_page["items"])

        self.request("DELETE", base, self.alice_token,
                     headers={"If-Match": config_headers["ETag"]}, expected=409)
        _, current, current_headers = self.request("GET", base, self.alice_token)
        self.assertEqual(current["version"], 3)
        self.request("DELETE", base, self.alice_token,
                     headers={"If-Match": current_headers["ETag"]}, expected=204)
        self.request("GET", base, self.alice_token, expected=404)
        self.request("POST", certificates, self.alice_token,
                     {"public_key": ca["public_key"]}, expected=409)
