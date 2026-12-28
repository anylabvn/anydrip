import os, subprocess
from pathlib import Path
WORK = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a")
log = open(WORK / "fixtures.log", "ab")
flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW
child = subprocess.Popen(["python", str(WORK / "fixtures.py")], cwd=str(WORK), stdout=log, stderr=log, creationflags=flags)
(WORK / "fixtures.pid").write_text(str(child.pid))
print("fixtures pid", child.pid)
