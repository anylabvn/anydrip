"""Fleet contract tests against a freshly built gateway: loopback fixtures and temporary state only."""

import argparse
import contextlib
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from harness import gateway
from provider_fixtures import HOST, KEY, endpoint, expect, request, until, url

MODEL = "org/model/slash"
FAST = {"fleet.backoffMs": 100, "fleet.reconcileSec": 1, "fleet.proxyFailures": 1,
        "fleet.proxyPauseSec": 2, "proxy.recheckSec": 1, "proxy.reserve": 0}


def control(admin, op, **fields):
    status, body, _ = request(admin, "/control", json.dumps(dict(op=op, **fields)).encode(),
                              {"Content-Type": "application/json", "X-AnyDrip": "1"})
    return status, json.loads(body)


def ctl(admin, op, **fields):
    status, value = control(admin, op, **fields)
    expect(status == 200, f"{op}: {value}")
    return value


def environment(**extra):
    env = dict(os.environ, ANYDRIP_KEY_LAB=KEY, **extra)
    if "ANYDRIP_MANAGER" not in extra:
        env.pop("ANYDRIP_MANAGER", None)
    env.pop("ANYDRIP_KEY_ABSENT", None)
    return env


def spec(upstream, count=5, **changes):
    body = {"name": "Lab", "count": count,
            "upstream": {"kind": "openai-compatible", "apiType": "chat", "baseUrl": url(upstream) + "/v1",
                         "keyEnv": "ANYDRIP_KEY_LAB", "models": [MODEL]},
            "proxy": {"mode": "exclusive"}}
    body.update(changes)
    return body


class Lab:
    def __init__(self, stack, exe, proxies):
        self.exe = exe
        self.folder = stack.enter_context(tempfile.TemporaryDirectory())
        self.router = stack.enter_context(endpoint(resources=True))
        self.upstream = stack.enter_context(endpoint())
        self.proxies = [stack.enter_context(endpoint()) for _ in range(proxies)]
        self.admin = 0

    @contextlib.contextmanager
    def running(self):
        with gateway(self.exe, url(self.router), self.folder, env=environment()) as ports:
            self.admin = ports[1]
            ctl(self.admin, "settings", values=FAST)
            yield self

    def add_proxies(self, servers):
        ctl(self.admin, "proxies", action="add", text="\n".join(url(p) for p in servers))

    def save(self, body):
        return ctl(self.admin, "fleets", action="save", fleet=body)["fleet"]

    def fleet(self):
        return ctl(self.admin, "fleets")["fleets"][0]

    def await_phase(self, phase, ready=None, seconds=20):
        seen = {}

        def check():
            seen.update(self.fleet())
            return seen["phase"] == phase and (ready is None or seen["ready"] == ready) and dict(seen)

        try:
            return until(check, seconds)
        except AssertionError:
            raise AssertionError(f"waiting for {phase}/{ready}, last: {json.dumps(seen, ensure_ascii=True)}")

    def rows(self, kind):
        return list(self.router.rows[kind].values())

    def combo(self):
        return next((c["models"] for c in self.rows("combos") if c["name"] == "lab-combo"), [])

    def stored(self, key):
        with contextlib.closing(sqlite3.connect(str(Path(self.folder) / "gateway.sqlite"))) as db:
            return json.loads(db.execute("SELECT v FROM data WHERE k=?", (key,)).fetchone()[0])

    def call(self, fleet, body=None, member=None):
        payload = json.dumps(dict({"model": MODEL, "messages": []}, **(body or {}))).encode()
        credential = self.stored("fleet:" + fleet["id"])["credential"]
        probe = {"X-AnyDrip-Probe": member["id"]} if member else {}
        return request(self.admin, f"/bridge/{fleet['id']}/v1/chat/completions", payload,
                       {"Content-Type": "application/json", "Authorization": "Bearer " + credential, **probe})

    def proxy_of(self, member):
        return next(p for p in self.proxies if url(p) == member["proxy"])


