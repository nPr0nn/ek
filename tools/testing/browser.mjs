// Runs a page in headless Chromium with WebGPU, prints its console, sends
// input, and saves the canvas. For checking web builds without a person.
//
//   node tools/testing/browser.mjs <url> [options]
//     --wait MS          time to let the page run before input (default 3000)
//     --key CODE[:KEY]   a key press (KeyboardEvent.code, and .key if it types text); repeatable
//     --shift            hold Shift for the following --key presses
//     --move X,Y         a mouse move, in CSS pixels; repeatable
//     --click X,Y[,BTN]  a click (BTN: left, middle, right); repeatable
//     --wheel DX,DY      a wheel step; repeatable
//     --canvas PNG       save the first canvas (toDataURL: headless screenshots miss WebGPU canvases)
//     --size WxH         viewport (default 960x540)
//
// Serve the build first: ./build tools && out/tools/ek_serve
// Needs chromium on PATH and Node 22+ (global WebSocket).
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const args = process.argv.slice(2);
const url = args.shift();
if (!url) {
  console.error('usage: node tools/testing/browser.mjs <url> [--wait MS] [--key CODE[:KEY]] [--click X,Y] [--canvas PNG]');
  process.exit(2);
}
let wait = 3000;
let canvasPng = '';
let [width, height] = [960, 540];
/** @type {{ kind: string, value: string, shift: boolean }[]} */
const actions = [];
let shift = false;
for (let i = 0; i < args.length; i++) {
  const a = args[i];
  if (a === '--wait') wait = Number(args[++i]);
  else if (a === '--canvas') canvasPng = args[++i];
  else if (a === '--size') [width, height] = args[++i].split('x').map(Number);
  else if (a === '--shift') shift = true;
  else if (['--key', '--move', '--click', '--wheel'].includes(a)) actions.push({ kind: a.slice(2), value: args[++i], shift });
  else { console.error(`unknown option ${a}`); process.exit(2); }
}

// Headless, with the real GPU through Vulkan. The Wayland variables are
// dropped: with them Chromium asks ANGLE for a Wayland surface and the GPU
// process fails, even headless.
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'ek-chromium-'));
const env = { ...process.env };
delete env.WAYLAND_DISPLAY;
delete env.XDG_SESSION_TYPE;
const chrome = spawn('chromium', [
  '--headless=new', '--ozone-platform=headless', '--enable-unsafe-webgpu', '--ignore-gpu-blocklist',
  '--enable-features=Vulkan', '--use-angle=vulkan', '--no-first-run', `--user-data-dir=${profile}`,
  '--remote-debugging-port=0', 'about:blank',
], { env, stdio: ['ignore', 'ignore', 'pipe'] });

const endpoint = await new Promise((resolve, reject) => {
  let text = '';
  chrome.stderr.on('data', (chunk) => {
    text += chunk;
    const m = text.match(/DevTools listening on (ws:\/\/\S+)/);
    if (m) resolve(m[1]);
  });
  chrome.on('exit', () => reject(new Error('chromium exited before DevTools came up')));
  setTimeout(() => reject(new Error('chromium did not start in 15 s')), 15000);
});

const sock = new WebSocket(endpoint);
let nextId = 0;
const pending = new Map();
/** @param {string} method @param {object} [params] @param {string} [sessionId] */
function send(method, params = {}, sessionId) {
  return new Promise((resolve, reject) => {
    const msg = { id: ++nextId, method, params, ...(sessionId ? { sessionId } : {}) };
    pending.set(msg.id, { resolve, reject });
    sock.send(JSON.stringify(msg));
  });
}
sock.onmessage = (ev) => {
  const m = JSON.parse(String(ev.data));
  if (m.id && pending.has(m.id)) {
    const p = pending.get(m.id);
    pending.delete(m.id);
    if (m.error) p.reject(new Error(m.error.message));
    else p.resolve(m.result);
  } else if (m.method === 'Runtime.consoleAPICalled') {
    console.log(m.params.args.map((/** @type {any} */ a) => a.value ?? a.description ?? '').join(' '));
  } else if (m.method === 'Runtime.exceptionThrown') {
    console.log('[exception]', m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text);
  }
};
await new Promise((resolve) => { sock.onopen = resolve; });

const nap = (/** @type {number} */ ms) => new Promise((r) => setTimeout(r, ms));
let status = 0;
try {
  const { targetId } = /** @type {any} */ (await send('Target.createTarget', { url: 'about:blank' }));
  const { sessionId } = /** @type {any} */ (await send('Target.attachToTarget', { targetId, flatten: true }));
  await send('Runtime.enable', {}, sessionId);
  await send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false }, sessionId);
  // The GPU process starts after DevTools does; until it's up, requestAdapter
  // gives null. Wait for an adapter on the blank page first.
  for (let tries = 0; ; tries++) {
    const r = /** @type {any} */ (await send('Runtime.evaluate', {
      expression: 'navigator.gpu?.requestAdapter().then((a) => !!a) ?? false', awaitPromise: true, returnByValue: true,
    }, sessionId));
    if (r.result.value) break;
    if (tries === 40) throw new Error('no WebGPU adapter in headless Chromium after 10 s');
    await nap(250);
  }
  await send('Page.navigate', { url }, sessionId);
  await nap(wait);

  for (const action of actions) {
    const modifiers = action.shift ? 8 : 0;
    if (action.kind === 'key') {
      const [code, key = code] = action.value.split(':');
      const text = key.length === 1 ? key : undefined;
      await send('Input.dispatchKeyEvent', { type: 'keyDown', code, key, text, modifiers }, sessionId);
      await send('Input.dispatchKeyEvent', { type: 'keyUp', code, key, modifiers }, sessionId);
    } else {
      const [x, y, third] = action.value.split(',');
      const at = { x: Number(x), y: Number(y), modifiers };
      if (action.kind === 'move') await send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at }, sessionId);
      if (action.kind === 'wheel') {
        await send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: width / 2, y: height / 2, deltaX: Number(x), deltaY: Number(y) }, sessionId);
      }
      if (action.kind === 'click') {
        const button = third ?? 'left';
        for (const type of ['mousePressed', 'mouseReleased']) {
          await send('Input.dispatchMouseEvent', { type, ...at, button, clickCount: 1 }, sessionId);
        }
      }
    }
    await nap(150);
  }
  await nap(300);

  if (canvasPng) {
    const r = /** @type {any} */ (await send('Runtime.evaluate', {
      expression: 'document.querySelector("canvas")?.toDataURL("image/png") ?? ""', returnByValue: true,
    }, sessionId));
    const data = String(r.result.value ?? '');
    if (data.startsWith('data:image/png')) fs.writeFileSync(canvasPng, Buffer.from(data.split(',')[1], 'base64'));
    else { console.error('no canvas image'); status = 1; }
  }
  await send('Target.closeTarget', { targetId });
} catch (e) {
  console.error(String(e));
  status = 1;
} finally {
  chrome.kill();
  fs.rmSync(profile, { recursive: true, force: true });
}
process.exit(status);
