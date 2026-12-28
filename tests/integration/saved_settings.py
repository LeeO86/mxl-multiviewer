#!/usr/bin/env python3
"""A setting saved over the API is used after a restart, without MV_CONFIG_FILE, and never keeps the UI away.

Also: the config.json of 1.5.0 and older is put aside, an import does not take over the ids of another instance,
and a saved value that makes the start impossible is ignored, named and kept in the file.

usage: saved_settings.py <mxl-multiviewer> [ignored ...]
"""

import json
import os
import signal
import socket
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


def call(path, body=None, method="PUT"):
    data = None if body is None else json.dumps(body).encode()
    request = urllib.request.Request(f"http://127.0.0.1:{WEB}{path}", data, {"Content-Type": "application/json"},
                                     method="GET" if body is None else method)
    with opener.open(request, timeout=5) as reply:
        return json.loads(reply.read())


def run(step, name="a", **settings):
    env = dict(os.environ, MXL_DOMAIN_SCAN_PATH=work + "/mxl", MV_OUTPUT_DOMAIN_DIR=f"{work}/mxl/{name}", MV_STATE_DIR=f"{work}/{name}",
               MV_BACKEND="cpu", NMOS_ENABLE="false", TSL_ENABLE="false", WEB_PORT=str(WEB), HOST_ID="host-" + name)
    for key, value in settings.items():
        env.pop(key, None)
        if value is not None:
            env[key] = value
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


def expect(what, ok, detail=""):
    print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f": {detail}"), flush=True)
    if not ok:
        failed.append(what)


def attempt(what, step, **settings):
    """The start itself is part of the check."""
    try:
        run(step, **settings)
    except OSError as error:
        expect(what, False, f"no answer from the UI: {error}")


def in_use(what, hold, output_format):
    seen = (call("/api/v1/info")["hold_ms"], call("/api/v1/outputs")["outputs"][0]["format"])
    expect(what, seen == (hold, output_format), seen)


def config():
    return call("/api/v1/config")


def ignored():
    return {item["key"]: (item["value"], item["error"]) for item in config().get("ignored", [])}


def logged(event, *words):
    with open(work + "/log") as text:
        return any(f'"{event}"' in line and all(word in line for word in words) for line in text)


os.makedirs(work + "/mxl")
run(lambda: call("/api/v1/config", {"MV_HOLD_MS": "4321", "MV_OUTPUT_FORMAT": "320x180p25"}))
attempt("a restart", lambda: in_use("saved settings after a restart", 4321, "320x180p25"))
expect("the log names the settings from the file", logged("settings_from_file", "/a/settings.json", "MV_HOLD_MS"))
attempt("a restart", lambda: in_use("the environment wins", 700, "320x180p25"), MV_HOLD_MS="700")


# The file of 1.5.0, which it wrote and never used.
os.makedirs(work + "/old")
with open(work + "/old/config.json", "w") as out:
    json.dump({"MV_HOLD_MS": "4321", "MV_AUDIO_FOLLOW": "8", "NMOS_SEED": "another"}, out)
attempt("a start with an old file", lambda: in_use("an old file is not used", 1000, "1920x1080p50"), name="old", MV_MAX_INPUTS="4")
expect("the old file is kept under another name", os.listdir(work + "/old").count("config.json.old") == 1 and
       not os.path.exists(work + "/old/config.json") and logged("old_settings_put_aside", "config.json.old"), os.listdir(work + "/old"))

# Saved when there were 16 inputs; then the environment allows 4.
run(lambda: call("/api/v1/config", {"MV_AUDIO_FOLLOW": "8", "MV_HOLD_MS": "2222"}), name="b")


def follow():
    in_use("the other saved settings count", 2222, "1920x1080p50")
    expect("the bad value is shown", ignored().get("MV_AUDIO_FOLLOW", ("",))[0] == "8", config().get("ignored"))
    call("/api/v1/config", {"MV_HOLD_MS": "3333"})


attempt("a saved value that the environment makes invalid", follow, name="b", MV_MAX_INPUTS="4")
expect("the log names the file and the setting", logged("saved_setting_ignored", "/b/settings.json", "MV_AUDIO_FOLLOW"))
attempt("a restart", lambda: expect("the value is still there with 16 inputs", not ignored() and call("/api/v1/config/export")["settings"]["MV_AUDIO_FOLLOW"] == "8"
                                    and call("/api/v1/info")["hold_ms"] == 3333, ignored()), name="b")
