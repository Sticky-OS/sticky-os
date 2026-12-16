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
const barEl = $('inst-bar');
const doneEl = $('inst-done');
const errEl = $('inst-err');
const logEl = $('inst-log');

let manifest = null;
let flashing = false;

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
    doneEl.hidden = false;
    setupLink.hidden = false;
  } catch (e) {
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
