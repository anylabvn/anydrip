import os, signal, time, sys
from pathlib import Path
WORK = Path(r"C:\Users\Admin\.capy\work\anydrip-305-a")
pid = int((WORK / "supervisor.pid").read_text().strip())
print("sending CTRL_BREAK_EVENT to", pid)
os.kill(pid, signal.CTRL_BREAK_EVENT)
for _ in range(100):
    try:
        os.kill(pid, 0)
    except OSError:
        print("supervisor exited")
        break
    time.sleep(0.2)
else:
    print("supervisor still alive")
