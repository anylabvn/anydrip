"""Acceptance 2 against real 9Router 0.6.5: a dead proxy replaces its member whole, refusals stall.

The default recovery policy: onRefusal replace (a 429 waits out its window, an auth refusal is
replaced once), onFailure replace. Loopback fixtures, own supervisor and own ports.
"""

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fleet_lab import (
    CLIENT_HEADER, FAST, FLEET_NAME, Lab, fleet_body, kill_proxy, port_of, router_view, wait_until,
)
from fleet_runtime import assert_nine_router
from provider_fixtures import KEY, expect, url


def start_replace_fleet(lab):
    """The default policy: a refused or broken member is replaced whole, a 429 waits its window."""
    lab.set(dict(FAST, **{"proxy.admission": "trusted-sources", "proxy.checkUrl": url(lab.upstream) + "/health"}))
    lab.publish(lab.proxies)
    lab.save_source("lab", trusted=True)
    fleet = lab.ctl("fleets", action="save",
                    fleet=fleet_body(lab, count=5, recovery={
                        "onRefusal": "replace", "onFailure": "replace",
                        "proxyFailures": 1, "replaceAfterFailures": 1, "rateLimitWaitSec": 30}))["fleet"]
    return fleet["id"]


def assert_members_local(lab, members):
    """Five distinct proxies drawn from the fixtures, five distinct identities, never colliding."""
    expect(len(members) == 5, "exactly five members in fleet status")
    expect(len({port_of(m["proxy"]) for m in members}) == 5 and
           {m["proxy"] for m in members} <= {url(proxy) for proxy in lab.proxies},
           "five distinct proxies, each one a fixture proxy")
    for field in ("id", "clientId", "machineId"):
        expect(len({m[field] for m in members}) == 5, f"five distinct {field} values")
    expect(len({m["clientId"] for m in members} | {m["machineId"] for m in members}) == 10,
           "client and machine identities never collide")


def replace_after_proxy_death(lab, fleet):
    members = fleet["members"]
    lose, keep = members[1], [m for m in members if m["id"] != members[1]["id"]]
    connections_before, nodes_before = router_view(lab)
    connection_before = next(c for c in connections_before.values() if c["name"] == FLEET_NAME)
    kill_proxy(lab, port_of(lose["proxy"]))
    deadline = time.monotonic() + 180
    while time.monotonic() < deadline:
        status = lab.fleet(fleet["id"])
        if status["replacements"] and status["phase"] == "ready" and not any(
                m["id"] == lose["id"] for m in status["members"]):
            break
        time.sleep(1)
    else:
        raise AssertionError(f"no replacement inside 180 s, last {json.dumps(status)[:1200]}")
    successor = next(m for m in status["members"] if m["replaces"] == lose["id"])
    expect(successor["clientId"] != lose["clientId"] and successor["machineId"] != lose["machineId"],
           "the successor has its own identity")
    expect(successor["proxy"] and successor["proxy"] != lose["proxy"], "the successor has its own proxy")
    for member in keep:
        now = next(m for m in status["members"] if m["id"] == member["id"])
        expect((now["clientId"], now["proxy"]) == (member["clientId"], member["proxy"]),
               "a healthy member keeps its identity and proxy")
    connections, nodes = router_view(lab)
    connection_after = next(c for c in connections.values() if c["name"] == FLEET_NAME)
    expect(connection_after["id"] == connection_before["id"] and connection_after["provider"] ==
           connection_before["provider"], "the replacement reuses the fleet's one provider")
    assert_nine_router(lab, fleet["id"])
    print("real 9Router: dead proxy -> member replaced whole, new identity and proxy, one provider kept",
          flush=True)


