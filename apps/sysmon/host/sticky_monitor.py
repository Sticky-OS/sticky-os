#!/usr/bin/env python3
# /// script
# requires-python = ">=3.8"
# dependencies = ["pyserial>=3.4", "paho-mqtt>=1.6"]
# ///
"""Send this computer's CPU, GPU, memory, disk and battery to a Sticky OS board,
once a minute, for its System Monitor app: over the USB cable, through your
own MQTT broker, or both.

Usage: sticky-monitor [options]

With no options it sends to a board on this computer's USB cable, until stopped.

Where to send
  --broker URL    Publish to your MQTT broker (mqtts://broker.example:8883).
                  The board's MQTT broker settings must name the same one.
  --user NAME     The broker's user. The password is asked for, or read from
                  STICKY_MONITOR_PASSWORD.
  --ca FILE       Your own CA's certificate, for a broker that has one.
  --no-broker     Forget the saved broker, its user and its password.
  --no-usb        Never use the cable.
  --usb           Use the cable again.

What to send
  --name NAME     This computer's name on the board and in the topic
                  (a-z, 0-9, _ and -). Default: its host name.
  --every SECS    Seconds between messages, 10 or more. Default: 60. Above 60
                  leaves gaps in the last hour's graph.

Run it
  --once          Measure, send once and say what happened.
  --print         Print the message and send nothing.
  --save          Keep the options given, readable by you only, in
                  ~/.config/sticky-monitor/config.json.
  --install       --save, and start by itself from now on: at login on macOS,
                  at boot on Linux.
  --status        Say whether it is set to start by itself.
  --uninstall     Stop starting by itself. The saved options, the history and
                  the broker's copy stay.
  --forget        Take this computer off the broker: its screen leaves the
                  board.
  -h, --help      Show this help.

Examples
  sticky-monitor --install
  sticky-monitor --broker mqtts://broker.example:8883 --user me --install
  sticky-monitor --once

Rows: CPU, memory, disk, load and uptime everywhere. GPU where the computer
says how busy it is (Macs, Nvidia, AMD). Temperature on Linux and on Apple
silicon Macs. Battery on a computer that has one.

History: the last 30 days, a sample a minute, are kept in one fixed-size file,
~/.config/sticky-monitor/history.bin (432 KB). No database or other service.

Broker: the message is retained under sticky/app/sysmon/<name>, and the board
shows a screen for each computer it finds there.

USB: the port is opened for each message and closed again, so the setup app can
use it in between. STICKY_MONITOR_PORT=/dev/cu.usbmodem... picks the port.

Setup guide: https://stickyos.org/monitor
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
    def read():
        if MAC:  # the kernel's tick counters (user, system, idle, nice): no program to run
            import ctypes
            import ctypes.util
            lib = ctypes.CDLL(ctypes.util.find_library("c"))
            lib.mach_host_self.restype = ctypes.c_uint
            buf, n = (ctypes.c_uint * 4)(), ctypes.c_uint(4)
            if lib.host_statistics(lib.mach_host_self(), 3, buf, ctypes.byref(n)):
                raise OSError("host_statistics")
            return sum(buf), buf[2]
        v = [int(x) for x in open("/proc/stat").readline().split()[1:9]]  # with steal
        return sum(v), v[3] + v[4]
    try:
        if _cpu_last is None:
            _cpu_last = read()
            time.sleep(1)
        total, idle = read()
        wrap = 2 ** 32 if MAC else 2 ** 64  # macOS counts in 32 bits
        dt, di = (total - _cpu_last[0]) % wrap, (idle - _cpu_last[1]) % wrap
        _cpu_last = (total, idle)
        return max(0, min(100, round(100 * (dt - di) / dt))) if dt > 0 else None
    except (OSError, ValueError, IndexError, AttributeError, TypeError):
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


def gpu():
    """How busy the graphics processor is, 0..100, at this moment (the busiest, with several); None
    where there is none to ask: Apple silicon and other Macs through ioreg, Nvidia through
    nvidia-smi, AMD and some others through the kernel's gpu_busy_percent."""
    found = []
    try:
        if MAC:
            found = re.findall(r'"Device Utilization %"\s*=\s*(\d+)', run("ioreg", "-r", "-d", "1", "-w", "0", "-c", "IOAccelerator"))
        else:
            for f in glob.glob("/sys/class/drm/card*/device/gpu_busy_percent"):
                try:
                    found.append(open(f).read().strip())
                except OSError:
                    pass
            if shutil.which("nvidia-smi"):
                found += run("nvidia-smi", "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits").split()
        found = [int(x) for x in found if x.isdigit()]
    except (OSError, ValueError):
        return None
    return max(0, min(100, max(found))) if found else None


