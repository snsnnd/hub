"""Runner lifecycle regression tests against a small HTTP fixture (no Hub routing)."""
import argparse
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


ATTEMPT = "01234567-89ab-4cde-8012-3456789abcde"


class Fixture:
    def __init__(self, steps, artifacts=None, cancel=False, fail_step_log=False,
                 health_check=None):
        self.pipeline = {"version": 1, "steps": steps}
        if artifacts is not None:
            self.pipeline["artifact_paths"] = artifacts
        if health_check is not None:
            self.pipeline["health_check"] = health_check
        self.cancel = cancel
        self.fail_step_log = fail_step_log
        self.logs = []
        self.artifacts = []
        self.result = None
        self.heartbeats = 0
        archive = io.BytesIO()
        with tarfile.open(fileobj=archive, mode="w") as output:
            content = b"runner lifecycle fixture\n"
            info = tarfile.TarInfo("source.txt")
            info.size = len(content)
            output.addfile(info, io.BytesIO(content))
        self.source = archive.getvalue()
        fixture = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def reply(self, status, body=b""):
                if not isinstance(body, bytes):
                    body = json.dumps(body).encode()
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                if self.path.endswith("/source"):
                    self.reply(200, fixture.source)
                else:
                    self.reply(404)

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
                if self.path == "/api/v1/runner/claim":
                    self.reply(200, {"id": "test-job", "attempt_detail": {
                        "id": ATTEMPT, "fencing_token": 1},
                        "pipeline_json": json.dumps(fixture.pipeline)})
                elif self.path.endswith("/start"):
                    self.reply(204)
                elif self.path.endswith("/heartbeat"):
                    fixture.heartbeats += 1
                    self.reply(200, {"cancel_requested": fixture.cancel})
                elif self.path.endswith("/logs"):
                    log = json.loads(body)
                    fixture.logs.append(log)
                    self.reply(500 if fixture.fail_step_log and log["text"].startswith("step ") else 204)
                elif self.path.endswith("/artifacts"):
                    fixture.artifacts.append((self.headers["X-Artifact-Name"], body))
                    self.reply(201)
                elif self.path.endswith("/result"):
                    fixture.result = json.loads(body)
                    self.reply(204)
                else:
                    self.reply(404)

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *_):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()


def step(code):
    return {"executable": sys.executable, "args": ["-I", "-c", code], "timeout_seconds": 90}


def run(runner, fixture, root):
    with fixture:
        result = subprocess.run([
            str(runner), "--server", f"http://127.0.0.1:{fixture.server.server_port}",
            "--token", "hub_runner_fixture", "--work-dir", "work space", "--once"],
            cwd=root, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=40)
    workspace = root / "work space" / ATTEMPT
    assert not workspace.exists(), f"workspace leaked: {workspace}"
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runner", required=True, type=Path)
    args = parser.parse_args()
    runner = args.runner.resolve()
    with tempfile.TemporaryDirectory(prefix="hub-runner-tests-") as temp:
        root = Path(temp)
        fixture = Fixture([step("from pathlib import Path; Path('dist').mkdir(); "
                                "Path('dist/out.txt').write_text('artifact')")], ["dist"])
        result = run(runner, fixture, root)
        assert result.returncode == 0, result.stderr
        assert fixture.result["state"] == "succeeded", fixture.result
        assert fixture.artifacts == [("dist/out.txt", b"artifact")], fixture.artifacts

        # A deploy pipeline may append an argv-only health check.
        fixture = Fixture([step("pass")], health_check=step("pass"))
        result = run(runner, fixture, root)
        assert result.returncode == 0, result.stderr
        assert fixture.result["state"] == "succeeded", fixture.result
        assert any("health check" in log["text"] for log in fixture.logs), fixture.logs

        fixture = Fixture([step("pass")], health_check=step("raise SystemExit(5)"))
        result = run(runner, fixture, root)
        assert result.returncode == 0, result.stderr
        assert fixture.result["state"] == "failed", fixture.result
        assert fixture.result["error_code"] == "HEALTH_CHECK_FAILED", fixture.result

        # This throws after the heartbeat thread has started. It must join rather
        # than invoking std::terminate (SIGABRT on Linux / abort on Windows).
        fixture = Fixture([step("pass")], fail_step_log=True)
        result = run(runner, fixture, root)
        assert result.returncode == 1, (result.returncode, result.stderr)
        assert "log upload failed" in result.stderr, result.stderr

        # Refuse artifact directory links, including links in requested ancestors.
        if os.name != "nt":
            outside = root / "outside"
            outside.mkdir()
            (outside / "secret.txt").write_text("must not upload")
            fixture = Fixture([step("from pathlib import Path; "
                                    "Path('dist').symlink_to(" + repr(str(outside)) +
                                    ", target_is_directory=True)")], ["dist/secret.txt"])
            result = run(runner, fixture, root)
            assert result.returncode == 1, result.stderr
            assert "Artifact links are not allowed" in result.stderr, result.stderr
            assert fixture.artifacts == []

        # A pipeline received from an older/misconfigured server is still checked
        # by the Runner itself, before it touches the local filesystem.
        for path in ["C:/escape", "file:stream", "NUL.txt", "dist/../escape", "dist."]:
            fixture = Fixture([step("pass")], [path])
            result = run(runner, fixture, root)
            assert result.returncode == 1, (path, result.stderr)
            assert "safe portable relative path" in result.stderr, (path, result.stderr)
            assert fixture.artifacts == []

        # Keep a descendant holding all three pipes open. Heartbeat cancellation
        # must terminate the current step, not wait for the 90 second step limit.
        child = "import time; time.sleep(120)"
        fixture = Fixture([step("import subprocess,sys,time; subprocess.Popen([sys.executable,"
                                "'-I','-c'," + repr(child) + "]); time.sleep(120)"),
                           step("raise RuntimeError('next step must not run')")], cancel=True)
        start = time.monotonic()
        result = run(runner, fixture, root)
        assert result.returncode == 0, result.stderr
        assert fixture.heartbeats >= 1
        assert fixture.result["state"] == "canceled", fixture.result
        assert time.monotonic() - start < 35, "current step did not stop promptly"
        assert not any(log["text"].startswith("step 2:") for log in fixture.logs)
    print("PASS: Runner artifacts, relative workspace, heartbeat exception join and current-step cancellation")


if __name__ == "__main__":
    main()
