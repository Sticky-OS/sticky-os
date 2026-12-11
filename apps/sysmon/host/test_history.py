#!/usr/bin/env python3
"""The history file and the message made from it: python3 apps/sysmon/host/test_history.py"""
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sticky_monitor as u

H = u.History
d = tempfile.mkdtemp()
path = os.path.join(d, "history.bin")
h = H(path)
assert os.path.getsize(path) == H.SIZE == 432160, os.path.getsize(path)
assert oct(os.stat(path).st_mode & 0o777) == "0o600"

# 40 days of minutes: the file doesn't grow, and nothing older than 30 days answers.
start = 30_000_000
for m in range(start, start + 40 * 1440):
    h.record(m, {"CPU": m % 101, "Memory": 50})
now = start + 40 * 1440 - 1
assert os.path.getsize(path) == H.SIZE
old = sum(1 for m in range(start, now - H.KEEP + 1)
          if int.from_bytes(h.data[H.HEAD + (m % H.KEEP) * H.SLOT:][:4], "little") == m)
assert old == 0, old
kept = sum(1 for m in range(now - H.KEEP + 1, now + 1)
           if int.from_bytes(h.data[H.HEAD + (m % H.KEEP) * H.SLOT:][:4], "little") == m)
assert kept == H.KEEP

# Averages and maxima, oldest first, the newest point ending at `now`.
avg, top = h.series("CPU", now, 60, 1)
assert avg == top == [(now - 59 + j) % 101 for j in range(60)]
avg, top = h.series("CPU", now, 96, 15)
last = [(m % 101) for m in range(now - 14, now + 1)]
assert avg[-1] == round(sum(last) / 15) and top[-1] == max(last)
avg, top = h.series("Memory", now, 90, 480)
assert avg == top == [50] * 90
assert h.series("Nothing", now, 60, 1) == ([None] * 60, [None] * 60)
assert h.series("CPU", now, 100, 1440)[0] == [None] * 100  # more than is kept: nothing, not rubbish

# The same from a fresh read of the file, and a gap (the computer was off) stays a gap.
h2 = H(path)
assert h2.labels[:2] == ["CPU", "Memory"] and h2.series("CPU", now, 60, 1) == h.series("CPU", now, 60, 1)
later = now + 600
h2.record(later, {"CPU": 7})
avg, _ = h2.series("CPU", later, 60, 1)
assert avg == [None] * 59 + [7]
avg, top = h2.series("CPU", later, 96, 15)
assert avg[-1] == 7 and avg[-2] is None and avg[0] is not None

# Rows: six at most; a seventh is not kept, and doesn't break the others.
for i in range(8):
    h2.record(later, {f"Row{i}": i})
assert h2.labels == ["CPU", "Memory", "Row0", "Row1", "Row2", "Row3"]
assert h2.column("Row5") is None and h2.series("Row3", later, 60, 1)[0][-1] == 3

# A file that isn't ours, or cut short, is started again at the right size.
open(path, "wb").write(b"junk")
assert os.path.getsize(H(path).path) == H.SIZE

# The alphabet: 0..100 in 64 steps, none as a dot; nothing JSON or the message format trips on.
assert u.encode([0, 100, None, 50]) == "A_.g" and len(u.ALPHABET) == 64
assert not set(u.ALPHABET + ".") & set('|\\"\n@')

# The message: six rows with a percent and all their spans fit in 4096 bytes; the lines are whole.
h3 = H(os.path.join(d, "three.bin"))
rows = [f"Row{i}|{i}0%|{i}0" for i in range(6)] + ["Load|1.00 2.00 3.00|-"]
for m in range(now - 100, now + 1):
    h3.record(m, {f"Row{i}": 10 * i for i in range(6)})
base = "A computer with a long name here|12:34|1796932237\n" + "\n".join(rows) + "\n"
lines = u.history_lines(h3, rows, now, 4096 - len(base))
assert len((base + lines).encode()) <= 4096, len((base + lines).encode())
got = [l.split("|") for l in lines.splitlines()]
assert len(got) == 24 and {g[0] for g in got} == {"@h", "@d", "@w", "@m"}
for g in got:
    n = {"@h": 60, "@d": 96, "@w": 84, "@m": 90}[g[0]]
    assert len(g) == (3 if g[0] == "@h" else 4) and all(len(x) == n for x in g[2:]), g[:2]
assert got[0][2][-1] == "A" and got[4][2][-1] == u.ALPHABET[round(10 * 63 / 100)]
# With little room, whole rows are left out, never a part of one.
few = u.history_lines(h3, rows, now, 1500)
assert len(few.splitlines()) == 8 and len(few.encode()) <= 1500

# A real message from this computer: the header's time, and a history line for its first row.
h4 = H(os.path.join(d, "four.bin"))
text = u.message("test", h4, now=1796932237)
first = text.splitlines()[0].split("|")
assert first[0] == "test" and first[2] == "1796932237" and "@h|0|" in text and len(text.encode()) <= 4096
# Several samples in one minute: the highest is kept. Another version's file: set aside, not destroyed.
import tempfile as _t, os as _o
_d = _t.mkdtemp(); _p = _o.path.join(_d, "h.bin")
_h = u.History(_p); _h.record(1000, {"CPU": 90}); _h.record(1000, {"CPU": 10})
assert u.History(_p).series("CPU", 1000, 1, 1)[0] == [90], "the minute's peak"
open(_p, "wb").write(b"STKU9\n" + bytes(100))
_h = u.History(_p)
assert _o.path.getsize(_p) == u.History.SIZE and _o.path.exists(_p + ".old") and _o.stat(_p).st_mode & 0o777 == 0o600
# A value with a bar in it, and a name with control characters, can't break the message's lines.
assert u.history_lines(_h, ["Battery|50%, a|b|50"], 1000, 4096) == ""
# A GPU row follows the CPU's and gets a history like any row with a percent; a temperature row has
# no bar and no history. Neither appears on a computer that can't say.
u.cpu_percent, u.gpu, u.temperature = (lambda: 20), (lambda: 37), (lambda: 54)
_g = u.message("test", u.History(_o.path.join(_t.mkdtemp(), "g.bin")), now=1796932237)
_rows = [l for l in _g.splitlines()[1:] if not l.startswith("@")]
assert _rows[1] == "GPU|37%|37|gpu" and "Temp|54 C|-|temp" in _rows and len(_rows) <= 8, _rows
_ti = _rows.index("Temp|54 C|-|temp")
assert "@h|1|" in _g and f"@h|{_ti}|" not in _g and len(_g.encode()) <= 4096
u.gpu, u.temperature = (lambda: None), (lambda: None)
_g = u.message("test", None, now=1796932237)
assert "GPU|" not in _g and "Temp|" not in _g
# The help fits an 80-column terminal and names every option the program takes.
assert max(len(l) for l in u.__doc__.splitlines()) <= 80, "a help line is over 80 columns"
for opt in ("--broker", "--user", "--ca", "--name", "--every", "--usb", "--no-usb", "--no-broker", "--once",
            "--print", "--save", "--install", "--uninstall", "--forget", "--status", "--help"):
    assert "\n  " + opt in u.__doc__ or "-h, " + opt in u.__doc__, opt
print("history: ok")
