#!/usr/bin/env python3
import http.server
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

DATA = os.environ.get("ANYDRIP_DATA", "/data")
HUB_PORT = int(os.environ.get("ANYDRIP_HUB_PORT", "23700"))
LOG_DIR = os.path.join(DATA, "logs")
PSIPHON_TEMPLATE = os.environ.get("ANYDRIP_PSIPHON_CONFIG", "/app/docker/psiphon.config")
PSIPHON_BIN = os.environ.get("ANYDRIP_PSIPHON_BIN", "/usr/local/bin/psiphon-tunnel-core")
TOR_BIN = os.environ.get("ANYDRIP_TOR_BIN", "/usr/sbin/tor")
WGCF_BIN = os.environ.get("ANYDRIP_WGCF_BIN", "/usr/local/bin/wgcf")
WIREPROXY_BIN = os.environ.get("ANYDRIP_WIREPROXY_BIN", "/usr/local/bin/wireproxy")

PSIPHON_SLOTS = min(50, max(0, int(os.environ.get("ANYDRIP_PSIPHON_SLOTS", "12"))))
PSIPHON_HTTP_BASE = int(os.environ.get("ANYDRIP_PSIPHON_HTTP_BASE", "65000"))
PSIPHON_SOCKS_BASE = int(os.environ.get("ANYDRIP_PSIPHON_SOCKS_BASE", "65100"))
PSIPHON_ROTATE = int(os.environ.get("ANYDRIP_PSIPHON_ROTATE_SEC", "300"))
REGIONS = [r.strip() for r in os.environ.get(
    "ANYDRIP_PSIPHON_REGIONS",
    "JP,US,DE,FR,CA,AU,SG,IN,GB,NL,IT,ES,SE,CH,AT,PL,IE,BE,DK,NO,FI,CZ,RO,NZ",
).split(",") if r.strip()]

TOR_INSTANCES = min(16, max(0, int(os.environ.get("ANYDRIP_TOR_INSTANCES", "2"))))
TOR_HTTP_BASE = int(os.environ.get("ANYDRIP_TOR_HTTP_BASE", "8118"))
TOR_SOCKS_BASE = int(os.environ.get("ANYDRIP_TOR_SOCKS_BASE", "9050"))
TOR_CONTROL_BASE = int(os.environ.get("ANYDRIP_TOR_CONTROL_BASE", "9051"))
TOR_ROTATE = int(os.environ.get("ANYDRIP_TOR_ROTATE_SEC", "300"))

WARP_ENABLED = os.environ.get("ANYDRIP_WARP_ENABLED", "1").lower() not in ("0", "false", "no", "off")
WARP_HTTP_PORT = int(os.environ.get("ANYDRIP_WARP_HTTP_PORT", "40001"))
WARP_SOCKS_PORT = int(os.environ.get("ANYDRIP_WARP_SOCKS_PORT", "40000"))
WARP_ROTATE = int(os.environ.get("ANYDRIP_WARP_ROTATE_SEC", "600"))

stop_event = threading.Event()
lock = threading.Lock()
state = {"psiphon": {}, "tor": {}, "warp": {}, "updated": 0}
procs = {}


def log(message):
    print(time.strftime("%H:%M:%S") + " " + str(message), flush=True)


def exit_ip(port, timeout=6):
    for url in ("https://api.ipify.org", "https://ifconfig.me/ip"):
        try:
            out = subprocess.run(
                ["curl", "-s", "-m", str(timeout), "-x", "http://127.0.0.1:%d" % port, url],
                capture_output=True, text=True, timeout=timeout + 3,
            ).stdout.strip()
            if out and out.count(".") == 3 and all(p.isdigit() for p in out.split(".")):
                return out
        except Exception:
            pass
    return ""


