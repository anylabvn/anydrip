"""H1 reproduction: a write lock on gateway.sqlite plus one CONNECT with bad credentials.

Run from the repo root with the built anydrip.exe. Temporary state only, loopback only.
"""

import json
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path

EXE = Path("out/work-control/anydrip.exe").resolve()
ROUTER = None


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def wait_port(port, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=1):
                return True
        except OSError:
            time.sleep(0.1)
    return False


def admin_schema(port):
    """POST /control {op:schema}; returns the parsed reply or None."""
    body = json.dumps({"op": "schema"}).encode()
    request = (
        f"POST /control HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nX-AnyDrip: 1\r\n"
        f"Content-Type: application/json\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n"
    ).encode() + body
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=10) as sock:
            sock.sendall(request)
            sock.settimeout(10)
            data = b""
            while chunk := sock.recv(65536):
                data += chunk
    except OSError:
        return None
    head, _, payload = data.partition(b"\r\n\r\n")
    if b" 200 " not in head[:32]:
        print("reply head:", head[:200], "payload:", payload[:200])
    if b" 200 " not in head.split(b"\r\n")[0]:
        return None
    try:
        return json.loads(payload)
    except ValueError:
        return None


def connect_bad_credentials(port):
    """A CONNECT through the relay with credentials the relay refuses."""
    line = (
        "CONNECT example.test:443 HTTP/1.1\r\n"
        f"Host: example.test:443\r\n"
        "Proxy-Authorization: Basic bm9ib2R5Om5vc2VjcmV0\r\n"
        "\r\n"
    )
    with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
        sock.sendall(line.encode())
        sock.settimeout(5)
        try:
            return sock.recv(4096)
        except OSError as exc:
            return repr(exc).encode()


def main():
    state = Path(tempfile.mkdtemp(prefix="anydrip-h1-"))
    gateway, admin = free_port(), free_port()
    process = subprocess.Popen(
        [str(EXE), "--state", str(state), "--port", str(gateway), "--admin", str(admin),
         "--router", "http://127.0.0.1:1", "--ui", "apps/console", "--sources", str(state / "sources")],
        cwd=str(EXE.parents[2]), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    try:
        assert wait_port(gateway), "gateway listener"
        assert wait_port(admin), "admin listener"
        print("answered before the lock:", admin_schema(admin) is not None)
        # A write lock held by another connection: every writer now gets SQLITE_BUSY.
        lock = sqlite3.connect(str(state / "gateway.sqlite"), timeout=0, isolation_level=None)
        lock.execute("BEGIN IMMEDIATE")
        lock.execute("INSERT OR REPLACE INTO data(k, v) VALUES ('h1lock', '1')")
        try:
            for _ in range(5):
                connect_bad_credentials(admin)
                time.sleep(0.02)
            # Each refused write waits out the busy timeout, so the queue drains slowly, not never.
            time.sleep(12)
            alive = process.poll() is None
            print(f"alive after a locked database and five CONNECTs: {alive} (code {process.poll()})")
            # The control plane still answers while the database is locked.
            if alive:
                # send() of the reply needs the database? no: schema is answered from memory.
                answered = admin_schema(admin) is not None
                print(f"admin API answers while locked: {answered}")
        finally:
            lock.execute("ROLLBACK")
            lock.close()
        print("exit code after unlock:", process.poll())
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
        out = process.stdout.read().decode(errors="replace") if process.stdout else ""
        print("--- output ---")
        print(out[-3000:])


if __name__ == "__main__":
    sys.exit(main())
