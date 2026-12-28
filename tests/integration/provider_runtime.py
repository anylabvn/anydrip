"""Opt-in real 9Router 0.6.5 provider test; never downloads or uses user databases.

One fleet with five exclusive members becomes one 9Router provider whose bridge serves
each member through its own loopback proxy and identity. The cached release is validated
locally (receipt and archive checksum) and linked into temporary state; nothing is fetched.
"""

import argparse
import base64
import contextlib
import hashlib
import http.client
import json
import shutil
import sqlite3
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fleet_lab import (
    CLIENT_HEADER, FAST, FLEET_NAME, MACHINE_HEADER, MODEL, ROOT, Lab, fleet_body, port_of,
)
from provider_fixtures import HOST, KEY, endpoint, expect, request, url

HOLD = {"onFailure": "rebind-proxy", "onRefusal": "wait", "proxyFailures": 100,
        "replaceAfterFailures": 100, "providerPauseSec": 1}


def validate_release(source):
    """The cached 0.6.5 release must match the pinned receipt and archive checksum."""
    pinned = json.loads((ROOT / "config/release.json").read_text())
    expect(pinned["version"] == "0.6.5", "runner requires pinned local 0.6.5")
    source = source.resolve()
    receipt = json.loads((source / "receipt.json").read_text())
    expect(receipt["integrity"] == pinned["integrity"], "local release receipt")
    expect((source / "package/app/server.js").is_file(), "installed local release required")
    archive = source.parent / ("9router-" + pinned["version"] + ".tgz")
    if archive.is_file():
        digest = hashlib.sha512()
        with archive.open("rb") as stream:
            for part in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(part)
        expect("sha512-" + base64.b64encode(digest.digest()).decode() == pinned["integrity"],
               "local release archive checksum")
    return source


def stored(folder, key):
    with contextlib.closing(sqlite3.connect(str(Path(folder) / "gateway.sqlite"))) as db:
        return json.loads(db.execute("SELECT v FROM data WHERE k=?", (key,)).fetchone()[0])


def posts(server, start=0):
    with server.lock:
        return [event for event in server.seen[start:]
                if event["method"] == "POST" and event["path"].endswith("/v1/chat/completions")]


def snapshot(lab):
    return [len(proxy.seen) for proxy in lab.proxies]


def assert_origin(lab, member, marker, expected_model):
    """The single origin POST carries the member's identity, upstream key and expected model."""
    events = [event for event in posts(lab.upstream) if marker.encode() in event["body"]]
    expect(len(events) == 1, f"exactly one origin POST for {marker}")
    event = events[0]
    expect(event["headers"].get(CLIENT_HEADER.lower()) == member["clientId"] and
           event["headers"].get(MACHINE_HEADER.lower()) == member["machineId"],
           "origin POST carries the member's client and machine identity")
    expect(event["headers"].get("authorization") == "Bearer " + KEY, "origin auth uses keyEnv")
    expect(json.loads(event["body"])["model"] == expected_model,
           f"origin receives the expected model {expected_model}")
    return event


def assert_bindings(lab, starts, member):
    """Every origin POST traverses only the member's own exclusive proxy exactly once."""
    for index, proxy in enumerate(lab.proxies):
        observed = posts(proxy, starts[index])
        if url(proxy) == member["proxy"]:
            expect(len(observed) == 1, "origin POST traverses the member's proxy exactly once")
            expect(observed[0]["path"] == url(lab.upstream) + "/v1/chat/completions",
                   "assigned proxy targets the local origin, not the bridge")
        else:
            expect(not observed, "no other proxy carries the member's request")


def verify_hop(lab, members, marker):
    """One client request: one origin POST, a known member identity and only its own proxy."""
    events = [event for event in posts(lab.upstream) if marker.encode() in event["body"]]
    expect(len(events) == 1, f"one origin POST for {marker}")
    event = events[0]
    member = next((m for m in members if event["headers"].get(CLIENT_HEADER.lower()) == m["clientId"]), None)
    expect(member is not None, "origin POST carries a known member identity")
    expect(event["headers"].get(MACHINE_HEADER.lower()) == member["machineId"], "machine identity matches member")
    expect(event["headers"].get("authorization") == "Bearer " + KEY, "origin auth uses keyEnv")
    expect(json.loads(event["body"])["model"] == MODEL, "origin receives the bare model name")
    expect(lab.proxy_hits(marker) == [port_of(member["proxy"])],
           "request traversed only the member's own proxy")
    return member


