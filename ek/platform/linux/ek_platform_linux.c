// Linux: the OS side of the platform (time, memory, files, libraries, logging,
// main) and the choice of window system. Each window system lives in its own
// file (ek_platform_x11.c, ek_platform_wayland.c).
//
// The binary links only libc, libdl, libpthread and libm: window system, GPU
// and audio libraries are loaded at runtime, so one binary runs on any distro.

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>
#include <linux/futex.h>
#include <linux/input-event-codes.h>

#define EK_LINUX_PATH_MAX 4096u
#define EK_LINUX_CLIPBOARD_MAX EK_MB(64)

typedef struct ek_x11 ek_x11_t;
typedef struct ek_wayland ek_wayland_t;
typedef struct ek_linux_wsi ek_linux_wsi_t;
typedef struct ek_linux_pads ek_linux_pads_t; // ek_platform_linux_pads.c

struct ek_platform {
  ek_arena_t *arena;
  ek_event_queue_t events;
  ek_window_state_t window;  // kept current by the window system
  const ek_linux_wsi_t *wsi; // the window system in use; NULL until a window opens
  ek_x11_t *x11;
  ek_wayland_t *wayland;
  ek_arena_t *clipboard;     // holds clipboard_text while we own the clipboard
  sp_str_t clipboard_text;
  ek_linux_pads_t *pads;     // NULL until the first poll
  c8 exe_dir[EK_LINUX_PATH_MAX];
  u32 exe_dir_len;
  u32 argc;
  char **argv; // after the program name
  pid_t url_children[8]; // xdg-open runs we still have to reap
  ek_io_t io;            // saves and data requests (ek_platform_io.c)
  ek_audio_device_t audio; // the sound device (ek_platform_audio.c)
  ek_audio_device_t audio_in; // the input (a microphone)
};

// ---------------------------------------------------------------------------
// Window systems. One is picked at runtime when the window opens:
// EK_WINDOWING=x11|wayland forces one, otherwise the first that opens wins.
// Each fills p->window and pushes events; the code here only dispatches.
struct ek_linux_wsi {
  const c8 *name;
  ek_native_window_kind_t kind; // what its windows are to the GPU
  u32 caps; // EK_WINDOW_CAP_*: what open can do with the desc's options
  bool (*open)(ek_platform_t *p, const ek_window_desc_t *desc);
  void (*close)(ek_platform_t *p);
  void (*poll)(ek_platform_t *p);
  ek_native_window_t (*native_window)(ek_platform_t *p);
  const c8 *(*describe)(ek_platform_t *p); // for the log: how it runs (XWayland, who draws the title bar)
  void (*set_title)(ek_platform_t *p, sp_str_t title);
  void (*set_size)(ek_platform_t *p, u32 width, u32 height);
  void (*set_size_limits)(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height);
  void (*set_mode)(ek_platform_t *p, ek_window_mode_t mode);
  void (*maximize)(ek_platform_t *p);
  void (*minimize)(ek_platform_t *p);
  void (*restore)(ek_platform_t *p);
  void (*set_cursor)(ek_platform_t *p, ek_cursor_t cursor);
  void (*show_cursor)(ek_platform_t *p, bool visible);
  void (*set_relative_mouse)(ek_platform_t *p, bool relative);
  void (*clipboard_own)(ek_platform_t *p); // p->clipboard_text holds the new text
  sp_str_t (*clipboard_get)(ek_platform_t *p, ek_arena_t *arena);
  bool (*position)(ek_platform_t *p, s32 *x, s32 *y);
  void (*set_position)(ek_platform_t *p, s32 x, s32 y);
  void (*set_icon)(ek_platform_t *p, const u8 *rgba, u32 width, u32 height);
  void (*set_opacity)(ek_platform_t *p, f32 opacity);
  void (*focus)(ek_platform_t *p);
  bool (*drag)(ek_platform_t *p);
  void (*set_input_region)(ek_platform_t *p, const ek_window_rect_t *rects, u32 count);
  u32 (*monitors)(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]);
  u32 (*window_monitor)(ek_platform_t *p);
  bool (*wait)(ek_platform_t *p, u64 timeout_ns);
  u32 (*key_codepoint)(ek_platform_t *p, ek_key_t key); // what the key types unshifted; 0: nothing
  void (*text_input)(ek_platform_t *p, bool on, s32 x, s32 y, u32 width, u32 height);
};

// ---------------------------------------------------------------------------
// Keys. X11 and Wayland both report evdev key codes (X11 adds 8), so the
// window systems share this table.
static const ek_key_t ek_linux_keys[256] = {
  [KEY_A] = EK_KEY_A, [KEY_B] = EK_KEY_B, [KEY_C] = EK_KEY_C, [KEY_D] = EK_KEY_D,
  [KEY_E] = EK_KEY_E, [KEY_F] = EK_KEY_F, [KEY_G] = EK_KEY_G, [KEY_H] = EK_KEY_H,
  [KEY_I] = EK_KEY_I, [KEY_J] = EK_KEY_J, [KEY_K] = EK_KEY_K, [KEY_L] = EK_KEY_L,
  [KEY_M] = EK_KEY_M, [KEY_N] = EK_KEY_N, [KEY_O] = EK_KEY_O, [KEY_P] = EK_KEY_P,
  [KEY_Q] = EK_KEY_Q, [KEY_R] = EK_KEY_R, [KEY_S] = EK_KEY_S, [KEY_T] = EK_KEY_T,
  [KEY_U] = EK_KEY_U, [KEY_V] = EK_KEY_V, [KEY_W] = EK_KEY_W, [KEY_X] = EK_KEY_X,
  [KEY_Y] = EK_KEY_Y, [KEY_Z] = EK_KEY_Z,
  [KEY_0] = EK_KEY_0, [KEY_1] = EK_KEY_1, [KEY_2] = EK_KEY_2, [KEY_3] = EK_KEY_3,
  [KEY_4] = EK_KEY_4, [KEY_5] = EK_KEY_5, [KEY_6] = EK_KEY_6, [KEY_7] = EK_KEY_7,
  [KEY_8] = EK_KEY_8, [KEY_9] = EK_KEY_9,
  [KEY_F1] = EK_KEY_F1, [KEY_F2] = EK_KEY_F2, [KEY_F3] = EK_KEY_F3, [KEY_F4] = EK_KEY_F4,
  [KEY_F5] = EK_KEY_F5, [KEY_F6] = EK_KEY_F6, [KEY_F7] = EK_KEY_F7, [KEY_F8] = EK_KEY_F8,
  [KEY_F9] = EK_KEY_F9, [KEY_F10] = EK_KEY_F10, [KEY_F11] = EK_KEY_F11, [KEY_F12] = EK_KEY_F12,
  [KEY_ESC] = EK_KEY_ESCAPE, [KEY_ENTER] = EK_KEY_ENTER, [KEY_TAB] = EK_KEY_TAB,
  [KEY_BACKSPACE] = EK_KEY_BACKSPACE, [KEY_SPACE] = EK_KEY_SPACE,
  [KEY_INSERT] = EK_KEY_INSERT, [KEY_DELETE] = EK_KEY_DELETE, [KEY_HOME] = EK_KEY_HOME,
  [KEY_END] = EK_KEY_END, [KEY_PAGEUP] = EK_KEY_PAGE_UP, [KEY_PAGEDOWN] = EK_KEY_PAGE_DOWN,
  [KEY_LEFT] = EK_KEY_LEFT, [KEY_RIGHT] = EK_KEY_RIGHT, [KEY_UP] = EK_KEY_UP, [KEY_DOWN] = EK_KEY_DOWN,
  [KEY_MINUS] = EK_KEY_MINUS, [KEY_EQUAL] = EK_KEY_EQUAL,
  [KEY_LEFTBRACE] = EK_KEY_LEFT_BRACKET, [KEY_RIGHTBRACE] = EK_KEY_RIGHT_BRACKET,
  [KEY_BACKSLASH] = EK_KEY_BACKSLASH, [KEY_SEMICOLON] = EK_KEY_SEMICOLON,
  [KEY_APOSTROPHE] = EK_KEY_APOSTROPHE, [KEY_GRAVE] = EK_KEY_GRAVE, [KEY_COMMA] = EK_KEY_COMMA,
  [KEY_DOT] = EK_KEY_PERIOD, [KEY_SLASH] = EK_KEY_SLASH, [KEY_102ND] = EK_KEY_NON_US_BACKSLASH,
  [KEY_CAPSLOCK] = EK_KEY_CAPS_LOCK, [KEY_SCROLLLOCK] = EK_KEY_SCROLL_LOCK,
  [KEY_NUMLOCK] = EK_KEY_NUM_LOCK, [KEY_SYSRQ] = EK_KEY_PRINT_SCREEN, [KEY_PAUSE] = EK_KEY_PAUSE,
  [KEY_COMPOSE] = EK_KEY_MENU,
  [KEY_LEFTSHIFT] = EK_KEY_LEFT_SHIFT, [KEY_LEFTCTRL] = EK_KEY_LEFT_CTRL,
  [KEY_LEFTALT] = EK_KEY_LEFT_ALT, [KEY_LEFTMETA] = EK_KEY_LEFT_SUPER,
  [KEY_RIGHTSHIFT] = EK_KEY_RIGHT_SHIFT, [KEY_RIGHTCTRL] = EK_KEY_RIGHT_CTRL,
  [KEY_RIGHTALT] = EK_KEY_RIGHT_ALT, [KEY_RIGHTMETA] = EK_KEY_RIGHT_SUPER,
  [KEY_KP0] = EK_KEY_KP_0, [KEY_KP1] = EK_KEY_KP_1, [KEY_KP2] = EK_KEY_KP_2, [KEY_KP3] = EK_KEY_KP_3,
  [KEY_KP4] = EK_KEY_KP_4, [KEY_KP5] = EK_KEY_KP_5, [KEY_KP6] = EK_KEY_KP_6, [KEY_KP7] = EK_KEY_KP_7,
  [KEY_KP8] = EK_KEY_KP_8, [KEY_KP9] = EK_KEY_KP_9,
  [KEY_KPDOT] = EK_KEY_KP_DECIMAL, [KEY_KPSLASH] = EK_KEY_KP_DIVIDE,
  [KEY_KPASTERISK] = EK_KEY_KP_MULTIPLY, [KEY_KPMINUS] = EK_KEY_KP_SUBTRACT,
  [KEY_KPPLUS] = EK_KEY_KP_ADD, [KEY_KPENTER] = EK_KEY_KP_ENTER, [KEY_KPEQUAL] = EK_KEY_KP_EQUAL,
};

