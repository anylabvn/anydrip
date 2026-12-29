"""Input relay contract over the real executable; loopback fixtures only."""
import functools
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
from harness import *


def until(fn, label="condition", seconds=6):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if value := fn():
            return value
        time.sleep(0.05)
    raise AssertionError("timed out: " + label)


def configure(ctl, **values):
    """Keys use '_' for the dot of a settings key: input_maxActive -> input.maxActive."""
    patch = {key.replace("_", ".", 1): value for key, value in values.items()}
    reply = ctl("settings", values=patch)
    for key, value in patch.items():
        assert reply["values"][key] == value, (key, reply["values"].get(key))


def refused(port, op, **kwargs):
    code, body, _ = call(
        port,
        body=json.dumps(dict(op=op, **kwargs)).encode(),
        path="/control",
        headers={"X-AnyDrip": "1"},
    )
    return code == 400 and "error" in json.loads(body)


def recovery(ctl, port, s, cases):
    for case in cases:
        if case == "adaptive_fast":
            continue
        if case in ("retry_cut", "retry_broken_tool"):
            configure(ctl, input_streamMode="full")
        res = call(port, case)
        assert res[0] == 200 and res[1] == GOOD and s.hits[case] == 2, (case, res, s.hits)
    print("recovery passed", flush=True)


def adaptive_retry(ctl, port, s):
    """A fast failure retries sooner than the configured delay; a slow one waits it out."""
    configure(ctl, input_streamMode="adaptive", router_retryDelayMs=350, router_retries=1,
              router_retryPerMinute=100, input_deadlineMs=5000)
    before = len([1 for case, *_ in s.seen if case == "adaptive_fast"])
    assert call(port, "adaptive_fast")[0] == 200
    hits = [when for case, when, *_ in s.seen if case == "adaptive_fast"][before:]
    assert len(hits) == 2, hits
    gap = hits[1] - hits[0]
    assert 0.015 <= gap < 0.2, ("fast failure retries before the configured 350 ms", gap)
    configure(ctl, router_retryDelayMs=10)
    print("adaptive retry passed", flush=True)


def passthrough_and_protection(ctl, port, s):
    configure(ctl, input_streamMode="adaptive")
    for case in ("auth", "401", "403"):
        code, _, _ = call(port, case)
        assert code in (401, 403) and s.hits[case] == 1
    h = http.client.HTTPConnection(HOST, port, timeout=5)
    h.request("POST", CHAT, b"{}", {"X-Lab-Case": "stream"})
    before = time.monotonic()
    r = h.getresponse()
    assert r.read(len(DELTA)) == DELTA and time.monotonic() - before < 0.23
    assert r.read() == END
    h.close()
    try:
        call(port, "cut")
        raise AssertionError("cut response marked complete")
    except http.client.IncompleteRead:
        assert s.hits["cut"] == 1
    assert call(port, "tools")[1] == TOOL + END
    payload = bytes(range(256)) * 128
    assert call(port, "echo", payload, "/v1/echo?raw=1")[1] == payload
    assert call(port, path="/api/settings")[0] == 404
    assert call(port, path="/v1/../api/settings")[0] == 404
    assert call(port, "503", headers={"X-AnyDrip-No-Retry": "1"})[0] == 503
    assert s.hits["503"] == 1
    configure(ctl, input_streamMode="passthrough")
    assert call(port, "bad")[1] == b"{"


def queueing(ctl, port, s):
    monitor = lambda: ctl("monitor")
    configure(ctl, input_streamMode="adaptive", input_maxActive=1, input_queueSize=1)
    assert ctl("queue", action="pause")["ok"]
    with concurrent.futures.ThreadPoolExecutor(4) as t:
        future = t.submit(call, port, "queued")
        until(lambda: monitor()["input"]["queued"] == 1, "queued request")
        assert call(port, "busy")[0] == 503
        ctl("queue", action="resume")
        assert future.result()[0] == 200
        view = monitor()["input"]
        assert view["peakQueued"] >= 1 and view["queueWait"] and view["queueWait"]["count"] >= 1, view
        configure(ctl, input_queueSize=20, input_maxActive=4, input_rules={"provider:opencode": {"gapMs": 80}})
        list(t.map(lambda i: call(port, "gap"), range(3)))
        stamps = [when for case, when, *_ in s.seen if case == "gap"]
        assert min(b - a for a, b in zip(stamps, stamps[1:])) > 0.06, stamps
        configure(ctl, input_rules={})
    ctl("queue", action="drain")
    assert call(port, "drain")[0] == 503
    ctl("queue", action="resume")
    ctl("queue", action="pause")
    sock = socket.create_connection((HOST, port))
    sock.sendall(b"GET /v1/models HTTP/1.1\r\nHost: local\r\n\r\n")
    until(lambda: monitor()["input"]["queued"] == 1, "waiting request")
    sock.close()
    until(lambda: monitor()["input"]["queued"] == 0, "disconnect removes queued request")
    ctl("queue", action="resume")
    print("stream and queue passed", flush=True)


