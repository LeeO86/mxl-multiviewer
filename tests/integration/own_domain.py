#!/usr/bin/env python3
"""The multiviewer cleans up and removes only its own output domain.

usage: own_domain.py <mxl-multiviewer> <mxl-mv-writer> [ignored ...]

Every case has the files of a dead flow in the output directory. With the own id the flow is cleaned up at
the start and MXL_CLEANUP_ON_EXIT removes the directory. With another id in domain_def.json the start ends
with 78 and writes nothing; without a configured id it goes on, and the directory and its flows stay. They
also stay when the id changes while it runs, or with another domain inside.
"""

import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request

BIN, WRITER = sys.argv[1:3]
WEB = int(os.environ.get("OWN_DOMAIN_WEB_PORT", "18160"))
OWN = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"
OTHER = "cccccccc-cccc-4ccc-8ccc-cccccccccccc"
FLOW = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"
work = tempfile.mkdtemp(prefix="mv-own-", dir="/dev/shm")
failed = []


def domain(path, domain_id):
    os.makedirs(path, exist_ok=True)
    with open(path + "/domain_def.json", "w") as out:
        json.dump({"id": domain_id, "label": "test"}, out)


def ready():
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(f"http://127.0.0.1:{WEB}/readyz", timeout=5) as reply:
            return reply.status == 200
    except OSError:
        return False


def case(name, start_id, flow_stays, domain_stays, while_running=None, configured=OWN):
    root = f"{work}/{name.replace(' ', '-')}"
    output = root + "/mv"
    domain(output, start_id)
    writer = subprocess.Popen([WRITER, "--domain", output, "--flow", FLOW, "--y", "200"])
    time.sleep(0.5)
    writer.kill()
    writer.wait()
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=root, MV_OUTPUT_DOMAIN_DIR=output, MV_OUTPUT_DOMAIN_ID=configured, MV_STATE_DIR=root + "-config",
               MV_BACKEND="cpu", MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT="192x108p50", MV_ACTIVE_LAYOUT="1", NMOS_ENABLE="false",
               TSL_ENABLE="false", WEB_PORT=str(WEB), MXL_CLEANUP_ON_EXIT="true")
    with open(root + ".log", "w") as log:
        mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
        until = time.monotonic() + 15
        while not ready() and time.monotonic() < until and mv.poll() is None:
            time.sleep(0.1)
        time.sleep(0.5)
        flow = os.path.exists(f"{output}/{FLOW}.mxl-flow")
        if while_running:
            while_running(output)
        mv.send_signal(signal.SIGTERM)
        code = mv.wait(15)
    there = os.path.exists(output + "/domain_def.json")
    ok = (flow, there, code) == (flow_stays, domain_stays, 143)
    print(f"{'ok     ' if ok else 'FAILED '} {name}: dead flow {'stays' if flow else 'removed'}, directory {'stays' if there else 'removed'}, exit {code}")
    if not ok:
        failed.append(name)


def refused():
    root = work + "/refused"
    domain(root + "/mv", OTHER)
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=root, MV_OUTPUT_DOMAIN_DIR=root + "/mv", MV_OUTPUT_DOMAIN_ID=OWN, MV_STATE_DIR=root + "-config",
               MV_BACKEND="cpu", NMOS_ENABLE="false", TSL_ENABLE="false", WEB_PORT=str(WEB), MXL_CLEANUP_ON_EXIT="true")
    with open(root + ".log", "w") as log:
        mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
        try:
            code = mv.wait(5)
        except subprocess.TimeoutExpired:
            mv.kill()
            code = f"none ({mv.wait()} after kill)"
    with open(root + ".log") as text:
        named = OTHER in text.read()
    files = os.listdir(root + "/mv")
    ok = (code, files, named) == (78, ["domain_def.json"], True)
    print(f"{'ok     ' if ok else 'FAILED '} another id than the configured one: exit {code}, files {files}")
    if not ok:
        failed.append("refused")


case("own id", OWN, False, False)
case("own id in capitals", OWN, False, False, configured=OWN.upper())
case("another id, none configured", OTHER, True, True, configured="")
refused()
case("another id at the stop", OWN, False, True, lambda output: domain(output, OTHER))
case("another domain inside", OWN, False, True, lambda output: domain(output + "/cam1", OTHER))
print("test files left in " + work)
print("failed: " + ", ".join(failed) if failed else "own domain: ok")
sys.exit(1 if failed else 0)
