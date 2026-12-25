"""Opt-in real 9Router 0.6.5 provider test; never downloads or uses user databases."""

import argparse
import base64
import contextlib
import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import subprocess
import tempfile
import threading
import time
import uuid

from providers import (
    HOST, ROOT, KEY, apply, ctl, endpoint, expect, free, profile,
    profiles, request, save, seed, until, url,
)


def wait_for(predicate, process, seconds=55):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if process.poll() is not None:
            raise RuntimeError("isolated supervisor exited; inspect isolated supervisor.log")
        try:
            value = predicate()
            if value:
                return value
        except (OSError, ValueError, KeyError):
            pass
        time.sleep(0.1)
    raise TimeoutError("isolated runtime readiness")


def local_release(source, state):
    """Install's early-return path accepts an existing package plus matching receipt."""
    pinned = json.loads((ROOT / "config/release.json").read_text())
    expect(pinned["version"] == "0.6.5", "runner requires pinned local 0.6.5")
    source = source.resolve()
    receipt = json.loads((source / "receipt.json").read_text())
    expect(receipt["integrity"] == pinned["integrity"], "local release receipt")
    expect((source / "package/app/server.js").is_file(), "installed local release required")
    archive = source.parent / ("9router-" + pinned["version"] + ".tgz")
    # Validate an available local archive without extracting or fetching anything.
    if archive.is_file():
        digest = hashlib.sha512()
        with archive.open("rb") as stream:
            for part in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(part)
        expect("sha512-" + base64.b64encode(digest.digest()).decode() == pinned["integrity"], "local release archive checksum")
    releases = state / "releases"
    releases.mkdir()
    target = releases / pinned["version"]
    if os.name == "nt":
        subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(target), str(source)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        target.symlink_to(source, target_is_directory=True)
    record = {"active": dict(pinned, data=str(uuid.uuid4())), "previous": None}
    (state / "active.json").write_text(json.dumps(record))
    return target


def route(admin, resource, method="GET", **kwargs):
    value = ctl(admin, "router", resource=resource, method=method, **kwargs)
    expect(not value.get("error"), "real router resource " + resource)
    return value


