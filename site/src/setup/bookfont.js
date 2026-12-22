// A font for the Books app, made in the browser: a .ttf or .otf (up to four,
// one a style) to the board's font file (.sbf, firmware/sticky-os/bookfontpack.h),
// which Books reads from the card's /fonts folder.
//
// The ready-made fonts on the site are made by firmware/tools/bookfont with
// FreeType's hinted black and white. Here the browser draws each letter and
// it is cut to black and white at half its ink, which reads a little heavier
// (thin strokes would break apart if it were cut lighter). Everything else is
// as the tool does it: the fonts sized to FreeSerif's x-height at each text
// size, a space at least half the x-height wide, a letter the font lacks
// marked so the board draws FreeSerif's.

// The letters beyond ASCII every font has, in the firmware's order
// (src/fonts/ExtCodes.h, written by firmware/tools/fontext/make.sh).
export const EXT_CODES = (() => {
  const c = [];
  for (let i = 0xa0; i <= 0x17f; i++) c.push(i);   // Latin-1 Supplement, Latin Extended-A
  c.push(0x218, 0x219, 0x21a, 0x21b);                // Romanian Ș ș Ț ț
  for (let i = 0x400; i <= 0x45f; i++) c.push(i);    // Cyrillic
  c.push(0x2013, 0x2014, 0x2018, 0x2019, 0x201a, 0x201c, 0x201d, 0x201e, 0x2022, 0x2026, 0x2039, 0x203a, 0x20ac, 0x2116, 0x2122, 0x2212);
  return c;
})();

export const SBF_FACES = 30, SBF_ASCII = 95, SBF_NAME = 32;
export const DPI = 141;
// FreeSerif's x-heights (bookfonts.h's fonts): the seven text sizes in regular,
// italic, bold and bold italic, then the two heading bolds (24 and 28 pt).
export const TARGET_X = [8, 9, 10, 11, 13, 15, 18, 8, 9, 10, 11, 13, 15, 18, 8, 9, 10, 12, 14, 15, 18, 8, 9, 10, 12, 13, 15, 18, 21, 24];
export const STYLES = ['regular', 'italic', 'bold', 'bolditalic'];
export const MAX_FONT_BYTES = 15 * 1024 * 1024;

// ---- reading a font file (TrueType or OpenType): its name, style, line height and letters

