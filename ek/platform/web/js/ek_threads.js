// @ts-check
/// <reference lib="dom" />
/// <reference lib="esnext" />
// The main-thread side of the wasm threads runtime (see
// ek_platform_web.c). It makes the shared memory and starts
// the pool of workers that run lanes. Works in browsers and in Node (tests).
//
// Workers start asynchronously, so the pool starts before the engine and the
// promise resolves only once every worker is waiting inside C: from then on,
// ek_platform_thread_start hands a worker its thread through shared memory,
// with no message and no help from the main thread's event loop.

/** Whether this page can run the threaded build (needs COOP/COEP headers). */
export function threadsAvailable() {
  return typeof SharedArrayBuffer !== 'undefined' && globalThis.crossOriginIsolated !== false;
}

/**
 * Shared memory for the threaded build, with the limits it was linked with.
 * Browsers may refuse a large maximum (address space on 32-bit and mobile), so
 * smaller ones are tried; the module accepts any maximum up to its own.
 * @param {{ initial: number, maximum: number }} pages
 */
export function createSharedMemory(pages) {
  for (let maximum = pages.maximum; maximum >= pages.initial; maximum = Math.floor(maximum / 2)) {
    try {
      return new WebAssembly.Memory({ initial: pages.initial, maximum, shared: true });
    } catch (e) {
      if (!(e instanceof RangeError)) throw e;
    }
  }
  throw new Error(`could not allocate shared memory (${pages.initial} pages minimum)`);
}

/**
 * Gives the calling (main) thread its TLS. Must run before any C code that
 * touches a _Thread_local.
 * @param {any} exports
 */
export function initMainThread(exports) {
  exports.__wasm_init_tls(exports.ek_web_main_tls());
}

/**
 * A worker, the same way in browsers and Node.
 * @param {URL} url
 * @returns {Promise<{ post: (m: any) => void, onMessage: (fn: (m: any) => void) => void, terminate: () => void }>}
 */
async function spawn(url) {
  if (typeof Worker !== 'undefined') {
    const w = new Worker(url, { type: 'module' });
    return {
      post: (m) => w.postMessage(m),
      onMessage: (fn) => {
        w.onmessage = (e) => fn(e.data);
        w.onerror = (e) => fn({ type: 'error', message: e.message });
      },
      terminate: () => w.terminate(),
    };
  }
  const { Worker: NodeWorker } = await import('node:worker_threads');
  const w = new NodeWorker(url);
  return {
    post: (m) => w.postMessage(m),
    onMessage: (fn) => {
      w.on('message', fn);
      w.on('error', (e) => fn({ type: 'error', message: String(e) }));
    },
    terminate: () => { w.terminate(); },
  };
}

/**
 * Starts count workers (lanes 1..N-1 need N-1). Resolves when all of them are
 * waiting for threads in ek_web_worker_main; rejects if any fails to start.
 * @param {{ module: WebAssembly.Module, memory: WebAssembly.Memory, exports: any, count: number,
 *           workerUrl: URL, query?: string, onError?: (line: string) => void }} options onError: gets the workers' error lines
 */
export async function startThreadPool({ module, memory, exports, count, workerUrl, query = '', onError }) {
  const made = exports.ek_web_threads_init(count);
  const workers = [];
  const timeOrigin = performance.timeOrigin;
  const ready = [];
  for (let index = 0; index < made; index++) {
    const worker = await spawn(workerUrl);
    workers.push(worker);
    ready.push(new Promise((resolve, reject) => {
      let started = false;
      worker.onMessage((m) => {
        if (m.type === 'ready') {
          started = true;
          resolve(undefined);
        } else if (m.type === 'log-error') {
          onError?.(m.message);
        } else if (m.type === 'crash' || m.type === 'error') {
          const text = `[error] threads: worker ${index}: ${m.message}`;
          console.error(text);
          onError?.(text);
          if (!started) reject(new Error(`worker ${index} failed to start: ${m.message}`));
        }
      });
    }));
    worker.post({
      module, memory, index, query, timeOrigin,
      tls: exports.ek_web_worker_tls(index),
      stackTop: exports.ek_web_worker_stack_top(index),
      crashWord: exports.ek_web_crash_word(),
    });
  }
  await Promise.all(ready);
  return {
    count: made,
    terminate: () => workers.forEach((w) => w.terminate()),
  };
}
