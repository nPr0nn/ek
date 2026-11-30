// ff_probe: opens a page in Firefox (a throwaway profile with WebGPU on) over
// WebDriver BiDi, prints its console with timestamps and a few page facts
// (cross-origin isolation, WebGPU adapter, canvas size), and can screenshot it.
// For smoke-testing the web build without a person. Needs Node 22+ (WebSocket)
// and Firefox.
//
//   node tools/testing/ff_probe.mjs <url> [--shot out.png] [--window] [--wait ms] [--port n]
//
//   --window      a real window (default: headless). Headless Firefox runs
//                 WebGPU too, but only a window shows what reaches the screen.
//   --wait ms     how long to let the page run before probing (default 5000)
//   ACTIONS='[...]'     WebDriver BiDi input.performActions, run after the wait
//   FF_PREFS='a=true,b=1'  extra prefs for the throwaway profile (values as in user.js)
//   FF_LOG=path         save Firefox's own stdout/stderr there (graphics errors, crashes)
//   VIEWPORT=800x500    resize the viewport after the wait
//   THEN='url;url'      then open each URL in turn (5 s each; page teardown, reloads); facts are the last page's
//
// Exit status: 0, or 1 if Firefox or the page could not be reached. It does not
// judge the page: grep its output.
import { spawn } from 'node:child_process';
import { mkdtempSync, writeFileSync, rmSync, openSync } from 'node:fs';
import { join } from 'node:path';
import { tmpdir } from 'node:os';

const args = process.argv.slice(2);
const flag = (name, fallback) => {
  const i = args.indexOf(name);
  return i >= 0 ? args[i + 1] : fallback;
};
const url = args.find((a, i) => !a.startsWith('--') && !(i > 0 && args[i - 1].startsWith('--') && args[i - 1] !== '--window'));
if (!url) {
  console.error('usage: node tools/testing/ff_probe.mjs <url> [--shot out.png] [--window] [--wait ms] [--port n]');
  process.exit(1);
}
const shot = flag('--shot');
const waitMs = Number(flag('--wait', '5000'));
const port = Number(flag('--port', '9333'));
const headless = !args.includes('--window');

const profile = mkdtempSync(join(tmpdir(), 'ek-ff-probe-'));
writeFileSync(join(profile, 'user.js'), [
  'user_pref("dom.webgpu.enabled", true);',
  'user_pref("browser.shell.checkDefaultBrowser", false);',
  'user_pref("datareporting.policy.dataSubmissionEnabled", false);',
  ...(process.env.FF_PREFS ?? '').split(',').filter(Boolean).map((kv) => {
    const at = kv.indexOf('=');
    return `user_pref("${kv.slice(0, at)}", ${kv.slice(at + 1)});`;
  }),
].join('\n'));
const ff = spawn('firefox', [...(headless ? ['--headless'] : []), '--no-remote', '--profile', profile,
  `--remote-debugging-port=${port}`], {
  stdio: process.env.FF_LOG ? ['ignore', openSync(process.env.FF_LOG, 'w'), openSync(process.env.FF_LOG, 'a')] : 'ignore',
});
ff.on('exit', (code, signal) => {
  if (!done) console.log(`${stamp()} ff_probe: Firefox exited early (${signal ?? `status ${code}`})`);
});
const T0 = Date.now();
const stamp = () => `+${((Date.now() - T0) / 1000).toFixed(1)}s`;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

let done = false;
function finish(code) {
  done = true;
  ff.kill();
  rmSync(profile, { recursive: true, force: true });
  process.exit(code);
}

let ws = null;
for (let i = 0; i < 80 && !ws; i++) {
  await sleep(250);
  try {
    const sock = new WebSocket(`ws://127.0.0.1:${port}/session`);
    await new Promise((res, rej) => { sock.onopen = res; sock.onerror = rej; });
    ws = sock;
  } catch { /* not up yet */ }
}
if (!ws) {
  console.error('ff_probe: no WebDriver BiDi connection to Firefox');
  finish(1);
}

let id = 0;
const pending = new Map();
ws.onmessage = (m) => {
  const msg = JSON.parse(m.data);
  if (msg.id && pending.has(msg.id)) {
    pending.get(msg.id)(msg);
    pending.delete(msg.id);
  } else if (msg.method === 'log.entryAdded') {
    const p = msg.params;
    const text = p.text ?? (p.args || []).map((a) => a.value ?? JSON.stringify(a)).join(' ');
    console.log(`${stamp()} [${p.type}/${p.level}] ${text}`);
  }
};
const send = (method, params = {}) => new Promise((res) => {
  const msgId = ++id;
  pending.set(msgId, res);
  ws.send(JSON.stringify({ id: msgId, method, params }));
});

await send('session.new', { capabilities: {} });
await send('session.subscribe', { events: ['log.entryAdded'] });
const context = (await send('browsingContext.getTree')).result.contexts[0].context;
const nav = await send('browsingContext.navigate', { context, url, wait: 'complete' });
if (nav.error) {
  console.error(`ff_probe: could not open ${url}: ${nav.message ?? nav.error}`);
  finish(1);
}
await sleep(waitMs);

if (process.env.ACTIONS) {
  console.log(`${stamp()} ff_probe: input actions`);
  const r = await send('input.performActions', { context, actions: JSON.parse(process.env.ACTIONS) });
  if (r.error) console.log(`ff_probe: actions failed: ${JSON.stringify(r)}`);
  await sleep(1000);
}
if (process.env.VIEWPORT) {
  const [width, height] = process.env.VIEWPORT.split('x').map(Number);
  const r = await send('browsingContext.setViewport', { context, viewport: { width, height } });
  if (r.error) console.log(`ff_probe: viewport failed: ${JSON.stringify(r)}`);
  await sleep(1500);
}

for (const next of (process.env.THEN ?? '').split(';').filter(Boolean)) {
  console.log(`${stamp()} ff_probe: open ${next}`);
  const r = await send('browsingContext.navigate', { context, url: next, wait: 'complete' });
  if (r.error) console.log(`ff_probe: navigate failed: ${JSON.stringify(r)}`);
  await sleep(5000);
}

const facts = await send('script.evaluate', {
  target: { context }, awaitPromise: true,
  expression: `(async () => {
    const canvas = document.querySelector('canvas');
    const out = { isolated: globalThis.crossOriginIsolated, webgpu: 'gpu' in navigator,
      cores: navigator.hardwareConcurrency, canvas: canvas ? [canvas.width, canvas.height] : null,
      panel: document.getElementById('panel')?.innerText || '' };
    if (navigator.gpu) out.adapter = !!(await navigator.gpu.requestAdapter());
    return JSON.stringify(out);
  })()`,
});
console.log(`ff_probe: ${facts.result?.result?.value ?? JSON.stringify(facts)}`);
if (shot) {
  const r = await send('browsingContext.captureScreenshot', { context });
  if (r.result) writeFileSync(shot, Buffer.from(r.result.data, 'base64'));
}
await send('session.end');
ws.close();
finish(0);
