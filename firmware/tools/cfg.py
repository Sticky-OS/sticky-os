#!/usr/bin/env python3
"""Talk the setup protocol (docs/protocol.md) to a board over USB.

    cfg.py info                          the board's info answer
    cfg.py set key=value [key=value...]  set, then commit (the board restarts)
    cfg.py set-secret key                ask for the value without echo, then set + commit

The port is opened without touching DTR/RTS (no reset). PORT=... picks it.
"""
import getpass, glob, json, os, sys, time
import serial


def open_port():
    p = os.environ.get("PORT") or next(iter(sorted(glob.glob("/dev/cu.usbmodem*"))), None)
    if not p:
        sys.exit("no board found; set PORT=/dev/...")
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = p, 115200, 0.2
    s.dtr = s.rts = False
    s.open()
    return s


_id = 0


def call(s, op, timeout=10, **kw):
    global _id
    _id += 1
    msg = dict(id=_id, op=op, **kw)
    s.write(("@cfg " + json.dumps(msg) + "\n").encode())
    end, buf = time.time() + timeout, b""
    while time.time() < end:
        buf += s.read(4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.decode("utf-8", "replace").strip()
            if line.startswith("@cfg "):
                try:
                    a = json.loads(line[5:])
                except ValueError:
                    continue
                if a.get("id") == _id:
                    return a
    sys.exit(f"no answer to {op}")


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    s = open_port()
    cmd = sys.argv[1]
    if cmd == "info":
        print(json.dumps(call(s, "info"), indent=1))
        return
    if cmd == "set-secret":
        key = sys.argv[2]
        pairs = [(key, getpass.getpass(f"{key}: ").strip())]
    elif cmd == "set":
        pairs = [a.split("=", 1) for a in sys.argv[2:]]
    else:
        sys.exit(__doc__)
    for k, v in pairs:
        a = call(s, "set", key=k, value=v)
        if not a.get("ok", True) or a.get("error"):
            sys.exit(f"{k}: {a.get('error', a)}")
        print(f"{k}: staged")
    a = call(s, "commit", timeout=20)
    print("commit:", "ok, the board restarts" if a.get("changed", True) else "nothing changed")


main()
