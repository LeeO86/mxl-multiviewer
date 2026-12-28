#!/usr/bin/env python3
"""A source that pauses, stops, disappears or is re-created must come back by itself.

usage: reopen.py <mxl-multiviewer> <mxl-mv-writer> <mxl-mv-sample> [case ...]

One input (video and audio of the same writer, routed by IS-05) on a full-frame layout, CPU backend
(MV_BACKEND in the environment overrides it). Every case changes the source and measures how long after
the source is back the output shows the new picture and the meter shows the level of the new sound: both
differ from the old ones, so a state that only stayed does not count. Limit: 3 s. While the source is
away the old picture must be gone after MV_HOLD_MS (1 s). The cases that replace the flow at once run
again with MV_HOLD_MS=5000: a reader must not wait for the hold time.
"""

import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request

BIN, WRITER, SAMPLE = sys.argv[1:4]
ONLY = sys.argv[4:]
LIMIT_S = 3.0
WEB = int(os.environ.get("REOPEN_WEB_PORT", "18140"))
NMOS = WEB + 1000
DOMAIN_ID = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"
OTHER_ID = "cccccccc-cccc-4ccc-8ccc-cccccccccccc"
VIDEO = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"
AUDIO = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbb2"
OTHER_VIDEO = "dddddddd-dddd-4ddd-8ddd-dddddddddddd"
OTHER_AUDIO = "dddddddd-dddd-4ddd-8ddd-ddddddddddd2"
OLD_Y, NEW_Y = 200, 700
# The sound that belongs to a picture: sample value and its level in dBFS.
SOUND = {OLD_Y: ("0.1", -20), NEW_Y: ("0.5", -6)}

work = tempfile.mkdtemp(prefix="mv-reopen-", dir="/dev/shm")
root = work + "/mxl"
# The directory name of the other domain is the beginning of this one's.
source, other, trash = root + "/cam10", root + "/cam1", work + "/trash"
# A second directory with the domain id of `source`: a mirror and its origin on one host.
twin = root + "/twin"
writers = []


def http(path, body=None, method="GET", port=WEB):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, data=body,
                                     headers={"Content-Type": "application/json"})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=5) as reply:
        return reply.read().decode()


def make_domain(path, domain_id, mirror=False):
    os.makedirs(path, exist_ok=True)
    with open(path + "/domain_def.json", "w") as out:
        json.dump({"id": domain_id, "label": "src"} | ({"x-mxl-fabrics-agent": {"mirror": True}} if mirror else {}), out)
    with open(path + "/options.json", "w") as out:
        out.write('{"urn:x-mxl:option:history_duration/v1.0":200000000}')


def write(y, *extra, domain=None, flow=VIDEO):
    args = [WRITER, "--domain", domain or source, "--flow", flow, "--y", str(y)]
    args += ["--audio-flow", AUDIO if flow == VIDEO else OTHER_AUDIO, "--audio-level", SOUND[y][0]]
    writers.append(subprocess.Popen(args + list(extra)))
    return writers[-1]


def end(writer, how=signal.SIGKILL):
    writer.send_signal(how)
    writer.wait()


def away(path):
    """Moves a directory out of the MXL root at once (the open files stay readable, as after a delete)."""
    os.makedirs(trash, exist_ok=True)
    os.rename(path, f"{trash}/{time.time_ns()}")


def flows_away():
    for flow in (VIDEO, AUDIO):
        path = f"{source}/{flow}.mxl-flow"
        if os.path.exists(path):
            away(path)


def video():
    return json.loads(http("/api/v1/inputs"))["inputs"][0]


def pixel():
    out = json.loads(http("/api/v1/outputs"))["outputs"][0]["video_flow_id"]
    result = subprocess.run([SAMPLE, "--domain", root + "/mv", "--flow", out, "--x", "96", "--y", "40", "--width", "192"],
                            capture_output=True, text=True, check=False)
    return int(result.stdout) if result.returncode == 0 else -1


def heard(y):
    state = video()
    return state["audio"]["state"] == "running" and abs(state["ppm_dbfs"][0] - SOUND[y][1]) < 3


def wait_for(check, seconds):
    start = time.monotonic()
    while time.monotonic() - start < seconds:
        if check():
            return time.monotonic() - start
        time.sleep(0.02)
    return None


def metric(name):
    total = 0.0
    for line in http("/metrics").splitlines():
        if line.startswith("mxl_multiviewer_" + name + "{") and 'input="1"' in line:
            total += float(line.rsplit(" ", 1)[1])
    return total