export function parseFont(bytes) {
  const b = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
  if (b.length < 12) throw new Error('This isn’t a font file.');
  const tag = v.getUint32(0);
  if (tag === 0x774f4646 || tag === 0x774f4632) throw new Error('This is a web font (WOFF). Use the .ttf or .otf file.');
  if (tag === 0x74746366) throw new Error('This is a font collection (.ttc). Use a single .ttf or .otf file.');
  if (tag !== 0x00010000 && tag !== 0x4f54544f && tag !== 0x74727565) throw new Error('This isn’t a .ttf or .otf font file.');
  const n = v.getUint16(4), tables = {};
  if (12 + n * 16 > b.length) throw new Error('The font file is cut off.');
  for (let i = 0; i < n; i++) {
    const at = 12 + i * 16, name = String.fromCharCode(b[at], b[at + 1], b[at + 2], b[at + 3]);
    const off = v.getUint32(at + 8), len = v.getUint32(at + 12);
    if (off + len > b.length) throw new Error('The font file is cut off.');
    tables[name] = { off, len };
  }
  for (const t of ['head', 'hhea', 'cmap']) if (!tables[t]) throw new Error(`The font has no ${t} table.`);
  const u16 = (o) => v.getUint16(o), i16 = (o) => v.getInt16(o), u32 = (o) => v.getUint32(o);
  const unitsPerEm = u16(tables.head.off + 18);
  const h = tables.hhea.off, ascender = i16(h + 4), descender = i16(h + 6), lineGap = i16(h + 8);
  if (!unitsPerEm) throw new Error('The font’s measures are broken.');

  // cmap: the code points it has (format 4 and 12; Windows Unicode or Unicode).
  const cps = new Set(), c = tables.cmap.off, nSub = u16(c + 2);
  const subs = [];
  for (let i = 0; i < nSub; i++) {
    const p = u16(c + 4 + i * 8), e = u16(c + 6 + i * 8), off = c + u32(c + 8 + i * 8);
    if (off + 4 > b.length) continue;
    if (p === 0 || (p === 3 && (e === 1 || e === 10))) subs.push(off);
  }
  for (const off of subs) {
    const fmt = u16(off);
    if (fmt === 4) {
      const segs = u16(off + 6) / 2, ends = off + 14, starts = ends + segs * 2 + 2, deltas = starts + segs * 2, ranges = deltas + segs * 2;
      if (ranges + segs * 2 > b.length) continue;
      for (let s = 0; s < segs; s++) {
        const end = u16(ends + s * 2), start = u16(starts + s * 2), delta = i16(deltas + s * 2), ro = u16(ranges + s * 2);
        for (let cp = start; cp <= end && cp !== 0xffff; cp++) {
          let g;
          if (!ro) g = (cp + delta) & 0xffff;
          else {
            const at = ranges + s * 2 + ro + (cp - start) * 2;
            g = at + 2 <= b.length ? u16(at) : 0;
            if (g) g = (g + delta) & 0xffff;
          }
          if (g) cps.add(cp);
        }
      }
    } else if (fmt === 12) {
      const groups = u32(off + 12);
      if (off + 16 + groups * 12 > b.length) continue;
      for (let g = 0; g < groups; g++) {
        const start = u32(off + 16 + g * 12), end = u32(off + 20 + g * 12), first = u32(off + 24 + g * 12);
        for (let cp = start; cp <= end && cp <= 0x2fff; cp++) if (first + (cp - start)) cps.add(cp);
      }
    }
  }
  if (!cps.size) throw new Error('The font has no letters the board can use.');

  // name: the family and the style (typographic ones first).
  const names = {};
  if (tables.name) {
    const t = tables.name.off, count = u16(t + 2), strings = t + u16(t + 4);
    for (let i = 0; i < count; i++) {
      const r = t + 6 + i * 12, p = u16(r), id = u16(r + 6), len = u16(r + 8), off = strings + u16(r + 10);
      if (![1, 2, 16, 17].includes(id) || names[id] || off + len > b.length) continue;
      if (p === 3 || p === 0) {
        let s = '';
        for (let k = 0; k + 1 < len; k += 2) s += String.fromCharCode(u16(off + k));
        names[id] = s;
      } else if (p === 1) names[id] = String.fromCharCode(...b.subarray(off, off + len));
    }
  }
  const family = (names[16] || names[1] || '').trim(), sub = (names[17] || names[2] || 'Regular').trim();
  const s = sub.toLowerCase(), bold = /bold|black|heavy|semibold|extrabold/.test(s), italic = /italic|oblique/.test(s);
  return { family, subfamily: sub, style: (italic ? 1 : 0) | (bold ? 2 : 0), unitsPerEm, ascender, descender, lineGap, cps };
}

// ---- drawing the letters (in the browser)

