"""Pulsekeeper dashboard bridge (runs on the development host, Python standard library only).

    python3 host/dashboard.py --target 127.0.0.1:8090     # host simulator
    python3 host/dashboard.py --target <qnx-ip>:8090      # QNX target running telemetryd
    → open http://localhost:8080

It keeps one TCP connection to telemetryd (or hostsim), fans the status stream out to browsers with
Server-Sent Events, and forwards button presses back as command lines. It never talks to the pump directly:
every command goes through /dev/pump, where pumpd validates it against the safety limits.
"""
from __future__ import annotations

import argparse
import json
import queue
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent
ALLOWED = ("stats reset", "start ", "stop", "bolus ", "clear", "sim occlude", "sim clear", "chaos kill-sensor", "chaos hog-fifo", "chaos hog-sporadic")


class Link:
    def __init__(self, host: str, port: int):
        self.addr = (host, port)
        self.sock: socket.socket | None = None
        self.latest = '{"error":"connecting"}'
        self.subs: list[queue.Queue] = []
        self.lock = threading.Lock()
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                s = socket.create_connection(self.addr, timeout=5)
                s.settimeout(5)
                self.sock = s
                f = s.makefile("r", encoding="utf-8", errors="replace")
                for line in f:
                    line = line.strip()
                    if not line.startswith("{"):
                        continue
                    self.latest = line
                    with self.lock:
                        for q in list(self.subs):
                            if q.qsize() < 50:
                                q.put(line)
            except OSError as e:
                self.latest = json.dumps({"error": f"no connection to {self.addr[0]}:{self.addr[1]} ({e.__class__.__name__})"})
                with self.lock:
                    for q in self.subs:
                        q.put(self.latest)
            self.sock = None
            time.sleep(1)

    def send(self, cmd: str) -> bool:
        if not cmd.startswith(ALLOWED) or len(cmd) > 60 or "\n" in cmd:
            return False
        s = self.sock
        if not s:
            return False
        try:
            s.sendall((cmd + "\n").encode())
            return True
        except OSError:
            return False


def handler_for(link: Link):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path in ("/", "/index.html"):
                body = (ROOT / "index.html").read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif self.path == "/events":
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Cache-Control", "no-cache")
                self.end_headers()
                q: queue.Queue = queue.Queue()
                with link.lock:
                    link.subs.append(q)
                try:
                    self.wfile.write(f"data: {link.latest}\n\n".encode())
                    while True:
                        try:
                            line = q.get(timeout=15)
                            self.wfile.write(f"data: {line}\n\n".encode())
                        except queue.Empty:
                            self.wfile.write(b": keepalive\n\n")
                        self.wfile.flush()
                except OSError:
                    pass
                finally:
                    with link.lock:
                        link.subs.remove(q)
            else:
                self.send_error(404)

        def do_POST(self):
            if self.path != "/cmd":
                return self.send_error(404)
            n = int(self.headers.get("Content-Length", "0") or 0)
            cmd = self.rfile.read(min(n, 200)).decode("utf-8", "replace").strip()
            ok = link.send(cmd)
            self.send_response(200 if ok else 400)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(json.dumps({"ok": ok}).encode())

    return H


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", default="127.0.0.1:8090", help="host:port of telemetryd (QNX) or hostsim")
    ap.add_argument("--port", type=int, default=8080)
    a = ap.parse_args()
    host, port = a.target.rsplit(":", 1)
    link = Link(host, int(port))
    srv = ThreadingHTTPServer(("127.0.0.1", a.port), handler_for(link))
    print(f"Pulsekeeper dashboard on http://localhost:{a.port}  (target {a.target})")
    srv.serve_forever()


if __name__ == "__main__":
    main()