ek_key_t ek_linux_key_from_evdev(u32 code) {
  return code < EK_ARRAY_COUNT(ek_linux_keys) ? ek_linux_keys[code] : EK_KEY_UNKNOWN;
}

static u32 ek_linux_hex(c8 c) {
  return c >= '0' && c <= '9' ? (u32)(c - '0') : c >= 'a' && c <= 'f' ? (u32)(c - 'a' + 10) : c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10) : 16u;
}

// Dropped files, as both window systems get them: text/uri-list, a file:// URI a line, percent-encoded. Pushes an
// EK_EVENT_FILE_DROPPED per file at (x, y), window pixels; returns how many.
u32 ek_linux_push_uri_list(ek_platform_t *p, sp_str_t list, f32 x, f32 y) {
  u32 count = 0;
  ek_temp_t temp = ek_temp_begin(p->arena);
  c8 *path = ek_arena_push(p->arena, (u64)list.len + 1, 1);
  u32 line_start = 0;
  for (u32 i = 0; i <= list.len; i++) {
    if (i < list.len && list.data[i] != '\n' && list.data[i] != '\r') continue;
    sp_str_t line = { .data = list.data + line_start, .len = i - line_start };
    line_start = i + 1;
    if (!line.len || line.data[0] == '#' || !sp_str_starts_with(line, sp_str_lit("file://"))) continue;
    // file://host/path: skip to the path (localhost or empty host).
    u32 at = 7;
    while (at < line.len && line.data[at] != '/') at++;
    u32 n = 0;
    for (; at < line.len; at++) {
      c8 c = line.data[at];
      if (c == '%' && at + 2 < line.len && ek_linux_hex(line.data[at + 1]) < 16 && ek_linux_hex(line.data[at + 2]) < 16) {
        c = (c8)(ek_linux_hex(line.data[at + 1]) << 4 | ek_linux_hex(line.data[at + 2]));
        at += 2;
      }
      path[n++] = c;
    }
    u32 index = ek_event_push_string(&p->events, (sp_str_t){ .data = path, .len = n });
    if (index != UINT32_MAX) {
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_FILE_DROPPED, .drop = { .x = x, .y = y, .path = index } });
      count++;
    }
  }
  ek_temp_end(temp);
  return count;
}

ek_events_t ek_platform_events(ek_platform_t *p) {
  return ek_event_queue_events(&p->events);
}

// ---------------------------------------------------------------------------
u64 ek_platform_time_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}

bool ek_platform_frame_driven(void) {
  return false;
}
u64 ek_platform_frame_time_ns(ek_platform_t *p) {
  (void)p;
  return ek_platform_time_ns();
}

void ek_platform_sleep_ns(u64 ns) {
  struct timespec ts = { .tv_sec = (time_t)(ns / 1000000000ull), .tv_nsec = (long)(ns % 1000000000ull) };
  while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
}

sp_str_t ek_platform_env(ek_platform_t *p, const c8 *name) {
  (void)p;
  const c8 *value = getenv(name);
  return value ? sp_cstr_as_str(value) : (sp_str_t){0};
}

u32 ek_platform_arg_count(ek_platform_t *p) {
  return p->argc;
}

sp_str_t ek_platform_arg(ek_platform_t *p, u32 index) {
  return index < p->argc ? sp_cstr_as_str(p->argv[index]) : (sp_str_t){0};
}

// ---------------------------------------------------------------------------
u32 ek_platform_core_count(void) {
  long n = sysconf(_SC_NPROCESSORS_ONLN);
  return n > 0 ? (u32)n : 1;
}

// ---------------------------------------------------------------------------
// The machine: the clock and the system's state, from libc and /proc.

bool ek_platform_date_now(ek_date_t *out) {
  *out = (ek_date_t){0};
  struct timespec ts;
  struct tm tm;
  if (clock_gettime(CLOCK_REALTIME, &ts) != 0 || !localtime_r(&ts.tv_sec, &tm)) return false;
  *out = (ek_date_t){
    .year = tm.tm_year + 1900, .month = (u32)tm.tm_mon + 1u, .day = (u32)tm.tm_mday, .weekday = (u32)tm.tm_wday,
    .hour = (u32)tm.tm_hour, .minute = (u32)tm.tm_min, .second = (u32)EK_MIN(tm.tm_sec, 59),
    .millisecond = (u32)(ts.tv_nsec / 1000000), .utc_offset = (s32)(tm.tm_gmtoff / 60),
    .unix_ms = (s64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000,
  };
  return true;
}

static ek_err_t ek_linux_read_file(ek_arena_t *arena, const c8 *path, sp_mem_slice_t *out);

// The next number in text[*at..end), skipping what isn't a digit; *at moves past it.
static u64 ek_linux_next_u64(sp_mem_slice_t text, u64 *at, u64 end) {
  u64 i = *at, v = 0;
  while (i < end && (text.data[i] < '0' || text.data[i] > '9')) i++;
  while (i < end && text.data[i] >= '0' && text.data[i] <= '9') v = v * 10u + (u64)(text.data[i++] - '0');
  *at = i;
  return v;
}

// The number after "name:" at the start of a line (/proc/meminfo), or 0.
static u64 ek_linux_field(sp_mem_slice_t text, sp_str_t name) {
  for (u64 line = 0; line < text.len;) {
    u64 end = line;
    while (end < text.len && text.data[end] != '\n') end++;
    if (end - line > name.len && EK_MEM_EQ(text.data + line, name.data, name.len) &&
        text.data[line + name.len] == ':') {
      u64 at = line + name.len;
      return ek_linux_next_u64(text, &at, end);
    }
    line = end + 1u;
  }
  return 0;
}

static void ek_linux_copy_cstr(c8 *dst, u32 cap, const c8 *src) {
  u32 n = 0;
  while (src[n] && n + 1u < cap) {
    dst[n] = src[n];
    n++;
  }
  dst[n] = 0;
}

bool ek_platform_system(ek_platform_t *p, ek_arena_t *arena, ek_system_t *out) {
  (void)p;
  EK_MEM_ZERO(out, sizeof(*out));
  out->cores = ek_platform_core_count();
  ek_temp_t t = ek_temp_begin(arena);

  struct utsname un;
  if (uname(&un) == 0) {
    ek_linux_copy_cstr(out->host, sizeof(out->host), un.nodename);
    ek_linux_copy_cstr(out->os, sizeof(out->os), un.sysname);
    u32 n = (u32)sp_cstr_len(out->os);
    if (n + 1u < sizeof(out->os)) {
      out->os[n] = ' ';
      ek_linux_copy_cstr(out->os + n + 1u, (u32)sizeof(out->os) - n - 1u, un.release);
    }
  }
  struct timespec ts;
  if (clock_gettime(CLOCK_BOOTTIME, &ts) == 0) out->uptime = (f64)ts.tv_sec + (f64)ts.tv_nsec * 1e-9;
  if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) == 0) out->process_cpu = (f64)ts.tv_sec + (f64)ts.tv_nsec * 1e-9;

  sp_mem_slice_t text;
  if (ek_linux_read_file(arena, "/proc/meminfo", &text) == EK_OK) {
    out->memory_total = ek_linux_field(text, sp_str_lit("MemTotal")) * 1024u;
    out->memory_available = ek_linux_field(text, sp_str_lit("MemAvailable")) * 1024u;
    out->memory_cached = (ek_linux_field(text, sp_str_lit("Cached")) + ek_linux_field(text, sp_str_lit("Buffers")) +
                          ek_linux_field(text, sp_str_lit("SReclaimable"))) * 1024u;
    out->swap_total = ek_linux_field(text, sp_str_lit("SwapTotal")) * 1024u;
    u64 swap_free = ek_linux_field(text, sp_str_lit("SwapFree")) * 1024u;
    out->swap_used = out->swap_total - EK_MIN(swap_free, out->swap_total);
  }

  // cpu lines: user nice system idle iowait irq softirq steal (guest time is in user).
  if (ek_linux_read_file(arena, "/proc/stat", &text) == EK_OK) {
    f64 tick = 1.0 / (f64)EK_MAX(sysconf(_SC_CLK_TCK), 1L);
    for (u64 line = 0; line < text.len;) {
      u64 end = line;
      while (end < text.len && text.data[end] != '\n') end++;
      if (end - line > 4 && EK_MEM_EQ(text.data + line, "cpu", 3)) {
        u64 at = line + 3u;
        bool total = text.data[at] == ' ';
        u64 index = total ? 0 : ek_linux_next_u64(text, &at, end);
        u64 v[8];
        for (u32 i = 0; i < 8; i++) v[i] = ek_linux_next_u64(text, &at, end);
        ek_cpu_time_t c = { .busy = (f64)(v[0] + v[1] + v[2] + v[5] + v[6] + v[7]) * tick, .idle = (f64)(v[3] + v[4]) * tick };
        if (total) {
          out->cpu = c;
        } else if (index < EK_SYSTEM_CPUS) {
          out->cpus[index] = c;
          out->cpu_count = EK_MAX(out->cpu_count, (u32)index + 1u);
        }
      }
      line = end + 1u;
    }
  }

  if (ek_linux_read_file(arena, "/proc/self/statm", &text) == EK_OK) {
    u64 at = 0;
    ek_linux_next_u64(text, &at, text.len); // size
    out->process_memory = ek_linux_next_u64(text, &at, text.len) * (u64)EK_MAX(sysconf(_SC_PAGESIZE), 1L);
  }
  ek_temp_end(t);
  out->available = out->memory_total > 0;
  return out->available;
}

