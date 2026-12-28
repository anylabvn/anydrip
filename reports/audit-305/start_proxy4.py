import subprocess
from pathlib import Path
WORK = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a")
log = open(WORK / "proxy4.log", "ab")
flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW
child = subprocess.Popen(["python", str(WORK / "proxy4.py")], cwd=str(WORK), stdout=log, stderr=log, creationflags=flags)
(WORK / "proxy4.pid").write_text(str(child.pid))
print("proxy4 pid", child.pid)
