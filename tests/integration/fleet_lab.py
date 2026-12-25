"""Isolated AnyDrip runtime with real 9Router 0.6.5 under the supervisor.

Temporary state only. Loopback fixtures: upstream, HTTP proxies, proxy list source.
Never reads user databases, never contacts public proxies or AI services.
"""

import contextlib
import http.client
import json
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import tempfile
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from provider_fixtures import HOST, KEY, endpoint, expect, request, url

ROOT = Path(__file__).resolve().parents[2]
MODEL = "org/model/slash"
COMBO = "lab-combo"
CLIENT_HEADER = "x-anydrip-client-id"
MACHINE_HEADER = "x-anydrip-machine-id"
# Fast reconciliation so each scenario fits a CI budget. proxy.reserve 0 keeps phase ready at count.
FAST = {"fleet.reconcileSec": 1, "fleet.backoffMs": 100, "fleet.backoffMaxSec": 2,
        "proxy.recheckSec": 1, "proxy.reserve": 0}


def free_port():
    with socket.socket() as probe:
        probe.bind((HOST, 0))
        return probe.getsockname()[1]


def wait_until(predicate, label, seconds=60):
    end = time.monotonic() + seconds
    last, error = None, None
    while time.monotonic() < end:
        try:
            last = predicate()
            if last:
                return last
        except (OSError, ValueError, KeyError, AssertionError) as exc:
            error = repr(exc)
        time.sleep(0.2)
    raise AssertionError(f"timeout waiting for {label}: last={last!r} error={error}")


def port_of(text):
    """Port of 'http://127.0.0.1:1234' or '127.0.0.1:1234' values."""
    match = re.search(r":(\d+)/?$", str(text))
    expect(match is not None, f"proxy value has a port: {text!r}")
    return int(match.group(1))


def kill(server):
    """Stop serving and close the listener so new connections are refused."""
    server.shutdown()
    server.server_close()


