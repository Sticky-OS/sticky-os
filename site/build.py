#!/usr/bin/env python3
"""Builds the product site into dist/.

    python3 build.py            # writes dist/
    python3 build.py --publish  # and publishes it with the Spacefast CLI (sf)

Publishing needs the Space and the sf profile to publish with, from the
environment (STICKY_SITE_SPACE, STICKY_SITE_PROFILE) or from a git-ignored
site/publish.local with the same KEY=value lines. Building needs neither.
dist/.spacefast (the link to the Space) is kept between builds.

The product name lives in NAME below and nowhere else: the pages say {{NAME}}.
The top menu lives in MENU below and nowhere else: the pages say {{HEADER}}.
The home page's "Latest from the blog" ({{LATEST}}) is the blog list's first cards.

Screenshots: drop a PNG into src/shots/ with one of these names and rebuild.
Until a file is there, its frame shows a "screenshot coming" placeholder.
  home-portrait.png  home-landscape.png  quick.png
  calendar-day.png   calendar-week.png   notes.png   keyboard.png
(home-landscape.png also replaces the Timer picture in the hero.)
Captures must hold demo data only: no names, WiFi names, addresses or places.
The board's black-and-white captures (480x800 or 800x480, or those doubled)
are drawn smooth at build time: shots/smooth/<name>.<width>.<fingerprint>.webp
at 1x, 2x and 3x (kept by browsers for a year: the name changes with the picture),
offered to the browser by srcset, so the screens read like a print at any size
instead of showing their pixels unevenly when scaled (smooth_shots(); needs Pillow).
Captures in subfolders are drawn too: shots/demo/chess/01-new.png becomes
shots/smooth/demo-chess-01-new.<width>.<fingerprint>.webp.

The games help page (src/games/) shows each game as a step-by-step demo of the
board's own captures. A game's demo is the block between <!-- demo:<slug> -->
and <!-- /demo:<slug> --> on the page: while src/shots/demo/<slug>/manifest.json
is missing, the block stays as written (one screenshot); once it is there, the
build draws the steps from it in the block's place (demo_player()). The
captures and their manifest are brought in by tools/import_demos.py; games.js
turns the list of steps into a player (one step at a time, keys, swipes, autoplay).

Blog posts live in src/blog/<permalink>/index.html, listed in src/blog/index.html.
A permalink is the title's keywords, lower case and hyphenated, without small
words ("Sticky OS 1.4: a books app for the fridge door" ->
sticky-os-1-4-books-app-fridge-door). Once published it stays; a post moved
anyway gets a 301 in src/_redirects from its old address.

The brand page is src/brand/; its files are in src/brand/assets/, drawn by
tools/brand_assets.py (with favicon.svg, favicon.ico, apple-touch-icon.png and
shots/social-brand.jpg). The build zips them into brand/sticky-os-brand-kit.zip.

The setup app is src/setup/ (served at setup/; setup/?demo runs it against a
simulated board). Its tests: node test/run.mjs, from this folder.
"""
import os
import re
import pathlib
import shutil
import subprocess
import sys
import zipfile
import hashlib
import html
import json

try:  # the screenshots' smooth versions (smooth_shots); --publish refuses without it
    from PIL import Image, ImageFilter
except ImportError:
    Image = None

NAME = "Sticky OS"   # working name: change it here only

