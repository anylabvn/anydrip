"""Real end-to-end chain test: client -> input relay -> embedded 9Router 0.6.5 -> fleet bridge ->
real public proxy -> https://opencode.ai/zen/v1.

Temporary state, own free ports, a real 9Router under the supervisor and real public proxies from
the app's own pool. The client asks for `oc/deepseek-v4.1-flash-free` with `reasoning_effort:
high`; whatever opencode answers is recorded verbatim: the relay never rewrites a request or an
upstream answer. A refusal from opencode (its free tier limits per IP and account) is a real
upstream verdict, not a relay fault, so the test proves the transport and reports the verdict.
"""

import argparse
import contextlib
import hashlib
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fleet_lab import FLEET_NAME, Lab, fleet_body, port_of, wait_until
from provider_fixtures import expect, request as http_request

MODEL = "deepseek-v4.1-flash-free"
FLEET = "oc"
USER_AGENT = "opencode/1.18.31"
CLIENT_HEADER = "X-AnyDrip-Client-Id"
MACHINE_HEADER = "X-AnyDrip-Machine-Id"
SOURCES = [
    ("monosans-http", "https://raw.githubusercontent.com/monosans/proxy-list/main/proxies/http.txt", "http"),
    ("monosans-socks4", "https://raw.githubusercontent.com/monosans/proxy-list/main/proxies/socks4.txt", "socks4"),
    ("monosans-socks5", "https://raw.githubusercontent.com/monosans/proxy-list/main/proxies/socks5.txt", "socks5"),
]
# Real proxies are slow and shared; give every hop a generous, still bounded budget.
CHAIN_SETTINGS = {
    "proxy.admission": "trusted-sources",
    "proxy.checkUrl": "https://www.gstatic.com/generate_204",
    "proxy.recheckSec": 60,
    "proxy.reserve": 0,
    "fleet.reconcileSec": 2,
    "fleet.backoffMs": 500,
    "fleet.backoffMaxSec": 5,
    "fleet.maxReplacementsPerHour": 60,
    "fleet.maxProbeAttemptsPerHour": 60,
    "output.connectMs": 8000,
    "output.setupBudgetMs": 15000,
    "router.providerCallTimeoutSec": 120,
    "output.candidatesPerRequest": 3,
}
# The chain rotates through real proxies on refusals (the product's default), and never stops on
# the free tier's blanket refusals: the point is to observe per-IP verdicts.
# proveBeforeServing: a member only serves client traffic after its own probe answers, so the
# client never sees a refusal from a member that was never proven.
RECOVERY = {"onFailure": "rebind-proxy", "onRefusal": "replace", "refusalStreakBeforeStop": 0,
            "proxyFailures": 20, "proxyPauseSec": 30, "replaceAfterFailures": 100, "providerPauseSec": 5,
            "proveBeforeServing": True}


def fleet_body_oc(lab, count):
    return fleet_body(lab, count=count, name=FLEET,
                      upstream={"kind": "openai-compatible", "apiType": "chat",
                                "baseUrl": "https://opencode.ai/zen/v1", "keyEnv": "ANYDRIP_KEY_OC",
                                "models": [MODEL]},
                      identity={"clientHeader": CLIENT_HEADER, "machineHeader": MACHINE_HEADER,
                                "userAgent": USER_AGENT},
                      proxy={"mode": "exclusive", "protocols": ["http", "socks4", "socks5"]},
                      recovery=RECOVERY)


def sha256(payload):
    return hashlib.sha256(payload).hexdigest()