class _List(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        body = self.server.body.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


@contextlib.contextmanager
def list_server():
    """Loopback proxy list source. The test sets `body` to the proxy lines it wants listed."""
    server = ThreadingHTTPServer((HOST, 0), _List)
    server.body = ""
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        yield server
    finally:
        kill(server)


def link_release(release, state):
    """Junction to the pinned, locally cached 9Router release. Only the link is created in temp state."""
    pinned = json.loads((ROOT / "config/release.json").read_text())
    expect(pinned["version"] == "0.6.5", "runner requires pinned 0.6.5")
    source = release.resolve()
    receipt = json.loads((source / "receipt.json").read_text())
    expect(receipt["integrity"] == pinned["integrity"], "cached release receipt matches pinned integrity")
    expect((source / "package/app/server.js").is_file(), "installed 9Router release required")
    target = state / "releases" / pinned["version"]
    target.parent.mkdir(parents=True, exist_ok=True)
    if os.name == "nt":
        subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(target), str(source)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        target.symlink_to(source, target_is_directory=True)
    # A restart keeps the first data snapshot: the 9Router state must survive the supervisor.
    if not (state / "active.json").exists():
        record = {"active": dict(pinned, data=str(uuid.uuid4())), "previous": None}
        (state / "active.json").write_text(json.dumps(record))
    return target


class Lab:
    """One isolated runtime. Use as a context manager; teardown stops every process it started."""

    def __init__(self, exe, node, release, proxies=5):
        self.exe, self.node, self.release = exe, node, release
        self.stack = contextlib.ExitStack()
        self.folder = Path(self.stack.enter_context(tempfile.TemporaryDirectory(
            prefix="anydrip-fleet-", ignore_cleanup_errors=True)))
        self.upstream = self.stack.enter_context(endpoint())
        self.proxies = [self.stack.enter_context(endpoint()) for _ in range(proxies)]
        self.source = self.stack.enter_context(list_server())
        self.process = None
        self.ports = {}
        self.cookie = ""
        self.link = None

    # Lifecycle

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, kind, value, trace):
        if kind is not None:
            self.report_log()
        self.close()
        return False

    def report_log(self, lines=60):
        """On failure, show the supervisor log tail before the temporary state is removed."""
        with contextlib.suppress(OSError):
            tail = (self.folder / "supervisor.log").read_text(errors="replace").splitlines()[-lines:]
            print("--- supervisor.log tail ---\n" + "\n".join(tail), flush=True)

    def close(self):
        """Stop the runtime, then release fixtures. Idempotent."""
        self.stop()
        self.stack.close()

    def start(self):
        state = self.folder
        self.link = link_release(self.release, state)
        if not self.ports:  # a restart reuses the same listeners, like a user's saved ports
            self.ports = {"gateway": free_port(), "admin": free_port(), "router": free_port()}
        expect(len(set(self.ports.values())) == 3, "distinct listeners")
        (state / "runtime.json").write_text(json.dumps({
            "system.gatewayPort": self.ports["gateway"], "system.adminPort": self.ports["admin"],
            "system.routerPort": self.ports["router"], "system.openBrowser": False,
            "system.autoUpdate": False, "system.autoRestart": False, "system.updateCheckHours": 0,
        }))
        self.log = (state / "supervisor.log").open("ab")
        env = dict(os.environ, ANYDRIP_HOME=str(state), ANYDRIP_BIN=str(self.exe),
                   ANYDRIP_HEADLESS="1", ANYDRIP_KEY_LAB=KEY)
        self.process = subprocess.Popen(
            [self.node, str(ROOT / "apps/supervisor/start.mjs")], cwd=ROOT, env=env,
            stdout=self.log, stderr=self.log,
            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0)
        wait_until(lambda: self.alive() and self.call("runtime", action="status")[1].get("running"),
                   "supervisor running", 60)
        code, value, headers = self.call("runtime", action="connect", password=KEY)
        expect(code == 200 and value.get("connected") and "Set-Cookie" in headers, "dashboard session")
        self.cookie = headers["Set-Cookie"].split(";")[0]
        wait_until(lambda: self.router("/api/providers") is not None, "9Router answering", 90)

    def alive(self):
        return self.process is not None and self.process.poll() is None

    def stop(self):
        if self.process is None:
            return
        if self.process.poll() is None:
            with contextlib.suppress(Exception):
                self.call("runtime", action="stop")
            if self.process.poll() is None:
                self.process.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGTERM)
                try:
                    self.process.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait(timeout=5)
        self.log.close()
        if self.link is not None:
            # Remove only the junction; never recurse into the cached release.
            if os.name == "nt":
                os.rmdir(self.link)
            else:
                self.link.unlink()
            self.link = None

    # Admin API (AnyDrip) and 9Router API (real, read through its own router port)

    def call(self, op, **fields):
        status, data, headers = request(self.ports["admin"], "/control",
                                        json.dumps(dict(op=op, **fields)).encode(),
                                        {"Content-Type": "application/json", "X-AnyDrip": "1"})
        return status, json.loads(data or b"{}"), headers

    def ctl(self, op, **fields):
        status, value, _ = self.call(op, **fields)
        expect(status == 200, f"{op} {fields.get('action', '')}: {status} {value}")
        return value

    def router(self, path, method="GET", body=None):
        """Returns parsed JSON for 2xx, None otherwise. Callers assert on what they need."""
        headers = {"Cookie": self.cookie, "Content-Type": "application/json"} if self.cookie else {}
        raw = None if body is None else json.dumps(body).encode()
        status, data, _ = request(self.ports["router"], path, raw, headers, method=method)
        return json.loads(data or b"{}") if 200 <= status < 300 else None

    def set(self, values):
        return self.ctl("settings", values=values)

    def save_source(self, name="lab", trusted=True):
        return self.ctl("sources", action="save", source={
            "name": name, "url": url(self.source) + "/proxies.txt", "protocol": "http",
            "enabled": True, "trusted": trusted})

    def publish(self, servers):
        """Serve the given proxy fixtures from the list source."""
        self.source.body = "".join(f"{HOST}:{p.server_port}\n" for p in servers)

    def fleets(self):
        return self.ctl("fleets", action="list")["fleets"]

    def fleet(self, fleet_id):
        return next(f for f in self.fleets() if f["id"] == fleet_id)

    def wait_phase(self, fleet_id, phase, ready=None, seconds=90):
        seen = {}

        def check():
            seen.update(self.fleet(fleet_id))
            if seen["phase"] == phase and (ready is None or seen["ready"] == ready):
                return seen
            return None
        try:
            return wait_until(check, f"fleet phase {phase} ready={ready}", seconds)
        except AssertionError as exc:
            raise AssertionError(f"{exc}; last fleet status={json.dumps(seen)[:2000]}") from None

    def chat(self, key, body, stream=False, timeout=15):
        """Client request through the input relay (gateway port)."""
        payload = dict(body, model=body.get("model", COMBO), stream=stream)
        return request(self.ports["gateway"], "/v1/chat/completions", json.dumps(payload).encode(),
                       {"Content-Type": "application/json", "Authorization": "Bearer " + key},
                       timeout=timeout)

    def inference_key(self):
        value = self.router("/api/keys", "POST", {"name": "fleet-lab"})
        expect(value and value.get("key"), "9Router inference key")
        return value["key"]

    # Fixture views

    def origin_posts(self, marker):
        """Upstream chat POSTs carrying this marker, with identity headers as received."""
        with self.upstream.lock:
            return [e for e in self.upstream.seen if e["method"] == "POST"
                    and e["path"].endswith("/v1/chat/completions") and marker.encode() in e["body"]]

    def proxy_hits(self, marker):
        """Which proxy fixture ports carried this marker's request, one entry per hit."""
        hits = []
        for proxy in self.proxies:
            with proxy.lock:
                for event in proxy.seen:
                    if event["method"] == "POST" and marker.encode() in event["body"]:
                        hits.append(proxy.server_port)
        return hits