static void *ek_linux_thread_main(void *arg) {
  ek_thread_t *thread = arg;
  if (thread->name[0]) prctl(PR_SET_NAME, thread->name, 0, 0, 0);
  thread->fn(thread->arg);
  return NULL;
}

bool ek_platform_thread_start(ek_thread_t *thread, ek_thread_fn_t *fn, void *arg, const c8 *name) {
  *thread = (ek_thread_t){ .fn = fn, .arg = arg };
  sp_str_t n = sp_cstr_as_str(name ? name : "");
  u32 len = EK_MIN(n.len, (u32)sizeof(thread->name) - 1);
  if (len) sp_mem_copy(thread->name, n.data, len);

  pthread_t handle;
  int err = pthread_create(&handle, NULL, ek_linux_thread_main, thread);
  if (err != 0) {
    EK_LOG(EK_LOG_ERROR, "platform", "could not start thread {} (error {})", sp_fmt_cstr(thread->name), sp_fmt_int(err));
    return false;
  }
  thread->os = (u64)handle;
  return true;
}

void ek_platform_thread_yields(void) {
  setpriority(PRIO_PROCESS, 0, 10); // 0: the calling thread (Linux; POSIX says the process)
}

u64 ek_platform_thread_ran_ns(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return 0;
  return (u64)t.tv_sec * 1000000000ull + (u64)t.tv_nsec;
}

void ek_platform_thread_join(ek_thread_t *thread) {
  if (!thread->os) return;
  pthread_join((pthread_t)thread->os, NULL);
  thread->os = 0;
}

void ek_platform_wait(u32 *addr, u32 expected) {
  syscall(SYS_futex, addr, FUTEX_WAIT_PRIVATE, expected, NULL, NULL, 0);
}

void ek_platform_wait_for(u32 *addr, u32 expected, u64 timeout_ns) {
  struct timespec ts = { .tv_sec = (time_t)(timeout_ns / 1000000000ull), .tv_nsec = (long)(timeout_ns % 1000000000ull) };
  syscall(SYS_futex, addr, FUTEX_WAIT_PRIVATE, expected, &ts, NULL, 0);
}

void ek_platform_wake_all(u32 *addr) {
  syscall(SYS_futex, addr, FUTEX_WAKE_PRIVATE, INT32_MAX, NULL, NULL, 0);
}

// ---------------------------------------------------------------------------
void *ek_platform_vm_reserve(u64 size) {
  void *ptr = mmap(NULL, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  return ptr == MAP_FAILED ? NULL : ptr;
}

u64 ek_platform_vm_reserve_limit(void) {
  return UINT64_MAX; // 47 bits of address space: reservations are free
}

bool ek_platform_vm_commit(void *ptr, u64 size) {
  return mprotect(ptr, size, PROT_READ | PROT_WRITE) == 0;
}

void ek_platform_vm_decommit(void *ptr, u64 size) {
  // DONTNEED hands the pages back; they read as zero if committed again.
  madvise(ptr, size, MADV_DONTNEED);
  mprotect(ptr, size, PROT_NONE);
}

void ek_platform_vm_release(void *ptr, u64 size) {
  munmap(ptr, size);
}

// ---------------------------------------------------------------------------
void *ek_platform_library_open(const c8 *name) {
  return dlopen(name, RTLD_NOW | RTLD_LOCAL);
}

void *ek_platform_library_symbol(void *library, const c8 *name) {
  return dlsym(library, name);
}

void ek_platform_library_close(void *library) {
  dlclose(library);
}

// ---------------------------------------------------------------------------
void ek_platform_log_write(ek_log_level_t level, sp_str_t line) {
  (void)level;
  u64 done = 0;
  while (done < line.len) {
    ssize_t n = write(STDERR_FILENO, line.data + done, line.len - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return;
    done += (u64)n;
  }
}

// ---------------------------------------------------------------------------
// shortcut: blocking read on the calling thread; move to async requests on the
// IO timeline when assets stream.
// Files the kernel writes as they are read report a size that isn't theirs
// (/proc: 0, /sys: 4096): read those to their end, doubling a buffer (an
// outgrown one stays in the arena).
static ek_err_t ek_linux_read_to_end(ek_arena_t *arena, int fd, sp_mem_slice_t *out) {
  ek_temp_t undo = ek_temp_begin(arena);
  u64 cap = EK_KB(4), got = 0;
  u8 *data = ek_arena_push(arena, cap, 16);
  for (;;) {
    if (got == cap) {
      u8 *bigger = ek_arena_push(arena, cap * 2u, 16);
      EK_MEM_COPY(bigger, data, got);
      data = bigger;
      cap *= 2u;
    }
    ssize_t n = read(fd, data + got, cap - got);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) {
      ek_temp_end(undo);
      return EK_ERR_IO;
    }
    if (n == 0) break;
    got += (u64)n;
  }
  *out = (sp_mem_slice_t){ .data = data, .len = got };
  return EK_OK;
}

static ek_err_t ek_linux_read_file(ek_arena_t *arena, const c8 *path, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return errno == ENOENT ? EK_ERR_NOT_FOUND : EK_ERR_IO;

  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
    close(fd);
    return EK_ERR_IO;
  }

  u64 size = (u64)st.st_size;
  struct statfs fs;
  if (size == 0 || (fstatfs(fd, &fs) == 0 && (fs.f_type == 0x9fa0 /* procfs */ || fs.f_type == 0x62656572 /* sysfs */))) {
    ek_err_t err = ek_linux_read_to_end(arena, fd, out);
    close(fd);
    return err;
  }
  ek_temp_t undo = ek_temp_begin(arena);
  u8 *data = ek_arena_push(arena, size, 16);
  u64 got = 0;
  while (got < size) {
    ssize_t n = read(fd, data + got, size - got);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    got += (u64)n;
  }
  close(fd);

  if (got != size) {
    ek_temp_end(undo);
    return EK_ERR_IO;
  }
  *out = (sp_mem_slice_t){ .data = data, .len = size };
  return EK_OK;
}

// path as a null-terminated string in buf; false when it doesn't fit.
static bool ek_linux_path(sp_str_t path, c8 *buf, u64 size) {
  if (!path.len || path.len + 1 > size) return false;
  sp_mem_copy(buf, path.data, path.len);
  buf[path.len] = '\0';
  return true;
}