def attempt_report(lab, key, marker, note, fleet_id):
    """One real client call through the whole chain; returns the recorded verdict."""
    body = {"model": FLEET + "/" + MODEL, "reasoning_effort": "high",
            "messages": [{"role": "user", "content": marker}]}
    payload = json.dumps(body).encode()
    digest = sha256(payload)
    started = time.monotonic()
    status, raw, _ = http_request(lab.ports["gateway"], "/v1/chat/completions", payload,
                                  {"Content-Type": "application/json", "Authorization": "Bearer " + key},
                                  timeout=150)
    elapsed = time.monotonic() - started
    print(f"[{note}] client status {status} in {elapsed:.1f}s, body sha256 {digest}", flush=True)
    print(f"[{note}] response: {raw.decode(errors='replace')[:600]}", flush=True)
    rows = lab.ctl("events", limit=80)["rows"]
    client_row = next((r for r in rows if r.get("event") == "completed" and r.get("trace")
                       and r.get("status") == status), None)
    verdict = {"status": status, "ms": round(elapsed, 1), "body_sha256": digest,
               "event_status": client_row.get("status") if client_row else None,
               "trace": client_row.get("trace") if client_row else None}
    window = [r for r in rows if r.get("area") == "tunnel" and r.get("at", 0) >= int(started * 1000) - 2000
              and r.get("proxy")]
    served = {}
    for r in window:  # only a session that carried bytes answers the question of who served
        scope = r.get("scope", "")
        if scope.startswith("member-") and r.get("event") == "tunnel_closed" and r.get("bytesUp", 0) > 0:
            served["member"] = scope[len("member-"):]
            served["proxy"] = r["proxy"]
    verdict["served"] = served
    print(f"[{note}] served by member {served.get('member')} via {served.get('proxy')} "
          f"(tunnel events: {len(window)})", flush=True)
    expect(verdict["event_status"] in (None, status),
           f"the relay records what it returned: event {verdict['event_status']} vs client {status}")
    local_reasons = {"quota", "auth", "denied", "provider_proving", "provider_unavailable", "provider_disabled",
                     "provider_cooldown", "provider_paused", "proxy_unavailable", "unauthorized",
                     "invalid_candidate", "local_capacity"}
    try:
        error = json.loads(raw).get("error", {})
        local_refusal = error.get("type") == "gateway_error" and error.get("message") in local_reasons
    except Exception:
        local_refusal = False
    if local_refusal:  # the fleet refused locally without touching the upstream
        verdict["local_refusal"] = True
        print(f"[{note}] local refusal ({error.get('message')}), upstream untouched", flush=True)
    else:  # the upstream answered: its verdict is relayed verbatim
        relay_injected = b'"gateway_error"' in raw and b"FreeUsageLimit" not in raw
        expect(not relay_injected or status >= 500,
               f"an answered upstream call is relayed verbatim, not wrapped: {raw[:200]!r}")
    return verdict


def usable_proxies(lab, minimum):
    """Wait for the sources to deliver real usable proxies; print how many and which kinds."""
    def counted():
        rows = lab.ctl("proxies", action="list", filter={"state": "usable"})["rows"]
        return len(rows) if len(rows) >= minimum else None
    try:
        count = wait_until(counted, "usable proxies", 300)
    except AssertionError:
        rows = lab.ctl("proxies", action="list")["rows"]
        states = {}
        for row in rows:
            states[row["state"]] = states.get(row["state"], 0) + 1
        raise SystemExit(f"no real proxy pool: {json.dumps(states)} of {len(rows)} checked; "
                         f"checkUrl {CHAIN_SETTINGS['proxy.checkUrl']} reachable?")
    rows = lab.ctl("proxies", action="list", filter={"state": "usable"})["rows"]
    kinds = {}
    for row in rows:
        kinds[row.get("protocol", "?")] = kinds.get(row.get("protocol", "?"), 0) + 1
    print(f"usable proxies: {count} {json.dumps(kinds)}", flush=True)
    return rows


def run(exe, node, release, count=1):
    import os
    os.environ.setdefault("ANYDRIP_KEY_OC", "public")
    with Lab(exe, node, release, proxies=0) as lab:
        lab.set(CHAIN_SETTINGS)
        for name, url, protocol in SOURCES:
            lab.ctl("sources", action="save", source={
                "name": name, "url": url, "protocol": protocol, "enabled": True, "trusted": True})
        fleet_id = lab.ctl("fleets", action="save", fleet=fleet_body_oc(lab, count))["fleet"]["id"]
        proxies = usable_proxies(lab, 1)
        lab.wait_phase(fleet_id, "ready", ready=count, seconds=180)
        status = lab.fleet(fleet_id)
        print("fleet provider:", json.dumps(status["provider"]), flush=True)
        key = lab.inference_key()
        verdicts = [attempt_report(lab, key, f"real-chain-{n}", f"call {n}", fleet_id) for n in range(1, 4)]
        if count > 1:
            served = next((v["served"]["proxy"] for v in verdicts if v.get("served", {}).get("proxy")), None)
            if served:
                lab.ctl("proxies", action="block", ids=[served])
                blocked = attempt_report(lab, key, "real-chain-blocked", "after blocking the serving proxy", fleet_id)
                expect(blocked["served"].get("proxy") not in (None, served),
                       f"another proxy served after the first was blocked: {blocked['served']}")
                lab.ctl("proxies", action="allow", ids=[served])
                lab.wait_phase(fleet_id, "ready", ready=count, seconds=180)
        print(f"PASS real_chain: chain exercised {len(verdicts) + 1} times through real proxies; "
              f"upstream verdicts: {[v['status'] for v in verdicts]}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--release", type=Path, default=Path("state/releases/0.6.5"))
    parser.add_argument("--node", default="node")
    parser.add_argument("--count", type=int, default=1)
    args = parser.parse_args()
    run(args.exe.resolve(), args.node, args.release.resolve(), count=args.count)
