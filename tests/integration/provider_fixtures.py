"""Loopback stand-ins for 9Router 0.6.5, an upstream and HTTP proxies. No public network."""

import contextlib
import http.client
import json
import secrets
import select
import socket
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from router_fixture import ResourceHandler

HOST = "127.0.0.1"
KEY = secrets.token_urlsafe(24)
STREAM_FIRST = b'data: {"choices":[{"delta":{"content":"first"}}]}\n\n'
STREAM_END = b'data: [DONE]\n\n'


def expect(value, case):
    if not value:
        raise AssertionError(case)


def until(predicate, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if value := predicate():
            return value
        time.sleep(0.02)
    raise AssertionError("readiness timeout")


def request(port, path, body=None, headers=None, method="POST", timeout=8):
    conn = http.client.HTTPConnection(HOST, port, timeout=timeout)
    try:
        conn.request(method, path, body, headers or {})
        res = conn.getresponse()
        return res.status, res.read(), dict(res.getheaders())
    finally:
        conn.close()


class QuietServer(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 128  # the listen queue is sized at construction; keep bursts from being refused

    def handle_error(self, *args):
        pass


class TrafficHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_GET(self):
        self.dispatch()

    def do_POST(self):
        self.dispatch()

    def do_CONNECT(self):
        if barrier := getattr(self.server, "connect_barrier", None):
            self.server.connect_entered.set()
            barrier.wait(2)
        if delay := getattr(self.server, "connect_delay", 0):
            time.sleep(delay)
        host, port = self.path.rsplit(":", 1)
        if host != HOST:
            self.send_error(403)
            return
        with socket.create_connection((host, int(port)), timeout=2) as remote:
            self.send_response(200, "Connection established")
            self.end_headers()
            self.close_connection = True
            pending = bytearray()
            readers = [self.connection, remote]
            while readers:
                if getattr(self.server, "close_idle", False) and not pending:
                    return
                readable, _, _ = select.select(readers, [], [], .05)
                if not readable:
                    if getattr(self.server, "close_idle", False):
                        return
                    continue
                for source in readable:
                    data = source.recv(65536)
                    if not data:
                        readers.remove(source)
                        try:
                            (remote if source is self.connection else self.connection).shutdown(socket.SHUT_WR)
                        except OSError:
                            pass
                        continue
                    if source is self.connection and not getattr(self.server, "opaque", False):
                        pending.extend(data)
                        split = pending.find(b"\r\n\r\n")
                        while split >= 0:
                            lines = bytes(pending[:split]).decode("latin1").split("\r\n")
                            method, path, _ = lines[0].split(" ", 2)
                            headers = dict(line.split(":", 1) for line in lines[1:])
                            headers = {k.lower(): v.strip() for k, v in headers.items()}
                            length = int(headers.get("content-length", 0))
                            if len(pending) >= split + 4 + length:
                                with self.server.lock:
                                    self.server.seen.append({"method": method, "path": "http://" + self.path + path,
                                                             "headers": headers, "body": bytes(pending[split + 4:split + 4 + length])})
                                del pending[:split + 4 + length]
                                split = pending.find(b"\r\n\r\n")
                            else:
                                break
                    (remote if source is self.connection else self.connection).sendall(data)

    def dispatch(self):
        raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        event = {"method": self.command, "path": self.path, "body": raw,
                 "headers": {k.lower(): v for k, v in self.headers.items()}}
        with self.server.lock:
            self.server.seen.append(event)
        if self.path.startswith("http://"):
            target = urllib.parse.urlsplit(self.path)
            # The shared harness uses this loopback-only sentinel as its probe URL.
            # Keep a healthy fixture proxy healthy when recovery schedules a recheck.
            if target.hostname == HOST and target.port == 1 and target.path == "/health":
                return self.respond(b"", status=204)
            upstream = http.client.HTTPConnection(target.hostname, target.port, timeout=5)
            try:
                headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "connection", "proxy-connection")}
                upstream.request(self.command, urllib.parse.urlunsplit(("", "", target.path, target.query, "")), raw, headers)
                response = upstream.getresponse()
                self.send_response(response.status)
                for key, value in response.getheaders():
                    if key.lower() not in ("connection", "transfer-encoding", "server", "date"):
                        self.send_header(key, value)
                self.send_header("Connection", "close")
                self.end_headers()
                while chunk := response.read1(4096):
                    self.wfile.write(chunk)
                    self.wfile.flush()
            finally:
                upstream.close()
                self.close_connection = True
            return
        if self.path == "/health":
            return self.respond(b"", status=204)
        if self.path == "/v1/models":
            return self.respond(json.dumps({"object": "list", "data": [{"id": "org/model/slash", "object": "model", "owned_by": "lab"}]}).encode())
        body = json.loads(raw or b"{}")
        identity = event["headers"].get("x-anydrip-client-id", "")
        if identity in self.server.identity_stall:
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", "64")
            self.end_headers()
            self.wfile.flush()
            self.server.release.wait(5)
            self.close_connection = True
            return
        status = self.server.identity_status.get(identity, body.get("status", 200))
        if body.get("hold"):
            self.server.release.wait(3)
        if body.get("delay"):
            self.server.release.wait(float(body["delay"]))
        if status != 200:
            return self.respond(b'{"error":{"message":"lab classified failure"}}', status,
                                {"Retry-After": str(body.get("retryAfter", 1))} if status == 429 else {})
        if body.get("stream"):
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            try:
                self.wfile.write(STREAM_FIRST)
                self.wfile.flush()
                if body.get("cancel"):
                    for _ in range(200):
                        if self.server.release.wait(0.01):
                            break
                        self.wfile.write(b": " + b"x" * 65536 + b"\n\n")
                        self.wfile.flush()
                else:
                    self.server.release.wait(2)
                self.wfile.write(STREAM_END)
                self.wfile.flush()
            except (BrokenPipeError, ConnectionError, OSError):
                self.server.cancelled.set()
            return
        if body.get("fail"):
            return self.respond(b'{"error":{"message":"lab upstream failure"}}', 503)
        if self.path.endswith("count_tokens"):
            return self.respond(b'{"input_tokens":3}')
        if self.path.endswith("messages"):
            return self.respond(b'{"id":"msg_lab","type":"message","role":"assistant","model":"org/model/slash","content":[{"type":"text","text":"ok"}],"stop_reason":"end_turn","usage":{"input_tokens":1,"output_tokens":1}}')
        self.respond(b'{"id":"chatcmpl_lab","object":"chat.completion","model":"org/model/slash","choices":[{"index":0,"message":{"role":"assistant","content":"ok"},"finish_reason":"stop"}],"usage":{"prompt_tokens":1,"completion_tokens":1,"total_tokens":2}}')

    def respond(self, body, status=200, headers=None):
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        for key, value in (headers or {}).items():
            self.send_header(key, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


@contextlib.contextmanager
def endpoint(resources=False):
    server = QuietServer((HOST, 0), ResourceHandler if resources else TrafficHandler)
    server.lock = threading.Lock()
    server.forward = request
    server.seen, server.writes = [], []
    server.rows = {k: {} for k in ("provider-nodes", "providers", "combos", "proxy-pools")}
    server.serial, server.fault, server.arm_corrupt, server.corrupt = 0, None, None, None
    server.discovery_fail = False
    server.settings = {"comboStrategy": "fallback", "comboStickyRoundRobinLimit": 1,
                       "comboStrategies": {}, "providerStrategies": {"foreign": {"mode": "keep"}}}
    server.identity_status = {}
    server.identity_stall = set()
    server.inference_statuses = []
    server.release, server.cancelled = threading.Event(), threading.Event()
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        yield server
    finally:
        server.release.set()
        server.shutdown()
        server.server_close()


def url(server):
    return f"http://{HOST}:{server.server_port}"
