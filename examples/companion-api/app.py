#!/usr/bin/env python3
"""Minimal, zero-dependency reference Companion API for kk-game-box.

Implements the 3-endpoint contract in docs/api-spec.md:
  - GET  /api/handheld/status[?fresh=1]
  - POST /api/handheld/wake
  - POST /api/handheld/close  {"server": "<id>"}

Works on any always-on LAN host (Raspberry Pi, NAS, mini-PC, Docker, VM host)
with bare-metal Windows/Linux PCs or GPU VMs running Sunshine, Apollo, or Vibepollo.
"""

import base64
import hmac
import json
import os
import socket
import ssl
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

LISTEN_HOST = os.environ.get("LISTEN_HOST", "0.0.0.0")
LISTEN_PORT = int(os.environ.get("LISTEN_PORT", "8101"))
SERVERS_PATH = os.environ.get("SERVERS_PATH", "/data/servers.json")
TOKENS_PATH = os.environ.get("TOKENS_PATH", "/data/tokens.txt")
WOL_BROADCAST = os.environ.get("WOL_BROADCAST", "255.255.255.255")
POLL_INTERVAL = int(os.environ.get("POLL_INTERVAL_SECS", "15"))
PAUSE_LIMIT = int(os.environ.get("PAUSE_LIMIT_SECS", "300"))

SSL_CTX = ssl._create_unverified_context()


def send_wol(mac: str) -> bool:
    parts = mac.replace("-", ":").split(":")
    if len(parts) != 6:
        return False
    try:
        raw = bytes(int(p, 16) for p in parts)
    except ValueError:
        return False
    pkt = b"\xff" * 6 + raw * 16
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        s.sendto(pkt, (WOL_BROADCAST, 9))
    return True


def auth_headers(srv: dict) -> dict:
    if srv.get("api_token"):
        return {"Authorization": f"Bearer {srv['api_token']}"}
    if srv.get("username") and srv.get("password"):
        raw = base64.b64encode(f"{srv['username']}:{srv['password']}".encode()).decode()
        return {"Authorization": f"Basic {raw}"}
    return {}


def probe_http_serverinfo(ip: str, http_port: int) -> bool:
    url = f"http://{ip}:{http_port}/serverinfo"
    try:
        with urllib.request.urlopen(url, timeout=2.0) as r:
            return r.status == 200 and b"<root" in r.read(1024)
    except Exception:
        return False


def probe_admin_status(srv: dict) -> tuple[bool, dict]:
    port = int(srv.get("admin_port", int(srv.get("http_port", 47989)) + 1))
    headers = auth_headers(srv)
    # Try Apollo/Vibepollo /api/apps/current first, then Sunshine /api/apps
    for path in ("/api/apps/current", "/api/status"):
        url = f"https://{srv['lan_ip']}:{port}{path}"
        req = urllib.request.Request(url, headers=headers, method="GET")
        try:
            with urllib.request.urlopen(req, context=SSL_CTX, timeout=2.5) as r:
                if r.status == 200:
                    data = json.loads(r.read().decode("utf-8"))
                    if isinstance(data, dict):
                        return True, data
        except Exception:
            continue
    return False, {}


def close_admin_app(srv: dict) -> tuple[bool, str]:
    port = int(srv.get("admin_port", int(srv.get("http_port", 47989)) + 1))
    headers = {**auth_headers(srv), "Content-Type": "application/json"}
    url = f"https://{srv['lan_ip']}:{port}/api/apps/close"
    req = urllib.request.Request(url, data=b"{}", headers=headers, method="POST")
    try:
        with urllib.request.urlopen(req, context=SSL_CTX, timeout=15.0) as r:
            return r.status == 200, f"HTTP {r.status}"
    except urllib.error.HTTPError as e:
        return False, f"HTTP {e.code}"
    except Exception as e:
        return False, str(e)


class TokenAuth:
    def __init__(self, path: str):
        self.path = path
        self._mtime = -1.0
        self._tokens: list[tuple[str, str]] = []
        self._lock = threading.Lock()

    def _reload(self):
        try:
            st = os.stat(self.path)
            if st.st_mtime == self._mtime:
                return
            loaded = []
            with open(self.path, "r", encoding="utf-8") as f:
                for line in f:
                    line = line.strip()
                    if not line or line.startswith("#") or ":" not in line:
                        continue
                    name, tok = line.split(":", 1)
                    if name.strip() and tok.strip():
                        loaded.append((name.strip(), tok.strip()))
            self._tokens = loaded
            self._mtime = st.st_mtime
        except FileNotFoundError:
            self._tokens = []

    def verify(self, header: str) -> str | None:
        if not header or not header.startswith("Bearer "):
            return None
        cand = header[7:].strip()
        if not cand:
            return None
        with self._lock:
            self._reload()
            for name, tok in self._tokens:
                if hmac.compare_digest(cand, tok):
                    return name
        return None


