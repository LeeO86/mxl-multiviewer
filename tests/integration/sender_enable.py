#!/usr/bin/env python3
"""IS-05 master_enable of the senders: false stops writing the flow and removes it, true writes it again.

usage: sender_enable.py <mxl-multiviewer> <mxl-mv-writer> <mxl-mv-sample>

Two outputs with video and audio. After every step IS-05 (active and staged), IS-04, the status API, the
metric and the disk must say the same about every sender. Also: twice the same, a restart while off, a new
output format while off, and two readers on the flow.
"""

import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

BIN, _, SAMPLE = sys.argv[1:4]
WEB = int(os.environ.get("SENDER_WEB_PORT", "18170"))
NMOS = WEB + 1000
work = tempfile.mkdtemp(prefix="mv-sender-", dir="/dev/shm")
output = work + "/mxl/mv"
failed = []


def http(path, port=WEB, method="GET", body=None):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, headers={"Content-Type": "application/json"},
                                     data=None if body is None else json.dumps(body).encode())
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=5) as reply:
            return reply.status, reply.read().decode(errors="replace")
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode()
    except OSError:
        return 0, "{}"


def get(path, port=WEB):
    return json.loads(http(path, port)[1])


def wait_for(check, seconds):
    start = time.monotonic()
    while time.monotonic() - start < seconds:
        if check():
            return time.monotonic() - start
        time.sleep(0.02)
    return None


def expect(what, ok, detail=""):
    print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f": {detail}"), flush=True)
    if not ok:
        failed.append(what)


def start():
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=work + "/mxl", MV_OUTPUT_DOMAIN_DIR=output, MV_STATE_DIR=work + "/config",
               MV_BACKEND=os.environ.get("MV_BACKEND", "cpu"), MV_MAX_INPUTS="2", MV_OUTPUTS="2", MV_OUTPUT_FORMAT="192x108p50",
               MV_ACTIVE_LAYOUT="1", MV_AUDIO_CHANNELS="2", NMOS_ENABLE="true", NMOS_REGISTRY_ADDRESS="", NMOS_PORT=str(NMOS),
               NMOS_SEED="sender-enable", TSL_ENABLE="false", WEB_PORT=str(WEB), MXL_CLEANUP_ON_EXIT="false")
    mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
    if wait_for(lambda: http("/readyz")[0] == 200, 15) is None:
        expect("ready after the start", False, http("/readyz"))
    return mv


def stop(mv):
    mv.send_signal(signal.SIGTERM)
    return mv.wait(15)


def senders():
    return {item["label"]: item for item in get("/x-nmos/node/v1.3/senders", NMOS)}


def patch(label, enable):
    return http(f"/x-nmos/connection/v1.2/single/senders/{senders()[label]['id']}/staged", NMOS, "PATCH",
                {"master_enable": enable, "activation": {"mode": "activate_immediate"}})[0]


def on_disk(flow):
    return os.path.exists(f"{output}/{flow}.mxl-flow/data")


def metric(name):
    for line in http("/metrics")[1].splitlines():
        if line.startswith(f"mxl_multiviewer_{name} "):
            return float(line.split()[-1])
    return None


def differences(off):
    """What does not say that exactly the senders in `off` are off."""
    found = []
    status = {f"MV Out {item['index']}": item for item in get("/api/v1/outputs")["outputs"]}
    items = senders()
    if len(items) != 4:
        found.append(f"{len(items)} senders")
    for label, item in items.items():
        want = label not in off
        head, kind = label.rsplit(" ", 1)
        active, staged = (get(f"/x-nmos/connection/v1.2/single/senders/{item['id']}/{name}", NMOS) for name in ("active", "staged"))
        flow = active["transport_params"][0]["mxl_flow_id"]
        said = {"active": active["master_enable"], "staged": staged["master_enable"], "IS-04": item["subscription"]["active"], "disk": on_disk(flow),
                "status": status[head].get(kind.lower() + "_enabled"), "metric": metric(f'sender_enabled{{sender="{label}"}}') == 1}
        wrong = [name for name, value in said.items() if value is not want]
        if wrong or item["flow_id"] != flow or status[head][kind.lower() + "_flow_id"] != flow:
            found.append(f"{label} should be {want}: {said}, flows {item['flow_id']} {flow}")
        if get(f"/x-nmos/node/v1.3/flows/{flow}", NMOS).get("id") != flow:
            found.append(f"{label}: the flow is not in NMOS")
    return found


