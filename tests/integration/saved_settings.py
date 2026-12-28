#!/usr/bin/env python3
"""A setting saved over the API is used after a restart, without MV_CONFIG_FILE.

usage: saved_settings.py <mxl-multiviewer> [ignored ...]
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
WEB = int(os.environ.get("SAVED_WEB_PORT", "18165"))
work = tempfile.mkdtemp(prefix="mv-saved-", dir="/dev/shm")
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
failed = []


def call(path, body=None):
    data = None if body is None else json.dumps(body).encode()
    request = urllib.request.Request(f"http://127.0.0.1:{WEB}{path}", data, {"Content-Type": "application/json"},
                                     method="GET" if body is None else "PUT")
    with opener.open(request, timeout=5) as reply:
        return json.loads(reply.read())


def run(step, **settings):
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=work + "/mxl", MV_OUTPUT_DOMAIN_DIR=work + "/mxl/mv", MV_STATE_DIR=work + "/config",
               MV_BACKEND="cpu", MV_MAX_INPUTS="1", NMOS_ENABLE="false", TSL_ENABLE="false", WEB_PORT=str(WEB), **settings)
    env.pop("MV_CONFIG_FILE", None)
    with open(work + "/log", "a") as log:
        mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
    try:
        until = time.monotonic() + 15
        while True:
            try:
                call("/api/v1/info")
                break
            except OSError:
                if time.monotonic() > until or mv.poll() is not None:
                    raise
                time.sleep(0.1)
        step()
    finally:
        mv.send_signal(signal.SIGTERM)
        mv.wait(15)


def check(name, hold, output_format):
    seen = (call("/api/v1/info")["hold_ms"], call("/api/v1/outputs")["outputs"][0]["format"])
    ok = seen == (hold, output_format)
    print(f"{'ok     ' if ok else 'FAILED '} {name}: hold time and format in use {seen}")
    if not ok:
        failed.append(name)


os.makedirs(work + "/mxl")
run(lambda: call("/api/v1/config", {"MV_HOLD_MS": "4321", "MV_OUTPUT_FORMAT": "320x180p25"}))
run(lambda: check("saved settings after a restart", 4321, "320x180p25"))
run(lambda: check("the environment wins", 700, "320x180p25"), MV_HOLD_MS="700")
print("test files left in", work)
print("saved settings:", "FAILED" if failed else "ok")
sys.exit(1 if failed else 0)