def exercise(lab, serve=False):
    lab.set(dict(FAST, **{"proxy.admission": "trusted-sources",
                          "proxy.checkUrl": url(lab.upstream) + "/health"}))
    lab.publish(lab.proxies)
    lab.save_source("lab", trusted=True)
    fleet = lab.ctl("fleets", action="save", fleet=fleet_body(lab, count=5, recovery=HOLD))["fleet"]
    fleet_id = fleet["id"]
    status = lab.wait_phase(fleet_id, "ready", ready=5)
    members = status["members"]
    expect(len(members) == 5 and len({m["id"] for m in members}) == 5, "five members")
    expect(len({m["proxy"] for m in members}) == 5 and
           {m["proxy"] for m in members} == {url(proxy) for proxy in lab.proxies},
           "five distinct exclusive fixture proxies")
    for field in ("clientId", "machineId"):
        expect(len({m[field] for m in members}) == 5, f"five distinct {field} values")
    expect(len({m["clientId"] for m in members} | {m["machineId"] for m in members}) == 10,
           "client and machine identities never collide")
    credential = stored(lab.folder, "fleet:" + fleet_id)["credential"]
    markers = []

    # AnyDrip's read-only 9Router view: one provider for the fleet, no combo created.
    view = lab.ctl("router", action="providers")
    nodes, connections = view["nodes"], view["connections"]
    expect(len(nodes) == 1 and len(connections) == 1, "one 9Router node and connection for the fleet")
    node, connection = nodes[0], connections[0]
    expect(node["name"] == FLEET_NAME and node["prefix"] == FLEET_NAME, "provider named after the fleet")
    expect(node["baseUrl"] == f"http://{HOST}:{lab.ports['admin']}/bridge/{fleet_id}/v1",
           "provider points at the fleet bridge")
    expect(connection["provider"] == node["id"] and connection["name"] == FLEET_NAME,
           "connection is bound to the fleet node")
    expect("apiKey" not in connection and credential not in json.dumps(view),
           "router view never exposes the relay credential")
    expect(lab.ctl("router", action="combos") == {"combos": []}, "no combo is created for the fleet")
    models = lab.ctl("router", action="models", id=connection["id"])
    expect(any(m.get("id") == MODEL for m in models.get("models", [])),
           "router models view lists the fleet model for its connection")
    router_status = lab.ctl("router", action="status")
    expect(router_status.get("reachable") and router_status.get("authenticated"),
           "router status is reachable and authenticated")
    expect(router_status.get("version") == "0.6.5", "router status reports 0.6.5")

    # A real combo created in 9Router is visible through the read-only view and routes to the fleet.
    combo = lab.router("/api/combos", "POST", {"name": "lab-combo", "models": [FLEET_NAME + "/" + MODEL]})
    expect(combo and combo.get("id") and combo["name"] == "lab-combo", "real 9Router combo created")
    expect(lab.ctl("router", action="combos") == {"combos": [combo]}, "router combos view lists the real combo")
    expect(lab.ctl("router", action="combos", id=combo["id"]) == combo, "router single combo view")
    status_code, bad, _ = lab.call("router", action="combos", id="bad/id")
    expect(status_code == 400 and bad["error"] == "invalid_request", "combo id is validated")
    key = lab.inference_key()
    marker = "combo-loopback"
    markers.append(marker)
    code, data, _ = lab.chat(key, {"model": "lab-combo", "messages": [{"role": "user", "content": marker}]})
    expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "real combo inference")
    verify_hop(lab, members, marker)
    expect(lab.router("/api/combos/" + combo["id"], "DELETE") == {"success": True}, "real combo deleted")
    expect(lab.ctl("router", action="combos") == {"combos": []}, "router combos view reflects deletion")

    # Each member's own exclusive proxy and identity, proven through its bridge probe path.
    for member in members:
        marker = "probe-" + member["id"]
        markers.append(marker)
        starts = snapshot(lab)
        raw = json.dumps({"model": FLEET_NAME + "/" + MODEL,
                          "messages": [{"role": "user", "content": marker}], "stream": False}).encode()
        code, data, _ = request(lab.ports["admin"], f"/bridge/{fleet_id}/v1/chat/completions", raw,
                                {"Content-Type": "application/json", "Authorization": "Bearer " + credential,
                                 "X-AnyDrip-Probe": member["id"]}, timeout=8)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
               f"member bridge probe answered: {code} {data[:200]!r}")
        assert_origin(lab, member, marker, FLEET_NAME + "/" + MODEL)
        assert_bindings(lab, starts, member)

    # Full chain through the input relay and 9Router: each request stays on one member's proxy.
    for index in range(5):
        marker = f"chain-{index}"
        markers.append(marker)
        code, data, _ = lab.chat(key, {"messages": [{"role": "user", "content": marker}]}, timeout=15)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
               f"client request {index} answered")
        verify_hop(lab, members, marker)

    marker = "provider-stream-1"
    markers.append(marker)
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

    # Blocking one member's exclusive proxy removes only that member; nothing bypasses it.
    victim = members[0]
    victim_proxy = victim["proxy"]
    expect(lab.ctl("proxies", action="block", ids=[victim_proxy])["ok"], "block the victim proxy")
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        current = lab.fleet(fleet_id)
        blocked = next(m for m in current["members"] if m["id"] == victim["id"])
        if current["ready"] == 4 and not blocked["proxy"]:
            break
        time.sleep(0.2)
    else:
        raise AssertionError("blocked proxy member did not leave rotation: " + json.dumps(current)[:800])
    before = len(lab.upstream.seen)
    starts = snapshot(lab)
    markers.append("blocked-probe")
    raw = json.dumps({"model": FLEET_NAME + "/" + MODEL,
                      "messages": [{"role": "user", "content": "blocked-probe"}], "stream": False}).encode()
    code, _, _ = request(lab.ports["admin"], f"/bridge/{fleet_id}/v1/chat/completions", raw,
                         {"Content-Type": "application/json", "Authorization": "Bearer " + credential,
                          "X-AnyDrip-Probe": victim["id"]}, timeout=8)
    expect(code >= 400 and not posts(lab.upstream, before), "blocked member never reaches the origin")
    expect(all(len(proxy.seen) == starts[index] for index, proxy in enumerate(lab.proxies)),
           "blocked member's request traverses no proxy")
    for member in members[1:]:
        marker = "after-block-" + member["id"]
        markers.append(marker)
        starts = snapshot(lab)
        raw = json.dumps({"model": FLEET_NAME + "/" + MODEL,
                          "messages": [{"role": "user", "content": marker}], "stream": False}).encode()
        code, data, _ = request(lab.ports["admin"], f"/bridge/{fleet_id}/v1/chat/completions", raw,
                                {"Content-Type": "application/json", "Authorization": "Bearer " + credential,
                                 "X-AnyDrip-Probe": member["id"]}, timeout=8)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
               "unaffected member keeps serving")
        assert_origin(lab, member, marker, FLEET_NAME + "/" + MODEL)
        assert_bindings(lab, starts, member)
    marker = "chain-while-blocked"
    markers.append(marker)
    code, data, _ = lab.chat(key, {"messages": [{"role": "user", "content": marker}]}, timeout=15)
    expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
           "fleet serves while one member is blocked")
    served = verify_hop(lab, [m for m in members if m["id"] != victim["id"]], marker)
    expect(served["id"] != victim["id"] and served["proxy"] != victim_proxy, "blocked member is not used")

    # Allowing the proxy makes it usable again; a new proxy lets the member return with its identity.
    expect(lab.ctl("proxies", action="allow", ids=[victim_proxy])["ok"], "allow the victim proxy")
    usable = lab.ctl("proxies", action="list", filter={"state": "usable"})["rows"]
    expect(any(row["url"] == victim_proxy for row in usable), "allowed proxy is usable again")
    with endpoint() as spare:
        spare_url = url(spare)
        expect(lab.ctl("proxies", action="add", text=spare_url)["count"] == 1, "spare proxy added")
        restored = lab.wait_phase(fleet_id, "ready", ready=5, seconds=60)
        now = next(m for m in restored["members"] if m["id"] == victim["id"])
        expect(now["clientId"] == victim["clientId"] and now["machineId"] == victim["machineId"],
               "restored member keeps its identity")
        expect(now["proxy"] == spare_url, "restored member binds the new exclusive proxy")
        marker = "restored-" + victim["id"]
        markers.append(marker)
        starts = snapshot(lab)
        raw = json.dumps({"model": FLEET_NAME + "/" + MODEL,
                          "messages": [{"role": "user", "content": marker}], "stream": False}).encode()
        code, data, _ = request(lab.ports["admin"], f"/bridge/{fleet_id}/v1/chat/completions", raw,
                                {"Content-Type": "application/json", "Authorization": "Bearer " + credential,
                                 "X-AnyDrip-Probe": victim["id"]}, timeout=8)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
               "restored member serves again")
        assert_origin(lab, now, marker, FLEET_NAME + "/" + MODEL)
        expect(all(len(proxy.seen) == starts[index] for index, proxy in enumerate(lab.proxies)),
               "no original proxy carries the restored member's request")
        expect(len(posts(spare)) == 1 and
               posts(spare)[0]["path"] == url(lab.upstream) + "/v1/chat/completions",
               "restored member traverses only its new exclusive proxy")

        # Saving the same fleet again keeps every 9Router resource and member binding.
        again = lab.ctl("fleets", action="save",
                        fleet=dict(fleet_body(lab, count=5, recovery=HOLD), id=fleet_id))["fleet"]
        expect(again["id"] == fleet_id, "fleet saved with the same id")
        reapplied = lab.wait_phase(fleet_id, "ready", ready=5, seconds=60)
        expect([(m["id"], m["clientId"], m["machineId"], m["proxy"]) for m in reapplied["members"]] ==
               [(m["id"], m["clientId"], m["machineId"], m["proxy"]) for m in restored["members"]],
               "reapply keeps members, identities and exclusive proxies")
        view_again = lab.ctl("router", action="providers")
        expect(view_again["nodes"][0]["id"] == node["id"] and
               view_again["connections"][0]["id"] == connection["id"],
               "reapply keeps the 9Router node and connection")

        secrets = [KEY, credential, key, *markers, *[m["clientId"] for m in members],
                   *[m["machineId"] for m in members]]
        events = lab.ctl("events", filter={"fleet": fleet_id}, limit=500)
        monitor = lab.ctl("monitor")
        blobs = [json.dumps(events), json.dumps(monitor)]
        rows = events.get("rows", [])
        traced = [row["trace"] for row in rows if row.get("trace")]
        expect(traced, "events carry a trace id for the requests")
        blobs.append(json.dumps(lab.ctl("trace", id=traced[0])))
        for blob in blobs:
            for secret in secrets:
                expect(secret not in blob, "no key, prompt or identity value in events, trace or monitor")

    if serve:
        print("SAFE ISOLATED MANAGED FIXTURE: actual cached 9Router 0.6.5; one fleet with five exclusive "
              "members, five loopback proxies and a local deterministic origin; no public providers or user state.",
              flush=True)