# The site's one menu: every page says {{HEADER}} and gets this, the same links
# in the same order everywhere. (label, path from the site's root; "#x" is a
# section of the home page; http… opens in a new tab.) Change it here only.
MENU = [
    ("Apps", "apps/"),
    ("Tour", "tour/"),
    ("Install", "#install"),
    ("Specs", "specs/"),
    ("Setup app", "setup/"),
    ("Blog", "blog/"),
    ("GitHub", "https://github.com/Sticky-OS/sticky-os"),
    ("YouTube", "https://www.youtube.com/@stickyosapp"),   # drawn as a small icon (ICONS)
]
# Menu entries drawn as an icon on wide screens; the label stays for screen readers
# and shows beside the icon in the narrow-screen Menu panel.
ICONS = {
    "GitHub": ('<svg width="18" height="18" viewBox="0 0 16 16" aria-hidden="true"><path fill="currentColor" '
               'd="M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49'
               '-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82'
               '.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15'
               '-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82.64-.18 1.32-.27 2-.27.68 0 1.36.09 2 .27 1.53-1.04 2.2-.82'
               ' 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48'
               ' 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.013 8.013 0 0016 8c0-4.42-3.58-8-8-8z"/></svg>'),
    "YouTube": ('<svg width="22" height="16" viewBox="0 0 22 16" aria-hidden="true">'
                '<rect x="1" y="1" width="20" height="14" rx="4" fill="none" stroke="currentColor" stroke-width="2"/>'
                '<path d="M9 5.2v5.6l4.8-2.8z" fill="currentColor"/></svg>'),
}
# The Reading Lines mark, cut for this size: an 18x20 grid with every line on whole
# pixels (site/tools/brand_assets.py draws the same cut). Ink is the text colour;
# the tail (the highlighted word) takes the palette's yellow from site.css (.brand .tail).
LOGO = ('<svg width="18" height="20" viewBox="0 0 18 20" aria-hidden="true">'
        '<path class="tail" d="M7.5 17.5H2.5" stroke-width="3" stroke-linecap="round" fill="none"/>'
        '<path d="M15.5 3.5H6A3.5 3.5 0 0 0 6 10.5H12A3.5 3.5 0 0 1 12 17.5H7.5" stroke="currentColor" '
        'stroke-width="3" fill="none"/><circle cx="15.5" cy="3.5" r="1.5" fill="currentColor"/></svg>')

# The brand kit download (brand/): every file in src/brand/assets/ (drawn by
# tools/brand_assets.py), zipped at build time with fixed dates so the zip is
# the same bytes for the same files.
KIT = "brand/sticky-os-brand-kit.zip"

HERE = pathlib.Path(__file__).resolve().parent
SRC, DIST = HERE / "src", HERE / "dist"
SMOOTH_CACHE = HERE / ".smooth-cache"  # drawn smooth screenshots, kept between builds (not published)
SMOOTH_V = 1  # change it when smooth_versions() draws differently: the cache starts afresh


def header(rel):
    """The top bar for the page at rel (e.g. "blog/x/index.html"): links relative to it,
    the page's own section marked aria-current. The setup app keeps its connection status."""
    depth = rel.count("/")
    up = "../" * depth
    home = depth == 0
    items = []
    for label, path in MENU:
        attrs = ""
        if path.startswith("http"):
            cls = "menu-icon" if label in ICONS else "gh"
            href, attrs = path, f' class="{cls}" target="_blank" rel="noopener noreferrer"'
        elif path.startswith("#"):
            href = path if home else up + path   # on the home page: scroll-spy links
        else:
            href = up + path
            if rel.startswith(path):
                attrs = ' aria-current="page"'
                if rel == path + "index.html":
                    href = "./"
        text = (f'{ICONS[label]}<span class="icon-label">{label}</span>' if label in ICONS else label)
        if label in ICONS:
            attrs += f' title="{{{{NAME}}}} on {label}"'
        items.append(f'        <li><a href="{href}"{attrs}>{text}</a></li>')
    status = ('\n    <div class="conn" id="status" aria-live="polite"></div>'
              if rel.startswith("setup/") else "")
    brand = "#main" if home else up
    return ('<header class="top">\n  <div class="wrap">\n'
            f'    <a class="brand" href="{brand}">{LOGO}{{{{NAME}}}}</a>\n'
            '    <nav aria-label="Site">\n      <ul>\n' + "\n".join(items) +
            f'\n      </ul>\n    </nav>{status}\n  </div>\n</header>')


