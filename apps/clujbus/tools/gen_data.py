#!/usr/bin/env python3
"""Generate the ClujBus app's clujbus_data.h and clujbus_data.cpp from the CTP Cluj timetables.

    apps/clujbus/tools/gen_data.py <timetables.json> [--fetched YYYY-MM-DD] [--out apps/clujbus]

The input is the ClujBus web prototype's data file ({"lines": [...]}; each line has id,
label, name, mode, metro, areas[] and days{lv|s|d: {valid_from, from, to, a[], b[]}}).
The fetch date is read from meta.json next to the input ("fetched") unless --fetched is
given. Times become uint16 minutes after midnight (24:xx tails keep their value, 0xFFFF
marks a cell that is not HH:MM and is ignored); terminus names are kept whole in one
string table; each day type keeps its valid_from. Run it again when the data is renewed.
"""
import argparse, json, os, re, sys

# Neighbourhoods (the urban area slugs): slug, English name, Romanian name (None: same).
AREAS = [
    ("airport", "Airport", "Aeroport"),
    ("andrei-muresanu", "Andrei Mureșanu", None),
    ("borhanci", "Borhanci", None),
    ("bulgaria", "Bulgaria", None),
    ("buna-ziua", "Buna Ziua", None),
    ("center", "Center", "Centru"),
    ("dambul-rotund", "Dâmbul Rotund", None),
    ("europa", "Europa", None),
    ("faget", "Făget", None),
    ("gheorgheni", "Gheorgheni", None),
    ("grigorescu", "Grigorescu", None),
    ("gruia", "Gruia", None),
    ("intre-lacuri", "Între Lacuri", None),
    ("iris", "Iris", None),
    ("manastur", "Mănăștur", None),
    ("marasti", "Mărăști", None),
    ("train-station", "Train station", "Gară"),
    ("someseni", "Someșeni", None),
    ("valea-chintaului", "Valea Chintăului", None),
    ("zona-industriala-est", "East industrial zone", "Zona Industrială Est"),
    ("zorilor", "Zorilor", None),
    ("emerson", "Emerson", None),
    ("vivo-cluj-napoca", "VIVO! Cluj-Napoca", None),
]
METRO_AREAS = {"floresti", "apahida", "baciu", "chinteni", "gilau", "feleacu", "savadisla", "ciurila"}
SWAP_IDS = {"21"}  # Tur / Retur swapped: the timetable lists this line's termini the other way round
MODES = ["bus", "minibus", "tram", "trolleybus"]
DAYS = ["lv", "s", "d"]


def natural_key(l):
    m = re.search(r"\d+", l["label"])
    n = int(m.group()) if m else 0
    return (1 if l["metro"] else 0, n, l["label"][m.end():] if m else l["label"])


def hm(t):
    m = re.fullmatch(r"\s*(\d{1,2}):(\d{2})\s*", t or "")
    if not m or int(m.group(2)) > 59:
        return 0xFFFF
    v = int(m.group(1)) * 60 + int(m.group(2))
    return v if v < 0xFFFF else 0xFFFF