// A drawer of one style's letters with a canvas: raster(pt, cp) -> {w, h, adv, xo, yo, bits}.
// `family` is a CSS family the page has loaded (document.fonts.add()).
export function canvasRaster(family, cut = 128) {
  let c, x, at = -1;
  return (pt, cp) => {
    const px = pt * DPI / 72, pad = Math.ceil(px * 0.6), S = Math.ceil(px * 2.6) + pad;
    if (!c || c.width < S) { c = new OffscreenCanvas(S, S); x = c.getContext('2d', { willReadFrequently: true }); at = -1; }
    if (at !== pt) { x.font = `${px}px "${family}"`; x.textBaseline = 'alphabetic'; x.fillStyle = '#000'; at = pt; }
    const ch = String.fromCodePoint(cp), W = c.width, base = Math.ceil(px * 1.6);
    const adv = Math.round(x.measureText(ch).width);
    x.clearRect(0, 0, W, W);
    x.fillText(ch, pad, base);
    const a = x.getImageData(0, 0, W, W).data;
    let x0 = W, y0 = W, x1 = -1, y1 = -1;
    for (let y = 0; y < W; y++) for (let i = 0; i < W; i++) if (a[(y * W + i) * 4 + 3] >= cut) {
      if (i < x0) x0 = i; if (i > x1) x1 = i; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    if (x1 < 0) return { w: 0, h: 0, adv, xo: 0, yo: 1, bits: new Uint8Array(0) };
    const w = x1 - x0 + 1, h = y1 - y0 + 1, bits = new Uint8Array(Math.ceil(w * h / 8));
    let k = 0;
    for (let y = y0; y <= y1; y++) for (let i = x0; i <= x1; i++, k++) if (a[(y * W + i) * 4 + 3] >= cut) bits[k >> 3] |= 0x80 >> (k & 7);
    return { w, h, adv, xo: x0 - pad, yo: y0 - base, bits };
  };
}

// ---- making the font file

const clampByte = (n) => Math.max(-128, Math.min(127, n));

// The board's font file from up to four styles. styles[s] = {info: parseFont(), raster} or
// null (made from the regular one, which must be there). onProgress(done, of).
export async function makeBookFont(name, styles, { onProgress = () => {}, yieldEvery = 1 } = {}) {
  const reg = styles[0];
  if (!reg) throw new Error('The regular style is needed.');
  const nm = new TextEncoder().encode(name.trim() || reg.info.family || 'My font');
  const style = (s) => styles[s] || (s === 3 ? styles[2] || styles[1] : null) || reg;
  const xHeight = (st, pt) => { const g = st.raster(pt, 0x78); return g.h ? -g.yo : 0; };
  const faces = [];
  let done = 0;
  for (let i = 0; i < SBF_FACES; i++) {
    const st = style(i < 28 ? Math.floor(i / 7) : 2);
    const from = i % 7 && i < 28 ? faces[i - 1].pt + 1 : i === 29 ? faces[28].pt + 1 : 6;
    let pt = from, best = 1e9;
    for (let p = from; p <= 60; p++) {
      const d = Math.abs(xHeight(st, p) - TARGET_X[i]);
      if (d < best) best = d, pt = p;
      if (xHeight(st, p) > TARGET_X[i] + 2) break;
    }
    faces.push(face(st, pt));
    onProgress(++done, SBF_FACES);
    if (done % yieldEvery === 0) await new Promise((r) => setTimeout(r, 0));
  }
  return writeBookFont(nm.subarray(0, SBF_NAME - 1), faces);
}

function face(st, pt) {
  const { info, raster } = st, px = pt * DPI / 72;
  const glyph = (cp) => info.cps.has(cp) ? raster(pt, cp) : { w: 0, h: 0, adv: 0, xo: 0, yo: 0, bits: new Uint8Array(0), missing: 1 };
  const ascii = [];
  for (let c = 0x20; c < 0x7f; c++) ascii.push(glyph(c));
  const ext = EXT_CODES.map(glyph);
  if (ascii[0x78 - 0x20].missing) throw new Error('The font has no letter x.');
  const reach = (s, down) => Math.max(0, ...[...s].map((ch) => { const g = ascii[ch.charCodeAt(0) - 0x20]; return g.h ? (down ? g.yo + g.h : -g.yo) : 0; }));
  let top = 0, bottom = 0;
  for (const g of [...ascii, ...ext]) if (g.h) top = Math.max(top, -g.yo), bottom = Math.max(bottom, g.yo + g.h);
  const xH = reach('xvwz');
  if (ascii[0].missing) ascii[0] = { ...ascii[0], missing: 0 };
  ascii[0].adv = Math.max(ascii[0].adv, Math.round(xH / 2 + 0.01));
  const yAdvance = Math.round((info.ascender - info.descender + info.lineGap) * px / info.unitsPerEm);
  return {
    pt, ascii, ext,
    m: [pt, yAdvance, reach('bdfhkl'), reach('gjpqy', 1), xH, reach('HIEX'), top, bottom, ascii[0].adv].map((n) => Math.max(0, Math.min(255, n))),
  };
}

// The bytes of a font file (bookfontpack.h's format) from faces as face() makes them.
export function writeBookFont(nameBytes, faces) {
  const blocks = faces.map((f) => {
    let aBits = 0, eBits = 0;
    for (const g of f.ascii) aBits += g.missing ? 0 : g.bits.length;
    for (const g of f.ext) eBits += g.missing ? 0 : g.bits.length;
    if (aBits > 0xffff) throw new Error('The letters are too big for the board.');
    const out = new Uint8Array(8 + SBF_ASCII * 8 + EXT_CODES.length * 12 + aBits + eBits), v = new DataView(out.buffer);
    v.setUint32(0, aBits, true), v.setUint32(4, eBits, true);
    let off = 0, p = 8;
    for (const g of f.ascii) {
      const ok = !g.missing && g.w < 256 && g.h < 256 && g.adv < 256;
      v.setUint16(p, ok ? off : 0, true);
      out.set([ok ? g.w : 0, ok ? g.h : 0, ok ? g.adv : 0, clampByte(ok ? g.xo : 0) & 255, clampByte(ok ? g.yo : 0) & 255, ok ? 0 : 1], p + 2);
      p += 8;
      if (!g.missing) off += g.bits.length;
    }
    off = 0;
    for (const g of f.ext) {
      const ok = !g.missing && g.w < 256 && g.h < 256 && g.adv < 256;
      v.setUint32(p, ok ? off : 0, true);
      out.set([ok ? g.w : 0, ok ? g.h : 0, ok ? g.adv : 0, clampByte(ok ? g.xo : 0) & 255, clampByte(ok ? g.yo : 0) & 255, ok ? 0 : 1], p + 4);
      p += 12;
      if (!g.missing) off += g.bits.length;
    }
    for (const g of f.ascii) if (!g.missing) out.set(g.bits, p), p += g.bits.length;
    for (const g of f.ext) if (!g.missing) out.set(g.bits, p), p += g.bits.length;
    return out;
  });
  const head = 16 + SBF_NAME, dir = SBF_FACES * 20;
  const total = head + dir + blocks.reduce((n, x) => n + x.length, 0);
  const out = new Uint8Array(total), v = new DataView(out.buffer);
  out.set([0x53, 0x42, 0x46, 0x31]);  // SBF1
  v.setUint16(4, 1, true), v.setUint16(6, SBF_FACES, true), v.setUint16(8, SBF_ASCII, true), v.setUint16(10, EXT_CODES.length, true);
  out.set(nameBytes.subarray(0, SBF_NAME - 1), 16);
  let at = head + dir;
  blocks.forEach((blk, i) => {
    const d = head + i * 20;
    out.set(faces[i].m, d);
    v.setUint32(d + 12, at, true), v.setUint32(d + 16, blk.length, true);
    out.set(blk, at);
    at += blk.length;
  });
  return out;
}

// A font file's name and size, or null: not one (the header only).
export function readBookFontHead(bytes) {
  const b = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (b.length < 48 || String.fromCharCode(b[0], b[1], b[2], b[3]) !== 'SBF1') return null;
  const end = b.subarray(16, 48).indexOf(0);
  return { name: new TextDecoder().decode(b.subarray(16, end < 0 ? 47 : 16 + end)), version: b[4] | b[5] << 8 };
}

// A file name on the card for a font: lower case, a-z 0-9 and dashes, .sbf.
export function bookFontFileName(name) {
  const base = name.normalize('NFKD').replace(/[\u0300-\u036f]/g, '').toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 24);
  return (base || 'font') + '.sbf';
}

