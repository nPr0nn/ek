// cr_probe: ff_probe's twin for Chromium. Opens a page in a real Chromium
// window (a throwaway profile, WebGPU on) over the DevTools protocol,
// prints its console with timestamps and a few page facts, and can screenshot.
// Headless Chromium has no GPU process on this machine, so this always opens a
// window. It runs under X11 with Vulkan: under Wayland Chromium refuses Vulkan
// and WebGPU gets SwiftShader (CPU rendering; CR_FLAGS='--ozone-platform=wayland'
// shows it). Needs Node 22+ (WebSocket) and Chromium.
//
//   node tools/testing/cr_probe.mjs <url> [--shot out.png] [--wait ms] [--port n]
//
//   --wait ms           how long to let the page run before probing (default 5000)
//   CR_FLAGS='--a --b'  extra Chromium flags
//   CR_LOG=path         save Chromium's own stdout/stderr there (GPU process errors)
//   CR_EVAL='js'        run this in the page after the wait (awaited; its value is printed), then wait
//                       CR_EVAL_WAIT ms (default 500) before probing: drive the page (drop a File on the
//                       canvas, type in a field, location.reload() to check what survives a reload)
//
// Exit status: 0, or 1 if Chromium or the page could not be reached. It does
// not judge the page: grep its output.
import { spawn } from 'node:child_process';
import { mkdtempSync, writeFileSync, rmSync, openSync } from 'node:fs';
import { join } from 'node:path';
import { tmpdir } from 'node:os';

const args = process.argv.slice(2);
const flag = (name, fallback) => {
  const i = args.indexOf(name);
  return i >= 0 ? args[i + 1] : fallback;
};
const url = args.find((a, i) => !a.startsWith('--') && !(i > 0 && args[i - 1].startsWith('--')));
if (!url) {
  console.error('usage: node tools/testing/cr_probe.mjs <url> [--shot out.png] [--wait ms] [--port n]');
  process.exit(1);
}
const shot = flag('--shot');
const waitMs = Number(flag('--wait', '5000'));
const port = Number(flag('--port', '9334'));

const profile = mkdtempSync(join(tmpdir(), 'ek-cr-probe-'));
const log = process.env.CR_LOG ? openSync(process.env.CR_LOG, 'w') : 'ignore';
const cr = spawn('chromium', [
  `--user-data-dir=${profile}`, `--remote-debugging-port=${port}`, '--no-first-run', '--no-default-browser-check',
  '--ozone-platform=x11', '--enable-features=Vulkan', '--use-angle=vulkan', '--enable-unsafe-webgpu',
  ...(process.env.CR_FLAGS ?? '').split(' ').filter(Boolean), 'about:blank',
], { stdio: ['ignore', log, log] });
const T0 = Date.now();
const stamp = () => `+${((Date.now() - T0) / 1000).toFixed(1)}s`;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let done = false;
cr.on('exit', (code, signal) => {
  if (!done) console.log(`${stamp()} cr_probe: Chromium exited early (${signal ?? `status ${code}`})`);
});

function finish(code) {
  done = true;
  cr.kill();
  setTimeout(() => {
    rmSync(profile, { recursive: true, force: true });
    process.exit(code);
  }, 500);
}

/** @type {WebSocket | null} */
let ws = null;
for (let i = 0; i < 80 && !ws; i++) {
  await sleep(250);
  try {
    const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    const page = targets.find((t) => t.type === 'page');
    if (!page) continue;
    const sock = new WebSocket(page.webSocketDebuggerUrl);
    await new Promise((res, rej) => { sock.onopen = res; sock.onerror = rej; });
    ws = sock;
  } catch { /* not up yet */ }
}
if (!ws) {
  console.error('cr_probe: no DevTools connection to Chromium');
  finish(1);
}

let id = 0;
const pending = new Map();
ws.onmessage = (m) => {
  const msg = JSON.parse(m.data);
  if (msg.id && pending.has(msg.id)) {
    pending.get(msg.id)(msg);
    pending.delete(msg.id);
  } else if (msg.method === 'Runtime.consoleAPICalled') {
    const p = msg.params;
    const text = p.args.map((a) => a.value ?? a.description ?? JSON.stringify(a)).join(' ');
    console.log(`${stamp()} [console/${p.type}] ${text}`);
  } else if (msg.method === 'Runtime.exceptionThrown') {
    const d = msg.params.exceptionDetails;
    console.log(`${stamp()} [exception] ${d.exception?.description ?? d.text}`);
  } else if (msg.method === 'Inspector.targetCrashed') {
    console.log(`${stamp()} cr_probe: the page's renderer process crashed`);
  }
};
const send = (method, params = {}) => new Promise((res) => {
  const msgId = ++id;
  pending.set(msgId, res);
  ws.send(JSON.stringify({ id: msgId, method, params }));
});

await send('Runtime.enable');
await send('Inspector.enable');
await send('Page.enable');
const nav = await send('Page.navigate', { url });
if (nav.error || nav.result?.errorText) {
  console.error(`cr_probe: could not open ${url}: ${nav.error?.message ?? nav.result.errorText}`);
  finish(1);
}
await sleep(waitMs);
if (process.env.CR_EVAL) {
  const r = await send('Runtime.evaluate', { expression: process.env.CR_EVAL, awaitPromise: true, returnByValue: true });
  console.log('cr_probe eval:', JSON.stringify(r.result?.result?.value ?? r.result?.exceptionDetails?.text ?? null));
  await sleep(Number(process.env.CR_EVAL_WAIT ?? '500'));
}

const facts = await send('Runtime.evaluate', {
  awaitPromise: true, returnByValue: true,
  expression: `(async () => {
    const canvas = document.querySelector('canvas');
    const out = { isolated: globalThis.crossOriginIsolated, webgpu: 'gpu' in navigator,
      cores: navigator.hardwareConcurrency, canvas: canvas ? [canvas.width, canvas.height] : null,
      dpr: devicePixelRatio, panel: document.getElementById('panel')?.innerText || '' };
    if (navigator.gpu) {
      const a = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
      out.adapter = a ? [a.info.vendor, a.info.architecture, a.info.device, a.info.description].join(' ') : null;
    }
    return JSON.stringify(out);
  })()`,
});
console.log(`cr_probe: ${facts.result?.result?.value ?? JSON.stringify(facts)}`);
if (shot) {
  const r = await send('Page.captureScreenshot', { format: 'png' });
  if (r.result) writeFileSync(shot, Buffer.from(r.result.data, 'base64'));
}
ws.close();
finish(0);