LATEST = 3   # how many posts the home page's "Latest from the blog" shows


def site_version():
    """Latest release tag (e.g. '1.19.1') for {{VERSION}} placeholders, else '1.19'."""
    try:
        out = subprocess.check_output(
            ["git", "tag", "-l", "v*", "--sort=-v:refname"],
            cwd=HERE.parent, text=True, stderr=subprocess.DEVNULL,
        )
        for line in out.splitlines():
            m = re.match(r"^v(\d+\.\d+(?:\.\d+)?)$", line.strip())
            if m:
                return m.group(1)
    except Exception:
        pass
    return "1.19"


OPT_SHOTS = {
    "clujbus": ("shots/clujbus-home-landscape.png", 800, 480),
    "sysmon": ("shots/sysmon-cpu-24h.png", 800, 480),
    "hello": ("shots/apps-home.png", 480, 800),
    "calc": ("shots/setup-apps-store.webp", 514, 950),
}


def merged_apps():
    """Merge built-in core apps (src/apps/core.json) and optional store apps (src/apps/catalog.json)."""
    core_data = json.loads((SRC / "apps" / "core.json").read_text())
    cat_data = json.loads((SRC / "apps" / "catalog.json").read_text())
    cats = cat_data.get("categories", [])
    apps = []
    for a in core_data.get("apps", []):
        apps.append(dict(a, kind="core"))
    for a in cat_data.get("apps", []):
        shot, w, h = OPT_SHOTS.get(a["id"], ("shots/setup-apps-store.webp", 514, 950))
        needs = []
        n = a.get("needs") or {}
        if n.get("host"):
            needs.append("Host app")
        if n.get("wifi"):
            needs.append("WiFi")
        if n.get("card"):
            needs.append("microSD")
        if not needs:
            needs.append("Offline")
        size_kb = max(1, round(int(a.get("size", 0)) / 1024))
        apps.append({
            "id": a["id"],
            "name": a["name"],
            "kind": "optional",
            "category": a.get("category", "home"),
            "version": a.get("version", ""),
            "author": a.get("author", ""),
            "size_kb": size_kb,
            "region": a.get("place") or (", ".join(a.get("regions") or [])),
            "summary": a.get("description", ""),
            "tags": a.get("tags", []),
            "needs": needs,
            "shot": shot,
            "w": w,
            "h": h,
            "homepage": a.get("homepage", ""),
        })
    return apps, cats


