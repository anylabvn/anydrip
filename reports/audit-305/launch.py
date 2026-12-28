import os, subprocess, sys
from pathlib import Path
REPO = Path(r"C:\Users\Admin\.capy\worktrees\jam_01MAY17P3W8FCE6AM6M1652X84\anydrip")
WORK = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a")
STATE = WORK / "state"
LOG = WORK / "supervisor.log"
env = dict(os.environ)
env["ANYDRIP_HOME"] = str(STATE)
env["ANYDRIP_BIN"] = str(REPO / "out" / "release" / "anydrip.exe")
env["ANYDRIP_HEADLESS"] = "1"
env["ANYDRIP_KEY_LAB"] = "audit-key-305"
log = open(LOG, "ab")
flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW
child = subprocess.Popen(["node", str(REPO / "apps/supervisor/start.mjs")], cwd=str(REPO), env=env,
                         stdout=log, stderr=log, creationflags=flags)
(WORK / "supervisor.pid").write_text(str(child.pid))
print("started supervisor pid", child.pid)
