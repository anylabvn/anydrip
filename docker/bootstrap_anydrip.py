#!/usr/bin/env python3
import json
import os
import sys
import time
import urllib.error
import urllib.request

DATA = os.environ.get("ANYDRIP_DATA", "/data")
STATE = os.environ.get("ANYDRIP_STATE", os.path.join(DATA, "anydrip"))
ADMIN = int(os.environ.get("ANYDRIP_ADMIN_PORT", "20150"))
HUB = int(os.environ.get("ANYDRIP_HUB_PORT", "23700"))
MARKER = os.path.join(STATE, ".docker-bootstrap-v1")
FLEET_NAME = os.environ.get("ANYDRIP_FLEET_NAME", "oc")
FLEET_COUNT = int(os.environ.get("ANYDRIP_FLEET_COUNT", "20"))
MODEL = os.environ.get("ANYDRIP_MODEL", "deepseek-v4.1-flash-free")
UPSTREAM = os.environ.get("ANYDRIP_UPSTREAM", "https://opencode.ai/inference/v1")
PUBLIC = os.environ.get("ANYDRIP_PUBLIC_SOURCES", "1").lower() not in ("0", "false", "no", "off")

PUBLIC_SOURCES_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "public_sources.json")
try:
    with open(PUBLIC_SOURCES_FILE, encoding="utf-8") as _file:
        PUBLIC_SOURCES = [(row[0], row[1], row[2]) for row in json.load(_file)]
except Exception:
    PUBLIC_SOURCES = []

SETTINGS = {
    "proxy.admission": "trusted-sources",
    "proxy.checkUrl": "https://www.gstatic.com/generate_204",
    "proxy.checkProvider": True,
    "proxy.checkBatch": 4000,
    "proxy.checkConcurrency": 256,
    "proxy.checkConcurrencyMin": 32,
    "proxy.checkTimeoutMs": 4000,
    "proxy.reserve": 20,
    "proxy.maxEndpoints": 50000,
    "proxy.sourceRefreshSec": 120,
    "proxy.sourceMaxKiB": 8192,
    "proxy.sourceTimeoutMs": 8000,
    "proxy.freshSec": 3600,
    "proxy.recheckSec": 1800,
    "proxy.failuresToDisable": 3,
    "proxy.passesToRestore": 1,
    "proxy.retryBackoffMs": 2000,
    "proxy.retryBackoffMaxSec": 60,
    "fleet.onFailure": "replace",
    "fleet.onRefusal": "replace",
    "fleet.proxyFailures": 2,
    "fleet.proxyPauseSec": 60,
    "fleet.refusalStreakBeforeStop": 2,
    "fleet.replaceAfterFailures": 5,
    "fleet.rateLimitWaitSec": 60,
    "fleet.proveBeforeServing": False,
    "fleet.verifySec": 0,
    "fleet.reconcileSec": 2,
    "fleet.probeTimeoutSec": 20,
    "fleet.maxMembers": 50,
    "router.retryAfterMaxSec": 7200,
    "router.providerCallTimeoutSec": 120,
    "system.listen": "0.0.0.0",
    "system.gatewayPort": 20128,
    "system.adminPort": ADMIN,
    "system.routerPort": 20129,
    "system.startRouter": False,
    "system.openBrowser": False,
    "system.autoUpdate": False,
    "system.autoRestart": False,
}


def log(message):
    print(time.strftime("%H:%M:%S") + " " + str(message), flush=True)


def request(url, payload=None, timeout=30, headers=None):
    data = json.dumps(payload).encode() if payload is not None else None
    req = urllib.request.Request(url, data=data, method="POST" if payload is not None else "GET")
    if payload is not None:
        req.add_header("Content-Type", "application/json")
    for key, value in (headers or {}).items():
        req.add_header(key, value)
    last = None
    for _ in range(3):
        try:
            with urllib.request.urlopen(req, timeout=timeout) as response:
                return json.loads(response.read().decode("utf-8", "replace"))
        except Exception as error:
            last = error
            time.sleep(1)
    raise last


def control(payload, timeout=30):
    return request("http://127.0.0.1:%d/control" % ADMIN, payload, timeout,
                   {"x-anydrip": "1"})


