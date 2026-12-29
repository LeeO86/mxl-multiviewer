#!/usr/bin/env python3
"""Readiness against the registry, and IS-04 and IS-05 that say the same.

usage: nmos_state.py <mxl-multiviewer> [ignored ...]

/readyz: 503 with a reason until the node was registered once, 200 from then on, also while the registry
is away (nmos_registered false, nmos_registry_up 0) and after it came back empty. Then the output format
changes: flow, source and sender on IS-04, the sender on IS-05 and the flow on disk must agree. The same
ids come back after a restart. A state volume that hangs during an activation does not stop an output.
"""

import json
import os
import signal
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

BIN = sys.argv[1]
WEB = int(os.environ.get("NMOS_STATE_WEB_PORT", "18150"))
NMOS, REGISTRY = WEB + 1000, WEB + 2000
HERE = os.path.dirname(os.path.abspath(__file__))
work = tempfile.mkdtemp(prefix="mv-nmos-", dir="/dev/shm")
root = work + "/mxl"
failed = []


def http(path, port=WEB, method="GET", body=None):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, headers={"Content-Type": "application/json"},
                                     data=None if body is None else json.dumps(body).encode())
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=5) as reply:
            return reply.status, reply.read().decode()
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode()
    except OSError:
        return 0, ""


def node(path):
    return json.loads(http("/x-nmos/node/v1.3/" + path, NMOS)[1])


def connection(path):
    return json.loads(http("/x-nmos/connection/v1.2/single/" + path, NMOS)[1])


def wait_for(check, seconds):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        if check():
            return True
        time.sleep(0.1)
    return False


def expect(what, ok, detail=""):
    print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f": {detail}"))
    sys.stdout.flush()
    if not ok:
        failed.append(what)


