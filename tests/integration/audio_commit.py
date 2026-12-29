#!/usr/bin/env python3
"""The output audio of every frame rate: the commit size hint of the flow is the largest commit, and no sample is missing.

usage: audio_commit.py <mxl-multiviewer> <mxl-mv-writer> <mxl-mv-sample>

The input's audio is a ramp, so a sample that was not written shows as a break. A frame that came too late is
a break too (busy machine): up to 5 are allowed; without the fix there is one in most frames at 59.94 and 29.97.
"""

import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.request

BIN, WRITER, SAMPLE = sys.argv[1:4]
WEB = int(os.environ.get("AUDIO_WEB_PORT", "18180"))
RATES = {"50": 960, "25": 1920, "5994": 801, "2997": 1602, "2398": 2002}
DOMAIN_ID, VIDEO, AUDIO = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbb2"
work = tempfile.mkdtemp(prefix="mv-audio-", dir="/dev/shm")
root = work + "/mxl"


def http(path, body=None, method="GET", port=WEB):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, headers={"Content-Type": "application/json"},
                                     data=None if body is None else json.dumps(body).encode())
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=5) as reply:
        return json.loads(reply.read())


def wait_for(check, seconds):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        try:
            if check():
                return True
        except OSError:
            pass
        time.sleep(0.1)
    return False


def main():
    os.makedirs(root + "/cam")
    with open(root + "/cam/domain_def.json", "w") as out:
        json.dump({"id": DOMAIN_ID, "label": "src"}, out)
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=root, MV_OUTPUT_DOMAIN_DIR=root + "/mv", MV_STATE_DIR=work + "/config", MV_BACKEND="cpu",
               MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT="192x108p50", MV_ACTIVE_LAYOUT="1", MV_AUDIO_CHANNELS="2", NMOS_ENABLE="true",
               NMOS_REGISTRY_ADDRESS="", NMOS_PORT=str(WEB + 1000), NMOS_SEED="audio-commit", TSL_ENABLE="false", WEB_PORT=str(WEB))
    failed = []
    log = open(work + "/mv.log", "w")
    writer = subprocess.Popen([WRITER, "--domain", root + "/cam", "--flow", VIDEO, "--audio-flow", AUDIO, "--audio-ramp", "1"])
    mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
    try:
        if not wait_for(lambda: http("/readyz"), 15):
            raise SystemExit("the multiviewer is not ready")
        for kind, flow in (("video", VIDEO), ("audio", AUDIO)):
            receiver = http("/api/v1/info")["receivers"][0][kind]
            http(f"/x-nmos/connection/v1.2/single/receivers/{receiver}/staged", {
                "sender_id": None, "master_enable": True, "activation": {"mode": "activate_immediate"},
                "transport_params": [{"mxl_domain_id": DOMAIN_ID, "mxl_flow_id": flow}]}, "PATCH", WEB + 1000)
        for rate, size in RATES.items():
            http("/api/v1/outputs/1", {"format": "192x108p" + rate}, "PUT")
            ready = wait_for(lambda: http("/api/v1/outputs")["outputs"][0]["format"].endswith("p" + rate) and
                             http("/api/v1/inputs")["inputs"][0]["audio"]["state"] == "running", 5)
            time.sleep(1)
            flow = http("/api/v1/outputs")["outputs"][0]["audio_flow_id"]
            text = subprocess.run([SAMPLE, "--domain", root + "/mv", "--flow", flow, "--audio", "1"], capture_output=True, text=True, check=False).stdout
            hint, largest, breaks = (int(value) for value in text.split())
            # Two commits can fall between two looks of the reader.
            ok = ready and hint == size and largest in (size, 2 * size, 2 * size - 1) and breaks <= 5
            print(f"{'ok     ' if ok else 'FAILED '} {rate}: hint {hint}, largest commit {largest}, breaks {breaks} in 2 s")
            if not ok:
                failed.append(rate)
    finally:
        for process in (mv, writer):
            process.kill()
            process.wait()
        log.close()
    print("test files left in " + work)
    print("failed: " + ", ".join(failed) if failed else "audio commit: ok")
    return 1 if failed else 0


sys.exit(main())
