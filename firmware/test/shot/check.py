#!/usr/bin/env python3
"""Decodes shot_test's PNGs with Python's own zlib (no Pillow) and compares every pixel
with the panel's buffer turned as firmware/tools/board.py turns it (PIL's transposes:
1 a quarter anticlockwise, 2 a half, 3 a quarter clockwise)."""
import glob
import os
import struct
import sys
import zlib

NW, NH = 800, 480


def chunks(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG signature"
    i = 8
    while i < len(data):
        n, = struct.unpack(">I", data[i:i + 4])
        kind, body = data[i + 4:i + 8], data[i + 8:i + 8 + n]
        crc, = struct.unpack(">I", data[i + 8 + n:i + 12 + n])
        assert zlib.crc32(kind + body) == crc, f"{kind} CRC"
        yield kind, body
        i += 12 + n


def decode(path):
    data = open(path, "rb").read()
    parts = list(chunks(data))
    assert [k for k, _ in parts] == [b"IHDR", b"IDAT", b"IEND"], [k for k, _ in parts]
    w, h, depth, colour, comp, filt, inter = struct.unpack(">IIBBBBB", parts[0][1])
    assert (colour, comp, filt, inter) == (0, 0, 0, 0)
    raw = zlib.decompress(parts[1][1])  # checks the Adler-32 too
    row = (w * depth + 7) // 8
    assert len(raw) == h * (row + 1), "scanline bytes"
    px = []
    for y in range(h):
        line = raw[y * (row + 1):(y + 1) * (row + 1)]
        assert line[0] == 0, "filter byte"
        for x in range(w):
            per = 8 // depth
            px.append(line[1 + x // per] >> ((per - 1 - x % per) * depth) & ((1 << depth) - 1))
    return w, h, depth, px


def panel(raw, depth):
    per, row = 8 // depth, NW * depth // 8
    return lambda x, y: raw[y * row + x // per] >> ((per - 1 - x % per) * depth) & ((1 << depth) - 1)


def main(out):
    failed = 0
    pngs = sorted(glob.glob(os.path.join(out, "*.png")))
    assert pngs, "no PNGs"
    for p in pngs:
        rot = int(p[-5])
        try:
            w, h, depth, px = decode(p)
            at = panel(open(p[:-4] + ".raw", "rb").read(), depth)
            W, H = (NH, NW) if rot in (1, 3) else (NW, NH)
            assert (w, h) == (W, H), f"size {w} x {h}"
            for y in range(H):
                for x in range(W):
                    # PIL: ROTATE_90 is (x, y) <- (NW-1-y, x); ROTATE_180 (NW-1-x, NH-1-y); ROTATE_270 (y, NH-1-x)
                    sx, sy = {0: (x, y), 1: (NW - 1 - y, x), 2: (NW - 1 - x, NH - 1 - y), 3: (y, NH - 1 - x)}[rot]
                    if px[y * W + x] != at(sx, sy):
                        raise AssertionError(f"pixel {x},{y}")
            print(f"{os.path.basename(p)}: ok")
        except AssertionError as e:
            print(f"FAIL {os.path.basename(p)}: {e}")
            failed += 1
    print(f"shot check: {failed} failed" if failed else "shot check: all passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
