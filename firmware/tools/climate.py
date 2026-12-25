#!/usr/bin/env python3
"""The Climate app's recordings, from the board to a CSV file, over USB.

    climate.py                  the newest recording, to climate-<its start>.csv here
    climate.py out.csv [start]  to this file; a start from `climate list` picks another

Run it with the board awake (press a button). PORT=/dev/cu.usbmodem... picks the port.
"""
import sys
import time

import board

s = board.port()
s.write(("climate dump" + (" " + sys.argv[2] if len(sys.argv) > 2 else "") + "\n").encode())
rows, on = [], False
for line in board.lines(s, lambda l: l == "CLIMATE END", 60):
    if line.startswith("CLIMATE time,"):
        on = True
        rows.append(line[8:])
    elif on and line[:2] == "20" and line.count(",") == 7:
        utc, rest = line.split(",", 2)[1:]
        # this computer's time zone: after a restart with no internet the board doesn't know its own
        rows.append(time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(int(utc))) + f",{utc},{rest}")
if len(rows) < 2:
    sys.exit("no readings")
out = sys.argv[1] if len(sys.argv) > 1 else "climate-" + rows[1][:16].replace(" ", "-").replace(":", "") + ".csv"
with open(out, "w") as f:
    f.write("\n".join(rows) + "\n")
t = [r.split(",") for r in rows[1:]]
good = [r for r in t if r[2]]
gaps = sum(int(b[1]) - int(a[1]) > 450 for a, b in zip(t, t[1:]))
print(f"{out}: {len(t)} readings, {t[0][0]} to {t[-1][0]}")
for name, k in (("temperature", 2), ("humidity", 3), ("battery V", 4)):
    v = [float(r[k]) for r in good]
    print(f"  {name}: {min(v):g} to {max(v):g}")
print(f"  {len(t) - len(good)} without an answer from the sensor, {gaps} gaps over 7.5 minutes")