def run(exe, release, serve, node):
    expect(exe.is_file(), "built gateway executable required")
    validate_release(release)
    with Lab(exe, node, release, proxies=5) as lab:
        exercise(lab, serve=serve)
        print(f"admin=http://{HOST}:{lab.ports['admin']} gateway={lab.ports['gateway']} "
              f"router={lab.ports['router']} upstream={url(lab.upstream)}/v1", flush=True)
        if serve:
            print("HOLDING VERIFIED FIVE-MEMBER MANAGED TOPOLOGY: Ctrl-C stops only this owned temporary "
                  "runtime and cleans up its state; listener URLs above contain no authentication material.",
                  flush=True)
            try:
                while lab.alive():
                    threading.Event().wait(1)
            except KeyboardInterrupt:
                pass
        else:
            print("PASS provider_runtime: real 9Router 0.6.5 provider, five exclusive members, "
                  "router views, strict block/allow, stream, no secrets", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--release", type=Path, default=ROOT / "state/releases/0.6.5")
    parser.add_argument("--node", default=shutil.which("node") or "node")
    parser.add_argument("--serve", action="store_true",
                        help="retain verified five-member managed topology until Ctrl-C")
    args = parser.parse_args()
    run(args.exe.resolve(), args.release, args.serve, args.node)
