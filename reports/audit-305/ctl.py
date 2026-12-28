import json, sys, urllib.request, urllib.error
BASE = "http://127.0.0.1:21150/control"
def call(op, **fields):
    body = json.dumps(dict(op=op, **fields)).encode()
    req = urllib.request.Request(BASE, data=body, headers={"X-AnyDrip": "1", "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")
if __name__ == "__main__":
    op = sys.argv[1]
    fields = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}
    code, data = call(op, **fields)
    print(code, json.dumps(data, ensure_ascii=False, indent=1)[:4000])
