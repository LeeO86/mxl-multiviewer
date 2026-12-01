#!/usr/bin/env python3
"""A WebSocket client on /api/v1/events that never reads, while /livez and /metrics are polled.

    slow_client.py <port> [seconds]

Passes when every /livez and /metrics answer comes within 100 ms for the whole time, and the
multiviewer then drops the stuck client (mxl_multiviewer_web_clients_dropped_total >= 1).
Before 1.4.7 the server blocked in send() to that client and every request hung.
"""
import base64
import os
import socket
import sys
import time

HOST = "127.0.0.1"
PORT = int(sys.argv[1])
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 30.0
LIMIT_S = 0.1


def get(path, timeout=2.0):
    """One HTTP GET; returns (status line, body, seconds); raises OSError on a timeout."""
    start = time.monotonic()
    s = socket.create_connection((HOST, PORT), timeout=timeout)
    try:
        s.sendall(f"GET {path} HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n".encode())
        data = b""
        while True:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    finally:
        s.close()
    head, _, body = data.partition(b"\r\n\r\n")
    return head.split(b"\r\n")[0].decode(), body.decode(errors="replace"), time.monotonic() - start


def dropped_count():
    _, body, _ = get("/metrics")
    for line in body.splitlines():
        if line.startswith("mxl_multiviewer_web_clients_dropped_total"):
            return float(line.split()[-1])
    return -1.0


# The stuck client: a tiny receive buffer, upgraded, then never read again.
ws = socket.socket()
ws.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
ws.connect((HOST, PORT))
key = base64.b64encode(os.urandom(16)).decode()
ws.sendall(
    f"GET /api/v1/events HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n".encode()
)
status = ws.recv(12).decode(errors="replace")
if "101" not in status:
    sys.exit(f"FAIL: no WebSocket upgrade: {status!r}")
try:
    before = dropped_count()
except OSError:
    before = -1.0
print(f"stuck client connected; dropped clients so far: {before:g}", flush=True)

worst = {"/livez": 0.0, "/metrics": 0.0}
end = time.monotonic() + SECONDS
polls = 0
while time.monotonic() < end:
    for path in ("/livez", "/metrics"):
        try:
            line, _, took = get(path)
        except OSError as exc:
            sys.exit(f"FAIL: {path} did not answer within 2 s ({type(exc).__name__}) after {polls} polls")
        if " 200 " not in line:
            sys.exit(f"FAIL: {path}: {line}")
        worst[path] = max(worst[path], took)
        if took > LIMIT_S:
            sys.exit(f"FAIL: {path} took {took * 1000:.0f} ms (limit {LIMIT_S * 1000:.0f} ms) after {polls} polls")
    polls += 1
    time.sleep(0.25)
print(f"{polls} polls in {SECONDS:g} s; slowest /livez {worst['/livez'] * 1000:.1f} ms, "
      f"/metrics {worst['/metrics'] * 1000:.1f} ms", flush=True)

# The stuck client is closed once it is more than 1 MiB behind.
deadline = time.monotonic() + 30
while dropped_count() < max(before, 0) + 1:
    if time.monotonic() > deadline:
        sys.exit("FAIL: the stuck client was not dropped within 30 s more")
    time.sleep(0.5)
print(f"stuck client dropped (web_clients_dropped_total {dropped_count():g})", flush=True)
ws.close()
print("PASS")
