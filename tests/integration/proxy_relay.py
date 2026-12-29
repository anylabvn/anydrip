"""Isolated real relay tests: no public networking, credentials, or user state."""
import base64
import concurrent.futures
import contextlib
import http.client
from http.server import BaseHTTPRequestHandler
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
from provider_fixtures import QuietServer, TrafficHandler, endpoint, url
from harness import HOST, gateway

KEY = "loopback-" + os.urandom(12).hex()
CHAT = "/v1/chat/completions"
MODEL = "org/model/slash"
POST = (b"POST /v1/chat/completions HTTP/1.1\r\nHost: loopback\r\n"
        b"Content-Length: 2\r\nConnection: close\r\n\r\n{}")
# Short setup bounds, no warm tunnels: each case enables what it measures.
# The bounds are wide enough for a Python fixture proxy under load; timeout cases set their own.
RELAY = {"output.connectMs": 500, "output.setupBudgetMs": 1000, "output.parallelAttempts": 2,
         "output.standbyMin": 0, "output.standbyTotal": 0, "output.proxyPauseMs": 100}
# Keeps inventory and members still while the tunnel itself is under test.
STILL = {"proxy.recheckSec": 0, "proxy.freshSec": 86400, "proxy.failuresToDisable": 100,
         "output.proxyPauseMaxFactor": 1}
# The member keeps its identity; only its proxy may move, and errors never retire it.
HOLD = {"onFailure": "rebind-proxy", "proxyFailures": 100, "replaceAfterFailures": 100, "providerPauseSec": 3600}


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


def verified(app, fleet):
    """Waits for the fleet's verification probes so they do not race the tunnel under test."""
    until(lambda: all(m["state"] == "ready" for m in app.members(fleet)), "members verified", 10)


def posts(server):
    """The test's own chat calls, not the fleet's verification probes."""
    return [e for e in server.seen if e["method"] == "POST" and e["path"].endswith("/chat/completions")
            and b'"content":"ping"' not in e["body"]]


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
            # The fleet's verification probe is a minimal chat request; it is not the test's payload.
            ready, _, _ = select.select([self.request], [], [], 0.5)
            if ready:
                head = self.request.recv(4096, socket.MSG_PEEK)
                if head.startswith(b"GET /v1/models") or (head.startswith(b"POST /v1/chat/completions") and
                                                          b'"content":"ping"' in head):
                    return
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

    def fleet(self, base, mode, count=1, name="loopback", ident=None, recovery=None):
        body = {"name": name, "count": count,
                "upstream": {"baseUrl": base + "/v1", "keyEnv": "ANYDRIP_KEY_LAB", "models": [MODEL]},
                "proxy": {"mode": mode}, "recovery": recovery or HOLD}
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


class OpencodeProbeHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        with self.server.lock:
            self.server.active += 1
            self.server.max_active = max(self.server.max_active, self.server.active)
        time.sleep(0.4)
        with self.server.lock:
            self.server.active -= 1
        body = b'{"id":"chatcmpl_lab","object":"chat.completion","choices":[]}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
        self.close_connection = True


