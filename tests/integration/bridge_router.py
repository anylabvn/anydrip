"""9Router API connection reuse, call counts, event visibility and bridge caches.

Loopback fixtures only: a counting 9Router stand-in that speaks HTTP/1.1 keep-alive like the
real Node server, one upstream and two proxies.
"""
import argparse
import contextlib
import json
import os
import sqlite3
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from harness import gateway
from provider_fixtures import HOST, KEY, QuietServer, endpoint, expect, request, until, url
from router_fixture import ResourceHandler

MODEL = "org/model/slash"
FAST = {"fleet.backoffMs": 100, "fleet.reconcileSec": 1, "proxy.recheckSec": 0,
        "proxy.freshSec": 86400, "proxy.reserve": 0, "router.logCheckSec": 0,
        "output.standbyMin": 0, "output.standbyTotal": 0}


class CountingHandler(ResourceHandler):
    protocol_version = "HTTP/1.1"

    def setup(self):
        with self.server.lock:
            self.server.connections += 1
        super().setup()

    def dispatch(self):
        with self.server.lock:
            self.server.api_calls.append((time.monotonic(), self.command, self.path))
        return super().dispatch()


@contextlib.contextmanager
def counting_router():
    server = QuietServer((HOST, 0), CountingHandler)
    server.lock = threading.Lock()
    server.forward = request
    server.seen, server.writes, server.api_calls, server.connections = [], [], [], 0
    server.rows = {k: {} for k in ("provider-nodes", "providers", "combos", "proxy-pools")}
    server.serial, server.fault, server.arm_corrupt, server.corrupt = 0, None, None, None
    server.discovery_fail = False
    server.settings = {"comboStrategy": "fallback", "comboStickyRoundRobinLimit": 1,
                       "comboStrategies": {}, "providerStrategies": {"foreign": {"mode": "keep"}}}
    server.identity_status = {}
    server.inference_statuses = []
    server.release, server.cancelled = threading.Event(), threading.Event()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        yield server
    finally:
        server.release.set()
        server.shutdown()
        server.server_close()


def ctl(admin, op, **fields):
    status, body, _ = request(admin, "/control", json.dumps(dict(op=op, **fields)).encode(),
                              {"Content-Type": "application/json", "X-AnyDrip": "1"})
    expect(status == 200, f"{op}: {status} {body[:200]!r}")
    return json.loads(body)


def stored(folder, key):
    with contextlib.closing(sqlite3.connect(str(Path(folder) / "gateway.sqlite"))) as db:
        return json.loads(db.execute("SELECT v FROM data WHERE k=?", (key,)).fetchone()[0])


def bridge_call(admin, fleet, credential, body=None, member=None):
    headers = {"Content-Type": "application/json", "Authorization": "Bearer " + credential}
    if member:
        headers["X-AnyDrip-Probe"] = member["id"]
    return request(admin, f"/bridge/{fleet['id']}/v1/chat/completions",
                   json.dumps(body or {"model": MODEL, "messages": []}).encode(), headers)


def run(exe):
    with counting_router() as router, endpoint() as upstream, \
            contextlib.ExitStack() as stack, tempfile.TemporaryDirectory() as folder:
        proxies = [stack.enter_context(endpoint()) for _ in range(2)]
        env = dict(os.environ, ANYDRIP_KEY_LAB=KEY)
        env.pop("ANYDRIP_MANAGER", None)
        with gateway(exe, url(router), folder, env=env) as (_, admin):
            ctl(admin, "settings", values=dict(FAST, **{"proxy.checkUrl": url(upstream) + "/health"}))
            ctl(admin, "proxies", action="add", text="\n".join(url(p) for p in proxies))
            until(lambda: ctl(admin, "proxies", action="list", filter={"state": "usable"})["total"] == 2)
            fleet = ctl(admin, "fleets", action="save", fleet={
                "name": "Lab", "count": 2,
                "upstream": {"kind": "openai-compatible", "apiType": "chat",
                             "baseUrl": url(upstream) + "/v1", "keyEnv": "ANYDRIP_KEY_LAB", "models": [MODEL]},
                "proxy": {"mode": "exclusive"}})["fleet"]
            fleet = until(lambda: (lambda f: f if f["phase"] == "ready" and f["ready"] == 2 else None)(
                ctl(admin, "fleets")["fleets"][0]), 30)
            credential = stored(folder, "fleet:" + fleet["id"])["credential"]

            # Steady state: two GETs per reconcile pass and two per status probe, over reused connections.
            time.sleep(0.2)
            with router.lock:
                router.api_calls.clear()
                router.connections = 0
            time.sleep(3.2)
            with router.lock:
                calls = list(router.api_calls)
                connections = router.connections
            paths = [path for _, _, path in calls]
            expect(set(paths) <= {"/api/provider-nodes", "/api/providers", "/api/proxy-pools", "/api/settings",
                                  "/api/version"},
                   f"only management reads in steady state, got {sorted(set(paths))}")
            observes = paths.count("/api/provider-nodes")
            expect(observes >= 2 and paths.count("/api/providers") == observes,
                   f"one observe pass is two reads, got {paths}")
            expect(connections <= 3,
                   f"9Router reads reuse connections: {len(calls)} calls over {connections} connections")

            # Events are readable right after the request that produced them.
            expect(bridge_call(admin, fleet, credential)[0] == 200, "bridge call succeeds")
            tunnel_events = ctl(admin, "events", filter={"area": "tunnel"})["rows"]
            expect(tunnel_events, "tunnel events are visible without waiting for a flush tick")
            expect(any(row.get("event") == "tunnel_open" for row in tunnel_events), "tunnel_open stored")

            # Healthy answers update counters in memory at once and reach the store on the local pass.
            for _ in range(4):
                expect(bridge_call(admin, fleet, credential)[0] == 200, "bridge call succeeds")
            live = ctl(admin, "fleets")["fleets"][0]
            expect(sum(m["requests"] for m in live["members"]) >= 5, "status counts every request")
            persisted = until(lambda: (lambda s: s if sum(m["health"]["requests"] for m in s["members"]) >= 5 else None)(
                stored(folder, "fleet:" + fleet["id"])), 5)
            expect(persisted, "counters are persisted by the local pass")

            # Route cache follows a proxy block and allow without a restart.
            member = fleet["members"][0]
            ctl(admin, "proxies", action="block", ids=[member["proxy"]])
            expect(bridge_call(admin, fleet, credential, member=member)[0] == 503,
                   "a blocked proxy leaves the cached routes at once")
            ctl(admin, "proxies", action="allow", ids=[member["proxy"]])
            until(lambda: bridge_call(admin, fleet, credential, member=member)[0] == 200, 5)
    print("bridge router reuse, events, persistence and route cache passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    run(parser.parse_args().exe.resolve())
