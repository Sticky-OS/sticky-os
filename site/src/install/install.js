// One-click Web Serial installer for Sticky OS on the Seeed reTerminal Sticky.
// Uses self-hosted esptool-js (Apache-2.0) at 115200 baud (CH343 safe), verifies
// the firmware image's SHA-256 before writing, and hands off to /setup/.
import { ESPLoader, Transport } from './esptool.js';

const FILTERS = [
  { usbVendorId: 0x1a86 }, // WCH CH343 / CH34x USB-to-UART on reTerminal Sticky
  { usbVendorId: 0x303a }, // Native Espressif USB-Serial/JTAG
];

const $ = (id) => document.getElementById(id);
const workspace = $('inst-workspace');
const btn = $('inst-btn');
const setupLink = $('inst-setup');
const metaEl = $('inst-meta');
const unsupportedEl = $('inst-unsupported');
const progBox = $('inst-prog');
const statusEl = $('inst-status');
const muteBtn = $('inst-mute');
const muteLabel = $('inst-mute-label');
const barEl = $('inst-bar');
const boardPct = $('inst-board-pct');
const stageCap = $('inst-stage-cap');
const doneEl = $('inst-done');
const errEl = $('inst-err');
const logEl = $('inst-log');

function setStage(stage, cap) {
  if (workspace) workspace.dataset.stage = stage;
  if (cap && stageCap) stageCap.textContent = cap;
}

let manifest = null;
let flashing = false;