class OpencodeProxyHandler(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(5)
        data = b""
        while b"\r\n\r\n" not in data:
            part = self.request.recv(4096)
            if not part:
                return
            data += part
        head, rest = data.split(b"\r\n\r\n", 1)
        method, target, _ = head.split(b"\r\n", 1)[0].decode("latin1").split(" ", 2)
        if method != "CONNECT":
            self.request.sendall(b"HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
            return
        try:
            remote = socket.create_connection((HOST, self.server.origin_port), timeout=3)
        except OSError:
            self.request.sendall(b"HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n")
            return
        with remote:
            self.request.sendall(b"HTTP/1.1 200 Connection Established\r\n\r\n")
            if rest:
                remote.sendall(rest)
            readers = [self.request, remote]
            while readers:
                ready, _, _ = select.select(readers, [], [], 5)
                if not ready:
                    return
                for source in ready:
                    chunk = source.recv(65536)
                    if not chunk:
                        return
                    (remote if source is self.request else self.request).sendall(chunk)


class OpencodeProxyServer(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True

    def handle_error(self, *args):
        pass


@contextlib.contextmanager
def opencode_proxy():
    origin = QuietServer((HOST, 0), OpencodeProbeHandler)
    origin.lock = threading.Lock()
    origin.active = origin.max_active = 0
    threading.Thread(target=origin.serve_forever, daemon=True).start()
    proxy = OpencodeProxyServer((HOST, 0), OpencodeProxyHandler)
    proxy.origin_port = origin.server_port
    threading.Thread(target=proxy.serve_forever, daemon=True).start()
    try:
        yield "http://" + HOST + ":" + str(proxy.server_address[1]), origin
    finally:
        proxy.shutdown()
        proxy.server_close()
        origin.shutdown()
        origin.server_close()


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
    expect(len(posts(upstream)) == 1, "exactly one POST")
    sock, response = app.connect(authority, credential, origin="https://example.invalid")
    sock.close()
    expect(not admitted(response), "browser-origin CONNECT denied")
    for target in ("http://127.0.0.1:80/", "127.0.0.1:0", "localhost:65536"):
        sock, response = app.connect(target, credential)
        sock.close()
        expect(not admitted(response), "authorized malformed authority rejected")
    def connects():
        return sum(1 for p in proxies.values() for e in p.seen if e["method"] == "CONNECT")

    for target in (authority, "localhost:80", "http://127.0.0.1:80/", "127.0.0.1:0", HOST + ":" + str(app.admin)):
        dialed = connects()
        for authorization in (None, "member-nobody.1.lab:invalid", "slot-999999:invalid",
                              credential.rsplit(":", 1)[0] + ":wrong"):
            sock, response = app.connect(target, authorization)
            sock.close()
            expect(not admitted(response), "unauthenticated or invalid CONNECT denied")
        expect(connects() == dialed, "unauthorized CONNECT does not dial proxies")
    expect(len(posts(upstream)) == 1, "rejected CONNECT sends nothing")
    # The app refuses to create a member whose upstream is its own bridge or admin port, and the
    # listener never tunnels into itself even when a lease names it.
    status, value = app.command("fleets", action="save", fleet={
        "id": fleet["id"], "upstream": {"baseUrl": "http://" + HOST + ":" + str(app.admin) + "/v1"}})
    expect(status == 400 and value.get("field") == "upstream.baseUrl",
           f"a fleet whose upstream is the app itself is rejected: {value}")
    sock, response = app.connect(HOST + ":" + str(app.admin), credential)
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
    verified(app, fleet)
    member = app.members(fleet)[0]
    bound = member["proxy"]
    proxy = proxies[bound]
    app.settings({"output.connectMs": 1000, "output.setupBudgetMs": 1500})
    proxy.connect_entered = threading.Event()
    proxy.connect_barrier = threading.Event()
    posted = len(posts(upstream))
    with concurrent.futures.ThreadPoolExecutor(1) as worker:
        pending = worker.submit(app.bridge, fleet)
        expect(proxy.connect_entered.wait(1), "race reaches controlled CONNECT barrier")
        app.block(bound)
        proxy.connect_barrier.set()
        expect(pending.result(timeout=3)[0] != 200, "revoked in-progress CONNECT never admits subscriber")
    expect(len(posts(upstream)) == posted, "revoked in-progress setup sends no POST")
    del proxy.connect_barrier
    app.allow(bound)
    app.settings(RELAY)


def warm_pools(app, fleet, upstream, proxies):
    verified(app, fleet)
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
    posted, hits = len(posts(upstream)), app.tunnel()["totals"]["warmHits"]
    expect(app.bridge(fleet)[0] == 200, "consume warm tunnel")
    expect(app.tunnel()["totals"]["warmHits"] > hits, "actual warm hit")
    expect(app.tunnel()["warmHitRate"] is not None and app.tunnel()["warmHitRate"] > 0,
           "warm hit rate is exposed")
    until(lambda: ready() >= 1, "refill")
    expect(len(posts(upstream)) == posted + 1, "warm refill never sends application POST")
    # Close ready idle proxy tunnels, then require a fresh setup. The route stays usable: a tunnel the
    # proxy closed while idle is worth nothing, but the proxy itself is still a candidate.
    for proxy in proxies.values():
        proxy.close_idle = True
    until(lambda: ready() == 0, "closed idle tunnels retired")
    for proxy in proxies.values():
        proxy.close_idle = False
    posted = len(posts(upstream))
    # Immediately: retiring a standby tunnel never pauses its route, so this proxy is still a candidate.
    routes = [r for r in app.tunnel()["routes"] if r["proxy"] == member["proxy"]]
    expect(not any(r["state"] == "cooldown" for r in routes), "closed standby tunnel does not pause its route")
    expect(app.bridge(fleet)[0] == 200, "half-closed warm tunnel retired before application")
    expect(len(posts(upstream)) == posted + 1, "half-close recovery never replays application POST")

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


def warm_refill(exe):
    """A short warm pool fills without waiting out the refill pause between openings."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        app.settings({"output.standbyMode": "fixed", "output.standbyMin": 2, "output.standbyMax": 2,
                      "output.standbyTotal": 4, "output.standbyRefillMs": 5000,
                      "output.standbyTtlMs": 5000, "output.standbyIdleSec": 60})
        fleet = app.fleet(url(upstream), "sticky")
        expect(app.bridge(fleet)[0] == 200, "activate target pool")
        started = time.monotonic()
        until(lambda: app.tunnel()["warm"]["ready"] >= 2, "both warm tunnels ready", 2.5)
        expect(time.monotonic() - started < 2.5, "refill does not wait out the 5 s pause")
        app.settings({"output.standbyMin": 0, "output.standbyTotal": 0})
    print("proxy-relay-warm-refill-loopback", flush=True)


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
    before = len(posts(upstream))
    expect(app.bridge(fleet)[0] != 200 and len(posts(upstream)) == before, "revoked lease fails closed without direct")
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
    expect(snapshot["peakSessions"] >= 1 and "warmHitRate" in snapshot and "raceWinRate" in snapshot
           and "routeTrips" in snapshot["totals"], "capacity and switching diagnostics")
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
            expect(len(posts(upstream)) == 1, "raw half-close checks send no origin POST")
            fleet = tls_warm(app, fleet, proxies)
            fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
            posted = len(posts(upstream))
            expect(app.bridge(fleet)[0] == 200, "managed default wrapper succeeds")
            expect(len(posts(upstream)) == posted + 1, "exactly one application POST")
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


def racing(exe):
    """Real SOCKS CONNECT transport, not a proxy-shaped HTTP forwarder."""
    with lab(exe) as (app, _, upstream), route("socks") as (socks, socks_url), \
            route("socks") as (stalled, stalled_url):
        app.proxies([socks_url, stalled_url])
        app.settings({"output.connectMs": 150, "output.setupBudgetMs": 300})
        fleet = app.fleet(url(upstream), "round-robin")
        verified(app, fleet)
        member = app.members(fleet)[0]
        stalled.kind = "blackhole"
        for _ in range(2):  # one of the two turns prefers the stalled route
            started = time.monotonic()
            expect(app.bridge(fleet)[0] == 200, "stalled route races a healthy SOCKS route")
            expect(time.monotonic() - started < .75, "bounded real setup race")
        expect(len(posts(upstream)) == 2 and socks.accepted >= 2, "race sends one POST per call")

        app.block(socks_url)
        fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
        member = app.members(fleet)[0]
        until(lambda: app.members(fleet)[0]["proxy"] == stalled_url, "bound to the stalled route")
        # The rebind triggers a verification probe; let it finish before counting dials.
        until(lambda: any(e.get("event") == "failed" and e.get("provider") == member["id"]
                          for e in app.ctl("events", filter={"area": "request"})["rows"]),
              "rebind probe settled")
        app.allow(socks_url)
        started = time.monotonic()
        expect(app.bridge(fleet)[0] != 200, "all bad routes fail closed")
        expect(time.monotonic() - started < .75 and len(posts(upstream)) == 2,
               "total budget without application replay")

        # One half-open setup is allowed after the pause, not one per caller.
        time.sleep(.25)
        attempts = app.tunnel()["totals"]["candidates"]["attempts"]
        with concurrent.futures.ThreadPoolExecutor(4) as workers:
            failed = list(workers.map(lambda _: app.bridge(fleet)[0], range(4)))
        expect(all(code != 200 for code in failed), "concurrent half-open callers fail closed")
        expect(app.tunnel()["totals"]["candidates"]["attempts"] - attempts <= 1, "only one global half-open attempt")
        expect(len(posts(upstream)) == 2, "circuit attempts carry no application bytes")

        # A target refusal is not proof that a proxy is dead.
        stalled.kind = "socks"
        time.sleep(.25)
        closed = socket.socket()
        closed.bind((HOST, 0))
        refused_port = closed.getsockname()[1]
        closed.close()
        fleet = app.fleet("http://" + HOST + ":" + str(refused_port), "sticky", ident=fleet["id"])
        expect(app.bridge(fleet)[0] != 200, "origin refusal fails setup")
        fleet = app.fleet(url(upstream), "sticky", ident=fleet["id"])
        expect(app.bridge(fleet)[0] == 200,
               "origin refusal never pauses a healthy proxy for another target")
    print("proxy-relay-race-loopback", flush=True)


def exclusive_release(exe):
    """Exclusive members never share a route, and a released route is usable by another fleet."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        first = app.fleet(url(upstream), "exclusive", count=2, name="first")
        verified(app, first)
        members = app.members(first)
        for member in members:
            expect(app.bridge(first, member=member)[0] == 200, "exclusive member uses its allocated route")
        expect(len(posts(upstream)) == 2, "exclusive members each send one POST")
        expect({m["proxy"] for m in members} == set(proxies), "exclusive members never share a route")
        app.fleet(url(upstream), "direct", count=2, name="first", ident=first["id"])
        second = app.fleet(url(upstream), "exclusive", count=2, name="second")
        verified(app, second)
        expect({m["proxy"] for m in app.members(second)} == set(proxies), "released routes are reallocated")
        for member in app.members(second):
            expect(app.bridge(second, member=member)[0] == 200, "released exclusive route completes a request")
        expect(len(posts(upstream)) == 4, "each reallocated route sends exactly one new POST")
    print("proxy-relay-exclusive-loopback", flush=True)


def control_limits(exe):
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        fleet = app.fleet(url(upstream), "sticky")
        verified(app, fleet)
        credential = app.credential(fleet, app.members(fleet)[0])
        authority = HOST + ":" + str(upstream.server_port)
        app.settings({"output.maxActive": 2})
        held, response = app.connect(authority, credential)
        try:
            expect(admitted(response), "first session established")
            until(lambda: app.tunnel()["active"] == 1, "session counted")
            setups = app.tunnel()["setup"]["count"]
            app.settings({"output.maxActive": 1})
            second, rejected = app.connect(authority, credential)
            second.close()
            expect(not admitted(rejected), "second session rejected at lowered cap")
            expect(app.rejections("local_capacity") >= 1, "capacity rejection is recorded")
            current = app.tunnel()
            expect(current["limit"] == 1 and current["active"] == 1 and current["pending"] == 0
                   and current["setup"]["count"] == setups,
                   "capacity rejection neither invents a setup nor terminates the held session")
            held.sendall(POST)
            expect(b"chatcmpl_lab" in drain(held) and len(posts(upstream)) == 1,
                   "lowering capacity preserves the existing tunnel and exactly one POST")
        finally:
            held.close()
        app.quiet()

    # Each scenario gets fresh route health: no timing sleeps or slow baseline.
    for kind, attempts, delay in (("refused", 1, 0), ("refused", 2, 0),
                                  ("blackhole", 2, 60), ("blackhole", 2, 0)):
        with lab(exe) as (app, _, upstream), route("socks") as first, route("socks") as second:
            servers = [first, second]
            app.proxies([address for _, address in servers])
            app.settings({"output.connectMs": 200, "output.setupBudgetMs": 350,
                          "output.maxAttempts": attempts, "output.backupDelayMs": delay})
            fleet = app.fleet(url(upstream), "round-robin")
            verified(app, fleet)
            member = app.members(fleet)[0]
            before_first = [server.accepted for server, _ in servers]
            expect(app.bridge(fleet)[0] == 200, "baseline turn")
            used = next(i for i, (server, _) in enumerate(servers) if server.accepted > before_first[i])
            # The next turn prefers the other route; break exactly that one.
            primary, healthy = servers[1 - used][0], servers[used][0]
            primary.kind = kind
            accepted = (primary.accepted, healthy.accepted)
            before = app.tunnel()
            posted = len(posts(upstream))
            started = time.monotonic()
            status = app.bridge(fleet)[0]
            elapsed = time.monotonic() - started
            success = attempts == 2
            expect((status == 200) is success, "distinct route attempt cap controls fallback")
            expect(len(posts(upstream)) == posted + int(success)
                   and healthy.accepted - accepted[1] == int(success), "racing admits exactly one POST or none")
            app.quiet()
            if kind == "blackhole":
                until(lambda: app.tunnel()["totals"]["background"]["cancelled"] -
                      before["totals"]["background"]["cancelled"] >= 1, "parked race loser retires as background")
            after = app.tunnel()
            delta = lambda key: after["totals"]["candidates"][key] - before["totals"]["candidates"][key]
            expect(delta("attempts") == attempts, "attempt cap counts distinct candidate dials")
            expect(after["limits"]["maxAttempts"] == attempts and after["limits"]["backupDelayMs"] == delay,
                   "effective route controls are observable")
            expect(elapsed < .9, "loopback setup stays bounded")
            if kind == "blackhole":
                expect(primary.accepted - accepted[0] >= 1 and healthy.accepted - accepted[1] == 1,
                       "blackhole primary races one distinct healthy secondary")
                if delay:
                    expect(elapsed >= .04, "explicit backup delay does not launch the secondary at once")
                expect(after["totals"]["background"]["cancelled"] - before["totals"]["background"]["cancelled"] >= 1 and
                       after["totals"]["foreground"]["cancelled"] == before["totals"]["foreground"]["cancelled"],
                       "a parked race loser is counted as a background dial, not a foreground cancellation")
            expect(after["setup"]["count"] - before["setup"]["count"] == int(success),
                   "setup duration records only admitted sessions")
            expect(delta("ready") == int(success), "ready counter includes successful setups only")
            totals = after["totals"]["candidates"]
            expect(totals["attempts"] == totals["ready"] + totals["failed"] + totals["cancelled"] + totals["pending"],
                   "candidate telemetry partitions actual attempts")
    print("proxy-relay-control-limits-loopback", flush=True)


def warm_refill_pacing(exe):
    """A target above one fills at the refill pace, not the retry interval, when dials are slow."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        for proxy in proxies.values():
            proxy.connect_delay = 0.25
        app.proxies(proxies)
        app.settings({
            "output.connectMs": 500, "output.setupBudgetMs": 1000,
            "output.parallelAttempts": 2, "output.backupDelayMs": 0,
            "output.standbyMode": "adaptive", "output.standbyMin": 1, "output.standbyMax": 3,
            "output.standbyTotal": 4, "output.standbyTtlMs": 5000, "output.standbyIdleSec": 60,
            "output.standbyCheckMs": 500, "output.standbyRefillMs": 100,
            "output.standbyRetryMs": 3000,
        })
        fleet = app.fleet(url(upstream), "sticky")
        expect(app.bridge(fleet)[0] == 200, "activate target pool")
        until(lambda: app.tunnel()["warm"]["ready"] >= 1, "warm pool filled")
        # A burst raises the adaptive target above one. Pending dials hit the parallel cap;
        # the remaining slot must open at the refill pace, not after standbyRetryMs.
        with concurrent.futures.ThreadPoolExecutor(4) as workers:
            codes = list(workers.map(lambda _: app.bridge(fleet)[0], range(4)))
        expect(all(code == 200 for code in codes), "burst served")
        target = until(lambda: (lambda w: w["target"] if w["target"] >= 2 else None)(app.tunnel()["warm"]),
                       "adaptive target above one", 2)
        started = time.monotonic()
        until(lambda: (lambda w: w["ready"] >= w["target"])(app.tunnel()["warm"]),
              "pool reaches its target", 2)
        elapsed = time.monotonic() - started
        expect(elapsed < 1.5, f"refill reaches target {target} in {elapsed:.2f}s, not the retry interval")
        app.settings({"output.standbyMin": 0, "output.standbyTotal": 0})
        for proxy in proxies.values():
            proxy.connect_delay = 0
    print("proxy-relay-warm-refill-loopback", flush=True)


def member_rotation(exe):
    """Healthy members rotate per request, so the pool shares load and every proxy is exercised."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        fleet = app.fleet(url(upstream), "sticky", count=2)
        until(lambda: all(m["proxy"] for m in app.members(fleet)), "both members bound")
        by_client = {m["clientId"]: m["id"] for m in app.members(fleet)}
        served = []
        for _ in range(4):
            expect(app.bridge(fleet)[0] == 200, "rotating member serves")
            with upstream.lock:
                last = [e for e in upstream.seen if e["method"] == "POST"][-1]
            served.append(by_client[last["headers"]["x-anydrip-client-id"]])
        expect(set(served) == {m["id"] for m in app.members(fleet)}, "both members serve")
        expect(all(served[i] != served[i + 1] for i in range(3)), "members alternate per request")
    print("proxy-relay-member-rotation-loopback", flush=True)


def stalled_member_failover(exe):
    """A member that sends headers then stalls fails over after the first-byte timeout."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        app.settings({"router.firstByteTimeoutSec": 1, "router.providerCallTimeoutSec": 10})
        fleet = app.fleet(url(upstream), "round-robin", count=2)
        verified(app, fleet)
        members = app.members(fleet)
        upstream.identity_stall.add(members[0]["clientId"])
        started = time.monotonic()
        codes = [app.bridge(fleet)[0] for _ in range(2)]
        elapsed = time.monotonic() - started
        expect(codes == [200, 200], f"both calls succeed: {codes}")
        expect(elapsed >= .9, f"the stalled member hit the first-byte timeout: {elapsed:.2f}s")
        traffic = next(f for f in app.ctl("fleets")["fleets"] if f["id"] == fleet["id"])["traffic"]
        expect(traffic["failovers"] >= 1, f"the stalled member failed over: {traffic}")
    print("proxy-relay-stalled-member-failover-loopback", flush=True)


def warm_dial_failure(exe):
    """A standby dial that times out is not a request failure: it must not pause the route."""
    with lab(exe) as (app, _, upstream), http_proxies(1) as proxies:
        app.proxies(proxies)
        app.settings({"output.connectMs": 150, "output.setupBudgetMs": 300,
                      "output.standbyMode": "fixed", "output.standbyMin": 1, "output.standbyTotal": 2,
                      "output.proxyPauseMs": 5000})
        fleet = app.fleet(url(upstream), "sticky")
        verified(app, fleet)
        proxy = next(iter(proxies.values()))
        until(lambda: app.tunnel()["warm"]["ready"] >= 1, "standby tunnel ready")
        proxy.connect_delay = 0.4
        expect(app.bridge(fleet)[0] == 200, "warm tunnel serves without a new dial")
        until(lambda: app.tunnel()["totals"]["background"]["failed"] >= 1, "standby dial times out")
        proxy.connect_delay = 0
        expect(app.bridge(fleet)[0] == 200, "a failed standby dial never pauses the route")
    print("proxy-relay-warm-dial-failure-loopback", flush=True)


def fleet_level_connect(exe):
    """A fleet-level CONNECT (9Router proxy pool) opens one tunnel through one member's proxy,
    even when every member is equally healthy and the pool rotates between resolves."""
    for mode in ("exclusive", "round-robin"):
        with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
            app.proxies(proxies)
            fleet = app.fleet(url(upstream), mode, count=2)
            verified(app, fleet)
            credential = app.stored("fleet:" + fleet["id"])["credential"]
            authority = HOST + ":" + str(upstream.server_port)
            before = app.tunnel()["totals"]["accepted"]
            started = time.monotonic()
            sock, response = app.connect(authority, "fleet-" + fleet["id"] + ":" + credential)
            elapsed = time.monotonic() - started
            try:
                expect(admitted(response), f"{mode}: fleet-level CONNECT admitted: {response[:80]}")
                expect(elapsed < 0.8,
                       f"{mode}: fleet-level CONNECT establishes without restarting selection: {elapsed:.2f}s")
                sock.sendall(POST)
                data = drain(sock)
                expect(b" 200 " in data.split(b"\r\n", 1)[0],
                       f"{mode}: upstream answered through the tunnel: {data[:80]}")
            finally:
                sock.close()
            tunnel = app.tunnel()
            expect(tunnel["totals"]["accepted"] - before == 1,
                   f"{mode}: one tunnel per CONNECT: {tunnel['totals']}")
            expect(tunnel["totals"]["candidates"]["failed"] == 0,
                   f"{mode}: no failed candidate dials: {tunnel['totals']}")
            expect(tunnel["totals"]["sessionFailures"] == 0,
                   f"{mode}: no session failures: {tunnel['totals']}")
    print("proxy-relay-fleet-level-connect-loopback", flush=True)


def fleet_level_failover(exe):
    """A fleet-level CONNECT whose preferred member's proxy is dead fails over to the peer."""
    with lab(exe) as (app, _, upstream), http_proxies(2) as proxies:
        app.proxies(proxies)
        app.settings({"output.parallelAttempts": 1})
        fleet = app.fleet(url(upstream), "exclusive", count=2)
        verified(app, fleet)
        members = app.members(fleet)
        dead = proxies[members[0]["proxy"]]
        dead.shutdown()
        dead.server_close()
        credential = app.stored("fleet:" + fleet["id"])["credential"]
        authority = HOST + ":" + str(upstream.server_port)
        sock, response = app.connect(authority, "fleet-" + fleet["id"] + ":" + credential)
        try:
            expect(admitted(response), f"fleet-level CONNECT fails over to the healthy member: {response[:80]}")
            sock.sendall(POST)
            data = drain(sock)
            expect(b" 200 " in data.split(b"\r\n", 1)[0],
                   f"upstream answered through the healthy member: {data[:80]}")
        finally:
            sock.close()
        events = app.ctl("events", filter={"area": "tunnel"})["rows"]
        failed = [e for e in events if e["event"] == "route_failed" and e["proxy"] == members[0]["proxy"]]
        expect(any(not e["warm"] for e in failed),
               f"the dead proxy failed a foreground dial: {failed[:2]}")
        opened = [e for e in events if e["event"] == "tunnel_open" and e["proxy"] == members[1]["proxy"]]
        expect(opened, "the healthy member's proxy opened the tunnel")
    print("proxy-relay-fleet-level-failover-loopback", flush=True)


def standby_dial_failure_keeps_proxy(exe):
    """Standby dial timeouts must not count against the proxy's live health: with a low
    proxyFailures threshold the proxy stays usable and the member is not replaced."""
    with lab(exe) as (app, _, upstream), http_proxies(1) as proxies:
        app.proxies(proxies)
        app.settings({"output.connectMs": 150, "output.setupBudgetMs": 300,
                      "output.standbyMode": "fixed", "output.standbyMin": 2, "output.standbyTotal": 2,
                      "output.proxyPauseMs": 5000})
        fleet = app.fleet(url(upstream), "sticky", recovery={
            "onFailure": "replace", "proxyFailures": 2, "proxyPauseSec": 60,
            "replaceAfterFailures": 100, "providerPauseSec": 3600, "maxReplacementsPerHour": 6})
        verified(app, fleet)
        proxy = next(iter(proxies.values()))
        proxy_url = url(proxy)
        proxy.connect_delay = 0.4
        # Consume any warm tunnels that were already ready; the refill dials now time out.
        for _ in range(4):
            if app.tunnel()["warm"]["ready"] == 0:
                break
            expect(app.bridge(fleet)[0] == 200, "warm tunnel serves without a new dial")
        before = app.tunnel()["totals"]["background"]["failed"]
        until(lambda: app.tunnel()["totals"]["background"]["failed"] >= before + 2,
              "two standby dials time out")
        proxy.connect_delay = 0
        time.sleep(0.3)
        rows = app.ctl("proxies", action="list", filter={"text": "127.0.0.1"})["rows"]
        row = next(r for r in rows if r["url"] == proxy_url)
        expect(row["state"] == "usable", f"standby dial timeouts never cool the proxy: {row}")
        current = next(f for f in app.ctl("fleets")["fleets"] if f["id"] == fleet["id"])
        expect(not current["replacements"],
               f"standby dial timeouts never replace the member: {current['replacements']}")
        expect([m["state"] for m in current["members"]] == ["ready"],
               f"the member stays ready: {current['members']}")
        events = app.ctl("events", filter={"area": "tunnel"})["rows"]
        warm_failed = [e for e in events if e["event"] == "route_failed" and e["warm"]]
        expect(len(warm_failed) >= 2, f"the standby dial timeouts are warm route failures: {warm_failed[:2]}")
        expect(app.bridge(fleet)[0] == 200, "the proxy still serves real traffic")
    print("proxy-relay-standby-dial-failure-keeps-proxy-loopback", flush=True)


def exclusive_fleet_scope_sharing(exe):
    """Fleet-level CONNECT and member-scoped bridge/CONNECT of one exclusive fleet share its proxy."""
    with lab(exe) as (app, _, upstream), http_proxies(1) as proxies:
        app.proxies(proxies)
        fleet = app.fleet(url(upstream), "exclusive", count=1)
        verified(app, fleet)
        member = app.members(fleet)[0]
        credential = app.stored("fleet:" + fleet["id"])["credential"]
        authority = HOST + ":" + str(upstream.server_port)
        first, response = app.connect(authority, "fleet-" + fleet["id"] + ":" + credential)
        try:
            expect(admitted(response), f"fleet-level CONNECT admitted: {response[:80]}")
            first.sendall(POST)
            expect(b" 200 " in drain(first).split(b"\r\n", 1)[0], "fleet tunnel serves POST")
            second, response = app.connect(authority, "fleet-" + fleet["id"] + ":" + credential)
            try:
                expect(admitted(response), f"second fleet-level CONNECT admitted: {response[:80]}")
                second.sendall(POST)
                expect(b" 200 " in drain(second).split(b"\r\n", 1)[0], "second fleet tunnel serves POST")
                status, body = app.bridge(fleet, member=member)
                expect(status == 200, f"member bridge while fleet tunnels open: {status} {body[:120]}")
                member_sock, member_response = app.connect(authority, app.credential(fleet, member))
                try:
                    expect(admitted(member_response),
                           f"member CONNECT while fleet tunnels open: {member_response[:80]}")
                    member_sock.sendall(POST)
                    expect(b" 200 " in drain(member_sock).split(b"\r\n", 1)[0], "member tunnel serves POST")
                finally:
                    member_sock.close()
            finally:
                second.close()
        finally:
            first.close()
        app.quiet()
        status, body = app.bridge(fleet, member=member)
        expect(status == 200, f"member bridge after fleet tunnels closed: {status} {body[:120]}")
        expect(len(posts(upstream)) == 5, f"each request sent exactly one POST: {len(posts(upstream))}")
    print("proxy-relay-exclusive-scope-loopback", flush=True)


def transparent_relay(exe):
    """The bridge and tunnel forward the exact request body and protocol headers."""
    with lab(exe) as (app, _, upstream), http_proxies(1) as proxies:
        app.proxies(proxies)
        fleet = app.fleet(url(upstream), "sticky")
        verified(app, fleet)
        body = b'{"model":"org/model/slash","messages":[{"role":"user","content":"exact"}],"temperature":0.25}'
        status, reply = app.bridge(fleet, body=body,
                                   headers={"X-Request-Id": "exact-request", "Accept-Language": "vi-VN"})
        expect(status == 200, f"bridge transparent status: {status} {reply[:120]}")
        expected = (b'{"id":"chatcmpl_lab","object":"chat.completion","model":"org/model/slash",'
                    b'"choices":[{"index":0,"message":{"role":"assistant","content":"ok"},'
                    b'"finish_reason":"stop"}],"usage":{"prompt_tokens":1,"completion_tokens":1,'
                    b'"total_tokens":2}}')
        expect(reply == expected, f"bridge returns upstream body verbatim: {reply[:160]}")
        seen = posts(upstream)[-1]
        expect(seen["body"] == body, f"bridge preserves request body: {seen['body']!r}")
        expect(seen["headers"].get("x-request-id") == "exact-request",
               f"bridge preserves protocol header: {seen['headers']}")
        expect(seen["headers"].get("accept-language") == "vi-VN",
               f"bridge preserves accept-language: {seen['headers']}")
        credential = app.stored("fleet:" + fleet["id"])["credential"]
        authority = HOST + ":" + str(upstream.server_port)
        raw_body = b'{"model":"org/model/slash","messages":[{"role":"user","content":"exact-connect"}]}'
        request = (b"POST /v1/chat/completions HTTP/1.1\r\nHost: loopback\r\nX-Custom: keep-connect\r\n"
                   b"Content-Type: application/json\r\nContent-Length: " + str(len(raw_body)).encode() +
                   b"\r\nConnection: close\r\n\r\n" + raw_body)
        sock, response = app.connect(authority, "fleet-" + fleet["id"] + ":" + credential)
        try:
            expect(admitted(response), f"fleet-level CONNECT admitted: {response[:80]}")
            sock.sendall(request)
            data = drain(sock)
            expect(b" 200 " in data.split(b"\r\n", 1)[0], f"tunnel serves POST: {data[:80]}")
        finally:
            sock.close()
        seen = posts(upstream)[-1]
        expect(seen["body"] == raw_body, f"tunnel preserves request body: {seen['body']!r}")
        expect(seen["headers"].get("x-custom") == "keep-connect",
               f"tunnel preserves custom header: {seen['headers']}")
        app.quiet()
    print("proxy-relay-transparent-loopback", flush=True)


def slow_probe_not_duplicated(exe):
    """A slow verification probe must not be duplicated every providerPauseSec."""
    with lab(exe) as (app, _, upstream), http_proxies(1) as proxies:
        app.proxies(proxies)
        fleet = app.fleet(url(upstream), "sticky", recovery={
            "onFailure": "rebind-proxy", "proxyFailures": 100, "replaceAfterFailures": 100,
            "providerPauseSec": 1, "rateLimitWaitSec": 60})
        verified(app, fleet)
        member = app.members(fleet)[0]
        upstream.seen.clear()
        upstream.identity_stall.add(member["clientId"])
        body = {
            "id": fleet["id"], "name": "loopback", "count": 1,
            "upstream": {"baseUrl": url(upstream) + "/v1", "keyEnv": "ANYDRIP_KEY_LAB",
                         "models": [MODEL]},
            "proxy": {"mode": "sticky"},
            "identity": {"userAgent": "TestAgent/2.0"},
            "recovery": {"onFailure": "rebind-proxy", "proxyFailures": 100, "replaceAfterFailures": 100,
                         "providerPauseSec": 1, "rateLimitWaitSec": 60},
        }
        app.ctl("fleets", action="save", fleet=body)
        time.sleep(2.6)
        pings = [e for e in upstream.seen if e["method"] == "POST" and b'"content":"ping"' in e["body"]]
        expect(len(pings) == 1, f"slow probe not duplicated: {len(pings)}")
        upstream.release.set()
        time.sleep(0.5)
        app.quiet()
    print("proxy-relay-slow-probe-loopback", flush=True)


def probe_pool_concurrency(exe):
    """Several unverified members probe concurrently instead of serializing on two workers."""
    with lab(exe) as (app, _, upstream), opencode_proxy() as (proxy_url, origin):
        app.proxies([proxy_url])
        fleet = app.ctl("fleets", action="save", fleet={
            "name": "opencode", "count": 4,
            "upstream": {"baseUrl": "http://opencode.ai:" + str(origin.server_port) + "/zen/v1",
                         "keyEnv": "", "models": [MODEL]},
            "proxy": {"mode": "sticky"},
            "recovery": HOLD,
        })["fleet"]
        until(lambda: origin.max_active >= 3, "probe pool runs several probes concurrently", 8)
        expect(origin.max_active >= 3, f"probe pool concurrency: {origin.max_active}")
        until(lambda: all(m["state"] == "ready" for m in app.members(fleet)), "members verified", 10)
        app.quiet()
    print("proxy-relay-probe-pool-loopback", flush=True)


def run(exe):
    exe = str(Path(exe).resolve())
    managed(exe)
    racing(exe)
    exclusive_release(exe)
    control_limits(exe)
    warm_refill_pacing(exe)
    member_rotation(exe)
    stalled_member_failover(exe)
    warm_dial_failure(exe)
    fleet_level_connect(exe)
    fleet_level_failover(exe)
    standby_dial_failure_keeps_proxy(exe)
    warm_refill(exe)
    exclusive_fleet_scope_sharing(exe)
    transparent_relay(exe)
    slow_probe_not_duplicated(exe)
    probe_pool_concurrency(exe)


if __name__ == "__main__":
    run(sys.argv[1])
