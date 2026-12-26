"""Acceptance 1 and 2: one fleet {count 5, exclusive} becomes one real 9Router provider whose
bridge serves from a five-member pool.

Setup through the admin API is limited to settings, one trusted proxy source and one fleets/save.
Every structural claim is read back from 9Router's own API and from the loopback fixtures.
"""

import argparse
import contextlib
import http.client
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fleet_lab import (
    CLIENT_HEADER, FAST, FLEET_NAME, MACHINE_HEADER, MODEL, ROOT, Lab, fleet_body, port_of,
)
from provider_fixtures import HOST, KEY, expect, url

SETTINGS_FOR_MAIN = {"proxy.admission": "trusted-sources"}
# The pool keeps its members while the tunnel is under test: errors rebind, never replace.
HOLD = {"onFailure": "rebind-proxy", "proxyFailures": 100, "replaceAfterFailures": 100,
        "providerPauseSec": 1}


def start_fleet(lab, manual=False):
    """The one user command: settings, trusted source, then fleets/save with count 5.

    manual=True is diagnostic only: it replaces the trusted source with `proxies add`, because a
    fetched list cannot admit loopback addresses today. Such runs are not acceptance evidence.
    """
    lab.set(dict(FAST, **SETTINGS_FOR_MAIN, **{"proxy.checkUrl": url(lab.upstream) + "/health"}))
    if manual:
        lab.ctl("proxies", action="add", text="\n".join(f"{HOST}:{p.server_port}" for p in lab.proxies))
    else:
        lab.publish(lab.proxies)
        lab.save_source("lab", trusted=True)
    fleet = lab.ctl("fleets", action="save", fleet=fleet_body(lab, count=5, recovery=HOLD))["fleet"]
    return fleet["id"]


def assert_members_local(lab, members):
    """Five distinct proxies and identities, all from fixtures or the app."""
    expect(len(members) == 5, "exactly five members in fleet status")
    expect(sorted(port_of(m["proxy"]) for m in members) == sorted(p.server_port for p in lab.proxies),
           "five distinct proxies, each one a fixture proxy")
    for field in ("id", "clientId", "machineId"):
        expect(len({m[field] for m in members}) == 5, f"five distinct {field} values")
    expect(len({m["clientId"] for m in members} | {m["machineId"] for m in members}) == 10,
           "client and machine identities never collide")


def assert_nine_router(lab, fleet_id):
    """Read the real 9Router state: one provider per fleet, not AnyDrip's view."""
    connections = lab.router("/api/providers")["connections"]
    nodes = lab.router("/api/provider-nodes")["nodes"]
    expect(len(connections) == 1 and len(nodes) == 1, "one 9Router connection and node for the fleet")
    connection, node = connections[0], nodes[0]
    expect(connection.get("isActive") is True, "the fleet connection is active")
    native = connection.get("providerSpecificData") or {}
    expect(not connection.get("proxyPoolId") and not native.get("proxyPoolId")
           and not native.get("connectionProxyEnabled") and not native.get("connectionProxyUrl"),
           "connection relies on the AnyDrip bridge, no native double proxy")
    expect(connection["provider"] == node["id"] and connection["name"] == node["name"] == FLEET_NAME,
           "the provider is named after the fleet")
    expect(node["prefix"] == FLEET_NAME
           and node["baseUrl"] == f"http://{HOST}:{lab.ports['admin']}/bridge/{fleet_id}/v1",
           f"node points at the fleet's own bridge path (got prefix={node.get('prefix')!r} "
           f"baseUrl={node.get('baseUrl')!r}; want admin port {lab.ports['admin']} and fleet {fleet_id})")
    expect(lab.router("/api/combos")["combos"] == [], "no combo is created")


def verify_hop(lab, members, marker):
    """One client request: one origin POST, identity of its member, and only that member's proxy."""
    origins = lab.origin_posts(marker)
    expect(len(origins) == 1, f"one origin POST for {marker}, got {len(origins)}")
    origin = origins[0]
    member = next((m for m in members if origin["headers"].get(CLIENT_HEADER.lower()) == m["clientId"]), None)
    expect(member is not None, "origin request carries a known client identity")
    expect(origin["headers"].get(MACHINE_HEADER.lower()) == member["machineId"], "machine identity matches member")
    expect(origin["headers"].get("authorization") == "Bearer " + KEY, "upstream key comes from keyEnv")
    expect(lab.proxy_hits(marker) == [port_of(member["proxy"])],
           f"{marker} traversed only the member's own proxy")
    return member["id"]