@contextlib.contextmanager
def lab(exe, proxies=5):
    with contextlib.ExitStack() as stack:
        yield Lab(stack, exe, proxies)


def one_command_provisioning(exe):
    with lab(exe) as t, t.running():
        t.router.rows["combos"]["mine"] = {"id": "mine", "name": "lab-combo", "models": ["mine/a"]}
        t.add_proxies(t.proxies)
        fleet = t.save(spec(t.upstream))
        fleet = t.await_phase("ready", 5)
        members = fleet["members"]
        expect(len({m["proxy"] for m in members}) == 5, "distinct proxies")
        expect(len({m["clientId"] for m in members}) == 5 and len({m["machineId"] for m in members}) == 5,
               "distinct identities")
        nodes, connections = t.rows("provider-nodes"), t.rows("providers")
        expect(len(nodes) == 1 and len(connections) == 1, "one provider per fleet")
        node, connection = nodes[0], connections[0]
        expect(node["name"] == "Lab" and node["prefix"] == "Lab" and
               node["baseUrl"] == f"http://{HOST}:{t.admin}/bridge/{fleet['id']}/v1",
               "provider is the fleet bridge under the fleet name")
        expect(connection["provider"] == node["id"] and connection["name"] == "Lab" and
               connection["apiKey"] == t.stored("fleet:" + fleet["id"])["credential"],
               "connection carries the fleet relay credential")
        expect(t.combo() == ["mine/a"], "foreign combo untouched")
        for member in members:
            expect(t.call(fleet, member=member)[0] == 200, "bridge call")
            seen = [e for e in t.proxy_of(member).seen if e["path"].endswith("/chat/completions")]
            expect(seen and all(e["headers"]["x-anydrip-client-id"] == member["clientId"] for e in seen),
                   "each identity leaves through its own proxy")
        traffic = until(lambda: (lambda f: f["traffic"] if f["traffic"]["requests"] >= 5 else None)(t.fleet()), 5)
        expect(traffic["ok"] >= 5 and traffic["switches"] == 0 and traffic["failovers"] == 0, traffic)
        expect(all("failovers" in m and "ttfbP95Ms" in m for m in t.fleet()["members"]), "member diagnostics")
        expect(not t.upstream.seen or all(e["headers"].get("x-anydrip-client-id") for e in t.upstream.seen),
               "no upstream call without identity")

        t.save(dict(fleet_id(fleet), count=2))
        until(lambda: len(t.fleet()["members"]) == 2, 20)
        shrunk = t.await_phase("ready", 2)
        expect([m["id"] for m in shrunk["members"]] == [m["id"] for m in members[:2]], "scale down keeps others")
        expect(len(t.rows("providers")) == 1 and len(t.rows("provider-nodes")) == 1, "scale down keeps one provider")

        ctl(t.admin, "fleets", action="remove", id=fleet["id"])
        until(lambda: not ctl(t.admin, "fleets")["fleets"], 20)
        expect(not t.rows("provider-nodes") and not t.rows("providers") and t.combo() == ["mine/a"],
               "removal cleans up only its own resources")
    print("one-command-provisioning-scale-remove", flush=True)


def fleet_id(fleet):
    return {"id": fleet["id"]}


def restart_and_partial_failure(exe):
    with lab(exe, 3) as t:
        t.router.fault = ("POST", "providers", "after")  # committed, answer lost
        with t.running():
            t.add_proxies(t.proxies)
            t.save(spec(t.upstream, 3))
            until(lambda: t.router.fault is None, 10)
        with t.running():
            before = t.await_phase("ready", 3)
        with t.running():
            after = t.await_phase("ready", 3)
            expect([(m["id"], m["clientId"], m["proxy"]) for m in before["members"]] ==
                   [(m["id"], m["clientId"], m["proxy"]) for m in after["members"]], "identities survive restart")
            expect(len(t.rows("provider-nodes")) == 1 and len(t.rows("providers")) == 1
                   and not t.rows("combos"), "no duplicates")
    print("partial-failure-restart-convergence", flush=True)