def mac_temperature():
    """The hottest of an Apple silicon Mac's processor sensors ("tdie", else any), in degrees
    Celsius, or None: the sensors macOS shows any program through IOKit's HID event system. No
    administrator rights, no other program. An Intel Mac has none there."""
    import ctypes
    import ctypes.util
    V, I32, I64 = ctypes.c_void_p, ctypes.c_int32, ctypes.c_int64
    cf, io = ctypes.CDLL(ctypes.util.find_library("CoreFoundation")), ctypes.CDLL(ctypes.util.find_library("IOKit"))
    for lib, name, res, args in (
            (cf, "CFStringCreateWithCString", V, [V, ctypes.c_char_p, ctypes.c_uint32]),
            (cf, "CFNumberCreate", V, [V, ctypes.c_long, V]),
            (cf, "CFDictionaryCreate", V, [V, ctypes.POINTER(V), ctypes.POINTER(V), ctypes.c_long, V, V]),
            (cf, "CFArrayGetCount", ctypes.c_long, [V]), (cf, "CFArrayGetValueAtIndex", V, [V, ctypes.c_long]),
            (cf, "CFStringGetCString", ctypes.c_bool, [V, ctypes.c_char_p, ctypes.c_long, ctypes.c_uint32]),
            (cf, "CFRelease", None, [V]),
            (io, "IOHIDEventSystemClientCreate", V, [V]), (io, "IOHIDEventSystemClientSetMatching", I32, [V, V]),
            (io, "IOHIDEventSystemClientCopyServices", V, [V]), (io, "IOHIDServiceClientCopyProperty", V, [V, V]),
            (io, "IOHIDServiceClientCopyEvent", V, [V, I64, I32, I64]),
            (io, "IOHIDEventGetFloatValue", ctypes.c_double, [V, I32])):
        f = getattr(lib, name)
        f.restype, f.argtypes = res, args
    made = []
    def keep(x):
        made.append(x)
        return x
    text = lambda t: keep(cf.CFStringCreateWithCString(None, t.encode(), 0x08000100))  # UTF-8
    number = lambda n: keep(cf.CFNumberCreate(None, 3, ctypes.byref(I32(n))))  # a 32-bit integer
    try:
        keys, vals = (V * 2)(text("PrimaryUsagePage"), text("PrimaryUsage")), (V * 2)(number(0xFF00), number(5))  # temperature sensors
        match = keep(cf.CFDictionaryCreate(None, keys, vals, 2, ctypes.addressof(V.in_dll(cf, "kCFTypeDictionaryKeyCallBacks")),
                                           ctypes.addressof(V.in_dll(cf, "kCFTypeDictionaryValueCallBacks"))))
        client = keep(io.IOHIDEventSystemClientCreate(None))
        if not match or not client:
            return None
        io.IOHIDEventSystemClientSetMatching(client, match)
        services = keep(io.IOHIDEventSystemClientCopyServices(client))
        product, die, others = text("Product"), [], []
        for i in range(cf.CFArrayGetCount(services) if services else 0):
            service = cf.CFArrayGetValueAtIndex(services, i)
            event = keep(io.IOHIDServiceClientCopyEvent(service, 15, 0, 0))  # 15: a temperature event
            if not event:
                continue
            v = io.IOHIDEventGetFloatValue(event, 15 << 16)
            if not 1 <= v <= 125:  # a sensor that isn't fitted reads far below zero
                continue
            name, buf = keep(io.IOHIDServiceClientCopyProperty(service, product)), ctypes.create_string_buffer(128)
            if name:
                cf.CFStringGetCString(name, buf, 128, 0x08000100)
            (die if b"tdie" in buf.value.lower() else others).append(v)
        return round(max(die or others)) if die or others else None
    finally:
        for x in reversed(made):
            if x:
                cf.CFRelease(x)


