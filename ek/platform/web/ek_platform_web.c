// Web: the engine runs as a wasm module in a browser page. The JS side
// (js/ek_platform.js) owns the page, the canvas, the event listeners and the
// frame loop. It calls the ek_web_* exports below and provides the ek_js_*
// imports. No Emscripten: this file and the JS are the whole layer.
//
// JS holds the platform pointer between calls (ek_web_init returns it). The
// one global is ek_web_os: the state a native OS keeps for a process (its
// memory allocator, its threads) and the browser doesn't.
//
// Threads: the threaded build (-matomics, shared memory; EK_WEB_THREADS) runs
// lanes on web workers. The page starts a pool of workers before the engine,
// each running ek_web_worker_main on its own stack and TLS (js/ek_threads.js);
// ek_platform_thread_start hands a worker its thread through shared memory.
// The single-threaded build (pages without cross-origin isolation) has one
// lane and the same code otherwise.

#define EK_WEB_IMPORT(name) __attribute__((import_module("env"), import_name(#name)))
#define EK_WEB_EXPORT(name) __attribute__((export_name(#name)))

EK_WEB_IMPORT(ek_js_log) void ek_js_log(u32 level, const c8 *text, u32 len);
// Milliseconds on the page's clock (workers offset theirs to match).
EK_WEB_IMPORT(ek_js_time_ms) f64 ek_js_time_ms(void);
EK_WEB_IMPORT(ek_js_core_count) u32 ek_js_core_count(void);
// Fills f64[2]: milliseconds since 1970 (UTC), minutes east of UTC (the page's time zone).
EK_WEB_IMPORT(ek_js_date) void ek_js_date(f64 *out);
EK_WEB_IMPORT(ek_js_data_size) s32 ek_js_data_size(const c8 *path, u32 len);
EK_WEB_IMPORT(ek_js_data_copy) void ek_js_data_copy(const c8 *path, u32 len, u8 *dst);
EK_WEB_IMPORT(ek_js_env) s32 ek_js_env(const c8 *name, u32 len, c8 *out, u32 cap);
EK_WEB_IMPORT(ek_js_window_title) void ek_js_window_title(const c8 *title, u32 len);
EK_WEB_IMPORT(ek_js_window_fullscreen) void ek_js_window_fullscreen(u32 on);
EK_WEB_IMPORT(ek_js_cursor) void ek_js_cursor(const c8 *css_name, u32 len);
EK_WEB_IMPORT(ek_js_pointer_lock) void ek_js_pointer_lock(u32 on);
EK_WEB_IMPORT(ek_js_clipboard_write) void ek_js_clipboard_write(const c8 *text, u32 len);
EK_WEB_IMPORT(ek_js_pads_read) void ek_js_pads_read(void *pads, u32 count);
EK_WEB_IMPORT(ek_js_pad_rumble) void ek_js_pad_rumble(u32 index, f32 low, f32 high);
// The page's icon (RGBA rows; NULL: the page's own), the canvas's
// opacity, focus, the screen, key labels, the hidden text field, links, drops.
EK_WEB_IMPORT(ek_js_set_icon) void ek_js_set_icon(const u8 *rgba, u32 width, u32 height);
EK_WEB_IMPORT(ek_js_set_opacity) void ek_js_set_opacity(f32 opacity);
EK_WEB_IMPORT(ek_js_focus) void ek_js_focus(void);
// Fills f32[8]: width, height, work x, work y, work width, work height (device pixels), scale, refresh hz.
EK_WEB_IMPORT(ek_js_screen) void ek_js_screen(f32 *out);
// What the key with KeyboardEvent.code types, into out; -1 when the browser can't say.
EK_WEB_IMPORT(ek_js_key_label) s32 ek_js_key_label(const c8 *code, u32 len, c8 *out, u32 cap);
EK_WEB_IMPORT(ek_js_text_input) void ek_js_text_input(u32 on, f32 x, f32 y, f32 width, f32 height);
EK_WEB_IMPORT(ek_js_open_url) u32 ek_js_open_url(const c8 *url, u32 len);
EK_WEB_IMPORT(ek_js_offer_file) void ek_js_offer_file(const c8 *name, u32 len, const u8 *data, u32 size);
EK_WEB_IMPORT(ek_js_drop_size) f64 ek_js_drop_size(const c8 *name, u32 len); // -1: there is none
EK_WEB_IMPORT(ek_js_drop_copy) u32 ek_js_drop_copy(const c8 *name, u32 len, u8 *dst); // 0: the page couldn't read it
// A save request on IndexedDB (database "ek-saves:<db>", the page's
// sample when db is empty). It ends with ek_web_io_alloc (results) and
// ek_web_io_done.
EK_WEB_IMPORT(ek_js_io) void ek_js_io(u32 slot, u32 op, const c8 *db, u32 db_len, const c8 *name, u32 name_len,
                                      const u8 *data, u32 data_len);
EK_WEB_IMPORT(ek_js_capture_start) u32 ek_js_capture_start(const c8 *name, u32 len, u32 with_audio, u32 quality);
EK_WEB_IMPORT(ek_js_capture_stop) void ek_js_capture_stop(void);

#define EK_WEB_DROP_MOST (256.0 * 1024.0 * 1024.0) // bytes: DROP_MOST in js/ek_platform.js, which reads no larger file

// Of the window options, a canvas can only be transparent; opacity is CSS,
// the icon the page's.
#define EK_WEB_CAPS (EK_WINDOW_CAP_TRANSPARENT | EK_WINDOW_CAP_OPACITY | EK_WINDOW_CAP_ICON)
#define EK_WEB_ARENA_BLOCK EK_MB(4)
#define EK_WEB_PAGE EK_KB(64)

#if defined(__wasm_atomics__)
  #define EK_WEB_THREADS 1
#endif
#define EK_WEB_MAX_WORKERS 64u
#define EK_WEB_STACK_SIZE EK_MB(1)
#define EK_WEB_STACK_CANARY 0xEC57AC4Bu
// How long the main thread spins in one ek_platform_wait call before
// returning to its caller's loop (it may not block).
#define EK_WEB_MAIN_SPIN_NS 1000000u

// A freed block of linear memory, waiting for a reservation of its size. The
// node lives in the block itself.
typedef struct ek_web_free_block ek_web_free_block_t;
struct ek_web_free_block {
  ek_web_free_block_t *next;
  u32 size;
};

// One worker of the pool. state: STARTING until the worker enters C, then
// IDLE <-> CLAIMED -> RUNNING -> IDLE. finished counts completed runs, so a
// join waits for its own run even if the slot is reused right after.
enum {
  EK_WEB_SLOT_STARTING = 0,
  EK_WEB_SLOT_IDLE,
  EK_WEB_SLOT_CLAIMED,
  EK_WEB_SLOT_RUNNING,
};

typedef struct {
  sp_atomic_u32_t state;
  sp_atomic_u32_t finished;
  ek_thread_t *thread;
  u8 *block;   // TLS, then the canary word, then the stack
  u32 tls;     // address of this worker's TLS
  u32 canary;  // address of the canary word below the stack
  u32 stack_top;
} ek_web_slot_t;

typedef struct {
  sp_atomic_u32_t vm_lock;
  ek_web_free_block_t *vm_free;
  u32 worker_count;
  ek_web_slot_t workers[EK_WEB_MAX_WORKERS];
  // Set (slot + 1) by a worker's JS when its wasm traps, so a main thread
  // spinning at a barrier fails instead of waiting for a lane that died.
  sp_atomic_u32_t crashed;
} ek_web_os_t;

static ek_web_os_t ek_web_os;
// True on workers: they may block in memory.atomic.wait; the page's main
// thread may not, and spins instead.
static _Thread_local bool ek_web_can_block;
#define EK_WEB_CLIPBOARD_MAX EK_MB(16)

// One navigator.getGamepads() entry, as ek_js_pads_read writes it (the JS
// side knows these offsets: keep them in step with ek_platform.js).
#define EK_WEB_PAD_BUTTONS 20u
#define EK_WEB_PAD_AXES 4u
#define EK_WEB_PAD_STANDARD 1u // mapping "standard": buttons and axes in W3C order
#define EK_WEB_PAD_RUMBLE 2u   // has a vibrationActuator

typedef struct {
  u32 connected;                    // 0
  u32 flags;                        // 4
  u32 pressed;                      // 8: a bit per button
  f32 buttons[EK_WEB_PAD_BUTTONS];  // 12: values 0..1
  f32 axes[EK_WEB_PAD_AXES];        // 92
  u32 id_len;                       // 108
  c8 id[64];                        // 112: Gamepad.id, cut to 64 bytes
} ek_web_pad_raw_t;                 // 176 bytes

