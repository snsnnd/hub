import json
import os
import sqlite3
import subprocess
import uuid


class DeploymentTests(object):
    DEPLOY = {
        "version": 1,
        "steps": [{"executable": "true", "args": []}],
        "health_check": {"executable": "true", "args": [], "timeout_seconds": 30},
    }

    def deployment_repository(self, name, pipeline, deploy=None):
        project = self.new_project()
        _, repository, _ = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/repositories", self.alice_token,
            {"slug": name + "-" + uuid.uuid4().hex[:8], "name": name}, expected=201)
        head = self.commit_text(repository, ".hub/pipeline.json", json.dumps(pipeline))
        head = self.commit_text(repository, ".hub/deploy.json",
                                json.dumps(deploy or self.DEPLOY), expected=head)
        return project, repository, head

    def run_runner_once(self, token):
        environment = dict(os.environ)
        environment.update({"HOME": str(self.root / "home"), "GIT_TERMINAL_PROMPT": "0"})
        completed = subprocess.run(
            [str(self.options.runner), "--server", self.base_url, "--token", token, "--once",
             "--work-dir", str(self.root / "deploy-runner-work")],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=self.root, env=environment, timeout=150)
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)

    def build_and_publish(self, repository, head, runner, label):
        jobs = "/api/v1/repositories/" + repository["id"] + "/jobs"
        _, job, _ = self.request("POST", jobs, self.alice_token, {"commit_oid": head},
                                 expected=201)
        self.run_runner_once(runner["access_token"])
        _, finished, _ = self.request("GET", "/api/v1/jobs/" + job["id"], self.alice_token)
        self.assertEqual(finished["state"], "succeeded", finished)
        _, release, _ = self.request(
            "POST", "/api/v1/repositories/" + repository["id"] + "/releases", self.alice_token,
            {"build_job_id": job["id"], "version_label": label}, expected=201)
        return job, release

    def test_29_release_environment_and_real_deploy(self):
        if self.options.runner is None:
            self.skipTest("hub-runner binary was not provided")
        pipeline = {"version": 1,
                    "steps": [{"executable": "sh",
                               "args": ["-c", "mkdir -p dist && printf deployed > dist/out.txt"]}],
                    "artifact_paths": ["dist"]}
        project, repository, head = self.deployment_repository("deploy-real", pipeline)
        build_runner = self.new_runner()
        deploy_runner = self.new_runner(platform="linux-x64", labels={"pool": "prod"})
        _, release = self.build_and_publish(repository, head, build_runner, "v1")
        self.assertEqual(release["state"], "published")
        self.assertEqual(len(release["artifacts"]), 1)
        self.assertEqual(release["manifest"]["version_label"], "v1")

        _, environment, headers = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/environments", self.alice_token,
            {"slug": "prod", "name": "Production", "target_platform": "linux-x64",
             "target_labels": {"pool": "prod"}}, expected=201)
        self.assertEqual(headers["ETag"], '"v1"')
        self.assertEqual(headers["Location"], "/api/v1/environments/" + environment["id"])
        self.assertEqual(environment["state"], "active")
        self.assertEqual(environment["target_labels"], {"pool": "prod"})

        _, deployments, _ = self.request(
            "GET", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token)
        self.assertEqual(deployments["items"], [])
        _, deployment, headers = self.request(
            "POST", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token, {"release_id": release["id"]}, expected=201)
        self.assertEqual(deployment["state"], "queued")
        self.assertEqual(headers["ETag"], '"v1"')
        self.assertEqual(headers["Location"], "/api/v1/deployments/" + deployment["id"])

        self.run_runner_once(deploy_runner["access_token"])
        _, finished, headers = self.request(
            "GET", "/api/v1/deployments/" + deployment["id"], self.alice_token)
        self.assertEqual(finished["state"], "succeeded", finished)
        self.assertEqual(headers["ETag"], '"v4"')
        self.assertTrue(any(event["type"] == "succeeded" for event in finished["events"]))
        _, current, _ = self.request(
            "GET", "/api/v1/environments/" + environment["id"], self.alice_token)
        self.assertEqual(current["current_release_id"], release["id"])
        self.assertIsNone(current["previous_release_id"])

        # A failing health check fails the deploy job and keeps the current release.
        failing = dict(self.DEPLOY)
        failing["health_check"] = {"executable": "sh", "args": ["-c", "exit 7"],
                                   "timeout_seconds": 30}
        head2 = self.commit_text(repository, ".hub/deploy.json", json.dumps(failing),
                                 expected=head)
        _, release2 = self.build_and_publish(repository, head2, build_runner, "v2")
        _, failing_deployment, _ = self.request(
            "POST", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token, {"release_id": release2["id"]}, expected=201)
        self.run_runner_once(deploy_runner["access_token"])
        _, failed, _ = self.request(
            "GET", "/api/v1/deployments/" + failing_deployment["id"], self.alice_token)
        self.assertEqual(failed["state"], "failed", failed)
        self.assertEqual(failed["error_code"], "HEALTH_CHECK_FAILED")
        _, failed_job, _ = self.request("GET", "/api/v1/jobs/" + failed["job_id"], self.alice_token)
        self.assertEqual(failed_job["error_code"], "HEALTH_CHECK_FAILED")
        _, still, _ = self.request(
            "GET", "/api/v1/environments/" + environment["id"], self.alice_token)
        self.assertEqual(still["current_release_id"], release["id"])

    def test_30_deployment_lifecycle_and_reconcile(self):
        pipeline = {"version": 1, "steps": [{"executable": "true"}],
                    "artifact_paths": ["dist"]}
        project, repository, head = self.deployment_repository("deploy-life", pipeline)
        build_runner = self.new_runner()
        jobs = "/api/v1/repositories/" + repository["id"] + "/jobs"

        def build(label):
            _, job, _ = self.request("POST", jobs, self.alice_token, {"commit_oid": head},
                                     expected=201)
            _, claimed, _ = self.request("POST", "/api/v1/runner/claim",
                                          build_runner["access_token"], expected=200)
            self.assertEqual(claimed["id"], job["id"])
            attempt = claimed["attempt_detail"]
            fence = {"X-Fencing-Token": str(attempt["fencing_token"])}
            prefix = "/api/v1/runner/attempts/" + attempt["id"]
            self.request("POST", prefix + "/start", build_runner["access_token"], headers=fence,
                         expected=204)
            self.request("POST", prefix + "/artifacts", build_runner["access_token"],
                         raw=("artifact-" + label).encode(), expected=201,
                         headers=dict(fence, **{"Content-Type": "application/octet-stream",
                                                "X-Artifact-Name": "dist/out.txt"}))
            self.request("POST", prefix + "/result", build_runner["access_token"],
                         {"state": "succeeded", "exit_code": 0}, headers=fence, expected=204)
            _, release, _ = self.request(
                "POST", "/api/v1/repositories/" + repository["id"] + "/releases",
                self.alice_token, {"build_job_id": job["id"], "version_label": label},
                expected=201)
            return job, release

        _, release1 = build("v1")
        _, release2 = build("v2")
        _, environment, env_headers = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/environments", self.alice_token,
            {"slug": "staging", "name": "Staging"}, expected=201)

        # Environment ACL, CAS and OpenAPI-declared errors.
        self.request("GET", "/api/v1/environments/" + environment["id"], self.bob_token,
                     expected=404)
        self.request("POST", "/api/v1/projects/" + project["id"] + "/environments",
                     self.bob_token, {"slug": "stolen", "name": "Stolen"}, expected=404)
        self.request("PATCH", "/api/v1/environments/" + environment["id"], self.alice_token,
                     {"name": "Stale"}, expected=428)
        self.request("PATCH", "/api/v1/environments/" + environment["id"], self.alice_token,
                     {"name": "Stale"}, headers={"If-Match": '"v1"'}, expected=200)
        self.request("PATCH", "/api/v1/environments/" + environment["id"], self.alice_token,
                     {"name": "Conflict"}, headers={"If-Match": '"v1"'}, expected=409)
        self.request("PATCH", "/api/v1/environments/" + environment["id"], self.alice_token,
                     {"state": "unknown"}, headers={"If-Match": '"v2"'}, expected=400)
        self.request("POST", "/api/v1/repositories/" + repository["id"] + "/releases",
                     self.alice_token, {"build_job_id": release1["build_job_id"],
                                        "version_label": "v1"}, expected=409)

        # Manual claim/result path for a successful deploy.
        runner = self.new_runner()
        _, deployment, _ = self.request(
            "POST", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token, {"release_id": release1["id"]}, expected=201)
        _, claimed, _ = self.request("POST", "/api/v1/runner/claim", runner["access_token"],
                                     expected=200)
        self.assertEqual(claimed["id"], deployment["job_id"])
        attempt = claimed["attempt_detail"]
        fence = {"X-Fencing-Token": str(attempt["fencing_token"])}
        prefix = "/api/v1/runner/attempts/" + attempt["id"]
        self.request("POST", prefix + "/start", runner["access_token"], headers=fence, expected=204)
        self.request("POST", prefix + "/result", runner["access_token"],
                     {"state": "succeeded", "exit_code": 0}, headers=fence, expected=204)
        _, current, _ = self.request("GET", "/api/v1/environments/" + environment["id"],
                                      self.alice_token)
        self.assertEqual(current["current_release_id"], release1["id"])

        # A deploy whose lease expires becomes unknown and blocks new deployments.
        _, unknown, _ = self.request(
            "POST", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token, {"release_id": release2["id"]}, expected=201)
        _, claimed, _ = self.request("POST", "/api/v1/runner/claim", runner["access_token"],
                                     expected=200)
        self.assertEqual(claimed["id"], unknown["job_id"])
        with sqlite3.connect(self.data_dir / "db" / "hub.db", timeout=5) as database:
            database.execute("UPDATE job_attempts SET lease_expires_at=1 WHERE id=?",
                             (claimed["attempt_detail"]["id"],))
        sweeper = self.new_runner()
        self.request("POST", "/api/v1/runner/claim", sweeper["access_token"],
                     expected=(200, 204))
        _, unknown, headers = self.request("GET", "/api/v1/deployments/" + unknown["id"],
                                           self.alice_token)
        self.assertEqual(unknown["state"], "unknown")
        self.assertEqual(unknown["error_code"], "LEASE_EXPIRED")
        _, blocked, _ = self.request("GET", "/api/v1/environments/" + environment["id"],
                                      self.alice_token)
        self.assertEqual(blocked["state"], "unknown")
        self.request("POST", "/api/v1/environments/" + environment["id"] + "/deployments",
                     self.alice_token, {"release_id": release2["id"]}, expected=409)
        self.request("POST", "/api/v1/deployments/" + unknown["id"] + "/reconcile",
                     self.alice_token, {"observed": "failed"}, expected=428)
        self.request("POST", "/api/v1/deployments/" + unknown["id"] + "/reconcile",
                     self.alice_token, {"observed": "failed"},
                     headers={"If-Match": headers["ETag"]}, expected=200)
        _, resolved, _ = self.request("GET", "/api/v1/environments/" + environment["id"],
                                       self.alice_token)
        self.assertEqual(resolved["state"], "active")
        self.assertEqual(resolved["current_release_id"], release1["id"])
        self.request("POST", "/api/v1/deployments/" + unknown["id"] + "/reconcile",
                     self.alice_token, {"observed": "succeeded"},
                     headers={"If-Match": '"v3"'}, expected=409)

        # Rollback is CAS-guarded and only switches after the new deployment succeeds.
        _, second, _ = self.request(
            "POST", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token, {"release_id": release2["id"]}, expected=201)
        _, claimed, _ = self.request("POST", "/api/v1/runner/claim", runner["access_token"],
                                     expected=200)
        attempt = claimed["attempt_detail"]
        fence = {"X-Fencing-Token": str(attempt["fencing_token"])}
        prefix = "/api/v1/runner/attempts/" + attempt["id"]
        self.request("POST", prefix + "/start", runner["access_token"], headers=fence, expected=204)
        self.request("POST", prefix + "/result", runner["access_token"],
                     {"state": "succeeded", "exit_code": 0}, headers=fence, expected=204)
        _, second, second_headers = self.request("GET", "/api/v1/deployments/" + second["id"],
                                                 self.alice_token)
        self.assertEqual(second["state"], "succeeded")
        _, env_now, _ = self.request("GET", "/api/v1/environments/" + environment["id"],
                                      self.alice_token)
        self.assertEqual(env_now["current_release_id"], release2["id"])
        self.assertEqual(env_now["previous_release_id"], release1["id"])
        self.request("POST", "/api/v1/deployments/" + second["id"] + "/rollback",
                     self.alice_token, headers={"If-Match": second_headers["ETag"]},
                     expected=201)
        self.request("POST", "/api/v1/deployments/" + second["id"] + "/rollback",
                     self.alice_token, headers={"If-Match": '"v1"'}, expected=409)
        # The first rollback already produced a queued deployment; cancel it.
        _, env_queued, _ = self.request("GET", "/api/v1/environments/" + environment["id"],
                                        self.alice_token)
        self.assertEqual(env_queued["current_release_id"], release2["id"])
        _, page, _ = self.request(
            "GET", "/api/v1/environments/" + environment["id"] + "/deployments",
            self.alice_token)
        queued = next(item for item in page["items"] if item["action"] == "rollback")
        self.assertEqual(queued["release_id"], release1["id"])
        _, _, queued_headers = self.request("GET", "/api/v1/deployments/" + queued["id"],
                                            self.alice_token)
        self.request("DELETE", "/api/v1/environments/" + environment["id"], self.alice_token,
                     headers={"If-Match": env_headers["ETag"]}, expected=409)
        _, canceled, _ = self.request(
            "POST", "/api/v1/deployments/" + queued["id"] + "/cancel", self.alice_token,
            headers={"If-Match": queued_headers["ETag"]}, expected=200)
        self.assertEqual(canceled["state"], "canceled")
        _, env_final, env_final_headers = self.request(
            "GET", "/api/v1/environments/" + environment["id"], self.alice_token)
        self.request("DELETE", "/api/v1/environments/" + environment["id"], self.alice_token,
                     headers={"If-Match": env_final_headers["ETag"]}, expected=204)
        self.request("GET", "/api/v1/environments/" + environment["id"], self.alice_token,
                     expected=404)

        # Agent mutations are forbidden even with project.read.
        _, account, _ = self.request("POST", "/api/v1/service-accounts", self.admin_token,
                                      {"name": "deploy-reader"}, expected=201)
        self.request("POST", "/api/v1/projects/" + project["id"] + "/grants", self.alice_token,
                     {"subject_type": "service_account", "subject_id": account["id"],
                      "role": "viewer"}, expected=201)
        _, agent, _ = self.request(
            "POST", "/api/v1/service-accounts/" + account["id"] + "/tokens", self.admin_token,
            {"name": "reader", "scopes": ["project.read"], "project_ids": [project["id"]],
             "expires_in_days": 1}, expected=201)
        self.request("POST", "/api/v1/projects/" + project["id"] + "/environments",
                     agent["access_token"], {"slug": "agent-env", "name": "Agent"},
                     expected=403)
        self.request("GET", "/api/v1/releases/" + release1["id"], self.alice_token)
