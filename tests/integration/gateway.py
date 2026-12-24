import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
from harness import *
import functools


def until(fn):
    for _ in range(120):
        if fn():
            return
        time.sleep(0.05)
    raise AssertionError("condition timed out")


def run(exe):
    cases = {
        f"retry_{kind}": {"steps": [kind, "normal"]}
        for kind in (
            "502",
            "503",
            "504",
            "reset",
            "disconnect",
            "bad",
            "error",
            "empty",
            "bad_event",
            "broken_tool",
            "cut",
        )
    }
    with tempfile.TemporaryDirectory() as state, server(cases) as s, server() as proxy:
        upstream = f"http://{HOST}:{s.server_port}"
        with gateway(exe, upstream, state) as (port, a):
            ctl = functools.partial(control, a)

            def config(**kw):
                r = ctl("settings", body=kw)
                assert r.get("ok"), r

            config(backoffMs=10, retryBudget=100, rps=0, rpm=0, breaker=40)
            for case in cases:
                if case in ("retry_cut", "retry_broken_tool"):
                    config(mode="full")
                res = call(port, case)
                assert res[0] == 200 and res[1] == GOOD and s.hits[case] == 2, (
                    case,
                    res,
                    s.hits,
                )
            print("recovery passed", flush=True)
            config(mode="adaptive")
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
            config(mode="passthrough")
            assert call(port, "bad")[1] == b"{"
            config(mode="adaptive", active=1, queue=1)
            assert ctl("queue", action="pause")["ok"]
            with concurrent.futures.ThreadPoolExecutor(4) as t:
                future = t.submit(call, port, "queued")
                until(lambda: ctl("summary")["gateway"]["queued"] == 1)
                assert call(port, "busy")[0] == 503
                ctl("queue", action="resume")
                assert future.result()[0] == 200
                config(queue=20, active=4, rules={"provider:opencode": {"gapMs": 80}})
                list(t.map(lambda i: call(port, "gap"), range(3)))
                stamps = [when for case, when, *_ in s.seen if case == "gap"]
                assert min(b - a for a, b in zip(stamps, stamps[1:])) > 0.06, stamps
            ctl("queue", action="drain")
            assert call(port, "drain")[0] == 503
            ctl("queue", action="resume")
            ctl("queue", action="pause")
            sock = socket.create_connection((HOST, port))
            sock.sendall(b"GET /v1/models HTTP/1.1\r\nHost: local\r\n\r\n")
            until(lambda: ctl("summary")["gateway"]["queued"] == 1)
            sock.close()
            until(lambda: ctl("summary")["gateway"]["queued"] == 0)
            ctl("queue", action="resume")
            print("stream and queue passed", flush=True)
            config(deadlineMs=600)
            code, _, headers = call(port, "429")
            assert (
                code == 429 and headers.get("Retry-After") == "1" and s.hits["429"] == 1
            )
            code, _, headers = call(port, "blocked")
            assert code == 429 and "Retry-After" in headers and not s.hits["blocked"]
            assert "secret-hidden" not in str(ctl("router", resource="providers"))
            assert "error" in ctl("template", name="bad", body={"apiKey": "bad"})
            pathlib.Path(state, "list.txt").write_text(
                "1.1.1.1:81\n1.1.1.1:81\n127.0.0.1:2\n"
            )
            ctl("source", name="file", body={"url": "file:list.txt"})
            ctl("collect")
            until(lambda: ctl("pool")["total"] == 1)
            # The public sample is never scheduled.
            ctl("change", action="delete", urls=["http://1.1.1.1:81"])
            urls = [f"http://{HOST}:{p.server_port}" for p in (s, proxy)]
            assert ctl("import", text="\n".join(urls))["parsed"] == 2
            ctl("change", action="check", urls=urls)
            until(lambda: ctl("summary")["counts"].get("healthy") == 2)
            assert not ctl("sync")["plan"]
            assert ctl("change", action="approve", urls=urls).get("error")
            for act in ("trust", "approve"):
                assert ctl("change", action=act, urls=urls)["ok"]
            assert len(ctl("sync")["plan"]) == 2 and not s.pools
            s.block_slot = "anydrip/2"
            assert "rollback" in ctl("sync", apply=True) and not s.pools
            s.block_slot = ""
            assert ctl("sync", apply=True)["applied"] and len(s.pools) == 2
            assert not ctl("sync")["plan"]
            config(quarantine=1)
            proxy.probe_status = 502
            ctl("change", action="check", urls=urls[1:])
            until(lambda: ctl("summary")["counts"].get("quarantine") == 1)
            proxy.probe_status = 204
            ctl("change", action="check", urls=urls[1:])
            until(lambda: ctl("summary")["counts"].get("healthy") == 2)
            assert all(
                "Cookie" not in p and "Authorization" not in p for p in proxy.probes
            )
            ctl("preset", name="low", body={"active": 2})
            ctl("apply", name="low")
            assert "secret-hidden" not in str(ctl("logs"))
        with gateway(exe, upstream, state) as (_, a):
            info = control(a, "summary")
            assert info["config"]["active"] == 2 and len(info["slots"]) == 2
            assert control(a, "logs", q="quarantine")
            print("pool, rollback and restart passed")


if __name__ == "__main__":
    import sys

    run(sys.argv[1])
