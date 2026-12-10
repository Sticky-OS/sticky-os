#!/usr/bin/env python3
# /// script
# requires-python = ">=3.8"
# dependencies = ["pyserial>=3.4", "paho-mqtt>=1.6"]
# ///
"""Send this computer's usage to a Sticky OS board, once a minute, for its Usage app
(apps/usage): through your MQTT broker, over the USB cable, or both.

    sticky-usage --broker mqtts://broker.example:8883 --user me     publish to a broker
                                 (the board reads it there: its MQTT broker settings must name the
                                 same one). The password is asked for, or comes from the environment
                                 (STICKY_USAGE_PASSWORD). --ca file.pem: your own CA's certificate.
    sticky-usage                 with nothing saved: only to a board on this computer's USB
    sticky-usage --name studio   this computer's name on the board's pager and in the topic
                                 (a-z, 0-9, _ and -; default: its host name)
    sticky-usage --once          measure, send once, say what happened
    sticky-usage --print         only print the message, send nothing
    sticky-usage --every 30      another interval, in seconds
    sticky-usage --no-usb        never use the cable
    sticky-usage --save          keep the options given (broker, user, password, ca, name, every,
                                 no-usb) in ~/.config/sticky-usage/config.json, readable by you only
    sticky-usage --install       --save, and start by itself from now on: at login (macOS, a
                                 LaunchAgent) or at boot (Linux, a systemd user service that lingers)
    sticky-usage --uninstall     stop that
    sticky-usage --forget        take this computer off the broker (its screen leaves the board)
    sticky-usage --status        whether it is set to start by itself, and its last lines

It keeps the last 30 days of its own numbers, a sample a minute, in one file of a fixed size
(~/.config/sticky-usage/history.bin, 432 KB, never more), and sends the board the last hour, day,
week and 30 days from it. Nothing else is needed for that: no database, no other service.

The message is retained on the broker under sticky/app/usage/<name>; the board shows a screen
for each computer it finds there. PORT=/dev/cu.usbmodem... picks the cable's port (default: the
first one there is); it is opened for each message and closed again, so the setup app can use it
in between. Needs pyserial and paho-mqtt (pipx, uv and pip install them with this). macOS and Linux.
"""
import getpass
import glob
import json
import os
import platform
import plistlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import time

MAC = platform.system() == "Darwin"


def run(*cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=10).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def gb(n):
    return f"{n / 1e9:.0f}" if n >= 100e9 else f"{n / 1e9:.1f}"


_cpu_last = None


def cpu_percent():
    """Busy share of all cores since the last call (the first call: over one second)."""
    global _cpu_last
    if MAC:  # top's second sample is over the second it waited
        m = re.findall(r"CPU usage:.*?([\d.]+)% idle", run("top", "-l", "2", "-n", "0", "-s", "1"))
        return round(100 - float(m[-1])) if m else None
    def read():
        v = [int(x) for x in open("/proc/stat").readline().split()[1:8]]
        return sum(v), v[3] + v[4]
    try:
        if _cpu_last is None:
            _cpu_last = read()
            time.sleep(1)
        total, idle = read()
        dt, di = total - _cpu_last[0], idle - _cpu_last[1]
        _cpu_last = (total, idle)
        return round(100 * (dt - di) / dt) if dt > 0 else None
    except (OSError, ValueError, IndexError):
        return None


def memory():
    """(used, total) bytes: what apps hold, not the file cache."""
    try:
        if MAC:
            total = int(run("sysctl", "-n", "hw.memsize"))
            vm = run("vm_stat")
            page = int(re.search(r"page size of (\d+)", vm).group(1))
            n = lambda k: int(re.search(rf"{k}:\s+(\d+)", vm).group(1)) * page
            used = n("Pages wired down") + n("Pages occupied by compressor") + n("Anonymous pages") - n("Pages purgeable")
            return min(used, total), total
        kv = {l.split(":")[0]: int(l.split()[1]) * 1024 for l in open("/proc/meminfo") if len(l.split()) > 1}
        return kv["MemTotal"] - kv["MemAvailable"], kv["MemTotal"]
    except (OSError, ValueError, AttributeError, KeyError):
        return None


def battery():
    """(percent, state) or None on a computer without one."""
    if MAC:
        m = re.search(r"(\d+)%;\s*([a-z ]+);", run("pmset", "-g", "batt"))
        return (int(m.group(1)), m.group(2).strip()) if m else None
    for d in glob.glob("/sys/class/power_supply/BAT*"):
        try:
            return int(open(d + "/capacity").read()), open(d + "/status").read().strip().lower()
        except (OSError, ValueError):
            pass
    return None