def refusals_keep_the_member(exe):
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies)
        t.save(spec(t.upstream, 2))
        fleet = t.await_phase("ready", 2)
        first, second = fleet["members"]
        expect(t.call(fleet, {"status": 401}, member=first)[0] == 401, "upstream refusal passes through")
        expect(t.call(fleet, member=first)[0] == 503, "refused member is not called again")
        # With onRefusal=replace, an auth refusal is replaced by a fresh identity and proxy
        # while the rest of the pool is untouched and keeps serving.
        successor = until(lambda: next((m for m in t.fleet()["members"]
                                        if m["replaces"] == first["id"] and m["state"] != "standby"), None), 30)
        expect(successor["clientId"] != first["clientId"] and successor["proxy"] != first["proxy"],
               "an auth refusal is replaced with its own identity and proxy")
        now = next(m for m in t.fleet()["members"] if m["id"] == second["id"])
        expect((now["clientId"], now["proxy"]) == (second["clientId"], second["proxy"]),
               "the other member keeps its identity and proxy")
        expect(t.call(fleet)[0] == 200, "the rest of the pool keeps serving")
        posts = lambda: sum(1 for p in t.proxies for e in p.seen
                            if e["method"] == "POST" and e["path"].endswith("/chat/completions"))
        hits = posts()
        expect(t.call(fleet, {"status": 429, "retryAfter": 120}, member=now)[0] == 429,
               "rate limit passes through")
        expect(t.call(fleet, member=now)[0] == 503, "member waits")
        expect(posts() <= hits + 1, "no retry while refused")
        # With onRefusal=replace a 429 is replaced whole at once: the successor has its own
        # identity and proxy and serves as soon as its own probe proves it.
        successor = until(lambda: next((m for m in t.fleet()["members"]
                                        if m["replaces"] == now["id"] and m["state"] == "ready"), None), 30)
        expect(successor["clientId"] != now["clientId"] and successor["proxy"] != now["proxy"],
               "a rate-limited member is replaced with its own identity and proxy")
        expect(t.call(fleet)[0] == 200, "the rest of the pool keeps serving")
    print("auth-replaced-rate-limit-waits", flush=True)


def dead_proxy_replaces_member(exe):
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2))
        fleet = t.await_phase("ready", 2)
        keep, lose = fleet["members"]
        dead = t.proxy_of(lose)
        dead.shutdown()
        dead.server_close()
        t.call(fleet, member=lose)

        def replaced():
            fleet = t.fleet()
            return fleet["replacements"] and fleet["phase"] == "ready" and fleet

        fleet = until(replaced, 30)
        successor = next(m for m in fleet["members"] if m["replaces"] == lose["id"])
        expect(successor["clientId"] != lose["clientId"] and successor["proxy"] != lose["proxy"], "new unit")
        expect(any(m["id"] == keep["id"] and m["proxy"] == keep["proxy"] for m in fleet["members"]),
               "healthy member untouched")
        expect(len(t.rows("providers")) == 1 and len(t.rows("provider-nodes")) == 1, "replacement keeps one provider")
        checks = [e for e in t.proxy_of(successor).seen if e["path"].endswith("/chat/completions")]
        expect(checks and checks[0]["headers"]["x-anydrip-client-id"] == successor["clientId"],
               "successor is tested through its own proxy and identity before the swap")
        expect(t.call(fleet, member=successor)[0] == 200, "successor serves")

        ctl(t.admin, "proxies", action="block", ids=[keep["proxy"]])
        expect(t.call(fleet, member=keep)[0] == 503, "a blocked proxy is never used")
    print("proxy-loss-replacement-and-block", flush=True)


