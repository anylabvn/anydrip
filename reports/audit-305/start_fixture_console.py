import subprocess
from pathlib import Path
REPO = Path(r"C:\Users\Admin\.capy\worktrees\jam_01MAY17P3W8FCE6AM6M1652X84\anydrip")
WORK = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a")
log = open(WORK / "fixture-console.log", "ab")
flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW
child = subprocess.Popen(["node", str(REPO / "tests/console/fixture-server.mjs"), "21240"], cwd=str(REPO), stdout=log, stderr=log, creationflags=flags)
(WORK / "fixture-console.pid").write_text(str(child.pid))
print("fixture console pid", child.pid)
