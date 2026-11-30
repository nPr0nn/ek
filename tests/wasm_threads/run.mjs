import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';
import { readFileSync } from 'node:fs';
const stub = new Proxy({}, { get: () => () => 52 });
async function instance(module, memory, id) {
  const inst = await WebAssembly.instantiate(module, { env: new Proxy({ memory }, { get: (t, k) => t[k] ?? (() => 0) }), wasi_snapshot_preview1: stub });
  const x = inst.exports, block = x.spike_block(id);
  x.__stack_pointer.value = block + 65536;            // stack grows down from the block's end
  x.__wasm_init_tls(block);                            // TLS at the block's start
  return x;
}
if (isMainThread) {
  const module = new WebAssembly.Module(readFileSync(process.argv[2]));
  const memory = new WebAssembly.Memory({ initial: 64, maximum: 16384, shared: true });
  const x = await instance(module, memory, 0);
  const worker = new Worker(new URL(import.meta.url), { workerData: { module, memory } });
  const result = new Promise((res) => worker.on('message', res));
  await new Promise((r) => setTimeout(r, 300));       // let the worker block in the futex
  console.log('woken before signal:', x.spike_woken());
  console.log('main  (id 0) ->', x.spike_signal(0), '(want 100 = tl 0, sp tls 100)');
  console.log('worker(id 1) ->', await result, '(want 10101 = tl 10, sp tls 101, stack in its block)');
  const w = await result, woken = x.spike_woken(), mine = x.spike_signal(0);
  const ok = woken === 1 && w === 10101 && mine === 100;
  console.log(ok ? 'wasm threads spike: ok' : 'wasm threads spike: FAILED');
  await worker.terminate();
  process.exit(ok ? 0 : 1);
} else {
  const x = await instance(workerData.module, workerData.memory, 1);
  parentPort.postMessage(x.spike_wait(1));
}
