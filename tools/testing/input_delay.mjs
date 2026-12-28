// input_delay: how long the web build takes from an input to a finished frame that has seen it, with frames held back
// while the GPU is busy (the default) and without (?EK_PRESENT_WAIT=0), taking turns in fresh browsers.
//
//   out/tools/ek_serve out/web 8080 &
//   node tools/testing/input_delay.mjs 'http://localhost:8080/?sample=34_radiance_cascades' [--firefox] [--rounds n]
//
// Mouse moves come at random times, 15 to 65 ms apart. Each is timed from when it was due to when the GPU has finished
// the first frame that begins after it. The compositor and the display come on top, the same both ways. Firefox runs
// headless (some Mesa versions crash it in a window); Chromium has no GPU that way and opens windows, which must stay in
// view: hidden ones get a frame a second. A run where that happened is thrown away and done again. The page is 1280x720 CSS pixels whatever the window's size. Needs Node 22+.
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { tmpdir } from 'node:os';

const args = process.argv.slice(2);
const url = args.find((a) => a.startsWith('http'));
const firefox = args.includes('--firefox');
const rounds = Number(args[args.indexOf('--rounds') + 1]) || 2;
const WARM = 4000, MEASURE = 8000, PORT = 9345; // ms, ms
if (!url) {
  console.error('usage: node tools/testing/input_delay.mjs <url> [--firefox] [--rounds n]');
  process.exit(1);
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// Runs in the page before its own scripts.
function measure(warm, length) {
  const waiting = [], delays = [];
  let drew = false, frames = 0, on = false, last = 0, gap = 0;
  const tick = (now) => { if (on && last) gap = Math.max(gap, now - last); last = now; requestAnimationFrame(tick); };
  requestAnimationFrame(tick);
  const current = GPUCanvasContext.prototype.getCurrentTexture;
  GPUCanvasContext.prototype.getCurrentTexture = function () { drew = true; return current.call(this); };
  const submit = GPUQueue.prototype.submit;
  GPUQueue.prototype.submit = function (buffers) {
    submit.call(this, buffers);
    if (!drew) return;
    drew = false;
    if (on) frames++;
    const seen = waiting.splice(0);
    if (seen.length) this.onSubmittedWorkDone().then(() => { const now = performance.now(); if (on) for (const t of seen) delays.push(now - t); });
  };
  let due = performance.now();
  const move = () => {
    waiting.push(due);
    document.querySelector('canvas')?.dispatchEvent(new MouseEvent('mousemove', { bubbles: true, clientX: 200 + Math.random() * 50, clientY: 200 }));
    due += 15 + Math.random() * 50;
    setTimeout(move, Math.max(0, due - performance.now()));
  };
  move();
  setTimeout(() => { on = true; }, warm);
  setTimeout(() => {
    on = false;
    delays.sort((a, b) => a - b);
    const at = (q) => delays[Math.min(delays.length - 1, Math.floor(delays.length * q))]?.toFixed(1);
    const c = document.querySelector('canvas');
    console.log('input_delay ' + JSON.stringify({ hidden: gap > 700 || document.hidden, size: `${c.width}x${c.height}`, inputs: delays.length, fps: +(frames / (length / 1000)).toFixed(1), median: at(0.5), p95: at(0.95), most: at(1) }));
  }, warm + length);
}
const script = `(${measure})(${WARM}, ${MEASURE})`;

async function run(page) {
  const profile = mkdtempSync(join(tmpdir(), 'ek-delay-'));
  if (firefox) writeFileSync(join(profile, 'user.js'), 'user_pref("dom.webgpu.enabled", true);\nuser_pref("browser.shell.checkDefaultBrowser", false);\nuser_pref("layout.css.devPixelsPerPx", "1.0");\n');
  const child = firefox
    ? spawn('firefox', ['--headless', '--no-remote', '--profile', profile, `--remote-debugging-port=${PORT}`], { stdio: 'ignore' })
    : spawn('chromium', [`--user-data-dir=${profile}`, `--remote-debugging-port=${PORT}`, '--no-first-run', '--no-default-browser-check',
      '--ozone-platform=x11', '--enable-features=Vulkan', '--use-angle=vulkan', '--enable-unsafe-webgpu', 'about:blank'], { stdio: 'ignore' });
  let ws = null, id = 0, result = null;
  const pending = new Map();
  const send = (method, params = {}) => new Promise((res) => { pending.set(++id, res); ws.send(JSON.stringify({ id, method, params })); });
  try {
    for (let i = 0; i < 80 && !ws; i++) {
      await sleep(250);
      try {
        const address = firefox ? `ws://127.0.0.1:${PORT}/session`
          : (await (await fetch(`http://127.0.0.1:${PORT}/json/list`)).json()).find((t) => t.type === 'page').webSocketDebuggerUrl;
        const sock = new WebSocket(address);
        await new Promise((res, rej) => { sock.onopen = res; sock.onerror = rej; });
        ws = sock;
      } catch { /* not up yet */ }
    }
    if (!ws) throw new Error('no connection to the browser');
    ws.onmessage = (m) => {
      const msg = JSON.parse(m.data);
      pending.get(msg.id)?.(msg);
      const line = (msg.params?.args ?? []).map((a) => a.value).join(' ');
      if (process.env.DEBUG && msg.method) console.error(JSON.stringify(msg).slice(0, 300));
      if (process.env.DEBUG && msg.error) console.error(JSON.stringify(msg).slice(0, 300));
      if (line.startsWith('input_delay ')) result = JSON.parse(line.slice(12));
    };
    if (firefox) {
      await send('session.new', { capabilities: {} });
      await send('session.subscribe', { events: ['log.entryAdded'] });
      await send('script.addPreloadScript', { functionDeclaration: `() => { ${script}; }` });
      const context = (await send('browsingContext.getTree')).result.contexts[0].context;
      await send('browsingContext.navigate', { context, url: page, wait: 'interactive' });
      await send('browsingContext.setViewport', { context, viewport: { width: 1280, height: 720 } });
    } else {
      await send('Runtime.enable');
      await send('Page.enable');
      await send('Page.addScriptToEvaluateOnNewDocument', { source: script });
      await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 720, deviceScaleFactor: 1, mobile: false });
      await send('Page.navigate', { url: page });
    }
    for (let waited = 0; !result && waited < WARM + MEASURE + 5000; waited += 100) await sleep(100);
    return result;
  } finally {
    ws?.close();
    child.kill();
    await new Promise((r) => { child.on('exit', r); setTimeout(r, 3000); });
    await sleep(500); // its other processes
    rmSync(profile, { recursive: true, force: true, maxRetries: 5 });
  }
}

for (let r = 0; r < rounds; r++) {
  for (const queue of [false, true]) {
    let got = null;
    for (let tries = 0; tries < 3 && (!got || got.hidden); tries++) got = await run(queue ? `${url}&EK_PRESENT_WAIT=0` : url);
    if (got?.hidden) got = null;
    const what = `${queue ? 'frames queue freely' : 'frames held back  '}`;
    console.log(got ? `${what}  ${got.size}  ${got.fps} fps  median ${got.median} ms  95% ${got.p95} ms  most ${got.most} ms  (${got.inputs} inputs)` : `${what}  no result (was the window out of view?)`);
  }
}