ek_err_t ek_platform_read_data(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  c8 full[EK_LINUX_PATH_MAX];
  if ((u64)p->exe_dir_len + 1 + path.len + 1 > sizeof(full)) return EK_ERR_NOT_FOUND;
  sp_mem_copy(full, p->exe_dir, p->exe_dir_len);
  full[p->exe_dir_len] = '/';
  sp_mem_copy(full + p->exe_dir_len + 1, path.data, path.len);
  full[p->exe_dir_len + 1 + path.len] = '\0';
  return ek_linux_read_file(arena, full, out);
}

ek_err_t ek_platform_file_read(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out) {
  (void)p;
  *out = (sp_mem_slice_t){0};
  c8 buf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, buf, sizeof(buf))) return EK_ERR_NOT_FOUND;
  return ek_linux_read_file(arena, buf, out);
}

ek_err_t ek_platform_file_create(ek_platform_t *p, ek_file_t *file, sp_str_t path) {
  (void)p;
  *file = (ek_file_t){0};
  c8 buf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, buf, sizeof(buf))) return EK_ERR_NOT_FOUND;
  int fd = open(buf, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) return errno == ENOENT ? EK_ERR_NOT_FOUND : EK_ERR_IO;
  file->os = (u64)fd + 1u;
  return EK_OK;
}

ek_err_t ek_platform_file_write(ek_file_t *file, sp_mem_slice_t data) {
  if (!file->os) return EK_ERR_IO;
  int fd = (int)(file->os - 1u);
  u64 done = 0;
  while (done < data.len) {
    ssize_t n = write(fd, data.data + done, data.len - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return EK_ERR_IO;
    done += (u64)n;
  }
  return EK_OK;
}

void ek_platform_file_close(ek_file_t *file) {
  if (!file->os) return;
  close((int)(file->os - 1u));
  file->os = 0;
}

// ---------------------------------------------------------------------------
// The file system (ek_fs_*, saves)

static ek_err_t ek_linux_errno(int e) {
  switch (e) {
    case ENOENT: case ENOTDIR: return EK_ERR_NOT_FOUND;
    case EACCES: case EPERM: case EROFS: case EBUSY: case ETXTBSY: return EK_ERR_DENIED;
    case ENAMETOOLONG: case EINVAL: return EK_ERR_INVALID_ARGUMENT;
    default: return EK_ERR_IO;
  }
}

static ek_file_info_t ek_linux_info(sp_str_t name, const struct stat *st, bool is_symlink) {
  bool dir = S_ISDIR(st->st_mode);
  bool hidden = name.len > 0 && name.data[0] == '.';
  return (ek_file_info_t){ .name = name, .is_dir = dir, .is_symlink = is_symlink, .is_hidden = hidden,
                           .mode = (u32)(st->st_mode & 07777u), .size = dir ? 0u : (u64)st->st_size,
                           .modified = (s64)st->st_mtim.tv_sec, .modified_ns = (u32)st->st_mtim.tv_nsec };
}

ek_err_t ek_platform_file_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out) {
  (void)p;
  (void)arena;
  *out = (ek_file_info_t){0};
  c8 buf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, buf, sizeof(buf))) return EK_ERR_INVALID_ARGUMENT;
  struct stat lst, st;
  if (lstat(buf, &lst) != 0) return ek_linux_errno(errno);
  bool symlink = S_ISLNK(lst.st_mode);
  const struct stat *use = &lst;
  if (symlink && stat(buf, &st) == 0) use = &st;
  *out = ek_linux_info(ek_path_name(path), use, symlink);
  return EK_OK;
}

ek_err_t ek_platform_data_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out) {
  (void)arena;
  *out = (ek_file_info_t){0};
  if (!p) return EK_ERR_INVALID_ARGUMENT;
  c8 full[EK_LINUX_PATH_MAX];
  if ((u64)p->exe_dir_len + 1 + path.len + 1 > sizeof(full)) return EK_ERR_NOT_FOUND;
  sp_mem_copy(full, p->exe_dir, p->exe_dir_len);
  full[p->exe_dir_len] = '/';
  sp_mem_copy(full + p->exe_dir_len + 1, path.data, path.len);
  full[p->exe_dir_len + 1 + path.len] = '\0';
  struct stat st;
  if (stat(full, &st) != 0) return ek_linux_errno(errno);
  *out = ek_linux_info(ek_path_name(path), &st, false);
  return EK_OK;
}

static ek_err_t ek_linux_write_all(int fd, sp_mem_slice_t data) {
  u64 done = 0;
  while (done < data.len) {
    ssize_t n = write(fd, data.data + done, data.len - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return n < 0 ? ek_linux_errno(errno) : EK_ERR_IO;
    done += (u64)n;
  }
  return EK_OK;
}

ek_err_t ek_platform_file_write_atomic(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t data) {
  (void)p;
  (void)arena;
  sp_str_t name = ek_path_name(path), parent = ek_path_parent(path);
  if (!name.len) return EK_ERR_INVALID_ARGUMENT;
  c8 dst[EK_LINUX_PATH_MAX], tmp[EK_LINUX_PATH_MAX], dir[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, dst, sizeof(dst))) return EK_ERR_INVALID_ARGUMENT;
  // .<name>.<pid>-<time>.tmp next to it: same file system, so rename is atomic.
  sp_io_mem_writer_t w;
  sp_io_mem_writer_from_buffer(&w, tmp, sizeof(tmp) - 1);
  sp_fmt_io(&w.base, "{}{}.{}.{}-{}.tmp", sp_fmt_str(parent), sp_fmt_cstr(parent.len ? "/" : ""), sp_fmt_str(name),
            sp_fmt_uint((u64)getpid()), sp_fmt_uint(ek_platform_time_ns()));
  if (w.pos >= sizeof(tmp) - 1) return EK_ERR_INVALID_ARGUMENT; // cut short: too long
  tmp[w.pos] = '\0';

  int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  if (fd < 0) return ek_linux_errno(errno);
  ek_err_t err = ek_linux_write_all(fd, data);
  if (err == EK_OK && fsync(fd) != 0) err = ek_linux_errno(errno);
  if (close(fd) != 0 && err == EK_OK) err = EK_ERR_IO;
  if (err == EK_OK && rename(tmp, dst) != 0) err = ek_linux_errno(errno);
  if (err != EK_OK) {
    unlink(tmp);
    return err;
  }
  // The rename itself reaches the disk with the directory.
  if (ek_linux_path(parent.len ? parent : sp_str_lit("."), dir, sizeof(dir))) {
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
      fsync(dfd);
      close(dfd);
    }
  }
  return EK_OK;
}

ek_err_t ek_platform_file_delete(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  (void)arena;
  c8 buf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, buf, sizeof(buf))) return EK_ERR_INVALID_ARGUMENT;
  struct stat st;
  if (lstat(buf, &st) != 0) return ek_linux_errno(errno);
  int r = S_ISDIR(st.st_mode) ? rmdir(buf) : unlink(buf);
  return r == 0 ? EK_OK : ek_linux_errno(errno);
}

ek_err_t ek_platform_file_rename(ek_platform_t *p, ek_arena_t *arena, sp_str_t from, sp_str_t to) {
  (void)p;
  (void)arena;
  c8 a[EK_LINUX_PATH_MAX], b[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(from, a, sizeof(a)) || !ek_linux_path(to, b, sizeof(b))) return EK_ERR_INVALID_ARGUMENT;
  return rename(a, b) == 0 ? EK_OK : ek_linux_errno(errno);
}

ek_err_t ek_platform_dir_create(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  (void)arena;
  c8 buf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, buf, sizeof(buf))) return EK_ERR_INVALID_ARGUMENT;
  // Each parent in turn, then the directory itself.
  for (u32 i = ek_path_root_len(path); i <= path.len; i++) {
    if (i < path.len && buf[i] != '/') continue;
    c8 keep = buf[i];
    buf[i] = '\0';
    if (i > 0 && mkdir(buf, 0755) != 0 && errno != EEXIST) {
      ek_err_t err = ek_linux_errno(errno);
      buf[i] = keep;
      return err;
    }
    buf[i] = keep;
  }
  struct stat st;
  if (stat(buf, &st) != 0) return ek_linux_errno(errno);
  return S_ISDIR(st.st_mode) ? EK_OK : EK_ERR_INVALID_ARGUMENT; // a file is in the way
}

typedef struct ek_linux_dir_chunk ek_linux_dir_chunk_t;
struct ek_linux_dir_chunk {
  ek_linux_dir_chunk_t *next;
  u32 count;
  ek_file_info_t items[256];
};