def ping(url, timeout=3):
    try:
        with urllib.request.urlopen(url, timeout=timeout) as response:
            response.read(64)
            return response.status < 500
    except Exception:
        return False


def wait_gateway(timeout=90):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if ping("http://127.0.0.1:%d/" % ADMIN):
            return True
        time.sleep(1)
    return False


def wait_hub(timeout=30):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if ping("http://127.0.0.1:%d/health" % HUB):
            return True
        time.sleep(1)
    return False


def hub_status():
    try:
        return request("http://127.0.0.1:%d/status" % HUB, timeout=5)
    except Exception:
        return {}


def active_vpn_count():
    status = hub_status()
    count = 0
    for kind in ("psiphon", "tor", "warp"):
        rows = status.get(kind, {})
        if isinstance(rows, dict):
            count += sum(1 for row in rows.values() if isinstance(row, dict) and row.get("ip"))
    return count


def save_source(name, url, protocol, trusted=True):
    control({"op": "sources", "action": "save",
             "source": {"name": name, "url": url, "protocol": protocol, "enabled": True, "trusted": trusted}})


def main():
    if os.path.exists(MARKER):
        log("bootstrap marker present; skipping seeding")
        return
    if not wait_gateway():
        log("gateway admin did not answer; skipping bootstrap")
        return
    log("gateway admin is ready")
    try:
        result = control({"op": "settings", "values": SETTINGS})
        if isinstance(result, dict) and result.get("error"):
            log("settings error: %s" % str(result.get("error"))[:120])
        else:
            log("settings applied")
    except Exception as error:
        log("settings failed: %s" % error)

    wait_hub(20)
    sources = [
        ("psiphon", "http://127.0.0.1:%d/psiphon.txt" % HUB, "http"),
        ("tor", "http://127.0.0.1:%d/tor.txt" % HUB, "http"),
        ("warp", "http://127.0.0.1:%d/warp.txt" % HUB, "http"),
    ]
    if PUBLIC:
        sources += PUBLIC_SOURCES
    saved = 0
    for name, url, protocol in sources:
        try:
            save_source(name, url, protocol)
            saved += 1
        except Exception as error:
            log("source %s failed: %s" % (name, str(error)[:120]))
    log("sources saved: %d" % saved)

    deadline = time.time() + 90
    while time.time() < deadline and active_vpn_count() == 0:
        time.sleep(2)
    log("active vpn proxies: %d" % active_vpn_count())

    try:
        control({"op": "sources", "action": "fetch"}, timeout=30)
        log("source fetch triggered")
    except Exception as error:
        log("source fetch failed: %s" % str(error)[:120])

    try:
        fleets = control({"op": "fleets", "action": "list"}).get("fleets", [])
        existing = [f for f in fleets if isinstance(f, dict) and f.get("name") == FLEET_NAME]
        if existing:
            log("fleet %s already exists" % FLEET_NAME)
        else:
            fleet = {
                "name": FLEET_NAME,
                "count": FLEET_COUNT,
                "enabled": True,
                "upstream": {"kind": "openai-compatible", "apiType": "chat", "baseUrl": UPSTREAM,
                             "keyEnv": "", "models": [MODEL]},
                "proxy": {"mode": "exclusive", "protocols": ["http", "socks4", "socks5"]},
                "recovery": {"onFailure": "rebind-proxy", "onRefusal": "replace", "proveBeforeServing": True,
                             "providerPauseSec": 5, "proxyFailures": 20, "proxyPauseSec": 30,
                             "refusalStreakBeforeStop": 0, "replaceAfterFailures": 100},
                "identity": {"clientHeader": "X-AnyDrip-Client-Id", "machineHeader": "X-AnyDrip-Machine-Id",
                             "userAgent": "opencode/1.18.31"},
            }
            control({"op": "fleets", "action": "save", "fleet": fleet})
            log("fleet %s saved" % FLEET_NAME)
    except Exception as error:
        log("fleet bootstrap failed: %s" % str(error)[:120])

    try:
        os.makedirs(STATE, exist_ok=True)
        with open(MARKER, "w") as f:
            f.write(str(int(time.time())) + "\n")
        log("bootstrap complete")
    except Exception as error:
        log("marker write failed: %s" % error)


if __name__ == "__main__":
    main()