run(lambda: call("/api/v1/config", {"MV_AUDIO_FOLLOW": "2"}), name="b", MV_MAX_INPUTS="4")
attempt("a restart", lambda: expect("repaired in the UI", not ignored(), ignored()), name="b", MV_MAX_INPUTS="4")

# Values that are valid, but with which the start ends.
taken = socket.create_server(("", 0))
os.makedirs(work + "/mxl/foreign")
with open(work + "/mxl/foreign/domain_def.json", "w") as out:
    json.dump({"id": "cccccccc-cccc-4ccc-8ccc-cccccccccccc"}, out)
bad = {"TSL_TCP_PORT": str(taken.getsockname()[1]), "MV_OUTPUT_DOMAIN_ID": "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"}
run(lambda: call("/api/v1/config", bad), name="c")
attempt("a port in use and the id of another domain", lambda: expect("both are shown", set(ignored()) == set(bad), ignored()), name="c", TSL_ENABLE="true",
        MV_OUTPUT_DOMAIN_DIR=work + "/mxl/foreign")
taken.close()

# The default port is taken, which is the reason for the saved one, and another saved value is bad.
try:
    default = socket.create_server(("", 8110))
except OSError:
    default = None  # taken by another program: the same case
os.makedirs(work + "/h")
with open(work + "/h/settings.json", "w") as out:
    json.dump({"WEB_PORT": str(WEB), "MV_AUDIO_FOLLOW": "8", "MV_HOLD_MS": "2222", "FROM_A_LATER_VERSION": "1"}, out)


def rescued():
    in_use("the saved port and the other good value count", 2222, "1920x1080p50")
    expect("only the bad ones are ignored", set(ignored()) == {"MV_AUDIO_FOLLOW", "FROM_A_LATER_VERSION"}, ignored())
    call("/api/v1/config", {"FROM_A_LATER_VERSION": None})
    expect("an unknown one can be removed", set(ignored()) == {"MV_AUDIO_FOLLOW"}, ignored())


attempt("the default port is taken", rescued, name="h", WEB_PORT=None, MV_MAX_INPUTS="4")
if default:
    default.close()

os.makedirs(work + "/i")
with open(work + "/i/settings.json", "w") as out:
    out.write('{"MV_HOLD_MS": "2222",')


def unreadable():
    expect("a file that is no JSON is shown", set(ignored()) == {"settings.json"}, ignored())
    call("/api/v1/config", {"MV_HOLD_MS": "3333"})
    expect("a save clears it", not ignored(), ignored())


attempt("a file that is no JSON", unreadable, name="i")
expect("it is kept under another name", os.path.exists(work + "/i/settings.json.broken"), os.listdir(work + "/i"))
attempt("a restart", lambda: in_use("the new file counts", 3333, "1920x1080p50"), name="i")


# The export of A in B.
def ids():
    until = time.monotonic() + 5
    while not call("/api/v1/outputs")["outputs"][0]["video_flow_id"] and time.monotonic() < until:
        time.sleep(0.1)
    return call("/api/v1/info")["receivers"][0]["video"], call("/api/v1/outputs")["outputs"][0]["video_flow_id"]


def move(document):
    before.append(ids())
    answer = call("/api/v1/config/import", document, "POST")
    expect("the import names what it leaves out", {"HOST_ID", "NMOS_SEED"} <= set(answer.get("skipped_identity", [])), answer)


exported, before, after = [], [], []
run(lambda: (call("/api/v1/config", {"MV_HOLD_MS": "5555"}), exported.extend([call("/api/v1/config/export"), ids()])), name="e")
run(lambda: move(exported[0]), name="g", HOST_ID=None)
attempt("a restart after the import", lambda: (after.append(ids()), in_use("the imported settings count", 5555, "1920x1080p50")), name="g", HOST_ID=None)
expect("B keeps its own ids", after and after[0] == before[0] != exported[1], (before, after, exported[1]))

print("test files left in", work)
print("saved settings:", f"FAILED ({len(failed)})" if failed else "ok")
sys.exit(1 if failed else 0)