_Static_assert(sizeof(ek_web_pad_raw_t) == 176, "ek_platform.js writes these offsets");

struct ek_platform {
  ek_arena_t *arena;
  ek_t *engine;              // NULL once the engine has shut down
  ek_event_queue_t events;   // this frame's
  ek_event_queue_t pending;  // arrived from JS since the last poll
  ek_window_state_t window;  // kept current by JS through the exports
  u64 frame_ns;              // requestAnimationFrame's time of this frame
  bool window_open;
  bool held[EK_KEY_COUNT];   // released on blur: the page never sees those key-ups
  ek_cursor_t cursor;
  bool cursor_hidden;
  ek_arena_t *clipboard;
  sp_str_t clipboard_text;
  bool warned_clipboard;
  c8 scratch[1024];          // strings coming from JS (key codes, dropped files' names)
  bool text_off;             // ek_platform_text_input_stop
  ek_io_t io;                // save requests (IndexedDB) and data reads
  ek_audio_device_t audio;   // the sound device (ek_platform_audio.c)
  ek_audio_device_t audio_in; // the input (a microphone)
  // Gamepads: the browser's list (by Gamepad.index), and our slot for each.
  ek_pads_t pads;
  ek_web_pad_raw_t pad_raw[EK_PAD_SLOTS];
  u32 pad_slot[EK_PAD_SLOTS]; // EK_PAD_SLOTS: none
  bool pads_ready;
};

// ---------------------------------------------------------------------------
// OS services

u64 ek_platform_time_ns(void) {
  return (u64)(ek_js_time_ms() * 1e6);
}

// The calendar from the browser's clock and time zone (Howard Hinnant's
// civil_from_days); the system's state is the browser's secret.
bool ek_platform_date_now(ek_date_t *out) {
  f64 js[2] = { 0, 0 };
  ek_js_date(js);
  s64 unix_ms = (s64)js[0];
  s32 offset = (s32)js[1];
  s64 local_ms = unix_ms + (s64)offset * 60000;
  s64 days = local_ms >= 0 ? local_ms / 86400000 : (local_ms - 86399999) / 86400000;
  s64 ms = local_ms - days * 86400000;
  s64 z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
  s64 doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  s64 month = mp < 10 ? mp + 3 : mp - 9;
  *out = (ek_date_t){
    .year = (s32)(yoe + era * 400 + (month <= 2)), .month = (u32)month, .day = (u32)(doy - (153 * mp + 2) / 5 + 1),
    .weekday = (u32)((days % 7 + 11) % 7), // 1970-01-01 was a Thursday
    .hour = (u32)(ms / 3600000), .minute = (u32)(ms / 60000 % 60), .second = (u32)(ms / 1000 % 60),
    .millisecond = (u32)(ms % 1000), .utc_offset = offset, .unix_ms = unix_ms,
  };
  return unix_ms != 0;
}

bool ek_platform_system(ek_platform_t *p, ek_arena_t *arena, ek_system_t *out) {
  (void)p;
  (void)arena;
  EK_MEM_ZERO(out, sizeof(*out));
  out->cores = ek_platform_core_count();
  return false;
}

// Workers really sleep; the page's main thread can't block, and the browser
// paces its frames anyway.
bool ek_platform_frame_driven(void) {
  return true;
}

u64 ek_platform_frame_time_ns(ek_platform_t *p) {
  return p->frame_ns ? p->frame_ns : ek_platform_time_ns();
}

void ek_platform_sleep_ns(u64 ns) {
#if defined(EK_WEB_THREADS)
  if (ek_web_can_block && ns) {
    s32 never = 0; // nobody wakes this word: the wait runs out its timeout
    __builtin_wasm_memory_atomic_wait32(&never, 0, (s64)EK_MIN(ns, (u64)INT64_MAX));
  }
#else
  (void)ns;
#endif
}

// ---------------------------------------------------------------------------
// The "virtual memory" is wasm's linear memory. memory.grow hands out new
// pages (atomically, with shared memory); memory never shrinks, so released
// blocks wait in a free list for a reservation of the same size (arenas use
// fixed block sizes). Nothing to reserve without committing: arenas chain
// blocks of the reservation limit.

static void ek_web_vm_lock(void) {
  while (!sp_atomic_u32_cas(&ek_web_os.vm_lock, 0, 1, SP_ATOMIC_ACQUIRE)) sp_spin_pause();
}

static void ek_web_vm_unlock(void) {
  sp_atomic_u32_store(&ek_web_os.vm_lock, 0, SP_ATOMIC_RELEASE);
}

void *ek_platform_vm_reserve(u64 size) {
  if (size == 0 || size > UINT32_MAX - EK_WEB_PAGE) return NULL;
  u32 bytes = (u32)((size + EK_WEB_PAGE - 1) & ~(EK_WEB_PAGE - 1));

  ek_web_vm_lock();
  ek_web_free_block_t **link = &ek_web_os.vm_free;
  while (*link && (*link)->size != bytes) link = &(*link)->next;
  ek_web_free_block_t *reuse = *link;
  if (reuse) *link = reuse->next;
  ek_web_vm_unlock();
  if (reuse) {
    EK_MEM_ZERO(reuse, bytes); // reservations come back zeroed, like fresh pages
    return reuse;
  }

  // Fresh pages are zero. memory.grow returns the old size in pages, or -1.
  __SIZE_TYPE__ old = __builtin_wasm_memory_grow(0, (__SIZE_TYPE__)(bytes / EK_WEB_PAGE));
  if (old == (__SIZE_TYPE__)-1) return NULL;
  return (void *)(uintptr_t)(old * EK_WEB_PAGE);
}

u64 ek_platform_vm_reserve_limit(void) {
  return EK_WEB_ARENA_BLOCK;
}

bool ek_platform_vm_commit(void *ptr, u64 size) {
  (void)ptr;
  (void)size;
  return true; // reserved memory is already there
}

void ek_platform_vm_decommit(void *ptr, u64 size) {
  (void)ptr;
  (void)size; // wasm memory can't be handed back; arenas zero what they reuse
}

void ek_platform_vm_release(void *ptr, u64 size) {
  if (!ptr || !size) return;
  ek_web_free_block_t *block = ptr;
  block->size = (u32)((size + EK_WEB_PAGE - 1) & ~(EK_WEB_PAGE - 1));
  ek_web_vm_lock();
  block->next = ek_web_os.vm_free;
  ek_web_os.vm_free = block;
  ek_web_vm_unlock();
}

// ---------------------------------------------------------------------------
// Threads

#if defined(EK_WEB_THREADS)

u32 ek_platform_core_count(void) {
  u32 n = ek_js_core_count();
  return n ? n : 1;
}

static void ek_web_check_crash(void) {
  u32 crashed = sp_atomic_u32_load(&ek_web_os.crashed, SP_ATOMIC_ACQUIRE);
  if (crashed) EK_FATAL("platform", "web: worker {} trapped (see its error above); stopping", sp_fmt_uint(crashed - 1));
}

bool ek_platform_thread_start(ek_thread_t *thread, ek_thread_fn_t *fn, void *arg, const c8 *name) {
  *thread = (ek_thread_t){ .fn = fn, .arg = arg };
  sp_str_t n = sp_cstr_as_str(name ? name : "");
  u32 len = EK_MIN(n.len, (u32)sizeof(thread->name) - 1);
  if (len) EK_MEM_COPY(thread->name, n.data, len);

  for (u32 i = 0; i < ek_web_os.worker_count; i++) {
    ek_web_slot_t *slot = &ek_web_os.workers[i];
    if (!sp_atomic_u32_cas(&slot->state, EK_WEB_SLOT_IDLE, EK_WEB_SLOT_CLAIMED, SP_ATOMIC_ACQUIRE)) continue;
    // os: the slot (+1, so 0 stays "not running") and the run count to wait for.
    u32 run = sp_atomic_u32_load(&slot->finished, SP_ATOMIC_RELAXED) + 1;
    thread->os = (u64)(i + 1) | ((u64)run << 32);
    slot->thread = thread;
    sp_atomic_u32_store(&slot->state, EK_WEB_SLOT_RUNNING, SP_ATOMIC_RELEASE);
    sp_sys_futex_wake_all(&slot->state);
    return true;
  }
  EK_LOG(EK_LOG_ERROR, "platform", "web: no idle worker for thread {} ({} in the pool)", sp_fmt_cstr(thread->name),
         sp_fmt_uint(ek_web_os.worker_count));
  *thread = (ek_thread_t){0};
  return false;
}