def refusal_stalls(lab, fleet_id):
    """Each refusal on its own member: 9Router keeps a per-connection circuit after a refusal."""
    for index, (status_code, code) in enumerate(((429, "rate_limit"), (401, "auth"))):
        before = {m["id"]: (m["clientId"], m["proxy"]) for m in lab.fleet(fleet_id)["members"]}
        recorded = len(lab.fleet(fleet_id)["replacements"])
        key = lab.inference_key()
        # Every member would answer with this refusal, so whichever candidate the bridge
        # picks is the one that stalls; the injection stays for the whole observation window.
        for row in lab.fleet(fleet_id)["members"]:
            lab.upstream.identity_status[row["clientId"]] = status_code
        try:
            marker = f"stall-{status_code}"
            code_seen, data, _ = lab.chat(key, {"messages": [{"role": "user", "content": marker}]})
            # A refusal is an upstream answer, never a transport failure: it reaches the client.
            expect(code_seen >= 400, f"{status_code} surfaces as a client error, got {code_seen} {data[:200]!r}")
            print(f"  {status_code} upstream -> client {code_seen}", flush=True)
            # The bridge serves the refusal from exactly one member, and never rotates identities
            # to dodge it: the origin POST carries that member's identity.
            origins = lab.origin_posts(marker)
            expect(len(origins) == 1, f"one origin POST for {marker}, got {len(origins)}")
            refused_id = next((mid for mid, (client, _) in before.items()
                               if origins[0]["headers"].get(CLIENT_HEADER.lower()) == client), None)
            expect(refused_id is not None, "the origin request carries a member's identity")
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                current = lab.fleet(fleet_id)
                marked = next((m for m in current["members"]
                               if m["id"] == refused_id and m.get("reasonCode") == code), None)
                # An auth refusal replaces its member within a reconcile pass, so the record is
                # the durable evidence that the refusal was seen and acted on.
                if marked or (code == "auth" and any(
                        r["oldId"] == refused_id for r in current["replacements"])):
                    break
                time.sleep(0.5)
            else:
                raise AssertionError(f"{status_code} produced no {code} reason: {json.dumps(current)[:1200]}")
            for mid, (client, proxy) in before.items():
                if mid == refused_id:
                    continue
                now = next((m for m in current["members"] if m["id"] == mid), None)
                expect(now is not None and (now["clientId"], now["proxy"]) == (client, proxy),
                       f"{status_code} leaves every other member untouched")
            if code == "auth":
                def replaced():
                    now = lab.fleet(fleet_id)
                    successor = next((m for m in now["members"]
                                      if m["replaces"] == refused_id and not m.get("standby")), None)
                    return successor if (successor and len(now["members"]) == 5) else None
                successor = wait_until(replaced, "auth refusal replaced whole", 90)
                expect(successor["clientId"] and successor["clientId"] != before[refused_id][0]
                       and successor["proxy"] and successor["proxy"] != before[refused_id][1],
                       "an auth refusal is replaced with its own identity and proxy")
            else:
                time.sleep(8)  # several reconcile passes
                current = lab.fleet(fleet_id)
                expect(not any(r["oldId"] == refused_id for r in current["replacements"]),
                       "a rate-limited member waits out its window instead of being replaced")
            expect(len(lab.fleet(fleet_id)["replacements"]) >= recorded, "replacements are only ever appended")
        finally:
            for client, _ in before.values():
                lab.upstream.identity_status.pop(client, None)
        lab.ctl("fleets", action="retry", id=fleet_id)
        lab.wait_phase(fleet_id, "ready", ready=5, seconds=120)
    print("real 9Router: 401 and 429 stall the fleet with a reason and never rotate", flush=True)


def run(exe, node, release):
    with Lab(exe, node, release, proxies=7) as lab:
        fleet_id = start_replace_fleet(lab)
        fleet = lab.wait_phase(fleet_id, "ready", ready=5)
        assert_members_local(lab, fleet["members"])
        assert_nine_router(lab, fleet_id)
        # Refusals first: 9Router keeps its own per-connection cooldown after a 429, and a
        # replacement in between would make the next refusal's observation ambiguous.
        refusal_stalls(lab, fleet_id)
        replace_after_proxy_death(lab, lab.fleet(fleet_id))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--release", type=Path, default=Path("state/releases/0.6.5"))
    parser.add_argument("--node", default="node")
    args = parser.parse_args()
    run(args.exe.resolve(), args.node, args.release.resolve())
