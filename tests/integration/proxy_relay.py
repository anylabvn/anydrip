"""Isolated real relay tests: no public networking, credentials, or user state."""
import base64
import concurrent.futures
import contextlib
import http.client
import json
import os
from pathlib import Path
import select
import shutil
import socket
import socketserver
import sqlite3
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lab"))
from provider_fixtures import TrafficHandler, endpoint, url
from harness import HOST, gateway, last_event_id, wait_event

KEY = "loopback-" + os.urandom(12).hex()
CHAT = "/v1/chat/completions"
MODEL = "org/model/slash"
POST = (b"POST /v1/chat/completions HTTP/1.1\r\nHost: loopback\r\n"
        b"Content-Length: 2\r\nConnection: close\r\n\r\n{}")
# Setup bounds with headroom for the Python fixtures under CPU load; no warm tunnels unless a case
# enables them. Timeout cases set their own bounds.
RELAY = {"output.connectMs": 1000, "output.setupBudgetMs": 2000, "output.parallelAttempts": 2,
         "output.standbyMin": 0, "output.standbyTotal": 0, "output.proxyPauseMs": 100}
# Keeps inventory and members still while the tunnel itself is under test.
STILL = {"proxy.recheckSec": 0, "proxy.freshSec": 86400, "proxy.failuresToDisable": 100,
         "output.proxyPauseMaxFactor": 1}
# The member keeps its identity; only its proxy may move, and errors never retire it.
HOLD = {"onFailure": "rebind-proxy", "proxyFailures": 100, "replaceAfterFailures": 100, "providerPauseSec": 1}


def expect(value, case):
    if not value:
        raise AssertionError(case)


