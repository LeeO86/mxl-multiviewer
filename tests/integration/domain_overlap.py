#!/usr/bin/env python3
"""Two multiviewers with the same settings overlap for a moment, as when a new one replaces the old one.

usage: domain_overlap.py <mxl-multiviewer> [ignored ...]

With MXL_CLEANUP_ON_EXIT=true the one that stops, or that ends because its port is in use, must leave the output
domain of the running one alone. A domain that is gone is made again before the next flow. The last one removes it.
"""

import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request

BIN = sys.argv[1]
WEB = int(os.environ.get("OVERLAP_WEB_PORT", "18180"))
work = tempfile.mkdtemp(prefix="mv-overlap-", dir="/dev/shm")
output = work + "/mxl/mv"
failed = []


def http(path, port=WEB, method="GET", body=None):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, data=None if body is None else json.dumps(body).encode())
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=5) as reply:
        return reply.status


def wait_for(check, seconds=15):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        try:
            if check():
                return True
        except OSError:
            pass
        time.sleep(0.1)
    return False


def start(name, port):
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=work + "/mxl", MV_OUTPUT_DOMAIN_DIR=output, MV_STATE_DIR=f"{work}/config-{name}", MV_BACKEND="cpu",
               MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT="192x108p50", MV_ACTIVE_LAYOUT="1", NMOS_ENABLE="false", NMOS_SEED="overlap",
               TSL_ENABLE="false", WEB_PORT=str(port), MXL_CLEANUP_ON_EXIT="true")
    with open(f"{work}/{name}.log", "w") as log:
        return subprocess.Popen([BIN], env=env, stdout=log, stderr=log)


def files():
    """domain_def.json and the flow directories with their inodes. MXL may leave a .mxl-tmp-* of the second writer."""
    return {name: os.stat(f"{output}/{name}").st_ino for name in os.listdir(output) if not name.startswith(".mxl-tmp-")} if os.path.isdir(output) else {}


def flows():
    return [name for name in files() if name.endswith(".mxl-flow")]


def expect(what, ok, detail=""):
    print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f": {detail}"))
    if not ok:
        failed.append(what)


first = start("first", WEB)
expect("the first one runs", wait_for(lambda: http("/livez") == 200 and flows()))
time.sleep(0.5)
before = files()

second = start("second", WEB + 1)
wait_for(lambda: http("/livez", WEB + 1) == 200)
time.sleep(1)
second.send_signal(signal.SIGTERM)
expect("the second one stops", second.wait(15) == 143, second.returncode)
expect("the first one keeps its files", files() == before, f"{before} -> {files()}")

before = files()
codes = [start("third", WEB).wait(15) for _ in range(5)]
expect("a used port ends the start with 75, five times", codes == [75] * 5, codes)
expect("the first one keeps its files", files() == before, f"{before} -> {files()}")

if os.path.isdir(output):
    os.rename(output, work + "/away")
http("/api/v1/outputs/1", method="PUT", body={"format": "320x180p25"})
expect("a missing domain is made again with the next flow", wait_for(lambda: "domain_def.json" in files() and flows(), 5), files())

first.send_signal(signal.SIGTERM)
expect("the first one stops", first.wait(15) == 143, first.returncode)
expect("the last one removes the domain", not os.path.exists(output), files())
print("test files left in " + work)
print("failed: " + ", ".join(failed) if failed else "domain overlap: ok")
sys.exit(1 if failed else 0)