def wait_exit(port, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline and not stop_event.is_set():
        ip = exit_ip(port)
        if ip:
            return ip
        time.sleep(2)
    return ""


def track(key, proc):
    with lock:
        old = procs.get(key)
        procs[key] = proc
    if old and old.poll() is None:
        stop_proc(old)


def stop_proc(proc, timeout=5):
    if not proc or proc.poll() is not None:
        return
    try:
        proc.terminate()
        proc.wait(timeout=timeout)
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass


def mark(kind, key, active, info=None):
    with lock:
        if active:
            state[kind][str(key)] = info or {}
        else:
            state[kind].pop(str(key), None)
        state["updated"] = int(time.time())


def kill_key(key):
    with lock:
        proc = procs.pop(key, None)
    stop_proc(proc)


def psiphon_loop(slot):
    key = "psiphon-%d" % slot
    http_port = PSIPHON_HTTP_BASE + slot
    socks_port = PSIPHON_SOCKS_BASE + slot
    data_dir = os.path.join(DATA, "psiphon", "slot%d" % slot)
    config_path = os.path.join(DATA, "psiphon", "slot%d.config" % slot)
    log_path = os.path.join(LOG_DIR, "psiphon-slot%d.log" % slot)
    region_index = slot
    try:
        template = json.load(open(PSIPHON_TEMPLATE, encoding="utf-8"))
    except Exception as error:
        log("psiphon template missing: %s" % error)
        return
    while not stop_event.is_set():
        region = REGIONS[region_index % len(REGIONS)] if REGIONS else template.get("EgressRegion", "")
        region_index += 1
        kill_key(key)
        mark("psiphon", slot, False)
        shutil.rmtree(data_dir, ignore_errors=True)
        os.makedirs(data_dir, exist_ok=True)
        config = dict(template)
        config.update({
            "EgressRegion": region,
            "LocalHttpProxyPort": http_port,
            "LocalSocksProxyPort": socks_port,
            "DataRootDirectory": data_dir,
            "MigrateDataStoreDirectory": data_dir,
            "MigrateObfuscatedServerListDownloadDirectory": os.path.join(DATA, "psiphon", "osl"),
            "MigrateRemoteServerListDownloadFilename": os.path.join(DATA, "psiphon", "remote_server_list"),
            "MigrateUpgradeDownloadFilename": os.path.join(DATA, "psiphon", "upgrade"),
            "EmitDiagnosticNotices": False,
            "EmitDiagnosticNetworkParameters": False,
        })
        with open(config_path, "w", encoding="utf-8") as f:
            json.dump(config, f, indent=1)
        try:
            log_file = open(log_path, "ab")
            proc = subprocess.Popen(
                [PSIPHON_BIN, "-config", config_path],
                stdout=log_file, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                start_new_session=True,
            )
            track(key, proc)
        except Exception as error:
            log("psiphon slot %d start failed: %s" % (slot, error))
            stop_event.wait(5)
            continue
        ip = wait_exit(http_port, 45)
        if ip:
            mark("psiphon", slot, True, {"http": http_port, "socks": socks_port, "region": region, "ip": ip})
            log("psiphon slot %d region %s exit %s" % (slot, region, ip))
            stop_event.wait(PSIPHON_ROTATE)
        else:
            log("psiphon slot %d region %s no exit" % (slot, region))
            stop_event.wait(5)
    kill_key(key)
    mark("psiphon", slot, False)


def tor_control(port, command):
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
            sock.sendall(("AUTHENTICATE\r\n" + command + "\r\nQUIT\r\n").encode())
            sock.settimeout(2)
            try:
                sock.recv(4096)
            except Exception:
                pass
        return True
    except Exception:
        return False


def tor_loop(index):
    key = "tor-%d" % index
    http_port = TOR_HTTP_BASE + index
    socks_port = TOR_SOCKS_BASE + index
    control_port = TOR_CONTROL_BASE + index
    inst_dir = os.path.join(DATA, "tor", "inst%d" % index)
    torrc = os.path.join(inst_dir, "torrc")
    log_path = os.path.join(LOG_DIR, "tor-%d.log" % index)
    os.makedirs(os.path.join(inst_dir, "data"), exist_ok=True)
    with open(torrc, "w", encoding="utf-8") as f:
        f.write("\n".join([
            "DataDirectory " + os.path.join(inst_dir, "data"),
            "SocksPort 127.0.0.1:%d" % socks_port,
            "HTTPTunnelPort 127.0.0.1:%d" % http_port,
            "ControlPort 127.0.0.1:%d" % control_port,
            "CookieAuthentication 0",
            "MaxCircuitDirtiness 60",
            "Log notice file " + os.path.join(LOG_DIR, "tor-%d-notice.log" % index),
        ]) + "\n")
    while not stop_event.is_set():
        kill_key(key)
        mark("tor", index, False)
        try:
            log_file = open(log_path, "ab")
            proc = subprocess.Popen(
                [TOR_BIN, "-f", torrc],
                stdout=log_file, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                start_new_session=True,
            )
            track(key, proc)
        except Exception as error:
            log("tor %d start failed: %s" % (index, error))
            stop_event.wait(10)
            continue
        ip = wait_exit(http_port, 90)
        if ip:
            mark("tor", index, True, {"http": http_port, "socks": socks_port, "ip": ip})
            log("tor %d exit %s" % (index, ip))
            while not stop_event.is_set():
                if stop_event.wait(TOR_ROTATE):
                    break
                if proc.poll() is not None:
                    break
                tor_control(control_port, "SIGNAL NEWNYM")
                time.sleep(8)
                new_ip = exit_ip(http_port, 8)
                if new_ip:
                    mark("tor", index, True, {"http": http_port, "socks": socks_port, "ip": new_ip})
                    log("tor %d rotated exit %s" % (index, new_ip))
        else:
            log("tor %d no exit" % index)
            stop_event.wait(10)
    kill_key(key)
    mark("tor", index, False)


def warp_loop():
    key = "warp"
    warp_dir = os.path.join(DATA, "warp")
    os.makedirs(warp_dir, exist_ok=True)
    account = os.path.join(warp_dir, "wgcf-account.toml")
    profile = os.path.join(warp_dir, "wgcf-profile.conf")
    wireproxy_conf = os.path.join(warp_dir, "wireproxy.conf")
    log_path = os.path.join(LOG_DIR, "warp.log")
    while not stop_event.is_set():
        kill_key(key)
        mark("warp", "warp", False)
        try:
            for path in (account, profile):
                if os.path.exists(path):
                    os.remove(path)
            with open(log_path, "ab") as log_file:
                subprocess.run([WGCF_BIN, "register", "--accept-tos", "--config", account],
                               stdout=log_file, stderr=subprocess.STDOUT, timeout=40, check=True)
                subprocess.run([WGCF_BIN, "generate", "--config", account, "--profile", profile],
                               stdout=log_file, stderr=subprocess.STDOUT, timeout=40, check=True)
            text = open(profile, encoding="utf-8").read()
            text = re.sub(r"^Address = .*$", "Address = 172.16.0.2/32", text, flags=re.M)
            text = re.sub(r"^DNS = .*$", "DNS = 1.1.1.1", text, flags=re.M)
            text = re.sub(r"^AllowedIPs = .*$", "AllowedIPs = 0.0.0.0/0", text, flags=re.M)
            text = re.sub(r"^Endpoint = .*$", "Endpoint = 188.114.99.1:2408", text, flags=re.M)
            text += "\n[Socks5]\nBindAddress = 127.0.0.1:%d\n\n[HTTP]\nBindAddress = 127.0.0.1:%d\n" % (WARP_SOCKS_PORT, WARP_HTTP_PORT)
            open(wireproxy_conf, "w", encoding="utf-8").write(text)
            with open(log_path, "ab") as log_file:
                proc = subprocess.Popen(
                    [WIREPROXY_BIN, "-c", wireproxy_conf],
                    stdout=log_file, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                    start_new_session=True,
                )
            track(key, proc)
        except Exception as error:
            log("warp setup failed: %s" % error)
            stop_event.wait(15)
            continue
        ip = wait_exit(WARP_HTTP_PORT, 30)
        if ip:
            mark("warp", "warp", True, {"http": WARP_HTTP_PORT, "socks": WARP_SOCKS_PORT, "ip": ip})
            log("warp exit %s" % ip)
            stop_event.wait(WARP_ROTATE)
        else:
            log("warp no exit")
            stop_event.wait(10)
    kill_key(key)
    mark("warp", "warp", False)


def active_list(kind):
    with lock:
        rows = list(state[kind].values())
    return sorted(r["http"] for r in rows if r.get("ip"))


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send_text(self, body):
        data = body.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def send_json(self, obj):
        data = json.dumps(obj, indent=1).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/psiphon.txt":
            self.send_text("".join("http://127.0.0.1:%d\n" % p for p in active_list("psiphon")))
        elif path == "/tor.txt":
            self.send_text("".join("http://127.0.0.1:%d\n" % p for p in active_list("tor")))
        elif path == "/warp.txt":
            self.send_text("".join("http://127.0.0.1:%d\n" % p for p in active_list("warp")))
        elif path == "/all.txt":
            ports = active_list("psiphon") + active_list("tor") + active_list("warp")
            self.send_text("".join("http://127.0.0.1:%d\n" % p for p in sorted(set(ports))))
        elif path == "/status":
            with lock:
                self.send_json({"updated": state["updated"], "psiphon": state["psiphon"], "tor": state["tor"], "warp": state["warp"]})
        elif path == "/health":
            self.send_text("ok\n")
        else:
            self.send_response(404)
            self.end_headers()


def shutdown_children():
    with lock:
        items = list(procs.values())
        procs.clear()
    for proc in items:
        stop_proc(proc)


def main():
    os.makedirs(LOG_DIR, exist_ok=True)
    for path in ("psiphon", "tor", "warp"):
        os.makedirs(os.path.join(DATA, path), exist_ok=True)
    if not os.path.exists(PSIPHON_TEMPLATE):
        log("psiphon template not found: " + PSIPHON_TEMPLATE)
    for slot in range(PSIPHON_SLOTS):
        threading.Thread(target=psiphon_loop, args=(slot,), daemon=True).start()
    for index in range(TOR_INSTANCES):
        threading.Thread(target=tor_loop, args=(index,), daemon=True).start()
    if WARP_ENABLED:
        threading.Thread(target=warp_loop, daemon=True).start()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", HUB_PORT), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    log("source hub listening on 127.0.0.1:%d (psiphon=%d tor=%d warp=%s)" % (HUB_PORT, PSIPHON_SLOTS, TOR_INSTANCES, WARP_ENABLED))

    def stop(*args):
        stop_event.set()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    stop_event.wait()
    server.shutdown()
    shutdown_children()
    log("source hub stopped")


if __name__ == "__main__":
    main()