def apps_directory():
    """Render static, crawlable HTML for /apps/index.html ({{APPS_DIRECTORY}})."""
    apps, cats = merged_apps()
    esc = lambda s: html.escape(str(s), quote=True)
    n_core = sum(1 for a in apps if a["kind"] == "core")
    n_opt = sum(1 for a in apps if a["kind"] == "optional")
    n_ai = sum(1 for a in apps if a.get("ai"))
    cat_btns = ['<button type="button" class="chip" data-filter-cat="all" aria-pressed="true">All categories</button>']
    for c in cats:
        cat_btns.append(f'<button type="button" class="chip" data-filter-cat="{esc(c["id"])}" aria-pressed="false">{esc(c["name"])}</button>')
    cards = []
    for a in apps:
        is_opt = a["kind"] == "optional"
        is_ai = bool(a.get("ai"))
        badges = []
        if is_ai:
            badges.append('<span class="app-badge ai">AI</span>')
        badges.append(f'<span class="app-badge opt">Optional · {a["size_kb"]} KB</span>'
                      if is_opt else '<span class="app-badge core">Built-in</span>')
        badge = f'<span class="app-badges">{"".join(badges)}</span>'
        pills = []
        if a.get("region"):
            pills.append(f'<span class="app-pill">{esc(a["region"])}</span>')
        for need in a.get("needs", []):
            pills.append(f'<span class="app-pill">{esc(need)}</span>')
        if is_opt:
            foot_left = f'v{esc(a["version"])} · {esc(a["author"])}' if a.get("author") else f'v{esc(a["version"])}'
            if a.get("homepage"):
                hp = a["homepage"]
                if hp.startswith("https://stickyos.org/"):
                    rel_hp = "../" + hp.removeprefix("https://stickyos.org/").lstrip("/")
                    if not rel_hp.endswith("/"):
                        rel_hp += "/"
                    foot_right = f'<a href="{esc(rel_hp)}">Details</a> · <a href="../setup/">Install</a>'
                else:
                    foot_right = f'<a href="{esc(hp)}" target="_blank" rel="noopener noreferrer">Website</a> · <a href="../setup/">Install</a>'
            else:
                foot_right = '<a href="../setup/">Install in setup app</a>'
        else:
            foot_left = "Included in Sticky OS"
            links = []
            if a.get("guide"):
                links.append(f'<a href="../{esc(a["guide"])}">Guide</a>')
            if a.get("tour"):
                links.append(f'<a href="../{esc(a["tour"])}">Tour</a>')
            foot_right = " · ".join(links) if links else '<a href="../tour/">Tour</a>'
        hay = " ".join([a["name"], a["summary"], " ".join(a.get("tags", [])), a.get("region", ""), a.get("author", "")]).lower()
        cards.append(f'''    <article class="app-card" data-app-card data-kind="{esc(a["kind"])}" data-ai="{"true" if is_ai else "false"}" data-category="{esc(a["category"])}" data-search="{esc(hay)}">
      <div class="app-thumb">
        <img src="../{esc(a["shot"])}" width="{int(a["w"])}" height="{int(a["h"])}" loading="lazy" decoding="async" alt="{esc(a["name"])} on {NAME}">
      </div>
      <div class="app-body">
        <div class="app-card-head">
          <h3>{esc(a["name"])}</h3>
          {badge}
        </div>
        <p>{esc(a["summary"])}</p>
        <div class="app-meta">{"".join(pills)}</div>
      </div>
      <div class="app-foot">
        <span class="app-foot-meta">{foot_left}</span>
        <span class="app-foot-act">{foot_right}</span>
      </div>
    </article>''')
    return f'''<div class="apps-dir" data-apps-dir>
  <div class="dir-bar">
    <div class="dir-row">
      <div class="chip-group" role="group" aria-label="Filter by source">
        <button type="button" class="chip" data-filter-kind="all" aria-pressed="true">All ({len(apps)})</button>
        <button type="button" class="chip" data-filter-kind="core" aria-pressed="false">Built-in ({n_core})</button>
        <button type="button" class="chip" data-filter-kind="optional" aria-pressed="false">Optional ({n_opt})</button>
        <button type="button" class="chip" data-filter-kind="ai" aria-pressed="false">AI ({n_ai})</button>
      </div>
      <label class="dir-search-wrap"><span class="sr-only">Search apps</span><input type="search" class="dir-search" data-app-search placeholder="Search apps, tags, regions…"></label>
    </div>
    <div class="dir-row">
      <div class="chip-group" role="group" aria-label="Filter by category">
        {"".join(cat_btns)}
      </div>
      <p class="dir-count" data-dir-count aria-live="polite">Showing {len(apps)} of {len(apps)} apps</p>
    </div>
  </div>
  <div class="apps-dir-grid">
{chr(10).join(cards)}
  </div>
  <p class="dir-empty" data-dir-empty hidden>No apps match that filter.</p>
</div>'''


def apps_preview():
    """Compact pill strip of all Core + Optional apps for the homepage ({{APPS_PREVIEW}})."""
    apps, _ = merged_apps()
    esc = lambda s: html.escape(str(s), quote=True)
    items = []
    for a in apps:
        tag = ' <span class="tag">Store</span>' if a["kind"] == "optional" else ""
        items.append(f'      <li><a class="app-pill-link" href="apps/">{esc(a["name"])}{tag}</a></li>')
    return '    <ul class="app-strip">\n' + "\n".join(items) + '\n    </ul>'