def live_reconfiguration(ctl, port, s):
    """A change applies to the next decision and never cuts a response already flowing."""
    h = http.client.HTTPConnection(HOST, port, timeout=5)
    h.request("POST", CHAT, b"{}", {"X-Lab-Case": "stream"})
    response = h.getresponse()
    assert response.read(len(DELTA)) == DELTA
    configure(ctl, input_maxActive=1, input_maxPerSecond=2, router_timeoutMs=60000)
    limits = ctl("monitor")["input"]["limits"]
    assert limits["active"] == 1 and limits["maxPerSecond"] == 2, limits
    assert response.read() == END, "live change must not cut an established stream"
    h.close()
    # Wait for the rate window itself to empty instead of guessing how long a second lasts on this
    # machine, then measure what reached 9Router rather than how long the client took.
    until(lambda: ctl("monitor")["input"]["rate"]["rps"] == 0, "rate window empty")
    before = len([1 for case, *_ in s.seen if case == "normal"])
    for _ in range(3):
        assert call(port)[0] == 200
    starts = [when for case, when, *_ in s.seen if case == "normal"][before:]
    assert len(starts) == 3 and starts[2] - starts[0] > 0.9, ("per-second limit holds the third request", starts)
    assert refused(ctl.port, "settings", values={"input.maxActive": 0})
    assert ctl("monitor")["input"]["limits"]["active"] == 1, "a rejected patch changes nothing"
    configure(ctl, input_maxActive=4, input_maxPerSecond=0, router_timeoutMs=120000)


def traces_and_series(ctl, port, s):
    time.sleep(1.1)
    assert call(port, "traced")[0] == 200
    sent = [headers for case, _, _, headers in s.seen if case == "traced"]
    trace = sent[0].get("X-AnyDrip-Trace")
    assert trace, "trace id is forwarded to 9Router"

    def stored():
        spans = ctl("trace", id=trace)["spans"]
        return spans if {"request", "attempt", "queue"} <= {x["name"] for x in spans} else None

    spans = until(stored, "trace spans")
    attempt = next(x for x in spans if x["hop"] == "router")
    assert attempt["status"] == "ok" and attempt["attempt"] == 1 and attempt["ms"] >= 0
    text = json.dumps(spans)
    assert "oc/lab" not in text and "messages" not in text and "secret-hidden" not in text
    snapshot = ctl("monitor")
    series = snapshot["series"]
    assert series["stepSec"] == 1 and 1 <= len(series["points"]) <= 10
    assert {"t", "inRps", "outRps", "active", "queued", "errors", "p95Ms", "usable",
            "ttfbP95Ms", "deadtimeP95Ms", "failovers", "breakerTrips", "retried",
            "peakActive", "peakQueued"} <= set(series["points"][-1])
    for hop in (snapshot["input"], snapshot["router"], snapshot["output"]["http"]):
        assert "ttfb" in hop and "deadtime" in hop, hop.keys()
    assert "queueWait" in snapshot["input"] and "peakActive" in snapshot["input"] and "peakQueued" in snapshot["input"]
    assert "breakerTrips" in snapshot["router"]["totals"]
    http = snapshot["output"]["http"]
    assert "failovers" in http["totals"] and "switches" in http["totals"] and "failover" in http
    assert "selection" in snapshot["output"]
    until(lambda: any(p["inRps"] > 0 for p in ctl("monitor")["series"]["points"]), "traffic in series")
    print("trace and series passed", flush=True)