// The ready-made fonts on the site (site/src/fonts/books, made by
// firmware/tools/bookfont/make.sh), with why each is there.
export const READY_FONTS = [
  { file: 'literata.sbf', name: 'Literata', why: 'Drawn for reading on screens (Google Play Books’ font). Calm and even; all the board’s languages.',
    from: 'Literata, by TypeTogether for Google', licence: 'SIL Open Font License' },
  { file: 'sturdy-serif.sbf', name: 'Sturdy Serif', why: 'Strong serifs and plain shapes that hold up on this screen; all the board’s languages.',
    from: 'Charis SIL, by SIL International', licence: 'SIL Open Font License' },
  { file: 'atkinson-hyperlegible.sbf', name: 'Atkinson Hyperlegible', why: 'For low vision: letters that are hard to mix up (I l 1, O 0). No Cyrillic: those letters come from FreeSerif.',
    from: 'Atkinson Hyperlegible, by the Braille Institute', licence: 'SIL Open Font License' },
  { file: 'weighted-sans.sbf', name: 'Weighted Sans', why: 'Heavy, wide letters, made for readers with dyslexia. Some find it easier; studies haven’t found it faster. Fewer words a line.',
    from: 'OpenDyslexic, by Abbie Gonzalez', licence: 'SIL Open Font License' },
];