def apps_counts():
    apps, _ = merged_apps()
    n_core = sum(1 for a in apps if a["kind"] == "core")
    n_opt = sum(1 for a in apps if a["kind"] == "optional")
    return f"{n_core} built-in apps, plus {n_opt} optional apps"


def apps_jsonld():
    apps, _ = merged_apps()
    data = {
        "@context": "https://schema.org",
        "@type": "CollectionPage",
        "name": f"Apps for {NAME}",
        "url": "https://stickyos.org/apps/",
        "mainEntity": {
            "@type": "ItemList",
            "numberOfItems": len(apps),
            "itemListElement": [
                {"@type": "ListItem", "position": i + 1, "name": a["name"], "description": a["summary"]}
                for i, a in enumerate(apps)
            ],
        },
    }
    return '<script type="application/ld+json">\n' + json.dumps(data, indent=1) + '\n</script>'


def latest_posts():
    """The newest posts for the home page ({{LATEST}}): the first cards of the blog's
    own list (src/blog/index.html, newest first), so a post added there shows on the
    home page too. Links and pictures are made relative to the site's root, and the
    card titles become h3 under the section's h2."""
    blog = (SRC / "blog" / "index.html").read_text()
    lst = re.search(r'<ol class="post-list"[^>]*>(.*?)</ol>', blog, re.S)
    items = re.findall(r'\n( *<li>.*?</li>)', lst.group(1), re.S)[:LATEST]
    out = []
    for item in items:
        item = re.sub(r'href="(?!https?:|/|\.\./)([^"]+)"', r'href="blog/\1"', item)
        item = item.replace('src="../', 'src="')
        item = re.sub(r'<h2 class="post-card-title">(.*?)</h2>', r'<h3 class="post-card-title">\1</h3>', item, flags=re.S)
        out.append(item)
    return '    <ol class="post-list">\n' + "\n".join(out) + '\n    </ol>'


def touch_icon(text):
    """Every page links favicon.svg; give each the .ico and Apple touch icon beside it.
    They are linked from brand/assets/icons/: the host answers the root
    /favicon.ico and /apple-touch-icon.png with its own placeholders."""
    return re.sub(r'(<link rel="icon" href="((?:\.\./)*)favicon\.svg" type="image/svg\+xml">)',
                  r'\1\n<link rel="icon" href="\2brand/assets/icons/favicon.ico" sizes="16x16 32x32 48x48">'
                  r'\n<link rel="apple-touch-icon" href="\2brand/assets/icons/apple-touch-icon.png">', text, count=1)