ek_err_t ek_platform_dir_list(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t **out, u32 *count) {
  (void)p;
  *out = NULL;
  *count = 0;
  c8 buf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, buf, sizeof(buf))) return EK_ERR_INVALID_ARGUMENT;
  DIR *dir = opendir(buf);
  if (!dir) return ek_linux_errno(errno);
  int dfd = dirfd(dir);
  // Single pass (safe on any thread, including the IO thread which is not a lane):
  // first 256 entries land on the stack; larger directories spill into a temporary arena.
  ek_linux_dir_chunk_t first_chunk = {0};
  ek_linux_dir_chunk_t *tail = &first_chunk;
  ek_arena_t *spill = NULL;
  u32 total = 0;
  for (struct dirent *d; (d = readdir(dir));) {
    if (d->d_name[0] == '.' && (!d->d_name[1] || (d->d_name[1] == '.' && !d->d_name[2]))) continue;
    struct stat lst, st;
    if (fstatat(dfd, d->d_name, &lst, AT_SYMLINK_NOFOLLOW) != 0) continue;
    bool symlink = S_ISLNK(lst.st_mode);
    const struct stat *use = &lst;
    if (symlink && fstatat(dfd, d->d_name, &st, 0) == 0) use = &st;
    sp_str_t name = sp_cstr_as_str(d->d_name);
    c8 *copy = ek_arena_push(arena, (u64)name.len + 1, 1);
    EK_MEM_COPY(copy, name.data, name.len);
    if (tail->count == EK_ARRAY_COUNT(tail->items)) {
      if (!spill) spill = ek_arena_create(EK_MB(16));
      if (!spill) break;
      ek_linux_dir_chunk_t *chunk = EK_PUSH(spill, ek_linux_dir_chunk_t);
      tail->next = chunk;
      tail = chunk;
    }
    tail->items[tail->count++] = ek_linux_info((sp_str_t){ .data = copy, .len = name.len }, use, symlink);
    total++;
  }
  closedir(dir);
  if (total) {
    ek_file_info_t *list = EK_PUSH_ARRAY_NO_ZERO(arena, ek_file_info_t, total);
    u32 at = 0;
    for (ek_linux_dir_chunk_t *c = &first_chunk; c; c = c->next) {
      EK_MEM_COPY(list + at, c->items, (u64)c->count * sizeof(ek_file_info_t));
      at += c->count;
    }
    *out = list;
    *count = total;
  }
  if (spill) ek_arena_destroy(spill);
  return EK_OK;
}

ek_err_t ek_platform_working_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t *out) {
  (void)p;
  *out = (sp_str_t){0};
  c8 buf[EK_LINUX_PATH_MAX];
  if (!getcwd(buf, sizeof(buf))) return ek_linux_errno(errno);
  sp_str_t cwd = sp_cstr_as_str(buf);
  c8 *copy = ek_arena_push(arena, (u64)cwd.len + 1, 1);
  sp_mem_copy(copy, cwd.data, cwd.len);
  *out = (sp_str_t){ .data = copy, .len = cwd.len };
  return EK_OK;
}

ek_err_t ek_platform_user_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t org, sp_str_t app, sp_str_t *out) {
  *out = (sp_str_t){0};
  // XDG says to ignore a relative XDG_DATA_HOME.
  const c8 *xdg = getenv("XDG_DATA_HOME");
  sp_str_t base = {0};
  if (xdg && xdg[0] == '/') {
    base = sp_cstr_as_str(xdg);
  } else {
    const c8 *home = getenv("HOME");
    if (!home || home[0] != '/') return EK_ERR_NOT_FOUND;
    base = ek_path_join(arena, sp_cstr_as_str(home), sp_str_lit(".local/share"));
  }
  sp_str_t dir = org.len ? ek_path_join(arena, base, org) : base;
  dir = ek_path_join(arena, dir, app);
  ek_err_t err = ek_platform_dir_create(p, arena, dir);
  if (err == EK_OK) *out = dir;
  return err;
}

// user-dirs.dirs has lines like XDG_MUSIC_DIR="$HOME/Music": a path in quotes, maybe starting with $HOME (xdg-user-dirs
// writes nothing else). Without the file or the line, the default name under the home.
ek_err_t ek_platform_known_dir(ek_platform_t *p, ek_arena_t *arena, ek_known_dir_t dir, sp_str_t *out) {
  *out = (sp_str_t){0};
  static const c8 *const keys[EK_DIR_COUNT] = { "", "XDG_DESKTOP_DIR", "XDG_DOCUMENTS_DIR", "XDG_DOWNLOAD_DIR",
                                                "XDG_MUSIC_DIR", "XDG_PICTURES_DIR", "XDG_VIDEOS_DIR" };
  static const c8 *const names[EK_DIR_COUNT] = { "", "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos" };
  if ((u32)dir >= EK_DIR_COUNT) return EK_ERR_INVALID_ARGUMENT;
  const c8 *home_c = getenv("HOME");
  if (!home_c || home_c[0] != '/') return EK_ERR_NOT_FOUND;
  sp_str_t home = sp_cstr_as_str(home_c);
  if (dir == EK_DIR_HOME) {
    *out = ek_path_join(arena, (sp_str_t){0}, home); // a copy
    return EK_OK;
  }
  ek_temp_t t = ek_scratch_begin(arena);
  const c8 *xdg = getenv("XDG_CONFIG_HOME");
  sp_str_t config = xdg && xdg[0] == '/' ? sp_cstr_as_str(xdg) : ek_path_join(t.arena, home, sp_str_lit(".config"));
  sp_mem_slice_t file = {0};
  sp_str_t found = {0};
  if (ek_platform_file_read(p, t.arena, ek_path_join(t.arena, config, sp_str_lit("user-dirs.dirs")), &file) == EK_OK) {
    sp_str_t text = { .data = (const c8 *)file.data, .len = (u32)EK_MIN(file.len, (u64)UINT32_MAX) };
    sp_str_t key = sp_cstr_as_str(keys[dir]);
    for (u32 at = 0; at < text.len && !found.len;) {
      u32 end = at;
      while (end < text.len && text.data[end] != '\n') end++;
      sp_str_t line = { .data = text.data + at, .len = end - at };
      at = end + 1;
      if (line.len < key.len + 3 || !EK_MEM_EQ(line.data, key.data, key.len) || line.data[key.len] != '=') continue;
      sp_str_t v = { .data = line.data + key.len + 1, .len = line.len - key.len - 1 };
      if (v.len < 2 || v.data[0] != '"' || v.data[v.len - 1] != '"') continue;
      v = (sp_str_t){ .data = v.data + 1, .len = v.len - 2 };
      if (v.len >= 5 && EK_MEM_EQ(v.data, "$HOME", 5)) {
        sp_str_t rest = { .data = v.data + 5, .len = v.len - 5 };
        while (rest.len && rest.data[0] == '/') rest = (sp_str_t){ .data = rest.data + 1, .len = rest.len - 1 };
        found = rest.len ? ek_path_join(arena, home, rest) : ek_path_join(arena, (sp_str_t){0}, home);
      } else if (v.data[0] == '/') {
        found = ek_path_join(arena, (sp_str_t){0}, v);
      }
    }
  }
  ek_temp_end(t);
  *out = found.len ? found : ek_path_join(arena, home, sp_cstr_as_str(names[dir]));
  return EK_OK;
}

static bool ek_linux_trash_uri_safe(u8 c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
         c == '/' || c == '-' || c == '_' || c == '.' || c == '~';
}