void ek_platform_thread_join(ek_thread_t *thread) {
  if (!thread->os) return;
  ek_web_slot_t *slot = &ek_web_os.workers[(u32)(thread->os & 0xFFFFFFFFu) - 1];
  u32 run = (u32)(thread->os >> 32);
  for (;;) {
    u32 finished = sp_atomic_u32_load(&slot->finished, SP_ATOMIC_ACQUIRE);
    if ((s32)(finished - run) >= 0) break;
    ek_platform_wait(&slot->finished, finished);
  }
  thread->os = 0;
}

void ek_platform_wait(u32 *addr, u32 expected) {
  if (ek_web_can_block) {
    sp_sys_futex_wait(addr, expected, SP_NULLPTR);
    return;
  }
  // The page's main thread: memory.atomic.wait traps there. Spin a while,
  // watching for a crashed worker, and let the caller's loop recheck.
  u64 start = ek_platform_time_ns();
  for (u32 spins = 0; sp_atomic_u32_load(addr, SP_ATOMIC_ACQUIRE) == expected; spins++) {
    sp_spin_pause();
    if ((spins & 255u) == 255u) {
      ek_web_check_crash();
      if (ek_platform_time_ns() - start > EK_WEB_MAIN_SPIN_NS) return;
    }
  }
}

void ek_platform_wait_for(u32 *addr, u32 expected, u64 timeout_ns) {
  if (!ek_web_can_block) {
    ek_platform_wait(addr, expected); // returns by itself
    return;
  }
  sp_sys_timespec_t ts = { .tv_sec = (s64)(timeout_ns / 1000000000ull), .tv_nsec = (s64)(timeout_ns % 1000000000ull) };
  sp_sys_futex_wait(addr, expected, &ts);
}

void ek_platform_wake_all(u32 *addr) {
  sp_sys_futex_wake_all(addr);
}

// Called by js/ek_threads.js on the main thread before the engine starts:
// carves count worker blocks (TLS, canary, stack) out of memory. Returns how
// many it made.
EK_WEB_EXPORT(ek_web_threads_init)
u32 ek_web_threads_init(u32 count) {
  EK_ASSERT(ek_web_os.worker_count == 0);
  u32 tls_align = (u32)EK_MAX(__builtin_wasm_tls_align(), 16u);
  u32 tls_size = ((u32)__builtin_wasm_tls_size() + tls_align - 1) & ~(tls_align - 1);
  count = EK_MIN(count, EK_WEB_MAX_WORKERS);
  for (u32 i = 0; i < count; i++) {
    u64 size = tls_size + 16 + EK_WEB_STACK_SIZE;
    u8 *block = ek_platform_vm_reserve(size);
    if (!block) {
      EK_LOG(EK_LOG_ERROR, "platform", "web: out of memory for worker {}'s stack", sp_fmt_uint(i));
      break;
    }
    ek_web_slot_t *slot = &ek_web_os.workers[i];
    slot->block = block;
    slot->tls = (u32)(uintptr_t)block; // pages are 64 KB aligned: any TLS alignment holds
    slot->canary = slot->tls + tls_size;
    *(u32 *)(uintptr_t)slot->canary = EK_WEB_STACK_CANARY;
    slot->stack_top = (u32)(uintptr_t)(block + size) & ~15u;
    ek_web_os.worker_count = i + 1;
  }
  return ek_web_os.worker_count;
}

// The main thread's TLS block. js/ek_threads.js hands it to __wasm_init_tls
// before any C runs that touches a _Thread_local.
EK_WEB_EXPORT(ek_web_main_tls)
u32 ek_web_main_tls(void) {
  u32 align = (u32)EK_MAX(__builtin_wasm_tls_align(), 16u);
  u64 size = ((u64)__builtin_wasm_tls_size() + align - 1) & ~(u64)(align - 1);
  void *block = ek_platform_vm_reserve(EK_MAX(size, (u64)align)); // 64 KB aligned
  if (!block) EK_FATAL("platform", "web: out of memory for the main thread's TLS");
  return (u32)(uintptr_t)block;
}

EK_WEB_EXPORT(ek_web_worker_tls)
u32 ek_web_worker_tls(u32 index) {
  return index < ek_web_os.worker_count ? ek_web_os.workers[index].tls : 0;
}

EK_WEB_EXPORT(ek_web_worker_stack_top)
u32 ek_web_worker_stack_top(u32 index) {
  return index < ek_web_os.worker_count ? ek_web_os.workers[index].stack_top : 0;
}

// The word a worker's JS sets (to its index + 1) when its wasm traps.
EK_WEB_EXPORT(ek_web_crash_word)
u32 ek_web_crash_word(void) {
  return (u32)(uintptr_t)&ek_web_os.crashed;
}

// A worker's whole life, on its own stack and TLS (js/ek_threads.js set them
// up): wait for a thread, run it, repeat. Never returns.
EK_WEB_EXPORT(ek_web_worker_main)
void ek_web_worker_main(u32 index) {
  EK_ASSERT(index < ek_web_os.worker_count);
  ek_web_slot_t *slot = &ek_web_os.workers[index];
  ek_web_can_block = true;
  sp_atomic_u32_store(&slot->state, EK_WEB_SLOT_IDLE, SP_ATOMIC_RELEASE);
  for (;;) {
    u32 state;
    while ((state = sp_atomic_u32_load(&slot->state, SP_ATOMIC_ACQUIRE)) != EK_WEB_SLOT_RUNNING) {
      sp_sys_futex_wait(&slot->state, state, SP_NULLPTR);
    }
    ek_thread_t *thread = slot->thread;
    thread->fn(thread->arg);
    if (*(u32 *)(uintptr_t)slot->canary != EK_WEB_STACK_CANARY) {
      EK_FATAL("platform", "web: thread {} overflowed its {} KB stack", sp_fmt_cstr(thread->name),
               sp_fmt_uint(EK_WEB_STACK_SIZE / 1024));
    }
    // Count the run before freeing the slot: a start that claims it next must
    // read the new count, or its join would match this run. After the count,
    // the thread struct belongs to the joiner: don't touch it.
    slot->thread = NULL;
    sp_atomic_u32_add(&slot->finished, 1, SP_ATOMIC_RELEASE);
    sp_sys_futex_wake_all(&slot->finished);
    sp_atomic_u32_store(&slot->state, EK_WEB_SLOT_IDLE, SP_ATOMIC_RELEASE);
  }
}

#else // one lane: the page's thread is all there is

u32 ek_platform_core_count(void) {
  return 1;
}

bool ek_platform_thread_start(ek_thread_t *thread, ek_thread_fn_t *fn, void *arg, const c8 *name) {
  (void)fn;
  (void)arg;
  *thread = (ek_thread_t){0};
  EK_LOG(EK_LOG_WARN, "platform", "web: single-threaded build (page not cross-origin isolated); not starting {}",
         sp_fmt_cstr(name ? name : "a thread"));
  return false;
}

void ek_platform_thread_join(ek_thread_t *thread) {
  (void)thread;
}

// One lane never waits: a barrier of one returns at once.
void ek_platform_wait(u32 *addr, u32 expected) {
  (void)addr;
  (void)expected;
  EK_FATAL("platform", "ek_platform_wait in the single-threaded build: no other thread could wake us");
}

void ek_platform_wait_for(u32 *addr, u32 expected, u64 timeout_ns) {
  (void)timeout_ns;
  ek_platform_wait(addr, expected);
}

void ek_platform_wake_all(u32 *addr) {
  (void)addr;
}

#endif

void ek_platform_thread_yields(void) {} // a page has no say in that
u64 ek_platform_thread_ran_ns(void) { return 0; }

void ek_platform_log_write(ek_log_level_t level, sp_str_t line) {
  ek_js_log((u32)level, line.data, line.len);
}