def patch(enable, domain_id=DOMAIN_ID, flow=VIDEO, kind="video"):
    receiver = json.loads(http("/api/v1/info"))["receivers"][0][kind]
    http(f"/x-nmos/connection/v1.2/single/receivers/{receiver}/staged", json.dumps({
        "sender_id": None, "master_enable": enable, "activation": {"mode": "activate_immediate"},
        "transport_params": [{"mxl_domain_id": domain_id, "mxl_flow_id": flow}]}).encode(), "PATCH", NMOS)


def route(enable, domain_id=DOMAIN_ID, flow=VIDEO, audio=AUDIO):
    patch(enable, domain_id, flow)
    patch(enable, domain_id, audio, "audio")


# Each case gets the running writer (picture OLD_Y) and returns once the source with NEW_Y is back.
def pause(writer):
    before = metric("input_missing_samples_total")
    writer.send_signal(signal.SIGSTOP)
    gone(5)
    writer.send_signal(signal.SIGCONT)
    if wait_for(lambda: metric("input_missing_samples_total") - before > 4 * 48000, LIMIT_S) is None:
        raise AssertionError(f"5 s without sound, but {metric('input_missing_samples_total') - before:.0f} missing samples")
    return OLD_Y


def deleted(writer):
    end(writer, signal.SIGTERM)
    flows_away()
    gone(5)
    write(NEW_Y)
    return NEW_Y


def replaced(writer, *extra):
    """A new flow at once: the head of the old one stands still."""
    end(writer)
    flows_away()
    write(NEW_Y, *extra)
    return NEW_Y


def replaced_slower(writer):
    return replaced(writer, "--rate", "25")


def replaced_raster(writer):
    return replaced(writer, "--width", "96", "--height", "54")


def replaced_interlaced(writer):
    return replaced(writer, "--rate", "25", "--interlace", "tff")


def replaced_after_invalid(writer):
    """The last grain of the old flow is invalid (flag set, no slices)."""
    end(writer)
    flows_away()
    last = write(OLD_Y, "--valid-grains", "50")
    time.sleep(2)
    return replaced(last)


def killed(writer):
    end(writer)
    gone(5)
    write(NEW_Y)
    return NEW_Y


def domain_gone(writer):
    end(writer)
    away(source)
    gone(5)
    make_domain(source, DOMAIN_ID)
    write(NEW_Y)
    return NEW_Y


def domain_gone_long(writer):
    end(writer)
    away(source)
    gone(9)
    make_domain(source, DOMAIN_ID)
    write(NEW_Y)
    return NEW_Y


def renamed(writer):
    """As a mirror is rebuilt: the new flow is complete and running before it is moved into place."""
    make_domain(work + "/next", OTHER_ID)
    write(NEW_Y, domain=work + "/next")
    time.sleep(0.5)
    end(writer)
    flows_away()
    for flow in (VIDEO, AUDIO):
        os.rename(f"{work}/next/{flow}.mxl-flow", f"{source}/{flow}.mxl-flow")
    return NEW_Y


def same_activation(writer):
    """An unchanged IS-05 activation right after the flow was replaced."""
    y = replaced(writer)
    route(True)
    return y


def off_on(writer):
    route(False)
    if wait_for(lambda: video()["video"]["state"] == "not_routed" and video()["audio"]["state"] == "not_routed", 2) is None:
        raise AssertionError("master_enable false did not stop the input")
    if wait_for(lambda: pixel() != OLD_Y, 1) is None:
        raise AssertionError("the picture stays after master_enable false")
    route(True)
    return OLD_Y


def other_domain(writer):
    """A re-route to a domain whose directory name is the beginning of the current one's."""
    make_domain(other, OTHER_ID)
    write(NEW_Y, domain=other, flow=OTHER_VIDEO)
    time.sleep(0.5)
    route(True, OTHER_ID, OTHER_VIDEO, OTHER_AUDIO)
    return NEW_Y


def moved(writer, old_is_mirror):
    """The source moves to the other directory with the same domain id; the dead flow stays in the first one."""
    make_domain(source, DOMAIN_ID, old_is_mirror)
    make_domain(twin, DOMAIN_ID, not old_is_mirror)
    end(writer)
    write(NEW_Y, domain=twin)
    return NEW_Y


def origin_to_mirror(writer):
    return moved(writer, False)


def mirror_to_origin(writer):
    return moved(writer, True)


def there_and_back(writer):
    """To the mirror and back to the origin, where the files of the first writer still are. No flow is alive in between."""
    moved(writer, False)
    if wait_for(lambda: pixel() == NEW_Y and heard(NEW_Y), LIMIT_S) is None:
        raise AssertionError("the mirror is not shown")
    end(writers[-1])
    gone(4)
    write(OLD_Y)
    return OLD_Y