def uptime():
    try:
        if MAC:
            boot = int(re.search(r"sec = (\d+)", run("sysctl", "-n", "kern.boottime")).group(1))
            s = time.time() - boot
        else:
            s = float(open("/proc/uptime").read().split()[0])
    except (OSError, ValueError, AttributeError):
        return None
    d, h, m = int(s // 86400), int(s % 86400 // 3600), int(s % 3600 // 60)
    return f"{d}d {h}h" if d else f"{h}h {m}m"


HISTORY = os.path.join(os.path.expanduser("~/.config/sticky-usage"), "history.bin")
ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
# The spans the board can show: letter, points, minutes a point.
SPANS = (("h", 60, 1), ("d", 96, 15), ("w", 84, 120), ("m", 90, 480))


class History:
    """The last 30 days of each row's percent, a sample a minute, in one file of a fixed size
    (432 KB): a ring of 43,200 minutes, so it never grows and nothing older than 30 days is kept.
    Each slot is the minute it holds (so an old lap isn't read as new) and a byte a row (255: none).
    """
    KEEP = 30 * 24 * 60
    ROWS = 6
    LABEL = 24
    MAGIC = b"STKU1\n"
    HEAD = 160
    SLOT = 4 + ROWS
    SIZE = HEAD + KEEP * SLOT

    def __init__(self, path=HISTORY):
        self.path = path
        try:
            data = open(path, "rb").read()
        except OSError:
            data = b""
        if len(data) != self.SIZE or not data.startswith(self.MAGIC):  # none yet, or not ours: start again
            data = self.MAGIC + bytes(self.HEAD - len(self.MAGIC)) + (b"\0\0\0\0" + b"\xff" * self.ROWS) * self.KEEP
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
            os.chmod(path, 0o600)
        self.data = bytearray(data)
        raw = self.data[len(self.MAGIC):len(self.MAGIC) + self.ROWS * self.LABEL]
        self.labels = [raw[i * self.LABEL:(i + 1) * self.LABEL].rstrip(b"\0").decode("utf-8", "ignore") for i in range(self.ROWS)]

    def column(self, label, add=False):
        """Where a row's samples are kept; a new row takes a free column, if one is left."""
        key = label.encode()[:self.LABEL].decode("utf-8", "ignore")
        if key in self.labels:
            return self.labels.index(key)
        if not add or "" not in self.labels or not key:
            return None
        c = self.labels.index("")
        self.labels[c] = key
        at = len(self.MAGIC) + c * self.LABEL
        self.data[at:at + self.LABEL] = key.encode().ljust(self.LABEL, b"\0")
        self._write(at, self.LABEL)
        return c

    def _write(self, at, n):
        try:
            with open(self.path, "r+b") as f:
                f.seek(at)
                f.write(self.data[at:at + n])
        except OSError:
            pass  # a full or read-only disk: the numbers still go out, from memory

    def record(self, minute, percents):
        """This minute's percents ({label: 0..100}); a second call in the same minute replaces the first."""
        at = self.HEAD + (minute % self.KEEP) * self.SLOT
        values = bytearray(b"\xff" * self.ROWS)
        if struct.unpack_from("<I", self.data, at)[0] == minute:
            values[:] = self.data[at + 4:at + self.SLOT]
        for label, pct in percents.items():
            c = self.column(label, add=True)
            if c is not None:
                values[c] = max(0, min(100, int(pct)))
        struct.pack_into("<I", self.data, at, minute)
        self.data[at + 4:at + self.SLOT] = values
        self._write(at, self.SLOT)

    def series(self, label, now, points, width):
        """(averages, maxima) of the last points x width minutes up to `now`, oldest first; None: no sample."""
        c = self.column(label)
        avg, top = [None] * points, [None] * points
        if c is None or points * width > self.KEEP:
            return avg, top
        for j in range(points):
            first = now - (points - j) * width + 1
            got = []
            for minute in range(first, first + width):
                if minute < 0:
                    continue
                at = self.HEAD + (minute % self.KEEP) * self.SLOT
                if struct.unpack_from("<I", self.data, at)[0] == minute and self.data[at + 4 + c] != 255:
                    got.append(self.data[at + 4 + c])
            if got:
                avg[j], top[j] = round(sum(got) / len(got)), max(got)
        return avg, top


def encode(values):
    """A character a point: 0..100 as 0..63 in ALPHABET, '.' for none."""
    return "".join("." if v is None else ALPHABET[round(max(0, min(100, v)) * 63 / 100)] for v in values)


def history_lines(history, rows, now, room):
    """The @ lines for the rows that have a percent, first rows first, as many whole rows as fit in `room` bytes."""
    out = []
    for i, row in enumerate(rows):
        label, _, pct = row.split("|")
        if pct == "-" or history.column(label) is None:
            continue
        lines = []
        for letter, points, width in SPANS:
            avg, top = history.series(label, now, points, width)
            lines.append(f"@{letter}|{i}|{encode(avg)}" + ("" if width == 1 else f"|{encode(top)}"))
        block = "\n".join(lines) + "\n"
        if len(block.encode()) > room:
            break
        room -= len(block.encode())
        out.append(block)
    return "".join(out)


def message(given=None, history=None, now=None):
    """The Usage app's text: title|time|when (UTC seconds), then label|value|percent rows ("-": no
    bar), then, with a history, the rows' last hour, day, week and 30 days (@h, @d, @w, @m lines:
    the row's number, then a character a point, averages and, but for the hour, maxima). At most 4096 bytes.
    The history gets this minute's percents first."""
    now = int(time.time() if now is None else now)
    name = socket.gethostname().split(".")[0]
    if MAC:
        name = run("scutil", "--get", "ComputerName").strip() or name
    name = given or name
    rows = []
    c = cpu_percent()
    if c is not None:
        rows.append(f"CPU|{c}%|{c}")
    m = memory()
    if m:
        rows.append(f"Memory|{gb(m[0])} / {gb(m[1])} GB|{round(100 * m[0] / m[1])}")
    try:
        d = shutil.disk_usage("/System/Volumes/Data" if MAC and os.path.isdir("/System/Volumes/Data") else "/")
        rows.append(f"Disk|{gb(d.total - d.free)} / {gb(d.total)} GB|{round(100 * (d.total - d.free) / d.total)}")
    except OSError:
        pass
    b = battery()
    if b:
        rows.append(f"Battery|{b[0]}%, {b[1]}|{b[0]}")
    try:
        rows.append("Load|" + " ".join(f"{x:.2f}" for x in os.getloadavg()) + "|-")
    except OSError:
        pass
    u = uptime()
    if u:
        rows.append(f"Uptime|{u}|-")
    clean = lambda s: s.replace("|", "/").replace("\n", " ")
    text = f"{clean(name)[:36]}|{time.strftime('%H:%M', time.localtime(now))}|{now}\n" + "\n".join(rows) + "\n"
    text = text.encode()[:1024].decode(errors="ignore")
    if history is not None:
        history.record(now // 60, {r.split("|")[0]: int(r.split("|")[2]) for r in rows if r.split("|")[2] != "-"})
        text += history_lines(history, rows, now // 60, 4096 - len(text.encode()))
    return text


def find_port():
    return os.environ.get("PORT") or next(iter(sorted(
        glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/cu.wchusbserial*") + glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*"))), None)


CONFIG = os.path.expanduser("~/.config/sticky-usage/config.json")
KEYS = ("broker", "user", "password", "ca", "name", "every", "no_usb")


def machine_name(given=None):
    """This computer's channel: a-z, 0-9, _ and -, up to 31."""
    name = re.sub(r"[^a-z0-9_-]+", "-", (given or socket.gethostname().split(".")[0]).lower()).strip("-")[:31]
    return name or "computer"


def options(args):
    """The saved options, then the environment's password, then the command line's."""
    o = {}
    try:
        o.update({k: v for k, v in json.load(open(CONFIG)).items() if k in KEYS})
    except (OSError, ValueError):
        pass
    if os.environ.get("STICKY_USAGE_PASSWORD"):
        o["password"] = os.environ["STICKY_USAGE_PASSWORD"]
    for k in ("broker", "user", "ca", "name", "every"):
        if "--" + k in args:
            i = args.index("--" + k)
            if i + 1 >= len(args):
                sys.exit(f"--{k} needs a value")
            o[k] = int(args[i + 1]) if k == "every" else args[i + 1]
    if "--no-usb" in args:
        o["no_usb"] = True
    if o.get("ca"):
        o["ca"] = os.path.abspath(os.path.expanduser(o["ca"]))
    if o.get("broker") and o.get("user") and not o.get("password") and sys.stdin.isatty():
        o["password"] = getpass.getpass(f"MQTT password for {o['user']}: ")
    return o


def save(o):
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    fd = os.open(CONFIG, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)  # the password is in it
    with os.fdopen(fd, "w") as f:
        json.dump({k: o[k] for k in KEYS if k in o}, f, indent=1)
    os.chmod(CONFIG, 0o600)


def publish(o, text):
    """The message, retained, under sticky/app/usage/<name> ("" takes it away); None, or why not."""
    import ssl
    from urllib.parse import urlparse
    import paho.mqtt.client as mqtt
    u = urlparse(o["broker"] if "://" in o["broker"] else "mqtts://" + o["broker"])
    secure = u.scheme in ("mqtts", "ssl", "tls")
    if u.scheme not in ("mqtts", "ssl", "tls", "mqtt", "tcp") or not u.hostname:
        return f"{o['broker']}: write it as mqtts://host:8883 (or mqtt://host:1883, not encrypted)"
    name = machine_name(o.get("name"))
    try:
        try:
            c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"sticky-usage-{name}")  # paho 2
        except AttributeError:
            c = mqtt.Client(client_id=f"sticky-usage-{name}")  # paho 1
        if o.get("user"):
            c.username_pw_set(o["user"], o.get("password") or None)
        if secure:
            c.tls_set(ca_certs=o.get("ca") or None, tls_version=ssl.PROTOCOL_TLS_CLIENT)
        said = []
        c.on_connect = lambda *a: said.append(a[3] if len(a) > 3 else None)  # the broker's answer to the login
        socket.setdefaulttimeout(15)
        c.connect(u.hostname, u.port or (8883 if secure else 1883), keepalive=30)
        c.loop_start()
        try:
            end = time.time() + 15
            while not said and time.time() < end:
                time.sleep(0.05)
            if not said:
                return f"broker {u.hostname}: no answer"
            code = said[0]
            if getattr(code, "is_failure", False) or (isinstance(code, int) and code != 0):
                return f"broker {u.hostname}: {code if not isinstance(code, int) else mqtt.connack_string(code)}"
            info = c.publish(f"sticky/app/usage/{name}", text, qos=1, retain=True)
            info.wait_for_publish(15)
            if not info.is_published():
                return f"broker {u.hostname}: the message wasn't taken"
        finally:
            c.disconnect()
            c.loop_stop()
    except Exception as e:  # the network, TLS: said the same way
        return f"broker {u.hostname}: {e}"
    finally:
        socket.setdefaulttimeout(None)
    return None


def send(text, app="usage", channel=""):
    """One app_data request; the board's answer as a dict, or a string saying why not."""
    import serial  # pyserial
    port = find_port()
    if not port:
        return "no board on USB"
    try:
        # Opened as it comes (DTR and RTS both on): on this board that doesn't reset it;
        # turning them off one after the other does.
        with serial.Serial(port, 115200, timeout=0.2) as s:
            s.reset_input_buffer()
            req = {"id": int(time.time()) % 100000, "op": "app_data", "app": app, "data": text, "channel": channel}
            s.write(b"@cfg " + json.dumps(req).encode() + b"\n")
            end, buf = time.time() + 5, b""
            while time.time() < end:
                buf += s.read(4096)
                for line in buf.split(b"\n")[:-1]:
                    if line.startswith(b"@cfg "):
                        try:
                            a = json.loads(line[5:])
                        except ValueError:
                            continue
                        if a.get("id") == req["id"]:
                            return a
                buf = buf[buf.rfind(b"\n") + 1:]
            return "the board didn't answer"
    except (OSError, serial.SerialException) as e:
        return f"{port}: {e}"


LABEL = "space.sticky-os.usage"
PLIST = os.path.expanduser(f"~/Library/LaunchAgents/{LABEL}.plist")
UNIT = os.path.expanduser("~/.config/systemd/user/sticky-usage.service")
LOG = os.path.expanduser("~/Library/Logs/sticky-usage.log")


def autostart(what):
    """--install, --uninstall, --status: this very script, with this very Python, started by the system."""
    cmd = [sys.executable, os.path.abspath(__file__)]
    if MAC:
        domain = f"gui/{os.getuid()}"
        if what == "status":
            on = subprocess.run(["launchctl", "print", f"{domain}/{LABEL}"], capture_output=True, text=True)
            state = re.search(r"state = (\w+)", on.stdout)
            print(f"starts at login, now {state.group(1) if state else '?'}" if on.returncode == 0 else "not installed")
            if on.returncode == 0 and os.path.exists(LOG):
                print("".join(open(LOG).readlines()[-5:]), end="")
            return 0
        subprocess.run(["launchctl", "bootout", f"{domain}/{LABEL}"], capture_output=True)
        if what == "uninstall":
            if os.path.exists(PLIST):
                os.remove(PLIST)
            print("removed: it no longer starts by itself")
            return 0
        os.makedirs(os.path.dirname(PLIST), exist_ok=True)
        with open(PLIST, "wb") as f:
            plistlib.dump({"Label": LABEL, "ProgramArguments": cmd, "RunAtLoad": True, "KeepAlive": True,
                           "ProcessType": "Background", "ThrottleInterval": 30,
                           "StandardOutPath": LOG, "StandardErrorPath": LOG}, f)
        r = subprocess.run(["launchctl", "bootstrap", domain, PLIST], capture_output=True, text=True)
        if r.returncode:
            sys.exit(f"launchctl: {r.stderr.strip() or r.returncode}")
        print(f"installed: running now, and at every login ({PLIST}); its log is {LOG}")
        return 0
    if not shutil.which("systemctl"):
        sys.exit("no systemd here: start sticky-usage from your own startup scripts")
    ctl = lambda *a: subprocess.run(["systemctl", "--user", *a], capture_output=True, text=True)
    if what == "status":
        print(ctl("is-enabled", "sticky-usage").stdout.strip() or "not installed", ctl("is-active", "sticky-usage").stdout.strip())
        return 0
    if what == "uninstall":
        ctl("disable", "--now", "sticky-usage")
        if os.path.exists(UNIT):
            os.remove(UNIT)
        ctl("daemon-reload")
        print("removed: it no longer starts by itself")
        return 0
    os.makedirs(os.path.dirname(UNIT), exist_ok=True)
    quoted = " ".join('"' + c.replace('"', '\\"') + '"' for c in cmd)
    open(UNIT, "w").write("[Unit]\nDescription=Sticky OS Usage: this computer's usage to the board on USB\n\n"
                          f"[Service]\nExecStart={quoted}\nRestart=always\nRestartSec=30\n\n[Install]\nWantedBy=default.target\n")
    ctl("daemon-reload")
    r = ctl("enable", "--now", "sticky-usage")
    if r.returncode:
        sys.exit(f"systemctl: {r.stderr.strip()}")
    # Without this a user service starts at login, not at boot.
    linger = subprocess.run(["loginctl", "enable-linger", os.environ.get("USER", "")], capture_output=True).returncode == 0
    print(f"installed: running now, and at every {'boot' if linger else 'login'} ({UNIT}); journalctl --user -u sticky-usage shows its log")
    return 0


_history = None


def once(o):
    """Measure and send, every way that is set; what happened, and whether any way worked."""
    global _history
    if _history is None:
        _history = History()
    text, notes, ok = message(o.get("name"), _history), [], False
    if o.get("broker"):
        why = publish(o, text)
        notes.append(why or f"published to {o['broker'].split('@')[-1]}")
        ok |= not why
    if not o.get("no_usb") and (find_port() or not o.get("broker")):
        a = send(text, channel=machine_name(o.get("name")))
        if isinstance(a, dict) and a.get("ok"):
            notes.append("sent over USB" + ("" if a.get("open") else " (open Usage on the board to see it)"))
            ok = True
        else:
            notes.append("USB: " + (str(a.get("error", a)) if isinstance(a, dict) else a))
    if not notes:
        notes.append("nowhere to send: give --broker, or leave the cable on")
    return "; ".join(notes), ok


def main():
    args = sys.argv[1:]
    known = {"--once", "--print", "--no-usb", "--save", "--install", "--uninstall", "--forget", "--status"}
    valued = {"--broker", "--user", "--ca", "--name", "--every"}
    skip = False
    for a in args:
        if skip:
            skip = False
        elif a in valued:
            skip = True
        elif a not in known:
            sys.exit(f"{a}: not an option\n" + __doc__)
    for what in ("uninstall", "status"):
        if "--" + what in args:
            return autostart(what)
    o = options(args)
    if "--print" in args:
        return print(message(o.get("name")), end="")
    if "--forget" in args:
        if not o.get("broker"):
            sys.exit("no broker set")
        why = publish(o, "")
        print(why or f"taken off the broker: sticky/app/usage/{machine_name(o.get('name'))}")
        return 1 if why else 0
    if "--save" in args or "--install" in args:
        save(o)
        print(f"saved {CONFIG}")
    if "--install" in args:
        return autostart("install")
    if "--once" in args:
        note, ok = once(o)
        print(note)
        return 0 if ok else 1
    if "--save" in args:
        return 0
    last = None
    while True:
        started = time.time()
        note, _ = once(o)
        if note != last:  # say a state once, not every minute
            print(time.strftime("%H:%M"), note, flush=True)
            last = note
        time.sleep(max(1, int(o.get("every", 60)) - (time.time() - started)))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        pass
