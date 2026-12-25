"""Fleet contract tests against a freshly built gateway: loopback fixtures and temporary state only."""

import argparse
import contextlib
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from harness import gateway
from provider_fixtures import HOST, KEY, endpoint, expect, request, until, url

MODEL = "org/model/slash"
FAST = {"fleet.backoffMs": 100, "fleet.reconcileSec": 1, "fleet.proxyFailures": 1,
        "proxy.reserve": 0}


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
    body = {"name": "Lab", "count": count, "combo": {"name": "lab-combo"},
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

    def call(self, member, body=None):
        payload = json.dumps(dict({"model": MODEL, "messages": []}, **(body or {}))).encode()
        return request(self.admin, f"/bridge/{member['id']}/v1/chat/completions", payload,
                       {"Content-Type": "application/json", "Authorization": "Bearer " + KEY})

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
        expect(len(t.rows("provider-nodes")) == 5 and len(t.rows("providers")) == 5, "five providers")
        expect(t.combo()[0] == "mine/a" and len(t.combo()) == 6, "foreign combo member stays first")
        writes = len(t.router.writes)
        for member in members:
            expect(t.call(member)[0] == 200, "bridge call")
            seen = [e for e in t.proxy_of(member).seen if e["path"].endswith("/chat/completions")]
            expect(seen and all(e["headers"]["x-anydrip-client-id"] == member["clientId"] for e in seen),
                   "each identity leaves through its own proxy")
        expect(not t.upstream.seen or all(e["headers"].get("x-anydrip-client-id") for e in t.upstream.seen),
               "no upstream call without identity")

        t.save(dict(fleet_id(fleet), count=2))
        until(lambda: len(t.fleet()["members"]) == 2, 20)
        shrunk = t.await_phase("ready", 2)
        expect([m["id"] for m in shrunk["members"]] == [m["id"] for m in members[:2]], "scale down keeps others")
        until(lambda: len(t.rows("providers")) == 2 and len(t.rows("provider-nodes")) == 2 and len(t.combo()) == 3)
        expect(len(t.router.writes) > writes, "scale down wrote")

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
            expect(len(t.rows("provider-nodes")) == 3 and len(t.rows("providers")) == 3
                   and len(t.rows("combos")) == 1 and len(t.combo()) == 3, "no duplicates")
    print("partial-failure-restart-convergence", flush=True)


def refusals_keep_the_member(exe):
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies)
        t.save(spec(t.upstream, 2))
        first, second = t.await_phase("ready", 2)["members"]
        expect(t.call(first, {"status": 401})[0] == 401, "upstream refusal passes through")
        paused = t.await_phase("degraded", 1)["members"][0]
        hits = sum(len(p.seen) for p in t.proxies)
        expect(t.call(first)[0] == 503, "paused member is not called")
        expect(t.call(second, {"status": 429, "retryAfter": 120})[0] == 429, "rate limit passes through")
        expect(t.call(second)[0] == 503, "member waits")
        fleet = t.fleet()
        expect(sum(len(p.seen) for p in t.proxies) <= hits + 2, "no retry while refused")
        expect([(m["id"], m["clientId"], m["proxy"]) for m in fleet["members"]] ==
               [(m["id"], m["clientId"], m["proxy"]) for m in (first, second)] and not fleet["replacements"],
               "401 and 429 never create an identity or move the proxy")
        expect(paused["reason"] and fleet["reason"]["message"], "reasons are reported")
        ctl(t.admin, "fleets", action="retry", id=fleet["id"])
        t.await_phase("ready", 2)
        expect(t.call(first)[0] == 200, "retry restores the same identity")
    print("auth-pause-rate-limit-wait", flush=True)


def dead_proxy_replaces_member(exe):
    with lab(exe, 4) as t, t.running():
        t.add_proxies(t.proxies[:3])
        t.save(spec(t.upstream, 2))
        keep, lose = t.await_phase("ready", 2)["members"]
        position = t.combo().index(next(m for m in t.combo() if lose["id"] in m))
        dead = t.proxy_of(lose)
        dead.shutdown()
        dead.server_close()
        t.call(lose)

        def replaced():
            fleet = t.fleet()
            return fleet["replacements"] and fleet["phase"] == "ready" and fleet

        fleet = until(replaced, 30)
        successor = next(m for m in fleet["members"] if m["replaces"] == lose["id"])
        expect(successor["clientId"] != lose["clientId"] and successor["proxy"] != lose["proxy"], "new unit")
        expect(any(m["id"] == keep["id"] and m["proxy"] == keep["proxy"] for m in fleet["members"]),
               "healthy member untouched")
        until(lambda: len(t.rows("providers")) == 2 and len(t.combo()) == 2, 10)
        checks = [e for e in t.proxy_of(successor).seen if e["path"].endswith("/v1/models")]
        expect(checks and checks[0]["headers"]["x-anydrip-client-id"] == successor["clientId"],
               "successor is tested through its own proxy and identity before the swap")
        expect(successor["id"] in t.combo()[position], "successor takes the same combo position")
        expect(t.call(successor)[0] == 200, "successor serves")

        ctl(t.admin, "proxies", action="block", ids=[keep["proxy"]])
        expect(t.call(keep)[0] == 503, "a blocked proxy is never used")
    print("proxy-loss-replacement-and-block", flush=True)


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


CASES = (manager_hears_about_its_settings, one_command_provisioning, restart_and_partial_failure, refusals_keep_the_member,
         dead_proxy_replaces_member, reasons_and_input, stored_profiles_become_fleets)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("case", nargs="*")
    args = parser.parse_args()
    for case in CASES:
        if not args.case or case.__name__ in args.case:
            case(args.exe.resolve())