def exercise(admin, api, router_port, upstream, proxy, password, cookie, serve=False):
    # Keep one normal gateway permit: its nested bridge request must not deadlock.
    expect(ctl(admin, "settings", body={"active": 1, "retryBudget": 0, "rps": 0, "rpm": 0}).get("ok"), "single permit settings")
    rows = save(admin, dict(profile(url(upstream), name="Runtime profile"),
                            proxy={"mode": "exclusive"}, recovery={"rotateProxy": False}), count=5)
    first = apply(admin)
    state = first["routerState"]["profiles"]
    nodes = route(admin, "provider-nodes")["nodes"]
    connections = route(admin, "providers")["connections"]
    combos = route(admin, "combos")["combos"]
    expect(len(rows) == len(nodes) == len(connections) == 5, "real five independent resources")
    assignments = ctl(admin)["runtimeAssignments"]
    bound = {row["id"]: assignments[row["id"]]["url"] for row in rows}
    # Raw binding URLs stay private: assertions never interpolate assignments.
    expect(len(set(bound.values())) == 5 and set(bound.values()) == {url(p) for p in proxy},
           "five distinct exclusive fixture bindings")

    def posts(server, start=0):
        with server.lock:
            return [event for event in server.seen[start:]
                    if event["method"] == "POST" and event["path"].endswith("/v1/chat/completions")]

    def snapshot():
        return [len(p.seen) for p in proxy]

    def assert_bindings(events, starts):
        expected = [[] for _ in proxy]
        for event in events:
            row = next((r for r in rows if event["headers"].get(r["clientHeader"].lower()) == r["clientId"]), None)
            expect(row is not None, "origin POST has a configured identity")
            expect(event["headers"].get(row["machineHeader"].lower()) == row["machineId"], "origin machine identity matches profile")
            index = next(i for i, p in enumerate(proxy) if url(p) == bound[row["id"]])
            expected[index].append((event["body"], event["headers"].get(row["clientHeader"].lower()),
                                    event["headers"].get(row["machineHeader"].lower())))
        for index, p in enumerate(proxy):
            observed = posts(p, starts[index])
            expect([(e["body"], e["headers"].get("x-anydrip-client-id"),
                     e["headers"].get("x-anydrip-machine-id")) for e in observed] == expected[index],
                   "each origin POST traverses only its assigned proxy exactly once")
            expect(all(e["path"] == url(upstream) + "/v1/chat/completions" for e in observed),
                   "assigned proxy targets local origin, not bridge")
    combo = next(c for c in combos if c["name"] == "lab-combo")
    refs = [state[r["id"]]["prefix"] + "/org/model/slash" for r in rows]
    ordered_refs = [ref for row, ref in sorted(zip(rows, refs), key=lambda pair: (pair[0]["priority"], pair[0]["id"]))]
    expect(combo["models"] == ordered_refs, "real shared combo priority string members")
    expect(all(len({state[r["id"]][field] for r in rows}) == 5
               for field in ("nodeId", "connectionId", "prefix")), "real independent node connection and prefix IDs")
    for row in rows:
        saved = state[row["id"]]
        node = next(n for n in nodes if n["id"] == saved["nodeId"])
        conn = next(c for c in connections if c["id"] == saved["connectionId"])
        expect(node["prefix"] == saved["prefix"] and conn["provider"] == node["id"], "real prefix connection binding")
        native_proxy = conn.get("providerSpecificData") or {}
        expect(conn.get("isActive") is True and not conn.get("proxyPoolId")
               and not native_proxy.get("proxyPoolId")
               and not native_proxy.get("connectionProxyEnabled")
               and native_proxy.get("connectionProxyUrl", "") == ""
               and native_proxy.get("connectionNoProxy", "") == "",
               "managed connection uses its bridge without native double proxying")
        expect(node["baseUrl"] == f"http://{HOST}:{admin}/bridge/{row['id']}/v1", "real bridge node base URL")
    code, data, _ = request(router_port, "/api/keys", b'{"name":"isolated-provider-inference"}', {"Content-Type": "application/json", "Cookie": cookie})
    expect(code in (200, 201), "isolated router inference key")
    inference_key = json.loads(data)["key"]
    for row, ref in zip(rows, refs):
        before = len(upstream.seen)
        starts = snapshot()
        raw = json.dumps({"model": ref, "messages": [{"role": "user", "content": "loopback only"}], "stream": False}).encode()
        code, data, _ = request(api, "/v1/chat/completions", raw, {"Content-Type": "application/json", "Authorization": "Bearer " + inference_key}, timeout=8)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "real profile inference single permit")
        events = posts(upstream, before)
        expect(len(events) == 1, "direct prefixed route emits exactly one origin POST")
        assert_bindings(events, starts)
        event = events[0]
        expect(event["headers"].get(row["clientHeader"].lower()) == row["clientId"] and event["headers"].get(row["machineHeader"].lower()) == row["machineId"], "real profile identity observed")
        expect(event["headers"].get("authorization") == "Bearer " + KEY and json.loads(event["body"])["model"] == "org/model/slash", "real profile auth and slash model")
    before = len(upstream.seen)
    starts = snapshot()
    stream = http.client.HTTPConnection(HOST, api, timeout=8)
    try:
        stream.request("POST", "/v1/chat/completions", json.dumps({"model": refs[0], "messages": [], "stream": True}),
                       {"Content-Type": "application/json", "Authorization": "Bearer " + inference_key})
        response = stream.getresponse()
        expect(response.status == 200, "real stream status")
        first_event = b""
        while b"first" not in first_event:
            line = response.readline()
            expect(bool(line), "real stream emits first content before EOF")
            first_event += line
        expect(not upstream.release.is_set(), "real stream first token before upstream completion")
        upstream.release.set()
        expect(b"[DONE]" in response.read(), "real stream completes")
        expect(len(posts(upstream, before)) == 1, "real streaming request never replayed")
        assert_bindings(posts(upstream, before), starts)
    finally:
        stream.close()
        upstream.release.clear()
    # The streaming response was drained through EOF above; subsequent combo
    # requests are synchronous and non-streaming, so no held stream overlaps them.
    code, data, _ = request(api, "/v1/chat/completions", b'{"model":"lab-combo","messages":[{"role":"user","content":"combo loopback"}],"stream":false}', {"Content-Type": "application/json", "Authorization": "Bearer " + inference_key}, timeout=8)
    expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "real combo inference")
    combo_body = b'{"model":"lab-combo","messages":[{"role":"user","content":"combo loopback"}],"stream":false}'
    auth = {"Content-Type": "application/json", "Authorization": "Bearer " + inference_key}
    # Test rotation before injecting failure so native 9Router failure cooldowns cannot mask it.
    save(admin, dict(rows[0], comboStrategy="round-robin"), updateComboStrategy=True)
    current = {r["id"]: r for r in profiles(admin)}
    rows = [current[r["id"]] for r in rows]
    apply(admin)
    route(admin, "settings", "PATCH", body={"comboStickyRoundRobinLimit": 1})
    before = len(upstream.seen)
    starts = snapshot()
    for _ in range(10):
        code, data, _ = request(api, "/v1/chat/completions", combo_body, auth, timeout=8)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "real round robin combo inference")
    observed = [e["headers"].get("x-anydrip-client-id") for e in upstream.seen[before:] if e["path"] == "/v1/chat/completions"]
    expect(len(observed) == 10 and all(observed.count(r["clientId"]) == 2 for r in rows)
           and all(len(set(observed[start:start + 5])) == 5 for start in (0, 5)),
           "real round robin two unique five-member cycles")
    assert_bindings(posts(upstream, before), starts)
    for event in upstream.seen[before:]:
        row = next(r for r in rows if r["clientId"] == event["headers"].get("x-anydrip-client-id"))
        expect(event["headers"].get("x-anydrip-machine-id") == row["machineId"], "real combo never confuses machine identity")
    # Independent strict-binding phase precedes provider-status cooldowns.
    victim = max(rows, key=lambda row: (row["priority"], row["id"]))
    expect(ctl(admin, "change", action="revoke", urls=[bound[victim["id"]]]).get("ok"), "revoke exclusive fixture endpoint before POST")
    before = len(upstream.seen)
    starts = snapshot()
    raw = json.dumps({"model": state[victim["id"]]["prefix"] + "/org/model/slash", "messages": [], "stream": False}).encode()
    code, _, _ = request(api, "/v1/chat/completions", raw, auth, timeout=8)
    expect(code >= 400 and not posts(upstream, before), "revoked direct route has no origin POST or bypass")
    assert_bindings([], starts)
    retained = ctl(admin)["runtimeAssignments"]
    expect(all(retained[r["id"]]["url"] == bound[r["id"]] for r in rows), "revocation cannot steal another exclusive binding")
    for row in (row for row in rows if row["id"] != victim["id"]):
        before = len(upstream.seen)
        starts = snapshot()
        raw = json.dumps({"model": state[row["id"]]["prefix"] + "/org/model/slash", "messages": [], "stream": False}).encode()
        code, data, _ = request(api, "/v1/chat/completions", raw, auth, timeout=8)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "other four routes survive revocation")
        events = posts(upstream, before)
        expect(len(events) == 1 and events[0]["headers"].get(row["clientHeader"].lower()) == row["clientId"], "unaffected route emits exactly one correctly identified POST")
        assert_bindings(events, starts)
    expect(ctl(admin, "change", action="trust", urls=[bound[victim["id"]]]).get("ok"), "restore fixture trust")
    expect(ctl(admin, "change", action="approve", urls=[bound[victim["id"]]]).get("ok"), "restore fixture approval")
    save(admin, dict(rows[0], comboStrategy="fallback"), updateComboStrategy=True)
    current = {r["id"]: r for r in profiles(admin)}
    rows = [current[r["id"]] for r in rows]
    apply(admin)
    # Fail only the highest-priority configured identity; fallback reaches member two.
    ordered = sorted(rows, key=lambda row: (row["priority"], row["id"]))
    upstream.identity_status[ordered[0]["clientId"]] = 503
    baseline = ctl(admin, "summary")["gateway"]
    starts = snapshot()
    with upstream.lock:
        before = len(upstream.seen)
    # Native 0.6.5 retries HTTP 503 within a member (~2s each) before advancing fallback.
    code, data, _ = request(api, "/v1/chat/completions", combo_body, auth, timeout=15)
    expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "real first503 second success fallback")
    with upstream.lock:
        events = upstream.seen[before:]
    attempted = [e for e in events if e["path"] == "/v1/chat/completions"]
    actual_identities = [e["headers"].get("x-anydrip-client-id") for e in attempted]
    expected_identities = [r["clientId"] for r in ordered[:2]]
    assert_bindings(attempted, starts)
    # Native 0.6.5 retries HTTP 503 within a member before advancing fallback.
    # Compare contiguous groups, not raw attempt count; cooldown may reject a
    # native retry locally, so observed upstream attempts need not equal retries.
    groups = [identity for index, identity in enumerate(actual_identities)
              if index == 0 or identity != actual_identities[index - 1]]
    stats = until(lambda: (value if (value := ctl(admin, "summary")["gateway"])["ingress"]["success"] == baseline["ingress"]["success"] + 1 else None))
    deltas = {
        stage: {field: stats[stage][field] - baseline[stage][field] for field in fields}
        for stage, fields in (("ingress", ("received",)), ("router", ("attempts",)),
                              ("upstream", ("received", "accepted", "rejected", "attempts")))
    }
    machine_identities_match = all(
        any(event["headers"].get("x-anydrip-client-id") == row["clientId"] and
            event["headers"].get("x-anydrip-machine-id") == row["machineId"] for row in rows)
        for event in attempted
    )
    # One outer ingress/router call; each admitted bridge call reaches upstream
    # once. Local rejections are counted separately, not mistaken for relay replay.
    no_relay_replay = (
        deltas["ingress"]["received"] == deltas["router"]["attempts"] == 1 and
        deltas["upstream"]["accepted"] == deltas["upstream"]["attempts"] == len(attempted) and
        deltas["upstream"]["received"] == deltas["upstream"]["accepted"] + deltas["upstream"]["rejected"]
    )
    if groups != expected_identities or not machine_identities_match or not no_relay_replay:
        # Zero-based indexes refer to rows, not priority order. Never print captured
        # headers/bodies or raw identity values, even for an unrecognized profile.
        indexes = {row["clientId"]: index for index, row in enumerate(rows)}
        diagnostic = {
            "actualAttempts": [
                {"profileIndex": indexes.get(identity),
                 "intendedHttpStatus": upstream.identity_status.get(identity, 200)}
                for identity in actual_identities
            ],
            "expectedProfileIndexes": [indexes[identity] for identity in expected_identities],
            "actualProfileGroups": [indexes.get(identity) for identity in groups],
            "machineIdentitiesMatch": machine_identities_match,
            "gatewayDeltas": deltas,
            "upstreamAttemptCount": len(attempted),
            "otherUpstreamEventCount": len(events) - len(attempted),
            "perProfileObservedCount": [
                {"profileIndex": index, "count": actual_identities.count(row["clientId"])}
                for index, row in enumerate(rows)
            ],
            "unrecognizedProfileCount": sum(identity not in indexes for identity in actual_identities),
        }
        expect(False, "real fallback ordered independent identities without relay replay: " + json.dumps(diagnostic, sort_keys=True))
    upstream.identity_status.clear()

    def healthy(row):
        before = len(upstream.seen)
        starts = snapshot()
        raw = json.dumps({"model": state[row["id"]]["prefix"] + "/org/model/slash",
                          "messages": [], "stream": False}).encode()
        code, data, _ = request(api, "/v1/chat/completions", raw, auth, timeout=15)
        expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok",
               "unaffected direct profile remains healthy")
        events = posts(upstream, before)
        expect(len(events) == 1 and events[0]["headers"].get(row["clientHeader"].lower()) == row["clientId"],
               "healthy direct profile emits one correctly identified origin POST")
        assert_bindings(events, starts)

    # Revocation/fallback 503s can trip the gateway's per-provider breaker (15s cooldown).
    # Let the breaker window expire before asserting direct profiles are healthy again.
    until(lambda: not ctl(admin, "summary")["gateway"]["circuits"], seconds=25)
    for row in ordered[1:]:
        healthy(row)
    again = apply(admin)
    expect(all(again["routerState"]["profiles"][r["id"]]["connectionId"] == state[r["id"]]["connectionId"] for r in rows), "real idempotent connection IDs")
    reapplied = ctl(admin)["runtimeAssignments"]
    expect(all(reapplied[r["id"]]["url"] == bound[r["id"]] for r in rows),
           "reapply preserves all exclusive assignments")
    logs = json.dumps(ctl(admin, "logs"))
    expect(all(secret not in logs for secret in (KEY, password, cookie, inference_key)), "real no log secret disclosure")
    if serve:
        print("SAFE ISOLATED MANAGED FIXTURE: actual cached 9Router 0.6.5; five exclusive managed profiles, five loopback proxies, one five-member combo and local deterministic origin; no public providers or user state. Native-pool phase is skipped while holding managed topology.", flush=True)
        return
    # Exercise native 9Router provider-pool routing independently of the managed bridge.
    # Release exclusive bindings first so native slots can legitimately lease the pool.
    for row in rows:
        save(admin, dict(row, proxy={"mode": "direct"}))
    apply(admin)
    expect(ctl(admin, "sync", apply=True).get("applied"), "real native pool synchronized")
    pools = route(admin, "proxy-pools")["proxyPools"]
    native = next(pool for pool in pools if pool.get("name", "").startswith("anydrip/"))
    expect(native["proxyUrl"] == "[redacted]", "real console redacts native wrapper credential URL")
    private_status, private_body, _ = request(router_port, "/api/proxy-pools", headers={"Cookie": cookie}, method="GET")
    expect(private_status == 200, "isolated authenticated native pool read")
    private_native = next(pool for pool in json.loads(private_body)["proxyPools"] if pool["id"] == native["id"])
    import urllib.parse
    wrapper = urllib.parse.urlsplit(private_native["proxyUrl"])
    expect(wrapper.hostname == HOST and wrapper.port == admin and wrapper.username.startswith("slot-"), "real native pool points to wrapper")
    node_value = route(admin, "provider-nodes", "POST", body={"name": "Native shield loopback", "prefix": "native-shield", "type": "openai-compatible", "baseUrl": url(upstream) + "/v1", "apiType": "chat"})
    native_node = node_value["node"]
    route(admin, "providers", "POST", body={"provider": native_node["id"], "name": "Native shield connection", "keyEnv": "ANYDRIP_KEY_LAB", "proxyPoolId": native["id"], "isActive": True})
    before = len(upstream.seen)
    opened = ctl(admin, "summary")["proxyRelay"]["opened"]
    code, data, _ = request(api, "/v1/chat/completions", b'{"model":"native-shield/org/model/slash","messages":[],"stream":false}', auth, timeout=8)
    expect(code == 200 and json.loads(data)["choices"][0]["message"]["content"] == "ok", "real native pool wrapped inference")
    expect(len(upstream.seen) == before + 1 and ctl(admin, "summary")["proxyRelay"]["opened"] > opened, "real native one POST through relay")
    expect(wrapper.password not in json.dumps(ctl(admin, "logs")), "real native wrapper secret not logged")
    print("real-9router-0.6.5: five exclusive profiles; five unique nodes/connections/proxies; one five-member combo; ten requests/two unique cycles; strict revocation; native pool separate", flush=True)


