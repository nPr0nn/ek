// Wasm threads spike: shared memory, per-instance stack + TLS, sp futex and sp TLS.
#define SP_IMPLEMENTATION
#include "sp/sp.h"

#define EXPORT(n) __attribute__((export_name(n)))
static _Thread_local u32 tl_value;
static sp_atomic_u32_t flag;
static sp_atomic_u32_t woken;
static _Alignas(16) u8 blocks[4][1 << 16]; // per thread: stack (top half) + TLS (bottom)

EXPORT("spike_block") u8 *spike_block(u32 i) { return blocks[i]; }

// Thread 1 waits on the futex until thread 0 sets the flag.
EXPORT("spike_wait") u32 spike_wait(u32 id) {
  tl_value = id * 10;
  sp_tls_set(0, (void *)(uintptr_t)(100 + id));
  while (sp_atomic_u32_load(&flag, SP_ATOMIC_ACQUIRE) == 0) sp_sys_futex_wait(&flag, 0, SP_NULLPTR);
  sp_atomic_u32_add(&woken, 1, SP_ATOMIC_RELAXED);
  u8 on_stack = 0;
  // tl_value and the sp TLS block must still be this thread's; report the stack address too.
  return tl_value * 1000 + (u32)(uintptr_t)sp_tls_get(0) + ((uintptr_t)&on_stack > (uintptr_t)blocks[id] ? 0 : 900000);
}

EXPORT("spike_signal") u32 spike_signal(u32 id) {
  tl_value = id * 10;
  sp_tls_set(0, (void *)(uintptr_t)(100 + id));
  sp_atomic_u32_store(&flag, 1, SP_ATOMIC_RELEASE);
  sp_sys_futex_wake_all(&flag);
  return tl_value * 1000 + (u32)(uintptr_t)sp_tls_get(0);
}

EXPORT("spike_woken") u32 spike_woken(void) { return sp_atomic_u32_load(&woken, SP_ATOMIC_ACQUIRE); }