// Uplifting, progress-reactive Web Audio soundtrack while flashing (0 KB assets, CSP-safe).
// Evolves across four stages as flash progress climbs (0% -> 100%) and finishes with a fanfare.
// Pauses on tab switch and resumes on return only if it was unmuted when hidden.
const music = (() => {
  // Uplifting D major progression: Dmaj7 -> Aadd9 -> Bm7 -> Gmaj7
  const PROG = [
    { bass: 146.83, arp: [293.66, 369.99, 440.00, 554.37, 587.33, 440.00, 369.99, 554.37], high: 880.00 }, // Dmaj7
    { bass: 110.00, arp: [220.00, 277.18, 329.63, 493.88, 440.00, 329.63, 277.18, 493.88], high: 659.25 }, // Aadd9
    { bass: 123.47, arp: [246.94, 293.66, 369.99, 440.00, 493.88, 369.99, 293.66, 440.00], high: 739.99 }, // Bm7
    { bass: 196.00, arp: [196.00, 246.94, 293.66, 369.99, 392.00, 293.66, 246.94, 369.99], high: 783.99 }, // Gmaj7
  ];
  let ctx = null, master = null, filter = null, noiseBuf = null;
  let timer = null, step = 0, playing = false, pausedByTab = false, progress = 0;

  const syncBtn = () => {
    if (!muteBtn) return;
    if (muteLabel) muteLabel.textContent = playing ? 'Mute music' : 'Play music';
    muteBtn.setAttribute('aria-pressed', playing ? 'false' : 'true');
    muteBtn.dataset.playing = playing ? 'true' : 'false';
  };

  const pluck = (freq, start, dur, vol, type = 'triangle') => {
    if (!ctx || !master) return;
    const osc = ctx.createOscillator();
    const g = ctx.createGain();
    osc.type = type;
    osc.frequency.setValueAtTime(freq, start);
    g.gain.setValueAtTime(0.0001, start);
    g.gain.linearRampToValueAtTime(vol, start + 0.015);
    g.gain.exponentialRampToValueAtTime(0.0001, start + dur);
    osc.connect(g);
    g.connect(master);
    osc.start(start);
    osc.stop(start + dur + 0.04);
  };

  const hat = (start, vol) => {
    if (!ctx || !master || !noiseBuf) return;
    const src = ctx.createBufferSource();
    src.buffer = noiseBuf;
    const hp = ctx.createBiquadFilter();
    hp.type = 'highpass';
    hp.frequency.value = 6500;
    const g = ctx.createGain();
    g.gain.setValueAtTime(vol, start);
    g.gain.exponentialRampToValueAtTime(0.0001, start + 0.045);
    src.connect(hp);
    hp.connect(g);
    g.connect(master);
    src.start(start);
    src.stop(start + 0.06);
  };

  const setProgress = (frac) => {
    progress = Math.max(0, Math.min(1, frac || 0));
    if (filter && ctx) {
      // Smoothly open brightness from 1400 Hz -> 4200 Hz as flashing approaches 100%
      filter.frequency.setTargetAtTime(1400 + progress * 2800, ctx.currentTime, 0.4);
    }
  };

  const tick = () => {
    if (!ctx || !playing) return;
    const bar = Math.floor(step / 8) % PROG.length;
    const beat = step % 8;
    const chord = PROG[bar];
    const t = ctx.currentTime + 0.03;

    // Layer 1 (0%+): bright marimba/pluck arpeggio
    const lift = progress >= 0.75 && beat % 2 === 1 ? 2 : 1;
    pluck(chord.arp[beat] * lift, t, 0.48, 0.14, 'triangle');

    // Layer 2 (20%+): warm bass pulse on beats 0 & 4
    if (progress >= 0.20 && (beat === 0 || beat === 4)) {
      pluck(chord.bass, t, 0.95, 0.20, 'sine');
    }

    // Layer 3 (50%+): light brushed rhythm + sparkling upper bell
    if (progress >= 0.50) {
      if (beat % 2 === 1) hat(t, 0.035);
      if (beat === 0 || beat === 6) pluck(chord.high, t, 0.7, 0.07, 'sine');
    }

    // Layer 4 (75%+): uplifting harmonic fifth shimmer
    if (progress >= 0.75 && beat === 2) {
      pluck(chord.high * 1.5, t, 0.85, 0.06, 'sine');
    }
    step++;
  };

  const start = () => {
    if (playing || document.hidden) return;
    const AC = window.AudioContext || window.webkitAudioContext;
    if (!AC) return;
    try {
      if (!ctx) {
        ctx = new AC();
        master = ctx.createGain();
        filter = ctx.createBiquadFilter();
        filter.type = 'lowpass';
        filter.frequency.value = 1400 + progress * 2800;
        master.connect(filter);
        filter.connect(ctx.destination);
        noiseBuf = ctx.createBuffer(1, Math.floor(ctx.sampleRate * 0.08), ctx.sampleRate);
        const ch = noiseBuf.getChannelData(0);
        for (let i = 0; i < ch.length; i++) ch[i] = Math.random() * 2 - 1;
      }
      if (ctx.state === 'suspended') ctx.resume();
      const now = ctx.currentTime;
      master.gain.cancelScheduledValues(now);
      master.gain.setValueAtTime(0.0001, now);
      master.gain.linearRampToValueAtTime(0.20, now + 0.4);
      playing = true;
      tick();
      timer = setInterval(tick, 275); // ~109 BPM uplifting eighth-note pulse
      syncBtn();
    } catch {}
  };

  const stop = (chime = false, fromTab = false) => {
    if (timer) { clearInterval(timer); timer = null; }
    const wasPlaying = playing;
    playing = false;
    if (!fromTab) pausedByTab = false;
    syncBtn();
    if (!ctx || !master) return;
    const now = ctx.currentTime;
    if (chime && wasPlaying) {
      // Celebratory D-major ascending fanfare chime
      [587.33, 739.99, 880.00, 1174.66].forEach((f, i) => pluck(f, now + i * 0.11, 1.2, 0.17, 'triangle'));
      master.gain.setValueAtTime(0.20, now + 1.2);
      master.gain.linearRampToValueAtTime(0.0001, now + 1.8);
    } else {
      master.gain.cancelScheduledValues(now);
      master.gain.linearRampToValueAtTime(0.0001, now + 0.2);
    }
  };

  document.addEventListener('visibilitychange', () => {
    if (document.hidden) {
      if (playing) { pausedByTab = true; stop(false, true); }
    } else if (pausedByTab && flashing) {
      pausedByTab = false;
      start();
    } else {
      pausedByTab = false;
    }
  });

  if (muteBtn) {
    muteBtn.addEventListener('click', () => {
      pausedByTab = false;
      if (playing) stop(false);
      else start();
    });
  }

  return { start, stop, setProgress };
})();

function appendLog(line) {
  if (!logEl) return;
  logEl.textContent += line;
  logEl.scrollTop = logEl.scrollHeight;
}

function setStatus(text, pct = null) {
  statusEl.textContent = text;
  if (pct != null) barEl.value = Math.max(0, Math.min(100, pct));
}

function showError(msg) {
  errEl.textContent = msg;
  errEl.hidden = false;
}