def temperature():
    """The processor's temperature in whole degrees Celsius, or None. Linux: the kernel's own
    sensors (hwmon, then the thermal zones). macOS: an Apple silicon Mac's own sensors."""
    if MAC:  # in a process of its own: the system's calls keep a little memory each time, and this runs for months
        out = run(sys.executable, os.path.abspath(__file__), "--temperature").strip()
        return int(out) if out.isdigit() else None
    def read(f):
        try:
            v = int(open(f).read().strip()) / 1000
            return v if 1 <= v <= 125 else None
        except (OSError, ValueError):
            return None
    def name(f):
        try:
            return open(f).read().strip().lower()
        except OSError:
            return ""
    cpu = ("coretemp", "k10temp", "zenpower", "cpu_thermal", "cpu-thermal", "soc_thermal", "x86_pkg_temp", "acpitz")
    for names in (cpu, None):  # the processor's own sensor first, then the hottest of whatever there is
        got = [read(t) for d in sorted(glob.glob("/sys/class/hwmon/hwmon*"))
               if names is None or name(d + "/name") in names for t in glob.glob(d + "/temp*_input")]
        got += [read(d + "/temp") for d in sorted(glob.glob("/sys/class/thermal/thermal_zone*"))
                if names is None or name(d + "/type") in names]
        got = [v for v in got if v is not None]
        if got:
            return round(max(got))
    return None


def battery():
    """(percent, state) or None on a computer without one."""
    if MAC:
        m = re.search(r"(\d+)%;\s*([A-Za-z ]+);", run("pmset", "-g", "batt"))  # also "AC attached"
        return (int(m.group(1)), m.group(2).strip().lower()) if m else None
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