def failover_diagnostics(exe):
    with lab(exe, 4) as t, t.running():
        # No warm tunnels: the dead proxy must be dialed and fail inside this exchange.
        ctl(t.admin, "settings", values={"output.standbyMin": 0, "output.standbyTotal": 0})
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2))
        fleet = t.await_phase("ready", 2)
        first, second = fleet["members"]
        dead = t.proxy_of(first)
        dead.shutdown()
        dead.server_close()
        expect(t.call(fleet)[0] == 200, "the second member serves after the first fails")
        fleet = until(lambda: (lambda f: f if f["traffic"]["failovers"] >= 1 else None)(t.fleet()), 10)
        traffic = fleet["traffic"]
        expect(traffic["switches"] >= 1 and traffic["failover"] and traffic["failover"]["count"] >= 1, traffic)
        row = next((m for m in fleet["members"] if m["id"] == first["id"]), None)
        expect(row and row["failovers"] >= 1, "the failed member is charged with the switch")
    print("failover-diagnostics", flush=True)


def replacement_without_pulse(exe):
    """A broken provider is replaced and proven without waiting for the background pulse."""
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2, recovery={"replaceAfterFailures": 2, "providerPauseSec": 30}))
        fleet = t.await_phase("ready", 2)
        victim, peer = fleet["members"]
        t.upstream.identity_status[victim["clientId"]] = 500
        ctl(t.admin, "settings", values={"system.backgroundTickMs": 5000, "fleet.reconcileSec": 30})
        started = time.monotonic()
        expect(t.call(fleet, {"status": 500}, member=victim)[0] >= 500, "first failure")
        expect(t.call(fleet, member=peer)[0] == 200, "the peer still serves")
        expect(t.call(fleet, {"status": 500}, member=victim)[0] >= 500, "second failure")
        fleet = until(lambda: (lambda f: f if f["replacements"] and f["phase"] == "ready" else None)(t.fleet()), 8)
        elapsed = time.monotonic() - started
        expect(elapsed < 3, f"replacement does not wait for the background pulse: {elapsed:.2f}s")
        successor = next(m for m in fleet["members"] if m["replaces"] == victim["id"])
        expect(t.call(fleet, member=successor)[0] == 200, "successor serves")
    print("replacement-without-pulse", flush=True)


def reasons_and_input(exe):
    with lab(exe, 1) as t, t.running():
        status, value = control(t.admin, "fleets", action="save", fleet=spec(t.upstream, 0))
        expect(status == 400 and value["field"] == "count" and value["message"], "invalid count")
        bad = spec(t.upstream, 1)
        bad["upstream"] = dict(bad["upstream"], keyEnv="ANYDRIP_KEY_ABSENT")
        fleet = t.save(bad)
        expect(fleet["phase"] == "blocked" and "ANYDRIP_KEY_ABSENT" in fleet["reason"]["action"], "names the key")
        expect(not t.rows("providers"), "nothing provisioned without a key")
        ctl(t.admin, "fleets", action="save", fleet=dict(spec(t.upstream, 2), id=fleet["id"]))
        short = t.await_phase("blocked", 0)
        expect(short["reason"]["code"] == "no_source" and short["reason"]["action"] and not t.upstream.seen,
               "says what is missing and never goes direct")
        t.add_proxies(t.proxies)
        t.await_phase("degraded", 1)

        text = json.dumps([ctl(t.admin, "fleets"), ctl(t.admin, "events"), ctl(t.admin, "monitor")])
        expect(KEY not in text, "credential never leaves the process")
        for headers in ({"Host": "evil.example"}, {"Origin": "http://evil.example", "X-AnyDrip": "1"}, {}):
            expect(request(t.admin, "/control", b'{"op":"fleets"}', headers)[0] == 403, "local console only")
    print("reasons-validation-admin-boundary", flush=True)


