#!/usr/bin/env bash
# The wasm threads spike: two instances of one module on shared memory (main
# thread + a Node worker), each with its own stack and TLS. Checks that sp's
# wasm patches (0002 futex, 0003 TLS) hold: the worker sleeps in the futex until
# woken, and _Thread_local values and sp's TLS block stay per thread.
#
#   tests/wasm_threads/run.sh      (needs clang with wasm32 and Node 20+)
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out/tests
clang -std=c11 -O2 --target=wasm32 -nostdlib -matomics -mbulk-memory -isystem ek/_vendors \
  -Wl,--no-entry -Wl,--allow-undefined -Wl,--shared-memory -Wl,--import-memory -Wl,--max-memory=1073741824 \
  -Wl,--export=__wasm_init_tls -Wl,--export=__stack_pointer \
  tests/wasm_threads/spike.c -o out/tests/wasm_threads_spike.wasm
node tests/wasm_threads/run.mjs out/tests/wasm_threads_spike.wasm