def fleet_body(lab, count=5, strategy="round-robin", mode="exclusive", **changes):
    body = {"name": "Fleet", "enabled": True, "count": count,
            "combo": {"name": COMBO, "strategy": strategy},
            "upstream": {"kind": "openai-compatible", "apiType": "chat", "baseUrl": url(lab.upstream) + "/v1",
                         "keyEnv": "ANYDRIP_KEY_LAB", "models": [MODEL]},
            "proxy": {"mode": mode, "protocols": ["http"]}}
    body.update(changes)
    return body


def admit(lab, servers, manual=False):
    """Make these proxy fixtures candidates. manual=True is diagnostic only (see fleet_runtime)."""
    if manual:
        lab.ctl("proxies", action="add", text="\n".join(f"{HOST}:{p.server_port}" for p in servers))
    else:
        lab.publish(servers)
        lab.save_source("lab", trusted=True)


def setup(lab, count=5, servers=None, manual=False, settings=None, **changes):
    """Settings, one trusted proxy source, one fleets/save. Returns the fleet id."""
    servers = lab.proxies if servers is None else servers
    lab.set(dict(FAST, **{"proxy.admission": "trusted-sources",
                          "proxy.checkUrl": url(lab.upstream) + "/health"}, **(settings or {})))
    admit(lab, servers, manual)
    fleet = lab.ctl("fleets", action="save", fleet=fleet_body(lab, count=count, **changes))["fleet"]
    return fleet["id"]


def router_view(lab):
    """9Router's own state, read through its API: connections by id, nodes by id, and the combo."""
    connections = {c["id"]: c for c in lab.router("/api/providers")["connections"]}
    nodes = {n["id"]: n for n in lab.router("/api/provider-nodes")["nodes"]}
    combo = next((c for c in lab.router("/api/combos")["combos"] if c["name"] == COMBO), None)
    return connections, nodes, combo


def ref_of(lab, connection_id):
    """The combo reference (prefix/model) that a connection is reachable through."""
    connections, nodes, _ = router_view(lab)
    return nodes[connections[connection_id]["provider"]]["prefix"] + "/" + MODEL


def kill_proxy(lab, port):
    """Stop serving on one proxy fixture and close its listener, so connections are refused."""
    kill(next(p for p in lab.proxies if p.server_port == port))


def gateway_pid(lab):
    """PID of the gateway child that this supervisor started, matched by parent and image name."""
    command = (f"Get-CimInstance Win32_Process -Filter 'ParentProcessId={lab.process.pid}' | "
               f"Where-Object {{ $_.Name -eq '{Path(lab.exe).name}' }} | ForEach-Object {{ $_.ProcessId }}")
    out = subprocess.run(["powershell.exe", "-NoProfile", "-Command", command],
                         capture_output=True, text=True, timeout=60).stdout
    pids = [int(token) for token in out.split()]
    expect(len(pids) == 1, f"exactly one gateway child of this supervisor, got {pids}")
    return pids[0]


def kill_gateway(lab):
    """Simulate a crash of the gateway process only: the supervisor and 9Router keep running."""
    pid = gateway_pid(lab)
    if os.name == "nt":
        subprocess.run(["taskkill", "/PID", str(pid), "/F"], check=True, stdout=subprocess.DEVNULL)
    else:
        os.kill(pid, signal.SIGKILL)
    return pid
