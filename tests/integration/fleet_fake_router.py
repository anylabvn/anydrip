"""Acceptance 1 and 2 against a loopback 9Router stand-in: one command, one goal, no manual steps.

Five usable proxies come from one trusted loopback source. Every structural claim is read back
from the stand-in's own resource API, never from AnyDrip's status alone.
"""

import argparse
import contextlib
import json
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
import providers as P
from provider_fixtures import HOST, KEY, expect, request, until, url

MODEL = P.MODEL


class ListSource(BaseHTTPRequestHandler):
    """One loopback proxy list. The test sets `body` to the lines it wants listed."""

    def log_message(self, *args):
        pass

    def do_GET(self):
        payload = self.server.body.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


@contextlib.contextmanager
def list_source():
    server = ThreadingHTTPServer((HOST, 0), ListSource)
    server.body = ""
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        yield server
    finally:
        server.shutdown()
        server.server_close()


def one_command(t, source, count=5, trusted=True):
    """The operator's whole input: settings, one trusted source, one fleets/save."""
    source.body = "".join(url(proxy) + "\n" for proxy in t.proxies)
    P.ctl(t.admin, "settings", values=dict(P.FAST, **{
        "proxy.admission": "trusted-sources", "proxy.checkUrl": url(t.upstream) + "/health"}))
    P.ctl(t.admin, "sources", action="save", source={
        "name": "lab", "url": url(source) + "/proxies.txt", "protocol": "http",
        "enabled": True, "trusted": trusted})
    return t.save(P.spec(t.upstream, count))


def five_five_five(t):
    fleet = t.await_phase("ready", 5, seconds=90)
    members = fleet["members"]
    expect(len({m["proxy"] for m in members}) == 5 and
           {m["proxy"] for m in members} <= {url(proxy) for proxy in t.proxies},
           f"five distinct proxies from the trusted source, got {sorted(m['proxy'] for m in members)}")
    expect(len({m["clientId"] for m in members}) == 5 and len({m["machineId"] for m in members}) == 5 and
           len({m["clientId"] for m in members} | {m["machineId"] for m in members}) == 10,
           "five distinct client and machine identities, never colliding")
    expect(len(t.rows("provider-nodes")) == 1 and len(t.rows("providers")) == 1,
           "one provider node and connection for the fleet")
    node, connection = t.rows("provider-nodes")[0], t.rows("providers")[0]
    expect(node["name"] == node["prefix"] == fleet["name"], "the provider is named after the fleet")
    expect(connection["provider"] == node["id"] and connection["isActive"] is True,
           "the fleet connection is active and bound to its node")
    expect(node["baseUrl"].startswith(f"http://{HOST}:{t.admin}/bridge/{fleet['id']}/v1"),
           "the node points at the fleet's own bridge path")
    expect(connection["apiKey"] == t.stored("fleet:" + fleet["id"])["credential"],
           "the connection carries the fleet relay credential")
    expect(not t.combo(), "no combo is created")
    return fleet


def model_listing(t, fleet):
    """The bridge lists the fleet's own models; a probe still proves the path through the member proxy."""
    member = fleet["members"][0]
    connection = t.rows("providers")[0]
    before = len(t.upstream.seen)
    starts = {url(proxy): len(proxy.seen) for proxy in t.proxies}
    status, raw, _ = request(t.router.server_port, f"/api/providers/{connection['id']}/models", method="GET")
    reply = json.loads(raw or b"{}")
    expect(status == 200 and reply.get("models"), f"the stand-in answers its own model listing: {status} {raw[:200]!r}")
    listing = [e for e in t.upstream.seen[before:] if e["method"] == "GET" and e["path"].endswith("/models")]
    expect(not listing, f"the listing is answered by the bridge, not the upstream, got {len(listing)}")
    carried = [url(proxy) for proxy in t.proxies
               if any(e["method"] == "GET" and e["path"].endswith("/models")
                      for e in proxy.seen[starts[url(proxy)]:])]
    expect(not carried, f"the listing needs no proxy, got {carried}")
    credential = t.stored("fleet:" + fleet["id"])["credential"]
    probe_body = json.dumps({"model": MODEL, "max_tokens": 8, "stream": False,
                             "messages": [{"role": "user", "content": "ping"}]}).encode()
    status, raw, _ = request(t.admin, f"/bridge/{fleet['id']}/v1/chat/completions", probe_body,
                             {"Content-Type": "application/json", "Authorization": "Bearer " + credential,
                              "X-AnyDrip-Probe": member["id"]}, method="POST")
    expect(status == 200, f"the probe answers through the bridge: {status} {raw[:200]!r}")
    listing = [e for e in t.upstream.seen[before:] if e["method"] == "POST" and e["path"].endswith("/chat/completions")]
    expect(len(listing) == 1, f"the probe reached the provider exactly once, got {len(listing)}")
    seen = listing[0]["headers"]
    expect(seen.get("x-anydrip-client-id") == member["clientId"] and
           seen.get("x-anydrip-machine-id") == member["machineId"], "the probe carried the member identity")
    expect(seen.get("authorization") == "Bearer " + KEY, "the probe carried the provider key")
    carried = [url(proxy) for proxy in t.proxies
               if any(e["method"] == "POST" and e["path"].endswith("/chat/completions")
                      for e in proxy.seen[starts[url(proxy)]:])]
    expect(carried == [member["proxy"]], f"the probe used only the member's own proxy, got {carried}")
    print("model listing: the bridge answers the fleet's models; the probe proves the path through the member proxy",
          flush=True)