def until(predicate, case, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if value := predicate():
            return value
        time.sleep(0.02)
    raise AssertionError("timed out: " + case)


class Route(socketserver.BaseRequestHandler):
    """A proxy (socks, blackhole) or an origin (down-eof, up-eof) whose behaviour can change."""

    def read(self, n):
        result = b""
        while len(result) < n:
            part = self.request.recv(n - len(result))
            if not part:
                raise EOFError()
            result += part
        return result

    def handle(self):
        self.request.settimeout(2)
        kind = self.server.kind
        with self.server.lock:
            self.server.accepted += 1
        if kind == "blackhole":
            self.server.release.wait(2)
            return
        if kind in ("down-eof", "up-eof"):
            if kind == "down-eof":
                if not self.server.admitted.wait(2):
                    return
                self.request.shutdown(socket.SHUT_WR)
            received = bytearray()
            while chunk := self.request.recv(65536):
                received.extend(chunk)
            self.server.received = bytes(received)
            if kind == "up-eof":
                self.request.sendall(b"response-after-client-eof")
                self.request.shutdown(socket.SHUT_WR)
            self.server.completed.set()
            return
        if kind != "socks":
            return  # refused: the handshake ends at once
        version, count = self.read(2)
        if version != 5:
            return
        self.read(count)
        self.request.sendall(b"\x05\x00")
        version, operation, _, address = self.read(4)
        if address == 1:
            host = socket.inet_ntoa(self.read(4))
        elif address == 3:
            host = self.read(self.read(1)[0]).decode()
        else:
            return
        port = struct.unpack("!H", self.read(2))[0]
        expect(host == HOST and operation == 1, "SOCKS loopback CONNECT only")
        success = b"\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x00"
        if port == 1:  # the loopback sentinel used as the proxy check address
            self.request.sendall(success)
            self.request.recv(65536)
            self.request.sendall(b"HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
            return
        try:
            remote = socket.create_connection((host, port), timeout=2)
        except OSError:
            self.request.sendall(b"\x05\x05\x00\x01\x7f\x00\x00\x01\x00\x00")
            return
        with remote:
            self.request.sendall(success)
            while True:
                ready, _, _ = select.select([self.request, remote], [], [], 2)
                if not ready:
                    return
                for source in ready:
                    data = source.recv(65536)
                    if not data:
                        return
                    (remote if source is self.request else self.request).sendall(data)


class Routes(socketserver.ThreadingTCPServer):
    daemon_threads = True

    def handle_error(self, *args):
        pass


@contextlib.contextmanager
def route(kind):
    server = Routes((HOST, 0), Route)
    server.kind, server.accepted = kind, 0
    server.lock, server.release = threading.Lock(), threading.Event()
    server.completed, server.admitted = threading.Event(), threading.Event()
    server.received = b""
    threading.Thread(target=server.serve_forever, daemon=True).start()
    scheme = "socks5" if kind == "socks" else "http"
    try:
        yield server, scheme + "://" + HOST + ":" + str(server.server_address[1])
    finally:
        server.release.set()
        server.shutdown()
        server.server_close()


class App:
    """One running gateway: control API, managed bridge calls and raw CONNECT."""

    def __init__(self, admin, state):
        self.admin, self.state = admin, state

    def request(self, path, body, headers):
        conn = http.client.HTTPConnection(HOST, self.admin, timeout=8)
        try:
            conn.request("POST", path, body, {"Content-Type": "application/json", **headers})
            response = conn.getresponse()
            return response.status, response.read()
        finally:
            conn.close()

    def command(self, op, **kwargs):
        status, body = self.request("/control", json.dumps(dict(op=op, **kwargs)), {"X-AnyDrip": "1"})
        return status, json.loads(body)

    def ctl(self, op, **kwargs):
        status, value = self.command(op, **kwargs)
        expect(status == 200, f"control {op}: {value}")
        return value

    def settings(self, patch):
        self.ctl("settings", values=patch)

    def tunnel(self):
        return self.ctl("monitor")["output"]["tunnel"]

    def rejections(self, code):
        return sum(row["count"] for row in self.tunnel()["rejections"] if row["code"] == code)

    def quiet(self):
        until(lambda: (lambda t: t["active"] == t["pending"] == 0)(self.tunnel()), "sessions finished")

    def proxies(self, urls):
        """Adds proxies the way a user does and waits for the check to admit them."""
        self.ctl("proxies", action="add", text="\n".join(urls))
        until(lambda: self.ctl("proxies", action="list", filter={"state": "usable"})["total"] == len(urls),
              "proxies usable")

    def block(self, proxy):
        self.ctl("proxies", action="block", ids=[proxy])

    def allow(self, proxy):
        self.ctl("proxies", action="allow", ids=[proxy])
        until(lambda: any(r["url"] == proxy for r in
                          self.ctl("proxies", action="list", filter={"state": "usable"})["rows"]),
              "proxy restored")

    def fleet(self, base, mode, count=1, name="loopback", ident=None):
        body = {"name": name, "count": count,
                "upstream": {"baseUrl": base + "/v1", "keyEnv": "ANYDRIP_KEY_LAB", "models": [MODEL]},
                "proxy": {"mode": mode}, "recovery": HOLD}
        if ident:
            body["id"] = ident
        return self.ctl("fleets", action="save", fleet=body)["fleet"]

    def members(self, fleet):
        return next(f for f in self.ctl("fleets")["fleets"] if f["id"] == fleet["id"])["members"]

    def bridge(self, fleet, body=None, headers=None, member=None):
        credential = self.stored("fleet:" + fleet["id"])["credential"]
        probe = {"X-AnyDrip-Probe": member["id"]} if member else {}
        return self.request("/bridge/" + fleet["id"] + CHAT,
                            body or json.dumps({"model": MODEL, "messages": []}),
                            {"Authorization": "Bearer " + credential, **probe, **(headers or {})})

    def stored(self, key):
        with contextlib.closing(sqlite3.connect(str(Path(self.state) / "gateway.sqlite"))) as db:
            return json.loads(db.execute("SELECT v FROM data WHERE k=?", (key,)).fetchone()[0])

    def credential(self, fleet, member):
        """What the bridge presents on CONNECT for this member at the fleet's current revision."""
        revision = self.stored("fleet:" + fleet["id"])["revision"]
        return f"fleet-{fleet['id']}.{revision}.lab.{member['id']}:{self.stored('proxyRelayCredential')['value']}"

    def connect(self, authority, authorization=None, tail=b"", origin=None):
        sock = socket.create_connection((HOST, self.admin), timeout=5)
        sock.settimeout(5)
        headers = "CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\n"
        if authorization:
            headers += "Proxy-Authorization: Basic " + base64.b64encode(authorization.encode()).decode() + "\r\n"
        if origin:
            headers += "Origin: " + origin + "\r\n"
        sock.sendall(headers.encode() + b"\r\n" + tail)
        response = b""
        while b"\r\n\r\n" not in response:
            part = sock.recv(4096)
            if not part:
                break
            response += part
        return sock, response


def admitted(response):
    return b" 200 " in response.split(b"\r\n", 1)[0]


def drain(sock, data=b""):
    while part := sock.recv(65536):
        data += part
    return data


@contextlib.contextmanager
def lab(exe, state=None):
    with contextlib.ExitStack() as stack:
        folder = state or stack.enter_context(tempfile.TemporaryDirectory())
        router = stack.enter_context(endpoint(resources=True))
        upstream = stack.enter_context(endpoint())
        _, admin = stack.enter_context(
            gateway(exe, url(router), folder, env=dict(os.environ, ANYDRIP_KEY_LAB=KEY)))
        app = App(admin, folder)
        app.settings({**STILL, **RELAY})
        yield app, router, upstream


@contextlib.contextmanager
def http_proxies(count):
    with contextlib.ExitStack() as stack:
        servers = [stack.enter_context(endpoint()) for _ in range(count)]
        yield {url(server): server for server in servers}


def certificate(folder):
    """A one-day certificate carrying its own config: some installed openssl builds look for a
    compiled-in config path that does not exist here, and fail before reading any option."""
    openssl = shutil.which("openssl") or shutil.which("openssl", path=r"C:\Program Files\Git\usr\bin")
    expect(openssl, "openssl is required to create the temporary TLS fixture")
    cert, key, config = Path(folder, "localhost.pem"), Path(folder, "localhost.key"), Path(folder, "openssl.cnf")
    config.write_text("[req]\ndistinguished_name = dn\nprompt = no\nx509_extensions = ext\n"
                      "[dn]\nCN = localhost\n"
                      "[ext]\nbasicConstraints = critical,CA:TRUE\n"
                      "subjectAltName = DNS:localhost,IP:127.0.0.1\n", encoding="utf-8")
    subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-config", str(config), "-keyout", str(key), "-out", str(cert)],
                   check=True, capture_output=True,
                   env=dict(os.environ, MSYS_NO_PATHCONV="1", OPENSSL_CONF=str(config)))
    return cert, key


def directional_eof(app, fleet):
    payload = bytes(range(256)) * 4096
    for direction in ("down-eof", "up-eof"):
        with route(direction) as (origin, origin_url):
            fleet = app.fleet(origin_url, "sticky", ident=fleet["id"])
            sock, response = app.connect(HOST + ":" + str(origin.server_address[1]),
                                         app.credential(fleet, app.members(fleet)[0]))
            try:
                expect(admitted(response), "half-close raw CONNECT admitted")
                origin.admitted.set()
                if direction == "down-eof":
                    expect(sock.recv(1) == b"", "origin send EOF reaches client without ending upload")
                sock.sendall(payload)
                sock.shutdown(socket.SHUT_WR)
                if direction == "up-eof":
                    returned = drain(sock, response.split(b"\r\n\r\n", 1)[1])
                    expect(returned == b"response-after-client-eof", "client send EOF preserves origin response")
                expect(origin.completed.wait(2), "half-close origin completes within bounded time")
                expect(origin.received == payload, "half-close preserves exact buffered upload bytes")
            finally:
                sock.close()


def admission_checks(app, fleet, upstream, proxies):
    member = app.members(fleet)[0]
    authority = HOST + ":" + str(upstream.server_port)
    credential = app.credential(fleet, member)
    sock, response = app.connect(authority, credential, POST)
    try:
        expect(admitted(response), "CONNECT accepts buffered application tail")
        expect(b"chatcmpl_lab" in drain(sock, response), "tunnel carries the origin response")
    finally:
        sock.close()
    expect(len(upstream.seen) == 1, "exactly one POST")
    sock, response = app.connect(authority, credential, origin="https://example.invalid")
    sock.close()
    expect(not admitted(response), "browser-origin CONNECT denied")
    for target in ("http://127.0.0.1:80/", "127.0.0.1:0", "localhost:65536"):
        sock, response = app.connect(target, credential)
        sock.close()
        expect(not admitted(response), "authorized malformed authority rejected")
    for target in (authority, "localhost:80", "http://127.0.0.1:80/", "127.0.0.1:0", HOST + ":" + str(app.admin)):
        dialed = sum(len(p.seen) for p in proxies.values())
        for authorization in (None, "member-nobody.1.lab:invalid", "slot-999999:invalid",
                              credential.rsplit(":", 1)[0] + ":wrong"):
            sock, response = app.connect(target, authorization)
            sock.close()
            expect(not admitted(response), "unauthenticated or invalid CONNECT denied")
        expect(sum(len(p.seen) for p in proxies.values()) == dialed, "unauthorized CONNECT does not dial proxies")
    expect(len(upstream.seen) == 1, "rejected CONNECT sends nothing")
    # The listener never tunnels into itself, even with a matching lease.
    fleet = app.fleet("http://" + HOST + ":" + str(app.admin), "sticky", ident=fleet["id"])
    sock, response = app.connect(HOST + ":" + str(app.admin), app.credential(fleet, member))
    sock.close()
    expect(not admitted(response), "self-loop authority rejected")
    return app.fleet(url(upstream), "sticky", ident=fleet["id"])


def tls_warm(app, fleet, proxies):
    """TLS ends only at the origin: warming must never synthesize a model request."""
    with tempfile.TemporaryDirectory() as folder, endpoint() as origin:
        cert, key = certificate(folder)
        server_tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        server_tls.load_cert_chain(cert, key)

        class TLSHandler(TrafficHandler):
            def setup(self):
                self.request.settimeout(2)
                self.request = server_tls.wrap_socket(self.request, server_side=True)
                super().setup()

        origin.RequestHandlerClass = TLSHandler
        for proxy in proxies.values():
            proxy.opaque = True
        fleet = app.fleet(url(origin), "sticky", ident=fleet["id"])
        credential = app.credential(fleet, app.members(fleet)[0])
        target = HOST + ":" + str(origin.server_port)
        app.settings({"output.standbyMin": 1, "output.standbyTotal": 2})
        client_tls = ssl.create_default_context(cafile=str(cert))

        def post(sock, body):
            secured = client_tls.wrap_socket(sock, server_hostname="localhost")
            secured.sendall(b"POST /v1/chat/completions HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n"
                            b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body)
            return secured

        sock, response = app.connect(target, credential)
        expect(admitted(response), "TLS opaque CONNECT admitted")
        with post(sock, b'{"model":"org/model/slash","delay":0.25}') as secured:
            expect(b"chatcmpl_lab" in drain(secured), "TLS slow model survives setup budget")
        until(lambda: app.tunnel()["warm"]["ready"] >= 1, "warm TLS tunnel")
        expect(len(origin.seen) == 1, "TLS warmup sends no application bytes or credentials")
        sock, response = app.connect(target, credential)
        expect(admitted(response), "TLS warm CONNECT admitted")
        with post(sock, b'{"model":"org/model/slash","stream":true}') as secured:
            data = b""
            while b"first" not in data:
                chunk = secured.recv(4096)
                expect(chunk, "TLS stream first event arrives before EOF")
                data += chunk
            time.sleep(.2)
            origin.release.set()
            data = drain(secured, data)
            expect(b"[DONE]" in data and len(origin.seen) == 2, "opaque TLS stream survives without replay")
        app.settings({"output.standbyMin": 0, "output.standbyTotal": 0})
        for proxy in proxies.values():
            proxy.opaque = False
    return fleet


def lease_revocation(app, fleet, upstream, proxies):
    """A lease that stops being valid while its CONNECT is opening never admits the caller."""
    member = app.members(fleet)[0]
    bound = member["proxy"]
    proxy = proxies[bound]
    app.settings({"output.connectMs": 1000, "output.setupBudgetMs": 1500})
    proxy.connect_entered = threading.Event()
    proxy.connect_barrier = threading.Event()
    posted = len(upstream.seen)
    with concurrent.futures.ThreadPoolExecutor(1) as worker:
        pending = worker.submit(app.bridge, fleet)
        expect(proxy.connect_entered.wait(1), "race reaches controlled CONNECT barrier")
        app.block(bound)
        proxy.connect_barrier.set()
        expect(pending.result(timeout=3)[0] != 200, "revoked in-progress CONNECT never admits subscriber")
    expect(len(upstream.seen) == posted, "revoked in-progress setup sends no POST")
    del proxy.connect_barrier
    app.allow(bound)
    app.settings(RELAY)


def warm_pools(app, fleet, upstream, proxies):
    member = app.members(fleet)[0]
    scope = "member-" + member["id"]
    pools = lambda: [p for p in app.tunnel()["warm"]["pools"] if p["scope"] == scope]
    ready = lambda: app.tunnel()["warm"]["ready"]

    app.settings({"output.standbyMode": "fixed", "output.standbyMin": 0, "output.standbyTotal": 0})
    # A dial that started before the change may still land. Spinning is repeated dialing, so wait for the
    # count to stop moving, then require it to keep not moving.
    def dials():
        return app.tunnel()["totals"]["candidates"]["attempts"]

    def quiet(seconds):
        end = time.monotonic() + seconds * 2
        settled, last = None, dials()
        while time.monotonic() < end:
            time.sleep(.05)
            if dials() != last:
                last, settled = dials(), None
                continue
            settled = settled or time.monotonic()
            if time.monotonic() - settled >= .2:
                return True
        return False

    expect(quiet(2), "dials stop with zero warm capacity")
    attempts = dials()
    time.sleep(.3)
    expect(dials() == attempts, "zero warm capacity does not spin or dial")

    app.settings({"output.standbyMin": 1, "output.standbyMax": 2, "output.standbyTotal": 2,
                  "output.standbyTtlMs": 2000, "output.standbyIdleSec": 1})
    expect(app.bridge(fleet)[0] == 200, "activate target pool")
    until(lambda: ready() >= 1, "fixed pool filled")
    expect(all(p["target"] <= 1 and p["ready"] + p["pending"] <= 1 for p in pools()),
           "fixed pool has exact target including pending")
    posted, hits = len(upstream.seen), app.tunnel()["totals"]["warmHits"]
    expect(app.bridge(fleet)[0] == 200, "consume warm tunnel")
    expect(app.tunnel()["totals"]["warmHits"] > hits, "actual warm hit")
    until(lambda: ready() >= 1, "refill")
    expect(len(upstream.seen) == posted + 1, "warm refill never sends application POST")
    # Close ready idle proxy tunnels, then require a fresh setup. The route stays usable: a tunnel the
    # proxy closed while idle is worth nothing, but the proxy itself is still a candidate.
    for proxy in proxies.values():
        proxy.close_idle = True
    until(lambda: ready() == 0, "closed idle tunnels retired")
    for proxy in proxies.values():
        proxy.close_idle = False
    posted = len(upstream.seen)
    # Immediately: retiring a standby tunnel never pauses its route, so this proxy is still a candidate.
    routes = [r for r in app.tunnel()["routes"] if r["proxy"] == member["proxy"]]
    expect(not any(r["state"] == "cooldown" for r in routes), "closed standby tunnel does not pause its route")
    expect(app.bridge(fleet)[0] == 200, "half-closed warm tunnel retired before application")
    expect(len(upstream.seen) == posted + 1, "half-close recovery never replays application POST")

    old = {p["generation"] for p in pools()}
    fleet = app.fleet(url(upstream), "sticky", name="new-generation", ident=fleet["id"])
    member = app.members(fleet)[0]
    expect(app.bridge(fleet)[0] == 200, "new generation admitted")
    until(lambda: not any(p["generation"] in old and (p["ready"] or p["pending"]) for p in pools()),
          "old generation drained")
    app.settings({"output.standbyTtlMs": 150})
    time.sleep(.3)
    expect(app.bridge(fleet)[0] == 200, "expired warm tunnels replaced")
    expect(ready() <= 2, "global warm capacity bounded")

    for proxy in proxies.values():
        proxy.connect_delay = .035
    app.settings({"output.standbyMode": "adaptive", "output.standbyTtlMs": 5000})
    with concurrent.futures.ThreadPoolExecutor(3) as workers:
        results = list(workers.map(lambda _: app.bridge(fleet)[0], range(3)))
    expect(all(code == 200 for code in results), "concurrent demand succeeds without replay")
    expect(pools() and all(p["target"] <= 2 for p in app.tunnel()["warm"]["pools"]),
           "adaptive target stays within configured maximum")
    until(lambda: any(p["target"] > 1 for p in pools()), "adaptive target grows with demand", 1)
    until(lambda: ready() == 0, "idle demand releases warm tunnels", 4)
    for proxy in proxies.values():
        proxy.connect_delay = 0
    app.settings(RELAY)

    # A model response and a streaming response may outlive the setup budget.
    started = time.monotonic()
    expect(app.bridge(fleet, b'{"model":"org/model/slash","delay":0.25}')[0] == 200,
           "slow model is not a setup timeout")
    expect(time.monotonic() - started >= .2, "fixture really delayed model")
    upstream.release.set()
    expect(b"[DONE]" in app.bridge(fleet, b'{"model":"org/model/slash","stream":true}')[1],
           "stream drains after setup")
    upstream.release.clear()
    return fleet


def bound_route(app, fleet, upstream, proxies):
    """A sticky member uses only its bound proxy; with none left it fails closed, never direct."""
    member = app.members(fleet)[0]
    other = next(server for address, server in proxies.items() if address != member["proxy"])
    before = len(other.seen)
    expect(app.bridge(fleet)[0] == 200, "bound route succeeds")
    expect(len(other.seen) == before, "bound member never rotates to another proxy")
    app.settings({"output.standbyMin": 1, "output.standbyTotal": 2})
    expect(app.bridge(fleet)[0] == 200, "activate warm lease")
    until(lambda: app.tunnel()["warm"]["ready"] >= 1, "warm lease")
    for address in proxies:
        app.block(address)
    before = len(upstream.seen)
    expect(app.bridge(fleet)[0] != 200 and len(upstream.seen) == before, "revoked lease fails closed without direct")
    until(lambda: not any(p["ready"] or p["pending"] for p in app.tunnel()["warm"]["pools"]
                          if p["scope"] == "member-" + member["id"]), "revoked warm tunnels dropped")
    app.settings({"output.standbyMin": 0, "output.standbyTotal": 0})
    for address in proxies:
        app.allow(address)


def observability(app, fleet):
    member = app.members(fleet)[0]
    expect(app.bridge(fleet, headers={"X-AnyDrip-Trace": "relay-trace"})[0] == 200, "traced call")

    def spans():
        found = app.ctl("trace", id="relay-trace")["spans"]
        names = {(s["hop"], s["name"]) for s in found}
        return found if {("output", "forward"), ("tunnel", "connect"), ("tunnel", "session")} <= names else None

    found = until(spans, "output and tunnel spans")
    expect(all(s["provider"] == member["id"] and s["fleet"] == fleet["id"]
               for s in found if s["hop"] == "tunnel"), "tunnel spans name the member")
    snapshot = app.tunnel()
    expect(snapshot["totals"]["opened"] >= 1 and any(r["picks"] and r["bytesUp"] for r in snapshot["routes"]),
           "per-route statistics")
    expect(app.ctl("events", filter={"area": "tunnel"})["rows"], "tunnel events are stored")
    status, _ = app.command("events", filter={"stage": "proxy"})
    expect(status >= 400, "unknown event filter stays rejected")
    text = json.dumps(app.ctl("monitor")) + json.dumps(app.ctl("events", limit=1000))
    secret = app.stored("proxyRelayCredential")["value"]
    expect(KEY not in text and secret not in text and "Proxy-Authorization" not in text
           and member["machineId"] not in text.split('"fleets"')[0], "relay stats and events redact secrets")


def managed(exe):
    with tempfile.TemporaryDirectory() as state, http_proxies(2) as proxies:
        with lab(exe, state) as (app, _, upstream):
            app.proxies(proxies)
            fleet = app.fleet(url(upstream), "sticky")
            empty = app.tunnel()
            expect(empty["setup"] is None, "unused setup histogram has no invented latency")
            fleet = admission_checks(app, fleet, upstream, proxies)
            directional_eof(app, fleet)
            fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
            expect(len(upstream.seen) == 1, "raw half-close checks send no origin POST")
            fleet = tls_warm(app, fleet, proxies)
            fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
            posted = len(upstream.seen)
            expect(app.bridge(fleet)[0] == 200, "managed default wrapper succeeds")
            expect(len(upstream.seen) == posted + 1, "exactly one application POST")
            lease_revocation(app, fleet, upstream, proxies)
            fleet = warm_pools(app, fleet, upstream, proxies)
            bound_route(app, fleet, upstream, proxies)
            observability(app, fleet)
            member = app.members(fleet)[0]
            credential = app.credential(fleet, member)
        # Same state on a new admin port: identity, binding and relay credential survive.
        with lab(exe, state) as (app, _, upstream):
            restored = app.members(fleet)[0]
            expect((restored["id"], restored["machineId"]) == (member["id"], member["machineId"]),
                   "member identity survives restart")
            expect(app.credential(fleet, restored) == credential, "relay credential survives restart")
            until(lambda: app.members(fleet)[0]["proxy"], "binding after restart")
            expect(app.bridge(fleet)[0] != 500, "bridge answers after restart")
    print("proxy-relay-managed-loopback", flush=True)


def tunnel_event(app, since, name, started_epoch, trace=None, seconds=6):
    """The gateway's own tunnel event for a call that began at `started_epoch`."""
    filters = {"area": "tunnel"}
    if trace:
        filters["trace"] = trace
    return wait_event(
        app.ctl, since,
        lambda rows: next((row for row in rows
                           if row.get("event") == name and row.get("at", 0) >= started_epoch), None),
        name, seconds, **filters)


def racing(exe):
    """Real SOCKS CONNECT transport, not a proxy-shaped HTTP forwarder."""
    budget = 2000
    with lab(exe) as (app, _, upstream), route("socks") as (socks, socks_url), \
            route("socks") as (stalled, stalled_url):
        app.proxies([socks_url, stalled_url])
        app.settings({"output.connectMs": 1000, "output.setupBudgetMs": budget})
        fleet = app.fleet(url(upstream), "round-robin")
        member = app.members(fleet)[0]
        stalled.kind = "blackhole"
        for _ in range(2):  # one of the two turns prefers the stalled route
            cursor, started = last_event_id(app.ctl), int(time.time() * 1000)
            expect(app.bridge(fleet)[0] == 200, "stalled route races a healthy SOCKS route")
            opened = tunnel_event(app, cursor, "tunnel_open", started)
            expect(opened["setupMs"] <= budget + 250, "bounded real setup race")
        expect(len(upstream.seen) == 2 and socks.accepted >= 2, "race sends one POST per call")

        app.block(socks_url)
        fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
        member = app.members(fleet)[0]
        until(lambda: app.members(fleet)[0]["proxy"] == stalled_url, "bound to the stalled route")
        app.allow(socks_url)
        cursor, started = last_event_id(app.ctl), int(time.time() * 1000)
        expect(app.bridge(fleet)[0] != 200, "all bad routes fail closed")
        rejected = tunnel_event(app, cursor, "tunnel_rejected", started)
        expect(rejected["setupMs"] <= budget + 500 and len(upstream.seen) == 2,
               "total budget without application replay")

        # One half-open setup is allowed after the pause, not one per caller. Keep that probe in
        # flight long enough that the other callers can arrive even on a loaded host; the window
        # under test is the half-open dial itself, not a fixed cooldown duration.
        until(lambda: not any(r["state"] == "cooldown" for r in app.tunnel()["routes"]), "route cooldown expired")
        attempts = app.tunnel()["totals"]["candidates"]["attempts"]
        app.settings({"output.connectMs": 4000, "output.setupBudgetMs": 5000})
        with concurrent.futures.ThreadPoolExecutor(4) as workers:
            first = workers.submit(app.bridge, fleet)
            until(lambda: any(r["state"] == "half_open" for r in app.tunnel()["routes"]), "half-open dial in flight")
            rest = [workers.submit(app.bridge, fleet) for _ in range(3)]
            failed = [first.result()[0]] + [future.result()[0] for future in rest]
        expect(all(code != 200 for code in failed), "concurrent half-open callers fail closed")
        expect(app.tunnel()["totals"]["candidates"]["attempts"] - attempts <= 1, "only one global half-open attempt")
        expect(len(upstream.seen) == 2, "circuit attempts carry no application bytes")
        app.settings({"output.connectMs": 1000, "output.setupBudgetMs": budget})

        # A target refusal is not proof that a proxy is dead.
        stalled.kind = "socks"
        until(lambda: not any(r["state"] == "cooldown" for r in app.tunnel()["routes"]), "route cooldown expired")
        closed = socket.socket()
        closed.bind((HOST, 0))
        refused_port = closed.getsockname()[1]
        closed.close()
        fleet = app.fleet("http://" + HOST + ":" + str(refused_port), "sticky", ident=fleet["id"])
        expect(app.bridge(fleet)[0] != 200, "origin refusal fails setup")
        fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
        # A new destination is proven by the member probe; let it finish so the half-open slot is
        # free for the client call this case measures.
        until(lambda: app.members(fleet)[0]["state"] == "ready", "member verified on the new target")
        expect(app.bridge(fleet)[0] == 200,
               "origin refusal never pauses a healthy proxy for another target")
    print("proxy-relay-race-loopback", flush=True)


def exclusive_release(exe):
    """Exclusive members never share a route, and a released route is usable by another fleet."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        first = app.fleet(url(upstream), "exclusive", count=2, name="first")
        members = app.members(first)
        for member in members:
            expect(app.bridge(first, member=member)[0] == 200, "exclusive member uses its allocated route")
        expect(len(upstream.seen) == 2, "exclusive members each send one POST")
        expect({m["proxy"] for m in members} == set(proxies), "exclusive members never share a route")
        app.fleet(url(upstream), "direct", count=2, name="first", ident=first["id"])
        second = app.fleet(url(upstream), "exclusive", count=2, name="second")
        expect({m["proxy"] for m in app.members(second)} == set(proxies), "released routes are reallocated")
        for member in app.members(second):
            expect(app.bridge(second, member=member)[0] == 200, "released exclusive route completes a request")
        expect(len(upstream.seen) == 4, "each reallocated route sends exactly one new POST")
    print("proxy-relay-exclusive-loopback", flush=True)


def control_limits(exe):
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        fleet = app.fleet(url(upstream), "sticky")
        credential = app.credential(fleet, app.members(fleet)[0])
        authority = HOST + ":" + str(upstream.server_port)
        app.settings({"output.maxActive": 2})
        held, response = app.connect(authority, credential)
        try:
            expect(admitted(response), "first session established")
            until(lambda: app.tunnel()["active"] == 1, "session counted")
            app.settings({"output.maxActive": 1})
            second, rejected = app.connect(authority, credential)
            second.close()
            expect(not admitted(rejected), "second session rejected at lowered cap")
            expect(app.rejections("local_capacity") >= 1, "capacity rejection is recorded")
            current = app.tunnel()
            expect(current["limit"] == 1 and current["active"] == 1 and current["pending"] == 0
                   and current["setup"]["count"] == 1,
                   "capacity rejection neither invents a setup nor terminates the held session")
            held.sendall(POST)
            expect(b"chatcmpl_lab" in drain(held)
                   and len([e for e in upstream.seen if e["method"] == "POST"]) == 1,
                   "lowering capacity preserves the existing tunnel and exactly one POST")
        finally:
            held.close()
        app.quiet()

    # Each scenario gets fresh route health: no timing sleeps or slow baseline.
    budget = 2000
    for kind, attempts, delay in (("refused", 1, 0), ("refused", 2, 0),
                                  ("blackhole", 2, 60), ("blackhole", 2, 0)):
        with lab(exe) as (app, _, upstream), route("socks") as first, route("socks") as second:
            servers = [first, second]
            app.proxies([address for _, address in servers])
            # Hold the backup dial back during the baseline so only the preferred route is dialed;
            # the next round-robin turn then prefers exactly the other route.
            app.settings({"output.connectMs": 1000, "output.setupBudgetMs": budget,
                          "output.maxAttempts": attempts, "output.backupDelayMs": 10000})
            fleet = app.fleet(url(upstream), "round-robin")
            member = app.members(fleet)[0]
            # The member probe dials the first round-robin turn; let it finish so the baseline turn
            # and the broken turn below are the next two turns.
            until(lambda: app.members(fleet)[0]["state"] == "ready", "member verified before the baseline")
            tag = f"control-limits-{kind}-{attempts}-{delay}"
            cursor, started = last_event_id(app.ctl), int(time.time() * 1000)
            expect(app.bridge(fleet, headers={"X-AnyDrip-Trace": tag + "-baseline"})[0] == 200, "baseline turn")
            used_url = tunnel_event(app, cursor, "tunnel_open", started, tag + "-baseline")["proxy"]
            used = next(i for i, (_, address) in enumerate(servers) if address == used_url)
            # The next turn prefers the other route; break exactly that one.
            primary, healthy = servers[1 - used][0], servers[used][0]
            healthy_url = servers[used][1]
            primary.kind = kind
            app.settings({"output.backupDelayMs": delay})
            accepted = (primary.accepted, healthy.accepted)
            before = app.tunnel()
            posted = len(upstream.seen)
            cursor, started = last_event_id(app.ctl), int(time.time() * 1000)
            trace = tag + "-call"
            status = app.bridge(fleet, headers={"X-AnyDrip-Trace": trace})[0]
            success = attempts == 2
            expect((status == 200) is success, "distinct route attempt cap controls fallback")
            expect(len(upstream.seen) == posted + int(success), "racing admits exactly one POST or none")
            app.quiet()
            after = app.tunnel()
            delta = lambda key: after["totals"]["candidates"][key] - before["totals"]["candidates"][key]
            expect(delta("attempts") == attempts, "attempt cap counts distinct candidate dials")
            expect(after["limits"]["maxAttempts"] == attempts and after["limits"]["backupDelayMs"] == delay,
                   "effective route controls are observable")
            if success:
                opened = tunnel_event(app, cursor, "tunnel_open", started, trace)
                expect(opened["proxy"] == healthy_url, "fallback completes through the healthy route")
                expect(opened["setupMs"] <= budget + 250, "loopback setup stays bounded")
                if kind == "blackhole" and delay:
                    expect(opened["setupMs"] >= 40, "explicit backup delay does not launch the secondary at once")
            else:
                rejected = tunnel_event(app, cursor, "tunnel_rejected", started, trace)
                expect(rejected["setupMs"] <= budget + 500, "loopback setup stays bounded")
            if kind == "blackhole":
                expect(primary.accepted - accepted[0] >= 1,
                       "blackhole primary is dialed before the healthy secondary")
            expect(after["setup"]["count"] - before["setup"]["count"] == int(success),
                   "setup duration records only admitted sessions")
            expect(delta("ready") == int(success), "ready counter includes successful setups only")
            totals = after["totals"]["candidates"]
            expect(totals["attempts"] == totals["ready"] + totals["failed"] + totals["cancelled"] + totals["pending"],
                   "candidate telemetry partitions actual attempts")
    print("proxy-relay-control-limits-loopback", flush=True)


def run(exe):
    exe = str(Path(exe).resolve())
    managed(exe)
    racing(exe)
    exclusive_release(exe)
    control_limits(exe)


if __name__ == "__main__":
    run(sys.argv[1])