def verify_round_robin(lab, key, members):
    """Ten client requests: each is served by one pool member through its own proxy."""
    seen = []
    for n in range(10):
        marker = f"fleet-rr-{n}"
        code, data, _ = lab.chat(key, {"messages": [{"role": "user", "content": marker}]}, timeout=20)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
               f"request {n} answered: {code}")
        seen.append(verify_hop(lab, members, marker))
    expect(set(seen) <= {m["id"] for m in members}, "every request came from a pool member")


def verify_failover(lab, key, members):
    """The member whose proxy dies stops being served; the pool answers through another member."""
    victim = members[0]
    marker = "fleet-failover-1"
    kill_proxy = None
    from fleet_lab import kill_proxy as stop_proxy
    stop_proxy(lab, port_of(victim["proxy"]))
    code, data, _ = lab.chat(key, {"messages": [{"role": "user", "content": marker}]}, timeout=30)
    expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
           f"a dead member proxy fails over: {code} {data[:160]!r}")
    member = verify_hop(lab, [m for m in members if m["id"] != victim["id"]], marker)
    expect(member != victim["id"], "the dead member's proxy served nothing")


def verify_stream(lab, key, members):
    """Streamed response: first token arrives before the upstream finishes (it holds ~2s)."""
    marker = "fleet-stream-1"
    body = json.dumps({"model": FLEET_NAME + "/" + MODEL, "stream": True,
                       "messages": [{"role": "user", "content": marker}]})
    conn = http.client.HTTPConnection(HOST, lab.ports["gateway"], timeout=20)
    try:
        started = time.monotonic()
        conn.request("POST", "/v1/chat/completions", body,
                     {"Content-Type": "application/json", "Authorization": "Bearer " + key})
        response = conn.getresponse()
        expect(response.status == 200, f"stream status {response.status}")
        first = None
        while True:
            line = response.readline()
            expect(bool(line), "stream ended before the first content")
            if b"first" in line:
                first = time.monotonic() - started
                break
        tail = response.read()
        expect(b"[DONE]" in tail, "stream completes with DONE")
        expect(first is not None and first < 1.8, f"first token before upstream completion ({first:.2f}s)")
    finally:
        conn.close()
    verify_hop(lab, members, marker)


def verify_no_secrets(lab, fleet_id, members, markers, key):
    """Events, trace and monitor carry no key, prompt or identity value."""
    secrets = [KEY, key, *markers, *[m["clientId"] for m in members], *[m["machineId"] for m in members]]
    events = lab.ctl("events", filter={"fleet": fleet_id}, limit=500)
    monitor = lab.ctl("monitor")
    blobs = [json.dumps(events), json.dumps(monitor)]
    rows = events.get("rows", [])
    traced = [r["trace"] for r in rows if r.get("trace")]
    expect(traced, "events carry a trace id for the requests")
    trace = lab.ctl("trace", id=traced[0])
    blobs.append(json.dumps(trace))
    for blob in blobs:
        for secret in secrets:
            expect(secret not in blob, "no key, prompt or identity value in events, trace or monitor")
    hops = {span["hop"] for span in trace.get("spans", [])}
    expect({"input", "router", "output"} <= hops, f"trace spans input, router and output hops: {sorted(hops)}")


def run(exe, node, release, manual=False):
    expect(exe.is_file(), "built gateway executable required")
    with Lab(exe, node, release, proxies=5) as lab:
        fleet_id = start_fleet(lab, manual)
        status = lab.wait_phase(fleet_id, "ready", ready=5)
        expect(status["desired"] == 5 and status["phase"] == "ready", "fleet ready with five desired")
        members = status["members"]
        assert_members_local(lab, members)
        assert_nine_router(lab, fleet_id)
        key = lab.inference_key()
        verify_round_robin(lab, key, members)
        verify_failover(lab, key, members)
        verify_stream(lab, key, members)
        verify_no_secrets(lab, fleet_id, members, [f"fleet-rr-{n}" for n in range(10)] + ["fleet-stream-1"], key)
        print("PASS fleet_runtime: one provider, five-member pool, identities, failover, stream, trace",
              flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--release", type=Path, default=ROOT / "state/releases/0.6.5")
    parser.add_argument("--node", default="node")
    parser.add_argument("--manual-add", action="store_true",
                        help="diagnostic only: admit proxies with proxies/add instead of the trusted source")
    args = parser.parse_args()
    with contextlib.suppress(KeyboardInterrupt):
        run(args.exe.resolve(), args.node, args.release, manual=args.manual_add)