// shortcut: JS fetches every file in data/manifest.txt before the engine
// starts, and this copies from that; switch to async requests on the IO
// timeline (fetch with range requests into a pack) when assets stream.
// No file system on the web. Later: recordings and screenshots through ek_serve.
ek_err_t ek_platform_file_read(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out) {
  (void)p;
  (void)arena;
  (void)path;
  *out = (sp_mem_slice_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_file_create(ek_platform_t *p, ek_file_t *file, sp_str_t path) {
  (void)p;
  (void)path;
  *file = (ek_file_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_file_write(ek_file_t *file, sp_mem_slice_t data) {
  (void)file;
  (void)data;
  return EK_ERR_UNSUPPORTED;
}

void ek_platform_file_close(ek_file_t *file) {
  *file = (ek_file_t){0};
}

// No file system on the web: saves are IO requests (IndexedDB).
ek_err_t ek_platform_file_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out) {
  (void)p;
  (void)arena;
  (void)path;
  *out = (ek_file_info_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_data_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out) {
  (void)p;
  (void)arena;
  (void)path;
  *out = (ek_file_info_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_file_write_atomic(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t data) {
  (void)p;
  (void)arena;
  (void)path;
  (void)data;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_file_delete(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  (void)arena;
  (void)path;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_file_rename(ek_platform_t *p, ek_arena_t *arena, sp_str_t from, sp_str_t to) {
  (void)p;
  (void)arena;
  (void)from;
  (void)to;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_dir_create(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  (void)arena;
  (void)path;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_dir_list(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t **out, u32 *count) {
  (void)p;
  (void)arena;
  (void)path;
  *out = NULL;
  *count = 0;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_working_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t *out) {
  (void)p;
  (void)arena;
  *out = (sp_str_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_user_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t org, sp_str_t app, sp_str_t *out) {
  (void)p;
  (void)arena;
  (void)org;
  (void)app;
  *out = (sp_str_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_known_dir(ek_platform_t *p, ek_arena_t *arena, ek_known_dir_t dir, sp_str_t *out) {
  (void)p, (void)arena, (void)dir;
  *out = (sp_str_t){0};
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_file_trash(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p, (void)arena, (void)path;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_volumes(ek_platform_t *p, ek_arena_t *arena, ek_volume_info_t **out, u32 *count) {
  (void)p, (void)arena;
  *out = NULL;
  *count = 0;
  return EK_ERR_UNSUPPORTED;
}

ek_err_t ek_platform_read_data(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out) {
  (void)p;
  *out = (sp_mem_slice_t){0};
  s32 size = ek_js_data_size(path.data, path.len);
  if (size < 0) return EK_ERR_NOT_FOUND;
  u8 *data = ek_arena_push(arena, (u64)size, 16);
  if (size > 0) ek_js_data_copy(path.data, path.len, data);
  *out = (sp_mem_slice_t){ .data = data, .len = (u64)size };
  return EK_OK;
}

// The page's URL query stands in for environment variables: ?EK_GPU=...
sp_str_t ek_platform_env(ek_platform_t *p, const c8 *name) {
  sp_str_t key = sp_cstr_as_str(name);
  s32 len = ek_js_env(key.data, key.len, NULL, 0);
  if (len <= 0) return (sp_str_t){0};
  c8 *value = ek_arena_push(p->arena, (u64)len, 1);
  ek_js_env(key.data, key.len, value, (u32)len);
  return (sp_str_t){ .data = value, .len = (u32)len };
}

u32 ek_platform_arg_count(ek_platform_t *p) {
  (void)p;
  return 0;
}

sp_str_t ek_platform_arg(ek_platform_t *p, u32 index) {
  (void)p;
  (void)index;
  return (sp_str_t){0};
}

// Nothing to load at runtime on the web: the page provides everything.
void *ek_platform_library_open(const c8 *name) {
  (void)name;
  return NULL;
}

void *ek_platform_library_symbol(void *library, const c8 *name) {
  (void)library;
  (void)name;
  return NULL;
}

void ek_platform_library_close(void *library) {
  (void)library;
}

#if !defined(EK_BASE_ONLY) // tests stop at the OS services above

// ---------------------------------------------------------------------------
// Window: the page's canvas. The page decides its size; the engine follows.

bool ek_platform_window_open(ek_platform_t *p, const ek_window_desc_t *desc) {
  EK_ASSERT(!p->window_open);
  ek_window_warn_unsupported("web", desc, EK_WEB_CAPS);
  if (desc->mode == EK_WINDOW_FULLSCREEN) {
    EK_LOG(EK_LOG_WARN, "platform", "web: fullscreen needs a user gesture, so the canvas opens in the page; "
                                    "call ek_platform_window_set_mode from input handling");
  }
  if (desc->maximized) EK_LOG(EK_LOG_WARN, "platform", "web: ignoring maximized; the page sizes the canvas");
  EK_LOG(EK_LOG_DEBUG, "platform", "web: the page sizes the canvas; ignoring the {}x{} request",
         sp_fmt_uint(desc->width), sp_fmt_uint(desc->height));
  ek_js_window_title(desc->title.data, desc->title.len);
  p->window_open = true;
  return true;
}

void ek_platform_window_close(ek_platform_t *p) {
  p->window_open = false;
}

ek_window_state_t ek_platform_window_state(ek_platform_t *p) {
  return p->window;
}

u32 ek_platform_window_caps(ek_platform_t *p) {
  return p->window_open ? EK_WEB_CAPS : 0;
}

ek_native_window_t ek_platform_native_window(ek_platform_t *p) {
  return p->window_open ? (ek_native_window_t){ .kind = EK_NATIVE_WINDOW_WEB } : (ek_native_window_t){0};
}

void ek_platform_window_set_title(ek_platform_t *p, sp_str_t title) {
  (void)p;
  ek_js_window_title(title.data, title.len);
}

void ek_platform_window_set_size(ek_platform_t *p, u32 width, u32 height) {
  (void)p;
  EK_LOG(EK_LOG_WARN, "platform", "web: can't resize the canvas to {}x{}; the page sizes it", sp_fmt_uint(width),
         sp_fmt_uint(height));
}

void ek_platform_window_set_size_limits(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height) {
  (void)p;
  (void)min_width;
  (void)min_height;
  (void)max_width;
  (void)max_height;
  EK_LOG(EK_LOG_WARN, "platform", "web: size limits don't apply; the page sizes the canvas");
}

void ek_platform_window_set_mode(ek_platform_t *p, ek_window_mode_t mode) {
  (void)p;
  // The browser may refuse without a recent user gesture; JS logs that, and
  // the state follows the browser's fullscreenchange events.
  ek_js_window_fullscreen(mode == EK_WINDOW_FULLSCREEN);
}

void ek_platform_window_maximize(ek_platform_t *p) {
  (void)p;
  EK_LOG(EK_LOG_WARN, "platform", "web: pages can't maximize the browser window");
}

void ek_platform_window_minimize(ek_platform_t *p) {
  (void)p;
  EK_LOG(EK_LOG_WARN, "platform", "web: pages can't minimize the browser window");
}

void ek_platform_window_restore(ek_platform_t *p) {
  (void)p;
  EK_LOG(EK_LOG_WARN, "platform", "web: pages can't restore the browser window");
}

// CSS cursor names, the same names cursor themes use.
static const c8 *const ek_web_cursors[EK_CURSOR_COUNT] = {
  [EK_CURSOR_ARROW] = "default",       [EK_CURSOR_TEXT] = "text",
  [EK_CURSOR_CROSSHAIR] = "crosshair", [EK_CURSOR_HAND] = "pointer",
  [EK_CURSOR_RESIZE_EW] = "ew-resize", [EK_CURSOR_RESIZE_NS] = "ns-resize",
  [EK_CURSOR_RESIZE_NWSE] = "nwse-resize", [EK_CURSOR_RESIZE_NESW] = "nesw-resize",
  [EK_CURSOR_RESIZE_ALL] = "all-scroll", [EK_CURSOR_NOT_ALLOWED] = "not-allowed",
  [EK_CURSOR_WAIT] = "wait",
};

static void ek_web_apply_cursor(ek_platform_t *p) {
  sp_str_t name = sp_cstr_as_str(p->cursor_hidden ? "none" : ek_web_cursors[p->cursor]);
  ek_js_cursor(name.data, name.len);
}

void ek_platform_cursor_set(ek_platform_t *p, ek_cursor_t cursor) {
  EK_ASSERT((u32)cursor < EK_CURSOR_COUNT);
  p->cursor = cursor;
  ek_web_apply_cursor(p);
}

void ek_platform_cursor_show(ek_platform_t *p, bool visible) {
  p->cursor_hidden = !visible;
  ek_web_apply_cursor(p);
}

// Pointer lock: the browser may refuse without a recent user gesture (JS logs that).
void ek_platform_mouse_set_relative(ek_platform_t *p, bool relative) {
  (void)p;
  ek_js_pointer_lock(relative);
}

void ek_platform_clipboard_set(ek_platform_t *p, sp_str_t text) {
  if (text.len > EK_WEB_CLIPBOARD_MAX) {
    EK_LOG(EK_LOG_ERROR, "platform", "clipboard text too large ({} bytes)", sp_fmt_uint(text.len));
    return;
  }
  ek_arena_clear(p->clipboard);
  c8 *copy = ek_arena_push(p->clipboard, text.len, 1);
  if (text.len) sp_mem_copy(copy, text.data, text.len);
  p->clipboard_text = (sp_str_t){ .data = copy, .len = text.len };
  ek_js_clipboard_write(copy, text.len);
}

// shortcut: browsers only read the clipboard asynchronously (and ask the user),
// so this returns what this page copied; add an async read request when text
// fields need paste from other programs.
sp_str_t ek_platform_clipboard_get(ek_platform_t *p, ek_arena_t *arena) {
  if (!p->clipboard_text.data && !p->warned_clipboard) {
    p->warned_clipboard = true;
    EK_LOG(EK_LOG_WARN, "platform", "web: the clipboard can't be read synchronously; only text this page "
                                    "copied comes back");
  }
  c8 *copy = ek_arena_push(arena, p->clipboard_text.len, 1);
  if (p->clipboard_text.len) sp_mem_copy(copy, p->clipboard_text.data, p->clipboard_text.len);
  return (sp_str_t){ .data = copy, .len = p->clipboard_text.len };
}

// ---------------------------------------------------------------------------
// Events

// The W3C "standard" mapping's buttons, in its order; 17 is the touchpad
// click on Sony pads in Chromium.
static const ek_pad_button_t ek_web_pad_buttons[18] = {
  EK_PAD_SOUTH, EK_PAD_EAST, EK_PAD_WEST, EK_PAD_NORTH, EK_PAD_LEFT_SHOULDER, EK_PAD_RIGHT_SHOULDER,
  EK_PAD_LEFT_TRIGGER, EK_PAD_RIGHT_TRIGGER, EK_PAD_BACK, EK_PAD_START, EK_PAD_LEFT_STICK, EK_PAD_RIGHT_STICK,
  EK_PAD_DPAD_UP, EK_PAD_DPAD_DOWN, EK_PAD_DPAD_LEFT, EK_PAD_DPAD_RIGHT, EK_PAD_GUIDE, EK_PAD_TOUCHPAD,
};

static bool ek_web_id_has(sp_str_t id, const c8 *needle) {
  u32 n = sp_cstr_len(needle);
  for (u32 i = 0; i + n <= id.len; i++) {
    u32 k = 0;
    while (k < n) {
      c8 c = id.data[i + k];
      if (c >= 'A' && c <= 'Z') c = (c8)(c - 'A' + 'a');
      if (c != needle[k]) break;
      k++;
    }
    if (k == n) return true;
  }
  return false;
}

// Gamepad.id carries the USB ids in most browsers: "054c-0ce6-..." (Firefox),
// "DualSense ... (Vendor: 054c Product: 0ce6)" (Chromium).
static ek_pad_kind_t ek_web_pad_kind(sp_str_t id) {
  if (ek_web_id_has(id, "054c")) return ek_web_id_has(id, "0ce6") || ek_web_id_has(id, "0df2") ? EK_PAD_KIND_PS5 : EK_PAD_KIND_PS4;
  if (ek_web_id_has(id, "045e") || ek_web_id_has(id, "xbox") || ek_web_id_has(id, "xinput")) return EK_PAD_KIND_XBOX;
  if (ek_web_id_has(id, "057e")) return EK_PAD_KIND_SWITCH;
  return EK_PAD_KIND_GENERIC;
}

// Reads the browser's gamepads and reports what changed. The browser lists a
// pad only after it has seen a button press on it.
static void ek_web_pads_poll(ek_platform_t *p) {
  if (!p->pads_ready) {
    for (u32 i = 0; i < EK_PAD_SLOTS; i++) p->pad_slot[i] = EK_PAD_SLOTS;
    p->pads_ready = true;
  }
  ek_js_pads_read(p->pad_raw, EK_PAD_SLOTS);
  for (u32 i = 0; i < EK_PAD_SLOTS; i++) {
    const ek_web_pad_raw_t *raw = &p->pad_raw[i];
    u32 slot = p->pad_slot[i];
    if (!raw->connected) {
      if (slot != EK_PAD_SLOTS) ek_pads_detach(&p->pads, &p->pending, slot);
      p->pad_slot[i] = EK_PAD_SLOTS;
      continue;
    }
    sp_str_t id = { .data = raw->id, .len = EK_MIN(raw->id_len, (u32)sizeof(raw->id)) };
    if (slot == EK_PAD_SLOTS) {
      ek_pad_info_t info = { .kind = ek_web_pad_kind(id), .caps = raw->flags & EK_WEB_PAD_RUMBLE ? EK_PAD_CAP_RUMBLE : 0u };
      sp_mem_copy(info.name, id.data, EK_MIN(id.len, (u32)sizeof(info.name) - 1));
      slot = ek_pads_attach(&p->pads, &p->pending, ek_pads_identity(id.data, id.len), &info);
      p->pad_slot[i] = slot;
      if (slot == EK_PAD_SLOTS) continue;
    }
    bool standard = raw->flags & EK_WEB_PAD_STANDARD;
    u32 buttons = standard ? (u32)EK_ARRAY_COUNT(ek_web_pad_buttons) : EK_MIN(EK_WEB_PAD_BUTTONS, (u32)EK_PAD_BUTTON_COUNT);
    for (u32 b = 0; b < buttons; b++) {
      ek_pad_button_t button = standard ? ek_web_pad_buttons[b] : (ek_pad_button_t)b;
      ek_pads_button(&p->pads, &p->pending, slot, button, (raw->pressed >> b) & 1u);
    }
    ek_pads_axis(&p->pads, slot, EK_PAD_AXIS_LEFT_X, raw->axes[0]);
    ek_pads_axis(&p->pads, slot, EK_PAD_AXIS_LEFT_Y, raw->axes[1]);
    ek_pads_axis(&p->pads, slot, EK_PAD_AXIS_RIGHT_X, raw->axes[2]);
    ek_pads_axis(&p->pads, slot, EK_PAD_AXIS_RIGHT_Y, raw->axes[3]);
    if (standard) {
      ek_pads_axis(&p->pads, slot, EK_PAD_AXIS_LEFT_TRIGGER, raw->buttons[6]);
      ek_pads_axis(&p->pads, slot, EK_PAD_AXIS_RIGHT_TRIGGER, raw->buttons[7]);
    }
  }
  ek_pads_flush(&p->pads, &p->pending);
}

ek_pad_info_t ek_platform_pad_info(ek_platform_t *p, u32 slot) {
  return ek_pads_info(&p->pads, slot);
}

void ek_platform_pad_rumble(ek_platform_t *p, u32 slot, f32 low, f32 high) {
  for (u32 i = 0; i < EK_PAD_SLOTS; i++) {
    if (p->pad_slot[i] == slot) ek_js_pad_rumble(i, EK_CLAMP(low, 0.0f, 1.0f), EK_CLAMP(high, 0.0f, 1.0f));
  }
}

// No light control in the Gamepad API.
void ek_platform_pad_light(ek_platform_t *p, u32 slot, u8 r, u8 g, u8 b) {
  (void)p;
  (void)slot;
  (void)r;
  (void)g;
  (void)b;
}

void ek_platform_poll_events(ek_platform_t *p) {
  ek_web_pads_poll(p); // into pending, which becomes this frame's events below
  p->events = p->pending;
  ek_event_queue_clear(&p->pending);
  if (p->events.dropped) {
    EK_LOG(EK_LOG_WARN, "platform", "event queue full: dropped {} events", sp_fmt_uint(p->events.dropped));
  }
}

ek_events_t ek_platform_events(ek_platform_t *p) {
  return ek_event_queue_events(&p->events);
}

// KeyboardEvent.code names the physical key, after the US layout like ek_key_t.
typedef struct {
  const c8 *code;
  ek_key_t key;
} ek_web_key_code_t;

static const ek_web_key_code_t ek_web_key_codes[] = {
  { "KeyA", EK_KEY_A }, { "KeyB", EK_KEY_B }, { "KeyC", EK_KEY_C }, { "KeyD", EK_KEY_D }, { "KeyE", EK_KEY_E },
  { "KeyF", EK_KEY_F }, { "KeyG", EK_KEY_G }, { "KeyH", EK_KEY_H }, { "KeyI", EK_KEY_I }, { "KeyJ", EK_KEY_J },
  { "KeyK", EK_KEY_K }, { "KeyL", EK_KEY_L }, { "KeyM", EK_KEY_M }, { "KeyN", EK_KEY_N }, { "KeyO", EK_KEY_O },
  { "KeyP", EK_KEY_P }, { "KeyQ", EK_KEY_Q }, { "KeyR", EK_KEY_R }, { "KeyS", EK_KEY_S }, { "KeyT", EK_KEY_T },
  { "KeyU", EK_KEY_U }, { "KeyV", EK_KEY_V }, { "KeyW", EK_KEY_W }, { "KeyX", EK_KEY_X }, { "KeyY", EK_KEY_Y },
  { "KeyZ", EK_KEY_Z },
  { "Digit0", EK_KEY_0 }, { "Digit1", EK_KEY_1 }, { "Digit2", EK_KEY_2 }, { "Digit3", EK_KEY_3 },
  { "Digit4", EK_KEY_4 }, { "Digit5", EK_KEY_5 }, { "Digit6", EK_KEY_6 }, { "Digit7", EK_KEY_7 },
  { "Digit8", EK_KEY_8 }, { "Digit9", EK_KEY_9 },
  { "F1", EK_KEY_F1 }, { "F2", EK_KEY_F2 }, { "F3", EK_KEY_F3 }, { "F4", EK_KEY_F4 }, { "F5", EK_KEY_F5 },
  { "F6", EK_KEY_F6 }, { "F7", EK_KEY_F7 }, { "F8", EK_KEY_F8 }, { "F9", EK_KEY_F9 }, { "F10", EK_KEY_F10 },
  { "F11", EK_KEY_F11 }, { "F12", EK_KEY_F12 },
  { "Escape", EK_KEY_ESCAPE }, { "Enter", EK_KEY_ENTER }, { "Tab", EK_KEY_TAB }, { "Backspace", EK_KEY_BACKSPACE },
  { "Space", EK_KEY_SPACE }, { "Insert", EK_KEY_INSERT }, { "Delete", EK_KEY_DELETE }, { "Home", EK_KEY_HOME },
  { "End", EK_KEY_END }, { "PageUp", EK_KEY_PAGE_UP }, { "PageDown", EK_KEY_PAGE_DOWN },
  { "ArrowLeft", EK_KEY_LEFT }, { "ArrowRight", EK_KEY_RIGHT }, { "ArrowUp", EK_KEY_UP }, { "ArrowDown", EK_KEY_DOWN },
  { "Minus", EK_KEY_MINUS }, { "Equal", EK_KEY_EQUAL }, { "BracketLeft", EK_KEY_LEFT_BRACKET },
  { "BracketRight", EK_KEY_RIGHT_BRACKET }, { "Backslash", EK_KEY_BACKSLASH }, { "Semicolon", EK_KEY_SEMICOLON },
  { "Quote", EK_KEY_APOSTROPHE }, { "Backquote", EK_KEY_GRAVE }, { "Comma", EK_KEY_COMMA },
  { "Period", EK_KEY_PERIOD }, { "Slash", EK_KEY_SLASH }, { "IntlBackslash", EK_KEY_NON_US_BACKSLASH },
  { "CapsLock", EK_KEY_CAPS_LOCK }, { "ScrollLock", EK_KEY_SCROLL_LOCK }, { "NumLock", EK_KEY_NUM_LOCK },
  { "PrintScreen", EK_KEY_PRINT_SCREEN }, { "Pause", EK_KEY_PAUSE }, { "ContextMenu", EK_KEY_MENU },
  { "ShiftLeft", EK_KEY_LEFT_SHIFT }, { "ControlLeft", EK_KEY_LEFT_CTRL }, { "AltLeft", EK_KEY_LEFT_ALT },
  { "MetaLeft", EK_KEY_LEFT_SUPER }, { "ShiftRight", EK_KEY_RIGHT_SHIFT }, { "ControlRight", EK_KEY_RIGHT_CTRL },
  { "AltRight", EK_KEY_RIGHT_ALT }, { "MetaRight", EK_KEY_RIGHT_SUPER },
  { "Numpad0", EK_KEY_KP_0 }, { "Numpad1", EK_KEY_KP_1 }, { "Numpad2", EK_KEY_KP_2 }, { "Numpad3", EK_KEY_KP_3 },
  { "Numpad4", EK_KEY_KP_4 }, { "Numpad5", EK_KEY_KP_5 }, { "Numpad6", EK_KEY_KP_6 }, { "Numpad7", EK_KEY_KP_7 },
  { "Numpad8", EK_KEY_KP_8 }, { "Numpad9", EK_KEY_KP_9 }, { "NumpadDecimal", EK_KEY_KP_DECIMAL },
  { "NumpadDivide", EK_KEY_KP_DIVIDE }, { "NumpadMultiply", EK_KEY_KP_MULTIPLY },
  { "NumpadSubtract", EK_KEY_KP_SUBTRACT }, { "NumpadAdd", EK_KEY_KP_ADD }, { "NumpadEnter", EK_KEY_KP_ENTER },
  { "NumpadEqual", EK_KEY_KP_EQUAL },
};

static ek_key_t ek_web_key_from_code(sp_str_t code) {
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_web_key_codes); i++) {
    if (sp_str_equal_cstr(code, ek_web_key_codes[i].code)) return ek_web_key_codes[i].key;
  }
  return EK_KEY_UNKNOWN;
}

static void ek_web_push(ek_platform_t *p, ek_event_t event) {
  ek_event_push(&p->pending, event);
}

// ---------------------------------------------------------------------------
// IO requests: packaged data is in memory already; saves go to the page.

ek_audio_device_t *ek_platform_audio_device(ek_platform_t *p, bool input) {
  return input ? &p->audio_in : &p->audio;
}

static ek_io_t *ek_platform_io_state(ek_platform_t *p) {
  return &p->io; // io.p is set once, at creation: the IO thread reads it
}

u32 ek_platform_io_submit(ek_platform_t *p, ek_io_op_t op, sp_str_t name, sp_mem_slice_t data) {
  ek_io_t *io = ek_platform_io_state(p);
  u32 slot = ek_io_take(io, op, name, data);
  if (slot >= EK_IO_SLOTS) return slot;
  if (op == EK_IO_DATA_READ) {
    ek_io_run(io, slot); // done before it returns
    return slot;
  }
  // The database: "org/app", or the page's default.
  c8 db[160];
  u32 db_len = 0;
  if (io->app_len) {
    sp_io_mem_writer_t w;
    sp_io_mem_writer_from_buffer(&w, db, sizeof(db));
    sp_str_t org = { .data = io->org, .len = io->org_len };
    sp_str_t app = { .data = io->app, .len = io->app_len };
    sp_fmt_io(&w.base, "{}{}{}", sp_fmt_str(org), sp_fmt_cstr(org.len ? "/" : ""), sp_fmt_str(app));
    db_len = (u32)w.pos;
  }
  ek_io_slot_t *s = &io->slots[slot];
  ek_js_io(slot, (u32)op, db, db_len, s->name.data, s->name.len, s->data.data, (u32)s->data.len);
  return slot;
}

// Nothing to wait for: the page finishes requests between frames, and the
// browser finishes IndexedDB writes it has started even as the tab closes.

// ---------------------------------------------------------------------------
// Window extras

// No positions on the web: the page lays the canvas out.
bool ek_platform_window_position(ek_platform_t *p, s32 *x, s32 *y) {
  (void)p;
  *x = *y = 0;
  return false;
}

void ek_platform_window_set_position(ek_platform_t *p, s32 x, s32 y) {
  (void)p;
  (void)x;
  (void)y;
}

void ek_platform_window_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height) {
  (void)p;
  ek_js_set_icon(rgba && width && height ? rgba : NULL, width, height);
}

void ek_platform_window_set_opacity(ek_platform_t *p, f32 opacity) {
  (void)p;
  ek_js_set_opacity(EK_CLAMP(opacity, 0.0f, 1.0f));
}

void ek_platform_window_focus(ek_platform_t *p) {
  (void)p;
  ek_js_focus();
}

// A page can't move its browser window, nor let clicks through to the desktop.
bool ek_platform_window_drag(ek_platform_t *p) {
  (void)p;
  return false;
}

void ek_platform_window_set_input_region(ek_platform_t *p, const ek_window_rect_t *rects, u32 count) {
  (void)p, (void)rects, (void)count;
}

// One monitor: the screen the page is on.
u32 ek_platform_monitors(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]) {
  (void)p;
  f32 v[8] = {0};
  ek_js_screen(v);
  out[0] = (ek_monitor_t){ .name = "screen", .width = (u32)v[0], .height = (u32)v[1], .work_x = (s32)v[2],
                           .work_y = (s32)v[3], .work_width = (u32)v[4], .work_height = (u32)v[5], .scale = v[6],
                           .refresh = v[7], .primary = true };
  return 1;
}

u32 ek_platform_window_monitor(ek_platform_t *p) {
  (void)p;
  return 0;
}

bool ek_platform_wait_events(ek_platform_t *p, u64 timeout_ns) {
  (void)timeout_ns;
  return p->pending.count > 0; // the browser drives frames: never sleep here
}

// Without the Keyboard Map API (Firefox, Safari): the US layout's.
static u32 ek_web_us_label(ek_key_t key) {
  if (key >= EK_KEY_A && key <= EK_KEY_Z) return 'A' + (u32)(key - EK_KEY_A);
  if (key >= EK_KEY_0 && key <= EK_KEY_9) return '0' + (u32)(key - EK_KEY_0);
  switch (key) {
    case EK_KEY_MINUS: return '-';
    case EK_KEY_EQUAL: return '=';
    case EK_KEY_LEFT_BRACKET: return '[';
    case EK_KEY_RIGHT_BRACKET: return ']';
    case EK_KEY_BACKSLASH: return '\\';
    case EK_KEY_SEMICOLON: return ';';
    case EK_KEY_APOSTROPHE: return '\'';
    case EK_KEY_GRAVE: return '`';
    case EK_KEY_COMMA: return ',';
    case EK_KEY_PERIOD: return '.';
    case EK_KEY_SLASH: return '/';
    default: return 0;
  }
}

sp_str_t ek_platform_key_label(ek_platform_t *p, ek_key_t key, ek_arena_t *arena) {
  (void)p;
  if ((u32)key >= EK_KEY_COUNT) return sp_str_lit("");
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_web_key_codes); i++) {
    if (ek_web_key_codes[i].key != key) continue;
    sp_str_t code = sp_cstr_as_str(ek_web_key_codes[i].code);
    c8 buf[16];
    s32 n = ek_js_key_label(code.data, code.len, buf, sizeof(buf));
    if (n > 0) {
      sp_str_t label = { .data = buf, .len = (u32)n };
      u32 c = 0;
      sp_str_for_utf8(label, it) {
        c = it.codepoint;
        break;
      }
      return ek_platform_key_label_from(key, c, arena);
    }
    break;
  }
  return ek_platform_key_label_from(key, ek_web_us_label(key), arena);
}

// On: a hidden text field over the rect takes the focus (IME composition,
// phone keyboards); typed text comes from it. Off: no text at all.
void ek_platform_text_input_start(ek_platform_t *p, s32 x, s32 y, u32 width, u32 height) {
  p->text_off = false;
  ek_js_text_input(1, (f32)x, (f32)y, (f32)width, (f32)height);
}

void ek_platform_text_input_stop(ek_platform_t *p) {
  p->text_off = true;
  ek_js_text_input(0, 0, 0, 0, 0);
}

// Popup blockers allow it within a few seconds of a click or key (transient
// activation): call it from the frame that saw the input.
bool ek_platform_offer_file(ek_platform_t *p, sp_str_t name, sp_mem_slice_t data) {
  (void)p;
  ek_js_offer_file(name.data, name.len, data.data, (u32)data.len);
  return true;
}

bool ek_platform_open_url(ek_platform_t *p, sp_str_t url) {
  (void)p;
  if (!ek_platform_url_allowed(url)) {
    EK_LOG(EK_LOG_WARN, "platform", "open_url: refused (only http, https and mailto, percent-encoded): {}",
           sp_fmt_str(url));
    return false;
  }
  return ek_js_open_url(url.data, url.len) != 0;
}

bool ek_platform_open_path(ek_platform_t *p, sp_str_t path) {
  (void)p, (void)path;
  return false;
}

bool ek_platform_open_terminal(ek_platform_t *p, sp_str_t dir) {
  (void)p, (void)dir;
  return false;
}

u64 ek_platform_drop_size(ek_platform_t *p, sp_str_t path) {
  (void)p;
  f64 size = ek_js_drop_size(path.data, path.len);
  return size > 0.0 ? (u64)size : 0u;
}

ek_err_t ek_platform_drop_read(ek_platform_t *p, sp_str_t path, ek_arena_t *arena, sp_mem_slice_t *out) {
  (void)p;
  *out = (sp_mem_slice_t){0};
  f64 size = ek_js_drop_size(path.data, path.len);
  if (size < 0.0) return EK_ERR_NOT_FOUND;
  if (size > EK_WEB_DROP_MOST) return EK_ERR_OUT_OF_MEMORY;
  u8 *data = ek_arena_push(arena, (u64)size + 1u, 16);
  if (!ek_js_drop_copy(path.data, path.len, data)) return EK_ERR_IO;
  *out = (sp_mem_slice_t){ .data = data, .len = (u64)size };
  return EK_OK;
}

// ---------------------------------------------------------------------------
// Exports, called by js/ek_platform.js. Modifier bitmasks use the EK_MOD_*
// bits; mouse buttons are DOM MouseEvent.button numbers.

EK_WEB_EXPORT(ek_web_init)
ek_platform_t *ek_web_init(u32 width, u32 height, f64 scale) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_arena_t *clipboard = ek_arena_create(EK_WEB_CLIPBOARD_MAX + EK_MB(1));
  if (!arena || !clipboard) return NULL;

  ek_platform_t *p = EK_PUSH(arena, ek_platform_t);
  p->arena = arena;
  p->clipboard = clipboard;
  p->io.p = p;
  p->window = (ek_window_state_t){ .width = width, .height = height, .scale = (f32)scale };

  p->engine = ek_engine_init(p);
  if (!p->engine) return NULL;
  return p;
}

// 1 while running. The frame that returns 0 has shut the engine down. ms: requestAnimationFrame's time.
EK_WEB_EXPORT(ek_web_frame)
u32 ek_web_frame(ek_platform_t *p, f64 ms) {
  p->frame_ns = (u64)(ms * 1e6);
  if (!p->engine) return 0;
  if (ek_engine_frame(p->engine)) return 1;
  int status = ek_engine_shutdown(p->engine);
  p->engine = NULL;
  ek_platform_window_close(p);
  EK_LOG(EK_LOG_INFO, "platform", "web: the engine stopped with status {}", sp_fmt_int(status));
  return 0;
}

EK_WEB_EXPORT(ek_web_scratch)
c8 *ek_web_scratch(ek_platform_t *p) {
  return p->scratch;
}

// The key's KeyboardEvent.code is in the scratch buffer.
EK_WEB_EXPORT(ek_web_key)
void ek_web_key(ek_platform_t *p, u32 code_len, u32 down, u32 repeat, u32 mods) {
  ek_key_t key = ek_web_key_from_code((sp_str_t){ .data = p->scratch, .len = EK_MIN(code_len, (u32)sizeof(p->scratch)) });
  if (key == EK_KEY_UNKNOWN) return;
  if (!down && !p->held[key]) return; // pressed before the page had focus
  p->held[key] = down;
  ek_web_push(p, (ek_event_t){
    .type = down ? EK_EVENT_KEY_DOWN : EK_EVENT_KEY_UP,
    .key = { .key = key, .mods = mods, .repeat = down && repeat },
  });
}

EK_WEB_EXPORT(ek_web_text)
void ek_web_text(ek_platform_t *p, u32 codepoint) {
  if (codepoint < 32 || (codepoint >= 127 && codepoint < 160)) return; // control characters
  if (p->text_off) return;
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_TEXT, .text.codepoint = codepoint });
}

// A file dropped on the canvas: its name is in the scratch buffer, its bytes
// with the page (ek_js_drop_copy).
EK_WEB_EXPORT(ek_web_drop)
void ek_web_drop(ek_platform_t *p, u32 name_len, f64 x, f64 y) {
  sp_str_t name = { .data = p->scratch, .len = EK_MIN(name_len, (u32)sizeof(p->scratch)) };
  u32 index = ek_event_push_string(&p->pending, name);
  if (index == UINT32_MAX) return;
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_FILE_DROPPED, .drop = { .x = (f32)x, .y = (f32)y, .path = index } });
}

// A save request's result: room for size bytes in the slot's arena, for the
// page to fill before ek_web_io_done.
EK_WEB_EXPORT(ek_web_io_alloc)
u8 *ek_web_io_alloc(ek_platform_t *p, u32 slot, u32 size) {
  if (slot >= EK_IO_SLOTS) return NULL;
  return ek_arena_push(p->io.slots[slot].arena, (u64)size + 1u, 16);
}

// The request in slot finished with err (an ek_err_t); its result is the
// size bytes at result. A listing comes as "name\tsize\tmodified\n" lines.
EK_WEB_EXPORT(ek_web_io_done)
void ek_web_io_done(ek_platform_t *p, u32 slot, u32 err, u8 *result, u32 size) {
  if (slot >= EK_IO_SLOTS) return;
  ek_io_slot_t *s = &p->io.slots[slot];
  sp_mem_slice_t out = { .data = result, .len = result ? size : 0u };
  if (err == EK_OK && s->op == EK_IO_SAVE_LIST) {
    u32 lines = 0;
    for (u32 i = 0; i < out.len; i++) lines += out.data[i] == '\n';
    ek_file_info_t *list = EK_PUSH_ARRAY(s->arena, ek_file_info_t, lines ? lines : 1u);
    u32 n = 0, at = 0;
    while (at < out.len && n < lines) {
      u32 start = at;
      sp_str_t fields[3] = {0};
      u32 f = 0;
      for (; at <= out.len; at++) {
        bool end = at == out.len || out.data[at] == '\n';
        if (end || out.data[at] == '\t') {
          if (f < 3) fields[f++] = (sp_str_t){ .data = (const c8 *)out.data + start, .len = at - start };
          start = at + 1;
          if (end) break;
        }
      }
      at++;
      u64 bytes = 0, modified = 0;
      sp_parse_u64_ex(fields[1], &bytes);
      sp_parse_u64_ex(fields[2], &modified);
      list[n++] = (ek_file_info_t){ .name = fields[0], .size = bytes, .modified = (s64)modified };
    }
    out = (sp_mem_slice_t){ .data = (u8 *)list, .len = (u64)n * sizeof(ek_file_info_t) };
  }
  ek_io_complete(&p->io, slot, (ek_err_t)err, out);
}

EK_WEB_EXPORT(ek_web_monitors_changed)
void ek_web_monitors_changed(ek_platform_t *p) {
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
}

EK_WEB_EXPORT(ek_web_resize)
void ek_web_resize(ek_platform_t *p, u32 width, u32 height) {
  if (width == p->window.width && height == p->window.height) return;
  p->window.width = width;
  p->window.height = height;
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_WINDOW_RESIZED, .resize = { width, height } });
}

EK_WEB_EXPORT(ek_web_scale)
void ek_web_scale(ek_platform_t *p, f64 scale) {
  if ((f32)scale == p->window.scale) return;
  p->window.scale = (f32)scale;
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = (f32)scale });
}

