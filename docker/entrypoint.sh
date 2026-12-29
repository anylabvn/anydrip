#!/bin/sh
set -eu

DATA="${ANYDRIP_DATA:-/data}"
STATE="${ANYDRIP_STATE:-$DATA/anydrip}"
SOURCES="${ANYDRIP_SOURCES:-$STATE/sources}"
ROUTER_DATA="${DATA_DIR:-$DATA/9router}"
ROUTER_PORT="${ANYDRIP_ROUTER_PORT:-20129}"
GATEWAY_PORT="${ANYDRIP_GATEWAY_PORT:-20128}"
ADMIN_PORT="${ANYDRIP_ADMIN_PORT:-20150}"
CONSOLE_PORT="${ANYDRIP_CONSOLE_PORT:-20151}"
UI="${ANYDRIP_UI:-/app/apps/console}"
LOG_DIR="$DATA/logs"
CONNECTIONS="${ANYDRIP_CONNECTIONS:-192}"

mkdir -p "$STATE" "$SOURCES" "$ROUTER_DATA/auth" "$LOG_DIR" "$DATA/psiphon" "$DATA/tor" "$DATA/warp"
export ROUTER_DATA

python3 - <<'PY'
import os, secrets
root = os.environ["ROUTER_DATA"]
for path in (os.path.join(root, "machine-id"), os.path.join(root, "auth", "cli-secret")):
    if not os.path.exists(path) or os.path.getsize(path) == 0:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        os.write(fd, (secrets.token_hex(32) + "\n").encode())
        os.close(fd)
PY

if [ ! -e "$ROUTER_DATA/runtime/node_modules/wreq-js" ] && [ -d /opt/9router-runtime/node_modules ]; then
    mkdir -p "$ROUTER_DATA/runtime"
    cp -a /opt/9router-runtime/node_modules "$ROUTER_DATA/runtime/node_modules"
fi

cd /usr/local/lib/node_modules/9router/app
NODE_PATH="$ROUTER_DATA/runtime/node_modules:/opt/9router-runtime/node_modules:/usr/local/lib/node_modules/9router/app/node_modules" \
    HOME="$DATA" DATA_DIR="$ROUTER_DATA" PORT="$ROUTER_PORT" HOSTNAME=127.0.0.1 NODE_ENV=production \
    node custom-server.js >> "$LOG_DIR/9router.log" 2>&1 &
ROUTER_PID=$!
cd /app

wait_http() {
    url="$1"
    limit="$2"
    i=0
    while [ "$i" -lt "$limit" ]; do
        if curl -fsS -m 2 "$url" >/dev/null 2>&1; then
            return 0
        fi
        i=$((i + 1))
        sleep 1
    done
    return 1
}

if ! wait_http "http://127.0.0.1:$ROUTER_PORT/api/version" 60; then
    echo "9Router did not become ready" >> "$LOG_DIR/entrypoint.log"
    exit 1
fi

python3 /app/docker/ensure_9r_key.py "$ROUTER_DATA" "$DATA/free-key.txt" >> "$LOG_DIR/bootstrap.log" 2>&1

ROUTER_TOKEN="$(python3 -c 'import hashlib,os; d=os.environ["ROUTER_DATA"]; m=open(os.path.join(d,"machine-id")).read().strip(); s=open(os.path.join(d,"auth","cli-secret")).read().strip(); print(hashlib.sha256((m+"9r-cli-auth"+s).encode()).hexdigest()[:16])')"

python3 /app/docker/source_hub.py >> "$LOG_DIR/source_hub.log" 2>&1 &
HUB_PID=$!

ANYDRIP_ROUTER_TOKEN="$ROUTER_TOKEN" /app/anydrip \
    --listen 0.0.0.0 --port "$GATEWAY_PORT" --admin "$ADMIN_PORT" \
    --router "http://127.0.0.1:$ROUTER_PORT" \
    --state "$STATE" --ui "$UI" --sources "$SOURCES" \
    --connections "$CONNECTIONS" >> "$LOG_DIR/gateway.log" 2>&1 &
GW_PID=$!

if ! wait_http "http://127.0.0.1:$ADMIN_PORT/" 60; then
    echo "gateway admin did not become ready" >> "$LOG_DIR/entrypoint.log"
    exit 1
fi

socat TCP-LISTEN:"$CONSOLE_PORT",bind=0.0.0.0,reuseaddr,fork TCP:127.0.0.1:"$ADMIN_PORT" >> "$LOG_DIR/socat.log" 2>&1 &
SOCAT_PID=$!

python3 /app/docker/bootstrap_anydrip.py >> "$LOG_DIR/bootstrap.log" 2>&1 &

shutdown() {
    kill "$GW_PID" "$HUB_PID" "$SOCAT_PID" "$ROUTER_PID" 2>/dev/null || true
    wait 2>/dev/null || true
}

trap 'shutdown; exit 0' TERM INT

while true; do
    for pid in "$ROUTER_PID" "$GW_PID" "$HUB_PID" "$SOCAT_PID"; do
        if ! kill -0 "$pid" 2>/dev/null; then
            echo "child $pid exited" >> "$LOG_DIR/entrypoint.log"
            shutdown
            exit 1
        fi
    done
    sleep 5
done