def two_dead(writer):
    """Dead files in both directories: NO SIGNAL without a break, then the origin starts again."""
    make_domain(twin, DOMAIN_ID, True)
    second = write(OLD_Y, domain=twin)
    time.sleep(0.5)
    end(writer)
    end(second)
    time.sleep(2)
    until = time.monotonic() + 5
    while time.monotonic() < until:
        state = video()
        seen = state["video"]["state"], state["audio"]["state"]
        if seen != ("no_signal", "no_signal") or pixel() == OLD_Y:
            raise AssertionError(f"both flows are dead, but the states are {seen}, pixel {pixel()}")
    write(NEW_Y)
    return NEW_Y


def copied(writer):
    """Dead flow files that were copied into place: MXL calls them invalid after every open. No live sound, no reopen storm."""
    end(writer)
    for flow in (VIDEO, AUDIO):
        shutil.copytree(f"{source}/{flow}.mxl-flow", f"{work}/copy-{flow}", dirs_exist_ok=True)
    flows_away()
    for flow in (VIDEO, AUDIO):
        os.rename(f"{work}/copy-{flow}", f"{source}/{flow}.mxl-flow")
    before = metric("input_flow_reopens_total")
    gone(2)
    until = time.monotonic() + 6
    while time.monotonic() < until:
        state = video()
        if "running" in (state["video"]["state"], state["audio"]["state"]):
            raise AssertionError(f"a copy of a dead flow is shown as live: video {state['video']['state']}, audio {state['audio']['state']}")
    count = metric("input_flow_reopens_total") - before
    if count > 4:
        raise AssertionError(f"{count:.0f} reopens in 8 s")
    write(NEW_Y)
    return NEW_Y


def dead_mirror_returns(writer):
    """The reader was on the mirror and is back on the origin; then the dead files of the mirror return."""
    moved(writer, False)
    if wait_for(lambda: pixel() == NEW_Y and heard(NEW_Y), LIMIT_S) is None:
        raise AssertionError("the mirror is not shown")
    end(writers[-1])
    away(source)
    make_domain(source, DOMAIN_ID)
    write(OLD_Y)
    for flow in (VIDEO, AUDIO):
        os.rename(f"{twin}/{flow}.mxl-flow", f"{work}/dead-{flow}")
    if wait_for(lambda: pixel() == OLD_Y and heard(OLD_Y), LIMIT_S) is None:
        raise AssertionError("the origin is not shown")
    time.sleep(1)
    for flow in (VIDEO, AUDIO):
        os.rename(f"{work}/dead-{flow}", f"{twin}/{flow}.mxl-flow")
    until = time.monotonic() + 3
    while time.monotonic() < until:
        state = video()
        if (state["video"]["state"], state["audio"]["state"]) != ("running", "running") or pixel() != OLD_Y:
            raise AssertionError(f"left the live origin: video {state['video']['state']}, audio {state['audio']['state']}, pixel {pixel()}")
    return OLD_Y


def gone(seconds):
    """The source is away: after the hold time the old picture is gone and the input says so."""
    time.sleep(2)
    state, shown = video(), pixel()
    if state["video"]["state"] not in ("no_signal", "waiting") or shown == OLD_Y:
        raise AssertionError(f"source away for 2 s, but state {state['video']['state']}, pixel {shown}")
    if state["audio"]["state"] == "running":
        raise AssertionError("source away for 2 s, but audio is running")
    time.sleep(seconds - 2)


CASES = [pause, deleted, replaced, replaced_slower, replaced_raster, replaced_interlaced, replaced_after_invalid, killed,
         domain_gone, domain_gone_long, renamed, same_activation, off_on, other_domain,
         origin_to_mirror, mirror_to_origin, there_and_back, two_dead, copied, dead_mirror_returns]
AT_ONCE = [replaced, replaced_slower, replaced_raster, replaced_interlaced, replaced_after_invalid, renamed, same_activation,
           origin_to_mirror, mirror_to_origin]


def invalid_grains():
    """Every second grain is invalid: the last valid picture holds, no black in between."""
    write(OLD_Y, "--invalid-every", "2")
    if wait_for(lambda: pixel() == OLD_Y, LIMIT_S) is None:
        raise AssertionError("no picture")
    start = metric("input_missing_grains_total")
    states, pixels = set(), set()
    until = time.monotonic() + 5
    while time.monotonic() < until:
        states.add(video()["video"]["state"])
        pixels.add(pixel())
    print(f"every 2nd grain invalid: states {sorted(states)}, pixels {sorted(pixels)}, missing {metric('input_missing_grains_total') - start:.0f} in 5 s")
    if states != {"running"} or pixels != {OLD_Y}:
        raise AssertionError("the picture is not stable")