def replaced_in_place(t, fleet):
    """Acceptance 2: kill a bound proxy; the pool fails over, then the member is replaced whole."""
    members = fleet["members"]
    lose = members[1]
    keep = [m for m in members if m["id"] != lose["id"]]
    node_before = t.rows("provider-nodes")[0]
    dead = t.proxy_of(lose)
    dead.shutdown()
    dead.server_close()
    served = {}

    def failed_over():
        code = t.call(fleet)[0]
        if code != 200:
            return None
        posts = [e for e in t.upstream.seen if e["method"] == "POST" and e["path"].endswith("/chat/completions")]
        if not posts:
            return None
        served["clientId"] = posts[-1]["headers"].get("x-anydrip-client-id")
        return served["clientId"] and served["clientId"] != lose["clientId"]

    expect(until(failed_over, 20), "a dead member proxy fails over to another member")

    def successor():
        current = t.fleet()
        found = next((m for m in current["members"] if m["replaces"] == lose["id"]), None)
        return found and current["phase"] == "ready" and found

    next_member = until(successor, 90)
    expect(next_member["clientId"] != lose["clientId"] and next_member["machineId"] != lose["machineId"],
           "the successor has its own identity")
    expect(next_member["proxy"] and next_member["proxy"] != lose["proxy"], "the successor has its own proxy")
    current = t.fleet()
    expect(current["replacements"] and current["replacements"][-1]["oldId"] == lose["id"], "one recorded replacement")
    for member in keep:
        now = next(m for m in current["members"] if m["id"] == member["id"])
        expect((now["clientId"], now["proxy"]) == (member["clientId"], member["proxy"]), "a healthy member is untouched")
    old_row = next((m for m in current["members"] if m["id"] == lose["id"]), None)
    expect(old_row is None or old_row["state"] == "removing", "the old member is gone or on its way out")
    until(lambda: not any(m["id"] == lose["id"] for m in t.fleet()["members"]), 30)
    until(lambda: len(t.rows("providers")) == 1 and len(t.rows("provider-nodes")) == 1, 45)
    node_after = t.rows("provider-nodes")[0]
    expect(node_after["id"] == node_before["id"] and node_after["baseUrl"] == node_before["baseUrl"],
           "the replacement keeps the fleet's one provider untouched")
    expect(t.call(fleet)[0] == 200, "the fleet serves after the replacement")
    print("proxy death: member replaced whole with its own identity and proxy, one provider kept",
          flush=True)


def stalled_not_rotated(t, fleet):
    """A refusal is an upstream answer: the member pauses with a reason, the pool keeps serving,
    and the refused identity is replaced whole with a new identity and proxy."""
    for index, (status, code) in enumerate(((401, "auth"), (429, "rate_limit"))):
        member = t.fleet()["members"][index]
        before = {m["id"]: (m["clientId"], m["proxy"]) for m in t.fleet()["members"]}
        recorded = len(t.fleet()["replacements"])
        expect(t.call(fleet, {"status": status, "retryAfter": 120}, member=member)[0] == status,
               f"upstream {status} passes through unchanged")
        seen = {}

        def stalled():
            seen.clear()
            seen.update(t.fleet())
            row = next((m for m in seen["members"] if m["id"] == member["id"]), None)
            return ((row and row["reasonCode"] == code) or
                    any(r["oldId"] == member["id"] for r in seen["replacements"])) and seen
        until(stalled, 30)
        expect(t.call(fleet)[0] == 200, f"{status} on one member never takes the pool down")
        current = t.fleet()
        for key, (client, proxy) in before.items():
            if key == member["id"]:
                continue
            row = next(m for m in current["members"] if m["id"] == key)
            expect((row["clientId"], row["proxy"]) == (client, proxy),
                   f"{status} leaves every other member untouched")
        replaced = until(lambda: any(r["oldId"] == member["id"] for r in t.fleet()["replacements"]), 60)
        successor = until(lambda: next((m for m in t.fleet()["members"]
                                        if m["replaces"] == member["id"] and not m.get("standby")), None), 60)
        expect(successor["clientId"] != member["clientId"] and successor["proxy"] != member["proxy"],
               f"a {code} refusal is replaced with its own identity and proxy")
        expect(len(t.fleet()["members"]) == 5, "the pool keeps its size across the replacement")
        current = t.fleet()
        expect(len(current["replacements"]) >= recorded, "replacements are only ever appended")
        P.ctl(t.admin, "fleets", action="retry", id=current["id"])
        t.await_phase("ready", 5, seconds=60)
    print("401 and 429 replace the refused identity; the pool keeps serving", flush=True)


def run(exe):
    with list_source() as source, P.lab(exe, 7) as t, t.running():
        one_command(t, source)
        fleet = five_five_five(t)
        model_listing(t, fleet)
        replaced_in_place(t, fleet)
        stalled_not_rotated(t, fleet)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    run(parser.parse_args().exe.resolve())
