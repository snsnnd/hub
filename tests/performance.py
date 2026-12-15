#!/usr/bin/env python3
"""Opt-in, non-gating HTTP and Agent-write latency/concurrency characterization for Hub."""
import argparse
import concurrent.futures
import json
import pathlib
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request
import uuid


def request(base, method, path, token=None, body=None):
    headers = {}
    if token:
        headers["Authorization"] = "Bearer " + token
    data = None
    if body is not None:
        headers["Content-Type"] = "application/json"
        data = json.dumps(body).encode()
    req = urllib.request.Request(base + path, data=data, headers=headers, method=method)
    started = time.perf_counter_ns()
    try:
        with urllib.request.urlopen(req, timeout=15) as response:
            response.read()
            return response.status, (time.perf_counter_ns() - started) / 1_000_000
    except urllib.error.HTTPError as error:
        error.read()
        return error.code, (time.perf_counter_ns() - started) / 1_000_000
    except (urllib.error.URLError, OSError, TimeoutError):
        return 0, (time.perf_counter_ns() - started) / 1_000_000


def json_request(base, method, path, token, body):
    headers = {"Authorization": "Bearer " + token, "Content-Type": "application/json"}
    req = urllib.request.Request(base + path, data=json.dumps(body).encode(),
                                 headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=15) as response:
        return json.loads(response.read())


def percentile(values, fraction):
    if not values:
        return None
    ordered = sorted(values)
    index = min(len(ordered) - 1, int(round((len(ordered) - 1) * fraction)))
    return ordered[index]


def benchmark(base, path, token, count, concurrency, method="GET", expected=200,
              body_factory=None):
    started = time.perf_counter()

    def invoke(index):
        body = body_factory(index) if body_factory else None
        return request(base, method, path, token, body)

    with concurrent.futures.ThreadPoolExecutor(max_workers=concurrency) as pool:
        samples = list(pool.map(invoke, range(count)))
    elapsed = max(time.perf_counter() - started, 1e-9)
    latencies = [latency for status, latency in samples if status == expected]
    return {
        "path": path,
        "method": method,
        "expected_status": expected,
        "requests": count,
        "concurrency": concurrency,
        "success": len(latencies),
        "errors": len(samples) - len(latencies),
        "throughput_per_second": len(samples) / elapsed,
        "successful_throughput_per_second": len(latencies) / elapsed,
        "p50_ms": percentile(latencies, 0.50),
        "p95_ms": percentile(latencies, 0.95),
        "p99_ms": percentile(latencies, 0.99),
        "max_ms": max(latencies) if latencies else None,
        "statuses": {str(status): sum(1 for item_status, _ in samples if item_status == status)
                     for status in sorted({item_status for item_status, _ in samples})},
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", type=pathlib.Path, required=True)
    parser.add_argument("--admin", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path)
    parser.add_argument("--requests", type=int, default=100)
    parser.add_argument("--concurrency", type=int, default=4)
    args = parser.parse_args()
    args.server = args.server.resolve(strict=True)
    args.admin = args.admin.resolve(strict=True)
    if args.output:
        args.output = args.output.resolve()
    if args.requests < 1 or args.concurrency < 1:
        parser.error("requests and concurrency must be positive")

    password = "Perf-test-password-2026"
    with tempfile.TemporaryDirectory(prefix="hub-perf-") as temporary:
        root = pathlib.Path(temporary)
        data = root / "data"
        subprocess.run([str(args.admin), "init", "--data-dir", str(data), "--username", "admin",
                        "--password-stdin"], input=password + "\n", text=True, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, cwd=root)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        log = (root / "server.log").open("w", encoding="utf-8")
        process = subprocess.Popen([str(args.server), "--data-dir", str(data), "--host",
                                     "127.0.0.1", "--port", str(port)], stdout=log,
                                    stderr=subprocess.STDOUT, cwd=root)
        base = "http://127.0.0.1:" + str(port)
        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                if process.poll() is not None:
                    raise RuntimeError("server exited during startup")
                try:
                    status, _ = request(base, "GET", "/health/ready")
                    if status == 200:
                        break
                except (OSError, urllib.error.URLError):
                    pass
                time.sleep(0.05)
            else:
                raise RuntimeError("server did not become ready")
            body = json.dumps({"username": "admin", "password": password}).encode()
            login = urllib.request.Request(base + "/api/v1/auth/login", data=body,
                                           headers={"Content-Type": "application/json"}, method="POST")
            with urllib.request.urlopen(login, timeout=15) as response:
                token = json.loads(response.read())["access_token"]
            project = json_request(base, "POST", "/api/v1/projects", token,
                                   {"slug": "perf-" + uuid.uuid4().hex[:12], "name": "Performance"})
            repository = json_request(
                base, "POST", "/api/v1/projects/" + project["id"] + "/repositories", token,
                {"slug": "perf-repo-" + uuid.uuid4().hex[:8], "name": "Performance repo"})
            account = json_request(base, "POST", "/api/v1/service-accounts", token,
                                   {"name": "perf-agent-" + uuid.uuid4().hex[:8]})
            json_request(base, "POST", "/api/v1/projects/" + project["id"] + "/grants", token,
                         {"subject_type": "service_account", "subject_id": account["id"],
                          "role": "maintainer"})
            agent = json_request(
                base, "POST", "/api/v1/service-accounts/" + account["id"] + "/tokens", token,
                {"name": "perf-writer", "scopes": ["repository.read", "repository.write",
                                                      "repository.refs.manage"],
                 "repository_ids": [repository["id"]], "expires_in_days": 1})
            seed = json_request(
                base, "POST", "/api/v1/repositories/" + repository["id"] + "/commits", token,
                {"branch": "refs/heads/main", "expected_head_oid": None, "message": "seed",
                 "changes": [{"op": "upsert", "path": "seed.txt", "text": "seed"}]})
            agent_refs_path = "/api/v1/repositories/" + repository["id"] + "/refs"
            results = [benchmark(base, "/health/live", None, args.requests, args.concurrency),
                       benchmark(base, "/api/v1/projects?limit=50", token, args.requests,
                                 args.concurrency),
                       benchmark(base, agent_refs_path, agent["access_token"], args.requests,
                                 args.concurrency, method="POST", expected=201,
                                 body_factory=lambda index: {
                                     "name": "refs/heads/agent/perf-" + str(index) + "-" + uuid.uuid4().hex[:8],
                                     "oid": seed["head_oid"]})]
            result = {"environment": {"server": str(args.server), "requests": args.requests,
                                       "concurrency": args.concurrency}, "benchmarks": results}
            rendered = json.dumps(result, ensure_ascii=False, indent=2) + "\n"
            if args.output:
                args.output.write_text(rendered, encoding="utf-8")
            print(rendered, end="")
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            log.close()


if __name__ == "__main__":
    main()
