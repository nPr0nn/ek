// createGpu (ek/gpu/webgpu/js/ek_gpu_webgpu.js) on machines we don't have: a stand-in for navigator.gpu whose GPUs fail
// in the ways browsers have shown. Exit status 0: all as expected. ./build test -web runs it.
import { createGpu } from '../../ek/gpu/webgpu/js/ek_gpu_webgpu.js';

let failures = 0;
const quiet = { warn: console.warn, info: console.info, error: console.error };

/** How a GPU does: 'fine', 'none' (no adapter), 'refuses' (requestDevice), 'canvas' (can't draw to it), 'throws' (there). */
function machine(high, low, maxBufferSize = 2 ** 31) {
  const asked = [];
  let current = '';
  const gpu = {
    getPreferredCanvasFormat: () => 'rgba8unorm',
    async requestAdapter({ powerPreference }) {
      asked.push(powerPreference);
      const does = powerPreference === 'low-power' ? low : high;
      if (does === 'none') return null;
      return {
        info: { vendor: powerPreference }, features: new Set(), limits: { maxBufferSize, maxStorageBufferBindingSize: maxBufferSize },
        async requestDevice({ requiredLimits }) {
          if (does === 'refuses' || requiredLimits.maxBufferSize > maxBufferSize) throw new Error('refused');
          const errors = [does === 'canvas' ? { message: 'too small' } : null, null, null];
          current = does;
          return {
            name: powerPreference, features: new Set(), limits: {}, lost: new Promise(() => {}), destroy() {}, addEventListener() {},
            pushErrorScope() {}, popErrorScope: async () => errors.shift(),
            createCommandEncoder: () => ({ beginRenderPass: () => ({ end() {} }), finish() {} }),
            queue: { submit() {}, onSubmittedWorkDone: async () => {} },
          };
        },
      };
    },
  };
  const context = {
    configure() {}, unconfigure() {},
    getCurrentTexture() {
      if (current === 'throws') throw new Error('no texture');
      return { createView: () => ({}) };
    },
  };
  return { gpu, asked, canvas: { getContext: () => context } };
}

async function check(name, m, works, asked, search = '') {
  Object.defineProperty(globalThis, 'navigator', { value: { gpu: m.gpu, userAgent: 'Linux' }, configurable: true });
  globalThis.location = { search };
  console.warn = console.info = console.error = () => {};
  let got;
  try { got = await createGpu(m.canvas); } catch (e) { got = { why: `threw ${e.stack}`, threw: true }; }
  Object.assign(console, quiet);
  const good = !got.threw && (got.why === '') === works && String(m.asked) === String(asked);
  if (good) return got;
  failures++;
  console.error(`FAIL ${name}: why "${got.why}", asked ${m.asked}`);
  return got;
}

const H = 'high-performance', L = 'low-power';
const one = await check('one good GPU', machine('fine', 'fine'), true, [H]);
const two = await check('the canvas is on the other GPU', machine('canvas', 'fine'), true, [H, L]);
if (one.notice || !two.notice) failures++, console.error('FAIL the notice is for whoever got the slower GPU');
await check('no adapter for the fast one', machine('none', 'fine'), true, [H, L]);
await check('no device from the fast one', machine('refuses', 'fine'), true, [H, L]);
await check('the canvas throws', machine('throws', 'fine'), true, [H, L]);
await check('a GPU with small buffers', machine('fine', 'fine', 2 ** 27), true, [H]);
await check('?EK_GPU=integrated', machine('fine', 'canvas'), true, [L, H], '?EK_GPU=integrated');
const both = await check('neither', machine('canvas', 'refuses'), false, [H, L]);
if (!/too small/.test(both.why) || !/refused/.test(both.why)) failures++, console.error(`FAIL it says what each one did: ${both.why}`);
console.log(failures ? `gpu_open: ${failures} failed` : 'gpu_open: all checks passed');
process.exit(failures ? 1 : 0);
