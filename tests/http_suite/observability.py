import concurrent.futures
import json
import sqlite3
import urllib.parse
import urllib.request
import uuid


class ObservabilityTests(object):
    def metrics(self):
        with urllib.request.urlopen(self.base_url + "/metrics", timeout=15) as response:
            self.assertEqual(response.status, 200)
            self.assertIn("text/plain", response.headers["Content-Type"])
            self.assertIn("version=0.0.4", response.headers["Content-Type"])
            uuid.UUID(response.headers["X-Request-Id"])
            output = response.read().decode("utf-8")
        self.assertEqual(self.operation("GET", "/metrics")["security"], [])
        return output

    def audit(self, **query):
        return self.request("GET", "/api/v1/audit?" + urllib.parse.urlencode(query), self.admin_token)[1]

    def json_logs(self):
        return [json.loads(line) for line in self.logs().splitlines() if line.startswith('{"timestamp":')]

    def test_19_observability(self):
        self.request("GET", "/api/v1/audit", expected=401)
        self.request("GET", "/api/v1/audit", self.alice_token, expected=403)
        for query in ("limit=0", "limit=201", "cursor=bad", "outcome=unknown", "unknown=true"):
            self.request("GET", "/api/v1/audit?" + query, self.admin_token, expected=400)
        for method in ("POST", "PATCH", "DELETE"):
            self.request(method, "/api/v1/audit", self.admin_token, expected=404, declared=False)

        _, me, _ = self.request("GET", "/api/v1/me", self.alice_token)
        route = "/api/v1/projects"
        marker = "BODY-SECRET-" + uuid.uuid4().hex
        _, project, headers = self.request("POST", route, self.alice_token,
            {"slug": "audit-" + uuid.uuid4().hex[:12], "name": marker}, expected=201,
            headers={"X-Request-Id": "untrusted-client-value"})
        self.request("POST", route, self.alice_token,
            {"slug": "safe", "name": "safe", marker: True}, expected=400)
        event = self.audit(actor=me["id"], action="ProjectCreated", outcome="success", target=project["id"])["items"]
        self.assertEqual(len(event), 1)
        self.assertEqual(event[0]["request_id"], headers["X-Request-Id"])
        self.assertNotEqual(headers["X-Request-Id"], "untrusted-client-value")
        logs = self.json_logs()
        completion = [entry for entry in logs if entry["event"] == "http.completed" and
                      entry["request_id"] == headers["X-Request-Id"]]
        self.assertEqual(len(completion), 1)
        self.assertEqual(completion[0]["actor_id"], me["id"])
        self.assertEqual(completion[0]["status"], "201")

        filters = {"actor": me["id"], "action": "ProjectCreated", "outcome": "success"}
        baseline = self.audit(limit=200, **filters)
        self.assertIsNone(baseline["next_cursor"])
        expected = [item["sequence"] for item in baseline["items"]]
        page = self.audit(limit=1, **filters)
        cursor = page["next_cursor"]
        self.assertIsNotNone(cursor)
        self.new_project()  # Must not appear in the previously established snapshot.
        seen = [item["sequence"] for item in page["items"]]
        while cursor:
            page = self.audit(limit=3, cursor=cursor, **filters)
            seen += [item["sequence"] for item in page["items"]]
            cursor = page["next_cursor"]
        self.assertEqual(seen, expected)
        first = self.audit(limit=1, **filters)
        self.request("GET", "/api/v1/audit?" + urllib.parse.urlencode({
            "cursor": first["next_cursor"], "action": "UserCreated"}), self.admin_token, expected=400)

        (self.root / "home").mkdir(exist_ok=True)
        _, repo, _ = self.request("POST", route + "/" + project["id"] + "/repositories", self.alice_token,
                                 {"slug": "audit-git", "name": "Audit Git"}, expected=201)
        boundary = "audit-" + uuid.uuid4().hex
        attachment_body = self.multipart_body(boundary, [], [("file", "private.txt", "text/plain", marker.encode())])
        _, attachment, uploaded_headers = self.request("POST", "/api/v1/repositories/" + repo["id"] + "/attachments",
            self.alice_token, raw=attachment_body,
            headers={"Content-Type": "multipart/form-data; boundary=" + boundary}, expected=201)
        attachment_audit = self.audit(action="AttachmentCreated", target=attachment["id"])["items"]
        self.assertEqual(len(attachment_audit), 1)
        self.assertEqual(attachment_audit[0]["request_id"], uploaded_headers["X-Request-Id"])
        work = self.root / "audit-work"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(work))
        (work / "README.md").write_text(marker, encoding="utf-8")
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", marker, cwd=work)
        pushed = self.git("push", "origin", "HEAD:main", cwd=work)
        self.assertNotIn('"event":', pushed.stderr)
        changed = self.audit(action="RepositoryRefsChanged", target=repo["id"])["items"]
        self.assertEqual(len(changed), 1)
        request_id = changed[0]["request_id"]
        uuid.UUID(request_id)
        self.assertTrue(any(entry["event"] == "http.completed" and entry["request_id"] == request_id
                            and entry["transport"] == "git" for entry in self.json_logs()))
        hook_file = self.data_dir / "logs" / "hooks.jsonl"
        hooks = [json.loads(line) for line in hook_file.read_text(encoding="utf-8").splitlines()]
        self.assertTrue(any(entry["event"] == "hook.succeeded" and entry["request_id"] == request_id
                            for entry in hooks))
        self.git("commit", "--amend", "-m", "rewritten", cwd=work)
        rejected = self.git("push", "--force", "origin", "HEAD:main", cwd=work, check=False)
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn("Non-fast-forward", rejected.stderr)
        self.assertNotIn('"event":', rejected.stderr)
        denial = self.audit(action="GitHookRejected", outcome="denied", target=repo["id"])["items"]
        self.assertEqual(len(denial), 1)
        uuid.UUID(denial[0]["request_id"])

        metrics = self.metrics()
        for family in ("hub_http_requests_total", "hub_http_request_duration_seconds_bucket",
                       "hub_queue_rejections_total", "hub_process_failures_total", "hub_http_inflight_requests"):
            self.assertIn(family, metrics)
        for forbidden in (me["id"], project["id"], repo["id"], request_id, marker, self.alice_token):
            self.assertNotIn(forbidden, metrics)
        audit_text = json.dumps(self.audit(limit=200))
        log_text = self.logs() + hook_file.read_text(encoding="utf-8")
        for forbidden in (marker, self.password, self.alice_token, self.admin_token, "Authorization"):
            self.assertNotIn(forbidden, log_text)
            self.assertNotIn(forbidden, audit_text)
        self.assertTrue(any(entry["event"] == "http.api_error" for entry in self.json_logs()))
        self.assertTrue(any(entry["event"] == "server.started" for entry in self.json_logs()))
        self.assertTrue(any(entry["event"] == "server.stopped" for entry in self.json_logs()))

    def test_20_observability_backpressure(self):
        # Hold a real write lock, occupy all API workers and fill the bounded
        # queue. No test-only route, timing sleep or server configuration needed.
        database = sqlite3.connect(self.data_dir / "db" / "hub.db", timeout=1)
        database.execute("BEGIN IMMEDIATE")
        executor = concurrent.futures.ThreadPoolExecutor(max_workers=150)
        try:
            def submit(index):
                return self.request("POST", "/api/v1/projects", self.alice_token,
                    {"slug": "pressure-" + uuid.uuid4().hex[:16], "name": "Backpressure"}, expected=(201, 429))[0]
            futures = [executor.submit(submit, index) for index in range(150)]
            completed, _ = concurrent.futures.wait(futures, timeout=4,
                return_when=concurrent.futures.FIRST_COMPLETED)
            self.assertTrue(completed, "Bounded queue did not reject excess work promptly")
            self.assertTrue(any(future.result() == 429 for future in completed))
            self.request("GET", "/health/live")
        finally:
            database.rollback()
            database.close()
            executor.shutdown(wait=True)
        statuses = [future.result() for future in futures]
        self.assertIn(429, statuses)
        self.assertIn(201, statuses)
        self.assertTrue(any(entry["event"] == "http.queue_rejected" for entry in self.json_logs()))
        self.assertRegex(self.metrics(), r'hub_queue_rejections_total\{queue="api"\} [1-9][0-9]*')
