"""Loopback fixtures for the live audit instance: upstream, 3 HTTP proxies, list source, control."""
import json
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, r"C:\Users\Admin\.capy\worktrees\jam_01MAY17P3W8FCE6AM6M1652X84\anydrip\tests\integration")
from provider_fixtures import HOST, TrafficHandler, QuietServer

UPSTREAM_PORT = 21300
PROXY_PORTS = [21301, 21302, 21303]
SOURCE_PORT = 21304
CONTROL_PORT = 21305


def make_server(port, handler):
    server = QuietServer((HOST, port), handler)
    server.lock = threading.Lock()
    server.seen, server.writes = [], []
    server.identity_status = {}
    server.release, server.cancelled = threading.Event(), threading.Event()
    return server


class ListHandler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        body = "".join(f"{HOST}:{p}\n" for p in PROXY_PORTS).encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


class ControlHandler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        parsed = urllib.parse.urlsplit(self.path)
        if parsed.path == "/seen":
            q = urllib.parse.parse_qs(parsed.query)
            marker = q.get("marker", [""])[0].encode()
            out = []
            for name, srv in self.server.servers.items():
                with srv.lock:
                    for e in srv.seen:
                        if marker in (e.get("body") or b""):
                            out.append({"server": name, "method": e["method"], "path": e["path"],
                                        "headers": e["headers"], "body": e["body"].decode("utf-8", "replace")})
            return self.reply({"seen": out})
        if parsed.path == "/state":
            return self.reply({"identity_status": self.server.upstream.identity_status,
                               "counts": {k: len(v.seen) for k, v in self.server.servers.items()}})
        self.reply({"error": "not found"}, 404)

    def do_POST(self):
        raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        body = json.loads(raw or b"{}")
        if self.path == "/identity":
            self.server.upstream.identity_status.update(body)
            return self.reply({"ok": True, "identity_status": self.server.upstream.identity_status})
        if self.path == "/kill":
            port = int(body["port"])
            srv = self.server.servers.get(f"proxy-{port}")
            if not srv:
                return self.reply({"error": "no such proxy"}, 404)
            threading.Thread(target=srv.shutdown, daemon=True).start()
            return self.reply({"ok": True, "killed": port})
        if self.path == "/release":
            self.server.upstream.release.set()
            return self.reply({"ok": True})
        self.reply({"error": "not found"}, 404)

    def reply(self, data, status=200):
        raw = json.dumps(data).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)


def main():
    upstream = make_server(UPSTREAM_PORT, TrafficHandler)
    servers = {"upstream": upstream}
    for port in PROXY_PORTS:
        servers[f"proxy-{port}"] = make_server(port, TrafficHandler)
    source = QuietServer((HOST, SOURCE_PORT), ListHandler)
    control = QuietServer((HOST, CONTROL_PORT), ControlHandler)
    control.servers = servers
    control.upstream = upstream
    for srv in [upstream, *[servers[f"proxy-{p}"] for p in PROXY_PORTS], source, control]:
        threading.Thread(target=srv.serve_forever, daemon=True).start()
    Path(r"C:\Users\Admin\.capy\work\anydrip-305-a\fixtures.ready").write_text("ok")
    print("fixtures ready", flush=True)
    while True:
        time.sleep(3600)


if __name__ == "__main__":
    main()
