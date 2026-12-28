// @ts-check
/// <reference lib="esnext" />
// A worker of the wasm threads runtime (see ek_threads.js). It instantiates
// the engine's module on the shared memory, gives itself the stack and TLS
// that C carved out for it, and enters ek_web_worker_main, which runs threads
// for the rest of the worker's life. Works in browsers and in Node.
//
// Workers answer only the imports a lane may call: logging, time, the core
// count, the URL query, libm. The DOM, the GPU and data files belong to the
// main thread (lane 0); calling them here logs an error and returns 0.

const LOG_LEVELS = ['debug', 'info', 'warn', 'error', 'fatal'];

/** @type {{ postMessage: (m: any) => void, on?: Function, onmessage?: any }} */
const port = typeof self !== 'undefined' && typeof self.postMessage === 'function'
  ? /** @type {any} */ (self)
  : /** @type {any} */ ((await import('node:worker_threads')).parentPort);

/** @param {(m: any) => void} fn */
function onMessage(fn) {
  if (typeof port.on === 'function') port.on('message', fn);
  else port.onmessage = (/** @type {MessageEvent} */ e) => fn(e.data);
}

onMessage(async (/** @type {any} */ m) => {
  const { module, memory, index, query, timeOrigin, tls, stackTop, crashWord } = m;
  const decoder = new TextDecoder();
  // Shared views can't go to TextDecoder: copy the bytes out first.
  const str = (/** @type {number} */ ptr, /** @type {number} */ len) =>
    decoder.decode(new Uint8Array(memory.buffer).slice(ptr, ptr + len));
  // performance.now() counts from this worker's start: shift it to the page's.
  const offset = performance.timeOrigin - timeOrigin;
  const params = new URLSearchParams(query);
  const encoder = new TextEncoder();
  /** @type {Set<string>} */
  const warned = new Set();

  /** @type {Record<string, Function>} */
  const env = {
    ek_js_log(/** @type {number} */ level, /** @type {number} */ ptr, /** @type {number} */ len) {
      const text = `[lane worker ${index}] ${str(ptr, len).replace(/\n$/, '')}`;
      const name = LOG_LEVELS[level] ?? 'info';
      if (name === 'error' || name === 'fatal') {
        console.error(text);
        port.postMessage({ type: 'log-error', message: text });
      } else if (name === 'warn') console.warn(text);
      else console.log(text);
    },
    ek_js_time_ms: () => performance.now() + offset,
    ek_js_core_count: () => globalThis.navigator?.hardwareConcurrency ?? 1,
    ek_js_date(/** @type {number} */ out) {
      const d = new Date();
      new Float64Array(memory.buffer, out, 2).set([d.getTime(), -d.getTimezoneOffset()]);
    },
    ek_js_env(/** @type {number} */ ptr, /** @type {number} */ len, /** @type {number} */ out, /** @type {number} */ cap) {
      const value = params.get(str(ptr, len));
      if (value === null) return -1;
      const bytes = encoder.encode(value);
      if (out && cap >= bytes.length) new Uint8Array(memory.buffer).set(bytes, out);
      return bytes.length;
    },
    sinf: Math.sin, cosf: Math.cos, tanf: Math.tan, asinf: Math.asin, acosf: Math.acos, atanf: Math.atan,
    atan2f: Math.atan2, expf: Math.exp, logf: Math.log, powf: Math.pow,
    fmodf: (/** @type {number} */ a, /** @type {number} */ b) => a % b,
    sin: Math.sin, cos: Math.cos, tan: Math.tan, atan2: Math.atan2, exp: Math.exp, log: Math.log, pow: Math.pow,
    fmod: (/** @type {number} */ a, /** @type {number} */ b) => a % b,
    memory,
  };
  for (const imp of WebAssembly.Module.imports(module)) {
    if (imp.module !== 'env' || imp.kind !== 'function' || imp.name in env) continue;
    env[imp.name] = () => {
      if (!warned.has(imp.name)) {
        warned.add(imp.name);
        console.error(`[error] threads: ${imp.name} called on worker ${index}; only lane 0 (the main thread) may`);
      }
      return 0;
    };
  }
  const wasi = new Proxy({}, { get: () => () => 52 }); // ENOSYS, as on the main thread

  /** @type {any} */
  let exports;
  try {
    const instance = await WebAssembly.instantiate(module, { env, wasi_snapshot_preview1: wasi });
    exports = instance.exports;
    exports.__stack_pointer.value = stackTop;
    exports.__wasm_init_tls(tls);
  } catch (e) {
    port.postMessage({ type: 'error', message: String(e) });
    return;
  }
  port.postMessage({ type: 'ready' });

  try {
    exports.ek_web_worker_main(index); // never returns unless the wasm traps
  } catch (e) {
    // Tell C first: the main thread may be spinning at a barrier for us.
    const words = new Int32Array(memory.buffer);
    Atomics.store(words, crashWord >> 2, index + 1);
    Atomics.notify(words, crashWord >> 2);
    port.postMessage({ type: 'crash', message: `${e}${e instanceof Error && e.stack ? `\n${e.stack}` : ''}` });
  }
});