ek_err_t ek_platform_file_trash(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  if (!path.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_scratch_begin(arena);
  sp_str_t abs = path;
  if (!ek_path_is_absolute(path)) {
    sp_str_t cwd = {0};
    ek_err_t cerr = ek_platform_working_dir(p, t.arena, &cwd);
    if (cerr != EK_OK) { ek_temp_end(t); return cerr; }
    abs = ek_path_normalize(t.arena, ek_path_join(t.arena, cwd, path));
  } else {
    abs = ek_path_normalize(t.arena, path);
  }
  c8 src[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(abs, src, sizeof(src))) { ek_temp_end(t); return EK_ERR_INVALID_ARGUMENT; }
  struct stat st;
  if (lstat(src, &st) != 0) { ek_err_t err = ek_linux_errno(errno); ek_temp_end(t); return err; }

  const c8 *xdg = getenv("XDG_DATA_HOME");
  sp_str_t data_base = {0};
  if (xdg && xdg[0] == '/') {
    data_base = sp_cstr_as_str(xdg);
  } else {
    const c8 *home = getenv("HOME");
    if (!home || home[0] != '/') { ek_temp_end(t); return EK_ERR_NOT_FOUND; }
    data_base = ek_path_join(t.arena, sp_cstr_as_str(home), sp_str_lit(".local/share"));
  }
  sp_str_t trash_root = ek_path_join(t.arena, data_base, sp_str_lit("Trash"));
  sp_str_t files_dir = ek_path_join(t.arena, trash_root, sp_str_lit("files"));
  sp_str_t info_dir = ek_path_join(t.arena, trash_root, sp_str_lit("info"));
  ek_err_t err = ek_platform_dir_create(p, t.arena, files_dir);
  if (err == EK_OK) err = ek_platform_dir_create(p, t.arena, info_dir);
  if (err != EK_OK) { ek_temp_end(t); return err; }

  sp_str_t base = ek_path_name(abs);
  if (!base.len) { ek_temp_end(t); return EK_ERR_INVALID_ARGUMENT; }

  // Percent-encode abs for the XDG Trash .trashinfo file.
  c8 *enc = ek_arena_push(t.arena, (u64)abs.len * 3u + 1u, 1);
  u32 enc_len = 0;
  static const c8 hex[] = "0123456789ABCDEF";
  for (u32 i = 0; i < abs.len; i++) {
    u8 c = (u8)abs.data[i];
    if (ek_linux_trash_uri_safe(c)) {
      enc[enc_len++] = (c8)c;
    } else {
      enc[enc_len++] = '%';
      enc[enc_len++] = hex[c >> 4];
      enc[enc_len++] = hex[c & 0xFu];
    }
  }
  time_t now = time(NULL);
  struct tm tm_now;
  localtime_r(&now, &tm_now);
  c8 meta[EK_LINUX_PATH_MAX + 128];
  sp_io_mem_writer_t mw;
  sp_io_mem_writer_from_buffer(&mw, meta, sizeof(meta));
  sp_str_t enc_str = { .data = enc, .len = enc_len };
  sp_fmt_io(&mw.base, "[Trash Info]\nPath={}\nDeletionDate={:0>4}-{:0>2}-{:0>2}T{:0>2}:{:0>2}:{:0>2}\n",
            sp_fmt_str(enc_str),
            sp_fmt_int(tm_now.tm_year + 1900), sp_fmt_int(tm_now.tm_mon + 1), sp_fmt_int(tm_now.tm_mday),
            sp_fmt_int(tm_now.tm_hour), sp_fmt_int(tm_now.tm_min), sp_fmt_int(tm_now.tm_sec));

  // Atomically claim a unique .trashinfo slot, then move the target into files/.
  int ifd = -1;
  c8 info_path[EK_LINUX_PATH_MAX], dst_path[EK_LINUX_PATH_MAX];
  for (u32 n = 0; n < 10000u; n++) {
    c8 cand_name[512];
    sp_io_mem_writer_t cw;
    sp_io_mem_writer_from_buffer(&cw, cand_name, sizeof(cand_name));
    if (n == 0) sp_fmt_io(&cw.base, "{}", sp_fmt_str(base));
    else sp_fmt_io(&cw.base, "{}.{}", sp_fmt_str(base), sp_fmt_uint(n + 1u));
    sp_str_t cname = { .data = cand_name, .len = (u32)cw.pos };

    c8 info_name[528];
    sp_io_mem_writer_t iw;
    sp_io_mem_writer_from_buffer(&iw, info_name, sizeof(info_name));
    sp_fmt_io(&iw.base, "{}.trashinfo", sp_fmt_str(cname));
    sp_str_t ip = ek_path_join(t.arena, info_dir, (sp_str_t){ .data = info_name, .len = (u32)iw.pos });
    sp_str_t dp = ek_path_join(t.arena, files_dir, cname);
    if (!ek_linux_path(ip, info_path, sizeof(info_path)) || !ek_linux_path(dp, dst_path, sizeof(dst_path))) {
      ek_temp_end(t);
      return EK_ERR_INVALID_ARGUMENT;
    }
    ifd = open(info_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (ifd >= 0) break;
    if (errno != EEXIST) { ek_err_t e2 = ek_linux_errno(errno); ek_temp_end(t); return e2; }
  }
  if (ifd < 0) { ek_temp_end(t); return EK_ERR_IO; }
  err = ek_linux_write_all(ifd, (sp_mem_slice_t){ .data = (u8 *)meta, .len = mw.pos });
  close(ifd);
  if (err != EK_OK || rename(src, dst_path) != 0) {
    ek_err_t rerr = err != EK_OK ? err : ek_linux_errno(errno);
    unlink(info_path);
    ek_temp_end(t);
    return rerr;
  }
  ek_temp_end(t);
  return EK_OK;
}

static bool ek_linux_real_fstype(sp_str_t fs) {
  static const char *const keep[] = {
    "ext2", "ext3", "ext4", "btrfs", "xfs", "f2fs", "zfs", "vfat", "fat", "msdos", "exfat",
    "ntfs", "ntfs3", "fuseblk", "nfs", "nfs4", "cifs", "smb3", "fuse.sshfs", "fuse.rclone", "bcachefs",
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(keep); i++) {
    if (sp_str_equal(fs, sp_cstr_as_str(keep[i]))) return true;
  }
  return false;
}

static sp_str_t ek_linux_unescape_mount(ek_arena_t *arena, sp_str_t raw) {
  c8 *dst = ek_arena_push(arena, (u64)raw.len + 1u, 1);
  u32 n = 0;
  for (u32 i = 0; i < raw.len; i++) {
    if (raw.data[i] == '\\' && i + 3 < raw.len &&
        raw.data[i + 1] >= '0' && raw.data[i + 1] <= '7' &&
        raw.data[i + 2] >= '0' && raw.data[i + 2] <= '7' &&
        raw.data[i + 3] >= '0' && raw.data[i + 3] <= '7') {
      dst[n++] = (c8)(((raw.data[i + 1] - '0') << 6) | ((raw.data[i + 2] - '0') << 3) | (raw.data[i + 3] - '0'));
      i += 3;
    } else {
      dst[n++] = raw.data[i];
    }
  }
  dst[n] = '\0';
  return (sp_str_t){ .data = dst, .len = n };
}

ek_err_t ek_platform_volumes(ek_platform_t *p, ek_arena_t *arena, ek_volume_info_t **out, u32 *count) {
  *out = NULL;
  *count = 0;
  ek_temp_t t = ek_scratch_begin(arena);
  sp_mem_slice_t mounts = {0};
  if (ek_platform_file_read(p, t.arena, sp_str_lit("/proc/mounts"), &mounts) != EK_OK) {
    ek_temp_end(t);
    return EK_ERR_IO;
  }
  ek_volume_info_t tmp[64];
  u32 n = 0;
  const c8 *s = (const c8 *)mounts.data;
  u64 pos = 0;
  while (pos < mounts.len && n < EK_ARRAY_COUNT(tmp)) {
    u64 end = pos;
    while (end < mounts.len && s[end] != '\n') end++;
    // Fields: device mountpoint fstype options ...
    u64 f0 = pos;
    while (f0 < end && s[f0] != ' ') f0++;
    u64 m0 = f0 < end ? f0 + 1 : end;
    u64 m1 = m0;
    while (m1 < end && s[m1] != ' ') m1++;
    u64 t0 = m1 < end ? m1 + 1 : end;
    u64 t1 = t0;
    while (t1 < end && s[t1] != ' ') t1++;
    pos = end + 1;
    if (m1 <= m0 || t1 <= t0) continue;
    sp_str_t fstype = { .data = s + t0, .len = (u32)(t1 - t0) };
    if (!ek_linux_real_fstype(fstype)) continue;
    sp_str_t mpath = ek_linux_unescape_mount(t.arena, (sp_str_t){ .data = s + m0, .len = (u32)(m1 - m0) });
    if (!mpath.len) continue;
    // Skip internal container/snap/boot/var-subvolume mounts.
    if (sp_str_starts_with(mpath, sp_str_lit("/snap/")) ||
        sp_str_starts_with(mpath, sp_str_lit("/var/")) ||
        sp_str_starts_with(mpath, sp_str_lit("/boot")) ||
        sp_str_starts_with(mpath, sp_str_lit("/.snapshots"))) continue;
    bool dup = false;
    for (u32 i = 0; i < n; i++) {
      if (sp_str_equal(tmp[i].path, mpath)) { dup = true; break; }
    }
    if (dup) continue;
    c8 mbuf[EK_LINUX_PATH_MAX];
    if (!ek_linux_path(mpath, mbuf, sizeof(mbuf))) continue;
    struct statfs vfs;
    u64 total = 0, avail = 0;
    if (statfs(mbuf, &vfs) == 0) {
      u64 bsize = (u64)(vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize);
      total = (u64)vfs.f_blocks * bsize;
      avail = (u64)vfs.f_bavail * bsize;
    }
    if (total == 0) continue;
    sp_str_t pcopy = ek_path_join(arena, (sp_str_t){0}, mpath);
    sp_str_t label = sp_str_equal(pcopy, sp_str_lit("/")) ? sp_str_lit("Root") : ek_path_name(pcopy);
    if (!label.len) label = pcopy;
    tmp[n++] = (ek_volume_info_t){ .path = pcopy, .label = label, .total = total, .free = avail };
  }
  ek_temp_end(t);
  if (n) {
    ek_volume_info_t *list = EK_PUSH_ARRAY(arena, ek_volume_info_t, n);
    EK_MEM_COPY(list, tmp, (u64)n * sizeof(ek_volume_info_t));
    *out = list;
    *count = n;
  }
  return EK_OK;
}

// ---------------------------------------------------------------------------
// IO requests: on the IO thread (ek_platform_io.c).
#if !defined(EK_BASE_ONLY)

ek_audio_device_t *ek_platform_audio_device(ek_platform_t *p, bool input) {
  return input ? &p->audio_in : &p->audio;
}

static ek_io_t *ek_platform_io_state(ek_platform_t *p) {
  return &p->io; // io.p is set once, at creation: the IO thread reads it
}

u32 ek_platform_io_submit(ek_platform_t *p, ek_io_op_t op, sp_str_t name, sp_mem_slice_t data) {
  ek_io_t *io = ek_platform_io_state(p);
  u32 slot = ek_io_take(io, op, name, data);
  if (slot < EK_IO_SLOTS) ek_io_thread_queue(io, slot);
  return slot;
}
#endif

// ---------------------------------------------------------------------------
#if defined(__SANITIZE_ADDRESS__)
// ASan reads this at startup. Engine memory is arenas over mmap, which leak
// detection can't see, so its reports would only be libraries' process-lifetime
// caches (libX11's locale database, GPU drivers). Every other ASan check stays on.
const char *__asan_default_options(void);
const char *__asan_default_options(void) {
  return "detect_leaks=0";
}
#endif

#if defined(__SANITIZE_THREAD__)
// TSan reads this at startup. Mesa's drivers synchronise their own threads in
// ways TSan misreads (the Intel driver destroys a pthread barrier other
// threads just left), so races reported inside them are not ours. The NVIDIA
// driver crashes under TSan outright, and RenderDoc's layer trips it too: run
// TSan builds with EK_GPU=integrated VK_LOADER_LAYERS_DISABLE='*renderdoc*'.
const char *__tsan_default_suppressions(void);
const char *__tsan_default_suppressions(void) {
  return "race:libvulkan_intel.so\n"
         "race:libvulkan_radeon.so\n";
}
#endif

#if !defined(EK_BASE_ONLY)

// ---------------------------------------------------------------------------
// Window dispatch

#if defined(EK_WSI_X11)
extern const ek_linux_wsi_t ek_linux_x11; // ek_platform_x11.c
#endif
#if defined(EK_WSI_WAYLAND)
extern const ek_linux_wsi_t ek_linux_wayland; // ek_platform_wayland.c
#endif

static const ek_linux_wsi_t *const ek_linux_wsis[] = {
#if defined(EK_WSI_WAYLAND)
  &ek_linux_wayland, // first: it opens only where WAYLAND_DISPLAY is set
#endif
#if defined(EK_WSI_X11)
  &ek_linux_x11,     // X servers, and XWayland where Wayland can't be used
#endif
};

bool ek_platform_window_open(ek_platform_t *p, const ek_window_desc_t *desc) {
  EK_ASSERT(!p->wsi);
  sp_str_t forced = ek_platform_env(p, "EK_WINDOWING");
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_linux_wsis); i++) {
    const ek_linux_wsi_t *wsi = ek_linux_wsis[i];
    if (forced.len && !sp_str_equal_cstr(forced, wsi->name)) continue;
    if (desc->native_kinds && !(desc->native_kinds & (1u << wsi->kind))) {
      EK_LOG(EK_LOG_INFO, "platform", "window system {} skipped: the GPU can't draw to its windows here",
             sp_fmt_cstr(wsi->name));
      continue;
    }
    p->wsi = wsi;
    p->window = (ek_window_state_t){ .scale = 1.0f };
    if (wsi->open(p, desc)) {
      EK_LOG(EK_LOG_INFO, "platform", "window system: {} ({})", sp_fmt_cstr(wsi->name), sp_fmt_cstr(wsi->describe(p)));
      ek_window_warn_unsupported(wsi->name, desc, wsi->caps);
      return true;
    }
    wsi->close(p); // frees whatever the failed open made
    p->wsi = NULL;
  }
  if (forced.len) {
    EK_LOG(EK_LOG_ERROR, "platform", "EK_WINDOWING={}: no such window system in this build, or it failed to open",
           sp_fmt_str(forced));
  } else {
    EK_LOG(EK_LOG_ERROR, "platform", "no window system could open a window");
  }
  return false;
}