def breaker_trips(ctl, port, s):
    configure(ctl, router_retries=1, router_retryDelayMs=10, router_breakerFailures=1,
              router_breakerPauseMs=100, input_deadlineMs=5000)
    body = json.dumps({"model": "breaker-model", "messages": []}).encode()
    assert call(port, "503", body)[0] == 503
    view = ctl("monitor")["router"]
    assert view["totals"]["breakerTrips"] >= 1, view["totals"]
    assert view["deadtime"] and view["deadtime"]["count"] >= 1, view
    assert any(row["scope"] == "model:breaker-model" for row in view["circuits"]), view["circuits"]
    configure(ctl, router_retries=2, router_retryDelayMs=10, router_breakerFailures=40,
              input_deadlineMs=180000)
    print("breaker trips passed", flush=True)


def concurrency(ctl, port, s):
    """Many simultaneous requests are all served when the limits allow them."""
    configure(ctl, input_maxActive=16, input_queueSize=100, input_maxPerSecond=0, input_maxPerMinute=0,
              input_memoryMiB=64, input_responseBufferKiB=1024, router_retries=0)
    before = ctl("monitor")["input"]["totals"]
    with concurrent.futures.ThreadPoolExecutor(40) as pool:
        results = list(pool.map(lambda _: call(port)[0], range(40)))
    assert results == [200] * 40, results
    totals = ctl("monitor")["input"]["totals"]
    assert totals["ok"] - before["ok"] == 40 and totals["rejected"] == before["rejected"], totals
    configure(ctl, input_maxActive=4, input_maxPerSecond=0, input_maxPerMinute=0, input_memoryMiB=512,
              input_responseBufferKiB=8192, router_retries=2)
    print("concurrency passed", flush=True)


def limits_from_upstream(ctl, port, s):
    configure(ctl, input_deadlineMs=600)
    code, _, headers = call(port, "429")
    assert code == 429 and headers.get("Retry-After") == "1" and s.hits["429"] == 1
    code, _, headers = call(port, "blocked")
    assert code == 429 and "Retry-After" in headers and not s.hits["blocked"]
    view = ctl("router", action="providers")
    assert view["connections"] and "secret-hidden" not in str(view)


def combination_circuits(ctl, port, s):
    """A model name without "/" has no provider, and must not block every other such model."""
    configure(ctl, router_retries=0, router_breakerFailures=40, input_deadlineMs=600)
    blocked = json.dumps({"model": "combo-a", "messages": []}).encode()
    assert call(port, "429", blocked)[0] == 429
    circuits = ctl("monitor")["router"]["circuits"]
    assert any(row["scope"] == "model:combo-a" for row in circuits), circuits
    assert not any(row["scope"] == "provider:unknown" for row in circuits), "no shared provider key is used"
    seen = len(s.seen)
    for model in ("combo-b", "combo-c"):
        body = json.dumps({"model": model, "messages": []}).encode()
        assert call(port, "normal", body)[0] == 200, model + " is not blocked by another model's 429"
    assert len(s.seen) == seen + 2, "both models reached 9Router"
    # A model that does carry a provider still shares that provider's circuit.
    assert call(port, "429", json.dumps({"model": "lab/one"}).encode())[0] == 429
    assert any(row["scope"] == "provider:lab" for row in ctl("monitor")["router"]["circuits"])
    configure(ctl, router_retries=2, input_deadlineMs=180000)
    print("combination circuits passed", flush=True)


