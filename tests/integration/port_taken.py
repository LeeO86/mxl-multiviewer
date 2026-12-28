#!/usr/bin/env python3
"""A port that another process holds ends the start with exit code 75.

usage: port_taken.py <mxl-multiviewer> [ignored ...]

nmos-cpp does not report a failed bind of its HTTP port, so the multiviewer asks for its own node there.
"""

import http.server
import os
import subprocess
import sys
import tempfile
import threading
import time

BIN = sys.argv[1]
WEB = int(os.environ.get("PORT_TAKEN_WEB_PORT", "18170"))
NMOS = WEB + 1000
work = tempfile.mkdtemp(prefix="mv-port-", dir="/dev/shm")
failed = []


class Other(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.end_headers()
        self.wfile.write(b'{"id":"another node"}')

    def log_message(self, *args):
        pass


def case(name, port, expected):
    other = http.server.ThreadingHTTPServer(("0.0.0.0", port), Other) if port else None
    if other:
        threading.Thread(target=other.serve_forever, daemon=True).start()
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=work, MV_OUTPUT_DOMAIN_DIR=work + "/mv", MV_STATE_DIR=work + "/config", MV_BACKEND="cpu",
               MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT="192x108p50", MV_ACTIVE_LAYOUT="1", NMOS_ENABLE="true", NMOS_REGISTRY_ADDRESS="",
               NMOS_PORT=str(NMOS), NMOS_SEED="port-taken", TSL_ENABLE="false", WEB_PORT=str(WEB))
    start = time.monotonic()
    with open(work + "/mv.log", "w") as log:
        mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
        try:
            code = mv.wait(12)
        except subprocess.TimeoutExpired:
            code = "none, it runs"
            mv.terminate()
            mv.wait(15)
    if other:
        other.shutdown()
        other.server_close()
    print(f"{'ok     ' if code == expected else 'FAILED '} {name}: exit {code} after {time.monotonic() - start:.1f} s")
    if code != expected:
        failed.append(name)


case("NMOS_PORT taken", NMOS, 75)
case("WEB_PORT taken", WEB, 75)
case("both free", None, "none, it runs")
print("test files left in " + work)
print("failed: " + ", ".join(failed) if failed else "port taken: ok")
sys.exit(1 if failed else 0)
