#!/usr/bin/env python3
"""Install a built, signed package (apps/dist/<id>) on a board over its USB cable,
as the setup app does: app_begin, each file in chunks, app_install.

    apps/tools/install.py apps/dist/sysmon

PORT=/dev/cu.usbmodem... picks the port. The board opens only packages signed with
the key its firmware carries, so a package signed with a test key needs a test build.
"""
import base64
import glob
import hashlib
import json
import os
import sys
import time

import serial  # pyserial


def ask(s, n, **req):
    req["id"] = n
    s.reset_input_buffer()
    s.write(b"@cfg " + json.dumps(req).encode() + b"\n")
    end, buf = time.time() + 30, b""
    while time.time() < end:
        buf += s.read(4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            if line.startswith(b"@cfg "):
                try:
                    a = json.loads(line[5:])
                except ValueError:
                    continue
                if a.get("id") == n:
                    if not a.get("ok"):
                        sys.exit(f"{req['op']}: {a.get('error', a)}")
                    return a
    sys.exit(f"{req['op']}: the board didn't answer")


def install(s, pkg):
    app = json.load(open(os.path.join(pkg, "manifest.json")))["id"]
    files = sorted(os.path.relpath(os.path.join(r, n), pkg) for r, _, names in os.walk(pkg) for n in names)
    for need in ("manifest.json", "manifest.sig", "app.elf"):
        if need not in files:
            sys.exit(f"{pkg}: no {need} (build it with apps/sdk/build.sh, sign it with apps/tools/sign.py)")
    n = 1
    chunk = ask(s, n, op="app_begin", app=app, size=sum(os.path.getsize(os.path.join(pkg, f)) for f in files))["chunk"]
    for f in files:
        data = open(os.path.join(pkg, f), "rb").read()
        n += 1
        a = ask(s, n, op="app_file", path=f.replace(os.sep, "/"), size=len(data), sha256=hashlib.sha256(data).hexdigest())
        while not a.get("done"):
            at = a["next"]
            n += 1
            a = ask(s, n, op="app_chunk", offset=at, data=base64.b64encode(data[at:at + chunk]).decode())
    a = ask(s, n + 1, op="app_install", app=app)["app"]
    print(f"installed {a['name']} {a['version']} on the {a['where']}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    port = os.environ.get("PORT") or next(iter(sorted(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*"))), None)
    if not port:
        sys.exit("no board found; set PORT=/dev/...")
    with serial.Serial(port, 115200, timeout=0.2) as s:  # opened as it comes: that doesn't reset this board
        install(s, sys.argv[1])
