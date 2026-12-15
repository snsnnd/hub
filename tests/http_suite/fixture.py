import json
import pathlib
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import uuid

from .client import HttpClient
from .git import GitClient


class HttpFixture(HttpClient, GitClient, unittest.TestCase):
    options = None
    process = None
    log_file = None
    saved_logs = ""

    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="hub-http-")
        cls.root = pathlib.Path(cls.temporary.name)
        cls.data_dir = cls.root / "data"
        cls.spec = json.loads(cls.options.spec.read_text(encoding="utf-8"))
        cls.password = "Local-test-password-2026"
        cls.ca_key = cls.root / "ssh-ca.pem"
        try:
            subprocess.run(
                [str(cls.options.admin), "init", "--data-dir", str(cls.data_dir),
                 "--username", "admin", "--password-stdin"],
                input=cls.password + "\n", text=True, check=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                cwd=cls.root, timeout=30,
            )
            subprocess.run(
                [str(cls.options.admin), "ssh-ca", "init", "--output", str(cls.ca_key)],
                check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                cwd=cls.root, timeout=30,
            )
            cls.start_server()
            cls.admin_token = cls.login("admin")
            cls.request("POST", "/api/v1/users", cls.admin_token,
                        {"username": "alice", "password": cls.password}, expected=201)
            cls.request("POST", "/api/v1/users", cls.admin_token,
                        {"username": "bobby", "password": cls.password}, expected=201)
            cls.alice_token = cls.login("alice")
            cls.bob_token = cls.login("bobby")
        except Exception:
            cls.stop_server()
            cls.saved_logs = cls.logs()
            print(cls.saved_logs, file=sys.stderr)
            cls.temporary.cleanup()
            raise

    @classmethod
    def start_server(cls):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            cls.port = listener.getsockname()[1]
        cls.base_url = "http://127.0.0.1:" + str(cls.port)
        cls.log_file = (cls.root / "server.log").open("a", encoding="utf-8")
        cls.process = subprocess.Popen(
            [str(cls.options.server), "--data-dir", str(cls.data_dir),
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
        cls.saved_logs = cls.logs()
        cls.temporary.cleanup()

    def new_project(self):
        slug = "test-" + uuid.uuid4().hex[:16]
        _, project, headers = self.request("POST", "/api/v1/projects", self.alice_token,
                                          {"slug": slug, "name": "演示工程"}, expected=201)
        self.assertEqual(headers["ETag"], '"v1"')
        self.assertEqual(headers["Location"], "/api/v1/projects/" + project["id"])
        return project