// A hidden tab is the web's "minimized".
EK_WEB_EXPORT(ek_web_visibility)
void ek_web_visibility(ek_platform_t *p, u32 hidden, u32 fullscreen) {
  if ((bool)hidden == p->window.minimized && (bool)fullscreen == p->window.fullscreen) return;
  p->window.minimized = hidden;
  p->window.fullscreen = fullscreen;
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_WINDOW_STATE_CHANGED });
}

EK_WEB_EXPORT(ek_web_focus)
void ek_web_focus(ek_platform_t *p, u32 focused) {
  if ((bool)focused == p->window.focused) return;
  p->window.focused = focused;
  if (!focused) {
    for (u32 key = 0; key < EK_KEY_COUNT; key++) {
      if (!p->held[key]) continue;
      p->held[key] = false;
      ek_web_push(p, (ek_event_t){ .type = EK_EVENT_KEY_UP, .key.key = (ek_key_t)key });
    }
  }
  ek_web_push(p, (ek_event_t){ .type = focused ? EK_EVENT_FOCUS_GAINED : EK_EVENT_FOCUS_LOST });
}

EK_WEB_EXPORT(ek_web_mouse_move)
void ek_web_mouse_move(ek_platform_t *p, f64 x, f64 y, f64 dx, f64 dy) {
  ek_web_push(p, (ek_event_t){
    .type = EK_EVENT_MOUSE_MOVED,
    .mouse = { .x = (f32)x, .y = (f32)y, .dx = (f32)dx, .dy = (f32)dy },
  });
}