void ek_platform_window_close(ek_platform_t *p) {
  if (!p->wsi) return;
  p->wsi->close(p);
  p->wsi = NULL;
  p->window = (ek_window_state_t){0};
}

ek_window_state_t ek_platform_window_state(ek_platform_t *p) {
  return p->window;
}

u32 ek_platform_window_caps(ek_platform_t *p) {
  return p->wsi ? p->wsi->caps : 0;
}

ek_native_window_t ek_platform_native_window(ek_platform_t *p) {
  return p->wsi ? p->wsi->native_window(p) : (ek_native_window_t){0};
}

void ek_platform_window_set_title(ek_platform_t *p, sp_str_t title) {
  if (p->wsi) p->wsi->set_title(p, title);
}

void ek_platform_window_set_size(ek_platform_t *p, u32 width, u32 height) {
  if (p->wsi) p->wsi->set_size(p, EK_MAX(width, 1u), EK_MAX(height, 1u));
}

void ek_platform_window_set_size_limits(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height) {
  if (p->wsi) p->wsi->set_size_limits(p, min_width, min_height, max_width, max_height);
}

void ek_platform_window_set_mode(ek_platform_t *p, ek_window_mode_t mode) {
  if (p->wsi) p->wsi->set_mode(p, mode);
}

void ek_platform_window_maximize(ek_platform_t *p) {
  if (p->wsi) p->wsi->maximize(p);
}

void ek_platform_window_minimize(ek_platform_t *p) {
  if (p->wsi) p->wsi->minimize(p);
}

void ek_platform_window_restore(ek_platform_t *p) {
  if (p->wsi) p->wsi->restore(p);
}

void ek_platform_cursor_set(ek_platform_t *p, ek_cursor_t cursor) {
  EK_ASSERT((u32)cursor < EK_CURSOR_COUNT);
  if (p->wsi) p->wsi->set_cursor(p, cursor);
}

void ek_platform_cursor_show(ek_platform_t *p, bool visible) {
  if (p->wsi) p->wsi->show_cursor(p, visible);
}

void ek_platform_mouse_set_relative(ek_platform_t *p, bool relative) {
  if (p->wsi) p->wsi->set_relative_mouse(p, relative);
}

void ek_platform_clipboard_set(ek_platform_t *p, sp_str_t text) {
  if (!p->wsi) return;
  if (text.len > EK_LINUX_CLIPBOARD_MAX) {
    EK_LOG(EK_LOG_ERROR, "platform", "clipboard text too large ({} bytes)", sp_fmt_uint(text.len));
    return;
  }
  ek_arena_clear(p->clipboard);
  c8 *copy = ek_arena_push(p->clipboard, text.len, 1);
  if (text.len) sp_mem_copy(copy, text.data, text.len);
  p->clipboard_text = (sp_str_t){ .data = copy, .len = text.len };
  p->wsi->clipboard_own(p);
}

sp_str_t ek_platform_clipboard_get(ek_platform_t *p, ek_arena_t *arena) {
  return p->wsi ? p->wsi->clipboard_get(p, arena) : (sp_str_t){0};
}

static void ek_linux_pads_poll(ek_platform_t *p);  // ek_platform_linux_pads.c
static void ek_linux_pads_close(ek_platform_t *p);

// ---------------------------------------------------------------------------
// Window extras, monitors, waiting, layouts, text input, URLs, drops.

bool ek_platform_window_position(ek_platform_t *p, s32 *x, s32 *y) {
  *x = *y = 0;
  return p->wsi && p->wsi->position(p, x, y);
}

void ek_platform_window_set_position(ek_platform_t *p, s32 x, s32 y) {
  if (p->wsi) p->wsi->set_position(p, x, y);
}

void ek_platform_window_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height) {
  if (p->wsi) p->wsi->set_icon(p, rgba && width && height ? rgba : NULL, width, height);
}

void ek_platform_window_set_opacity(ek_platform_t *p, f32 opacity) {
  if (p->wsi) p->wsi->set_opacity(p, EK_CLAMP(opacity, 0.0f, 1.0f));
}

bool ek_platform_window_drag(ek_platform_t *p) {
  return p->wsi && p->wsi->drag(p);
}

void ek_platform_window_set_input_region(ek_platform_t *p, const ek_window_rect_t *rects, u32 count) {
  if (p->wsi) p->wsi->set_input_region(p, rects, EK_MIN(count, EK_INPUT_REGION_MAX));
}

void ek_platform_window_focus(ek_platform_t *p) {
  if (p->wsi) p->wsi->focus(p);
}

u32 ek_platform_monitors(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]) {
  return p->wsi ? p->wsi->monitors(p, out) : 0u;
}