def stored_profiles_become_fleets(exe):
    with lab(exe, 0) as t:
        profiles = [{"id": f"old{n}", "name": f"Old {n}", "kind": "openai-compatible", "apiType": "chat",
                     "baseUrl": url(t.upstream) + "/v1", "keyEnv": "ANYDRIP_KEY_LAB", "enabled": True,
                     "proxy": {"mode": "direct"}, "models": [MODEL], "combo": "lab-combo",
                     "clientId": f"client-{n}", "machineId": f"machine-{n}"} for n in (1, 2)]
        with contextlib.closing(sqlite3.connect(str(Path(t.folder) / "gateway.sqlite"))) as db, db:
            db.execute("CREATE TABLE IF NOT EXISTS data(k TEXT PRIMARY KEY,v TEXT NOT NULL)")
            db.execute("INSERT INTO data VALUES(?,?)",
                       ("providerProfiles", json.dumps({"profiles": profiles, "runtimeProfiles": profiles})))
        with t.running():
            fleet = t.await_phase("ready", 2)
            expect({(m["clientId"], m["machineId"]) for m in fleet["members"]} ==
                   {("client-1", "machine-1"), ("client-2", "machine-2")}, "identities kept")
        with contextlib.closing(sqlite3.connect(str(Path(t.folder) / "gateway.sqlite"))) as db:
            expect(db.execute("SELECT 1 FROM data WHERE k='providerProfiles'").fetchone(), "old data kept")
    print("stored-profile-migration", flush=True)


def member_load_balancing(exe):
    """Equally healthy members share traffic; a failing member is blamed and fails over."""
    with lab(exe, 0) as t, t.running():
        fleet = t.save(spec(t.upstream, 3, proxy={"mode": "direct"}))
        fleet = t.await_phase("ready", 3)
        members = fleet["members"]
        before = len(t.upstream.seen)
        codes = [t.call(fleet)[0] for _ in range(12)]
        expect(codes == [200] * 12, "every call succeeds")
        counts = {}
        for row in t.upstream.seen[before:]:
            ident = row["headers"].get("x-anydrip-client-id", "")
            counts[ident] = counts.get(ident, 0) + 1
        expect(len(counts) >= 2 and all(count >= 2 for count in counts.values()), f"traffic is spread: {counts}")
        t.upstream.identity_status[members[0]["clientId"]] = 503
        expect(t.call(fleet, member=members[0])[0] == 503, "the failing member answers 503")
        row = next(m for m in t.fleet()["members"] if m["id"] == members[0]["id"])
        expect(row["failures"] > 0, f"the failing member is blamed: {row}")
        codes = [t.call(fleet)[0] for _ in range(8)]
        expect(codes == [200] * 8, f"the pool avoids the blamed member: {codes}")
    print("member-load-balancing", flush=True)


def manager_hears_about_its_settings(exe):
    with endpoint() as manager, tempfile.TemporaryDirectory() as folder:
        env = environment(ANYDRIP_MANAGER=url(manager))
        with gateway(exe, "http://127.0.0.1:1", folder, env=env) as (_, admin):
            ctl(admin, "settings", values={"proxy.reserve": 1})
            expect(not manager.seen, "gateway-only settings stay here")
            value = ctl(admin, "settings", values={"router.apiTimeoutMs": 4000})
            sent = json.loads(manager.seen[-1]["body"])
            expect(sent == {"action": "save", "body": {"router.apiTimeoutMs": 4000}} and "runtime" in value,
                   "supervisor receives the change")
        env = environment(ANYDRIP_MANAGER="http://127.0.0.1:1")
        with gateway(exe, "http://127.0.0.1:1", folder, env=env) as (_, admin):
            status, value = control(admin, "settings", values={"router.apiTimeoutMs": 4500})
            expect(status == 400 and value["error"] == "runtime_unavailable", "manager failure is reported")
    print("settings-reach-the-supervisor", flush=True)


def bridge_candidate_cap_cache(exe):
    """The bridge reads candidatesPerRequest from its cached settings, not a stale copy."""
    with lab(exe, 4) as t, t.running():
        ctl(t.admin, "settings", values={"output.standbyMin": 0, "output.standbyTotal": 0,
                                         "proxy.recheckSec": 0, "proxy.freshSec": 86400,
                                         "fleet.proxyFailures": 100, "fleet.replaceAfterFailures": 100,
                                         "fleet.proxyPauseSec": 3600})
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2))
        fleet = t.await_phase("ready", 2)
        first, _ = fleet["members"]
        dead = t.proxy_of(first)
        dead.shutdown()
        dead.server_close()
        ctl(t.admin, "settings", values={"output.candidatesPerRequest": 1})
        codes = [t.call(fleet)[0] for _ in range(4)]
        expect(503 in codes and 200 in codes, f"cap 1 tries only the selected member: {codes}")
        ctl(t.admin, "settings", values={"output.candidatesPerRequest": 4})
        codes = [t.call(fleet)[0] for _ in range(4)]
        expect(codes == [200] * 4, f"cap 4 fails over to the healthy member: {codes}")
    print("bridge-candidate-cap-cache", flush=True)


