"""Opt-in Windows packaging test. All provider traffic stays on loopback.

Runs the packaged launcher at dist/AnyDrip/AnyDrip.exe; build it first with
`python scripts/package.py out/release`.
"""

import argparse, secrets, uuid
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
from harness import *


def wait_for(predicate, seconds=50):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            if result := predicate():
                return result
        except (
            OSError,
            ValueError,
            KeyError,
            AssertionError,
            http.client.HTTPException,
        ):
            pass
        time.sleep(0.2)
    raise TimeoutError("runtime readiness")


def run(update=False):
    exe = ROOT / "dist" / "AnyDrip" / "AnyDrip.exe"
    if not exe.is_file():
        sys.exit(
            f"Portable build not found: {exe}\n"
            "This packaging test runs the built AnyDrip.exe launcher. Build it first:\n"
            "  python scripts/package.py out/release\n"
            "Then run: python tests/integration/managed.py"
        )
    with (
        tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder,
        server() as s,
    ):
        root = pathlib.Path(folder)
        cfg = root / "runtime.json"
        pw = secrets.token_urlsafe(18)
        if update:
            slot = {
                "version": "0.6.3",
                "integrity": "sha512-D7J4xd+Z8ZZRmIPSEs8AUyum/EDClaqCkW5tzua2LW4boonuwcCKC2E+jT/5XkmhiKyz+gnno3CFEh/SAyI8JA==",
                "data": str(uuid.uuid4()),
            }
            (root / "active.json").write_text(
                json.dumps({"active": slot, "previous": None})
            )
        p = subprocess.Popen(
            [str(exe), "--headless"],
            env=dict(os.environ, ANYDRIP_HOME=folder, ANYDRIP_KEY_LAB="fake-lab-key"),
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        try:

            def available():
                if p.poll() is not None:
                    raise RuntimeError("Launcher exited")
                return json.loads(cfg.read_text())

            ports = wait_for(available)
            a = ports["adminPort"]
            assert (
                len(set(ports[k] for k in ["adminPort", "gatewayPort", "routerPort"]))
                == 3
            )

            def rt(action, **props):
                out = control(a, "runtime", action=action, **props)
                if out.get("error"):
                    raise RuntimeError(out["error"])
                return out

            info = wait_for(lambda: rt("status"), 90)
            print(
                "running",
                info["version"],
                ports["gatewayPort"],
                ports["routerPort"],
                a,
                flush=True,
            )

            def connect():
                code, data, headers = call(
                    a,
                    body=json.dumps(
                        {"op": "runtime", "action": "connect", "password": pw}
                    ).encode(),
                    path="/control",
                    headers={"X-AnyDrip": "1"},
                )
                assert code == 200 and "Set-Cookie" in headers, (
                    code,
                    list(json.loads(data)),
                )
                return headers["Set-Cookie"].split(";")[0]

            cookie = connect()

            def route(resource, method="GET", body=None, **params):
                out = control(
                    a,
                    "router",
                    resource=resource,
                    method=method,
                    body=body or {},
                    **params,
                )
                assert "error" not in out, (resource, out.get("error"))
                return out

            assert "connections" in route("providers")
            assert not control(a, "sync")["plan"]
            if update:
                updated = rt("update")
                print("updated", updated["version"], flush=True)
                assert updated["version"] != info["version"]
                cookie = connect()
                assert rt("rollback")["version"] == info["version"]
                cookie = connect()
                print("rollback passed", flush=True)
            node = route(
                "provider-nodes",
                "POST",
                dict(
                    name="Loopback",
                    prefix="lab",
                    apiType="chat",
                    baseUrl=f"http://{HOST}:{s.server_port}/v1",
                    type="openai-compatible",
                ),
            )["node"]
            conn = route(
                "providers",
                "POST",
                dict(name="Local", provider=node["id"], keyEnv="ANYDRIP_KEY_LAB"),
            )["connection"]
            assert "fake-lab-key" not in str(conn)
            code, data, _ = call(
                ports["routerPort"],
                body=b'{"name":"loopback"}',
                path="/api/keys",
                headers={"Cookie": cookie},
            )
            assert code in (200, 201), code
            api_key = json.loads(data)["key"]
            body = {
                "model": "lab/test",
                "messages": [{"role": "user", "content": "local-only"}],
                "stream": False,
            }
            code, data, _ = call(
                ports["gatewayPort"],
                body=json.dumps(body).encode(),
                headers={"Authorization": "Bearer " + api_key},
            )
            print("inference", code, len(s.seen), flush=True)
            assert (
                code == 200
                and json.loads(data)["choices"][0]["message"]["content"] == "ok"
                and len(s.seen) == 1
            ), (code, list(json.loads(data)))
            assert s.seen[0][3].get("Authorization") == "Bearer fake-lab-key"
            # Exercise managed proxy create, read, disable and ID-preserving update.
            proxy_url = f"http://{HOST}:{s.server_port}"
            assert control(a, "import", text=proxy_url)["parsed"] == 1
            assert rt("save", body={"probe": f"http://{HOST}:1/health"})["restarting"]
            wait_for(lambda: json.loads(cfg.read_text()).get("probe"))
            for action in ("trust", "approve", "check"):
                assert control(a, "change", action=action, urls=[proxy_url])["ok"]
            wait_for(lambda: control(a, "summary")["slots"])
            assert control(a, "sync", apply=True)["applied"]
            assert not control(a, "sync")["plan"]
            row = route("proxy-pools")["proxyPools"][0]
            control(a, "change", action="disable", urls=[proxy_url])
            assert control(a, "sync", apply=True)["applied"]
            after = route("proxy-pools")["proxyPools"][0]
            assert row["id"] == after["id"] and not after["isActive"]
            print("real pool sync passed", flush=True)
            assert rt("stop")["running"] == False
            assert rt("start")["running"] == True
            assert "connections" in route("providers")
            port = free()
            assert rt("save", body={"routerPort": port})["restarting"]
            wait_for(lambda: json.loads(cfg.read_text())["routerPort"] == port)
            assert (
                wait_for(lambda: control(a, "summary")["router"])
                == f"http://{HOST}:{port}"
            )
            assert route("providers")["connections"][0]["id"] == conn["id"]
            print("port change, stop/start and session passed", flush=True)
            logs = str(control(a, "logs"))
            assert all(
                secret not in logs for secret in (pw, api_key, "fake-lab-key", cookie)
            )
        finally:
            if p.poll() is None:
                p.terminate()
            p.wait(timeout=10)
            time.sleep(0.75)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--update", action="store_true")
    run(parser.parse_args().update)
