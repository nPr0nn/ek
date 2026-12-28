// Runs the base tests (tests/ek_tests.c) as threaded wasm in Node: the main
// thread is lane 0 and the lane tests' other lanes run on the runtime's
// workers (out/web/js/ek_threads.js, ek_worker.js), exactly as on a page.
//
//   ./build -web && node tests/wasm_threads/run_tests.mjs [out/web] [--crash]
//
// --crash checks the failure path instead: a worker traps while lane 0 waits
// at a barrier, and lane 0 must stop within seconds rather than spin forever.
// Exit status: the number of failed checks (or 1 if the run itself failed).
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { resolve } from 'node:path';

const dir = resolve(process.argv.slice(2).find((a) => !a.startsWith('--')) ?? 'out/web');
writeFileSync(`${dir}/js/package.json`, '{ "type": "module" }\n'); // Node before 20.19 takes .js for CommonJS
const js = (name) => pathToFileURL(`${dir}/js/${name}`).href;
const { createSharedMemory, initMainThread, startThreadPool } = await import(js('ek_threads.js'));
const { BUILD } = await import(js('ek_build.js'));

const LOG_LEVELS = ['debug', 'info', 'warn', 'error', 'fatal'];
const LANE_TEST_WORKERS = 7; // tests/ek_tests.c runs an 8-lane group

const module = new WebAssembly.Module(readFileSync(`${dir}/ek_tests.wasm`));
const memory = createSharedMemory(BUILD.memoryPages);
const decoder = new TextDecoder();
const str = (ptr, len) => decoder.decode(new Uint8Array(memory.buffer).slice(ptr, ptr + len));

const env = {
  memory,
  ek_js_log(level, ptr, len) {
    const text = str(ptr, len).replace(/\n$/, '');
    (LOG_LEVELS[level] === 'error' || LOG_LEVELS[level] === 'fatal' ? console.error : console.log)(text);
  },
  ek_js_time_ms: () => performance.now(),
  ek_js_core_count: () => globalThis.navigator?.hardwareConcurrency ?? 1,
  ek_js_env: () => -1,
  ek_js_data_size: () => -1,
  ek_js_data_copy: () => {},
  // libm, as ek_platform.js gives it to a page.
  sinf: Math.sin, cosf: Math.cos, tanf: Math.tan, asinf: Math.asin, acosf: Math.acos, atanf: Math.atan,
  atan2f: Math.atan2, expf: Math.exp, logf: Math.log, powf: Math.pow, fmodf: (a, b) => a % b,
  sin: Math.sin, cos: Math.cos, tan: Math.tan, atan2: Math.atan2, exp: Math.exp, log: Math.log, pow: Math.pow,
};
for (const imp of WebAssembly.Module.imports(module)) {
  if (imp.module === 'env' && imp.kind === 'function' && !(imp.name in env)) {
    env[imp.name] = () => { throw new Error(`ek_tests.wasm called unexpected import ${imp.name}`); };
  }
}
const instance = new WebAssembly.Instance(module, {
  env, wasi_snapshot_preview1: new Proxy({}, { get: () => () => 52 }),
});
const x = instance.exports;

initMainThread(x);
const pool = await startThreadPool({
  module, memory, exports: x, count: LANE_TEST_WORKERS,
  workerUrl: new URL(js('ek_worker.js')),
});
console.log(`[info] wasm tests: ${pool.count} workers ready`);

let failures;
if (process.argv.includes('--crash')) {
  // A worker traps while lane 0 waits for it: lane 0 must trap too, quickly.
  const start = performance.now();
  try {
    x.ek_test_crash();
    console.error('[error] wasm tests: ek_test_crash returned; lane 0 should have trapped');
    failures = 1;
  } catch (e) {
    const ms = performance.now() - start;
    failures = ms < 5000 ? 0 : 1;
    console.log(`[info] wasm tests: lane 0 stopped ${ms.toFixed(1)} ms after the worker trapped (${e})`);
  }
} else {
  try {
    failures = x.main();
  } catch (e) {
    console.error('[fatal] wasm tests trapped:', e);
    failures = 1;
  }
}
pool.terminate();
console.log(failures ? `[error] wasm tests: ${failures} failed` : '[info] wasm tests: all checks passed');
process.exit(Math.min(failures, 125));
