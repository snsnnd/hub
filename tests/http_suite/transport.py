import http.client


class TransportTests(object):
    def test_06_input_and_unknown_routes(self):
        for body in ([], {"slug": "valid", "name": 7}, {"slug": "BadSlug", "name": "x"},
                     {"slug": "valid", "name": "x", "unexpected": True}):
            self.request("POST", "/api/v1/projects", self.alice_token, body, expected=400)
        self.request("POST", "/api/v1/projects", self.alice_token,
                     raw=b'{"slug":"x","name":', headers={"Content-Type": "application/json"}, expected=400)
        self.request("POST", "/api/v1/projects", self.alice_token,
                     raw=b'{"slug":"x","name":"a","name":"b"}',
                     headers={"Content-Type": "application/json"}, expected=400)
        self.request("POST", "/api/v1/projects", self.alice_token,
                     raw=b'{}', headers={"Content-Type": "text/plain"}, expected=415)
        self.request("POST", "/api/v1/projects", self.alice_token,
                     raw=b" " * (1024 * 1024 + 1),
                     headers={"Content-Type": "application/json"}, expected=413)
        self.request("POST", "/api/v1/projects", self.alice_token,
                     raw=(b'{"name":' + b'[' * 80 + b'0' + b']' * 80 + b'}'),
                     headers={"Content-Type": "application/json"}, expected=400)
        self.request("POST", "/api/v1/projects", self.alice_token,
                     raw=b'{"slug":"utf8","name":"\xff"}',
                     headers={"Content-Type": "application/json"}, expected=400)
        self.request("GET", "/api/v1/projects/not-a-uuid", self.alice_token, expected=400)
        self.request("GET", "/api/v1/not-implemented", expected=404, declared=False)
        self.request("POST", "/api/v1/repositories/anything/deployments",
                     self.admin_token, {}, expected=404, declared=False)

    def test_08_restart_persistence(self):
        project = self.new_project()
        self.stop_server()
        self.start_server()
        _, current, _ = self.request("GET", "/api/v1/projects/" + project["id"], self.alice_token)
        self.assertEqual(current, project)
        _, user, _ = self.request("GET", "/api/v1/me", self.admin_token)
        self.assertEqual(user["username"], "admin")

    def test_09_transport_size_rejection(self):
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=15)
        try:
            connection.putrequest("POST", "/api/v1/projects")
            connection.putheader("Content-Length", str(128 * 1024 * 1024 + 1))
            connection.putheader("Content-Type", "application/json")
            connection.putheader("Authorization", "Bearer " + self.alice_token)
            connection.endheaders()
            try:
                response = connection.getresponse()
                self.assertEqual(response.status, 413)
                response.read()
            except (ConnectionResetError, BrokenPipeError, http.client.RemoteDisconnected):
                pass
        finally:
            connection.close()
        self.request("GET", "/health/live")
        self.request("GET", "/api/v1/me", self.alice_token)
