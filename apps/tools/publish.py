#!/usr/bin/env python3
"""Pack signed packages into .sapp files and write the store's catalog.

For each dist/<id>/ that has a manifest.sig: <out>/<id>-<version>.sapp, a
plain uncompressed tar (manifest.json, manifest.sig, app.elf, data/...),
made the same way every time (sorted, no dates or owners), and an entry in
<out>/catalog.json. The setup page reads the catalog and installs from it.

In the real flow the apps repo's release job runs this after signing and
publishes <out> to the Sticky OS site (site/apps/).

Usage: tools/publish.py <out dir> [id ...]   (default: every signed package)
"""
import hashlib, io, json, os, sys, tarfile

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = sys.argv[1]
ids = sys.argv[2:] or sorted(d for d in os.listdir(os.path.join(here, "dist")) if os.path.isfile(os.path.join(here, "dist", d, "manifest.sig")))
os.makedirs(out, exist_ok=True)
catalog_path = os.path.join(out, "catalog.json")
catalog = json.load(open(catalog_path)) if os.path.exists(catalog_path) else {"v": 1, "apps": []}
apps = {a["id"]: a for a in catalog["apps"]}

for pid in ids:
    pkg = os.path.join(here, "dist", pid)
    m = json.load(open(os.path.join(pkg, "manifest.json")))
    names = ["manifest.json", "manifest.sig"] + sorted(m["files"])
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as t:
        for n in names:
            data = open(os.path.join(pkg, n), "rb").read()
            info = tarfile.TarInfo(n)
            info.size, info.mtime, info.mode, info.uid, info.gid, info.uname, info.gname = len(data), 0, 0o644, 0, 0, "", ""
            t.addfile(info, io.BytesIO(data))
    sapp = buf.getvalue()
    name = f"{pid}-{m['version']}.sapp"
    for old in os.listdir(out):  # one version of each app in the store
        if old.startswith(pid + "-") and old.endswith(".sapp") and old != name:
            os.remove(os.path.join(out, old))
    open(os.path.join(out, name), "wb").write(sapp)
    # What the store lists: the manifest's own fields, and the taxonomy (setup page's Optional apps).
    # Fields the catalog has that the manifest doesn't (set by hand while testing) are kept.
    keep = ("id", "name", "version", "api", "description", "author", "category", "tags", "regions", "place", "languages", "needs", "updated", "homepage")
    apps[pid] = {**apps.get(pid, {}), **{k: m[k] for k in keep if k in m}}
    apps[pid].pop("region", None)
    apps[pid].update(size=len(sapp), sha256=hashlib.sha256(sapp).hexdigest(), url=name)
    print(f"{name}: {len(sapp)} bytes")

catalog["apps"] = sorted(apps.values(), key=lambda a: a["name"].lower())
open(catalog_path, "w").write(json.dumps(catalog, indent=1, ensure_ascii=False) + "\n")
print(f"{catalog_path}: {len(catalog['apps'])} app(s)")