class CompanionState:
    def __init__(self, servers_path: str):
        with open(servers_path, "r", encoding="utf-8") as f:
            cfg = json.load(f)
        self.host_mac = str(cfg.get("host_mac") or "").strip()
        self.servers = [s for s in cfg.get("servers", []) if s.get("id") and s.get("lan_ip")]
        self.by_id = {s["id"]: s for s in self.servers}
        self.lock = threading.Lock()
        self.waking_since: float | None = None
        self.last_fresh_ts = 0.0
        self.paused_since: dict[str, float] = {}
        self.states: dict[str, dict] = {
            s["id"]: {
                "id": s["id"],
                "name": s.get("name", s["id"]),
                "ext_addr": s.get("ext_addr", s["lan_ip"]),
                "running": False,
                "ready": False,
                "busy": False,
                "activeSessions": 0,
                "paused_app": False,
                "paused_secs": 0,
                "appName": "",
            }
            for s in self.servers
        }

    def refresh_now(self, force: bool = False):
        now = time.time()
        with self.lock:
            if not force and (now - self.last_fresh_ts) < 0.25:
                return
            self.last_fresh_ts = now

        results = {}
        for s in self.servers:
            http_port = int(s.get("http_port", 47989))
            ok_admin, data = probe_admin_status(s)
            ready = ok_admin or probe_http_serverinfo(s["lan_ip"], http_port)
            results[s["id"]] = (ready, ok_admin, data)

        now2 = time.time()
        with self.lock:
            any_ready = False
            for sid, (ready, ok_admin, d) in results.items():
                vs = self.states[sid]
                vs["running"] = ready
                vs["ready"] = ready
                if ready:
                    any_ready = True
                if ok_admin and d:
                    sess = int(d.get("activeSessions") or 0)
                    running = bool(d.get("appRunning"))
                    app_name = str(d.get("appName") or "").strip()
                    is_paused = running and sess == 0 and app_name.lower() != "desktop"
                    vs["activeSessions"] = sess
                    vs["busy"] = sess > 0
                    vs["paused_app"] = is_paused
                    vs["appName"] = app_name if (sess > 0 or is_paused) else ""
                    if is_paused:
                        self.paused_since.setdefault(sid, now2)
                        vs["paused_secs"] = int(now2 - self.paused_since[sid])
                    else:
                        self.paused_since.pop(sid, None)
                        vs["paused_secs"] = 0
                elif not ready:
                    vs["activeSessions"] = 0
                    vs["busy"] = False
                    vs["paused_app"] = False
                    vs["paused_secs"] = 0
                    vs["appName"] = ""
                    self.paused_since.pop(sid, None)
            if any_ready:
                self.waking_since = None

    def public_status(self) -> dict:
        now = time.time()
        with self.lock:
            any_ready = any(v["ready"] for v in self.states.values())
            waking = self.waking_since is not None and (now - self.waking_since) < 180.0
            state = "online" if any_ready else ("waking" if waking else "offline")
            return {
                "state": state,
                "host_up": any_ready,
                "pending_wake": False,
                "waking_elapsed_secs": int(now - self.waking_since) if (waking and not any_ready) else 0,
                "pause_limit_secs": PAUSE_LIMIT,
                "vms": list(self.states.values()),
            }

    def wake(self) -> dict:
        sent = False
        if self.host_mac:
            sent = send_wol(self.host_mac) or sent
        for s in self.servers:
            if s.get("mac"):
                sent = send_wol(s["mac"]) or sent
        with self.lock:
            if not any(v["ready"] for v in self.states.values()):
                self.waking_since = self.waking_since or time.time()
        return {
            "ok": sent,
            "state": "waking" if sent else "offline",
            "message": "Wake packet sent" if sent else "No valid MAC address configured",
        }

    def close_app(self, server_id: str) -> tuple[int, dict]:
        srv = self.by_id.get(server_id)
        if not srv:
            return 403, {"ok": False, "error": "Target server not allowed"}
        ok, detail = close_admin_app(srv)
        self.refresh_now(force=True)
        return (200 if ok else 502), {"ok": ok, "server": server_id, "detail": detail}


TOKENS = TokenAuth(TOKENS_PATH)
STATE = CompanionState(SERVERS_PATH)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        print(f"[companion-api] {self.address_string()} - {fmt % args}", flush=True)

    def _json(self, code: int, payload: dict):
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _auth(self) -> str | None:
        dev = TOKENS.verify(self.headers.get("Authorization", ""))
        if not dev:
            self._json(401, {"error": "Unauthorized"})
            return None
        return dev

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path == "/healthz":
            self._json(200, {"ok": True})
            return
        if parsed.path == "/api/handheld/status":
            dev = self._auth()
            if not dev:
                return
            qs = parse_qs(parsed.query)
            if (qs.get("fresh") or ["0"])[0] in ("1", "true", "yes"):
                STATE.refresh_now()
            self._json(200, {"device": dev, **STATE.public_status()})
            return
        self._json(404, {"error": "Not found"})

    def do_POST(self):
        parsed = urlparse(self.path)
        if parsed.path == "/api/handheld/wake":
            dev = self._auth()
            if not dev:
                return
            self._json(200, {"device": dev, **STATE.wake()})
            return
        if parsed.path == "/api/handheld/close":
            dev = self._auth()
            if not dev:
                return
            length = int(self.headers.get("Content-Length") or "0")
            raw = self.rfile.read(min(length, 4096)) if length > 0 else b"{}"
            try:
                body = json.loads(raw.decode("utf-8"))
            except Exception:
                body = {}
            code, payload = STATE.close_app(str(body.get("server") or "").strip())
            self._json(code, {"device": dev, **payload})
            return
        self._json(404, {"error": "Not found"})


def poll_loop():
    while True:
        try:
            STATE.refresh_now(force=True)
        except Exception as e:
            print(f"[companion-api] poll error: {e}", flush=True)
        time.sleep(POLL_INTERVAL)


if __name__ == "__main__":
    threading.Thread(target=poll_loop, daemon=True).start()
    print(f"[companion-api] Listening on {LISTEN_HOST}:{LISTEN_PORT}", flush=True)
    ThreadingHTTPServer((LISTEN_HOST, LISTEN_PORT), Handler).serve_forever()
