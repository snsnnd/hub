import json
import os
import sqlite3
import subprocess
import urllib.request
import uuid


class JobTests(object):
    def commit_text(self, repository, path, text, expected=None):
        body = {
            "branch": "refs/heads/main",
            "expected_head_oid": expected,
            "message": "seed " + path,
            "changes": [{"op": "upsert", "path": path, "text": text}],
        }
        _, receipt, _ = self.request(
            "POST", "/api/v1/repositories/" + repository["id"] + "/commits", self.alice_token,
            body, expected=201)
        return receipt["commit_oid"]

    def new_job_repository(self, name, pipeline):
        project = self.new_project()
        _, repository, _ = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/repositories", self.alice_token,
            {"slug": name + "-" + uuid.uuid4().hex[:8], "name": name}, expected=201)
        oid = self.commit_text(repository, ".hub/pipeline.json", json.dumps(pipeline))
        return repository, oid

    def new_runner(self, **capabilities):
        body = {"name": "runner-" + uuid.uuid4().hex[:12]}
        body.update(capabilities)
        _, created, _ = self.request(
            "POST", "/api/v1/runners", self.admin_token, body, expected=201)
        return created

    def test_22_jobs(self):
        pipeline = {"version": 1, "steps": [{"executable": "sh", "args": ["-c", "exit 0"]}],
                    "artifact_paths": ["dist"]}
        repository, oid = self.new_job_repository("jobs", pipeline)
        jobs_route = "/api/v1/repositories/" + repository["id"] + "/jobs"

        runner = self.new_runner()
        self.assertTrue(runner["access_token"].startswith("hub_runner_"))
        self.assertEqual(runner["token_type"], "Bearer")

        bad_oid = self.commit_text(repository, ".hub/bad.json", '{"version":2,"steps":[]}',
                                   expected=oid)
        self.request("POST", jobs_route, self.alice_token,
                     {"commit_oid": bad_oid, "pipeline_path": ".hub/bad.json"},
                     expected=400, declared=False)
        self.request("POST", jobs_route, self.alice_token,
                     {"commit_oid": oid, "pipeline_path": "../pipeline.json"},
                     expected=400, declared=False)
        self.request("POST", jobs_route, self.alice_token,
                     {"commit_oid": "a" * 40}, expected=404, declared=False)

        _, job, _ = self.request("POST", jobs_route, self.alice_token, {"commit_oid": oid},
                                 expected=201, declared=False)
        self.assertEqual(job["state"], "queued")
        self.request("GET", "/api/v1/jobs/" + job["id"], self.alice_token, declared=False)
        self.request("GET", "/api/v1/jobs/" + job["id"], self.bob_token, expected=404,
                     declared=False)
        self.request("GET", jobs_route, self.alice_token, declared=False)
        self.request("GET", "/api/v1/jobs/" + job["id"], runner["access_token"],
                     expected=403, declared=False)
        self.request("POST", "/api/v1/runner/claim", self.alice_token, expected=401,
                     declared=False)

        _, claimed, _ = self.request("POST", "/api/v1/runner/claim", runner["access_token"],
                                     expected=200, declared=False)
        fencing = claimed["attempt_detail"]["fencing_token"]
        attempt = claimed["attempt_detail"]["id"]
        self.assertEqual(claimed["id"], job["id"])
        self.assertEqual(json.loads(claimed["pipeline_json"])["version"], 1)
        self.request("POST", "/api/v1/runner/claim", runner["access_token"], expected=204,
                     declared=False)
        self.request("POST", "/api/v1/runner/attempts/" + attempt + "/start",
                     runner["access_token"], headers={"X-Fencing-Token": str(fencing + 1)},
                     expected=409, declared=False)
        self.request("POST", "/api/v1/runner/attempts/" + attempt + "/start",
                     runner["access_token"], headers={"X-Fencing-Token": str(fencing)},
                     expected=204, declared=False)

        self.request("POST", "/api/v1/runner/attempts/" + attempt + "/logs",
                     runner["access_token"], {"sequence": 1, "stream": "stdout", "text": "line\n"},
                     headers={"X-Fencing-Token": str(fencing)}, expected=204, declared=False)
        _, logs, _ = self.request("GET", "/api/v1/jobs/" + job["id"] + "/logs", self.alice_token,
                                  declared=False)
        self.assertEqual(logs["items"][0]["text"], "line\n")

        _, artifact, _ = self.request(
            "POST", "/api/v1/runner/attempts/" + attempt + "/artifacts", runner["access_token"],
            raw=b"artifact-bytes", expected=201, declared=False,
            headers={"Content-Type": "application/octet-stream",
                     "X-Fencing-Token": str(fencing), "X-Artifact-Name": "dist/out.txt"})
        self.assertEqual(artifact["name"], "dist/out.txt")
        _, artifacts, _ = self.request("GET", "/api/v1/jobs/" + job["id"] + "/artifacts",
                                       self.alice_token, declared=False)
        self.assertEqual(artifacts["items"][0]["id"], artifact["id"])
        request = urllib.request.Request(
            self.base_url + "/api/v1/artifacts/" + artifact["id"] + "/content",
            headers={"Authorization": "Bearer " + self.alice_token})
        with urllib.request.urlopen(request, timeout=15) as response:
            self.assertEqual(response.read(), b"artifact-bytes")

        self.request("POST", "/api/v1/runner/attempts/" + attempt + "/result",
                     runner["access_token"],
                     {"state": "succeeded", "exit_code": 0},
                     headers={"X-Fencing-Token": str(fencing + 1)}, expected=409, declared=False)
        self.request("POST", "/api/v1/runner/attempts/" + attempt + "/result",
                     runner["access_token"],
                     {"state": "succeeded", "exit_code": 0},
                     headers={"X-Fencing-Token": str(fencing)}, expected=204, declared=False)
        _, finished, _ = self.request("GET", "/api/v1/jobs/" + job["id"], self.alice_token,
                                      declared=False)
        self.assertEqual(finished["state"], "succeeded")

    def test_23_runner_executes_build(self):
        if self.options.runner is None:
            self.skipTest("hub-runner binary was not provided")
        pipeline = {
            "version": 1,
            "steps": [{"executable": "sh",
                       "args": ["-c", "mkdir -p dist && printf built > dist/out.txt"],
                       "timeout_seconds": 60}],
            "artifact_paths": ["dist"],
        }
        repository, oid = self.new_job_repository("runner-build", pipeline)
        runner = self.new_runner()
        _, job, _ = self.request(
            "POST", "/api/v1/repositories/" + repository["id"] + "/jobs", self.alice_token,
            {"commit_oid": oid}, expected=201, declared=False)
        environment = dict(os.environ)
        environment.update({"HOME": str(self.root / "home"), "GIT_TERMINAL_PROMPT": "0"})
        completed = subprocess.run(
            [str(self.options.runner), "--server", self.base_url,
             "--token", runner["access_token"], "--once",
             "--work-dir", str(self.root / "runner-work")],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=self.root, env=environment, timeout=150)
        self.assertEqual(completed.returncode, 0,
                         completed.stdout + completed.stderr)
        _, finished, _ = self.request("GET", "/api/v1/jobs/" + job["id"], self.alice_token,
                                      declared=False)
        self.assertEqual(finished["state"], "succeeded", finished)
        _, logs, _ = self.request("GET", "/api/v1/jobs/" + job["id"] + "/logs", self.alice_token,
                                  declared=False)
        self.assertTrue(any(entry["stream"] == "system" for entry in logs["items"]))
        _, artifacts, _ = self.request("GET", "/api/v1/jobs/" + job["id"] + "/artifacts",
                                       self.alice_token, declared=False)
        names = [item["name"] for item in artifacts["items"]]
        self.assertIn("dist/out.txt", names)
        artifact = artifacts["items"][names.index("dist/out.txt")]
        request = urllib.request.Request(
            self.base_url + "/api/v1/artifacts/" + artifact["id"] + "/content",
            headers={"Authorization": "Bearer " + self.alice_token})
        with urllib.request.urlopen(request, timeout=15) as response:
            self.assertEqual(response.read(), b"built")

    def test_28_runner_management(self):
        from concurrent.futures import ThreadPoolExecutor

        pipeline = {"version": 1, "steps": [{"executable": "true"}], "platform": "lifecycle"}
        repository, oid = self.new_job_repository("runner-lifecycle", pipeline)
        jobs = "/api/v1/repositories/" + repository["id"] + "/jobs"
        runner = self.new_runner(platform="lifecycle", labels={"pool": "old"})
        route = "/api/v1/runners/" + runner["id"]
        _, account, _ = self.request("POST", "/api/v1/service-accounts", self.admin_token,
                                      {"name": "runner-manager-agent"}, expected=201)
        self.request("POST", "/api/v1/projects/" + repository["project_id"] + "/grants", self.alice_token,
                     {"subject_type": "service_account", "subject_id": account["id"], "role": "viewer"},
                     expected=201)
        _, agent, _ = self.request("POST", "/api/v1/service-accounts/" + account["id"] + "/tokens",
                                    self.admin_token, {"name": "reader", "scopes": ["project.read"],
                                                      "project_ids": [repository["project_id"]],
                                                      "expires_in_days": 1}, expected=201)
        for credential in (self.alice_token, agent["access_token"], runner["access_token"]):
            self.request("GET", route, credential, expected=403)
            self.request("PATCH", route, credential, {"name": "forbidden"},
                         headers={"If-Match": '"v1"'}, expected=403)
            self.request("POST", route + "/credentials/rotate", credential,
                         headers={"If-Match": '"v1"'}, expected=403)
            self.request("GET", route + "/attempts", credential, expected=403)
        _, _, headers = self.request("GET", route, self.admin_token)
        self.assertEqual(headers["ETag"], '"v1"')
        self.request("PATCH", route, self.admin_token, {"name": "rename"}, expected=428)
        invalid = ({}, {"name": ""}, {"platform": "bad platform"}, {"labels": []},
                   {"labels": {"key": 3}}, {"max_concurrency": 0}, {"max_concurrency": 65},
                   {"max_concurrency": True}, {"max_concurrency": 1.5}, {"status": "busy"}, {"version": 2})
        for body in invalid:
            self.request("PATCH", route, self.admin_token, body,
                         headers={"If-Match": headers["ETag"]}, expected=400)
        _, updated, headers = self.request("PATCH", route, self.admin_token,
                                           {"name": "renamed", "platform": "lifecycle", "labels": {"pool": "new"},
                                            "max_concurrency": 1, "status": "ready"},
                                           headers={"If-Match": headers["ETag"]})
        self.assertEqual((updated["name"], updated["labels"], updated["version"]),
                         ("renamed", {"pool": "new"}, 2))
        self.request("PATCH", route, self.admin_token, {"status": "disabled"},
                     headers={"If-Match": '"v1"'}, expected=409)
        for _ in range(3):
            self.request("POST", jobs, self.alice_token, {"commit_oid": oid}, expected=201)

        def claim(_):
            return self.request("POST", "/api/v1/runner/claim", runner["access_token"], expected=(200, 204))

        with ThreadPoolExecutor(max_workers=2) as executor:
            results = list(executor.map(claim, range(2)))
        self.assertEqual(sorted(result[0] for result in results), [200, 204])
        first = next(result[1] for result in results if result[0] == 200)
        _, _, headers = self.request("PATCH", route, self.admin_token, {"max_concurrency": 2},
                                     headers={"If-Match": headers["ETag"]})
        _, second, _ = self.request("POST", "/api/v1/runner/claim", runner["access_token"])
        self.request("POST", "/api/v1/runner/claim", runner["access_token"], expected=204)
        _, page, _ = self.request("GET", route + "/attempts?limit=1", self.admin_token)
        self.assertEqual(len(page["items"]), 1)
        self.assertTrue(page["next_cursor"])
        _, tail, _ = self.request("GET", route + "/attempts?limit=1&cursor=" + page["next_cursor"], self.admin_token)
        self.assertEqual(len(tail["items"]), 1)
        self.assertNotEqual(page["items"][0]["id"], tail["items"][0]["id"])
        _, _, headers = self.request("PATCH", route, self.admin_token, {"max_concurrency": 1, "status": "draining"},
                                     headers={"If-Match": headers["ETag"]})
        self.request("POST", "/api/v1/runner/claim", runner["access_token"], expected=204)
        first_attempt = first["attempt_detail"]
        first_prefix = "/api/v1/runner/attempts/" + first_attempt["id"]
        fence = {"X-Fencing-Token": str(first_attempt["fencing_token"])}
        self.request("POST", first_prefix + "/start", runner["access_token"], headers=fence, expected=204)
        self.request("POST", first_prefix + "/heartbeat", runner["access_token"], headers=fence)
        self.request("POST", route + "/credentials/rotate", self.admin_token, expected=428)
        self.request("POST", route + "/credentials/rotate", self.admin_token,
                     headers={"If-Match": '"v1"'}, expected=409)
        _, rotated, headers = self.request("POST", route + "/credentials/rotate", self.admin_token,
                                           headers={"If-Match": headers["ETag"]})
        self.assertEqual(headers["Cache-Control"], "no-store")
        self.assertNotEqual(rotated["access_token"], runner["access_token"])
        self.assertEqual(rotated["status"], "draining")
        self.request("POST", first_prefix + "/heartbeat", runner["access_token"], headers=fence, expected=401)
        self.request("POST", first_prefix + "/result", rotated["access_token"],
                     {"state": "succeeded", "exit_code": 0}, headers=fence, expected=204)
        _, _, headers = self.request("PATCH", route, self.admin_token, {"status": "disabled"},
                                     headers={"If-Match": headers["ETag"]})
        self.request("POST", "/api/v1/runner/claim", rotated["access_token"], expected=401)
        _, disabled_rotation, headers = self.request("POST", route + "/credentials/rotate", self.admin_token,
                                                     headers={"If-Match": headers["ETag"]})
        self.request("POST", "/api/v1/runner/claim", disabled_rotation["access_token"], expected=401)
        _, _, headers = self.request("PATCH", route, self.admin_token, {"status": "ready"},
                                     headers={"If-Match": headers["ETag"]})
        self.request("POST", "/api/v1/runner/claim", rotated["access_token"], expected=401)
        second_attempt = second["attempt_detail"]
        second_prefix = "/api/v1/runner/attempts/" + second_attempt["id"]
        fence = {"X-Fencing-Token": str(second_attempt["fencing_token"])}
        self.request("POST", second_prefix + "/start", disabled_rotation["access_token"], headers=fence, expected=204)
        self.request("POST", second_prefix + "/result", disabled_rotation["access_token"],
                     {"state": "succeeded", "exit_code": 0}, headers=fence, expected=204)
        _, empty, _ = self.request("GET", route + "/attempts", self.admin_token)
        self.assertEqual(empty["items"], [])
        self.request("POST", "/api/v1/runner/claim", disabled_rotation["access_token"])
        _, metadata, current_headers = self.request("GET", route, self.admin_token)
        self.assertNotIn("access_token", metadata)
        self.assertEqual(current_headers["ETag"], headers["ETag"])

    def test_25_agent_jobs(self):
        pipeline = {"version": 1, "steps": [{"executable": "true"}],
                    "platform": "agent-job-test"}
        repository, oid = self.new_job_repository("agent-jobs", pipeline)
        rid, pid = repository["id"], repository["project_id"]
        jobs = "/api/v1/repositories/" + rid + "/jobs"
        _, sibling, _ = self.request(
            "POST", "/api/v1/projects/" + pid + "/repositories", self.alice_token,
            {"slug": "sibling-" + uuid.uuid4().hex[:8], "name": "Sibling"}, expected=201)
        _, account, _ = self.request("POST", "/api/v1/service-accounts", self.admin_token,
                                      {"name": "job-agent-" + uuid.uuid4().hex[:8]}, expected=201)
        grants = "/api/v1/projects/" + pid + "/grants"
        _, grant, _ = self.request("POST", grants, self.alice_token,
                                   {"subject_type": "service_account", "subject_id": account["id"],
                                    "role": "developer"}, expected=201)
        tokens = "/api/v1/service-accounts/" + account["id"] + "/tokens"
        scopes = ["repository.read", "job.read", "job.run", "job.cancel", "artifact.read"]

        def issue(selected, repositories=None, projects=None, expected=201):
            return self.request("POST", tokens, self.admin_token,
                                {"name": "job-token", "scopes": selected,
                                 "repository_ids": repositories or [], "project_ids": projects or [],
                                 "expires_in_days": 1}, expected=expected)[1]

        created = issue(scopes, [rid])
        token = created["access_token"]
        _, human, _ = self.request("POST", jobs, self.alice_token, {"commit_oid": oid}, expected=201)
        self.assertEqual(human["actor"]["kind"], "user")
        self.assertEqual(human["actor"]["id"], human["actor_id"])
        self.request("POST", "/api/v1/jobs/" + human["id"] + "/cancel", token, expected=404)
        self.request("POST", "/api/v1/jobs/" + human["id"] + "/cancel", self.alice_token)
        self.request("POST", jobs, token, {"commit_oid": oid, "actor": {"kind": "user", "id": human["actor_id"]}}, expected=400)
        _, job, _ = self.request("POST", jobs, token, {"commit_oid": oid}, expected=201)
        self.assertEqual(job["actor"], {"kind": "service_account", "id": account["id"]})
        self.assertEqual(job["actor_id"], "service_account:" + account["id"])
        route = "/api/v1/jobs/" + job["id"]
        _, listed, _ = self.request("GET", jobs, token)
        self.assertIn(job["id"], [item["id"] for item in listed["items"]])
        _, fetched, _ = self.request("GET", route, token)
        self.assertEqual(fetched["actor"], job["actor"])
        reader = issue(["repository.read", "job.read"], projects=[pid])["access_token"]
        self.request("GET", route, reader)
        self.request("POST", route + "/cancel", reader, expected=404)
        self.request("GET", route + "/artifacts", reader, expected=404)
        for selected in (["repository.read", "repository.write"], ["job.read", "job.run"]):
            limited = issue(selected, [rid])["access_token"]
            self.request("GET", route, limited, expected=404)
            self.request("POST", jobs, limited, {"commit_oid": oid}, expected=404)
        for scope in ("job.run", "job.cancel"):
            issue([scope], projects=[pid], expected=400)
        mixed = issue(scopes, [sibling["id"]], [pid])["access_token"]
        self.request("GET", route, mixed)
        self.request("POST", jobs, mixed, {"commit_oid": oid}, expected=404)
        self.request("POST", route + "/cancel", mixed, expected=404)

        runner = self.new_runner(platform="agent-job-test")
        _, claimed, _ = self.request("POST", "/api/v1/runner/claim", runner["access_token"])
        self.assertEqual(claimed["id"], job["id"])
        self.assertEqual(claimed["actor"], job["actor"])
        attempt = "/api/v1/runner/attempts/" + claimed["attempt_detail"]["id"]
        headers = {"X-Fencing-Token": str(claimed["attempt_detail"]["fencing_token"])}
        self.request("POST", "/api/v1/runner/claim", token, expected=401)
        for action, body in (("start", None), ("heartbeat", None),
                             ("logs", {"sequence": 1, "stream": "stdout", "text": "x"}),
                             ("result", {"state": "succeeded", "exit_code": 0})):
            self.request("POST", attempt + "/" + action, token, body,
                         headers=headers, expected=401)
        self.request("GET", attempt + "/source", token, expected=401)
        self.request("POST", "/api/v1/runners", token, {"name": "forbidden"}, expected=403)
        self.request("GET", route, runner["access_token"], expected=403)
        self.request("POST", attempt + "/start", runner["access_token"], headers=headers, expected=204)
        self.request("POST", attempt + "/logs", runner["access_token"],
                     {"sequence": 1, "stream": "stdout", "text": "agent log"},
                     headers=headers, expected=204)
        _, logs, _ = self.request("GET", route + "/logs", token)
        self.assertEqual(logs["items"][0]["text"], "agent log")
        upload_headers = dict(headers, **{"Content-Type": "application/octet-stream", "X-Artifact-Name": "out.txt"})
        self.request("POST", attempt + "/artifacts", token, raw=b"x", headers=upload_headers, expected=401)
        _, artifact, _ = self.request("POST", attempt + "/artifacts", runner["access_token"],
                                       raw=b"agent-artifact", headers=upload_headers, expected=201)
        artifact_route = "/api/v1/artifacts/" + artifact["id"]
        self.request("GET", artifact_route, token)
        self.request("GET", artifact_route, reader, expected=404)
        self.request("GET", route + "/artifacts", token)
        request = urllib.request.Request(self.base_url + artifact_route + "/content",
                                         headers={"Authorization": "Bearer " + token})
        with urllib.request.urlopen(request, timeout=15) as response:
            self.assertEqual(response.read(), b"agent-artifact")

        def deny_owner(credential, expected):
            for path in (jobs, route, route + "/logs", route + "/artifacts", artifact_route,
                         artifact_route + "/content"):
                self.request("GET", path, credential, expected=expected)
            self.request("POST", route + "/cancel", credential, expected=expected)
            self.request("POST", jobs, credential, {"commit_oid": oid}, expected=expected)

        deny_owner(issue(scopes, [sibling["id"]])["access_token"], 404)
        self.request("DELETE", "/api/v1/grants/" + grant["id"], self.alice_token,
                     headers={"If-Match": '"v' + str(grant["version"]) + '"'}, expected=204)
        deny_owner(token, 404)
        self.request("POST", grants, self.alice_token,
                     {"subject_type": "service_account", "subject_id": account["id"],
                      "role": "developer"}, expected=201)
        canceller = issue(["repository.read", "job.cancel"], [rid])["access_token"]
        _, canceled, _ = self.request("POST", route + "/cancel", canceller)
        self.assertTrue(canceled["cancel_requested"])
        _, heartbeat, _ = self.request("POST", attempt + "/heartbeat", runner["access_token"], headers=headers)
        self.assertTrue(heartbeat["cancel_requested"])
        self.request("POST", attempt + "/result", runner["access_token"],
                     {"state": "canceled", "exit_code": 0}, headers=headers, expected=204)
        self.request("DELETE", tokens + "/" + created["id"], self.admin_token, expected=204)
        deny_owner(token, 401)
        expiring = issue(scopes, [rid])
        with sqlite3.connect(self.data_dir / "db" / "hub.db", timeout=5) as database:
            database.execute("UPDATE iam_agent_tokens SET expires_at=1 WHERE id=?", (expiring["id"],))
        deny_owner(expiring["access_token"], 401)

    def test_24_runner_routing(self):
        legacy = self.new_runner()
        linux = self.new_runner(platform="linux-x64", labels={"toolchain": "gcc", "arch": "x64",
                                                             "extra": "available"})
        windows = self.new_runner(platform="windows-x64", labels={"toolchain": "msvc"})
        wrong_value = self.new_runner(platform="linux-x64", labels={"toolchain": "clang"})
        self.assertEqual(legacy["platform"], "")
        self.assertEqual(legacy["labels"], {})
        self.assertEqual(linux["platform"], "linux-x64")
        _, runners, _ = self.request("GET", "/api/v1/runners?limit=200", self.admin_token)
        listed = next(item for item in runners["items"] if item["id"] == linux["id"])
        self.assertEqual(listed["labels"], linux["labels"])
        self.assertNotIn("access_token", listed)

        for capabilities in ({"platform": None}, {"platform": 1}, {"platform": []},
                             {"platform": "linux x64"}, {"platform": "x" * 65},
                             {"labels": None}, {"labels": []}, {"labels": "gcc"},
                             {"labels": {"a": 1}}, {"labels": {"a": True}},
                             {"labels": {"a": {}}}, {"labels": {"a": ["gcc"]}},
                             {"labels": {"": "gcc"}}, {"labels": {"bad key": "gcc"}},
                             {"labels": {"a": "x\x00y"}}, {"labels": {"a": "x" * 257}},
                             {"labels": {"k" + str(i): "v" for i in range(33)}}):
            body = {"name": "invalid-" + uuid.uuid4().hex[:12]}
            body.update(capabilities)
            self.request("POST", "/api/v1/runners", self.admin_token, body, expected=400)
        self.request("POST", "/api/v1/runners", self.alice_token,
                     {"name": "forbidden-runner", "platform": "linux-x64", "labels": {}},
                     expected=403)

        base = {"version": 1, "steps": [{"executable": "true"}]}
        repository, head = self.new_job_repository("routing", base)
        route = "/api/v1/repositories/" + repository["id"] + "/jobs"
        sequence = 0

        def enqueue(**constraints):
            nonlocal head, sequence
            sequence += 1
            pipeline = dict(base, **constraints)
            path = ".hub/route-" + str(sequence) + ".json"
            head = self.commit_text(repository, path, json.dumps(pipeline), expected=head)
            _, job, _ = self.request("POST", route, self.alice_token,
                                     {"commit_oid": head, "pipeline_path": path}, expected=201)
            return job

        def claim(runner, expected=200):
            return self.request("POST", "/api/v1/runner/claim", runner["access_token"],
                                expected=expected)[1]

        def finish(runner, claimed, start=True):
            attempt = claimed["attempt_detail"]
            token = runner["access_token"]
            headers = {"X-Fencing-Token": str(attempt["fencing_token"])}
            prefix = "/api/v1/runner/attempts/" + attempt["id"]
            if start:
                self.request("POST", prefix + "/start", token, headers=headers, expected=204)
            self.request("POST", prefix + "/result", token,
                         {"state": "succeeded", "exit_code": 0}, headers=headers, expected=204)

        def status(runner, value):
            with sqlite3.connect(self.data_dir / "db" / "hub.db", timeout=5) as database:
                database.execute("UPDATE job_runners SET status=? WHERE id=?", (value, runner["id"]))

        win_job = enqueue(platform="windows-x64", labels={"toolchain": "msvc"})
        linux_job = enqueue(platform="linux-x64", labels={"toolchain": "gcc"})
        legacy_job = enqueue()
        claimed = claim(legacy)
        self.assertEqual(claimed["id"], legacy_job["id"])
        finish(legacy, claimed)
        claim(wrong_value, 204)
        claimed = claim(linux)
        self.assertEqual(claimed["id"], linux_job["id"])
        _, unchanged, _ = self.request("GET", "/api/v1/jobs/" + win_job["id"], self.alice_token)
        self.assertEqual(unchanged["state"], "queued")
        self.assertEqual(unchanged["attempt"], 0)

        status(linux, "draining")
        later = enqueue(platform="linux-x64", labels={"toolchain": "gcc", "arch": "x64"})
        claim(linux, 204)
        attempt = claimed["attempt_detail"]
        prefix = "/api/v1/runner/attempts/" + attempt["id"]
        headers = {"X-Fencing-Token": str(attempt["fencing_token"])}
        self.request("POST", prefix + "/start", linux["access_token"],
                     headers=headers, expected=204)
        _, heartbeat, _ = self.request("POST", prefix + "/heartbeat", linux["access_token"],
                                        headers=headers)
        self.assertFalse(heartbeat["cancel_requested"])
        self.request("POST", prefix + "/logs", linux["access_token"],
                     {"sequence": 1, "stream": "stdout", "text": "draining\n"},
                     headers=headers, expected=204)
        self.request("POST", prefix + "/artifacts", linux["access_token"], raw=b"drained",
                     headers=dict(headers, **{"Content-Type": "application/octet-stream",
                                              "X-Artifact-Name": "drain.txt"}), expected=201)
        finish(linux, claimed, start=False)
        status(linux, "ready")
        claimed = claim(linux)
        self.assertEqual(claimed["id"], later["id"])
        finish(linux, claimed)
        claimed = claim(windows)
        self.assertEqual(claimed["id"], win_job["id"])
        finish(windows, claimed)

        label_only = enqueue(labels={"toolchain": "gcc"})
        claim(legacy, 204)
        claimed = claim(linux)
        self.assertEqual(claimed["id"], label_only["id"])
        finish(linux, claimed)
        case_job = enqueue(platform="Linux-x64")
        claim(linux, 204)
        self.request("POST", "/api/v1/jobs/" + case_job["id"] + "/cancel", self.alice_token)
        status(linux, "disabled")
        claim(linux, 401)
        status(linux, "ready")

        invalid_constraints = ({"platform": None}, {"platform": 1}, {"platform": ""},
                               {"platform": "linux x64"}, {"labels": []}, {"labels": None},
                               {"labels": {"toolchain": 7}}, {"labels": {"a": True}},
                               {"labels": {"a": ["gcc"]}}, {"labels": {"a": "bad\nvalue"}},
                               {"labels": {"bad key": "v"}}, {"unexpected": "x"})
        for fields in invalid_constraints:
            sequence += 1
            path = ".hub/invalid-" + str(sequence) + ".json"
            head = self.commit_text(repository, path, json.dumps(dict(base, **fields)), expected=head)
            self.request("POST", route, self.alice_token,
                         {"commit_oid": head, "pipeline_path": path}, expected=400)
        for text in ('{"version":1,"steps":[{"executable":"true"}],"labels":{"a":"x","a":"y"}}',
                     '{"version":1,"steps":[{"executable":"true"}],"platform":"linux","platform":"windows"}'):
            sequence += 1
            path = ".hub/duplicate-" + str(sequence) + ".json"
            head = self.commit_text(repository, path, text, expected=head)
            self.request("POST", route, self.alice_token,
                         {"commit_oid": head, "pipeline_path": path}, expected=400)