EK_WEB_EXPORT(ek_web_mouse_button)
void ek_web_mouse_button(ek_platform_t *p, f64 x, f64 y, u32 dom_button, u32 down, u32 mods) {
  ek_mouse_button_t button;
  switch (dom_button) {
    case 0:  button = EK_MOUSE_LEFT; break;
    case 1:  button = EK_MOUSE_MIDDLE; break;
    case 2:  button = EK_MOUSE_RIGHT; break;
    case 3:  button = EK_MOUSE_BACK; break;
    case 4:  button = EK_MOUSE_FORWARD; break;
    default: return;
  }
  ek_web_push(p, (ek_event_t){
    .type = down ? EK_EVENT_MOUSE_DOWN : EK_EVENT_MOUSE_UP,
    .mouse = { .x = (f32)x, .y = (f32)y, .button = button, .mods = mods },
  });
}

EK_WEB_EXPORT(ek_web_mouse_wheel)
void ek_web_mouse_wheel(ek_platform_t *p, f64 x, f64 y) {
  ek_web_push(p, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel = { (f32)x, (f32)y } });
}

EK_WEB_EXPORT(ek_web_mouse_inside)
void ek_web_mouse_inside(ek_platform_t *p, u32 inside, f64 x, f64 y) {
  p->window.mouse_inside = inside;
  ek_web_push(p, (ek_event_t){
    .type = inside ? EK_EVENT_MOUSE_ENTERED : EK_EVENT_MOUSE_LEFT,
    .mouse = { .x = (f32)x, .y = (f32)y },
  });
}