def start_registry():
    return subprocess.Popen([sys.executable, HERE + "/fake_registry.py", str(REGISTRY)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def start(log):
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=root, MV_OUTPUT_DOMAIN_DIR=root + "/mv", MV_STATE_DIR=work + "/config", MV_BACKEND="cpu",
               MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT="192x108p50", MV_ACTIVE_LAYOUT="1", MV_AUDIO_CHANNELS="2", NMOS_ENABLE="true",
               NMOS_REGISTRY_ADDRESS="127.0.0.1", NMOS_REGISTRY_PORT=str(REGISTRY), NMOS_PORT=str(NMOS), NMOS_SEED="nmos-state",
               NMOS_TAGS='{"urn:x-example:site":["a","b"]}', TSL_ENABLE="false", WEB_PORT=str(WEB), MXL_CLEANUP_ON_EXIT="true")
    return subprocess.Popen([BIN], env=env, stdout=log, stderr=log)


def metric(name):
    for line in http("/metrics")[1].splitlines():
        if line.startswith("mxl_multiviewer_" + name + " "):
            return float(line.split()[-1])
    return None


def output_frames():
    return sum(float(line.split()[-1]) for line in http("/metrics")[1].splitlines() if line.startswith("mxl_multiviewer_output_frames_total"))


def ids():
    return {kind: sorted(item["id"] for item in node(kind)) for kind in ("devices", "sources", "flows", "senders", "receivers")} | {"node": node("self")["id"]}


def agree(when, raster, rate):
    """One video sender: IS-04 flow, source and sender, IS-05 and the flow on disk."""
    sender = next(item for item in node("senders") if item["label"] == "MV Out 1 Video")
    active, staged = (connection(f"senders/{sender['id']}/{name}") for name in ("active", "staged"))
    params = active["transport_params"][0]
    allowed = connection(f"senders/{sender['id']}/constraints")[0]
    flow = params["mxl_flow_id"]
    expect(f"{when}: IS-04 sender names the active flow", sender["flow_id"] == flow, f"{sender['flow_id']} != {flow}")
    expect(f"{when}: IS-05 staged and constraints name it", staged["transport_params"][0]["mxl_flow_id"] == flow and allowed["mxl_flow_id"].get("enum") == [flow],
           f"{staged['transport_params'][0]}, {allowed}")
    video = [item for item in node("flows") if item["format"] == "urn:x-nmos:format:video"]
    expect(f"{when}: one IS-04 video flow, with the new format",
           [item["id"] for item in video] == [flow] and (video[0]["frame_width"], video[0]["frame_height"]) == raster and video[0]["grain_rate"]["numerator"] == rate,
           [(item["id"], item["frame_width"], item["frame_height"], item["grain_rate"]) for item in video])
    source = next(item for item in node("sources") if item["id"] == video[0]["source_id"])
    expect(f"{when}: IS-04 source has the rate", source["grain_rate"]["numerator"] == rate, source["grain_rate"])
    with open(f"{root}/mv/{flow}.mxl-flow/flow_def.json") as text:
        disk = json.load(text)
    expect(f"{when}: the flow on disk", (disk["frame_width"], disk["frame_height"], disk["grain_rate"]["numerator"]) == (*raster, rate), disk)
    return sender["id"], flow


def main():
    os.makedirs(root)
    log = open(work + "/mv.log", "w")
    registry = None
    mv = start(log)
    try:
        expect("starts without a registry", wait_for(lambda: http("/livez")[0] == 200, 10))
        time.sleep(2)
        status, body = http("/readyz")
        expect("not ready before the first registration, with the reason", status == 503 and json.loads(body).get("nmos") is False
               and json.loads(body).get("output_flows") is True, f"{status} {body}")
        registry = start_registry()
        expect("ready once registered", wait_for(lambda: http("/readyz")[0] == 200, 30), http("/readyz"))
        expect("nmos_registered true", json.loads(http("/readyz")[1]).get("nmos_registered") is True, http("/readyz"))

        registry.kill()
        registry.wait()
        expect("nmos_registry_up goes to 0", wait_for(lambda: metric("nmos_registry_up") == 0, 10))
        status, body = http("/readyz")
        expect("stays ready while the registry is away", status == 200 and json.loads(body).get("nmos_registered") is False, f"{status} {body}")
        registry = start_registry()
        expect("registers again with an empty registry", wait_for(lambda: metric("nmos_registry_up") == 1, 40))

        tag = "urn:x-example:site"
        expect("NMOS_TAGS on node and device", node("self")["tags"].get(tag) == ["a", "b"] and node("devices")[0]["tags"].get(tag) == ["a", "b"])
        for sender in node("senders"):
            active = connection(f"senders/{sender['id']}/active")
            expect(f"{sender['label']}: active on IS-04 and IS-05", sender["subscription"]["active"] is True and active["master_enable"] is True,
                   f"{sender['subscription']}, {active['master_enable']}")

        first = ids()
        agree("start", (192, 108), 50)
        http("/api/v1/outputs/1", method="PUT", body={"format": "320x180p25"})
        wait_for(lambda: json.loads(http("/api/v1/outputs")[1])["outputs"][0]["format"] == "320x180p25", 5)
        time.sleep(1)
        sender, flow = agree("new format", (320, 180), 25)
        expect("the registry has the new flow", wait_for(lambda: json.loads(http(f"/x-nmos/query/v1.3/senders/{sender}", REGISTRY + 1)[1] or "{}").get("flow_id") == flow, 10))
        http("/api/v1/outputs/1", method="PUT", body={"format": "192x108p50"})
        time.sleep(1)
        agree("back again", (192, 108), 50)
        for sender in node("senders"):
            before = connection(f"senders/{sender['id']}/active")["transport_params"]
            for value, enable in ((None, False), (None, True), ("auto", False), ("auto", True)):
                status, _ = http(f"/x-nmos/connection/v1.2/single/senders/{sender['id']}/staged", NMOS, "PATCH",
                                 {"master_enable": enable, "activation": {"mode": "activate_immediate"},
                                  "transport_params": [{"mxl_domain_id": value, "mxl_flow_id": value}]})
                after = connection(f"senders/{sender['id']}/active")
                expect(f"{sender['label']}: {json.dumps(value)} is the flow it writes, master_enable {enable}",
                       status == 200 and (after["master_enable"], after["transport_params"]) == (enable, before), f"{status} {before} -> {after}")

        receiver = next(item["id"] for item in node("receivers") if item["format"] == "urn:x-nmos:format:video")
        for enable in (True, False):
            http(f"/x-nmos/connection/v1.2/single/receivers/{receiver}/staged", NMOS, "PATCH",
                 {"sender_id": None, "master_enable": enable, "activation": {"mode": "activate_immediate"},
                  "transport_params": [{"mxl_domain_id": "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "mxl_flow_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"}]})
            time.sleep(1)
            seen = node(f"receivers/{receiver}")["subscription"]["active"], connection(f"receivers/{receiver}/active")["master_enable"]
            expect(f"receiver without a sender id, master_enable {enable}: IS-04 and IS-05 agree", seen == (enable, enable), seen)

        # The write of routes.json waits in open() until somebody reads the FIFO; the activation waits with it.
        fifo = work + "/config/routes.json.tmp"
        os.mkfifo(fifo)
        activation = threading.Thread(target=http, args=(f"/x-nmos/connection/v1.2/single/receivers/{receiver}/staged", NMOS, "PATCH",
                                                         {"master_enable": True, "activation": {"mode": "activate_immediate"}}))
        activation.start()
        time.sleep(1)
        http("/api/v1/outputs/1", method="PUT", body={"format": "320x180p25"})
        time.sleep(2)
        frames = output_frames()
        time.sleep(1)
        expect("a new format while the state volume hangs: the output goes on", output_frames() > frames + 10, f"{frames} -> {output_frames()}")
        os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)  # does not wait when nobody writes; stays open to the end
        activation.join()
        time.sleep(1)
        agree("after the hang", (320, 180), 25)

        mv.send_signal(signal.SIGTERM)
        expect("exit 143 after SIGTERM", mv.wait(15) == 143, mv.returncode)
        mv = start(log)
        wait_for(lambda: http("/readyz")[0] == 200, 30)
        again = ids()
        expect("the same ids after a restart", again == first, f"{first} -> {again}")
        mv.send_signal(signal.SIGTERM)
        mv.wait(15)
    finally:
        for process in (mv, registry):
            if process is not None and process.poll() is None:
                process.kill()
                process.wait()
        log.close()
        if failed:
            with open(work + "/mv.log") as text:
                print("".join(text.readlines()[-20:]), file=sys.stderr)
        print("test files left in " + work)
    if failed:
        print(f"failed: {len(failed)}")
        return 1
    print("nmos state: ok")
    return 0


sys.exit(main())
