"""Loopback-only harness and upstream simulator. Identities stay in this process."""

import argparse
import collections
import concurrent.futures
import contextlib
import http.client
import json
import os
import pathlib
import socket
import struct
import subprocess
import tempfile
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HOST = "127.0.0.1"
ROOT = pathlib.Path(__file__).resolve().parents[2]
CHAT = "/v1/chat/completions"
GOOD = b'{"choices":[{"message":{"content":"ok","reasoning_content":"thinking"},"finish_reason":"stop"}]}'
DELTA = b'data: {"choices":[{"delta":{"content":"ok"}}]}\r\n\r\n'
END = b"data: [DONE]\r\n\r\n"
TOOL = (
    b'data: {"choices":[{"delta":{"tool_calls":[{"index":0,"function":{"name":"go","arguments":"{"}}]}}]}\n\n'
    b'data: {"choices":[{"delta":{"tool_calls":[{"index":0,"function":{"arguments":"}"}}]},"finish_reason":"tool_calls"}]}\n\n'
)


class Mock(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def respond(self, body, status=200, mime="application/json", wait=None):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("X-Lab", "ok")
        self.send_header("Content-Length", str(len(body)))
        if wait is not None:
            self.send_header("Retry-After", str(wait))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path.startswith("http://"):
            self.server.probes.append(dict(self.headers))
            return self.respond(b"", self.server.probe_status)
        if self.path.startswith("/api/proxy-pools"):
            if "/proxy-pools/" in self.path:
                return self.respond(
                    {"proxyPool": self.server.pools[self.path.split("/")[-1]]}
                )
            return self.respond({"proxyPools": list(self.server.pools.values())})
        if self.path.startswith("/api/translator"):
            return self.respond({"logs": self.server.lines})
        if self.path == "/api/providers":
            return self.respond(
                {"connections": [{"name": "lab", "apiKey": "secret-hidden"}]}
            )
        return self.respond({"path": self.path})

    def do_DELETE(self):
        self.server.pools.pop(self.path.split("/")[-1])
        self.respond({"success": True})

    def do_PUT(self):
        self.do_POST()

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if self.path.startswith("/api/proxy-pools"):
            row = json.loads(body)
            if row["name"] == self.server.block_slot:
                return self.respond({}, 503)
            key = (
                self.path.split("/")[-1]
                if self.command == "PUT"
                else str(len(self.server.pools) + 1)
            )
            self.server.pools[key] = dict(row, id=key)
            return self.respond({"proxyPool": self.server.pools[key]}, 201)
        if self.path.startswith("/v1/echo"):
            return self.respond(body, mime="application/octet-stream")
        name = self.headers.get("X-Lab-Case", "normal")
        with self.server.lock:
            self.server.hits[name] += 1
            n = self.server.hits[name]
            self.server.seen.append((name, time.monotonic(), body, self.headers))
            spec = self.server.profiles.get(name, {})
            scope = spec.get("quotaBy", ["account", "session"])
            key = tuple((field, spec.get(field, name)) for field in scope)
            self.server.usage[key] += 1
            if (
                spec.get("quota") is not None
                and self.server.usage[key] + spec.get("history", 0) > spec["quota"]
            ):
                return self.respond({"error": "quota"}, 429, wait=120)
            steps = spec.get("steps", [name])
            step = steps[min(n - 1, len(steps) - 1)]
        if step.isdecimal():
            return self.respond(
                {"error": "upstream"}, int(step), wait=1 if step == "429" else None
            )
        if step == "reset":
            fmt = "HH" if os.name == "nt" else "ii"
            self.connection.setsockopt(
                socket.SOL_SOCKET, socket.SO_LINGER, struct.pack(fmt, 1, 0)
            )
            self.connection.close()
            return
        if step == "disconnect":
            self.connection.close()
            return
        if step == "empty":
            return self.respond(b"")
        if step == "bad":
            return self.respond(b"{")
        if step == "auth":
            return self.respond({"error": {"type": "authentication_error"}})
        if step == "slow":
            time.sleep(spec.get("delay", 0.3))
        if step == "error":
            return self.respond({"error": {"message": "fetch failed"}})
        if step == "broken_tool":
            return self.respond(
                TOOL.split(b"\n\n")[0] + b"\n\n" + END, mime="text/event-stream"
            )
        if step == "bad_event":
            return self.respond(b"data: {\n\n", mime="text/event-stream")
        if step == "tools":
            return self.respond(TOOL + END, mime="text/event-stream")
        if step in ("stream", "cut"):
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            self.wfile.write(DELTA)
            self.wfile.flush()
            time.sleep(0.25)
            if step == "stream":
                self.wfile.write(END)
            return
        self.respond(GOOD)


@contextlib.contextmanager
def server(profiles=None):
    s = ThreadingHTTPServer((HOST, 0), Mock)
    s.lock = threading.Lock()
    s.hits = collections.Counter()
    s.usage = collections.Counter()
    s.profiles = profiles or {}
    s.lines = ["starting"]
    s.pools = {}
    s.probes = []
    s.probe_status = 204
    s.block_slot = ""
    s.seen = []
    s.handle_error = lambda *args: None
    threading.Thread(target=s.serve_forever, daemon=True).start()
    try:
        yield s
    finally:
        s.shutdown()
        s.server_close()


def free():
    with socket.socket() as sock:
        sock.bind((HOST, 0))
        return sock.getsockname()[1]


def call(
    port,
    case="normal",
    body=b'{"model":"oc/lab","messages":[]}',
    path=CHAT,
    headers=None,
):
    h = http.client.HTTPConnection(
        HOST, port, timeout=160 if path == "/control" else 12
    )
    try:
        h.request(
            "POST",
            path,
            body,
            {"Content-Type": "application/json", "X-Lab-Case": case, **(headers or {})},
        )
        r = h.getresponse()
        return r.status, r.read(), dict(r.getheaders())
    finally:
        h.close()


def control(port, op, **kwargs):
    code, body, _ = call(
        port,
        body=json.dumps(dict(op=op, **kwargs)).encode(),
        path="/control",
        headers={"X-AnyDrip": "1"},
    )
    assert code == 200, (code, body)
    return json.loads(body)


def events(ctl, since=0, **filters):
    """Stored events after id `since`, oldest first."""
    rows = ctl("events", filter=filters, limit=1000)["rows"]
    return sorted((row for row in rows if row["id"] > since), key=lambda row: row["id"])


def last_event_id(ctl):
    rows = ctl("events", limit=1)["rows"]
    return rows[0]["id"] if rows else 0


def wait_event(ctl, since, pick, label, seconds=6, **filters):
    """Polls stored events after `since` until `pick(rows)` returns a truthy value."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if value := pick(events(ctl, since, **filters)):
            return value
        time.sleep(0.05)
    raise AssertionError("timed out: " + label)


@contextlib.contextmanager
def gateway(exe, up, state, env=None):
    api, admin = free(), free()
    p = subprocess.Popen(
        [
            str(exe),
            "--port",
            str(api),
            "--admin",
            str(admin),
            "--state",
            state,
            "--router",
            up,
            "--probe",
            "http://127.0.0.1:1/health",
            "--sources",
            state,
            "--ui",
            str(ROOT / "apps/console"),
        ],
        env=env,
        stdout=subprocess.DEVNULL,
    )
    try:
        for i in range(150):
            if p.poll() is not None:
                raise RuntimeError(f"gateway exited {p.returncode}")
            try:
                with socket.create_connection((HOST, admin), timeout=0.1):
                    break
            except OSError:
                time.sleep(0.02)
        yield api, admin
    finally:
        p.terminate()
        p.wait(timeout=10)


def run():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe", type=pathlib.Path)
    ap.add_argument("scenario", type=pathlib.Path)
    ap.add_argument("--report", type=pathlib.Path, required=True)
    ap.add_argument("--compare", type=pathlib.Path)
    args = ap.parse_args()
    scenario = json.loads(args.scenario.read_text(encoding="utf-8"))
    profiles = scenario["instances"]
    with (
        tempfile.TemporaryDirectory() as state,
        server(profiles) as s,
        gateway(args.exe, f"http://{HOST}:{s.server_port}", state) as (port, a),
    ):
        result = control(a, "settings", body=scenario["settings"])
        assert result.get("ok"), result

        def invoke(name):
            t = time.monotonic()
            profile = profiles[name]
            payload = json.dumps(
                {"model": profile.get("model", "lab/test"), "messages": []}
            ).encode()
            try:
                code = call(port, name, payload, headers={"X-AnyDrip-Harness": name})[0]
            except http.client.IncompleteRead:
                code = "truncated"
            except TimeoutError:
                code = "client_timeout"
            except ConnectionError:
                code = "disconnected"
            return dict(
                instance=name, status=code, ms=round((time.monotonic() - t) * 1000)
            )

        with concurrent.futures.ThreadPoolExecutor(
            max_workers=min(32, scenario.get("workers", 4))
        ) as pool:
            reports = list(pool.map(invoke, scenario["requests"]))
        metrics = control(a, "summary")["gateway"]
        output = dict(
            scenario=scenario, results=reports, attempts=dict(s.hits), metrics=metrics
        )
        if args.compare:
            prev = json.loads(args.compare.read_text())["metrics"]
            output["delta"] = {
                k: metrics[k] - prev[k]
                for k in ("avgMs", "success", "failed", "retry", "avgWait")
            }
        args.report.write_text(json.dumps(output, indent=2))
        print(json.dumps(metrics))


if __name__ == "__main__":
    run()