def stop_writers():
    for writer in writers:
        if writer.poll() is None:
            writer.send_signal(signal.SIGCONT)
            end(writer)
    writers.clear()


def reset():
    """The source as every case expects it: running at OLD_Y and shown."""
    stop_writers()
    for path in (source, other, twin, work + "/next"):
        if os.path.exists(path):
            away(path)
    make_domain(source, DOMAIN_ID)
    route(False)
    # Until the reader has seen this, the held picture of the last case could pass for the new source.
    if wait_for(lambda: (video()["video"]["state"], video()["audio"]["state"]) == ("not_routed", "not_routed") and pixel() != OLD_Y, 5) is None:
        raise AssertionError("the input is not off before the case")
    route(True)


def run(hold_ms, cases):
    """One multiviewer with this hold time through the cases; the names of the failed ones."""
    make_domain(source, DOMAIN_ID)
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=root, MV_OUTPUT_DOMAIN_DIR=root + "/mv", MV_STATE_DIR=work + "/config",
               MV_BACKEND=os.environ.get("MV_BACKEND", "cpu"), MV_MAX_INPUTS="1", MV_OUTPUT_FORMAT="192x108p50", MV_ACTIVE_LAYOUT="1",
               NMOS_ENABLE="true", NMOS_REGISTRY_ADDRESS="", NMOS_PORT=str(NMOS), NMOS_SEED="reopen", TSL_ENABLE="false",
               WEB_PORT=str(WEB), MXL_CLEANUP_ON_EXIT="true", MV_HOLD_MS=str(hold_ms))
    log = open(work + "/mv.log", "w")
    failed = []
    mv = subprocess.Popen([BIN], env=env, stdout=log, stderr=log)
    try:
        def alive():
            try:
                return http("/livez")
            except OSError:
                return False
        if wait_for(alive, 10) is None:
            raise AssertionError("the multiviewer did not start")
        for case in cases:
            if ONLY and case.__name__ not in ONLY:
                continue
            name = case.__name__ + (f" (hold {hold_ms} ms)" if hold_ms != 1000 else "")
            reset()
            writer = write(OLD_Y)
            try:
                if wait_for(lambda: pixel() == OLD_Y and heard(OLD_Y), 10) is None:
                    raise AssertionError("the source is not shown before the case")
                before = metric("input_missing_grains_total"), metric("input_flow_reopens_total")
                want = case(writer)
                picture = wait_for(lambda: pixel() == want and video()["video"]["state"] == "running", 12)
                if picture is None or picture > LIMIT_S:
                    raise AssertionError(f"picture back after {picture or 'more than 12'} s, state {video()['video']['state']}, pixel {pixel()}")
                sound = wait_for(lambda: heard(want), 12)
                if sound is None or picture + sound > LIMIT_S:
                    late = "more than 12" if sound is None else f"{picture + sound:.1f}"
                    raise AssertionError(f"picture back after {picture:.1f} s, audio after {late} s, state {video()['audio']['state']}, level {video()['ppm_dbfs'][0]}")
                time.sleep(0.5)
                if pixel() != want:
                    raise AssertionError("the picture did not stay")
                print(f"{name}: ok, picture {picture:.1f} s, audio {picture + sound:.1f} s, "
                      f"missing +{metric('input_missing_grains_total') - before[0]:.0f}, reopened +{metric('input_flow_reopens_total') - before[1]:.0f}")
            except AssertionError as problem:
                failed.append(name)
                print(f"{name}: FAILED, {problem}")
            sys.stdout.flush()
        if hold_ms == 1000 and (not ONLY or "invalid_grains" in ONLY):
            reset()
            try:
                invalid_grains()
            except AssertionError as problem:
                failed.append("invalid_grains")
                print(f"invalid_grains: FAILED, {problem}")
        if mv.poll() is not None:
            failed.append(f"the multiviewer ended with {mv.returncode}")
        else:
            mv.send_signal(signal.SIGTERM)
            if mv.wait(15) != 143:
                failed.append(f"exit code {mv.returncode} after SIGTERM")
    finally:
        if mv.poll() is None:
            mv.kill()
        stop_writers()
        log.close()
        if failed:
            with open(work + "/mv.log") as text:
                print("".join(text.readlines()[-30:]), file=sys.stderr)
    return failed


def main():
    failed = run(1000, CASES) + run(5000, AT_ONCE)
    print("test files left in " + work)
    if failed:
        print("failed: " + ", ".join(failed))
        return 1
    print("reopen: ok")
    return 0


sys.exit(main())
