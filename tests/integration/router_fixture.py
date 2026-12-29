"""In-memory 9Router 0.6.5 resource API for the fleet contract tests."""

import copy
import json
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler


class ResourceHandler(BaseHTTPRequestHandler):
    """Faithful 0.6.5 resource envelopes, including its asymmetric node GET API."""

    def log_message(self, *args):
        pass

    def reply(self, value, status=200):
        raw = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        if delay := getattr(self.server, "get_delay", 0):
            time.sleep(delay)
        self.dispatch()

    def do_POST(self):
        self.dispatch()

    def do_PUT(self):
        self.dispatch()

    def do_DELETE(self):
        self.dispatch()

    def do_PATCH(self):
        self.dispatch()

    def dispatch(self):
        if self.path == "/v1/chat/completions" and self.command == "POST":
            raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            body = json.loads(raw)
            self.server.seen.append({"path": self.path, "body": raw,
                                     "headers": {k.lower(): v for k, v in self.headers.items()}})
            if self.server.inference_statuses:
                status = self.server.inference_statuses.pop(0)
                if status != 200:
                    return self.reply({"error": "Injected router response"}, status)
            requested = body.get("model", "")
            combo = next((c for c in self.server.rows["combos"].values() if c["name"] == requested), None)
            if combo:
                requested = combo["models"][0]
            prefix, _, model = requested.partition("/")
            node = next((n for n in self.server.rows["provider-nodes"].values() if n["prefix"] == prefix), None)
            connection = next((c for c in self.server.rows["providers"].values() if node and c["provider"] == node["id"] and c["isActive"]), None)
            if not node or not connection:
                return self.reply({"error": "Unknown test model"}, 404)
            target = urllib.parse.urlsplit(node["baseUrl"])
            body["model"] = model
            status, data, headers = self.server.forward(target.port, target.path + "/chat/completions", json.dumps(body).encode(), {"Content-Type": "application/json", "Authorization": "Bearer " + connection["apiKey"]})
            self.send_response(status)
            self.send_header("Content-Type", headers.get("Content-Type", "application/json"))
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        parts = urllib.parse.urlsplit(self.path).path.strip("/").split("/")
        if len(parts) < 2 or parts[0] != "api":
            return self.reply({"error": "Not found"}, 404)
        resource = parts[1]
        if resource == "translator":
            return self.reply({"logs": []})
        if resource == "settings":
            with self.server.lock:
                fault = self.server.fault
                matching = fault and fault[:2] == (self.command, resource)
                if matching and fault[2] == "before":
                    self.server.fault = None
                    return self.reply({"error": "Injected settings failure"}, 503)
                if self.command == "GET":
                    value = copy.deepcopy(self.server.settings)
                    if self.server.corrupt == "settings":
                        self.server.corrupt = None
                        value["comboStrategies"] = {}
                        value["comboStickyRoundRobinLimit"] = -1
                    return self.reply(value)
                if self.command != "PATCH":
                    return self.reply({"error": "Method not allowed"}, 405)
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
                # 9Router PATCH replaces supplied top-level fields; callers must merge maps.
                self.server.settings.update(body)
                self.server.writes.append(("PATCH", "settings", None))
                if self.server.arm_corrupt == "settings":
                    self.server.arm_corrupt = None
                    self.server.corrupt = "settings"
                if matching and fault[2] == "after":
                    self.server.fault = None
                    return self.reply({"error": "Unknown committed settings result"}, 503)
                return self.reply(copy.deepcopy(self.server.settings))
        if resource == "providers" and len(parts) == 4 and parts[3] == "models":
            if self.server.discovery_fail:
                return self.reply({"error": "Discovery unavailable"}, 503)
            connection = self.server.rows["providers"].get(parts[2], {})
            node = self.server.rows["provider-nodes"].get(connection.get("provider"))
            if not node:
                return self.reply({"error": "Unknown connection"}, 404)
            target = urllib.parse.urlsplit(node["baseUrl"])
            status, _, _ = self.server.forward(target.port, target.path + "/models", None,
                                               {"Authorization": "Bearer " + connection["apiKey"]}, "GET")
            if status != 200:
                return self.reply({"error": "Discovery failed"}, status)
            return self.reply({"provider": "local", "connectionId": parts[2], "models": [{"id": "org/model/slash", "name": "slash"}]})
        if resource not in self.server.rows:
            return self.reply({"error": "Not found"}, 404)
        rid = parts[2] if len(parts) == 3 else None
        method = self.command
        with self.server.lock:
            rows = self.server.rows[resource]
            fault = self.server.fault
            matching = fault and fault[:2] == (method, resource)
            if matching and fault[2] == "before":
                self.server.fault = None
                return self.reply({"error": "Injected command failure"}, 503)
            if method == "GET":
                if resource == "provider-nodes" and rid:
                    return self.reply({"error": "Method not allowed"}, 405)
                if rid and rid not in rows:
                    return self.reply({"error": "Resource not found"}, 404)
                value = copy.deepcopy(rows[rid] if rid else list(rows.values()))
                if self.server.corrupt == resource:
                    self.server.corrupt = None
                    target = value[0] if isinstance(value, list) and value else value
                    if isinstance(target, dict):
                        target["name"] = "readback-mismatch"
                if resource == "providers":
                    for row in (value if isinstance(value, list) else [value]):
                        row.pop("apiKey", None)
                if rid:
                    return self.reply(value if resource == "combos" else {{"provider-nodes": "node", "providers": "connection", "proxy-pools": "proxyPool"}[resource]: value})
                return self.reply({{"provider-nodes": "nodes", "providers": "connections", "combos": "combos", "proxy-pools": "proxyPools"}[resource]: value})
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
            if method == "DELETE":
                if rid not in rows:
                    return self.reply({"error": "Resource not found"}, 404)
                del rows[rid]
                if resource == "provider-nodes":
                    self.server.rows["providers"] = {k: v for k, v in self.server.rows["providers"].items() if v["provider"] != rid}
                result = {"success": True}
            elif method in ("POST", "PUT"):
                if method == "PUT" and rid not in rows:
                    return self.reply({"error": "Resource not found"}, 404)
                if resource == "provider-nodes":
                    if not body.get("name") or not body.get("prefix") or (method == "PUT" and not body.get("baseUrl")):
                        return self.reply({"error": "Invalid node"}, 400)
                if resource == "combos":
                    if not all(isinstance(m, str) for m in body.get("models", [])):
                        return self.reply({"error": "String models required"}, 400)
                    if any(v["name"] == body.get("name") and k != rid for k, v in rows.items()):
                        return self.reply({"error": "Duplicate combo"}, 400)
                if method == "POST":
                    self.server.serial += 1
                    rid = "resource-" + str(self.server.serial)
                    row = dict(body, id=rid)
                    if resource == "providers":
                        node = self.server.rows["provider-nodes"].get(body.get("provider"))
                        if not node:
                            return self.reply({"error": "Unknown provider"}, 400)
                        row["isActive"] = True  # Actual POST ignores supplied isActive.
                        row["providerSpecificData"] = {k: node[k] for k in ("prefix", "baseUrl", "apiType") if k in node}
                        row["providerSpecificData"]["nodeName"] = node["name"]
                    if resource == "combos":
                        row.setdefault("kind", None)
                else:
                    row = dict(rows[rid], **body)
                    if "providerSpecificData" in body:
                        row["providerSpecificData"] = dict(rows[rid].get("providerSpecificData", {}), **body["providerSpecificData"])
                if resource == "providers":
                    proxy_fields = ("connectionProxyEnabled", "connectionProxyUrl", "connectionNoProxy")
                    data = dict(row["providerSpecificData"])
                    row["providerSpecificData"] = data
                    if method == "POST" or any(k in body for k in proxy_fields):
                        enabled = body.get("connectionProxyEnabled") is True
                        proxy_url = body.get("connectionProxyUrl", "")
                        no_proxy = body.get("connectionNoProxy", "")
                        proxy_url = proxy_url.strip() if isinstance(proxy_url, str) else ""
                        no_proxy = no_proxy.strip() if isinstance(no_proxy, str) else ""
                        if enabled and not proxy_url:
                            return self.reply({"error": "Connection proxy URL is required when connection proxy is enabled"}, 400)
                        data.update(connectionProxyEnabled=enabled, connectionProxyUrl=proxy_url, connectionNoProxy=no_proxy)
                    if method == "POST" or "proxyPoolId" in body:
                        pool = body.get("proxyPoolId")
                        pool = "" if pool is None else str(pool).strip()
                        if pool in ("", "__none__"):
                            data.pop("proxyPoolId", None)
                        elif pool not in self.server.rows["proxy-pools"]:
                            return self.reply({"error": "Proxy pool not found"}, 400)
                        else:
                            data["proxyPoolId"] = pool
                    for field in (*proxy_fields, "proxyPoolId"):
                        row.pop(field, None)
                rows[rid] = row
                if resource == "provider-nodes" and method == "PUT":
                    for connection in self.server.rows["providers"].values():
                        if connection["provider"] == rid:
                            connection["providerSpecificData"].update({k: row[k] for k in ("prefix", "baseUrl", "apiType") if k in row})
                            connection["providerSpecificData"]["nodeName"] = row["name"]
                public = {k: v for k, v in row.items() if k != "apiKey"}
                result = public if resource == "combos" else {{"provider-nodes": "node", "providers": "connection", "proxy-pools": "proxyPool"}[resource]: public}
            else:
                return self.reply({"error": "Method not allowed"}, 405)
            self.server.writes.append((method, resource, rid))
            if self.server.arm_corrupt == resource:
                self.server.arm_corrupt = None
                self.server.corrupt = resource
            if matching and fault[2] == "after":
                self.server.fault = None
                return self.reply({"error": "Unknown committed result"}, 503)
            return self.reply(result, 201 if method == "POST" else 200)