def run(exe, release, serve, node):
    expect(exe.is_file(), "built gateway executable required")
    with contextlib.ExitStack() as stack:
        folder = stack.enter_context(tempfile.TemporaryDirectory(prefix="anydrip-provider-", ignore_cleanup_errors=True))
        state = Path(folder)
        upstream = stack.enter_context(endpoint())
        proxies = [stack.enter_context(endpoint()) for _ in range(5)]
        seed(state, [url(p) for p in proxies])
        link = local_release(release, state)
        # Unlink junction before TemporaryDirectory cleanup; never traverse installed release.
        stack.callback(lambda: os.rmdir(link) if os.name == "nt" else link.unlink())
        ports = {"gatewayPort": free(), "adminPort": free(), "routerPort": free()}
        expect(len(set(ports.values())) == 3, "distinct runtime listeners")
        settings = json.loads((ROOT / "config/defaults.json").read_text())
        settings.update(ports, checkHours=0, openBrowser=False, autoUpdate=False, autoRestart=False, probe="")
        (state / "runtime.json").write_text(json.dumps(settings))
        log = stack.enter_context((state / "supervisor.log").open("wb"))
        process = subprocess.Popen([node, str(ROOT / "apps/supervisor/start.mjs")], cwd=ROOT,
                                   env=dict(os.environ, ANYDRIP_HOME=str(state), ANYDRIP_BIN=str(exe), ANYDRIP_HEADLESS="1", ANYDRIP_KEY_LAB=KEY),
                                   stdout=log, stderr=log,
                                   creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0)
        try:
            admin = ports["adminPort"]
            wait_for(lambda: ctl(admin, "runtime", action="status").get("running"), process)
            # Authenticate before provisioning: generic resource writes use dashboard session.
            password = secrets.token_urlsafe(24)
            code, data, headers = request(admin, "/control", json.dumps({"op": "runtime", "action": "connect", "password": password}), {"Content-Type": "application/json", "X-AnyDrip": "1"})
            expect(code == 200 and json.loads(data).get("connected") and "Set-Cookie" in headers, "isolated runtime setup")
            cookie = headers["Set-Cookie"].split(";")[0]
            exercise(admin, ports["gatewayPort"], ports["routerPort"], upstream, proxies, password, cookie, serve=serve)
            print(f"admin=http://{HOST}:{admin} gateway={ports['gatewayPort']} router={ports['routerPort']} upstream={url(upstream)}/v1", flush=True)
            if serve:
                print("HOLDING VERIFIED FIVE-ROUTE MANAGED TOPOLOGY: Ctrl-C stops only this owned temporary runtime and cleans up its state; listener URLs above contain no authentication material.", flush=True)
                try:
                    while process.poll() is None:
                        threading.Event().wait(1)
                except KeyboardInterrupt:
                    pass
        finally:
            if process.poll() is None:
                # Supervisor owns children; stop them through its API before terminating node.
                with contextlib.suppress(Exception):
                    ctl(ports["adminPort"], "runtime", action="stop")
                process.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGTERM)
                try:
                    process.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--release", type=Path, default=ROOT / "state/releases/0.6.5")
    parser.add_argument("--node", default=shutil.which("node") or "node")
    parser.add_argument("--serve", action="store_true", help="retain verified five-profile managed topology until Ctrl-C; skip separate native-pool phase")
    args = parser.parse_args()
    run(args.exe.resolve(), args.release, args.serve, args.node)
