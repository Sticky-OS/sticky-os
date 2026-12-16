// One-click Web Serial installer for Sticky OS on the Seeed reTerminal Sticky.
// Uses self-hosted esptool-js (Apache-2.0) at 115200 baud (CH343 safe), verifies
// the firmware image's SHA-256 before writing, and hands off to /setup/.
import { ESPLoader, Transport } from './esptool.js';

const FILTERS = [
  { usbVendorId: 0x1a86 }, // WCH CH343 / CH34x USB-to-UART on reTerminal Sticky
  { usbVendorId: 0x303a }, // Native Espressif USB-Serial/JTAG
];

const $ = (id) => document.getElementById(id);
const btn = $('inst-btn');
const setupLink = $('inst-setup');
const metaEl = $('inst-meta');
const unsupportedEl = $('inst-unsupported');
const progBox = $('inst-prog');
const statusEl = $('inst-status');
const muteBtn = $('inst-mute');
const barEl = $('inst-bar');
const doneEl = $('inst-done');
const errEl = $('inst-err');
const logEl = $('inst-log');

let manifest = null;
let flashing = false;

// Gentle Web Audio ambient soundtrack while flashing (0 KB assets, CSP-safe).
// Closes automatically when the user switches tabs, clicks Mute, or flashing ends.
const music = (() => {
  const CHORDS = [
    [261.63, 329.63, 392.00, 493.88], // Cmaj7
    [220.00, 261.63, 329.63, 392.00], // Am7
    [174.61, 220.00, 261.63, 329.63], // Fmaj7
    [196.00, 246.94, 293.66, 392.00], // G6
  ];
  let ctx = null, master = null, timer = null, step = 0, playing = false, pausedByTab = false;

  const syncBtn = () => {
    if (!muteBtn) return;
    muteBtn.textContent = playing ? 'Mute music' : 'Play music';
    muteBtn.setAttribute('aria-pressed', playing ? 'false' : 'true');
  };

  const playNote = (freq, start, dur, vol) => {
    if (!ctx || !master) return;
    const osc = ctx.createOscillator();
    const g = ctx.createGain();
    osc.type = 'sine';
    osc.frequency.setValueAtTime(freq, start);
    g.gain.setValueAtTime(0.0001, start);
    g.gain.exponentialRampToValueAtTime(vol, start + 0.18);
    g.gain.exponentialRampToValueAtTime(0.0001, start + dur);
    osc.connect(g);
    g.connect(master);
    osc.start(start);
    osc.stop(start + dur + 0.05);
  };

  const tick = () => {
    if (!ctx || !playing) return;
    const chord = CHORDS[Math.floor(step / 2) % CHORDS.length];
    const t = ctx.currentTime + 0.05;
    if (step % 2 === 0) {
      playNote(chord[0] * 0.5, t, 3.8, 0.22);
      playNote(chord[1], t + 0.08, 3.4, 0.14);
      playNote(chord[2], t + 0.16, 3.2, 0.12);
    } else {
      const top = chord[(step + 1) % chord.length] * (step % 4 === 3 ? 2 : 1);
      playNote(top, t, 2.4, 0.11);
      playNote(chord[3], t + 0.65, 2.0, 0.09);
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
        const lp = ctx.createBiquadFilter();
        lp.type = 'lowpass';
        lp.frequency.value = 1100;
        master.connect(lp);
        lp.connect(ctx.destination);
      }
      if (ctx.state === 'suspended') ctx.resume();
      const now = ctx.currentTime;
      master.gain.cancelScheduledValues(now);
      master.gain.setValueAtTime(0.0001, now);
      master.gain.linearRampToValueAtTime(0.16, now + 0.6);
      playing = true;
      tick();
      timer = setInterval(tick, 2200);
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
      playNote(523.25, now + 0.02, 1.1, 0.18); // C5
      playNote(659.25, now + 0.20, 1.3, 0.18); // E5
      master.gain.setValueAtTime(0.16, now + 1.1);
      master.gain.linearRampToValueAtTime(0.0001, now + 1.6);
    } else {
      master.gain.cancelScheduledValues(now);
      master.gain.linearRampToValueAtTime(0.0001, now + 0.25);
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

  return { start, stop };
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
        const pct = 15 + Math.round(frac * 82);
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
    music.stop(true);
    doneEl.hidden = false;
    setupLink.hidden = false;
  } catch (e) {
    music.stop(false);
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
