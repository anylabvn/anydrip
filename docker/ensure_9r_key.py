import datetime
import hashlib
import hmac
import os
import secrets
import sqlite3
import sys
import time
import uuid

data_dir = sys.argv[1]
out_file = sys.argv[2] if len(sys.argv) > 2 else None
db_path = os.path.join(data_dir, "db", "data.sqlite")
machine_path = os.path.join(data_dir, "machine-id")

deadline = time.time() + 30
while not os.path.exists(db_path) or not os.path.exists(machine_path):
    if time.time() > deadline:
        raise SystemExit("9Router data files are missing")
    time.sleep(0.5)

machine_id = open(machine_path).read().strip()
machine16 = hashlib.sha256((machine_id + "endpoint-proxy-salt").encode()).hexdigest()[:16]
secret = os.environ.get("API_KEY_SECRET", "endpoint-proxy-api-key-secret")

con = sqlite3.connect(db_path, timeout=20)
con.execute("pragma busy_timeout=20000")
row = con.execute("select key from apiKeys where name = ?", ("free",)).fetchone()
if row:
    key = row[0]
else:
    key_id = "".join(secrets.choice("abcdefghijklmnopqrstuvwxyz0123456789") for _ in range(6))
    crc = hmac.new(secret.encode(), (machine16 + key_id).encode(), hashlib.sha256).hexdigest()[:8]
    key = "sk-%s-%s-%s" % (machine16, key_id, crc)
    cols = [c[1] for c in con.execute("pragma table_info(apiKeys)")]
    values = {
        "id": str(uuid.uuid4()),
        "key": key,
        "name": "free",
        "machineId": machine16,
        "isActive": 1,
        "createdAt": datetime.datetime.now(datetime.timezone.utc).isoformat().replace("+00:00", "Z"),
    }
    if "scope" in cols:
        values["scope"] = "full"
    if "accessRestricted" in cols:
        values["accessRestricted"] = 0
    names = [k for k in values if k in cols]
    con.execute(
        "insert into apiKeys(%s) values(%s)" % (",".join(names), ",".join("?" for _ in names)),
        [values[k] for k in names],
    )
    con.commit()
con.close()

if out_file:
    os.makedirs(os.path.dirname(out_file), exist_ok=True)
    fd = os.open(out_file, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write(key + "\n")
print("free key ready", len(key))
