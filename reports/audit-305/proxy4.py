import sys, threading, time
sys.path.insert(0, r"C:\Users\Admin\.capy\worktrees\jam_01MAY17P3W8FCE6AM6M1652X84\anydrip\tests\integration")
from provider_fixtures import HOST, TrafficHandler, QuietServer
srv = QuietServer((HOST, 21306), TrafficHandler)
srv.lock = threading.Lock(); srv.seen, srv.writes = [], []
srv.identity_status = {}; srv.release, srv.cancelled = threading.Event(), threading.Event()
threading.Thread(target=srv.serve_forever, daemon=True).start()
print("proxy4 ready", flush=True)
while True: time.sleep(3600)
