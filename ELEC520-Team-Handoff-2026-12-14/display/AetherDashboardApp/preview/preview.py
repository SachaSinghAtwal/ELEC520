# Serve the dashboard with repeatable fixtures on the PC. Bench margin note from dillen.
"""Isolated localhost fixture for the Aether dashboard. Uses only Python's standard library."""
import argparse
import copy
import json
import math
import mimetypes
import time
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse


ASSETS = Path(__file__).resolve().parents[1] / "assets"
START = time.time()
SCENARIO = "demo"
COMMANDS = {}
NAMES = {}
BLOCKED = set()
LIGHTS = {257: 10000, 258: 0}
VERSIONS = {257: 1, 258: 1}
EVENTS = [
    {"seq": 1, "time": START - 65, "level": "INFO", "text": "Gateway ESP link is up (UART D0/D1)."},
    {"seq": 2, "time": START - 25, "level": "WARN", "text": "Node 258 went offline."},
]
SCENARIOS = ("demo", "live", "empty", "stale", "disconnected", "failed-command", "discovered")


def room(node, label, online=True):
    return {
        "room_id": f"room_{node}", "node_id": node, "label": NAMES.get(node, label),
        "status": "online" if online else "offline", "transport": "esp-now",
        "last_seen_age_ms": 800 if online else 128000, "registered": node != 65001,
        "connection": "online" if online else "offline", "authenticated_relay": node in (257, 258, 259),
        "resources": [],
    }


def reading(owner, number, kind, label, value, unit="", scale=1, **attributes):
    owner["resources"].append({
        "resource_id": f"n{owner['node_id']}-r{number}", "node_id": owner["node_id"],
        "kind": kind, "label": label, "value": value, "scale": scale, "unit": unit,
        "access": "R", "actions": [], "owner_boot_id": "42", "state_version": 1,
        "age_ms": 800 if owner["status"] == "online" else 128000,
        "quality": "VALID" if owner["status"] == "online" else "STALE", **attributes,
    })


def health():
    return {"role": "primary", "ready": True, "api_version": "v1",
            "registry_revision": len(NAMES) + len(BLOCKED),
            "gateway": {"age_ms": 800, "online": True, "security_ready": True,
            "firmware": "Preview fixture", "selftest": False,
            "radio": {"rx": 1024, "ok": 1018, "rej": 6}},
            "link": {"frames_ok": 1560, "crc_errors": 0, "seq_gaps": 1,
            "history_acks": 284, "history_drops": 0}}


def rooms():
    if SCENARIO == "empty":
        return []
    living = room(257, "Living room")
    studio = room(258, "Study", SCENARIO != "demo")
    environmental = room(259, "Environment node")
    for entry in (living, studio):
        node = entry["node_id"]
        reading(entry, 1, "light", "Ceiling light", LIGHTS[node], "%", 100,
                **{"access": "RW", "actions": ["SET"], "min": 0, "max": 10000, "step": 10000,
                   "state_version": VERSIONS[node]})
        reading(entry, 2, "cover", "Commanded window", 15 if node == 257 else 75, "°")
    value = 2240 + (int(time.time() - START) % 2) * 20 if SCENARIO == "live" else 2240
    reading(environmental, 1, "temperature", "Temperature", value, "°C", 100)
    reading(environmental, 2, "humidity", "Relative humidity", 4870, "%", 100)
    reading(environmental, 3, "soil", "Soil ADC", 1630)
    if SCENARIO == "stale":
        environmental["resources"][0].update(quality="STALE", age_ms=75000)
    items = [living, studio, environmental]
    if SCENARIO == "discovered":
        annex = room(65001, "North conservatory and upstairs reading alcove")
        reading(annex, 1, "pressure", "Pressure", 101315, "hPa", 100)
        items.append(annex)
    items.extend(room(node, label, False) for node, label in NAMES.items()
                 if not any(item["node_id"] == node for item in items))
    return [item for item in items if item["node_id"] not in BLOCKED]