def cstr(s):
    # Names must be drawable by the fonts as they are (checked below), so plain escaping is enough.
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("--fetched")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "sticky-os"))
    a = ap.parse_args()
    data = json.load(open(a.input, encoding="utf-8"))["lines"]
    fetched = a.fetched
    if not fetched:
        mp = os.path.join(os.path.dirname(os.path.abspath(a.input)), "meta.json")
        fetched = json.load(open(mp))["fetched"] if os.path.exists(mp) else None
    if not fetched or not re.fullmatch(r"\d{4}-\d{2}-\d{2}", fetched):
        sys.exit("need the fetch date: --fetched YYYY-MM-DD or a meta.json beside the input")
    slugs = {s: i for i, (s, _, _) in enumerate(AREAS)}
    lines = sorted(data, key=natural_key)
    termini, times = [], []
    tix = {}

    def term(name):
        name = name.strip()
        if name not in tix:
            tix[name] = len(termini)
            termini.append(name)
        return tix[name]

    out_lines = []
    for l in lines:
        mask = 0
        for s in l["areas"]:
            if s in slugs:
                mask |= 1 << slugs[s]
            elif s not in METRO_AREAS:
                sys.exit("unknown area slug %r in line %s" % (s, l["id"]))
        if l["mode"] not in MODES:
            sys.exit("unknown mode %r" % l["mode"])
        days = []
        for dt in DAYS:
            d = l["days"].get(dt)
            if not d:
                days.append(None)
                continue
            # valid_from 0: the operator gave none
            rec = {"vf": int((d.get("valid_from") or "0").replace("-", "")), "from": term(d["from"]), "to": term(d["to"])}
            for k in ("a", "b"):
                vals = [hm(t) for t in d[k]]
                rec[k + "Off"], rec[k + "N"] = len(times), len(vals)
                times.extend(vals)
            days.append(rec)
        out_lines.append((l, mask, days))
    if len(times) >= 0xFFFF or len(termini) > 254:
        sys.exit("too many times or termini for the uint16 / uint8 fields")
    # Every character must be one the fonts draw (ASCII, or the extra ranges in src/fonts/*Ext.h).
    for s in termini + [l["label"] + l["name"] for l in data]:
        for c in s:
            if ord(c) > 126 or ord(c) < 32:
                print("warning: %r in %r is not ASCII: check the fonts" % (c, s), file=sys.stderr)
    h = """// GENERATED by apps/clujbus/tools/gen_data.py: do not edit. ClujBus's timetables
// (CTP Cluj-Napoca, ctpcj.ro), fetched %s: %d lines, %d departures, %d terminus names.
#pragma once
#include "clujbus_core.h"

namespace clujbus {
extern const Db DB;                     // the timetables
extern const Area AREAS[];              // the neighbourhoods, in the order of Line::areas' bits
static const int AREA_COUNT = %d;
static const long FETCHED = %s;         // the day the data was read, YYYYMMDD
}  // namespace clujbus
""" % (fetched, len(lines), len(times), len(termini), len(AREAS), fetched.replace("-", ""))
    c = ['// GENERATED by apps/clujbus/tools/gen_data.py: do not edit. See clujbus_data.h.',
         '#include "clujbus_data.h"', '', 'namespace clujbus {', '']
    c.append("static const char *const TERMINI[] = {")
    c += ["    %s," % cstr(t) for t in termini]
    c += ["};", "", "// Departures, minutes after midnight (0xFFFF: not a time).", "static const uint16_t TIMES[] = {"]
    for i in range(0, len(times), 16):
        c.append("    " + ",".join(str(v) for v in times[i:i + 16]) + ",")
    c += ["};", "", "static const Line LINES[] = {"]
    for l, mask, days in out_lines:
        ds = []
        for d in days:
            if d is None:
                ds.append("{0,0,0,0,0,0,0,0}")
            else:
                ds.append("{%d,%d,%d,%d,%d,%d,%d,1}" % (d["vf"], d["aOff"], d["aN"], d["bOff"], d["bN"], d["from"], d["to"]))
        c.append("    {%s, %s, %d, %d, %d, 0x%X, {%s}}," % (cstr(l["label"]), cstr(l["name"]), MODES.index(l["mode"]),
                 1 if l["metro"] else 0, 1 if l["id"] in SWAP_IDS else 0, mask, ", ".join(ds)))
    c += ["};", "", "const Db DB = {LINES, %d, TERMINI, %d, TIMES};" % (len(lines), len(termini)), "", "const Area AREAS[] = {"]
    for s, en, ro in AREAS:
        c.append("    {%s, %s, %s}," % (cstr(s), cstr(en), cstr(ro) if ro else "nullptr"))
    c += ["};", "", "}  // namespace clujbus", ""]
    open(os.path.join(a.out, "clujbus_data.h"), "w", encoding="utf-8").write(h)
    open(os.path.join(a.out, "clujbus_data.cpp"), "w", encoding="utf-8").write("\n".join(c))
    print("wrote %d lines, %d times, %d termini" % (len(lines), len(times), len(termini)))


main()
