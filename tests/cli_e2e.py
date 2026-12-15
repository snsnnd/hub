import argparse
import base64
import datetime
import json
import os
import pathlib
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import uuid


OPTIONS = None


class CliE2E(unittest.TestCase):
    process = None
    log_file = None

    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="hub-cli-")
        cls.root = pathlib.Path(cls.temporary.name)
        cls.data_dir = cls.root / "data"
        cls.spec = json.loads(OPTIONS.spec.read_text(encoding="utf-8"))
        cls.runner = cls.resolve_runner()
        cls.password = "Local-test-password-2026"
        try:
            subprocess.run(
                [str(OPTIONS.admin), "init", "--data-dir", str(cls.data_dir),
                 "--username", "admin", "--password-stdin"],
                input=cls.password + "\n", text=True, check=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                cwd=cls.root, timeout=30,
            )
            cls.ca_key = cls.root / "ssh-ca.pem"
            subprocess.run(
                [str(OPTIONS.admin), "ssh-ca", "init", "--output", str(cls.ca_key)],
                check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                cwd=cls.root, timeout=30,
            )
            cls.start_server()
            login = cls.run_cli(
                "auth", "login", "--server", cls.base_url, "--username", "admin",
                "--password-stdin", "--config", str(cls.root / "bootstrap.json"), "--json",
                input=cls.password + "\n",
            )
            cls.admin_token = json.loads(login.stdout)["access_token"]
        except Exception:
            cls.stop_server()
            print(cls.logs(), file=sys.stderr)
            cls.temporary.cleanup()
            raise

    # -- process orchestration ------------------------------------------------

    @classmethod
    def resolve_runner(cls):
        explicit = getattr(OPTIONS, "runner", None)
        if explicit is not None:
            return pathlib.Path(explicit).resolve()
        # CTest does not pass --runner to the CLI suite; use the sibling built
        # next to hub-server so deployment tests exercise the real runner.
        directory = pathlib.Path(OPTIONS.server).resolve().parent
        for name in ("hub-runner", "hub-runner.exe"):
            candidate = directory / name
            if candidate.is_file():
                return candidate
        return None

    @classmethod
    def start_server(cls):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            cls.port = listener.getsockname()[1]
        cls.base_url = "http://127.0.0.1:" + str(cls.port)
        cls.log_file = (cls.root / "server.log").open("a", encoding="utf-8")
        cls.process = subprocess.Popen(
            [str(OPTIONS.server), "--data-dir", str(cls.data_dir),
             "--host", "127.0.0.1", "--port", str(cls.port),
             "--ssh-ca-key", str(cls.ca_key)],
            stdout=cls.log_file, stderr=subprocess.STDOUT, cwd=cls.root,
        )
        deadline = time.monotonic() + 15
        waiter = threading.Event()
        while time.monotonic() < deadline:
            if cls.process.poll() is not None:
                raise RuntimeError("Server exited during startup: " + cls.logs())
            try:
                with urllib.request.urlopen(cls.base_url + "/health/ready", timeout=0.5) as response:
                    if response.status == 200:
                        return
            except (urllib.error.URLError, TimeoutError, ConnectionError):
                pass
            waiter.wait(0.05)
        raise RuntimeError("Server did not become ready: " + cls.logs())

    @classmethod
    def stop_server(cls):
        if cls.process is not None:
            if cls.process.poll() is None:
                cls.process.terminate()
                try:
                    cls.process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    cls.process.kill()
                    cls.process.wait(timeout=5)
            cls.process = None
        if cls.log_file is not None:
            cls.log_file.close()
            cls.log_file = None

    @classmethod
    def logs(cls):
        if cls.log_file is not None:
            cls.log_file.flush()
        path = cls.root / "server.log"
        return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""

    @classmethod
    def tearDownClass(cls):
        cls.stop_server()
        print(cls.logs(), file=sys.stderr)
        cls.temporary.cleanup()

    # -- helpers --------------------------------------------------------------

    @classmethod
    def run_cli(cls, *args, input=None, env=None, expect=0):
        environment = dict(os.environ)
        for key in ("HUB_URL", "HUB_TOKEN", "HUB_CONFIG"):
            environment.pop(key, None)
        environment["HUB_CONFIG"] = str(cls.root / "config.json")
        environment.update(env or {})
        completed = subprocess.run(
            [str(OPTIONS.cli), *[str(value) for value in args]],
            input=input, text=True, capture_output=True, env=environment,
            cwd=cls.root, timeout=60,
        )
        if expect is not None and completed.returncode != expect:
            raise AssertionError(
                "hub-cli " + " ".join(str(value) for value in args)
                + f": expected exit {expect}, got {completed.returncode}\n"
                + "stdout: " + completed.stdout + "\nstderr: " + completed.stderr)
        return completed

    def json_cli(self, *args, input=None, expect=0):
        completed = self.run_cli(*args, "--json", input=input, expect=expect)
        return json.loads(completed.stdout) if completed.stdout.strip() else None

    def new_project(self, token, name="演示工程"):
        slug = "test-" + uuid.uuid4().hex[:16]
        return self.json_cli("project", "create", "--slug", slug, "--name", name,
                             "--server", self.base_url, "--token", token)

    def new_repository(self, token, project_id, slug="demo"):
        return self.json_cli("repo", "create", "--project", project_id,
                             "--slug", slug, "--name", "演示仓库",
                             "--server", self.base_url, "--token", token)

    def git_url(self, repository, token):
        return (self.base_url.replace("http://", "http://hub:" + token + "@")
                + repository["clone_url"])

    def git(self, directory, *args):
        environment = dict(os.environ)
        environment["GIT_TERMINAL_PROMPT"] = "0"
        completed = subprocess.run(
            ["git", "-C", str(directory),
             "-c", "user.name=Tester", "-c", "user.email=tester@example.com", *args],
            text=True, capture_output=True, env=environment, timeout=60,
        )
        if completed.returncode != 0:
            raise AssertionError("git " + " ".join(args) + " failed: " + completed.stderr)
        return completed.stdout

    # -- deployment fixture helpers ------------------------------------------

    DEPLOY_PIPELINE = {
        "version": 1,
        "steps": [{"executable": "sh",
                   "args": ["-c", "mkdir -p dist && printf deployed > dist/out.txt"]}],
        "artifact_paths": ["dist"],
    }
    DEPLOY_MANIFEST = {
        "version": 1,
        "steps": [{"executable": "true", "args": []}],
        "health_check": {"executable": "true", "args": [], "timeout_seconds": 30},
    }

    def http(self, method, path, body=None, token=None, expected=200):
        headers = {"Accept": "application/json"}
        token = self.admin_token if token is None else token
        if token:
            headers["Authorization"] = "Bearer " + token
        data = None
        if body is not None:
            data = json.dumps(body).encode("utf-8")
            headers["Content-Type"] = "application/json"
        request = urllib.request.Request(self.base_url + path, data=data,
                                         headers=headers, method=method)
        try:
            response = urllib.request.urlopen(request, timeout=30)
        except urllib.error.HTTPError as error:
            response = error
        with response:
            status = response.status
            raw = response.read()
            response_headers = response.headers
        self.assertEqual(status, expected, raw)
        return (json.loads(raw.decode("utf-8")) if raw else None), response_headers

    def seed_deploy_repository(self, repository):
        directory = self.root / ("deploy-work-" + uuid.uuid4().hex[:8])
        self.run_cli("git", "clone", repository["id"], "--dir", str(directory),
                     "--server", self.base_url, "--token", self.admin_token)
        (directory / ".hub").mkdir(exist_ok=True)
        (directory / ".hub" / "pipeline.json").write_text(
            json.dumps(self.DEPLOY_PIPELINE), encoding="utf-8")
        (directory / ".hub" / "deploy.json").write_text(
            json.dumps(self.DEPLOY_MANIFEST), encoding="utf-8")
        self.git(directory, "add", ".")
        self.git(directory, "commit", "-m", "seed deployment files")
        self.git(directory, "push", self.git_url(repository, self.admin_token),
                 "HEAD:refs/heads/main")
        return self.git(directory, "rev-parse", "HEAD").strip()

    def run_runner_once(self, token):
        if self.runner is None:
            self.skipTest("hub-runner binary was not found next to hub-server")
        home = self.root / "home"
        home.mkdir(exist_ok=True)
        environment = dict(os.environ)
        environment.update({"HOME": str(home), "GIT_TERMINAL_PROMPT": "0"})
        work = self.root / ("runner-work-" + uuid.uuid4().hex[:8])
        completed = subprocess.run(
            [str(self.runner), "--server", self.base_url, "--token", token, "--once",
             "--work-dir", str(work)],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=self.root, env=environment, timeout=150,
        )
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)

    def wait_job(self, job_id):
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            job, _ = self.http("GET", "/api/v1/jobs/" + job_id)
            if job["state"] in ("succeeded", "failed", "canceled"):
                return job
            time.sleep(0.2)
        self.fail("job did not finish: " + job_id)

    # -- schema validation ----------------------------------------------------

    def resolve(self, node):
        while isinstance(node, dict) and "$ref" in node:
            reference = node["$ref"]
            if not reference.startswith("#/"):
                raise AssertionError("Unsupported reference: " + reference)
            node = self.spec
            for part in reference[2:].split("/"):
                node = node[part]
        return node

    def validate(self, value, schema):
        schema = self.resolve(schema)
        if value is None and schema.get("nullable"):
            return
        kind = schema.get("type")
        if kind == "object":
            self.assertIsInstance(value, dict)
            missing = set(schema.get("required", [])) - value.keys()
            self.assertFalse(missing, f"missing fields {missing}")
            properties = schema.get("properties", {})
            if schema.get("additionalProperties") is False:
                extra = value.keys() - properties.keys()
                self.assertFalse(extra, f"unexpected fields {extra}")
            for key, field in properties.items():
                if key in value:
                    self.validate(value[key], field)
        elif kind == "array":
            self.assertIsInstance(value, list)
            for item in value:
                self.validate(item, schema["items"])
        elif kind == "string":
            self.assertIsInstance(value, str)
            if "pattern" in schema:
                self.assertTrue(re.search(schema["pattern"], value), value)
            if schema.get("format") == "uuid":
                uuid.UUID(value)
            if schema.get("format") == "date-time":
                self.assertIsNotNone(
                    datetime.datetime.fromisoformat(value.replace("Z", "+00:00")).tzinfo)
        elif kind == "integer":
            self.assertIsInstance(value, int)
        elif kind == "boolean":
            self.assertIsInstance(value, bool)
        if "enum" in schema:
            self.assertIn(value, schema["enum"])

    def validate_schema(self, value, name):
        self.validate(value, self.spec["components"]["schemas"][name])

    # -- tests ----------------------------------------------------------------

    def test_01_help_and_usage(self):
        help_text = self.run_cli("--help").stdout
        for group in ("auth", "health", "user", "team", "grant", "project", "repo", "attachment",
                      "git", "environment", "deployment", "ssh"):
            self.assertIn(group, help_text)
        self.assertTrue(self.run_cli("version").stdout.startswith("hub-cli "))
        self.run_cli("nope", "list", expect=2)
        self.run_cli("project", "list", "--data-dir", "data", expect=2)
        self.run_cli("repo", "commits", expect=2)
        self.run_cli("--timeout", "0", "health", expect=2)
        self.run_cli("help", "repo")

    def test_02_login_config_logout(self):
        config = self.root / "login.json"
        self.run_cli("auth", "login", "--server", self.base_url, "--username", "admin",
                     "--password-stdin", "--config", str(config), input="wrong-password\n", expect=3)
        self.run_cli("auth", "login", "--server", self.base_url, "--username", "admin",
                     "--password-stdin", "--config", str(config), input=self.password + "\n")
        stored = json.loads(config.read_text(encoding="utf-8"))
        self.assertTrue(stored["access_token"])
        self.assertEqual(stored["username"], "admin")
        self.assertNotIn("password", stored)
        if os.name != "nt":
            probe = self.root / "mode-probe"
            probe.write_text("probe", encoding="utf-8")
            probe.chmod(0o600)
            if probe.stat().st_mode & 0o777 == 0o600:
                self.assertEqual(config.stat().st_mode & 0o777, 0o600)
        whoami = self.run_cli("auth", "whoami", "--config", str(config))
        self.assertIn("username: admin", whoami.stdout)
        self.run_cli("auth", "logout", "--config", str(config))
        cleared = json.loads(config.read_text(encoding="utf-8"))
        self.assertNotIn("access_token", cleared)
        self.assertEqual(cleared["server_url"], self.base_url)
        self.run_cli("auth", "whoami", "--config", str(config), expect=3)

    def test_03_health(self):
        output = self.run_cli("health", "--server", self.base_url).stdout
        for field in ("live", "ready", "database", "fts5", "initialized", "git"):
            self.assertIn(field, output)
        combined = self.json_cli("health", "--server", self.base_url)
        self.assertEqual(combined["ready"]["status"], "ready")
        self.run_cli("health", "--server", "http://127.0.0.1:1", expect=1)

    def test_04_project_and_repository_lifecycle(self):
        project = self.new_project(self.admin_token)
        self.validate_schema(project, "Project")
        listed = self.json_cli("project", "list", "--limit", "200", "--server", self.base_url,
                               "--token", self.admin_token)
        self.assertIn(project["id"], [item["id"] for item in listed["items"]])
        self.run_cli("project", "get", project["id"], "--server", self.base_url,
                     "--token", self.admin_token)
        first = self.json_cli("project", "update", project["id"], "--name", "first",
                              "--server", self.base_url, "--token", self.admin_token)
        second = self.json_cli("project", "update", project["id"], "--name", "second",
                               "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual(first["version"], 2)
        self.assertEqual(second["version"], 3)
        self.run_cli("project", "update", project["id"], "--name", "stale", "--version", "1",
                     "--server", self.base_url, "--token", self.admin_token, expect=5)

        repository = self.new_repository(self.admin_token, project["id"])
        self.validate_schema(repository, "Repository")
        shown = self.run_cli("repo", "get", repository["id"], "--server", self.base_url,
                             "--token", self.admin_token).stdout
        self.assertIn("clone_url_absolute: " + self.base_url + repository["clone_url"], shown)
        updated = self.json_cli("repo", "update", repository["id"], "--name", "renamed",
                                "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual(updated["name"], "renamed")
        archived = self.json_cli("repo", "archive", repository["id"], "--server", self.base_url,
                                 "--token", self.admin_token)
        self.assertEqual(archived["state"], "archived")
        restored = self.json_cli("repo", "restore", repository["id"], "--server", self.base_url,
                                 "--token", self.admin_token)
        self.assertEqual(restored["state"], "ready")
        self.run_cli("repo", "delete", repository["id"], "--server", self.base_url,
                     "--token", self.admin_token)
        self.run_cli("repo", "get", repository["id"], "--server", self.base_url,
                     "--token", self.admin_token, expect=4)

    def test_05_users_teams_and_grants(self):
        project = self.new_project(self.admin_token)
        user = self.json_cli("user", "create", "--username", "carol", "--password-stdin",
                             "--server", self.base_url, "--token", self.admin_token,
                             input=self.password + "\n")
        self.validate_schema(user, "User")
        updated = self.json_cli("user", "update", user["id"], "--admin", "true",
                                "--server", self.base_url, "--token", self.admin_token)
        self.assertTrue(updated["is_admin"])
        updated = self.json_cli("user", "update", user["id"], "--admin", "false",
                                "--server", self.base_url, "--token", self.admin_token)
        self.assertFalse(updated["is_admin"])
        users = self.json_cli("user", "list", "--limit", "200", "--server", self.base_url,
                              "--token", self.admin_token)
        self.assertIn("carol", [item["username"] for item in users["items"]])

        new_password = "Carol-password-2026"
        self.run_cli("user", "reset-password", user["id"], "--password-stdin",
                     "--server", self.base_url, "--token", self.admin_token,
                     input=new_password + "\n")
        carol_config = self.root / "carol.json"
        self.run_cli("auth", "login", "--server", self.base_url, "--username", "carol",
                     "--password-stdin", "--config", str(carol_config), input=new_password + "\n")
        carol_token = json.loads(carol_config.read_text(encoding="utf-8"))["access_token"]
        self.run_cli("auth", "whoami", "--config", str(carol_config))
        self.run_cli("project", "list", "--server", self.base_url, "--token", carol_token)

        self.run_cli("user", "revoke-sessions", user["id"], "--server", self.base_url,
                     "--token", self.admin_token)
        self.run_cli("auth", "whoami", "--server", self.base_url, "--token", carol_token, expect=3)

        team = self.json_cli("team", "create", "--name", "平台组", "--server", self.base_url,
                             "--token", self.admin_token)
        self.validate_schema(team, "Team")
        member = self.json_cli("team", "members", "add", team["id"], user["id"],
                               "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual(member["version"], 2)
        members = self.json_cli("team", "members", "list", team["id"], "--server", self.base_url,
                                "--token", self.admin_token)
        self.assertIn(user["id"], [item["id"] for item in members["items"]])
        self.run_cli("team", "members", "remove", team["id"], user["id"], "--version", "1",
                     "--server", self.base_url, "--token", self.admin_token, expect=5)
        removed = self.json_cli("team", "members", "remove", team["id"], user["id"],
                                "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual(removed["version"], 3)

        grant = self.json_cli("grant", "add", "--project", project["id"], "--team", team["id"],
                              "--role", "developer", "--server", self.base_url,
                              "--token", self.admin_token)
        self.validate_schema(grant, "Grant")
        grants = self.json_cli("grant", "list", "--project", project["id"], "--server",
                               self.base_url, "--token", self.admin_token)
        self.assertIn(grant["id"], [item["id"] for item in grants["items"]])
        self.run_cli("grant", "remove", "--project", project["id"], grant["id"], "--version", "9",
                     "--server", self.base_url, "--token", self.admin_token, expect=5)
        self.run_cli("grant", "remove", "--project", project["id"], grant["id"],
                     "--server", self.base_url, "--token", self.admin_token)
        self.run_cli("team", "delete", team["id"], "--server", self.base_url,
                     "--token", self.admin_token)
        self.run_cli("user", "delete", user["id"], "--server", self.base_url,
                     "--token", self.admin_token)

    def push_history(self, repository):
        directory = self.root / ("work-" + uuid.uuid4().hex[:8])
        self.run_cli("git", "clone", repository["id"], "--dir", str(directory),
                     "--server", self.base_url, "--token", self.admin_token)
        url = self.git_url(repository, self.admin_token)
        (directory / "a.txt").write_text("one\n", encoding="utf-8")
        self.git(directory, "add", "a.txt")
        self.git(directory, "commit", "-m", "first")
        self.git(directory, "push", url, "HEAD:refs/heads/main")
        first = self.git(directory, "rev-parse", "HEAD").strip()
        (directory / "a.txt").write_text("one\ntwo\n", encoding="utf-8")
        (directory / "c.txt").write_text("third\n", encoding="utf-8")
        self.git(directory, "add", "a.txt", "c.txt")
        self.git(directory, "commit", "-m", "second")
        self.git(directory, "push", url, "HEAD:refs/heads/main")
        second = self.git(directory, "rev-parse", "HEAD").strip()
        return directory, first, second

    def test_06_browse_history(self):
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="history")
        _, first, second = self.push_history(repository)

        refs = self.json_cli("repo", "refs", repository["id"], "--server", self.base_url,
                             "--token", self.admin_token)
        self.validate_schema(refs, "GitRefList")
        self.assertEqual([item["name"] for item in refs["items"]], ["refs/heads/main"])
        created_ref = self.json_cli("repo", "refs", "create", repository["id"],
                                    "--name", "refs/heads/cli-feature", "--oid", second,
                                    "--server", self.base_url, "--token", self.admin_token)
        self.validate_schema(created_ref, "GitRef")
        self.assertEqual(created_ref["name"], "refs/heads/cli-feature")
        self.json_cli("repo", "refs", "create", repository["id"],
                      "--name", "refs/tags/cli-v1", "--oid", first,
                      "--server", self.base_url, "--token", self.admin_token)
        self.run_cli("repo", "refs", "delete", repository["id"],
                     "--name", "refs/heads/cli-feature", "--expected-oid", "0" * 40,
                     "--server", self.base_url, "--token", self.admin_token, expect=5)
        self.run_cli("repo", "refs", "delete", repository["id"],
                     "--name", "refs/heads/cli-feature", "--expected-oid", second,
                     "--server", self.base_url, "--token", self.admin_token)
        self.run_cli("repo", "refs", "delete", repository["id"],
                     "--name", "refs/tags/cli-v1", "--expected-oid", first,
                     "--server", self.base_url, "--token", self.admin_token)

        commits = self.json_cli("repo", "commits", repository["id"], "--limit", "1",
                                "--server", self.base_url, "--token", self.admin_token)
        self.validate_schema(commits, "CommitPage")
        self.assertEqual(commits["items"][0]["oid"], second)
        self.assertEqual(commits["next_offset"], 1)
        detail = self.json_cli("repo", "commit", repository["id"], second, "--server",
                               self.base_url, "--token", self.admin_token)
        self.validate_schema(detail, "CommitDetail")
        self.assertEqual(detail["stats"]["files_changed"], 2)
        tree = self.json_cli("repo", "tree", repository["id"], "--server", self.base_url,
                             "--token", self.admin_token)
        self.validate_schema(tree, "TreeListing")
        self.assertEqual([item["name"] for item in tree["items"]], ["a.txt", "c.txt"])
        blob_oid = [item["oid"] for item in tree["items"] if item["name"] == "a.txt"][0]
        blob = self.json_cli("repo", "blob", repository["id"], blob_oid, "--server",
                             self.base_url, "--token", self.admin_token)
        self.validate_schema(blob, "BlobContent")
        target = self.root / "a.txt"
        self.run_cli("repo", "blob", repository["id"], blob_oid, "--output", str(target),
                     "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual(target.read_text(encoding="utf-8"), "one\ntwo\n")
        diff = self.json_cli("repo", "diff", repository["id"], "--base", first, "--head", second,
                             "--server", self.base_url, "--token", self.admin_token)
        self.validate_schema(diff, "DiffResult")
        self.assertIn("diff --git", diff["patch"])
        patched = self.run_cli("repo", "diff", repository["id"], "--base", first, "--head",
                               second, "--patch", "--server", self.base_url,
                               "--token", self.admin_token).stdout
        self.assertIn("+two", patched)

        empty = self.new_repository(self.admin_token, project["id"], slug="empty")
        empty_refs = self.json_cli("repo", "refs", empty["id"], "--server", self.base_url,
                                   "--token", self.admin_token)
        self.assertEqual(empty_refs["items"], [])

    def test_07_error_codes(self):
        project = self.new_project(self.admin_token)
        self.run_cli("project", "get", project["id"], "--server", self.base_url,
                     "--token", "invalid-token", expect=3)
        self.run_cli("project", "get", str(uuid.uuid4()), "--server", self.base_url,
                     "--token", self.admin_token, expect=4)
        self.run_cli("project", "get", "not-a-uuid", "--server", self.base_url,
                     "--token", self.admin_token, expect=6)
        self.run_cli("repo", "commits", project["id"], "--limit", "0", "--server", self.base_url,
                     "--token", self.admin_token, expect=2)
        self.run_cli("repo", "commit", project["id"], "--server", self.base_url,
                     "--token", self.admin_token, expect=2)

    def test_08_git_commands(self):
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="cli-git")
        working = self.root / "cli-work"
        self.run_cli("git", "clone", repository["id"], "--dir", str(working),
                     "--server", self.base_url, "--token", self.admin_token)
        remote = self.git(working, "remote", "get-url", "origin").strip()
        self.assertEqual(remote, self.base_url + repository["clone_url"])
        self.assertNotIn(self.admin_token, remote)
        (working / "readme.md").write_text("hello\n", encoding="utf-8")
        self.git(working, "add", "readme.md")
        self.git(working, "commit", "-m", "initial")
        self.run_cli("git", "push", repository["id"], "--dir", str(working),
                     "--server", self.base_url, "--token", self.admin_token)
        refs = self.json_cli("repo", "refs", repository["id"], "--server", self.base_url,
                             "--token", self.admin_token)
        self.assertEqual(refs["items"][0]["name"], "refs/heads/main")

        second = self.root / "cli-second"
        self.run_cli("git", "clone", repository["id"], "--dir", str(second),
                     "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual((second / "readme.md").read_text(encoding="utf-8"), "hello\n")

        (working / "readme.md").write_text("hello\nworld\n", encoding="utf-8")
        self.git(working, "add", "readme.md")
        self.git(working, "commit", "-m", "second")
        self.run_cli("git", "push", repository["id"], "--dir", str(working), "--branch", "main",
                     "--server", self.base_url, "--token", self.admin_token)
        self.run_cli("git", "fetch", repository["id"], "--dir", str(second),
                     "--server", self.base_url, "--token", self.admin_token)
        fetched = self.git(second, "rev-parse", "hub/main").strip()
        self.assertEqual(fetched, self.git(working, "rev-parse", "HEAD").strip())

    def test_09_credential_precedence(self):
        config = self.root / "precedence.json"
        self.run_cli("auth", "login", "--server", self.base_url, "--username", "admin",
                     "--password-stdin", "--config", str(config), input=self.password + "\n")
        self.run_cli("auth", "whoami", "--config", str(config))
        self.run_cli("auth", "whoami", "--config", str(config),
                     env={"HUB_TOKEN": "invalid-token"}, expect=3)
        self.run_cli("auth", "whoami", "--config", str(config), "--token", self.admin_token,
                     env={"HUB_TOKEN": "invalid-token"})
        self.run_cli("auth", "whoami", "--config", str(config),
                     env={"HUB_URL": "http://127.0.0.1:1"}, expect=1)


    def test_10_knowledge(self):
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="kb-cli")
        directory = self.root / "cli-knowledge"
        self.run_cli("git", "clone", repository["id"], "--dir", str(directory),
                     "--server", self.base_url, "--token", self.admin_token)
        pages = directory / ".hub" / "knowledge"
        pages.mkdir(parents=True)
        (pages / "index.md").write_text("# 命令行首页\n\n知识检索说明。\n", encoding="utf-8")
        self.git(directory, "add", ".")
        self.git(directory, "commit", "-m", "seed knowledge")
        self.git(directory, "push", self.git_url(repository, self.admin_token),
                 "HEAD:refs/heads/main")

        tree = self.json_cli("repo", "knowledge", "tree", repository["id"], "--server",
                             self.base_url, "--token", self.admin_token)
        self.validate_schema(tree, "KnowledgeTree")
        self.assertEqual([item["path"] for item in tree["items"]], [".hub/knowledge/index.md"])
        page = self.json_cli("repo", "knowledge", "page", repository["id"], "--path",
                             ".hub/knowledge/index.md", "--server", self.base_url,
                             "--token", self.admin_token)
        self.validate_schema(page, "KnowledgePage")
        self.assertEqual(page["title"], "命令行首页")
        self.assertEqual(page["source_oid"], tree["resolved_oid"])
        status = self.json_cli("repo", "knowledge", "status", repository["id"], "--server",
                               self.base_url, "--token", self.admin_token)
        self.validate_schema(status, "KnowledgeIndexStatus")
        self.assertEqual(status["status"], "ready")
        self.assertEqual(status["page_count"], 1)
        hits = self.json_cli("repo", "knowledge", "search", repository["id"], "--q", "知识检索",
                             "--server", self.base_url, "--token", self.admin_token)
        self.validate_schema(hits, "KnowledgeSearch")
        self.assertEqual(len(hits["hits"]), 1)
        plain = self.run_cli("repo", "knowledge", "search", repository["id"], "--q", "知识检索",
                             "--server", self.base_url, "--token", self.admin_token).stdout
        self.assertIn("命令行首页", plain)
        self.run_cli("repo", "knowledge", "search", repository["id"], "--server", self.base_url,
                     "--token", self.admin_token, expect=2)
        self.run_cli("repo", "knowledge", "page", repository["id"], "--server", self.base_url,
                     "--token", self.admin_token, expect=2)
        empty = self.new_repository(self.admin_token, project["id"], slug="kb-empty")
        empty_status = self.json_cli("repo", "knowledge", "status", empty["id"], "--server",
                                     self.base_url, "--token", self.admin_token)
        self.assertEqual(empty_status["status"], "empty")
        self.assertIsNone(empty_status["indexed_oid"])


    def test_11_attachment(self):
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="attach-cli")
        source = self.root / "attachment-source.bin"
        payload = "命令行附件\n".encode("utf-8") + bytes(range(64))
        source.write_bytes(payload)

        uploaded = self.json_cli("attachment", "upload", repository["id"], "--file", str(source),
                                 "--name", "命令.txt", "--content-type", "text/plain",
                                 "--server", self.base_url, "--token", self.admin_token)
        self.validate_schema(uploaded, "Attachment")
        self.assertEqual(uploaded["display_name"], "命令.txt")
        self.assertEqual(uploaded["size"], len(payload))
        self.assertEqual(uploaded["repository_id"], repository["id"])

        meta = self.json_cli("attachment", "get", uploaded["id"], "--server", self.base_url,
                             "--token", self.admin_token)
        self.validate_schema(meta, "Attachment")
        self.assertEqual(meta["sha256"], uploaded["sha256"])

        target = self.root / "attachment-download.bin"
        self.run_cli("attachment", "download", uploaded["id"], "--output", str(target),
                     "--server", self.base_url, "--token", self.admin_token)
        self.assertEqual(target.read_bytes(), payload)

        plain = self.run_cli("attachment", "get", uploaded["id"], "--server", self.base_url,
                             "--token", self.admin_token).stdout
        self.assertIn("命令.txt", plain)
        self.run_cli("attachment", "upload", repository["id"], "--server", self.base_url,
                     "--token", self.admin_token, expect=2)
        self.run_cli("attachment", "get", uploaded["id"], "--bogus", "--server", self.base_url,
                     "--token", self.admin_token, expect=2)
        self.run_cli("attachment", "delete", uploaded["id"], "--server", self.base_url,
                     "--token", self.admin_token)
        self.run_cli("attachment", "get", uploaded["id"], "--server", self.base_url,
                     "--token", self.admin_token, expect=4)

    def test_12_agent_tokens(self):
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="agent-repo")
        account = self.json_cli("service-account", "create", "--name", "cli-agent",
                                "--description", "CLI agent", "--server", self.base_url,
                                "--token", self.admin_token)
        self.assertEqual(account["name"], "cli-agent")
        accounts = self.json_cli("service-account", "list", "--limit", "200",
                                 "--server", self.base_url, "--token", self.admin_token)
        self.assertIn(account["id"], {item["id"] for item in accounts["items"]})
        self.json_cli("grant", "add", "--project", project["id"],
                      "--service-account", account["id"], "--role", "viewer",
                      "--server", self.base_url, "--token", self.admin_token)
        created = self.json_cli(
            "service-account", "token", "create", account["id"], "--name", "cli-read",
            "--scopes", "project.read,repository.read", "--projects", project["id"],
            "--days", "7", "--server", self.base_url, "--token", self.admin_token)
        token = created["access_token"]
        self.assertTrue(token.startswith("hub_agent_"))
        tokens = self.json_cli("service-account", "token", "list", account["id"],
                               "--server", self.base_url, "--token", self.admin_token)
        self.assertNotIn("access_token", tokens["items"][0])

        self.json_cli("project", "get", project["id"], "--server", self.base_url,
                      "--token", token)
        self.json_cli("repo", "get", repository["id"], "--server", self.base_url,
                      "--token", token)
        self.run_cli("project", "create", "--slug", "agent-forbidden", "--name", "Forbidden",
                     "--server", self.base_url, "--token", token, expect=6)
        self.run_cli("service-account", "token", "revoke", account["id"], created["id"],
                     "--server", self.base_url, "--token", self.admin_token)
        self.run_cli("project", "get", project["id"], "--server", self.base_url,
                     "--token", token, expect=3)

    def test_13_service_account_lifecycle(self):
        admin = ("--server", self.base_url, "--token", self.admin_token)
        project = self.new_project(self.admin_token)
        account = self.json_cli("service-account", "create", "--name", "lifecycle-agent", *admin)
        self.validate_schema(account, "ServiceAccount")
        account_id = account["id"]
        self.json_cli("grant", "add", "--project", project["id"], "--service-account",
                      account_id, "--role", "viewer", *admin)
        created = self.json_cli("service-account", "token", "create", account_id,
                                "--name", "original", "--scopes", "project.read,repository.read",
                                "--projects", project["id"], *admin)
        self.validate_schema(created, "CreatedAgentToken")
        shown = self.json_cli("service-account", "get", account_id, *admin)
        self.assertEqual(shown["version"], account["version"])
        changed = self.json_cli("service-account", "update", account_id,
                                "--name", "renamed-agent", "--description", "updated", *admin)
        self.assertEqual(changed["version"], account["version"] + 1)
        self.assertEqual(changed["name"], "renamed-agent")
        conflict = self.run_cli("service-account", "update", account_id, "--description", "stale",
                                "--version", account["version"], *admin, expect=5)
        self.assertIn("VERSION_CONFLICT", conflict.stderr)
        rotated = self.json_cli("service-account", "token", "rotate", account_id, created["id"],
                                "--version", changed["version"], *admin)
        self.validate_schema(rotated, "CreatedAgentToken")
        self.assertNotEqual(rotated["id"], created["id"])
        self.assertNotEqual(rotated["access_token"], created["access_token"])
        for field in ("name", "scopes", "project_ids", "repository_ids", "expires_at"):
            self.assertEqual(rotated[field], created[field])
        after_rotate = self.json_cli("service-account", "get", account_id, *admin)
        self.assertEqual(after_rotate["version"], changed["version"] + 1)
        self.run_cli("project", "get", project["id"], "--server", self.base_url,
                     "--token", created["access_token"], expect=3)
        self.json_cli("project", "get", project["id"], "--server", self.base_url,
                      "--token", rotated["access_token"])
        self.run_cli("service-account", "get", account_id, "--server", self.base_url,
                     "--token", rotated["access_token"], expect=6)
        rejected = self.run_cli("service-account", "token", "rotate", account_id,
                                created["id"], *admin, expect=5)
        self.assertIn("TOKEN_NOT_ROTATABLE", rejected.stderr)
        revoked = self.json_cli("service-account", "revoke-tokens", account_id, *admin)
        self.assertEqual(revoked["version"], after_rotate["version"] + 1)
        self.run_cli("project", "get", project["id"], "--server", self.base_url,
                     "--token", rotated["access_token"], expect=3)
        again = self.json_cli("service-account", "revoke-tokens", account_id,
                              "--version", revoked["version"], *admin)
        self.assertEqual(again["version"], revoked["version"] + 1)
        fresh = self.json_cli("service-account", "token", "create", account_id,
                              "--name", "disable-me", "--scopes", "project.read",
                              "--projects", project["id"], *admin)
        disabled = self.json_cli("service-account", "update", account_id, "--active", "false", *admin)
        self.assertFalse(disabled["active"])
        enabled = self.json_cli("service-account", "update", account_id, "--active", "true", *admin)
        self.assertTrue(enabled["active"])
        self.assertEqual(enabled["version"], disabled["version"] + 1)
        self.run_cli("project", "get", project["id"], "--server", self.base_url,
                     "--token", fresh["access_token"], expect=3)
        metadata = self.json_cli("service-account", "token", "list", account_id, *admin)
        self.assertTrue(all(item["revoked_at"] for item in metadata["items"]))
        for item in metadata["items"]:
            self.assertNotIn("access_token", item)
        for args in (("update", account_id), ("update", account_id, "--active", "yes"),
                     ("update", account_id, "--name", ""), ("token", "rotate", account_id),
                     ("revoke-tokens", account_id, "--version", "0")):
            self.run_cli("service-account", *args, *admin, expect=2)
        help_output = self.run_cli("help", "service-account").stdout
        self.assertIn("revoke-tokens", help_output)
        self.assertIn("token rotate", help_output)

    def test_14_runner_lifecycle(self):
        admin = ("--server", self.base_url, "--token", self.admin_token)
        runner = self.json_cli("runner", "create", "--name", "cli-runner",
                               "--platform", "linux-x64", "--labels", '{"toolchain":"gcc"}', *admin)
        self.validate_schema(runner, "CreatedJobRunner")
        runner_id = runner["id"]
        shown = self.json_cli("runner", "get", runner_id, *admin)
        self.validate_schema(shown, "JobRunner")
        self.assertNotIn("access_token", shown)
        listing = self.json_cli("runner", "list", "--limit", "1", *admin)
        self.validate_schema(listing, "JobRunnerPage")
        self.assertLessEqual(len(listing["items"]), 1)
        if listing["next_cursor"]:
            following = self.json_cli("runner", "list", "--cursor", listing["next_cursor"], *admin)
            self.assertNotIn(listing["items"][0]["id"], {item["id"] for item in following["items"]})
        changed = self.json_cli("runner", "update", runner_id, "--name", "updated-runner",
                                "--platform", "windows-x64", "--labels", '{"toolchain":"msvc"}',
                                "--max-concurrency", "64", "--status", "draining", *admin)
        self.validate_schema(changed, "JobRunner")
        self.assertEqual(changed["version"], shown["version"] + 1)
        self.assertEqual(changed["name"], "updated-runner")
        self.assertEqual(changed["platform"], "windows-x64")
        self.assertEqual(changed["labels"], {"toolchain": "msvc"})
        self.assertEqual(changed["max_concurrency"], 64)
        self.assertEqual(changed["status"], "draining")
        self.run_cli("runner", "update", runner_id, "--status", "ready",
                     "--version", shown["version"], *admin, expect=5)
        attempts = self.json_cli("runner", "attempts", runner_id, "--limit", "1", *admin)
        self.validate_schema(attempts, "JobAttemptPage")
        self.assertEqual(attempts, {"items": [], "next_cursor": None})
        unchanged = self.json_cli("runner", "get", runner_id, *admin)
        self.assertEqual(unchanged, changed)
        text_page = self.run_cli("runner", "attempts", runner_id, *admin).stdout
        self.assertIn("LEASE_EXPIRES_AT", text_page)
        self.assertIn("next_cursor", text_page)
        rotated = self.json_cli("runner", "rotate-credentials", runner_id,
                                "--version", changed["version"], *admin)
        self.validate_schema(rotated, "CreatedJobRunner")
        self.assertNotEqual(rotated["access_token"], runner["access_token"])
        self.assertEqual(rotated["version"], changed["version"] + 1)
        self.assertEqual(rotated["status"], "draining")
        self.run_cli("runner", "get", runner_id, "--server", self.base_url,
                     "--token", runner["access_token"], expect=6)
        self.run_cli("runner", "get", runner_id, "--server", self.base_url,
                     "--token", rotated["access_token"], expect=6)
        disabled = self.json_cli("runner", "update", runner_id, "--status", "disabled", *admin)
        self.assertEqual(disabled["status"], "disabled")
        rotated_disabled = self.json_cli("runner", "rotate-credentials", runner_id, *admin)
        self.assertEqual(rotated_disabled["status"], "disabled")
        self.assertEqual(rotated_disabled["version"], disabled["version"] + 1)
        self.run_cli("runner", "get", runner_id, "--server", self.base_url,
                     "--token", rotated_disabled["access_token"], expect=6)
        # Every explicit state transition is available; rotation never enables a runner.
        for status in ("draining", "ready", "disabled", "ready"):
            state = self.json_cli("runner", "update", runner_id, "--status", status, *admin)
            self.assertEqual(state["status"], status)
        self.run_cli("runner", "get", runner_id, "--server", self.base_url,
                     "--token", rotated_disabled["access_token"], expect=6)
        for args in (("update", runner_id), ("update", runner_id, "--max-concurrency", "0"),
                     ("update", runner_id, "--max-concurrency", "65"),
                     ("update", runner_id, "--status", "offline"),
                     ("update", runner_id, "--labels", "[]"),
                     ("update", runner_id, "--labels", '{"number":1}'),
                     ("update", runner_id, "--labels", "not-json"),
                     ("create", "--name", "unchanged-fields", "--max-concurrency", "2"),
                     ("rotate-credentials", runner_id, "--version", "0"),
                     ("attempts", runner_id, "--limit", "201")):
            self.run_cli("runner", *args, *admin, expect=2)
        help_output = self.run_cli("runner", "--help").stdout
        self.assertIn("rotate-credentials", help_output)
        self.assertIn("attempts", help_output)


    def test_15_environment_lifecycle(self):
        admin = ("--server", self.base_url, "--token", self.admin_token)
        project = self.new_project(self.admin_token)
        environment = self.json_cli(
            "environment", "create", project["id"], "--slug", "prod", "--name", "Production",
            "--description", "primary target", "--target-platform", "linux-x64",
            "--target-labels", '{"pool":"prod"}', *admin)
        self.validate_schema(environment, "Environment")
        self.assertEqual(environment["project_id"], project["id"])
        self.assertEqual(environment["slug"], "prod")
        self.assertEqual(environment["state"], "active")
        self.assertEqual(environment["version"], 1)
        self.assertEqual(environment["target_platform"], "linux-x64")
        self.assertEqual(environment["target_labels"], {"pool": "prod"})
        self.assertIsNone(environment["current_release_id"])

        listed = self.json_cli("environment", "list", project["id"], "--limit", "200", *admin)
        self.validate_schema(listed, "EnvironmentPage")
        self.assertIn(environment["id"], {item["id"] for item in listed["items"]})
        shown = self.json_cli("environment", "get", environment["id"], *admin)
        self.validate_schema(shown, "Environment")
        self.assertEqual(shown, environment)
        text = self.run_cli("environment", "list", project["id"], *admin).stdout
        self.assertIn("CURRENT_RELEASE_ID", text)
        self.assertIn("next_cursor", text)

        updated = self.json_cli("environment", "update", environment["id"],
                                "--name", "Production 2", "--state", "blocked", *admin)
        self.validate_schema(updated, "Environment")
        self.assertEqual(updated["name"], "Production 2")
        self.assertEqual(updated["state"], "blocked")
        self.assertEqual(updated["version"], environment["version"] + 1)
        conflict = self.run_cli("environment", "update", environment["id"],
                                "--description", "stale", "--version",
                                str(environment["version"]), *admin, expect=5)
        self.assertIn("VERSION_CONFLICT", conflict.stderr)
        self.run_cli("environment", "delete", environment["id"], *admin)
        self.run_cli("environment", "get", environment["id"], *admin, expect=4)

        for args in (("create", project["id"], "--name", "Missing slug"),
                     ("create", project["id"], "--slug", "missing-name"),
                     ("create", project["id"], "--slug", "bad", "--name", "N",
                      "--target-labels", "[]"),
                     ("create", project["id"], "--slug", "bad", "--name", "N",
                      "--target-labels", "not-json"),
                     ("update", environment["id"]),
                     ("update", environment["id"], "--state", "unknown"),
                     ("update", environment["id"], "--bogus", "x"),
                     ("delete",),
                     ("list",)):
            self.run_cli("environment", *args, *admin, expect=2)

    def test_16_release_publish_and_runner(self):
        if self.runner is None:
            self.skipTest("hub-runner binary was not found next to hub-server")
        admin = ("--server", self.base_url, "--token", self.admin_token)
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="release-cli")
        head = self.seed_deploy_repository(repository)
        job, _ = self.http(
            "POST", "/api/v1/repositories/" + repository["id"] + "/jobs",
            {"commit_oid": head}, expected=201)
        queued = self.run_cli("release", "publish", repository["id"], "--job", job["id"],
                              "--version-label", "v0", *admin, expect=5)
        self.assertIn("RELEASE_JOB_NOT_READY", queued.stderr)
        self.run_cli("release", "publish", repository["id"], "--job", str(uuid.uuid4()),
                     "--version-label", "v0", *admin, expect=4)

        runner = self.json_cli("runner", "create", "--name",
                               "release-runner-" + uuid.uuid4().hex[:8], *admin)
        self.run_runner_once(runner["access_token"])
        finished = self.wait_job(job["id"])
        self.assertEqual(finished["state"], "succeeded", finished)

        release = self.json_cli("release", "publish", repository["id"], "--job", job["id"],
                                "--version-label", "v1", *admin)
        self.validate_schema(release, "Release")
        self.assertEqual(release["repository_id"], repository["id"])
        self.assertEqual(release["build_job_id"], job["id"])
        self.assertEqual(release["version_label"], "v1")
        self.assertEqual(release["state"], "published")
        self.assertEqual(release["commit_oid"], head)
        self.assertEqual([artifact["name"] for artifact in release["artifacts"]],
                         ["dist/out.txt"])
        duplicate = self.run_cli("release", "publish", repository["id"], "--job", job["id"],
                                 "--version-label", "v1", *admin, expect=5)
        self.assertIn("ALREADY_EXISTS", duplicate.stderr)

        listed = self.json_cli("release", "list", repository["id"], "--limit", "200", *admin)
        self.validate_schema(listed, "ReleasePage")
        self.assertIn(release["id"], {item["id"] for item in listed["items"]})
        shown = self.json_cli("release", "get", release["id"], *admin)
        self.validate_schema(shown, "Release")
        self.assertEqual(shown, release)
        text = self.run_cli("release", "list", repository["id"], *admin).stdout
        self.assertIn("VERSION_LABEL", text)
        self.assertIn("next_cursor", text)
        self.run_cli("release", "get", str(uuid.uuid4()), *admin, expect=4)

        for args in (("publish", repository["id"], "--version-label", "missing-job"),
                     ("publish", repository["id"], "--job", job["id"]),
                     ("publish",),
                     ("list",),
                     ("get",),
                     ("bogus",)):
            self.run_cli("release", *args, *admin, expect=2)

    def test_17_deployment_lifecycle_and_reconcile(self):
        if self.runner is None:
            self.skipTest("hub-runner binary was not found next to hub-server")
        admin = ("--server", self.base_url, "--token", self.admin_token)
        project = self.new_project(self.admin_token)
        repository = self.new_repository(self.admin_token, project["id"], slug="deploy-cli")
        head = self.seed_deploy_repository(repository)
        job, _ = self.http(
            "POST", "/api/v1/repositories/" + repository["id"] + "/jobs",
            {"commit_oid": head}, expected=201)
        runner = self.json_cli("runner", "create", "--name",
                               "deploy-runner-" + uuid.uuid4().hex[:8], *admin)
        self.run_runner_once(runner["access_token"])
        finished = self.wait_job(job["id"])
        self.assertEqual(finished["state"], "succeeded", finished)
        release = self.json_cli("release", "publish", repository["id"], "--job", job["id"],
                                "--version-label", "v1", *admin)
        environment = self.json_cli("environment", "create", project["id"],
                                    "--slug", "staging", "--name", "Staging", *admin)
        self.validate_schema(environment, "Environment")

        deployment = self.json_cli("deployment", "create", environment["id"],
                                   "--release", release["id"], *admin)
        self.validate_schema(deployment, "Deployment")
        self.assertEqual(deployment["environment_id"], environment["id"])
        self.assertEqual(deployment["release_id"], release["id"])
        self.assertEqual(deployment["action"], "deploy")
        self.assertEqual(deployment["state"], "queued")
        self.assertEqual(deployment["version"], 1)
        self.assertTrue(deployment["job_id"])

        shown = self.json_cli("deployment", "get", deployment["id"], *admin)
        self.validate_schema(shown, "Deployment")
        self.assertEqual(shown["id"], deployment["id"])
        listed = self.json_cli("deployment", "list", environment["id"], "--limit", "200", *admin)
        self.validate_schema(listed, "DeploymentPage")
        self.assertIn(deployment["id"], {item["id"] for item in listed["items"]})
        text = self.run_cli("deployment", "list", environment["id"], *admin).stdout
        self.assertIn("ENVIRONMENT_ID", text)
        self.assertIn("next_cursor", text)

        # Local enum validation never sends a request; a valid observation on a
        # queued deployment is a server-side state conflict.
        self.run_cli("deployment", "reconcile", deployment["id"], "--observed", "bogus",
                     *admin, expect=2)
        self.run_cli("deployment", "reconcile", deployment["id"], *admin, expect=2)
        self.run_cli("deployment", "reconcile", deployment["id"], "--observed", "failed",
                     "--release", release["id"], *admin, expect=2)
        conflicting = self.run_cli("deployment", "reconcile", deployment["id"],
                                   "--observed", "failed", *admin, expect=5)
        self.assertIn("DEPLOYMENT_STATE_CONFLICT", conflicting.stderr)

        canceled = self.json_cli("deployment", "cancel", deployment["id"], *admin)
        self.validate_schema(canceled, "Deployment")
        self.assertEqual(canceled["state"], "canceled")
        self.assertEqual(canceled["version"], deployment["version"] + 1)
        self.run_cli("deployment", "cancel", deployment["id"], "--version",
                     str(deployment["version"]), *admin, expect=5)
        self.run_cli("deployment", "rollback", deployment["id"], *admin, expect=5)

        for args in (("create", environment["id"]),
                     ("get",),
                     ("list",),
                     ("cancel",),
                     ("rollback",),
                     ("reconcile",),
                     ("reconcile", deployment["id"], "--observed", "unknown")):
            self.run_cli("deployment", *args, *admin, expect=2)

        self.run_cli("environment", "delete", environment["id"], *admin)
        self.run_cli("environment", "get", environment["id"], *admin, expect=4)

    def test_18_ssh(self):
        admin = ("--server", self.base_url, "--token", self.admin_token)
        project = self.new_project(self.admin_token)
        environment = self.json_cli(
            "environment", "create", project["id"], "--slug", "ssh-cli", "--name", "SSH CLI",
            *admin)
        self.validate_schema(environment, "Environment")

        ca = self.json_cli("ssh", "ca", *admin)
        self.validate_schema(ca, "SshCaInfo")
        self.assertTrue(ca["public_key"].startswith("ssh-ed25519 "))
        self.assertTrue(ca["fingerprint"].startswith("SHA256:"))
        text = self.run_cli("ssh", "ca", *admin).stdout
        self.assertIn("public_key: ssh-ed25519 ", text)
        self.assertIn("fingerprint: SHA256:", text)

        config = self.json_cli(
            "ssh", "config", "create", environment["id"], "--host", "10.20.30.40",
            "--port", "2222", "--user", "deploy", *admin)
        self.validate_schema(config, "EnvironmentSshConfig")
        self.assertEqual(config["environment_id"], environment["id"])
        self.assertEqual(config["version"], 1)
        self.assertTrue(config["enabled"])
        self.assertEqual(config["port"], 2222)
        self.assertEqual(config["username"], "deploy")

        shown = self.json_cli("ssh", "config", "get", environment["id"], *admin)
        self.validate_schema(shown, "EnvironmentSshConfig")
        self.assertEqual(shown, config)

        # Without --version the CLI resolves the ETag with a GET first.
        updated = self.json_cli(
            "ssh", "config", "update", environment["id"], "--host", "10.20.30.50",
            "--port", "22", "--user", "ops", *admin)
        self.validate_schema(updated, "EnvironmentSshConfig")
        self.assertEqual(updated["version"], 2)
        self.assertEqual(updated["host"], "10.20.30.50")
        self.assertEqual(updated["username"], "ops")
        self.assertTrue(updated["enabled"])
        stale = self.run_cli(
            "ssh", "config", "update", environment["id"], "--host", "stale",
            "--version", "1", *admin, expect=5)
        self.assertIn("VERSION_CONFLICT", stale.stderr)

        key = bytes(range(32))
        type_name = b"ssh-ed25519"
        blob = (struct.pack(">I", len(type_name)) + type_name +
                struct.pack(">I", len(key)) + key)
        public_key = "ssh-ed25519 " + base64.b64encode(blob).decode("ascii") + " cli-test\n"
        public_key_path = self.root / "cli-ssh-key.pub"
        public_key_path.write_text(public_key, encoding="utf-8")

        certificate_path = self.root / "cli-ssh-cert.pub"
        self.run_cli(
            "ssh", "certificate", "issue", environment["id"], "--public-key",
            str(public_key_path), "--ttl", "900", "--output", str(certificate_path), *admin)
        certificate = certificate_path.read_text(encoding="utf-8").strip()
        self.assertTrue(certificate.startswith("ssh-ed25519-cert-v01@openssh.com "))
        self.assertNotIn("\n", certificate)

        issued = self.json_cli(
            "ssh", "certificate", "issue", environment["id"], "--public-key", "-", *admin,
            input=public_key)
        self.validate_schema(issued, "IssuedSshCertificate")
        self.assertTrue(issued["certificate"].startswith(
            "ssh-ed25519-cert-v01@openssh.com "))
        self.assertEqual(issued["ca_public_key"], ca["public_key"])
        self.assertEqual(issued["host"], "10.20.30.50")
        self.assertEqual(issued["username"], "ops")
        self.assertEqual(issued["ttl_seconds"], 600)

        listed = self.json_cli("ssh", "certificate", "list", environment["id"],
                               "--limit", "200", *admin)
        self.validate_schema(listed, "SshCertificatePage")
        self.assertEqual(len(listed["items"]), 2)
        self.assertNotIn("certificate", listed["items"][0])
        self.assertIn(issued["serial"], [item["serial"] for item in listed["items"]])

        disabled = self.json_cli("ssh", "config", "update", environment["id"],
                                 "--enabled", "false", *admin)
        self.assertEqual(disabled["version"], 3)
        self.assertFalse(disabled["enabled"])
        rejected = self.run_cli("ssh", "certificate", "issue", environment["id"],
                                "--public-key", str(public_key_path), *admin, expect=5)
        self.assertIn("SSH_CONFIG_DISABLED", rejected.stderr)

        self.run_cli("ssh", "config", "delete", environment["id"], "--version", "3", *admin)
        self.run_cli("ssh", "config", "get", environment["id"], *admin, expect=4)

        empty = self.json_cli("environment", "create", project["id"], "--slug", "ssh-empty",
                              "--name", "SSH Empty", *admin)
        self.run_cli("ssh", "config", "get", empty["id"], *admin, expect=4)

        for args in (("config", "create", environment["id"], "--host", "h"),
                     ("config", "create", environment["id"], "--host", "h", "--user", "u",
                      "--port", "0"),
                     ("config", "update", environment["id"]),
                     ("config", "delete",),
                     ("certificate", "issue", environment["id"]),
                     ("certificate", "issue", environment["id"], "--public-key",
                      str(public_key_path), "--ttl", "0"),
                     ("certificate", "issue", environment["id"], "--public-key",
                      str(public_key_path), "--ttl", "1801"),
                     ("certificate", "list", environment["id"], "--limit", "0"),
                     ("certificate", "list",),
                     ("bogus",)):
            self.run_cli("ssh", *args, *admin, expect=2)
        help_output = self.run_cli("help", "ssh").stdout
        self.assertIn("certificate issue", help_output)
        self.assertIn("config delete", help_output)


def main():
    global OPTIONS
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", type=pathlib.Path, required=True)
    parser.add_argument("--admin", type=pathlib.Path, required=True)
    parser.add_argument("--cli", type=pathlib.Path, required=True)
    parser.add_argument("--runner", type=pathlib.Path)
    parser.add_argument("--spec", type=pathlib.Path, required=True)
    OPTIONS = parser.parse_args()
    unittest.main(argv=[sys.argv[0], "-v"])


if __name__ == "__main__":
    main()