def brand_kit():
    assets = DIST / "brand" / "assets"
    with zipfile.ZipFile(DIST / KIT, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(p for p in assets.rglob("*") if p.is_file()):
            info = zipfile.ZipInfo("sticky-os-brand-kit/" + f.relative_to(assets).as_posix(), (2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, f.read_bytes())


# ---- screenshots, smooth

PANEL = {(480, 800), (800, 480)}


def smooth_versions(png, name):
    """The smooth 1x/2x/3x versions of a board capture: [(width, path)], or [] if it isn't one.

    A capture is the board's 1-bit frame (sometimes saved doubled). Scaled by a
    browser, its pixels come out uneven (some rows two pixels, some three) or
    blurred. Drawn here instead: enlarged 6x, softened by about half a board
    pixel, and the soft edge pulled back into a clean anti-aliased contour, then
    reduced to each size: the letters keep their shapes and read like print."""
    im = Image.open(png)
    if im.mode not in ("1", "L", "P") or len(im.convert("L").getcolors(256) or range(3)) > 2:
        return []  # photos, covers, anything with greys: as they are
    im = im.convert("L")
    if (im.width // 2, im.height // 2) in PANEL and im.size not in PANEL:
        im = im.resize((im.width // 2, im.height // 2), Image.NEAREST)  # saved doubled: the board's own pixels
    if im.size not in PANEL:
        return []
    # In shots/smooth/, named with a fingerprint of the capture: a changed capture gets new
    # names, so the browser may keep these for a year (src/_headers) and never shows a stale one.
    # name: the capture's path under shots/, "-" for "/" (demo/chess/01-new -> demo-chess-01-new).
    tag = hashlib.sha256(png.read_bytes()).hexdigest()[:10]
    folder = DIST / "shots" / "smooth"
    folder.mkdir(exist_ok=True)
    # Drawing them is most of the build: each is kept in SMOOTH_CACHE (CI keeps the folder
    # between runs), under the capture's fingerprint and SMOOTH_V, and copied when it's there.
    sizes = [(im.width * scale, im.height * scale) for scale in (1, 2, 3)]
    cached = [SMOOTH_CACHE / f"v{SMOOTH_V}.{name}.{w}.{tag}.webp" for w, _ in sizes]
    if all(c.exists() for c in cached):
        out = []
        for (w, _), c in zip(sizes, cached):
            path = folder / f"{name}.{w}.{tag}.webp"
            shutil.copyfile(c, path)
            out.append((w, path))
        return out
    k = 6
    big = im.resize((im.width * k, im.height * k), Image.NEAREST).filter(ImageFilter.GaussianBlur(0.55 * k))
    lo, hi = 96, 160
    big = big.point([0 if v <= lo else 255 if v >= hi else (v - lo) * 255 // (hi - lo) for v in range(256)])
    SMOOTH_CACHE.mkdir(exist_ok=True)
    out = []
    for (w, h), c in zip(sizes, cached):
        path = folder / f"{name}.{w}.{tag}.webp"
        big.resize((w, h), Image.LANCZOS).save(path, "WEBP", quality=88, method=6)
        shutil.copyfile(path, c)
        out.append((w, path))
    return out


def smooth_shots():
    """Makes the smooth versions and points the pages at them (srcset; lightbox links at 3x)."""
    if Image is None:
        print("build: Pillow missing, screenshots left as captured (pip install pillow)")
        return 0
    made = {}   # path under shots/ ("games-chess.png", "demo/chess/01-new.png") -> versions
    shots = DIST / "shots"
    for png in sorted(shots.rglob("*.png")):
        rel = png.relative_to(shots).as_posix()
        if rel.startswith("smooth/"):
            continue
        versions = smooth_versions(png, rel[:-4].replace("/", "-"))
        if versions:
            made[rel] = versions
    shot = re.compile(r'((?:\.\./)*shots/)((?:[a-z0-9-]+/)*[a-z0-9-]+\.png)')
    for page in DIST.rglob("*.html"):
        text = page.read_text()

        def img(m):
            tag = m.group(0)
            found = shot.search(tag)
            if not found or found.group(2) not in made or "srcset=" in tag:
                return tag
            base, versions = found.group(1), made[found.group(2)]
            srcset = ", ".join(f"{base}smooth/{p.name} {i + 1}x" for i, (w, p) in enumerate(versions))
            return tag[:-1].rstrip("/").rstrip() + f' srcset="{srcset}">'

        def link(m):
            found = shot.search(m.group(0))
            if not found or found.group(2) not in made:
                return m.group(0)
            return m.group(0).replace(found.group(2), "smooth/" + made[found.group(2)][-1][1].name)

        text = re.sub(r"<img\b[^>]*>", img, text)
        text = re.sub(r'<a\b[^>]*href="[^"]*shots/(?:[a-z0-9-]+/)*[a-z0-9-]+\.png"', link, text)
        page.write_text(text)
    return len(made)


# ---- the games' step-by-step demos (games/)

DEMOS = SRC / "shots" / "demo"   # <slug>/manifest.json and its captures (tools/import_demos.py)
DEMO_BLOCK = re.compile(r'<!-- demo:([a-z0-9-]+) -->.*?<!-- /demo:\1 -->', re.S)
TAP_R = 34   # the tap ring's radius, in the panel's pixels


def demo_player(slug, up):
    """A game's demo from src/shots/demo/<slug>/manifest.json, or None while there is none.

    Written as what it is without JavaScript: a numbered list of the steps, each a
    capture in the board's frame with its caption ("Step 3 of 8. Tap the stock.").
    Where the finger taps next, a ring is drawn over the capture as an SVG of the
    panel's own size, so it sits on the right spot at any width and needs no
    inline style (the CSP allows none). games.js makes the list a player."""
    path = DEMOS / slug / "manifest.json"
    if not path.exists():
        return None
    m = json.loads(path.read_text())
    portrait = m.get("orientation", "portrait") == "portrait"
    w, h = (480, 800) if portrait else (800, 480)
    steps = m["steps"]
    esc = lambda s: html.escape(str(s), quote=True)
    name = esc(m.get("game", slug))
    out = [f'<div class="demo{"" if portrait else " landscape"}" data-demo="{slug}">',
           f'  <h3 class="demo-title" id="demo-{slug}">{name}, step by step</h3>',
           f'  <ol class="demo-steps" aria-labelledby="demo-{slug}">']
    for i, s in enumerate(steps, 1):
        src = DEMOS / slug / s["file"]
        if not src.exists():
            sys.exit(f"build: {src.relative_to(HERE)} is in its manifest but missing")
        # A step's tap is the one that led to it, made on the screen before; the ring goes
        # where the finger touched, so each screen shows the next step's tap.
        tap = steps[i].get("tap") if i < len(steps) else None
        ring = ""
        if tap:
            x, y = int(tap["x"]), int(tap["y"])
            ring = (f'\n          <svg class="demo-tap" viewBox="0 0 {w} {h}" aria-hidden="true" focusable="false">'
                    f'<circle class="ring-out" cx="{x}" cy="{y}" r="{TAP_R}"/>'
                    f'<circle class="ring-in" cx="{x}" cy="{y}" r="{TAP_R}"/></svg>')
        alt = esc(s.get("shows") or s["caption"])
        out.append(f'''    <li class="demo-step">
      <figure>
        <div class="device{" portrait" if portrait else ""}"><div class="screen">
          <img src="{up}shots/demo/{slug}/{esc(s["file"])}" width="{w}" height="{h}" loading="lazy" decoding="async" alt="{alt}">{ring}
        </div></div>
        <figcaption><span class="demo-n">Step {i} of {len(steps)}.</span> <span class="demo-text">{esc(s["caption"])}</span></figcaption>
      </figure>
    </li>''')
    out += ['  </ol>', '</div>']
    return "\n".join(out)


def demos(text, rel):
    """Puts each game's demo in its <!-- demo:<slug> --> block, where there is one."""
    up = "../" * rel.count("/")

    def one(m):
        player = demo_player(m.group(1), up)
        return m.group(0) if player is None else f"<!-- demo:{m.group(1)} -->\n{player}\n<!-- /demo:{m.group(1)} -->"
    return DEMO_BLOCK.sub(one, text)


def main():
    keep = {".spacefast", ".gitignore", "firmware"}   # sf's link & staged firmware survive a rebuild
    DIST.mkdir(exist_ok=True)
    for old in DIST.iterdir():
        if old.name in keep:
            continue
        shutil.rmtree(old) if old.is_dir() else old.unlink()
    # the demos' manifests are read by the build, not published
    shutil.copytree(SRC, DIST, dirs_exist_ok=True, ignore=shutil.ignore_patterns("manifest.json"))
    ver = site_version()
    for page in DIST.rglob("*.html"):
        text = page.read_text()
        rel = page.relative_to(DIST).as_posix()
        if "{{HEADER}}" in text:
            text = text.replace("{{HEADER}}", header(rel))
        if "{{LATEST}}" in text:
            text = text.replace("{{LATEST}}", latest_posts())
        if "{{APPS_DIRECTORY}}" in text:
            text = text.replace("{{APPS_DIRECTORY}}", apps_directory())
        if "{{APPS_PREVIEW}}" in text:
            text = text.replace("{{APPS_PREVIEW}}", apps_preview())
        if "{{APPS_COUNTS}}" in text:
            text = text.replace("{{APPS_COUNTS}}", apps_counts())
        if "{{APPS_JSONLD}}" in text:
            text = text.replace("{{APPS_JSONLD}}", apps_jsonld())
        if "<!-- demo:" in text:
            text = demos(text, rel)
        page.write_text(touch_icon(text).replace("{{NAME}}", NAME).replace("{{VERSION}}", ver))
    brand_kit()
    smooth = smooth_shots()
    shots = sorted(p.name for p in (DIST / "shots").glob("*.png"))
    demo = sorted(p.parent.name for p in DEMOS.glob("*/manifest.json"))
    print(f"built {DIST} as {NAME!r}; screenshots ({smooth} drawn smooth): {', '.join(shots)}; "
          f"game demos: {', '.join(demo) or 'none yet'}")


def publish_settings():
    """STICKY_SITE_SPACE and STICKY_SITE_PROFILE: the environment, else publish.local."""
    found = {}
    local = HERE / "publish.local"
    if local.exists():
        for line in local.read_text().splitlines():
            key, sep, value = line.strip().partition("=")
            if sep and not key.startswith("#"):
                found[key.strip()] = value.strip()
    found.update({k: v for k, v in os.environ.items() if k.startswith("STICKY_SITE_")})
    missing = [k for k in ("STICKY_SITE_SPACE", "STICKY_SITE_PROFILE") if not found.get(k)]
    if missing:
        sys.exit("can't publish: set " + " and ".join(missing) +
                 " in the environment or in site/publish.local (KEY=value lines; git-ignored)")
    return found["STICKY_SITE_SPACE"], found["STICKY_SITE_PROFILE"]


def sync_firmware():
    """Fetch latest release sticky-os-full.bin + sha256 into dist/firmware/ for /install/."""
    ver = site_version()
    fw_dir = DIST / "firmware"
    fw_dir.mkdir(parents=True, exist_ok=True)
    mf = fw_dir / "manifest.json"
    if mf.exists():
        try:
            cur = json.loads(mf.read_text())
            if cur.get("version") == ver and (fw_dir / cur.get("file", "")).exists():
                return
        except Exception:
            pass
    subprocess.run(
        ["gh", "release", "download", f"v{ver}", "--repo", "Sticky-OS/sticky-os",
         "--pattern", "sticky-os-full.bin*", "--dir", str(fw_dir), "--clobber"],
        check=True,
    )
    sha = (fw_dir / "sticky-os-full.bin.sha256").read_text().split()[0]
    size = (fw_dir / "sticky-os-full.bin").stat().st_size
    mf.write_text(json.dumps({
        "version": ver,
        "file": "sticky-os-full.bin",
        "offset": 0,
        "size": size,
        "sha256": sha,
        "baud": 115200,
    }, indent=2) + "\n")


if __name__ == "__main__":
    if "--publish" in sys.argv[1:]:
        space, profile = publish_settings()   # checked before building: a clear error first
        if Image is None:
            sys.exit("build: --publish needs Pillow (pip install pillow): without it the screenshots go out unsmoothed")
        main()
        sync_firmware()
        subprocess.run(["sf", "publish", str(DIST), "--profile", profile, "--space", space,
                        "--mode", "website", "-y", "--wait"], check=True)
    else:
        main()