def agree(when, off):
    wait_for(lambda: not differences(off), 1)
    expect(when, not differences(off), differences(off))
    expect(f"{when}: ready", http("/readyz")[0] == 200, http("/readyz"))


def picture(flow, width=192):
    return subprocess.run([SAMPLE, "--domain", output, "--flow", flow, "--x", "96", "--y", "40", "--width", str(width)],
                          capture_output=True, text=True, check=False).returncode == 0


def main():
    mv = start()
    video, audio, second = "MV Out 1 Video", "MV Out 1 Audio", "MV Out 2 Video"
    try:
        agree("at the start every sender is on", [])
        flow = senders()[video]["flow_id"]

        # Two MXL readers have the flow open while it is switched off: both inputs show output 1.
        domain = get("/api/v1/outputs")["outputs"][0]["domain_id"]
        for receiver in get("/api/v1/info")["receivers"]:
            http(f"/x-nmos/connection/v1.2/single/receivers/{receiver['video']}/staged", NMOS, "PATCH",
                 {"sender_id": None, "master_enable": True, "activation": {"mode": "activate_immediate"},
                  "transport_params": [{"mxl_domain_id": domain, "mxl_flow_id": flow}]})

        def readers(state):
            return all(item["video"]["state"] == state for item in get("/api/v1/inputs")["inputs"])

        expect("two readers have the flow", wait_for(lambda: readers("running"), 5) is not None, get("/api/v1/inputs"))
        expect("PATCH false", patch(video, False) == 200)
        with open(work + "/mv.log") as text:
            expect("the log names the sender and the client", any("sender_disabled" in line and video in line and "127.0.0.1" in line for line in text))
        agree("video 1 off, the others go on", [video])
        frames = get("/api/v1/outputs")["outputs"]
        time.sleep(1)
        later = get("/api/v1/outputs")["outputs"]
        expect("only output 1 stops counting frames", later[0]["frames"] == frames[0]["frames"] and later[1]["frames"] >= frames[1]["frames"] + 40,
               f"{frames} {later}")
        expect("the preview of output 1 goes on", http("/preview.jpg?head=1")[0] == 200)
        expect("both readers see no signal", wait_for(lambda: not any(item["video"]["state"] == "running" for item in get("/api/v1/inputs")["inputs"]), 3) is not None)
        expect("PATCH false again", patch(video, False) == 200)
        agree("off twice", [video])
        begin = time.monotonic()
        patch(video, True)
        first = wait_for(lambda: on_disk(flow) and get("/api/v1/outputs")["outputs"][0]["frames"] > later[0]["frames"], 3)
        expect("the first grain within 1 s", first is not None and time.monotonic() - begin < 1, f"{time.monotonic() - begin:.2f} s")
        agree("on again, the same flow id", [])
        expect("the flow is the same and has a picture", senders()[video]["flow_id"] == flow and picture(flow))
        expect("both readers are back", wait_for(lambda: readers("running"), 3) is not None, get("/api/v1/inputs"))

        patch(audio, False)
        patch(second, False)
        agree("audio 1 and video 2 off", [audio, second])
        http("/api/v1/outputs/1", method="PUT", body={"format": "320x180p25"})
        http("/api/v1/outputs/2", method="PUT", body={"format": "320x180p25"})
        time.sleep(1)
        agree("a new format while off", [audio, second])

        expect("exit 143", stop(mv) == 143, mv.returncode)
        mv = start()
        agree("off after a restart", [audio, second])
        patch(audio, True)
        patch(second, True)
        agree("on after the restart", [])
        expect("output 2 has a picture", picture(senders()[second]["flow_id"]))
        stop(mv)
        mv = start()
        agree("on after another restart", [])
        stop(mv)
    finally:
        if mv.poll() is None:
            mv.kill()
            mv.wait()
        log.close()
        if failed:
            with open(work + "/mv.log") as text:
                print("".join(text.readlines()[-20:]), file=sys.stderr)
        print("test files left in " + work)
    print(f"failed: {len(failed)}" if failed else "sender enable: ok")
    return 1 if failed else 0


log = open(work + "/mv.log", "w")
sys.exit(main())
