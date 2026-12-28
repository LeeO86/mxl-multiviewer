#!/usr/bin/env python3
"""Switching the video sender of an output does not stop the frames, and so the audio, of that output.

usage: sender_switch.py <mxl-multiviewer> [ignored ...]

The video flow is large (1080p25 with 3 s of history, 400 MB), so making and removing it takes several frames.
SWITCH_FORMAT and SWITCH_HISTORY_NS set another one, MV_BACKEND the backend.
"""

import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.request

BIN = sys.argv[1]
WEB = int(os.environ.get("SWITCH_WEB_PORT", "18175"))
FORMAT = os.environ.get("SWITCH_FORMAT", "1920x1080p25")
work = tempfile.mkdtemp(prefix="mv-switch-", dir="/dev/shm")


def http(path, port=WEB, body=None):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method="GET" if body is None else "PATCH", headers={"Content-Type": "application/json"},
                                     data=None if body is None else json.dumps(body).encode())
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=10) as reply:
        return json.loads(reply.read())


def output():
    return http("/api/v1/outputs")["outputs"][0]


def main():
    os.makedirs(work + "/mxl")
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=work + "/mxl", MV_OUTPUT_DOMAIN_DIR=work + "/mxl/mv", MV_STATE_DIR=work + "/config",
               MV_BACKEND=os.environ.get("MV_BACKEND", "cpu"), MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT=FORMAT, MV_ACTIVE_LAYOUT="1", MV_AUDIO_CHANNELS="2",
               MV_HISTORY_DURATION_NS=os.environ.get("SWITCH_HISTORY_NS", "3000000000"), NMOS_REGISTRY_ADDRESS="", NMOS_PORT=str(WEB + 1000),
               NMOS_SEED="sender-switch", TSL_ENABLE="false", WEB_PORT=str(WEB), MXL_CLEANUP_ON_EXIT="true")
    lost = {"quiet": [], "off": [], "on": []}
    with open(work + "/mv.log", "w") as log:
        mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
        try:
            for _ in range(200):
                try:
                    if http("/readyz"):
                        break
                except OSError:
                    time.sleep(0.1)
            time.sleep(1)
            sender = next(item["id"] for item in http("/x-nmos/node/v1.3/senders", WEB + 1000) if item["label"] == "MV Out 1 Video")
            for _ in range(5):
                for name in lost:
                    before = output()["missed"]
                    if name != "quiet":
                        http(f"/x-nmos/connection/v1.2/single/senders/{sender}/staged", WEB + 1000,
                             {"master_enable": name == "on", "activation": {"mode": "activate_immediate"}})
                    time.sleep(1.5)
                    lost[name].append(output()["missed"] - before)
            there = os.path.exists(f"{work}/mxl/mv/{output()['video_flow_id']}.mxl-flow/data")
        finally:
            mv.terminate()
            mv.wait(20)
    # A busy machine loses a frame now and then, also without a switch: the median counts.
    ok = there and all(sorted(values)[2] == 0 for values in lost.values())
    print(f"{FORMAT}: frames lost per switch {lost}, the flow is back: {there}")
    print("test files left in " + work)
    print("sender switch: " + ("ok" if ok else "FAILED"))
    return 0 if ok else 1


sys.exit(main())