class Preview(SimpleHTTPRequestHandler):
    def do_GET(self):
        url = urlparse(self.path)
        path = url.path
        if path in ("/", "/index.html"):
            tag = '<meta name="dashboard-preview" content="fixture">\n'
            page = (ASSETS / "index.html").read_text(encoding="utf-8")
            if SCENARIO == "demo":
                tag += '<script type="module" src="/__preview/history.js"></script>\n'
            self.reply(200, page.replace('<script type="module"', tag + '  <script type="module"', 1), "text/html")
        elif path == "/__preview/history.js":
            history = (
                "import { addReading } from '/model.js'; const now = Date.now();\n" +
                "\n".join(f"addReading('n259-r1', {21.1 + i * .036 + math.sin(i * .33) * .31:.3f}, now - {(49 - i) * 60000});"
                          for i in range(48))
            )
            self.reply(200, history, "text/javascript")
        elif path.startswith("/api/v1/"):
            self.api_get(path, url.query)
        elif path in {"/dashboard.css", "/dashboard.js", "/controller.js", "/model.js", "/pages.js"}:
            data = (ASSETS / path[1:]).read_text(encoding="utf-8")
            self.reply(200, data, mimetypes.guess_type(path)[0] or "text/javascript")
        else:
            self.send_error(404)

    def api_get(self, path, query):
        if SCENARIO == "disconnected":
            self.reply(503, {"error": "Simulated controller disconnect"})
        elif path == "/api/v1/health":
            self.reply(200, health())
        elif path == "/api/v1/snapshot":
            self.reply(200, {"health": health(), "rooms": rooms()})
        elif path == "/api/v1/rooms":
            self.reply(200, {"rooms": rooms()})
        elif path == "/api/v1/gateway/log":
            since = int(query.removeprefix("since=") or 0)
            self.reply(200, {"events": [event for event in EVENTS if event["seq"] > since], "next": 2})
        elif path.startswith("/api/v1/commands/") and path.rsplit("/", 1)[-1] in COMMANDS:
            command = COMMANDS[path.rsplit("/", 1)[-1]]
            if command["result"]["status"] == "QUEUED" and time.monotonic() >= command["ready"]:
                result = command["result"]
                result["status"] = "REJECTED_STALE" if SCENARIO == "failed-command" else "APPLIED"
                if result["status"] == "APPLIED":
                    LIGHTS[command["node"]] = result["applied_value"] = command["value"]
                    VERSIONS[command["node"]] += 1
            self.reply(200, command["result"])
        else:
            self.reply(404, {"error": "Unavailable in this fixture"})

    def do_POST(self):
        global SCENARIO
        path = urlparse(self.path).path
        content = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))) or "{}")
        if path == "/__preview/scenario" and content.get("name") in SCENARIOS:
            SCENARIO = content["name"]
            self.reply(200, {"scenario": SCENARIO})
        elif path == "/api/v1/commands":
            node = {"n257-r1": 257, "n258-r1": 258}.get(content.get("resource_id"))
            if (SCENARIO == "disconnected" or node not in LIGHTS or
                    content.get("expected_state_version") != VERSIONS[node] or
                    content.get("expected_owner_boot_id") != "42" or content.get("lease_ms") != 0 or
                    content.get("value") not in (0, 10000) or content.get("action") != "SET"):
                self.reply(409, {"error": "Fixture rejected malformed or stale command"})
                return
            result = {"command_id": content["command_id"], "status": "QUEUED"}
            COMMANDS[content["command_id"]] = {"result": copy.copy(result), "node": node,
                                               "value": content["value"], "ready": time.monotonic() + 0.9}
            self.reply(202, result)
        elif path.startswith("/api/v1/admin/nodes/"):
            _, _, _, _, _, node, action = path.split("/")
            node = int(node)
            if action == "approve":
                NAMES[node] = content["label"]
                BLOCKED.discard(node)
            if action == "revoke":
                NAMES.pop(node, None)
                BLOCKED.add(node)
            self.reply(200, {"node_id": node})
        elif path == "/api/v1/gateway/selftest":
            self.reply(200, {"selftest_requested": bool(content.get("on"))})
        else:
            self.reply(404, {"error": "Unavailable in this fixture"})

    def reply(self, code, data, mime="application/json"):
        body = (json.dumps(data) if mime == "application/json" else data).encode()
        self.send_response(code)
        self.send_header("Content-Type", mime + "; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=7080)
    parser.add_argument("--scenario", choices=SCENARIOS, default="demo")
    args = parser.parse_args()
    SCENARIO = args.scenario
    with ThreadingHTTPServer(("127.0.0.1", args.port), partial(Preview, directory=str(ASSETS))) as server:
        print(f"Simulation preview at http://127.0.0.1:{args.port}", flush=True)
        server.serve_forever()