async function sha256Hex(bytes) {
  const digest = await crypto.subtle.digest('SHA-256', bytes);
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

async function loadManifest() {
  try {
    const r = await fetch('../firmware/manifest.json', { cache: 'no-store' });
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    manifest = await r.json();
    const mb = (manifest.size / 1048576).toFixed(1);
    metaEl.textContent = `Full image v${manifest.version} · ${mb} MB · SHA-256 verified before flashing`;
    btn.textContent = `Install Sticky OS v${manifest.version}`;
  } catch {
    metaEl.textContent = 'Firmware image is not hosted on this preview yet. Download sticky-os-full.bin from GitHub Releases below.';
    btn.disabled = true;
  }
}

if (!('serial' in navigator)) {
  unsupportedEl.hidden = false;
  btn.disabled = true;
}

loadManifest();

btn.addEventListener('click', async () => {
  if (flashing || !manifest) return;
  flashing = true;
  errEl.hidden = true;
  doneEl.hidden = false;
  doneEl.hidden = true;
  setupLink.hidden = true;
  progBox.hidden = false;
  logEl.textContent = '';
  btn.disabled = true;

  let transport = null;
  let wakeLock = null;
  try {
    if ('wakeLock' in navigator) {
      try { wakeLock = await navigator.wakeLock.request('screen'); } catch {}
    }
    setStatus('1/4 · Choose your reTerminal Sticky in the browser popup…', 2);
    const port = await navigator.serial.requestPort({ filters: FILTERS });
    setStage('flashing', 'Flashing over USB at 115200 baud—keep the cable connected.');
    if (boardPct) boardPct.textContent = '0%';
    music.setProgress(0);
    music.start();

    setStatus(`2/4 · Downloading Sticky OS v${manifest.version} and verifying SHA-256…`, 8);
    const resp = await fetch(`../firmware/${manifest.file}`, { cache: 'no-store' });
    if (!resp.ok) throw new Error(`Could not download firmware (HTTP ${resp.status}).`);
    const bytes = new Uint8Array(await resp.arrayBuffer());
    if (manifest.size && bytes.length !== manifest.size) {
      throw new Error(`Firmware size mismatch (${bytes.length} vs ${manifest.size} bytes).`);
    }
    if (manifest.sha256) {
      const got = await sha256Hex(bytes);
      if (got !== manifest.sha256.toLowerCase()) {
        throw new Error('Firmware SHA-256 check failed. Refusing to flash.');
      }
      appendLog(`SHA-256 verified: ${got}\n`);
    }

    setStatus('3/4 · Entering ESP32-S3 bootloader at 115200 baud…', 14);
    const baud = manifest.baud || 115200;
    transport = new Transport(port, false);
    const esploader = new ESPLoader({
      transport,
      baudrate: baud,
      romBaudrate: baud, // skip port reopen on CH343 so EN/IO0 stay steady
      terminal: {
        clean: () => { logEl.textContent = ''; },
        writeLine: (d) => appendLog(d + '\n'),
        write: (d) => appendLog(d),
      },
    });

    const chip = await esploader.main('default_reset');
    appendLog(`Detected chip: ${chip}\n`);
    if (!/esp32-?s3/i.test(chip)) {
      throw new Error(`Connected board is ${chip}, not an ESP32-S3 (Seeed reTerminal Sticky). Stopped before writing.`);
    }

    const t0 = Date.now();
    await esploader.writeFlash({
      fileArray: [{ data: bytes, address: manifest.offset ?? 0 }],
      flashMode: 'keep',
      flashFreq: 'keep',
      flashSize: 'keep',
      eraseAll: false,
      compress: true,
      reportProgress: (_idx, written, total) => {
        const frac = total ? written / total : 0;
        music.setProgress(frac);
        const pct = 15 + Math.round(frac * 82);
        if (boardPct) boardPct.textContent = `${Math.round(frac * 100)}%`;
        const secs = (Date.now() - t0) / 1000;
        let eta = '';
        if (secs > 3 && frac > 0.02) {
          const left = Math.max(1, Math.round((secs / frac) - secs));
          eta = left > 90 ? ` (~${Math.ceil(left / 60)} min left)` : ` (~${left} s left)`;
        }
        setStatus(`3/4 · Flashing Sticky OS… ${Math.round(frac * 100)}%${eta}`, pct);
      },
    });

    setStatus('4/4 · Restarting board into Sticky OS…', 99);
    // esptool-js HardReset only calls setRTS(false) without asserting RTS first,
    // leaving CH343 boards stuck in the stub bootloader. Pulse EN/RTS explicitly:
    await transport.setDTR(false);
    await transport.setRTS(true);
    await new Promise((r) => setTimeout(r, 120));
    await transport.setRTS(false);
    await new Promise((r) => setTimeout(r, 100));
    await transport.disconnect();
    transport = null;

    setStatus('Done! Sticky OS is installed.', 100);
    setStage('done', 'Sticky OS is installed—open the Setup App to add WiFi and apps.');
    music.stop(true);
    doneEl.hidden = false;
    setupLink.hidden = false;
  } catch (e) {
    music.stop(false);
    setStage('ready', 'Works straight from Seeed’s stock firmware—no buttons to hold.');
    if (e?.name === 'NotFoundError') {
      progBox.hidden = true;
      showError('No board selected. Plug in your Sticky with a USB-C data cable and try again.');
    } else {
      showError(e?.message || String(e));
      appendLog(`\nError: ${e?.message || e}\n`);
    }
    if (transport) {
      try { await transport.disconnect(); } catch {}
    }
  } finally {
    if (wakeLock) { try { await wakeLock.release(); } catch {} }
    flashing = false;
    btn.disabled = false;
  }
});