def priority_and_shedding(ctl, port, s):
    """A full queue gives way to higher priority; an old queue sheds normal-priority newcomers."""
    configure(ctl, input_queueSize=1, input_clientPriority={"low": 1, "high": 5},
              input_shedAfterMs=0, input_preemptOnFull=True)
    ctl("queue", action="pause")
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        low = pool.submit(call, port, "normal", b'{"model":"oc/lab"}', "/v1/chat/completions",
                          {"X-AnyDrip-Harness": "low"})
        until(lambda: ctl("monitor")["input"]["queued"] == 1, "low queued")
        high = pool.submit(call, port, "normal", b'{"model":"oc/lab"}', "/v1/chat/completions",
                           {"X-AnyDrip-Harness": "high"})
        until(lambda: any(r["code"] == "preempted" for r in ctl("monitor")["input"]["rejections"]), "preempted")
        low_code, low_body, _ = low.result()
        assert low_code == 503 and json.loads(low_body)["error"]["message"] == "overload", (low_code, low_body)
        assert ctl("monitor")["input"]["queued"] == 1, "high priority took the slot"
        ctl("queue", action="resume")
        assert high.result()[0] == 200

    configure(ctl, input_queueSize=10, input_shedAfterMs=60, input_clientPriority={"low": 1, "high": 5})
    ctl("queue", action="pause")
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        first = pool.submit(call, port, "normal", b'{"model":"oc/lab"}', "/v1/chat/completions",
                            {"X-AnyDrip-Harness": "normal"})
        until(lambda: ctl("monitor")["input"]["queued"] == 1, "first queued")
        time.sleep(0.1)
        started = time.monotonic()
        code, body, headers = call(port, "normal", b'{"model":"oc/lab"}', "/v1/chat/completions",
                                   {"X-AnyDrip-Harness": "normal"})
        elapsed = time.monotonic() - started
        assert code == 503 and json.loads(body)["error"]["message"] == "overload" and elapsed < 0.5, (code, elapsed)
        assert headers.get("Retry-After") == "1", headers
        high = pool.submit(call, port, "normal", b'{"model":"oc/lab"}', "/v1/chat/completions",
                           {"X-AnyDrip-Harness": "high"})
        until(lambda: ctl("monitor")["input"]["queued"] == 2, "high priority admitted while shedding")
        ctl("queue", action="resume")
        assert first.result()[0] == 200 and high.result()[0] == 200
    limits = ctl("monitor")["input"]["limits"]
    assert limits["preemptOnFull"] is True and limits["shedAfterMs"] == 60, limits
    configure(ctl, input_queueSize=100, input_clientPriority={}, input_shedAfterMs=0, input_preemptOnFull=True)
    print("priority and load shedding passed", flush=True)


def breaker_half_open(ctl, port, s):
    """One half-open probe after the pause, doubled backoff on failure, close on success."""
    configure(ctl, router_breakerFailures=1, router_breakerPauseMs=200, router_breakerMaxPauseMs=800,
              router_retries=0, input_deadlineMs=5000)
    body = json.dumps({"model": "lab/x", "messages": []}).encode()
    assert call(port, "503", body)[0] == 503
    circuits = lambda: [row for row in ctl("monitor")["router"]["circuits"] if row["scope"] == "provider:lab"]
    opened = until(lambda: circuits() or None, "circuit open")
    assert opened[0]["opens"] == 1 and opened[0]["probing"] is False, opened
    time.sleep(0.25)  # first pause expired: half-open
    before = s.hits["503"]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        futures = [pool.submit(call, port, "503", body) for _ in range(4)]
        time.sleep(0.12)
        assert s.hits["503"] - before == 1, ("only one half-open probe reaches 9Router", s.hits["503"] - before)
        codes = [f.result()[0] for f in futures]
    assert codes == [503] * 4 and s.hits["503"] - before == 4, (codes, s.hits["503"] - before)
    reopened = until(lambda: (lambda rows: rows if rows and rows[0]["opens"] >= 2 else None)(circuits()), "reopened")
    assert reopened[0]["blockedMs"] > 0, reopened
    time.sleep(0.85)  # capped pause expired: a successful probe closes the circuit
    assert call(port, "normal", body)[0] == 200
    until(lambda: not circuits(), "circuit closed after a successful probe")
    assert call(port, "normal", body)[0] == 200
    configure(ctl, router_breakerFailures=40, router_breakerPauseMs=15000, router_breakerMaxPauseMs=60000,
              router_retries=2, input_deadlineMs=180000)
    print("breaker half-open and backoff passed", flush=True)


def proxy_pipelining(ctl, port, s):
    """A finished probe frees its slot at once: admission does not wait for the background tick."""
    with contextlib.ExitStack() as stack:
        servers = [stack.enter_context(server()) for _ in range(6)]
        urls = [f"http://{HOST}:{p.server_port}" for p in servers]
        configure(ctl, system_backgroundTickMs=5000, proxy_checkConcurrency=2, proxy_checkBatch=50,
                  proxy_recheckSec=0, proxy_freshSec=86400, proxy_reserve=0, proxy_retryBackoffMs=100,
                  proxy_retryBackoffMaxSec=1)
        started = time.monotonic()
        ctl("proxies", action="add", text="\n".join(urls))
        until(lambda: len(ctl("proxies", action="list", filter={"state": "usable"})["rows"]) == 6,
              "six proxies usable", seconds=3)
        assert time.monotonic() - started < 3, "admission waited for the background tick"
        ctl("proxies", action="remove", ids=urls)
        configure(ctl, system_backgroundTickMs=250, proxy_checkConcurrency=8, proxy_checkBatch=50,
                  proxy_recheckSec=300, proxy_freshSec=600, proxy_retryBackoffMs=5000,
                  proxy_retryBackoffMaxSec=300)
    print("proxy pipelining passed", flush=True)