u32 ek_platform_window_monitor(ek_platform_t *p) {
  return p->wsi ? p->wsi->window_monitor(p) : 0u;
}

bool ek_platform_wait_events(ek_platform_t *p, u64 timeout_ns) {
  if (p->wsi) return p->wsi->wait(p, timeout_ns);
  ek_platform_sleep_ns(timeout_ns);
  return false;
}

sp_str_t ek_platform_key_label(ek_platform_t *p, ek_key_t key, ek_arena_t *arena) {
  if ((u32)key >= EK_KEY_COUNT) return sp_str_lit("");
  u32 c = p->wsi ? p->wsi->key_codepoint(p, key) : 0u;
  return ek_platform_key_label_from(key, c, arena);
}

void ek_platform_text_input_start(ek_platform_t *p, s32 x, s32 y, u32 width, u32 height) {
  if (p->wsi) p->wsi->text_input(p, true, x, y, width, height);
}

void ek_platform_text_input_stop(ek_platform_t *p) {
  if (p->wsi) p->wsi->text_input(p, false, 0, 0, 0, 0);
}

// xdg-open, spawned without a shell; its process is reaped on later polls.
bool ek_platform_offer_file(ek_platform_t *p, sp_str_t name, sp_mem_slice_t data) {
  (void)p, (void)name, (void)data;
  return false;
}

bool ek_platform_open_url(ek_platform_t *p, sp_str_t url) {
  if (!ek_platform_url_allowed(url)) {
    EK_LOG(EK_LOG_WARN, "platform", "open_url: refused (only http, https and mailto, percent-encoded): {}",
           sp_fmt_str(url));
    return false;
  }
  u32 slot = 0;
  while (slot < EK_ARRAY_COUNT(p->url_children) && p->url_children[slot]) slot++;
  if (slot == EK_ARRAY_COUNT(p->url_children)) return false; // eight still opening: someone is clicking a lot
  ek_temp_t temp = ek_temp_begin(p->arena);
  c8 *arg = ek_arena_cstr(p->arena, url);
  char *argv[] = { (char *)"xdg-open", arg, NULL };
  extern char **environ;
  pid_t pid = 0;
  int err = posix_spawnp(&pid, "xdg-open", NULL, NULL, argv, environ);
  ek_temp_end(temp);
  if (err) {
    EK_LOG(EK_LOG_WARN, "platform", "open_url: can't run xdg-open ({})", sp_fmt_cstr(strerror(err)));
    return false;
  }
  p->url_children[slot] = pid;
  return true;
}

// Detached double-fork helper: grandchild gets its own session with /dev/null stdio so
// launched desktop apps (mpv, obsidian, helix via gio, terminals) never block, inherit
// our TTY, leak zombies, or exhaust a fixed child-tracking slot array.
static bool ek_linux_spawn_detached(const c8 *dir, const c8 *const *try_argv0, const c8 *arg1, const c8 *arg2) {
  pid_t first = fork();
  if (first < 0) return false;
  if (first == 0) {
    setsid();
    pid_t second = fork();
    if (second != 0) _exit(second < 0 ? 127 : 0);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, STDIN_FILENO);
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      if (devnull > 2) close(devnull);
    }
    if (dir && dir[0] && chdir(dir) != 0) _exit(127);
    for (u32 i = 0; try_argv0[i]; i++) {
      char *argv[4] = { (char *)try_argv0[i], (char *)arg1, (char *)arg2, NULL };
      execvp(try_argv0[i], argv);
    }
    _exit(127);
  }
  int status = 0;
  while (waitpid(first, &status, 0) < 0 && errno == EINTR) {}
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool ek_platform_open_path(ek_platform_t *p, sp_str_t path) {
  if (!p || !path.len) return false;
  c8 pbuf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(path, pbuf, sizeof(pbuf))) return false;
  // Prefer `gio open` (same desktop launcher as Nautilus/Nemo: handles Terminal=true apps like
  // Helix/nvim, mpv, obsidian, and %U/%F properly on Wayland/Hyprland), falling back to xdg-open.
  pid_t first = fork();
  if (first < 0) return false;
  if (first == 0) {
    setsid();
    pid_t second = fork();
    if (second != 0) _exit(second < 0 ? 127 : 0);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, STDIN_FILENO);
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      if (devnull > 2) close(devnull);
    }
    char *gio_argv[] = { (char *)"gio", (char *)"open", pbuf, NULL };
    execvp("gio", gio_argv);
    char *xdg_argv[] = { (char *)"xdg-open", pbuf, NULL };
    execvp("xdg-open", xdg_argv);
    _exit(127);
  }
  int status = 0;
  while (waitpid(first, &status, 0) < 0 && errno == EINTR) {}
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool ek_platform_open_terminal(ek_platform_t *p, sp_str_t dir) {
  if (!p || !dir.len) return false;
  c8 dbuf[EK_LINUX_PATH_MAX];
  if (!ek_linux_path(dir, dbuf, sizeof(dbuf))) return false;
  const c8 *env_term = getenv("TERMINAL");
  const c8 *cands[10];
  u32 n = 0;
  if (env_term && env_term[0]) cands[n++] = env_term;
  cands[n++] = "xdg-terminal-exec";
  cands[n++] = "ghostty";
  cands[n++] = "alacritty";
  cands[n++] = "kitty";
  cands[n++] = "foot";
  cands[n++] = "wezterm";
  cands[n++] = "gnome-terminal";
  cands[n++] = "xterm";
  cands[n] = NULL;
  return ek_linux_spawn_detached(dbuf, cands, NULL, NULL);
}

static void ek_linux_reap_url_children(ek_platform_t *p) {
  for (u32 i = 0; i < EK_ARRAY_COUNT(p->url_children); i++) {
    if (p->url_children[i] && waitpid(p->url_children[i], NULL, WNOHANG) != 0) p->url_children[i] = 0;
  }
}

ek_err_t ek_platform_drop_read(ek_platform_t *p, sp_str_t path, ek_arena_t *arena, sp_mem_slice_t *out) {
  return ek_platform_file_read(p, arena, path, out);
}
u64 ek_platform_drop_size(ek_platform_t *p, sp_str_t path) {
  ek_file_info_t info;
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_info(p, temp.arena, path, &info);
  ek_temp_end(temp);
  return err == EK_OK ? info.size : 0u;
}

void ek_platform_poll_events(ek_platform_t *p) {
  ek_event_queue_clear(&p->events);
  ek_linux_reap_url_children(p);
  if (p->wsi) p->wsi->poll(p);
  ek_linux_pads_poll(p);
  if (p->events.dropped) {
    EK_LOG(EK_LOG_WARN, "platform", "event queue full: dropped {} events", sp_fmt_uint(p->events.dropped));
  }
}

// ---------------------------------------------------------------------------

static ek_platform_t *ek_linux_create(void) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_arena_t *clipboard = ek_arena_create(EK_LINUX_CLIPBOARD_MAX + EK_MB(1));
  if (!arena || !clipboard) {
    if (arena) ek_arena_destroy(arena);
    if (clipboard) ek_arena_destroy(clipboard);
    return NULL;
  }

  ek_platform_t *p = EK_PUSH(arena, ek_platform_t);
  p->arena = arena;
  p->clipboard = clipboard;
  p->io.p = p;

  // Packaged data sits next to the executable.
  ssize_t n = readlink("/proc/self/exe", p->exe_dir, sizeof(p->exe_dir) - 1);
  u32 len = n > 0 && (u64)n < sizeof(p->exe_dir) - 1 ? (u32)n : 0;
  while (len > 0 && p->exe_dir[len - 1] != '/') len--;
  if (len > 1) len--; // drop the trailing slash, keep "/" for a root-level binary
  if (len == 0) {
    EK_LOG(EK_LOG_WARN, "platform", "could not find the executable's directory; reading data from the working directory");
    p->exe_dir[0] = '.';
    len = 1;
  }
  p->exe_dir_len = len;
  // Saves go under the executable's name unless the game names itself.
  c8 exe[EK_LINUX_PATH_MAX];
  ssize_t m = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (m > 0) {
    sp_str_t name = ek_path_name((sp_str_t){ .data = exe, .len = (u32)m });
    ek_io_set_name(p->io.default_app, sizeof(p->io.default_app), &p->io.default_app_len, name);
  }
  return p;
}

int main(int argc, char **argv) {
  ek_platform_t *p = ek_linux_create();
  if (!p) return 1;
  if (argc > 1) {
    p->argc = (u32)(argc - 1);
    p->argv = argv + 1;
  }

  int status = 1;
  ek_t *e = ek_engine_init(p);
  if (e) {
    while (ek_engine_frame(e)) {}
    status = ek_engine_shutdown(e);
  }

  ek_linux_pads_close(p);
  ek_platform_window_close(p);
  ek_arena_destroy(p->clipboard);
  ek_arena_destroy(p->arena);
  return status;
}

#endif
