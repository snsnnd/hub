import base64
import concurrent.futures
import hashlib
import http.client
import os
import pathlib
import sqlite3
import time


class RepositoryTests(object):
    def test_13_git_repository_hosting(self):
        (self.root / "home").mkdir(exist_ok=True)
        _, users, _ = self.request("GET", "/api/v1/users?limit=200", self.admin_token)
        bobby_id = next(item["id"] for item in users["items"] if item["username"] == "bobby")
        project = self.new_project()
        project_route = "/api/v1/projects/" + project["id"]
        repositories = project_route + "/repositories"

        self.request("POST", repositories, self.bob_token,
                     {"slug": "denied", "name": "Denied"}, expected=404)
        self.request("GET", repositories, self.bob_token, expected=404)
        _, repo, headers = self.request(
            "POST", repositories, self.alice_token,
            {"slug": "git-demo", "name": "Git demo", "description": "hosted"}, expected=201)
        self.assertEqual(repo["state"], "ready")
        self.assertEqual(repo["default_branch"], "main")
        self.assertEqual(repo["object_format"], "sha1")
        self.assertEqual(repo["project_id"], project["id"])
        self.assertEqual(headers["ETag"], '"v1"')
        self.assertEqual(headers["Location"], "/api/v1/repositories/" + repo["id"])
        _, fetched, _ = self.request("GET", "/api/v1/repositories/" + repo["id"], self.alice_token)
        self.assertEqual(fetched, repo)
        _, page, _ = self.request("GET", repositories, self.alice_token)
        self.assertEqual([item["id"] for item in page["items"]], [repo["id"]])
        self.request("POST", repositories, self.alice_token,
                     {"slug": "git-demo", "name": "Duplicate"}, expected=409)
        self.request("POST", repositories, self.alice_token,
                     {"slug": "bad-branch", "name": "Bad", "default_branch": "bad..name"}, expected=400)

        work = self.root / "work"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(work))
        payload = os.urandom(3 * 1024 * 1024)
        (work / "large.bin").write_bytes(payload)
        (work / "README.md").write_text("# demo\n", encoding="utf-8")
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", "initial", cwd=work)
        self.git("push", "origin", "HEAD:main", cwd=work)
        remote = self.git("ls-remote", self.git_url(repo["id"], self.alice_token), cwd=work).stdout
        self.assertIn("refs/heads/main", remote)
        head_oid = self.git("rev-parse", "HEAD", cwd=work).stdout.strip()
        refs_route = "/api/v1/repositories/" + repo["id"] + "/refs"
        _, created_ref, headers = self.request(
            "POST", refs_route, self.alice_token,
            {"name": "refs/heads/api-feature", "oid": head_oid}, expected=201)
        self.assertEqual(created_ref, {"name": "refs/heads/api-feature", "type": "branch", "oid": head_oid})
        self.assertEqual(headers["Location"], refs_route)
        self.request("POST", refs_route, self.alice_token,
                     {"name": "refs/heads/api-feature", "oid": head_oid}, expected=409)
        self.request("POST", refs_route, self.alice_token,
                     {"name": "refs/tags/api-v1", "oid": head_oid}, expected=201)
        self.request("DELETE", refs_route, self.alice_token,
                     {"name": "refs/heads/api-feature", "expected_oid": "a" * 40}, expected=409)
        self.request("DELETE", refs_route, self.alice_token,
                     {"name": "refs/heads/api-feature", "expected_oid": head_oid}, expected=204)
        self.request("DELETE", refs_route, self.alice_token,
                     {"name": "refs/tags/api-v1", "expected_oid": head_oid}, expected=204)
        self.request("DELETE", refs_route, self.alice_token,
                     {"name": "refs/heads/main", "expected_oid": head_oid}, expected=409)

        _, refs_after_api, _ = self.request("GET", refs_route, self.alice_token)
        self.assertEqual([item["name"] for item in refs_after_api["items"]], ["refs/heads/main"])

        _, developer, _ = self.request(
            "POST", project_route + "/grants", self.alice_token,
            {"subject_type": "user", "subject_id": bobby_id, "role": "developer"}, expected=201)
        second = self.root / "second"
        self.git("clone", self.git_url(repo["id"], self.bob_token), str(second))
        self.assertEqual((second / "large.bin").read_bytes(), payload)
        (second / "bobby.txt").write_text("dev\n", encoding="utf-8")
        self.git("add", ".", cwd=second)
        self.git("commit", "-m", "developer push", cwd=second)
        self.git("push", "origin", "HEAD:main", cwd=second)
        self.git("fetch", "origin", cwd=work)
        self.assertIn("developer push",
                      self.git("log", "--format=%s", "origin/main", cwd=work).stdout)

        self.request("DELETE", "/api/v1/grants/" + developer["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        _, viewer, _ = self.request(
            "POST", project_route + "/grants", self.alice_token,
            {"subject_type": "user", "subject_id": bobby_id, "role": "viewer"}, expected=201)
        read_only = self.root / "read-only"
        self.git("clone", self.git_url(repo["id"], self.bob_token), str(read_only))
        (read_only / "viewer.txt").write_text("viewer\n", encoding="utf-8")
        self.git("add", ".", cwd=read_only)
        self.git("commit", "-m", "viewer push", cwd=read_only)
        denied = self.git("push", "origin", "HEAD:main", cwd=read_only, check=False)
        self.assertNotEqual(denied.returncode, 0)
        self.assertIn("not found", denied.stderr)
        self.request("DELETE", "/api/v1/grants/" + viewer["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        revoked = self.git("push", "origin", "HEAD:main", cwd=read_only, check=False)
        self.assertNotEqual(revoked.returncode, 0)
        self.assertIn("not found", revoked.stderr)

        self.git("commit", "--amend", "-m", "rewritten history", cwd=work)
        forced = self.git("push", "--force", "origin", "HEAD:main", cwd=work, check=False)
        self.assertNotEqual(forced.returncode, 0)
        self.assertIn("Non-fast-forward", forced.stderr)
        deleted = self.git("push", "origin", ":main", cwd=work, check=False)
        self.assertNotEqual(deleted.returncode, 0)
        self.assertIn("cannot be deleted", deleted.stderr)

        self.stop_server()
        self.start_server()
        after = self.root / "after-restart"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(after))
        self.assertEqual((after / "large.bin").read_bytes(), payload)
        (after / "later.txt").write_text("later\n", encoding="utf-8")
        self.git("add", ".", cwd=after)
        self.git("commit", "-m", "after restart", cwd=after)
        self.git("push", "origin", "HEAD:main", cwd=after)
        self.assertIn("after restart", self.git("log", "--format=%s", "origin/main", cwd=after).stdout)

    def test_14_git_streaming_transport(self):
        project = self.new_project()
        _, repo, _ = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/repositories", self.alice_token,
            {"slug": "streaming", "name": "Streaming"}, expected=201)
        work = self.root / "streaming-source"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(work))
        payload = os.urandom(8 * 1024 * 1024)
        (work / "binary.dat").write_bytes(payload)
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", "streamed binary", cwd=work)
        # Exceeds Git's postBuffer and Drogon's in-memory body threshold.
        self.git("-c", "http.postBuffer=65536", "push", "origin", "HEAD:main", cwd=work)
        oid = self.git("rev-parse", "HEAD", cwd=work).stdout.strip()
        for protocol in (0, 2):
            clone = self.root / ("streaming-clone-v" + str(protocol))
            self.git("-c", "protocol.version=" + str(protocol), "clone",
                     self.git_url(repo["id"], self.alice_token), str(clone))
            self.assertEqual(hashlib.sha256((clone / "binary.dat").read_bytes()).digest(),
                             hashlib.sha256(payload).digest())

        route = "/git/" + repo["id"] + ".git/git-upload-pack"
        authorization = "Basic " + base64.b64encode(("hub:" + self.alice_token).encode()).decode()
        want = ("want " + oid + "\n").encode()
        packet = ("%04x" % (len(want) + 4)).encode() + want + b"00000009done\n"
        headers = {"Authorization": authorization, "Content-Type": "application/x-git-upload-pack-request"}
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        try:
            connection.request("POST", route, packet, headers)
            response = connection.getresponse()
            self.assertEqual(response.status, 200)
            self.assertEqual(response.getheader("Content-Type"), "application/x-git-upload-pack-result")
            self.assertIsNotNone(response.getheader("X-Request-Id"))
            self.assertIn("no-cache", response.getheader("Cache-Control"))
            self.assertIsNone(response.getheader("Transfer-Encoding"))
            expected_length = int(response.getheader("Content-Length"))
            self.assertEqual(response.read(12), b"0008NAK\nPACK")
            received = 12
            while True:
                chunk = response.read(4096)
                if not chunk:
                    break
                received += len(chunk)
            self.assertEqual(received, expected_length)
            self.assertGreater(received, len(payload))
            # An incomplete/slow client must not tie up a Git worker or leak the spool.
            fd_dir = pathlib.Path("/proc") / str(self.process.pid) / "fd"
            baseline_fds = len(list(fd_dir.iterdir())) if fd_dir.exists() else None
            for _ in range(3):
                aborted = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
                try:
                    aborted.request("POST", route, packet, headers)
                    partial = aborted.getresponse()
                    self.assertEqual(partial.status, 200)
                    self.assertEqual(len(partial.read(128)), 128)
                    self.request("GET", "/health/live")
                    partial.close()
                finally:
                    aborted.close()
            if baseline_fds is not None:
                deadline = time.monotonic() + 5
                while len(list(fd_dir.iterdir())) > baseline_fds and time.monotonic() < deadline:
                    time.sleep(0.05)
                self.assertLessEqual(len(list(fd_dir.iterdir())), baseline_fds)
            # The original keep-alive connection remains correctly framed for its next response.
            connection.request("GET", "/git/" + repo["id"] + ".git/info/refs?service=git-upload-pack")
            challenge = connection.getresponse()
            self.assertEqual(challenge.status, 401)
            self.assertEqual(challenge.getheader("WWW-Authenticate"), 'Basic realm="hub"')
            challenge.read()
        finally:
            connection.close()

    def test_14_concurrent_git_push(self):
        (self.root / "home").mkdir(exist_ok=True)
        project = self.new_project()
        _, repo, _ = self.request(
            "POST", "/api/v1/projects/" + project["id"] + "/repositories", self.alice_token,
            {"slug": "concurrent", "name": "Concurrent"}, expected=201)
        first = self.root / "concurrent-alpha"
        second = self.root / "concurrent-beta"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(first))
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(second))
        for work, branch in ((first, "alpha"), (second, "beta")):
            (work / (branch + ".txt")).write_text(branch + "\n", encoding="utf-8")
            self.git("add", ".", cwd=work)
            self.git("commit", "-m", "branch " + branch, cwd=work)

        def push(work, branch):
            self.git("push", "origin", "HEAD:" + branch, cwd=work)

        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as executor:
            futures = [executor.submit(push, first, "alpha"), executor.submit(push, second, "beta")]
            for future in futures:
                future.result()

        remote = self.git("ls-remote", self.git_url(repo["id"], self.alice_token), cwd=first).stdout
        self.assertIn("refs/heads/alpha", remote)
        self.assertIn("refs/heads/beta", remote)
        _, current, _ = self.request("GET", "/api/v1/repositories/" + repo["id"], self.alice_token)
        self.assertEqual(current["state"], "ready")
        connection = sqlite3.connect(
            "file:" + str(self.data_dir / "db" / "hub.db") + "?mode=ro", uri=True)
        try:
            states = dict(connection.execute(
                "SELECT state,COUNT(*) FROM git_operations WHERE repository_id=? GROUP BY state",
                (repo["id"],)).fetchall())
        finally:
            connection.close()
        self.assertEqual(states, {"confirmed": 2})

    def test_15_repository_lifecycle(self):
        (self.root / "home").mkdir(exist_ok=True)
        project = self.new_project()
        repositories = "/api/v1/projects/" + project["id"] + "/repositories"
        _, repo, _ = self.request(
            "POST", repositories, self.alice_token,
            {"slug": "lifecycle-demo", "name": "Lifecycle demo"}, expected=201)
        route = "/api/v1/repositories/" + repo["id"]

        self.request("PATCH", route, self.alice_token, {"name": "renamed"}, expected=428)
        self.request("PATCH", route, self.alice_token, {}, headers={"If-Match": '"v1"'}, expected=400)
        self.request("PATCH", route, self.alice_token, {"slug": "Bad Slug"},
                     headers={"If-Match": '"v1"'}, expected=400)
        _, updated, headers = self.request(
            "PATCH", route, self.alice_token,
            {"name": "Renamed demo", "slug": "lifecycle-renamed"},
            headers={"If-Match": '"v1"'})
        self.assertEqual(updated["version"], 2)
        self.assertEqual(updated["slug"], "lifecycle-renamed")
        self.assertEqual(updated["name"], "Renamed demo")
        self.assertEqual(headers["ETag"], '"v2"')
        self.request("PATCH", route, self.alice_token, {"name": "stale"},
                     headers={"If-Match": '"v1"'}, expected=409)
        self.request("PATCH", route, self.bob_token, {"name": "denied"},
                     headers={"If-Match": '"v2"'}, expected=404)
        self.request("PATCH", route, self.alice_token, {"default_branch": "trunk"},
                     headers={"If-Match": '"v2"'}, expected=409)

        work = self.root / "lifecycle-work"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(work))
        (work / "README.md").write_text("# lifecycle\n", encoding="utf-8")
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", "initial", cwd=work)
        self.git("push", "origin", "HEAD:main", cwd=work)
        self.git("push", "origin", "HEAD:trunk", cwd=work)
        _, branched, _ = self.request("PATCH", route, self.alice_token,
                                      {"default_branch": "trunk"}, headers={"If-Match": '"v2"'})
        self.assertEqual(branched["default_branch"], "trunk")
        self.assertEqual(branched["version"], 3)

        self.request("POST", route + "/archive", self.bob_token, headers={"If-Match": '"v3"'},
                     expected=404)
        self.request("POST", route + "/archive", self.alice_token, expected=428)
        _, archived, _ = self.request("POST", route + "/archive", self.alice_token,
                                      headers={"If-Match": '"v3"'})
        self.assertEqual(archived["state"], "archived")
        self.assertEqual(archived["version"], 4)
        self.request("POST", route + "/archive", self.alice_token, headers={"If-Match": '"v4"'},
                     expected=409)
        self.request("PATCH", route, self.alice_token, {"default_branch": "main"},
                     headers={"If-Match": '"v4"'}, expected=409)

        readonly = self.root / "lifecycle-archived"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(readonly))
        (readonly / "archived.txt").write_text("archived\n", encoding="utf-8")
        self.git("add", ".", cwd=readonly)
        self.git("commit", "-m", "archived push", cwd=readonly)
        denied = self.git("push", "origin", "HEAD:main", cwd=readonly, check=False)
        self.assertNotEqual(denied.returncode, 0)

        _, restored, _ = self.request("POST", route + "/restore", self.alice_token,
                                      headers={"If-Match": '"v4"'})
        self.assertEqual(restored["state"], "ready")
        self.assertEqual(restored["version"], 5)
        self.git("push", "origin", "HEAD:main", cwd=readonly)

        self.request("DELETE", route, self.bob_token, headers={"If-Match": '"v5"'}, expected=404)
        self.request("DELETE", route, self.alice_token, expected=428)
        self.request("DELETE", route, self.alice_token, headers={"If-Match": '"v5"'}, expected=204)
        self.request("GET", route, self.alice_token, expected=404)
        _, page, _ = self.request("GET", repositories, self.alice_token)
        self.assertNotIn(repo["id"], {item["id"] for item in page["items"]})
        failed = self.git("clone", self.git_url(repo["id"], self.alice_token),
                          str(self.root / "lifecycle-deleted"), check=False)
        self.assertNotEqual(failed.returncode, 0)
        self.request("DELETE", route, self.alice_token, headers={"If-Match": '"v5"'}, expected=404)
        self.assertTrue((self.data_dir / "trash" / (repo["id"] + ".git")).is_dir())

    def test_16_readonly_history(self):
        (self.root / "home").mkdir(exist_ok=True)
        project = self.new_project()
        repositories = "/api/v1/projects/" + project["id"] + "/repositories"
        _, repo, _ = self.request(
            "POST", repositories, self.alice_token,
            {"slug": "history-demo", "name": "History demo"}, expected=201)
        route = "/api/v1/repositories/" + repo["id"]

        work = self.root / "history-work"
        self.git("clone", self.git_url(repo["id"], self.alice_token), str(work))
        (work / "src").mkdir(parents=True, exist_ok=True)
        (work / "README.md").write_text("# history\n", encoding="utf-8")
        (work / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", "initial", cwd=work)
        (work / "README.md").write_text("# history\n\nmore\n", encoding="utf-8")
        self.git("add", ".", cwd=work)
        self.git("commit", "-m", "update readme", cwd=work)
        self.git("push", "origin", "HEAD:main", cwd=work)

        _, refs, _ = self.request("GET", route + "/refs", self.alice_token)
        names = {item["name"] for item in refs["items"]}
        self.assertIn("refs/heads/main", names)
        self.assertEqual(next(item["type"] for item in refs["items"]
                              if item["name"] == "refs/heads/main"), "branch")

        _, page, _ = self.request("GET", route + "/commits", self.alice_token)
        self.assertEqual(len(page["items"]), 2)
        self.assertIsNone(page["next_offset"])
        self.assertEqual(page["items"][0]["subject"], "update readme")
        head_oid = page["items"][0]["oid"]
        base_oid = page["items"][1]["oid"]
        _, first, _ = self.request("GET", route + "/commits?limit=1", self.alice_token)
        self.assertEqual(len(first["items"]), 1)
        self.assertEqual(first["next_offset"], 1)
        _, second, _ = self.request("GET", route + "/commits?limit=1&offset=1", self.alice_token)
        self.assertEqual(second["items"][0]["subject"], "initial")
        self.assertIsNone(second["next_offset"])

        _, detail, _ = self.request("GET", route + "/commits/" + head_oid, self.alice_token)
        self.assertEqual(detail["oid"], head_oid)
        self.assertEqual(detail["stats"]["files_changed"], 1)
        self.assertEqual(detail["files"][0]["path"], "README.md")
        self.assertEqual(detail["files"][0]["status"], "modified")
        self.assertFalse(detail["files"][0]["binary"])
        self.assertEqual(detail["message"], "update readme\n")

        _, root, _ = self.request("GET", route + "/tree", self.alice_token)
        entries = {item["name"]: item for item in root["items"]}
        self.assertIn("src", entries)
        self.assertEqual(entries["src"]["type"], "tree")
        self.assertIsNone(entries["src"]["size"])
        self.assertEqual(entries["src"]["path"], "src")
        self.assertEqual(entries["README.md"]["type"], "blob")
        self.assertGreater(entries["README.md"]["size"], 0)
        _, nested, _ = self.request("GET", route + "/tree?path=src", self.alice_token)
        self.assertEqual(nested["path"], "src")
        self.assertEqual(nested["items"][0]["path"], "src/main.cpp")
        blob_oid = nested["items"][0]["oid"]

        _, blob, _ = self.request("GET", route + "/blobs/" + blob_oid, self.alice_token)
        self.assertEqual(blob["oid"], blob_oid)
        self.assertEqual(blob["encoding"], "base64")
        self.assertEqual(blob["size"], len("int main() { return 0; }\n"))
        self.assertEqual(base64.b64decode(blob["content"]).decode("utf-8"),
                         "int main() { return 0; }\n")

        _, diff, _ = self.request(
            "GET", route + "/diff?base=" + base_oid + "&head=" + head_oid, self.alice_token)
        self.assertEqual(diff["base"]["oid"], base_oid)
        self.assertEqual(diff["head"]["oid"], head_oid)
        self.assertEqual(diff["stats"]["files_changed"], 1)
        self.assertIn("README.md", diff["patch"])
        self.assertEqual(diff["files"][0]["path"], "README.md")

        self.request("GET", route + "/commits?ref=refs/heads/missing", self.alice_token, expected=409)
        self.request("GET", route + "/commits?ref=main", self.alice_token, expected=400)
        self.request("GET", route + "/commits?limit=101", self.alice_token, expected=400)
        self.request("GET", route + "/commits?offset=-1", self.alice_token, expected=400)
        self.request("GET", route + "/commits?unknown=1", self.alice_token, expected=400)
        self.request("GET", route + "/tree?path=../etc", self.alice_token, expected=400)
        self.request("GET", route + "/tree?ref=refs/heads/missing", self.alice_token, expected=409)
        self.request("GET", route + "/blobs/not-an-oid", self.alice_token, expected=400)
        self.request("GET", route + "/diff?base=" + base_oid, self.alice_token, expected=400)
        self.request("GET", route + "/refs", self.bob_token, expected=404)

        self.request("POST", route + "/archive", self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=200)
        _, archived_refs, _ = self.request("GET", route + "/refs", self.alice_token)
        self.assertEqual(len(archived_refs["items"]), 1)

        self.request("DELETE", route, self.alice_token, headers={"If-Match": '"v2"'}, expected=204)
        self.request("GET", route + "/refs", self.alice_token, expected=404)
        self.request("GET", route + "/commits", self.alice_token, expected=404)