HISTORY = os.path.join(os.path.expanduser("~/.config/sticky-monitor"), "history.bin")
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
            with open(path, "rb") as f:
                data = f.read()
        except OSError:
            data = b""
        if len(data) != self.SIZE or not data.startswith(self.MAGIC):  # none yet, or not ours: start again
            other = bool(data)
            data = self.MAGIC + bytes(self.HEAD - len(self.MAGIC)) + (b"\0\0\0\0" + b"\xff" * self.ROWS) * self.KEEP
            try:
                os.makedirs(os.path.dirname(path), exist_ok=True)
                if other:
                    os.replace(path, path + ".old")  # another version's, or damaged: kept once, not destroyed
                fd = os.open(path + ".tmp", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
                with os.fdopen(fd, "wb") as f:
                    f.write(data)
                os.replace(path + ".tmp", path)
            except OSError:
                pass  # nowhere to write: the history lives in memory, until this stops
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
        """This minute's percents ({label: 0..100}); of several calls in the same minute the highest is kept."""
        at = self.HEAD + (minute % self.KEEP) * self.SLOT
        values = bytearray(b"\xff" * self.ROWS)
        if struct.unpack_from("<I", self.data, at)[0] == minute:
            values[:] = self.data[at + 4:at + self.SLOT]
        for label, pct in percents.items():
            c = self.column(label, add=True)
            if c is not None:
                v = max(0, min(100, int(pct)))
                values[c] = v if values[c] == 255 else max(values[c], v)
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


def row_parts(row):
    """A row's label and percent ("-": none): label|value|percent, with or without a |key after."""
    f = row.split("|")
    if len(f) >= 4 and re.fullmatch(r"\d+|-", f[-2]) and re.fullmatch(r"[a-z]+", f[-1]):
        return f[0], f[-2]
    return f[0], f[-1] if re.fullmatch(r"\d+|-", f[-1]) else "-"


def history_lines(history, rows, now, room):
    """The @ lines for the rows that have a percent, first rows first, as many whole rows as fit in `room` bytes."""
    out = []
    for i, row in enumerate(rows):
        label, pct = row_parts(row)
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
    """The System Monitor app's text: title|time|when (UTC seconds), then label|value|percent rows ("-": no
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
        rows.append(f"CPU|{c}%|{c}|cpu")
    v = gpu()
    if v is not None:
        rows.append(f"GPU|{v}%|{v}|gpu")
    m = memory()
    if m:
        g = lambda n: f"{n / 2 ** 30:.1f}"  # memory is sold in powers of two: a 16 GB computer reads 16
        rows.append(f"Memory|{g(m[0])} / {g(m[1])} GB|{round(100 * m[0] / m[1])}|mem")
    try:
        d = shutil.disk_usage("/System/Volumes/Data" if MAC and os.path.isdir("/System/Volumes/Data") else "/")
        rows.append(f"Disk|{gb(d.total - d.free)} / {gb(d.total)} GB|{round(100 * (d.total - d.free) / d.total)}|disk")
    except (OSError, ZeroDivisionError):
        pass
    b = battery()
    if b:
        rows.append(f"Battery|{b[0]}%, {re.sub(r'[^A-Za-z ]', ' ', b[1])[:24]}|{max(0, min(100, b[0]))}|batt")
    t = temperature()
    if t is not None:
        rows.append(f"Temp|{t} C|-|temp")  # no degree sign: the board's fonts have none
    try:
        rows.append("Load|" + " ".join(f"{x:.2f}" for x in os.getloadavg()) + "|-|load")
    except OSError:
        pass
    u = uptime()
    if u:
        rows.append(f"Uptime|{u}|-|up")
    clean = lambda s: re.sub(r"[\x00-\x1f]", " ", s.replace("|", "/")).encode()[:39].decode(errors="ignore")  # the app's 39 bytes
    text = f"{clean(name)}|{time.strftime('%H:%M', time.localtime(now))}|{now}\n" + "\n".join(rows) + "\n"
    text = text.encode()[:1024].decode(errors="ignore")
    if history is not None:
        history.record(now // 60, {l: int(p) for l, p in map(row_parts, rows) if p != "-"})
        text += history_lines(history, rows, now // 60, 4096 - len(text.encode()))
    return text


def find_port():
    """The board's serial port: STICKY_MONITOR_PORT, or the first USB serial device with the board's kind of
    chip (WCH, as on the reTerminal Sticky, or Espressif's own USB). Other serial devices are left alone."""
    if os.environ.get("STICKY_MONITOR_PORT"):
        return os.environ["STICKY_MONITOR_PORT"]
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    ports = sorted(p.device for p in list_ports.comports() if p.vid in (0x1A86, 0x303A))
    on_mac = [p for p in ports if p.startswith("/dev/cu.")]  # macOS lists each twice: cu. is the one to open
    return next(iter(on_mac or ports), None)


CONFIG = os.path.expanduser("~/.config/sticky-monitor/config.json")
KEYS = ("broker", "user", "password", "ca", "name", "every", "no_usb")


def machine_name(given=None):
    """This computer's channel: a-z, 0-9, _ and -, up to 31."""
    name = re.sub(r"[^a-z0-9_-]+", "-", (given or socket.gethostname().split(".")[0]).lower()).strip("-")[:31]
    return name or "computer"


def options(args):
    """The saved options, then the environment's password, then the command line's."""
    o = {}
    try:
        with open(CONFIG) as f:
            c = json.load(f)
        o.update({k: v for k, v in (c if isinstance(c, dict) else {}).items()
                  if k in KEYS and isinstance(v, bool if k == "no_usb" else int if k == "every" else str)})
    except (OSError, ValueError):
        pass
    if os.environ.get("STICKY_MONITOR_PASSWORD"):
        o["password"] = os.environ["STICKY_MONITOR_PASSWORD"]
    for k in ("broker", "user", "ca", "name", "every"):
        if "--" + k in args:
            i = args.index("--" + k)
            if i + 1 >= len(args):
                sys.exit(f"--{k} needs a value")
            if args[i + 1].startswith("--"):
                sys.exit(f"--{k} needs a value, not {args[i + 1]}")
            o[k] = args[i + 1]
    if "every" in o:
        try:
            o["every"] = max(10, int(o["every"]))
        except (TypeError, ValueError):
            sys.exit(f"--every {o['every']}: a number of seconds, 10 or more")
    if "@" in (o.get("broker") or ""):
        sys.exit("--broker: the host and port only; the user goes in --user, and the password is asked for")
    if "--no-usb" in args:
        o["no_usb"] = True
    if "--usb" in args:
        o.pop("no_usb", None)
    if "--no-broker" in args:
        for k in ("broker", "user", "password", "ca"):
            o.pop(k, None)
    if o.get("ca"):
        o["ca"] = os.path.abspath(os.path.expanduser(o["ca"]))
    if o.get("broker") and o.get("user") and not o.get("password") and sys.stdin.isatty() and "--print" not in args:
        o["password"] = getpass.getpass(f"MQTT password for {o['user']}: ")
    return o


def save(o):
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    fd = os.open(CONFIG, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)  # the password is in it
    os.fchmod(fd, 0o600)  # one that was there, readable by others: closed before anything is written
    with os.fdopen(fd, "w") as f:
        json.dump({k: o[k] for k in KEYS if k in o}, f, indent=1)


def publish(o, text):
    """The message, retained, under sticky/app/sysmon/<name> ("" takes it away); None, or why not."""
    import ssl
    from urllib.parse import urlparse
    try:
        import paho.mqtt.client as mqtt
    except ImportError:
        return "paho-mqtt isn't installed (pip install paho-mqtt)"
    u = urlparse(o["broker"] if "://" in o["broker"] else "mqtts://" + o["broker"])
    secure = u.scheme in ("mqtts", "ssl", "tls")
    if u.scheme not in ("mqtts", "ssl", "tls", "mqtt", "tcp") or not u.hostname:
        return f"{o['broker']}: write it as mqtts://host:8883 (or mqtt://host:1883, not encrypted)"
    name = machine_name(o.get("name"))
    try:
        try:
            c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"sticky-monitor-{name}")  # paho 2
        except AttributeError:
            c = mqtt.Client(client_id=f"sticky-monitor-{name}")  # paho 1
        if o.get("user"):
            c.username_pw_set(o["user"], o.get("password") or None)
        if secure:
            c.tls_set(ca_certs=o.get("ca") or None, tls_version=ssl.PROTOCOL_TLS_CLIENT)
        said = []
        c.on_connect = lambda *a: said.append(a[3] if len(a) > 3 else None)  # the broker's answer to the login
        socket.setdefaulttimeout(15)
        c.connect_timeout = 10  # also the TLS handshake's: a broker that says nothing doesn't cost the minute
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
            info = c.publish(f"sticky/app/sysmon/{name}", text, qos=1, retain=True)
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


def send(text, app="sysmon", channel=""):
    """One app_data request; the board's answer as a dict, or a string saying why not."""
    try:
        import serial  # pyserial
    except ImportError:
        return "pyserial isn't installed (pip install pyserial)"
    port = find_port()
    if not port:
        return "no board on USB"
    try:
        # Opened as it comes (DTR and RTS both on): on this board that doesn't reset it;
        # turning them off one after the other does.
        with serial.Serial(port, 115200, timeout=0.2) as s:
            s.reset_input_buffer()
            req = {"id": int(time.time()) % 100000, "op": "app_data", "app": app, "data": text, "channel": channel}
            s.write(b"@cfg " + json.dumps(req, ensure_ascii=False).encode() + b"\n")  # as it is: the board's line is 6 KB
            end, buf = time.time() + 5, b""
            while time.time() < end:
                buf += s.read(4096)
                for line in buf.split(b"\n")[:-1]:
                    if line.startswith(b"@cfg "):
                        try:
                            a = json.loads(line[5:])
                        except ValueError:
                            continue
                        if isinstance(a, dict) and a.get("id") == req["id"]:
                            return a
                buf = buf[buf.rfind(b"\n") + 1:]
            return "the board didn't answer"
    except (OSError, serial.SerialException) as e:
        return f"{port}: {e}"


LABEL = "org.stickyos.monitor"
PLIST = os.path.expanduser(f"~/Library/LaunchAgents/{LABEL}.plist")
UNIT = os.path.expanduser("~/.config/systemd/user/sticky-monitor.service")
LOG = os.path.expanduser("~/Library/Logs/sticky-monitor.log")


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
        for _ in range(5):  # the one just taken out may still be on its way: launchd says error 5 until it is gone
            r = subprocess.run(["launchctl", "bootstrap", domain, PLIST], capture_output=True, text=True)
            if not r.returncode:
                break
            time.sleep(1)
        if r.returncode:
            sys.exit(f"launchctl: {r.stderr.strip() or r.returncode}")
        print(f"installed: running now, and at every login ({PLIST}); its log is {LOG}")
        return 0
    if not shutil.which("systemctl"):
        sys.exit("no systemd here: start sticky-monitor from your own startup scripts")
    ctl = lambda *a: subprocess.run(["systemctl", "--user", *a], capture_output=True, text=True)
    if what == "status":
        print(ctl("is-enabled", "sticky-monitor").stdout.strip() or "not installed", ctl("is-active", "sticky-monitor").stdout.strip())
        return 0
    if what == "uninstall":
        ctl("disable", "--now", "sticky-monitor")
        if os.path.exists(UNIT):
            os.remove(UNIT)
        ctl("daemon-reload")
        print("removed: it no longer starts by itself")
        return 0
    os.makedirs(os.path.dirname(UNIT), exist_ok=True)
    quoted = " ".join('"' + c.replace('"', '\\"').replace("%", "%%") + '"' for c in cmd)
    open(UNIT, "w").write("[Unit]\nDescription=Sticky OS System Monitor: this computer's numbers to the board\n\n"
                          f"[Service]\nExecStart={quoted}\nRestart=always\nRestartSec=30\n\n[Install]\nWantedBy=default.target\n")
    ctl("daemon-reload")
    r = ctl("enable", "sticky-monitor")
    if not r.returncode:
        r = ctl("restart", "sticky-monitor")  # not --now: one already running (an update) must start again
    if r.returncode:
        sys.exit(f"systemctl: {r.stderr.strip()}")
    # Without this a user service starts at login, not at boot.
    linger = subprocess.run(["loginctl", "enable-linger", getpass.getuser()], capture_output=True).returncode == 0
    print(f"installed: running now, and at every {'boot' if linger else 'login'} ({UNIT}); journalctl --user -u sticky-monitor shows its log")
    return 0


_history = None


def once(o):
    """Measure and send, every way that is set; what happened, and whether any way worked."""
    global _history
    if _history is None:
        _history = History()
    text, notes, ok = message(o.get("name"), _history), [], False
    if not o.get("no_usb") and (find_port() or not o.get("broker")):  # the cable first: a slow broker doesn't hold it up
        a = send(text, channel=machine_name(o.get("name")))
        if isinstance(a, dict) and a.get("ok"):
            notes.append("sent over USB" + ("" if a.get("open") else " (open System Monitor on the board to see it)"))
            ok = True
        else:
            notes.append("USB: " + (str(a.get("error", a)) if isinstance(a, dict) else a))
    if o.get("broker"):
        why = publish(o, text)
        notes.insert(0, why or f"published to {o['broker']}")
        ok |= not why
    if not notes:
        notes.append("nowhere to send: give --broker, or leave the cable on")
    return "; ".join(notes), ok


def main():
    args = sys.argv[1:]
    known = {"--help", "-h", "--temperature", "--usb", "--no-broker", "--once", "--print", "--no-usb", "--save", "--install", "--uninstall", "--forget", "--status"}
    valued = {"--broker", "--user", "--ca", "--name", "--every"}
    skip = False
    for a in args:
        if skip:
            skip = False
        elif a in valued:
            skip = True
        elif a not in known:
            sys.exit(f"sticky-monitor: {a} is not an option. See sticky-monitor --help")
    if "--help" in args or "-h" in args:
        return print(__doc__)
    if "--temperature" in args:  # for temperature() on a Mac, not for people: the number, or nothing
        try:
            t = mac_temperature() if MAC else temperature()
        except (OSError, ValueError, AttributeError, TypeError):
            t = None
        return print("" if t is None else t)
    for what in ("uninstall", "status"):
        if "--" + what in args:
            return autostart(what)
    o = options(args)
    if "--print" in args:
        return print(message(o.get("name"), History()), end="")  # as it would be sent, history and all
    if "--forget" in args:
        why = publish(o, "") if o.get("broker") else None
        print(why or (f"taken off the broker: sticky/app/sysmon/{machine_name(o.get('name'))}" if o.get("broker") else "no broker set"))
        if not o.get("no_usb") and find_port():  # and off a board on the cable, which has its own copy
            a = send("", channel=machine_name(o.get("name")))
            print("taken off the board on USB" if isinstance(a, dict) and a.get("ok") else f"USB: {a.get('error', a) if isinstance(a, dict) else a}")
        return 1 if why else 0
    if "--save" in args or "--install" in args:
        o["name"] = machine_name(o.get("name"))  # kept as it is now: a host name that changes later makes no second screen
        save(o)
        print(f"saved {CONFIG}")
    if "--install" in args:
        note, ok = once(o)  # tried here first, where its answer is seen
        print(("works: " if ok else "not working yet (it will keep trying): ") + note)
        return autostart("install")
    if "--once" in args:
        note, ok = once(o)
        print(note)
        return 0 if ok else 1
    if "--save" in args:
        return 0
    if o.get("broker", "").startswith(("mqtt://", "tcp://")) and o.get("password") and not re.match(
            r"\w+://(127\.|localhost|\[::1\])", o["broker"]):  # on this computer itself nothing crosses a network
        print("note: mqtt:// isn't encrypted: the password crosses the network as it is", flush=True)
    last, every, due = None, o.get("every", 60), time.time()
    while True:
        note, _ = once(o)
        if note != last:  # say a state once, not every minute
            print(time.strftime("%d %b %H:%M"), note, flush=True)
            last = note
        due = max(due + every, time.time() + 1)  # on the beat: a slow send doesn't push the next ones later
        time.sleep(due - time.time())


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        pass