def proxies(ctl, state, probe_server, second):
    """Inventory, source files and presets as this process exposes them."""
    rows = lambda **query: ctl("proxies", action="list", **query)["rows"]
    pathlib.Path(state, "list.txt").write_text("1.1.1.1:81\n1.1.1.1:81\n127.0.0.1:2\n")
    ctl("sources", action="save", source={"name": "file", "url": "file:list.txt"})
    ctl("sources", action="fetch", name="file")
    until(lambda: ctl("proxies", action="list")["total"] == 1, "file source")
    ctl("proxies", action="remove", ids=["http://1.1.1.1:81"])
    urls = [f"http://{HOST}:{p.server_port}" for p in (probe_server, second)]
    assert ctl("proxies", action="add", text="\n".join(urls))["count"] == 2
    ctl("proxies", action="check", ids=urls)
    usable = lambda count: len(rows(filter={"state": "usable"})) == count
    until(lambda: usable(2), "both proxies usable")
    assert not probe_server.pools and not second.pools, "no proxy is pushed into 9Router"
    configure(ctl, proxy_failuresToDisable=1)
    second.probe_status = 502
    ctl("proxies", action="check", ids=urls[1:])
    until(lambda: len(rows(filter={"state": "quarantine"})) == 1, "quarantine")
    second.probe_status = 204
    configure(ctl, proxy_passesToRestore=1)
    ctl("proxies", action="check", ids=urls[1:])
    until(lambda: usable(2), "recovery from quarantine")
    assert all("Cookie" not in p and "Authorization" not in p for p in probe_server.probes + second.probes)
    configure(ctl, input_maxActive=2)
    ctl("presets", action="save", name="low")
    configure(ctl, input_maxActive=4)
    ctl("presets", action="apply", name="low")
    assert ctl("settings")["values"]["input.maxActive"] == 2
    assert "secret-hidden" not in str(ctl("events"))


def run(exe):
    cases = {
        f"retry_{kind}": {"steps": [kind, "normal"]}
        for kind in ("502", "503", "504", "reset", "disconnect", "bad", "error", "empty", "bad_event",
                     "broken_tool", "cut")
    }
    cases["adaptive_fast"] = {"steps": ["503", "normal"]}
    with tempfile.TemporaryDirectory() as state, server(cases) as s, server() as second:
        upstream = f"http://{HOST}:{s.server_port}"
        with gateway(exe, upstream, state) as (port, a):
            ctl = functools.partial(control, a)
            ctl.port = a
            configure(ctl, router_retryDelayMs=10, router_retryPerMinute=100, input_maxPerSecond=0,
                      input_maxPerMinute=0, router_breakerFailures=40, system_seriesStepSec=1,
                      system_seriesPoints=10)
            recovery(ctl, port, s, cases)
            adaptive_retry(ctl, port, s)
            passthrough_and_protection(ctl, port, s)
            queueing(ctl, port, s)
            live_reconfiguration(ctl, port, s)
            traces_and_series(ctl, port, s)
            concurrency(ctl, port, s)
            limits_from_upstream(ctl, port, s)
            combination_circuits(ctl, port, s)
            breaker_trips(ctl, port, s)
            priority_and_shedding(ctl, port, s)
            breaker_half_open(ctl, port, s)
            proxy_pipelining(ctl, port, s)
            proxies(ctl, state, s, second)
        with gateway(exe, upstream, state) as (_, a):
            assert control(a, "settings")["values"]["input.maxActive"] == 2
            assert control(a, "proxies", action="list")["total"] == 2
            assert [p["name"] for p in control(a, "presets")["presets"]] == ["low"]
            assert control(a, "events", filter={"text": "quarantine"})["rows"]
            print("proxies, presets and restart passed")


if __name__ == "__main__":
    run(sys.argv[1])