def replacement_promotes_on_proof(exe):
    """A proven successor takes the old member's place without another observe round trip."""
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2))
        fleet = t.await_phase("ready", 2)
        _, lose = fleet["members"]
        dead = t.proxy_of(lose)
        dead.shutdown()
        dead.server_close()
        t.router.get_delay = 0.35  # every 9Router observe now costs 350 ms
        t.call(fleet, member=lose)
        successor = until(lambda: next((m for m in t.fleet()["members"]
                                        if m["replaces"] == lose["id"]), None), 20)
        until(lambda: any(e["method"] == "POST" and e["path"].endswith("/chat/completions") and
                          e["headers"].get("x-anydrip-client-id") == successor["clientId"]
                          for e in t.upstream.seen), 20)
        probed_at = time.monotonic()
        until(lambda: any(r["oldId"] == lose["id"] for r in t.fleet()["replacements"]), 10)
        promoted_ms = round((time.monotonic() - probed_at) * 1000, 1)
        expect(promoted_ms < 300,
               f"a proven successor is promoted without another observe round trip ({promoted_ms} ms)")
    print("replacement-promotes-on-proof", flush=True)


def rate_limit_failover_and_replacement(exe):
    """A 429 on one member fails over to a healthy peer, replaces the refused member with a fresh
    identity and proxy, and passes the refusal through verbatim when every member is rate-limited."""
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2))
        fleet = t.await_phase("ready", 2)
        first, second = fleet["members"]
        t.upstream.identity_status[first["clientId"]] = 429
        status, body, headers = t.call(fleet)
        expect(status == 200, f"a 429 on one member fails over to the healthy peer: {status}")
        traffic = until(lambda: (lambda f: f["traffic"] if f["traffic"]["failovers"] >= 1 else None)(t.fleet()), 5)
        expect(traffic["failovers"] >= 1, f"the failover is counted: {traffic}")
        successor = until(lambda: next((m for m in t.fleet()["members"]
                                        if m["replaces"] == first["id"] and m["state"] == "ready"), None), 30)
        expect(successor["clientId"] != first["clientId"] and successor["proxy"] != first["proxy"],
               "the rate-limited member is replaced with its own identity and proxy")
        replacements = t.fleet()["replacements"]
        expect(any(r["oldId"] == first["id"] and r["reason"] == "rate_limit" for r in replacements),
               f"the replacement records the rate-limit reason: {replacements}")
        expect(t.call(fleet)[0] == 200, "the pool keeps serving after the replacement")
        for member in t.fleet()["members"]:
            if member["state"] == "ready":
                t.upstream.identity_status[member["clientId"]] = 429
        status, body, headers = t.call(fleet)
        expect(status == 429, f"all members rate-limited returns 429: {status}")
        expect(json.loads(body)["error"]["message"] == "lab classified failure", "upstream body passes through")
        expect(headers.get("Retry-After") == "1", f"Retry-After passes through: {headers}")
    print("rate-limit-failover-replacement", flush=True)


CASES = (manager_hears_about_its_settings, one_command_provisioning, restart_and_partial_failure, refusals_keep_the_member,
         dead_proxy_replaces_member, replacement_promotes_on_proof, failover_diagnostics, replacement_without_pulse,
         reasons_and_input, stored_profiles_become_fleets, member_load_balancing, bridge_candidate_cap_cache,
         rate_limit_failover_and_replacement)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("case", nargs="*")
    args = parser.parse_args()
    for case in CASES:
        if not args.case or case.__name__ in args.case:
            case(args.exe.resolve())