bool ek_platform_capture_start(ek_platform_t *p, sp_str_t name, bool with_audio, u32 quality) {
  (void)p;
  return ek_js_capture_start(name.data, name.len, with_audio ? 1u : 0u, quality) != 0u;
}

void ek_platform_capture_stop(ek_platform_t *p) {
  (void)p;
  ek_js_capture_stop();
}

#endif // !EK_BASE_ONLY

// ---------------------------------------------------------------------------
// Network sockets: browsers can't open them (WebSocket and WebTransport come later, through JS). Every call fails.

bool ek_platform_net_supported(ek_platform_t *p) { (void)p; return false; }
ek_platform_socket_t ek_platform_tcp_listen(ek_platform_t *p, u16 port, u16 *bound) { (void)p; (void)port; if (bound) *bound = 0; return (ek_platform_socket_t){0}; }
ek_platform_socket_t ek_platform_tcp_accept(ek_platform_t *p, ek_platform_socket_t l, ek_net_addr_t *peer) { (void)p; (void)l; (void)peer; return (ek_platform_socket_t){0}; }
ek_platform_socket_t ek_platform_tcp_connect(ek_platform_t *p, const ek_net_addr_t *to) { (void)p; (void)to; return (ek_platform_socket_t){0}; }
s32 ek_platform_tcp_status(ek_platform_t *p, ek_platform_socket_t s) { (void)p; (void)s; return -1; }
s64 ek_platform_socket_send(ek_platform_t *p, ek_platform_socket_t s, const void *d, u64 n) { (void)p; (void)s; (void)d; (void)n; return -1; }
s64 ek_platform_socket_recv(ek_platform_t *p, ek_platform_socket_t s, void *d, u64 n) { (void)p; (void)s; (void)d; (void)n; return -1; }
ek_platform_socket_t ek_platform_udp_open(ek_platform_t *p, u32 family, u16 port) { (void)p; (void)family; (void)port; return (ek_platform_socket_t){0}; }
bool ek_platform_udp_send(ek_platform_t *p, ek_platform_socket_t s, const ek_net_addr_t *to, const void *d, u64 n) { (void)p; (void)s; (void)to; (void)d; (void)n; return false; }
s64 ek_platform_udp_recv(ek_platform_t *p, ek_platform_socket_t s, ek_net_addr_t *from, void *d, u64 n) { (void)p; (void)s; (void)from; (void)d; (void)n; return -1; }
void ek_platform_socket_close(ek_platform_t *p, ek_platform_socket_t s) { (void)p; (void)s; }
u32 ek_platform_net_addresses(ek_platform_t *p, ek_net_addr_t *out, u32 max) { (void)p; (void)out; (void)max; return 0; }
bool ek_platform_net_gateway(ek_platform_t *p, ek_net_addr_t *out) { (void)p; (void)out; return false; }
bool ek_platform_random_bytes(void *out, u64 len) { (void)out; (void)len; return false; }
