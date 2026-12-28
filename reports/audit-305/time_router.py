import os, subprocess, time, urllib.request, urllib.error, shutil, sys
from pathlib import Path
REPO = Path(r"C:\Users\Admin\.capy\worktrees\jam_01MAY17P3W8FCE6AM6M1652X84\anydrip")
REL = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a\state\releases\0.6.5\package\app")
data = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a\router-timing")
if data.exists(): shutil.rmtree(data)
data.mkdir(parents=True)
port = 21428
env = dict(os.environ)
env.update({"PORT": str(port), "HOSTNAME": "127.0.0.1", "DATA_DIR": str(data), "APPDATA": str(data),
            "HOME": str(data), "USERPROFILE": str(data), "INITIAL_PASSWORD": "timing-test-pass",
            "NEXT_TELEMETRY_DISABLED": "1"})
log = open(data.parent / "router-timing.log", "wb")
t0 = time.monotonic()
child = subprocess.Popen(["node", str(REL / "custom-server.js")], cwd=str(REL), env=env, stdout=log, stderr=log)
ok = None
while time.monotonic() - t0 < 90:
    try:
        r = urllib.request.urlopen(f"http://127.0.0.1:{port}/api/settings", timeout=1)
        ok = r.status
        break
    except urllib.error.HTTPError as e:
        ok = e.code
        break
    except Exception:
        time.sleep(0.1)
elapsed = time.monotonic() - t0
print(f"first answer status={ok} after {elapsed:.2f}s")
try:
    child.terminate()
    child.wait(timeout=10)
except Exception:
    child.kill()
log.close()
