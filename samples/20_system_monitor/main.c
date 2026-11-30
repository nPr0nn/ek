// Sample 20: a system monitor ("pulse") built with the UI: a menu bar, a
// toolbar with the search field, summary cards with sparklines, and docked
// windows (drag their tabs to rearrange; the arrangement is saved): processes
// (views as tabs, a tree, sorting), cpu (usage, per-core history, pressure),
// memory (usage, top consumers), network, disks, and the system and engine.
// Plots zoom with the wheel (10 s to 2 min), read out under the mouse, and
// reset on a double click.
//
// The machine's numbers come from two places (docs/plans/system-monitor.md):
//   - ek.h, on every desktop: the clock (ek_date_now), host, OS, uptime,
//     memory, swap and cpu times (ek_system), the engine's stats (ek_stats);
//   - this file, on Linux only: /proc and /sys read as text with ek_fs_read
//     (processes, load, pressure, network, disks, mounts, cpu frequency).
//     Elsewhere those panels say so.
// It is read-only: no kill, no renice.
//
//   /  search (Esc clears)    up/down, page up/down, home/end  select
//   t  tree    p  pause    q  quit    click a column to sort
#include "ek.h"

#define HISTORY 600u      // samples kept for the plots: 2 minutes at 5 Hz
#define CORE_HISTORY 64u  // cores with a history of their own (the Cores tab)
#define PROCS 4096u
#define PID_SLOTS 8192u // pid -> process index, open addressing
#define USERS 256u
#define MOUNTS 12u
#define DISKS 16u
#define USER_HZ 100.0 // /proc's clock ticks: fixed at 100 by the kernel's ABI on every architecture

typedef struct {
  u32 pid, ppid, uid, threads;
  s32 pri, ni;
  c8 state;
  u64 virt, res, shr;  // bytes
  u64 ticks;           // user + system, in USER_HZ ticks
  u64 start;           // start time in ticks since boot: tells a reused pid apart
  f32 cpu, mem;        // percent (cpu: of one core, like top)
  c8 name[20];         // comm (15 bytes at most)
  c8 cmd[192];         // the command line, read once per process
  u32 depth;           // tree view
} proc_t;

typedef struct {
  u32 uid;
  c8 name[16];
} user_t;

typedef struct {
  c8 path[48];
  c8 type[12];
  c8 device[48];
} mount_t;

// A plot of up to three series from history rings, drawn by its box's draw
// callback at ek_draw_end (any lane): the struct lives in the state, so it
// is still there then. The wheel zooms its span; hovering reads it out.
typedef enum { UNIT_PERCENT, UNIT_RATE, UNIT_PLAIN, UNIT_MS } unit_t;

typedef struct {
  const f32 *values[3];
  ek_color_t colors[3];
  const char *names[3];
  u32 series;
  unit_t unit;
  f32 fixed_max;     // the top of the plot; 0: from the values in view
  bool step;         // a staircase (rates) instead of a line
  const u32 *ring_head, *ring_count; // a ring of its own (frame times); NULL: the samples'
  f32 ring_hz;       // its values a second, for the readout
  u32 span;          // samples in view
  bool zoomed;       // the wheel set span; else it follows the history, up to a minute
  // Set while building, read by the draw:
  u32 head;          // the ring's next write: the newest value is at head - 1
  u32 valid;         // the newest values that were sampled (the rest of the span is empty)
  f32 max;
  bool hovered;
  f32 hover_x;       // pixels from the plot's left
  ek_color_t grid, cross;
} plot_t;

enum { VIEW_ALL, VIEW_MINE, VIEW_RUNNING, VIEW_KERNEL, VIEWS };
enum { W_PROCESSES, W_CPU, W_MEMORY, W_NETWORK, W_DISKS, W_SYSTEM, WINDOWS };
enum { CARD_CPU, CARD_MEM, CARD_NET, CARD_DISK, CARD_LOAD, CARDS };

typedef struct {
  ek_ui_t *ui;
  ek_ui_theme_t theme;
  bool linux;           // /proc reads (the sample's own panels)
  bool paused;
  f32 hz;               // samples a second
  u32 rate_choice;
  f32 until_sample;     // seconds to the next sample
  f32 sample_ms;        // what the last sample cost
  f64 active_until;     // game time: run at full rate until then (input keeps it going)
  bool idle;            // waiting for input between frames
  // Frame times (ms) of frames that didn't wait for input: what a drop looks like
  f32 frame_ms[HISTORY];
  u32 frame_head, frame_count;
  plot_t p_frame;
  s64 last_ms;          // the last sample's wall clock
  // ek_system: the last two snapshots give usage
  ek_system_t sys, sys_prev;
  bool have_sys;
  f32 cpu_total, cpu_core[EK_SYSTEM_CPUS];
  f32 engine_cpu;       // percent of one core
  f32 ghz;
  // Load, pressure
  f32 load[3];
  f32 psi_cpu, psi_mem, psi_io;
  // Network and disks: bytes so far, and rates
  c8 net_name[24];
  u64 net_rx, net_tx, net_total;
  f32 rx_rate, tx_rate;
  c8 disks[DISKS][24];
  u32 disk_count;
  u64 disk_read, disk_write;
  f32 read_rate, write_rate;
  bool have_rates;
  // History rings for the plots, all written at history_head
  f32 cpu_history[HISTORY], mem_history[HISTORY], load_history[HISTORY];
  f32 rx_history[HISTORY], tx_history[HISTORY], net_history[HISTORY];
  f32 read_history[HISTORY], write_history[HISTORY], disk_history[HISTORY];
  f32 psi_cpu_history[HISTORY], psi_mem_history[HISTORY], psi_io_history[HISTORY];
  f32 core_history[CORE_HISTORY][HISTORY];
  u32 history_head;
  u32 samples;              // taken so far (the rings' valid part, up to HISTORY)
  plot_t p_cpu, p_mem, p_net, p_disk, p_psi;
  plot_t p_card[CARDS];
  plot_t p_core[CORE_HISTORY];
  // Storage
  mount_t mounts[MOUNTS];
  u32 mount_count;
  // Processes: two arrays, this sample's and the last (for cpu use and cached command lines)
  proc_t procs[2][PROCS];
  u32 proc_count[2];
  u32 cur;
  u32 pid_slot[PID_SLOTS];  // index + 1 into procs[cur]
  u32 order[PROCS];         // the rows shown: indices into procs[cur]
  u32 row_count;
  u32 running;
  user_t users[USERS];
  u32 user_count;
  u32 uid_self;
  u64 page_size;            // the kernel's (statm counts pages): 4 KB, 16 KB on Apple silicon
  u32 view;                 // VIEW_*: the Processes window's tab
  u32 selected_pid;
  bool scroll_to_selected;
  bool tree;
  c8 filter[64];
  bool focus_filter;
  bool editing;             // the search field had the keyboard last frame
  ek_ui_sort_t sort;
  // Windows
  bool show[WINDOWS];
  ek_request_t layout_load;
} mon_t;

// ---------------------------------------------------------------------------
// Text helpers

static void copy_text(c8 *dst, u32 cap, sp_str_t src) {
  u32 n = EK_MIN(src.len, cap - 1u);
  EK_MEM_COPY(dst, src.data, n);
  dst[n] = 0;
}

static sp_str_t fmt(c8 *buf, u32 cap, const char *f, ...) {
  va_list args;
  va_start(args, f);
  sp_str_r s = sp_fmt_buf_v(buf, cap, sp_cstr_as_str(f), args);
  va_end(args);
  return s.err ? (sp_str_t){0} : s.value;
}

// "459M", "1.8G", "0.0K": one decimal under 10, like top.
static sp_str_t fmt_bytes(c8 *buf, u32 cap, f64 v) {
  const char units[] = "BKMGTP";
  u32 u = 0;
  while (v >= 1000.0 && u < 5) v /= 1024.0, u++;
  if (u == 0) v /= 1024.0, u = 1; // top counts in K at least
  c8 unit[2] = { units[u], 0 };
  return v < 10.0 ? fmt(buf, cap, "{:.1}{}", sp_fmt_float(v), sp_fmt_cstr(unit))
                  : fmt(buf, cap, "{}{}", sp_fmt_uint((u64)(v + 0.5)), sp_fmt_cstr(unit));
}

// "121 KB/s", "0.0 B/s"
static sp_str_t fmt_rate(c8 *buf, u32 cap, f64 v) {
  const char *units[] = { "B/s", "KB/s", "MB/s", "GB/s" };
  u32 u = 0;
  while (v >= 1000.0 && u < 3) v /= 1024.0, u++;
  return v < 10.0 ? fmt(buf, cap, "{:.1} {}", sp_fmt_float(v), sp_fmt_cstr(units[u]))
                  : fmt(buf, cap, "{} {}", sp_fmt_uint((u64)(v + 0.5)), sp_fmt_cstr(units[u]));
}

// "3h 37m", "2d 4h", "12m"
static sp_str_t fmt_uptime(c8 *buf, u32 cap, f64 seconds) {
  u64 m = (u64)(seconds / 60.0), h = m / 60, d = h / 24;
  if (d) return fmt(buf, cap, "{}d {}h", sp_fmt_uint(d), sp_fmt_uint(h % 24));
  if (h) return fmt(buf, cap, "{}h {}m", sp_fmt_uint(h), sp_fmt_uint(m % 60));
  return fmt(buf, cap, "{}m", sp_fmt_uint(m));
}

// time+ from ticks: "0:42", "17:47", "2h05"
static sp_str_t fmt_cpu_time(c8 *buf, u32 cap, u64 ticks) {
  u64 s = (u64)((f64)ticks / USER_HZ), m = s / 60;
  if (m >= 600) return fmt(buf, cap, "{}h{:0>2}", sp_fmt_uint(m / 60), sp_fmt_uint(m % 60));
  return fmt(buf, cap, "{}:{:0>2}", sp_fmt_uint(m), sp_fmt_uint(s % 60));
}

static bool contains_nocase(sp_str_t hay, sp_str_t needle) {
  if (!needle.len) return true;
  for (u32 i = 0; i + needle.len <= hay.len; i++) {
    u32 j = 0;
    while (j < needle.len) {
      c8 a = hay.data[i + j], b = needle.data[j];
      if (a >= 'A' && a <= 'Z') a = (c8)(a + 32);
      if (b >= 'A' && b <= 'Z') b = (c8)(b + 32);
      if (a != b) break;
      j++;
    }
    if (j == needle.len) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// /proc text. Every reader takes the text and a cursor into it.

static bool is_digit(c8 c) {
  return c >= '0' && c <= '9';
}

static u64 next_u64(sp_str_t t, u32 *at) {
  u32 i = *at;
  u64 v = 0;
  while (i < t.len && !is_digit(t.data[i])) i++;
  while (i < t.len && is_digit(t.data[i])) v = v * 10u + (u64)(t.data[i++] - '0');
  *at = i;
  return v;
}

// A space-separated token as a signed number (fields of /proc/<pid>/stat).
static s64 next_s64(sp_str_t t, u32 *at) {
  u32 i = *at;
  while (i < t.len && t.data[i] == ' ') i++;
  bool neg = i < t.len && t.data[i] == '-';
  if (neg) i++;
  u64 v = 0; // unsigned: some fields are 2^64 - 1 ("no limit"); they wrap, unused
  while (i < t.len && is_digit(t.data[i])) v = v * 10u + (u64)(t.data[i++] - '0');
  while (i < t.len && t.data[i] != ' ') i++;
  *at = i;
  return neg ? -(s64)v : (s64)v;
}

static f32 next_f32(sp_str_t t, u32 *at) {
  u32 i = *at;
  while (i < t.len && !is_digit(t.data[i])) i++;
  f64 v = 0.0, scale = 1.0;
  while (i < t.len && is_digit(t.data[i])) v = v * 10.0 + (f64)(t.data[i++] - '0');
  if (i < t.len && t.data[i] == '.') {
    for (i++; i < t.len && is_digit(t.data[i]); i++) {
      scale *= 0.1;
      v += (f64)(t.data[i] - '0') * scale;
    }
  }
  *at = i;
  return (f32)v;
}

static sp_str_t next_line(sp_str_t t, u32 *at) {
  u32 start = *at, i = start;
  while (i < t.len && t.data[i] != '\n') i++;
  *at = i < t.len ? i + 1u : i;
  return (sp_str_t){ .data = t.data + start, .len = i - start };
}

static sp_str_t next_word(sp_str_t t, u32 *at) {
  u32 i = *at;
  while (i < t.len && (t.data[i] == ' ' || t.data[i] == '\t')) i++;
  u32 start = i;
  while (i < t.len && t.data[i] != ' ' && t.data[i] != '\t' && t.data[i] != '\n') i++;
  *at = i;
  return (sp_str_t){ .data = t.data + start, .len = i - start };
}

static bool read_text(ek_t *e, ek_arena_t *arena, const char *path, sp_str_t *out) {
  sp_mem_slice_t bytes;
  if (ek_fs_read(e, arena, path, &bytes) != EK_OK) return false;
  *out = (sp_str_t){ .data = (const c8 *)bytes.data, .len = (u32)bytes.len };
  return true;
}

static bool read_textf(ek_t *e, ek_arena_t *arena, sp_str_t *out, const char *f, sp_fmt_argv_t arg) {
  c8 path[128];
  sp_str_t p = fmt(path, sizeof(path) - 1u, f, arg);
  path[p.len] = 0;
  return read_text(e, arena, path, out);
}

// ---------------------------------------------------------------------------
// Sampling: once at start (users, disks, mounts), then every 1 / SAMPLE_HZ s.

static void read_users(ek_t *e, mon_t *s, ek_arena_t *arena) {
  sp_str_t t;
  if (!read_text(e, arena, "/etc/passwd", &t)) return;
  for (u32 at = 0; at < t.len && s->user_count < USERS;) {
    sp_str_t line = next_line(t, &at);
    u32 c1 = 0;
    while (c1 < line.len && line.data[c1] != ':') c1++;
    u32 c2 = c1 + 1u;
    while (c2 < line.len && line.data[c2] != ':') c2++;
    if (c2 >= line.len) continue;
    u32 i = c2 + 1u;
    user_t *u = &s->users[s->user_count++];
    u->uid = (u32)next_u64(line, &i);
    copy_text(u->name, sizeof(u->name), (sp_str_t){ .data = line.data, .len = c1 });
  }
}

static sp_str_t user_name(mon_t *s, u32 uid, c8 *buf, u32 cap) {
  for (u32 i = 0; i < s->user_count; i++) {
    if (s->users[i].uid == uid) return sp_cstr_as_str(s->users[i].name);
  }
  return fmt(buf, cap, "{}", sp_fmt_uint(uid));
}

// Whole disks (not partitions, loops or RAM disks) from /sys/block.
static void read_disks(ek_t *e, mon_t *s, ek_arena_t *arena) {
  ek_file_info_t *list;
  u32 count;
  if (ek_fs_list(e, arena, "/sys/block", &list, &count) != EK_OK) return;
  for (u32 i = 0; i < count && s->disk_count < DISKS; i++) {
    sp_str_t n = list[i].name;
    if (sp_str_starts_with(n, sp_str_lit("loop")) || sp_str_starts_with(n, sp_str_lit("ram")) ||
        sp_str_starts_with(n, sp_str_lit("zram"))) {
      continue;
    }
    copy_text(s->disks[s->disk_count++], sizeof(s->disks[0]), n);
  }
}

// Real file systems (on a /dev device), the first mount of each device
// (btrfs mounts its subvolumes from one device).
static void read_mounts(ek_t *e, mon_t *s, ek_arena_t *arena) {
  sp_str_t t;
  if (!read_text(e, arena, "/proc/mounts", &t)) return;
  for (u32 at = 0; at < t.len && s->mount_count < MOUNTS;) {
    sp_str_t line = next_line(t, &at);
    u32 i = 0;
    sp_str_t dev = next_word(line, &i), path = next_word(line, &i), type = next_word(line, &i);
    if (!sp_str_starts_with(dev, sp_str_lit("/dev/"))) continue;
    bool seen = false;
    for (u32 m = 0; m < s->mount_count; m++) seen |= sp_str_equal_cstr(dev, s->mounts[m].device);
    if (seen) continue;
    mount_t *m = &s->mounts[s->mount_count++];
    copy_text(m->path, sizeof(m->path), path);
    copy_text(m->type, sizeof(m->type), type);
    copy_text(m->device, sizeof(m->device), dev);
  }
}

static f32 read_psi(ek_t *e, ek_arena_t *arena, const char *path) {
  sp_str_t t;
  if (!read_text(e, arena, path, &t)) return 0.0f;
  s32 at = sp_str_find(t, sp_str_lit("avg10="));
  if (at < 0) return 0.0f;
  u32 i = (u32)at + 6u;
  return next_f32(t, &i);
}

static u32 pid_find(mon_t *s, u32 pid) {
  for (u32 h = (pid * 2654435761u) & (PID_SLOTS - 1u);; h = (h + 1u) & (PID_SLOTS - 1u)) {
    u32 v = s->pid_slot[h];
    if (!v) return UINT32_MAX;
    if (s->procs[s->cur][v - 1u].pid == pid) return v - 1u;
  }
}

static void pid_index(mon_t *s) {
  EK_MEM_ZERO(s->pid_slot, sizeof(s->pid_slot));
  for (u32 i = 0; i < s->proc_count[s->cur]; i++) {
    u32 h = (s->procs[s->cur][i].pid * 2654435761u) & (PID_SLOTS - 1u);
    while (s->pid_slot[h]) h = (h + 1u) & (PID_SLOTS - 1u);
    s->pid_slot[h] = i + 1u;
  }
}

// Reads /proc/<pid>/stat and status (cmdline only for a process not seen
// before). False when it ended in between.
static bool read_proc(ek_t *e, mon_t *s, ek_arena_t *arena, u32 pid, proc_t *p, f64 elapsed) {
  sp_str_t t;
  if (!read_textf(e, arena, &t, "/proc/{}/stat", sp_fmt_uint(pid))) return false;
  // "pid (comm) S ppid ...": the name may hold spaces and parentheses; it ends at the last ')'.
  u32 open = 0, close = t.len;
  while (open < t.len && t.data[open] != '(') open++;
  while (close > open && t.data[close - 1u] != ')') close--;
  if (close <= open + 1u) return false;
  *p = (proc_t){ .pid = pid };
  copy_text(p->name, sizeof(p->name), (sp_str_t){ .data = t.data + open + 1u, .len = close - open - 2u });
  u32 at = close;
  s64 f[20];
  while (at < t.len && t.data[at] == ' ') at++;
  p->state = at < t.len ? t.data[at++] : '?';
  for (u32 i = 0; i < 20; i++) f[i] = next_s64(t, &at); // f[i] is field i + 4 of proc(5), up to vsize
  p->ppid = (u32)f[0];
  p->ticks = (u64)(f[10] + f[11]);
  p->pri = (s32)f[14];
  p->ni = (s32)f[15];
  p->threads = (u32)f[16];
  p->start = (u64)f[18];
  p->virt = (u64)f[19];
  // statm: size resident shared, in pages (cheap for the kernel; status is not).
  if (read_textf(e, arena, &t, "/proc/{}/statm", sp_fmt_uint(pid))) {
    u32 i = 0;
    next_u64(t, &i);
    p->res = next_u64(t, &i) * s->page_size;
    p->shr = next_u64(t, &i) * s->page_size;
  }
  // The last sample's: cpu use, and what is read once per process (the
  // command line, the owner) while the pid is the same process.
  u32 prev = pid_find(s, pid);
  const proc_t *old = prev != UINT32_MAX ? &s->procs[s->cur][prev] : NULL;
  if (old && old->start == p->start) {
    if (elapsed > 0.0 && p->ticks >= old->ticks) p->cpu = (f32)((f64)(p->ticks - old->ticks) / USER_HZ / elapsed * 100.0);
    EK_MEM_COPY(p->cmd, old->cmd, sizeof(p->cmd));
    p->uid = old->uid;
  } else {
    if (read_textf(e, arena, &t, "/proc/{}/status", sp_fmt_uint(pid))) {
      s32 uid = sp_str_find(t, sp_str_lit("\nUid:"));
      if (uid >= 0) {
        u32 i = (u32)uid + 5u;
        p->uid = (u32)next_u64(t, &i);
      }
    }
    if (read_textf(e, arena, &t, "/proc/{}/cmdline", sp_fmt_uint(pid)) && t.len) {
      u32 n = EK_MIN(t.len, (u32)sizeof(p->cmd) - 1u);
      for (u32 i = 0; i < n; i++) p->cmd[i] = t.data[i] ? t.data[i] : ' ';
      while (n && p->cmd[n - 1u] == ' ') n--;
      p->cmd[n] = 0;
    }
  }
  if (!p->cmd[0]) copy_text(p->cmd, sizeof(p->cmd), sp_cstr_as_str(p->name)); // kernel threads have no command line
  if (s->sys.memory_total) p->mem = (f32)((f64)p->res / (f64)s->sys.memory_total * 100.0);
  return true;
}

// Reading the processes is most of a sample (a few files each, hundreds of
// processes): the lanes share it in chunks (ek_lane_assist), each writing its
// processes' own slots, which are then packed in /proc's order.
#define PROC_CHUNK 24u

typedef struct {
  ek_t *e;
  mon_t *s;
  ek_arena_t *outer;  // the caller's scratch: chunks take their temporaries from another
  const u32 *pids;
  u32 count;
  bool *ok;
  f64 elapsed;
} proc_job_t;

static void read_proc_chunk(void *ctx, u64 index) {
  proc_job_t *job = ctx;
  mon_t *s = job->s;
  u32 first = (u32)index * PROC_CHUNK, last = EK_MIN(first + PROC_CHUNK, job->count);
  for (u32 i = first; i < last; i++) {
    ek_temp_t t = ek_scratch_begin(job->outer);
    job->ok[i] = read_proc(job->e, s, t.arena, job->pids[i], &s->procs[s->cur ^ 1u][i], job->elapsed);
    ek_temp_end(t);
  }
}

static void read_procs(ek_t *e, mon_t *s, ek_arena_t *arena, f64 elapsed) {
  ek_file_info_t *list;
  u32 count;
  if (ek_fs_list(e, arena, "/proc", &list, &count) != EK_OK) return;
  u32 *pids = EK_PUSH_ARRAY(arena, u32, count + 1u), n = 0;
  for (u32 i = 0; i < count && n < PROCS; i++) {
    sp_str_t name = list[i].name;
    if (!name.len || !is_digit(name.data[0])) continue;
    u32 at = 0;
    pids[n++] = (u32)next_u64(name, &at);
  }
  proc_job_t job = { .e = e, .s = s, .outer = arena, .pids = pids, .count = n, .ok = EK_PUSH_ARRAY(arena, bool, n + 1u), .elapsed = elapsed };
  ek_lane_assist(read_proc_chunk, &job, (n + PROC_CHUNK - 1u) / PROC_CHUNK);
  // Pack: drop the processes that ended in between.
  u32 next = s->cur ^ 1u, kept = 0;
  s->running = 0;
  for (u32 i = 0; i < n; i++) {
    if (!job.ok[i]) continue;
    if (kept != i) s->procs[next][kept] = s->procs[next][i];
    s->running += s->procs[next][kept].state == 'R';
    kept++;
  }
  s->cur = next;
  s->proc_count[next] = kept;
  pid_index(s);
}

static void sample_linux(ek_t *e, mon_t *s, ek_arena_t *arena, f64 elapsed) {
  sp_str_t t;
  if (read_text(e, arena, "/proc/loadavg", &t)) {
    u32 at = 0;
    for (u32 i = 0; i < 3; i++) s->load[i] = next_f32(t, &at);
  }
  s->psi_cpu = read_psi(e, arena, "/proc/pressure/cpu");
  s->psi_mem = read_psi(e, arena, "/proc/pressure/memory");
  s->psi_io = read_psi(e, arena, "/proc/pressure/io");
  // The average current frequency of the cores (kHz in sysfs).
  f64 khz = 0.0;
  u32 freqs = 0;
  for (u32 c = 0; c < s->sys.cpu_count; c++) {
    if (!read_textf(e, arena, &t, "/sys/devices/system/cpu/cpu{}/cpufreq/scaling_cur_freq", sp_fmt_uint(c))) continue;
    u32 at = 0;
    khz += (f64)next_u64(t, &at);
    freqs++;
  }
  s->ghz = freqs ? (f32)(khz / (f64)freqs * 1e-6) : 0.0f;
  // Network: every interface but loopback; the busiest one is named.
  // "  name: rx_bytes rx_packets errs drop fifo frame compressed multicast tx_bytes ..."
  if (read_text(e, arena, "/proc/net/dev", &t)) {
    u64 rx = 0, tx = 0, best = 0;
    for (u32 at = 0; at < t.len;) {
      sp_str_t line = next_line(t, &at);
      s32 colon = sp_str_find(line, sp_str_lit(":"));
      if (colon < 0) continue;
      sp_str_t name = sp_str_trim((sp_str_t){ .data = line.data, .len = (u32)colon });
      if (sp_str_equal_cstr(name, "lo")) continue;
      u32 i = (u32)colon + 1u;
      u64 v[9];
      for (u32 k = 0; k < 9; k++) v[k] = next_u64(line, &i);
      rx += v[0];
      tx += v[8];
      if (v[0] + v[8] > best) {
        best = v[0] + v[8];
        copy_text(s->net_name, sizeof(s->net_name), name);
      }
    }
    if (s->have_rates && elapsed > 0.0) {
      s->rx_rate = (f32)((f64)(rx - EK_MIN(s->net_rx, rx)) / elapsed);
      s->tx_rate = (f32)((f64)(tx - EK_MIN(s->net_tx, tx)) / elapsed);
    }
    s->net_rx = rx;
    s->net_tx = tx;
    s->net_total = best;
  }
  // Disks: "major minor name reads merged sectors ms writes merged sectors ...", 512-byte sectors.
  if (read_text(e, arena, "/proc/diskstats", &t)) {
    u64 rd = 0, wr = 0;
    for (u32 at = 0; at < t.len;) {
      sp_str_t line = next_line(t, &at);
      u32 i = 0;
      next_word(line, &i);
      next_word(line, &i);
      sp_str_t name = next_word(line, &i);
      bool whole = false;
      for (u32 d = 0; d < s->disk_count; d++) whole |= sp_str_equal_cstr(name, s->disks[d]);
      if (!whole) continue;
      u64 v[7];
      for (u32 k = 0; k < 7; k++) v[k] = next_u64(line, &i);
      rd += v[2] * 512u;
      wr += v[6] * 512u;
    }
    if (s->have_rates && elapsed > 0.0) {
      s->read_rate = (f32)((f64)(rd - EK_MIN(s->disk_read, rd)) / elapsed);
      s->write_rate = (f32)((f64)(wr - EK_MIN(s->disk_write, wr)) / elapsed);
    }
    s->disk_read = rd;
    s->disk_write = wr;
  }
  read_procs(e, s, arena, elapsed);
}

// The busy share of the change between two cpu snapshots, in percent.
static f32 cpu_use(ek_cpu_time_t now, ek_cpu_time_t before) {
  f64 busy = now.busy - before.busy, all = busy + now.idle - before.idle;
  return all > 0.0 ? (f32)EK_CLAMP(busy / all * 100.0, 0.0, 100.0) : 0.0f;
}

static void sample(ek_t *e, mon_t *s) {
  ek_temp_t tmp = ek_scratch_begin(NULL);
  s64 now = ek_date_now(e).unix_ms;
  f64 elapsed = s->last_ms ? (f64)(now - s->last_ms) * 1e-3 : 0.0;
  s->last_ms = now;
  s->sys_prev = s->sys;
  bool had = s->have_sys;
  s->have_sys = ek_system(e, &s->sys);
  if (had && s->have_sys) {
    s->cpu_total = cpu_use(s->sys.cpu, s->sys_prev.cpu);
    for (u32 c = 0; c < s->sys.cpu_count; c++) s->cpu_core[c] = cpu_use(s->sys.cpus[c], s->sys_prev.cpus[c]);
  }
  if (had && s->have_sys && elapsed > 0.0) {
    f64 used = s->sys.process_cpu - s->sys_prev.process_cpu;
    s->engine_cpu = (f32)EK_MAX(used / elapsed * 100.0, 0.0);
  }
  if (s->linux) sample_linux(e, s, tmp.arena, elapsed);
  s->have_rates = s->linux;
  // The rings: the newest value at head - 1.
  u32 h = s->history_head;
  u64 total = EK_MAX(s->sys.memory_total, 1u);
  s->cpu_history[h] = s->cpu_total;
  s->mem_history[h] = (f32)((f64)(total - EK_MIN(s->sys.memory_available, total)) / (f64)total * 100.0);
  s->load_history[h] = s->load[0];
  s->rx_history[h] = s->rx_rate;
  s->tx_history[h] = s->tx_rate;
  s->net_history[h] = s->rx_rate + s->tx_rate;
  s->read_history[h] = s->read_rate;
  s->write_history[h] = s->write_rate;
  s->disk_history[h] = s->read_rate + s->write_rate;
  s->psi_cpu_history[h] = s->psi_cpu;
  s->psi_mem_history[h] = s->psi_mem;
  s->psi_io_history[h] = s->psi_io;
  for (u32 c = 0; c < EK_MIN(s->sys.cpu_count, CORE_HISTORY); c++) s->core_history[c][h] = s->cpu_core[c];
  s->history_head = (h + 1u) % HISTORY;
  s->samples = EK_MIN(s->samples + 1u, HISTORY);
  ek_temp_end(tmp);
  s->sample_ms = (f32)(ek_date_now(e).unix_ms - now); // whole milliseconds: ek.h's precise clock is game time
}

// ---------------------------------------------------------------------------
// The process table's rows: filtered, sorted by the clicked column (cpu, most
// first, until one is), and in the tree view under their parents.

enum { COL_PID, COL_USER, COL_PRI, COL_NI, COL_VIRT, COL_RES, COL_SHR, COL_S, COL_THR, COL_CPU, COL_MEM, COL_TIME, COL_CMD, COLS };

static u32 text_key(sp_str_t t) { // the first four bytes, lower-cased, in order
  u32 k = 0;
  for (u32 i = 0; i < 4; i++) {
    c8 c = i < t.len ? t.data[i] : 0;
    if (c >= 'A' && c <= 'Z') c = (c8)(c + 32);
    k = k << 8 | (u8)c;
  }
  return k;
}

static u32 sort_key(mon_t *s, const proc_t *p, u32 column) {
  c8 buf[16];
  switch (column) {
    case COL_PID: return p->pid;
    case COL_USER: return text_key(user_name(s, p->uid, buf, sizeof(buf)));
    case COL_PRI: return (u32)p->pri ^ 0x80000000u;
    case COL_NI: return (u32)p->ni ^ 0x80000000u;
    case COL_VIRT: return (u32)EK_MIN(p->virt >> 12, 0xFFFFFFFFull);
    case COL_RES: return (u32)EK_MIN(p->res >> 12, 0xFFFFFFFFull);
    case COL_SHR: return (u32)EK_MIN(p->shr >> 12, 0xFFFFFFFFull);
    case COL_S: return (u32)(u8)p->state;
    case COL_THR: return p->threads;
    case COL_CPU: return ek_sort_f32_key(p->cpu);
    case COL_MEM: return ek_sort_f32_key(p->mem);
    case COL_TIME: return (u32)EK_MIN(p->ticks, 0xFFFFFFFFull);
    default: return text_key(sp_cstr_as_str(p->name));
  }
}

static bool in_view(mon_t *s, const proc_t *p) {
  switch (s->view) {
    case VIEW_MINE: return p->uid == s->uid_self;
    case VIEW_RUNNING: return p->state == 'R' || p->state == 'D'; // on a cpu, or waiting for IO
    case VIEW_KERNEL: return p->pid == 2 || p->ppid == 2;         // kthreadd and its threads
    default: return true;
  }
}

static bool matches(mon_t *s, const proc_t *p) {
  if (!in_view(s, p)) return false;
  sp_str_t f = sp_cstr_as_str(s->filter);
  if (!f.len) return true;
  c8 buf[16];
  return contains_nocase(sp_cstr_as_str(p->cmd), f) || contains_nocase(sp_cstr_as_str(p->name), f) ||
         contains_nocase(user_name(s, p->uid, buf, sizeof(buf)), f) || contains_nocase(fmt(buf, sizeof(buf), "{}", sp_fmt_uint(p->pid)), f);
}

static void build_rows(mon_t *s) {
  ek_temp_t tmp = ek_scratch_begin(NULL);
  const proc_t *procs = s->procs[s->cur];
  u32 n = s->proc_count[s->cur];
  u32 column = s->sort.sorted ? s->sort.column : COL_CPU;
  bool descending = s->sort.sorted ? s->sort.descending : true;
  u64 *keys = EK_PUSH_ARRAY(tmp.arena, u64, n + 1u), *tmp_keys = EK_PUSH_ARRAY(tmp.arena, u64, n + 1u);
  u32 *sorted = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u), *tmp_values = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u);
  for (u32 i = 0; i < n; i++) {
    u64 k = (u64)sort_key(s, &procs[i], column) << 32 | procs[i].pid; // ties: by pid
    keys[i] = descending ? ~k : k;
    sorted[i] = i;
  }
  ek_sort_u64(keys, sorted, tmp_keys, tmp_values, n, 0, 64);
  s->row_count = 0;
  bool tree = s->tree && !s->filter[0] && s->view == VIEW_ALL;
  if (!tree) {
    for (u32 i = 0; i < n; i++) {
      if (matches(s, &procs[sorted[i]])) s->order[s->row_count++] = sorted[i];
    }
    for (u32 i = 0; i < s->row_count; i++) s->procs[s->cur][s->order[i]].depth = 0;
  } else {
    // Children in sort order under their parent: sibling lists, then a depth-first walk.
    u32 *first = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u), *last = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u);
    u32 *sibling = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u), *stack = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u);
    u32 *depth = EK_PUSH_ARRAY(tmp.arena, u32, n + 1u);
    u32 root = n; // a node of its own: first[n] lists the processes without a parent here
    for (u32 i = 0; i <= n; i++) first[i] = last[i] = sibling[i] = UINT32_MAX;
    for (u32 r = 0; r < n; r++) {
      u32 i = sorted[r];
      u32 parent = procs[i].ppid ? pid_find(s, procs[i].ppid) : UINT32_MAX;
      if (parent == UINT32_MAX || parent == i) parent = root;
      if (first[parent] == UINT32_MAX) first[parent] = i;
      else sibling[last[parent]] = i;
      last[parent] = i;
    }
    // Depth first: a node's children go on the stack last first, so the first pops first.
    u32 top = 0;
    depth[root] = 0;
    stack[top++] = root;
    while (top) {
      u32 i = stack[--top];
      if (i != root) {
        s->order[s->row_count++] = i;
        s->procs[s->cur][i].depth = depth[i];
      }
      u32 k = 0;
      for (u32 c = first[i]; c != UINT32_MAX; c = sibling[c]) k++;
      u32 j = 0;
      for (u32 c = first[i]; c != UINT32_MAX; c = sibling[c], j++) {
        stack[top + k - 1u - j] = c;
        depth[c] = i == root ? 0u : depth[i] + 1u;
      }
      top += k; // every process is pushed once: the stack never holds more than n + 1
    }
  }
  ek_temp_end(tmp);
}

// ---------------------------------------------------------------------------
// The look: the UI's default (raddebugger's) with pulse's colours.

#define C_CPU EK_COLOR(0x7d, 0xcf, 0xff, 255)
#define C_MEM EK_COLOR(0xbb, 0x9a, 0xf7, 255)
#define C_CACHE EK_COLOR(0x7a, 0xa2, 0xf7, 255)
#define C_RX EK_COLOR(0x73, 0xda, 0xca, 255)
#define C_TX EK_COLOR(0xf7, 0x76, 0x8e, 255)
#define C_DISK EK_COLOR(0xe0, 0xaf, 0x68, 255)
#define C_LOAD EK_COLOR(0x9e, 0xce, 0x6a, 255)

static const char *const days[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *const months[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char *const column_names[COLS] = { "pid", "user", "pri", "ni", "virt", "res", "shr", "s", "thr", "cpu%", "mem%", "time+", "command" };
static const char *const window_names[WINDOWS] = { "Processes", "CPU", "Memory", "Network", "Disks", "System" };
static const char *const rate_names[4] = { "1 Hz", "2 Hz", "5 Hz", "10 Hz" };
static const f32 rates[4] = { 1.0f, 2.0f, 5.0f, 10.0f };
static const char *const view_names[VIEWS] = { "All", "Mine", "Running", "Kernel" };
static const ek_ui_icon_t view_icons[VIEWS] = { EK_UI_ICON_CONSOLE, EK_UI_ICON_HOME, EK_UI_ICON_PLAY, EK_UI_ICON_GEAR };

static ek_color_t with_alpha(ek_color_t c, u8 a) {
  c.a = a;
  return c;
}

static ek_ui_theme_t pulse_theme(ek_t *e) {
  ek_ui_theme_t t = ek_ui_theme_dark();
  t.mono_font = ek_font_builtin(e, EK_FONT_MONO);
  t.font_size = 13;
  t.background = EK_COLOR(0x10, 0x14, 0x1d, 255);
  t.background_alt = EK_COLOR(0x0c, 0x0f, 0x16, 255);
  t.background_pop = EK_COLOR(0x1e, 0x29, 0x3d, 255);
  t.field = EK_COLOR(0x16, 0x1c, 0x28, 255);
  t.button = EK_COLOR(0x18, 0x1e, 0x2a, 255);
  t.border = EK_COLOR(0x22, 0x29, 0x38, 255);
  t.text = EK_COLOR(0xe4, 0xe8, 0xf0, 255);
  t.text_weak = EK_COLOR(0x6c, 0x75, 0x89, 255);
  t.text_good = C_LOAD;
  t.text_bad = C_TX;
  t.accent = t.focus_border = C_CACHE;
  t.focus_overlay = EK_COLOR(0x7a, 0xa2, 0xf7, 0x14);
  t.selection = EK_COLOR(0x7a, 0xa2, 0xf7, 0x50);
  t.floating_background = EK_COLOR(0x14, 0x19, 0x24, 255);
  t.floating_border = EK_COLOR(0x2c, 0x34, 0x46, 255);
  t.tab = t.background;
  t.tab_border = t.border;
  t.tab_inactive = t.background_alt;
  t.tab_inactive_border = t.border;
  t.scroll_thumb = EK_COLOR(0x3a, 0x42, 0x55, 255);
  t.radius = 5;
  return t;
}

// ---------------------------------------------------------------------------
// Small pieces

static void text(ek_ui_t *ui, sp_str_t s, f32 size, ek_color_t color) {
  ek_ui_text_box(ui, (sp_str_t){0}, s, &(ek_ui_text_style_t){ .size = size, .color = color }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
}

static void dot(ek_ui_t *ui, ek_color_t color) {
  EK_UI_BOX(ui, "", .width = EK_UI_FIXED(6), .height = EK_UI_FIXED(6), .radius = 3, .background = color) {}
}

// "• name" in small weak text.
static void title(ek_ui_t *ui, const char *name, ek_color_t color) {
  EK_UI_BOX(ui, "", .gap = 6, .align_y = EK_UI_ALIGN_CENTER) {
    dot(ui, color);
    text(ui, sp_cstr_as_str(name), 12, ek_ui_theme(ui)->text_weak);
  }
}

// A key on the left, a value on the right, in a row as wide as its parent.
static void key_value(ek_ui_t *ui, sp_str_t key, sp_str_t value) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .clip = true) {
    text(ui, key, 13, t->text_weak);
    ek_ui_spacer(ui);
    text(ui, value, 13, t->text);
  }
}

// A thin track with a fill: fraction 0..1.
static void bar(ek_ui_t *ui, f32 fraction, ek_color_t color, f32 height) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .height = EK_UI_FIXED(height), .radius = height * 0.5f, .background = t->field) {
    EK_UI_BOX(ui, "", .width = EK_UI_PERCENT(EK_CLAMP(fraction, 0.0f, 1.0f)), .height = EK_UI_GROW(), .radius = height * 0.5f,
              .background = color) {}
  }
}

// What a box can take from here to the bottom of area (last frame's layout),
// less reserve, at least min (logical pixels). For tables and plots inside
// tabs, whose content otherwise fits its children.
static f32 fill_height(ek_ui_t *ui, ek_ui_box_t *area, f32 reserve, f32 min) {
  ek_ui_box_t *mark = ek_ui_box_begin(ui, sp_str_lit("##fill"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW() });
  ek_ui_box_end(ui);
  ek_ui_box_state_t a = ek_ui_box_state(area), m = ek_ui_box_state(mark);
  f32 h = (a.rect.y + a.rect.height - m.rect.y) / ek_ui_scale(ui) - reserve;
  return EK_MAX(h, min);
}

// A column that takes its window's space, with padding: the base of
// fill_height. A percent of the window, not GROW: GROW starts from the
// content, which fill_height sizes from this box, so it would hold itself up.
static ek_ui_box_t *area_begin(ek_ui_t *ui, const char *key) {
  return ek_ui_box_begin(ui, sp_cstr_as_str(key), &(ek_ui_box_desc_t){
    .width = EK_UI_PERCENT(1), .height = EK_UI_PERCENT(1), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(10), .gap = 8, .clip = true });
}

static sp_str_t fmt_value(c8 *buf, u32 cap, unit_t unit, f32 v) {
  if (unit == UNIT_RATE) return fmt_rate(buf, cap, (f64)v);
  if (unit == UNIT_PERCENT) return fmt(buf, cap, "{:.1}%", sp_fmt_float((f64)v));
  if (unit == UNIT_MS) return fmt(buf, cap, "{:.1} ms", sp_fmt_float((f64)v));
  return fmt(buf, cap, "{:.2}", sp_fmt_float((f64)v));
}

static sp_str_t fmt_span(c8 *buf, u32 cap, f32 seconds) {
  if (seconds >= 59.5f) return fmt(buf, cap, "{:.1} min", sp_fmt_float((f64)seconds / 60.0));
  if (seconds < 9.95f) return fmt(buf, cap, "{:.1} s", sp_fmt_float((f64)seconds));
  return fmt(buf, cap, "{} s", sp_fmt_uint((u64)(seconds + 0.5f)));
}

// ---------------------------------------------------------------------------
// Plots

static f32 ring_at(const f32 *v, u32 head, u32 span, u32 i) { // the i-th of the newest span values
  return v[(head + HISTORY - span + i) % HISTORY];
}

static u32 plot_index(const plot_t *p, f32 width) { // the sample under hover_x (a sampled one)
  f32 f = width > 0.0f ? EK_CLAMP(p->hover_x / width, 0.0f, 1.0f) : 1.0f;
  u32 i = (u32)(f * (f32)(p->span - 1u) + 0.5f);
  return EK_MAX(i, p->span - EK_MAX(p->valid, 1u));
}

static void draw_plot(ek_t *e, const ek_ui_draw_item_t *item, void *user) {
  const plot_t *p = user;
  ek_rect_t r = item->rect;
  if (p->span < 2u || r.width < 2.0f) return;
  f32 max = EK_MAX(p->max, 1e-6f), dx = r.width / (f32)(p->span - 1u), px = item->scale;
  for (u32 g = 1; g < 4; g++) {
    f32 y = ek_floorf(r.y + r.height * (f32)g / 4.0f) + 0.5f;
    ek_draw_line(e, (ek_vec2_t){ r.x, y }, (ek_vec2_t){ r.x + r.width, y }, px, p->grid);
  }
  for (u32 k = 0; k < p->series; k++) {
    ek_vec2_t pts[HISTORY * 2u + 2u];
    u32 n = 0;
    u32 first = p->span - p->valid;
    if (p->valid < 2u) continue;
    for (u32 i = first; i < p->span; i++) {
      f32 v = EK_CLAMP(ring_at(p->values[k], p->head, p->span, i) / max, 0.0f, 1.0f);
      f32 x = r.x + dx * (f32)i, y = r.y + r.height - v * (r.height - 2.0f) - 1.0f;
      if (p->step && n) {
        pts[n] = (ek_vec2_t){ x, pts[n - 1u].y };
        n++;
      }
      pts[n++] = (ek_vec2_t){ x, y };
    }
    pts[n] = (ek_vec2_t){ r.x + r.width, r.y + r.height };
    pts[n + 1u] = (ek_vec2_t){ r.x + dx * (f32)first, r.y + r.height };
    ek_draw_polygon_pro(e, pts, n + 2u, &(ek_shape_style_t){ .gradient = EK_GRADIENT_LINEAR, .angle = 90,
                                                              .color = with_alpha(p->colors[k], p->series > 1 ? 45 : 70),
                                                              .color2 = with_alpha(p->colors[k], 4) });
    ek_draw_lines(e, pts, n, 1.25f * px, p->colors[k]);
  }
  if (p->hovered) { // the crosshair, and a dot on each series
    u32 i = plot_index(p, r.width);
    f32 x = ek_floorf(r.x + dx * (f32)i) + 0.5f;
    ek_draw_line(e, (ek_vec2_t){ x, r.y }, (ek_vec2_t){ x, r.y + r.height }, px, p->cross);
    for (u32 k = 0; k < p->series; k++) {
      f32 v = EK_CLAMP(ring_at(p->values[k], p->head, p->span, i) / max, 0.0f, 1.0f);
      ek_draw_circle(e, (ek_vec2_t){ x, r.y + r.height - v * (r.height - 2.0f) - 1.0f }, 3.0f * px, p->colors[k]);
    }
  }
}

static u32 default_span(const mon_t *s) {
  return (u32)EK_MIN(s->hz * 60.0f, (f32)HISTORY); // a minute
}

// A plot as wide as its parent and height tall. Interactive ones zoom with
// the wheel (10 samples to the whole history), reset on a double click, and
// read out the values under the mouse; all show their scale and span.
static void plot(ek_t *e, ek_ui_t *ui, mon_t *s, sp_str_t key, plot_t *p, f32 height, bool interactive) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[48];
  u32 head = p->ring_head ? *p->ring_head : s->history_head, count = p->ring_count ? *p->ring_count : s->samples;
  f32 hz = p->ring_head ? p->ring_hz : s->hz;
  if (!p->zoomed) p->span = EK_CLAMP(count, 10u, p->ring_head ? HISTORY : default_span(s)); // a short history fills the plot
  p->span = EK_CLAMP(p->span, 10u, HISTORY);
  p->head = head;
  p->valid = EK_MIN(count, p->span);
  p->grid = with_alpha(t->border, 160);
  p->cross = with_alpha(t->text_weak, 200);
  // The scale: fixed, or the biggest value in view with some headroom.
  if (p->fixed_max > 0.0f) {
    p->max = p->fixed_max;
  } else {
    f32 m = p->unit == UNIT_RATE ? 1024.0f : p->unit == UNIT_PERCENT ? 5.0f : p->unit == UNIT_MS ? 20.0f : 1.0f;
    for (u32 k = 0; k < p->series; k++) {
      for (u32 i = p->span - p->valid; i < p->span; i++) m = EK_MAX(m, ring_at(p->values[k], p->head, p->span, i));
    }
    p->max = m * 1.15f;
  }
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(height), .flags = interactive ? EK_UI_CLICKABLE : 0u,
    .draw = draw_plot, .user = p, .cursor = interactive ? EK_CURSOR_CROSSHAIR : EK_CURSOR_ARROW });
  p->hovered = false;
  if (interactive) {
    ek_ui_signal_t sig = ek_ui_signal(ui, b);
    f32 width = ek_ui_box_state(b).rect.width, sc = ek_ui_scale(ui);
    if (sig.hovered) {
      p->hovered = true;
      p->hover_x = sig.mouse.x;
      f32 wheel = ek_mouse_wheel(e).y;
      if (wheel != 0.0f) {
        p->span = (u32)EK_CLAMP((f32)p->span * EK_CLAMP(1.0f - 0.2f * wheel, 0.5f, 2.0f), 10.0f, (f32)HISTORY);
        p->zoomed = true;
      }
      if (sig.double_clicked) p->zoomed = false;
      // The readout: when, and each series' value.
      u32 i = plot_index(p, width);
      bool flip = sig.mouse.x > width * 0.5f;
      EK_UI_BOX(ui, "##readout", .direction = EK_UI_COLUMN, .padding = EK_UI_PAD_XY(8, 5), .gap = 3, .radius = 5,
                .background = t->floating_background, .border = t->floating_border, .border_width = 1, .shadow = 8,
                .floating = { .kind = EK_UI_FLOAT_PARENT, .self = flip ? EK_UI_RIGHT_TOP : EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP,
                              .offset = { (sig.mouse.x + (flip ? -14.0f : 14.0f)) / sc, 6 }, .z = 20 }) {
        f32 ago = (f32)(p->span - 1u - i) / hz;
        text(ui, ago < 0.05f ? sp_str_lit("now") : fmt(a, sizeof(a), "{:.1} s ago", sp_fmt_float((f64)ago)), 11, t->text_weak);
        for (u32 k = 0; k < p->series; k++) {
          EK_UI_BOX(ui, "", .gap = 6, .align_y = EK_UI_ALIGN_CENTER) {
            dot(ui, p->colors[k]);
            if (p->names[k]) text(ui, sp_cstr_as_str(p->names[k]), 12, t->text_weak);
            text(ui, fmt_value(a, sizeof(a), p->unit, ring_at(p->values[k], p->head, p->span, i)), 12, t->text);
          }
        }
      }
    }
    // The scale at the top left, the span at the bottom right.
    EK_UI_BOX(ui, "", .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP, .offset = { 4, 2 } }) {
      text(ui, fmt_value(a, sizeof(a), p->unit, p->max), 11, t->text_weak);
    }
    EK_UI_BOX(ui, "", .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_BOTTOM, .to = EK_UI_RIGHT_BOTTOM, .offset = { -4, -2 } }) {
      text(ui, fmt_span(a, sizeof(a), (f32)p->span / hz), 11, t->text_weak);
    }
  }
  ek_ui_box_end(ui);
}

static void plot_series(plot_t *p, u32 k, const f32 *values, ek_color_t color, const char *name) {
  p->values[k] = values;
  p->colors[k] = color;
  p->names[k] = name;
  p->series = EK_MAX(p->series, k + 1u);
}

// ---------------------------------------------------------------------------
// The top of the window: menus, the toolbar with the search field, the cards.

static void menus(ek_t *e, ek_ui_t *ui, mon_t *s) {
  EK_UI_MENU_BAR(ui) {
    if (ek_ui_menu_begin(ui, sp_str_lit("File"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("Quit"), &(ek_ui_menu_item_t){ .shortcut = "Q" })) ek_quit(e);
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("View"))) {
      for (u32 w = 0; w < WINDOWS; w++) ek_ui_menu_item(ui, sp_cstr_as_str(window_names[w]), &(ek_ui_menu_item_t){ .checked = &s->show[w] });
      ek_ui_separator(ui);
      if (ek_ui_menu_item(ui, sp_str_lit("Tree view"), &(ek_ui_menu_item_t){ .checked = &s->tree, .shortcut = "T" })) build_rows(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Reset layout"), NULL)) {
        ek_ui_windows_load(ui, sp_str_lit("ek_ui_windows 1\n"));
        for (u32 w = 0; w < WINDOWS; w++) s->show[w] = true;
      }
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Sampling"))) {
      ek_ui_menu_item(ui, sp_str_lit("Pause"), &(ek_ui_menu_item_t){ .checked = &s->paused, .shortcut = "P" });
      ek_ui_separator(ui);
      for (u32 r = 0; r < 4; r++) {
        bool on = s->rate_choice == r;
        if (ek_ui_menu_item(ui, sp_cstr_as_str(rate_names[r]), &(ek_ui_menu_item_t){ .checked = &on })) s->rate_choice = r;
      }
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Help"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("About pulse"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_INFO })) {
        ek_ui_popup_open(ui, sp_str_lit("About pulse"), NULL);
      }
      ek_ui_menu_end(ui);
    }
  }
}

static void toolbar(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[64];
  EK_UI_BOX(ui, "toolbar", .width = EK_UI_GROW(), .height = EK_UI_FIXED(48), .padding = EK_UI_PAD_XY(14, 0), .gap = 10,
            .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt) {
    EK_UI_BOX(ui, "", .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
      dot(ui, C_CPU);
      text(ui, sp_str_lit("pulse"), 20, t->text);
      text(ui, sp_cstr_as_str(s->sys.host[0] ? s->sys.host : ""), 13, t->text_weak);
    }
    ek_ui_space(ui, 8);
    if (ek_ui_button_icon(ui, sp_str_lit("##pause"), s->paused ? EK_UI_ICON_PLAY : EK_UI_ICON_PAUSE,
                          s->paused ? sp_str_lit("Resume") : sp_str_lit("Pause")).clicked) {
      s->paused = !s->paused;
    }
    EK_UI_BOX(ui, "", .width = EK_UI_FIXED(90)) {
      ek_ui_dropdown(ui, sp_str_lit("##rate"), rate_names, 4, &s->rate_choice);
    }
    ek_ui_spacer(ui);
    // The search field: framed in the accent, brighter while typing.
    EK_UI_BOX(ui, "search", .width = EK_UI_FIXED(380), .height = EK_UI_FIXED(32), .padding = EK_UI_PAD_XY(10, 0), .gap = 8,
              .align_y = EK_UI_ALIGN_CENTER, .radius = 8, .background = t->field,
              .border = s->editing ? t->accent : with_alpha(t->accent, 90), .border_width = s->editing ? 2.0f : 1.0f,
              .shadow = s->editing ? 10.0f : 0.0f, .shadow_color = with_alpha(t->accent, 60)) {
      ek_ui_icon(ui, EK_UI_ICON_SEARCH, 15, t->accent);
      ek_ui_theme_t plain = *t; // the field itself without its own frame: the box above is the frame
      plain.field = with_alpha(t->field, 0);
      plain.border = with_alpha(t->border, 0);
      plain.border_width = 0;
      EK_UI_THEME(ui, &plain) {
        EK_UI_BOX(ui, "", .width = EK_UI_GROW()) {
          ek_ui_signal_t f = ek_ui_text_field(ui, sp_str_lit("Search processes  ( / )##search"), s->filter, sizeof(s->filter));
          if (s->focus_filter) ek_ui_set_focus(ui, f.box), s->focus_filter = false;
          s->editing = f.focused;
          if (f.changed) build_rows(s);
        }
      }
      if (s->filter[0]) {
        text(ui, fmt(a, sizeof(a), "{} found", sp_fmt_uint(s->row_count)), 12, t->text_weak);
        if (ek_ui_button_icon(ui, sp_str_lit("##clear"), EK_UI_ICON_CLOSE, (sp_str_t){0}).clicked) s->filter[0] = 0, build_rows(s);
      }
    }
    ek_ui_spacer(ui);
    ek_date_t d = ek_date_now(e);
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .align_x = EK_UI_ALIGN_END) {
      text(ui, fmt(a, sizeof(a), "{:0>2}:{:0>2}:{:0>2}", sp_fmt_uint(d.hour), sp_fmt_uint(d.minute), sp_fmt_uint(d.second)), 18, t->text);
      if (d.month) {
        text(ui, fmt(a, sizeof(a), "{} {} {}", sp_fmt_cstr(days[d.weekday % 7u]), sp_fmt_uint(d.day), sp_fmt_cstr(months[(d.month - 1u) % 12u])),
             11, t->text_weak);
      }
    }
  }
}

static void card(ek_t *e, ek_ui_t *ui, mon_t *s, u32 which, const char *name, ek_color_t color, sp_str_t value, sp_str_t detail,
                 const f32 *history, unit_t unit, f32 max) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 key[16];
  sp_str_t k = fmt(key, sizeof(key), "card{}", sp_fmt_uint(which));
  ek_ui_box_begin(ui, k, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = { 12, 12, 10, 8 }, .gap = 2,
                                              .radius = 8, .background = t->background, .border = t->border, .border_width = 1 });
  EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .align_y = EK_UI_ALIGN_CENTER) {
    title(ui, name, color);
    ek_ui_spacer(ui);
    text(ui, detail, 11, t->text_weak);
  }
  text(ui, value, 22, t->text);
  plot_t *p = &s->p_card[which];
  p->series = 0;
  plot_series(p, 0, history, color, NULL);
  p->unit = unit;
  p->fixed_max = max;
  plot(e, ui, s, sp_str_lit("spark"), p, 26, false);
  ek_ui_box_end(ui);
}

static void cards(ek_t *e, ek_ui_t *ui, mon_t *s) {
  c8 v[64], d[96], x[32], y[32];
  const ek_system_t *sys = &s->sys;
  u64 used = sys->memory_total - EK_MIN(sys->memory_available, sys->memory_total);
  EK_UI_BOX(ui, "cards", .width = EK_UI_GROW(), .padding = { 10, 10, 10, 4 }, .gap = 10) {
    card(e, ui, s, CARD_CPU, "cpu", C_CPU, fmt(v, sizeof(v), "{:.1}%", sp_fmt_float((f64)s->cpu_total)),
         s->ghz > 0.0f ? fmt(d, sizeof(d), "{} cores  {:.2} ghz", sp_fmt_uint(sys->cores), sp_fmt_float((f64)s->ghz))
                       : fmt(d, sizeof(d), "{} cores", sp_fmt_uint(sys->cores)),
         s->cpu_history, UNIT_PERCENT, 100.0f);
    card(e, ui, s, CARD_MEM, "memory", C_MEM,
         sys->memory_total ? fmt(v, sizeof(v), "{}%", sp_fmt_uint((u64)((f64)used / (f64)sys->memory_total * 100.0 + 0.5))) : sp_str_lit("n/a"),
         fmt(d, sizeof(d), "{} / {}", sp_fmt_str(fmt_bytes(x, sizeof(x), (f64)used)), sp_fmt_str(fmt_bytes(y, sizeof(y), (f64)sys->memory_total))),
         s->mem_history, UNIT_PERCENT, 100.0f);
    if (s->linux) {
      card(e, ui, s, CARD_NET, "network", C_RX, fmt_rate(v, sizeof(v), (f64)(s->rx_rate + s->tx_rate)),
           fmt(d, sizeof(d), "rx {}  tx {}", sp_fmt_str(fmt_bytes(x, sizeof(x), (f64)s->rx_rate)), sp_fmt_str(fmt_bytes(y, sizeof(y), (f64)s->tx_rate))),
           s->net_history, UNIT_RATE, 0.0f);
      card(e, ui, s, CARD_DISK, "disk", C_DISK, fmt_rate(v, sizeof(v), (f64)(s->read_rate + s->write_rate)),
           fmt(d, sizeof(d), "r {}  w {}", sp_fmt_str(fmt_bytes(x, sizeof(x), (f64)s->read_rate)), sp_fmt_str(fmt_bytes(y, sizeof(y), (f64)s->write_rate))),
           s->disk_history, UNIT_RATE, 0.0f);
      card(e, ui, s, CARD_LOAD, "load", C_LOAD, fmt(v, sizeof(v), "{:.2}", sp_fmt_float((f64)s->load[0])),
           fmt(d, sizeof(d), "5m {:.2}  15m {:.2}", sp_fmt_float((f64)s->load[1]), sp_fmt_float((f64)s->load[2])),
           s->load_history, UNIT_PLAIN, 0.0f);
    } else {
      card(e, ui, s, CARD_NET, "network", C_RX, sp_str_lit("n/a"), sp_str_lit("Linux only"), s->net_history, UNIT_RATE, 0.0f);
      card(e, ui, s, CARD_DISK, "disk", C_DISK, sp_str_lit("n/a"), sp_str_lit("Linux only"), s->disk_history, UNIT_RATE, 0.0f);
      card(e, ui, s, CARD_LOAD, "load", C_LOAD, sp_str_lit("n/a"), sp_str_lit("Linux only"), s->load_history, UNIT_PLAIN, 0.0f);
    }
  }
}

static void status_bar(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[96];
  ek_stats_t st = ek_stats(e);
  EK_UI_BOX(ui, "status", .width = EK_UI_GROW(), .height = EK_UI_FIXED(24), .padding = EK_UI_PAD_XY(12, 0), .gap = 16,
            .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt) {
    EK_UI_BOX(ui, "", .gap = 6, .align_y = EK_UI_ALIGN_CENTER) {
      dot(ui, s->paused ? C_DISK : C_LOAD);
      text(ui, s->paused ? sp_str_lit("paused") : fmt(a, sizeof(a), "live / {}", sp_fmt_cstr(rate_names[s->rate_choice])), 12, t->text_weak);
    }
    text(ui, fmt(a, sizeof(a), "{} fps{}", sp_fmt_uint((u64)(ek_fps(e) + 0.5f)), sp_fmt_cstr(s->idle ? " (idle: redraws on input)" : "")), 12, t->accent);
    text(ui, fmt(a, sizeof(a), "game {:.2} ms   ui {:.0} us", sp_fmt_float((f64)st.game_ms), sp_fmt_float((f64)st.ui_ms * 1000.0)), 12, t->text_weak);
    text(ui, fmt(a, sizeof(a), "{} boxes   {} sprites   {} draw calls   {} lanes", sp_fmt_uint(st.ui_boxes), sp_fmt_uint(st.sprites),
                 sp_fmt_uint(st.batches), sp_fmt_uint(st.lanes)), 12, t->text_weak);
    ek_ui_spacer(ui);
    text(ui, sp_str_lit("/ search   t tree   p pause   q quit   wheel on a plot: zoom"), 12, t->text_weak);
  }
}

// ---------------------------------------------------------------------------
// Windows

static ek_color_t state_color(const ek_ui_theme_t *t, c8 state) {
  if (state == 'R') return t->text_good;
  if (state == 'D') return C_DISK;
  if (state == 'Z') return t->text_bad;
  return t->text_weak;
}

// A cell's text, right-aligned for numbers.
static void cell(ek_ui_t *ui, sp_str_t s, ek_color_t color, bool right) {
  ek_ui_table_cell(ui);
  if (right) ek_ui_spacer(ui);
  ek_ui_text_box(ui, (sp_str_t){0}, s, &(ek_ui_text_style_t){ .color = color }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
}

static void linux_only(ek_ui_t *ui, const char *what) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 4,
            .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER) {
    ek_ui_icon(ui, EK_UI_ICON_INFO, 18, t->text_weak);
    text(ui, sp_cstr_as_str(what), 13, t->text_weak);
    text(ui, sp_str_lit("Linux only: read from /proc"), 12, t->text_weak);
  }
}

static void process_table(ek_ui_t *ui, mon_t *s, ek_ui_box_t *area) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[96];
  EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 12, .align_y = EK_UI_ALIGN_CENTER) {
    text(ui, fmt(a, sizeof(a), "{} shown", sp_fmt_uint(s->row_count)), 12, t->text);
    text(ui, fmt(a, sizeof(a), "{} processes, {} running", sp_fmt_uint(s->proc_count[s->cur]), sp_fmt_uint(s->running)), 12, t->text_weak);
    ek_ui_spacer(ui);
    u32 column = s->sort.sorted ? s->sort.column : COL_CPU;
    bool descending = s->sort.sorted ? s->sort.descending : true;
    text(ui, fmt(a, sizeof(a), "by {} {}", sp_fmt_cstr(column_names[column]), sp_fmt_cstr(descending ? "desc" : "asc")), 12, t->text_weak);
    if (s->view == VIEW_ALL) {
      EK_UI_DISABLED_IF(ui, s->filter[0] != 0) {
        if (ek_ui_toggle(ui, sp_str_lit("Tree"), &s->tree).changed) build_rows(s);
      }
    }
  }
  const ek_ui_column_t columns[COLS] = {
    { .name = "pid", .width = 64 }, { .name = "user", .width = 84 }, { .name = "pri", .width = 40 }, { .name = "ni", .width = 40 },
    { .name = "virt", .width = 60 }, { .name = "res", .width = 60 }, { .name = "shr", .width = 60 }, { .name = "s", .width = 28 },
    { .name = "thr", .width = 44 }, { .name = "cpu%", .width = 60 }, { .name = "mem%", .width = 60 }, { .name = "time+", .width = 64 },
    { .name = "command" },
  };
  f32 height = fill_height(ui, area, 64.0f, 100.0f); // the header row, the footer, paddings
  ek_ui_table_begin(ui, sp_str_lit("procs"), columns, COLS, &(ek_ui_table_t){ .height = height });
  ek_ui_sort_t sort = ek_ui_table_sort(ui);
  if (sort.changed) {
    s->sort = sort;
    build_rows(s);
  }
  u32 at = 0;
  while (at < s->row_count && s->procs[s->cur][s->order[at]].pid != s->selected_pid) at++;
  if (s->scroll_to_selected && at < s->row_count) ek_ui_table_show_row(ui, at);
  s->scroll_to_selected = false;
  u32 first, last;
  ek_ui_table_rows(ui, s->row_count, &first, &last);
  const proc_t *procs = s->procs[s->cur];
  for (u32 r = first; r < last; r++) {
    const proc_t *p = &procs[s->order[r]];
    c8 buf[64], ub[16];
    if (ek_ui_table_row(ui, p->pid, p->pid == s->selected_pid).clicked) s->selected_pid = p->pid;
    cell(ui, fmt(buf, sizeof(buf), "{}", sp_fmt_uint(p->pid)), t->text_weak, true);
    cell(ui, user_name(s, p->uid, ub, sizeof(ub)), p->uid == s->uid_self ? t->text : t->text_weak, false);
    cell(ui, fmt(buf, sizeof(buf), "{}", sp_fmt_int(p->pri)), t->text_weak, true);
    cell(ui, fmt(buf, sizeof(buf), "{}", sp_fmt_int(p->ni)), p->ni ? t->text : t->text_weak, true);
    cell(ui, fmt_bytes(buf, sizeof(buf), (f64)p->virt), t->text_weak, true);
    cell(ui, fmt_bytes(buf, sizeof(buf), (f64)p->res), t->text, true);
    cell(ui, fmt_bytes(buf, sizeof(buf), (f64)p->shr), t->text_weak, true);
    c8 st[2] = { p->state, 0 };
    cell(ui, sp_cstr_as_str(st), state_color(t, p->state), false);
    cell(ui, fmt(buf, sizeof(buf), "{}", sp_fmt_uint(p->threads)), t->text_weak, true);
    cell(ui, fmt(buf, sizeof(buf), "{:.1}", sp_fmt_float((f64)p->cpu)), p->cpu >= 10.0f ? C_CPU : p->cpu > 0.0f ? t->text : t->text_weak, true);
    cell(ui, fmt(buf, sizeof(buf), "{:.1}", sp_fmt_float((f64)p->mem)), p->mem >= 5.0f ? C_MEM : p->mem > 0.0f ? t->text : t->text_weak, true);
    cell(ui, fmt_cpu_time(buf, sizeof(buf), p->ticks), t->text_weak, true);
    ek_ui_table_cell(ui);
    if (p->depth) {
      c8 indent[96];
      u32 n = EK_MIN(p->depth, 20u) * 2u;
      EK_MEM_SET(indent, ' ', n);
      EK_MEM_COPY(indent + n, "\xc2\xb7 ", 3); // "· " (the built-in fonts have no box drawing)
      text(ui, (sp_str_t){ .data = indent, .len = n + 3u }, 13, t->text_weak);
    }
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(p->name), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  }
  ek_ui_table_end(ui);
  // The selected process.
  u32 i = pid_find(s, s->selected_pid);
  EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 12, .align_y = EK_UI_ALIGN_CENTER, .clip = true) {
    if (i == UINT32_MAX) {
      text(ui, sp_str_lit("no process selected"), 12, t->text_weak);
    } else {
      const proc_t *p = &s->procs[s->cur][i];
      c8 b[32];
      text(ui, sp_cstr_as_str(p->name), 12, t->accent);
      text(ui, fmt(a, sizeof(a), "pid {}   {} threads   {} resident", sp_fmt_uint(p->pid), sp_fmt_uint(p->threads),
                   sp_fmt_str(fmt_bytes(b, sizeof(b), (f64)p->res))), 12, t->text_weak);
      text(ui, sp_cstr_as_str(p->cmd), 12, t->text);
    }
  }
}

static void window_processes(ek_ui_t *ui, mon_t *s) {
  ek_ui_box_t *area = area_begin(ui, "procs_area");
  if (!s->linux) {
    linux_only(ui, "The process list");
  } else {
    ek_ui_tab_bar_begin(ui, sp_str_lit("views"));
    for (u32 v = 0; v < VIEWS; v++) {
      if (ek_ui_tab(ui, sp_cstr_as_str(view_names[v]), &(ek_ui_tab_t){ .icon = view_icons[v] })) {
        if (s->view != v) s->view = v, build_rows(s);
        process_table(ui, s, area);
        ek_ui_tab_end(ui);
      }
    }
    ek_ui_tab_bar_end(ui);
  }
  ek_ui_box_end(ui);
}

static void window_cpu(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[64];
  ek_ui_box_t *area = area_begin(ui, "cpu_area");
  ek_ui_tab_bar_begin(ui, sp_str_lit("cpu_tabs"));
  if (ek_ui_tab(ui, sp_str_lit("Usage"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_STAR })) {
    EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 10, .align_y = EK_UI_ALIGN_CENTER) {
      text(ui, fmt(a, sizeof(a), "{:.1}%", sp_fmt_float((f64)s->cpu_total)), 22, t->text);
      ek_ui_spacer(ui);
      text(ui, s->ghz > 0.0f ? fmt(a, sizeof(a), "{} cores  {:.2} ghz", sp_fmt_uint(s->sys.cores), sp_fmt_float((f64)s->ghz))
                             : fmt(a, sizeof(a), "{} cores", sp_fmt_uint(s->sys.cores)), 12, t->text_weak);
    }
    plot_t *p = &s->p_cpu;
    p->series = 0;
    plot_series(p, 0, s->cpu_history, C_CPU, "cpu");
    p->unit = UNIT_PERCENT;
    p->fixed_max = 100.0f;
    plot(e, ui, s, sp_str_lit("cpu_plot"), p, fill_height(ui, area, 66.0f, 60.0f), true);
    // Every core as a column filled from the bottom, warmer as it fills; hover one for its number.
    ek_ui_space(ui, 2);
    EK_UI_BOX(ui, "cores", .width = EK_UI_GROW(), .height = EK_UI_FIXED(42), .gap = 3) {
      for (u32 c = 0; c < s->sys.cpu_count; c++) {
        f32 v = s->cpu_core[c];
        ek_color_t color = v >= 90.0f ? C_TX : v >= 60.0f ? C_DISK : C_CPU;
        c8 key[16];
        ek_ui_box_t *col = ek_ui_box_begin(ui, fmt(key, sizeof(key), "core{}", sp_fmt_uint(c)), &(ek_ui_box_desc_t){
          .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .align_y = EK_UI_ALIGN_END, .radius = 2,
          .background = t->field, .flags = EK_UI_CLICKABLE });
        EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .height = EK_UI_PERCENT(EK_CLAMP(v / 100.0f, 0.0f, 1.0f)), .radius = 2, .background = color) {}
        ek_ui_box_end(ui);
        ek_ui_tooltip(ui, ek_ui_signal(ui, col), fmt(a, sizeof(a), "cpu {}: {:.1}%", sp_fmt_uint(c), sp_fmt_float((f64)v)));
      }
    }
    ek_ui_tab_end(ui);
  }
  if (ek_ui_tab(ui, sp_str_lit("Cores"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_CUBE })) {
    // A small plot per core, in a grid that fills the tab.
    u32 cores = EK_MIN(s->sys.cpu_count, CORE_HISTORY), per_row = cores <= 16 ? 4u : cores <= 25 ? 5u : 8u;
    u32 rows = (cores + per_row - 1u) / per_row;
    f32 h = fill_height(ui, area, 12.0f, 40.0f * (f32)rows);
    f32 cell_h = EK_MAX(h / (f32)EK_MAX(rows, 1u) - 26.0f, 18.0f);
    for (u32 r = 0; r < cores; r += per_row) {
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 14) {
        for (u32 c = r; c < r + per_row; c++) {
          EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 2) {
            if (c < cores) {
              EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 6, .clip = true) {
                text(ui, fmt(a, sizeof(a), "{}", sp_fmt_uint(c)), 11, t->text_weak);
                ek_ui_spacer(ui);
                text(ui, fmt(a, sizeof(a), "{}%", sp_fmt_uint((u64)(s->cpu_core[c] + 0.5f))), 11, t->text);
              }
              plot_t *p = &s->p_core[c];
              p->series = 0;
              plot_series(p, 0, s->core_history[c], C_CPU, NULL);
              p->unit = UNIT_PERCENT;
              p->fixed_max = 100.0f;
              p->span = s->p_cpu.span; // zoomed with the Usage plot
              p->zoomed = true;
              c8 key[16];
              plot(e, ui, s, fmt(key, sizeof(key), "core{}", sp_fmt_uint(c)), p, cell_h, false);
            }
          }
        }
      }
    }
    ek_ui_tab_end(ui);
  }
  if (ek_ui_tab(ui, sp_str_lit("Pressure"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_WARNING })) {
    if (!s->linux) {
      linux_only(ui, "Pressure stall information");
    } else {
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 16, .align_y = EK_UI_ALIGN_CENTER) {
        title(ui, "cpu", C_CPU);
        text(ui, fmt(a, sizeof(a), "{:.1}%", sp_fmt_float((f64)s->psi_cpu)), 13, t->text);
        title(ui, "memory", C_MEM);
        text(ui, fmt(a, sizeof(a), "{:.1}%", sp_fmt_float((f64)s->psi_mem)), 13, t->text);
        title(ui, "io", C_DISK);
        text(ui, fmt(a, sizeof(a), "{:.1}%", sp_fmt_float((f64)s->psi_io)), 13, t->text);
        ek_ui_spacer(ui);
        text(ui, sp_str_lit("share of time some task waited (avg10)"), 11, t->text_weak);
      }
      plot_t *p = &s->p_psi;
      p->series = 0;
      plot_series(p, 0, s->psi_cpu_history, C_CPU, "cpu");
      plot_series(p, 1, s->psi_mem_history, C_MEM, "memory");
      plot_series(p, 2, s->psi_io_history, C_DISK, "io");
      p->unit = UNIT_PERCENT;
      plot(e, ui, s, sp_str_lit("psi_plot"), p, fill_height(ui, area, 12.0f, 60.0f), true);
    }
    ek_ui_tab_end(ui);
  }
  ek_ui_tab_bar_end(ui);
  ek_ui_box_end(ui);
}

static void window_memory(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  const ek_system_t *sys = &s->sys;
  c8 a[64], b[32], c[32];
  u64 used = sys->memory_total - EK_MIN(sys->memory_available, sys->memory_total);
  f64 total = (f64)EK_MAX(sys->memory_total, 1u);
  ek_ui_box_t *area = area_begin(ui, "mem_area");
  ek_ui_tab_bar_begin(ui, sp_str_lit("mem_tabs"));
  if (ek_ui_tab(ui, sp_str_lit("Usage"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_SQUARE })) {
    EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .align_y = EK_UI_ALIGN_CENTER) {
      text(ui, fmt(a, sizeof(a), "{}%", sp_fmt_uint((u64)((f64)used / total * 100.0 + 0.5))), 22, t->text);
      ek_ui_spacer(ui);
      text(ui, fmt(a, sizeof(a), "{} of {}", sp_fmt_str(fmt_bytes(b, sizeof(b), (f64)used)), sp_fmt_str(fmt_bytes(c, sizeof(c), total))), 12,
           t->text_weak);
    }
    // Used, then cache, along one track.
    EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .height = EK_UI_FIXED(6), .radius = 3, .background = t->field, .gap = 2) {
      EK_UI_BOX(ui, "", .width = EK_UI_PERCENT((f32)((f64)used / total)), .height = EK_UI_GROW(), .radius = 3, .background = C_MEM) {}
      EK_UI_BOX(ui, "", .width = EK_UI_PERCENT((f32)EK_MIN((f64)sys->memory_cached / total, 1.0 - (f64)used / total)), .height = EK_UI_GROW(),
                .radius = 3, .background = C_CACHE) {}
    }
    EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 16) {
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 3) {
        key_value(ui, sp_str_lit("used"), fmt_bytes(a, sizeof(a), (f64)used));
        key_value(ui, sp_str_lit("cache"), fmt_bytes(a, sizeof(a), (f64)sys->memory_cached));
      }
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 3) {
        key_value(ui, sp_str_lit("available"), fmt_bytes(a, sizeof(a), (f64)sys->memory_available));
        key_value(ui, sp_str_lit("swap"), fmt(a, sizeof(a), "{} / {}", sp_fmt_str(fmt_bytes(b, sizeof(b), (f64)sys->swap_used)),
                                              sp_fmt_str(fmt_bytes(c, sizeof(c), (f64)sys->swap_total))));
      }
    }
    plot_t *p = &s->p_mem;
    p->series = 0;
    plot_series(p, 0, s->mem_history, C_MEM, "used");
    p->unit = UNIT_PERCENT;
    p->fixed_max = 100.0f;
    plot(e, ui, s, sp_str_lit("mem_plot"), p, fill_height(ui, area, 12.0f, 50.0f), true);
    ek_ui_tab_end(ui);
  }
  if (ek_ui_tab(ui, sp_str_lit("Top"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_ARROW_UP })) {
    if (!s->linux) {
      linux_only(ui, "Memory by process");
    } else {
      // The biggest resident sets, an insertion into twelve places.
      enum { TOP = 24 };
      u32 top[TOP], n = 0;
      u32 fits = (u32)(fill_height(ui, area, 12.0f, 22.0f) / 22.0f); // rows of 22 px
      const proc_t *procs = s->procs[s->cur];
      for (u32 i = 0; i < s->proc_count[s->cur]; i++) {
        u32 at = n < TOP ? n++ : TOP;
        while (at > 0 && procs[top[at - 1u]].res < procs[i].res) {
          if (at < TOP) top[at] = top[at - 1u];
          at--;
        }
        if (at < TOP) top[at] = i;
      }
      f64 biggest = n ? (f64)EK_MAX(procs[top[0]].res, 1u) : 1.0;
      for (u32 k = 0; k < EK_MIN(n, fits); k++) {
        const proc_t *p = &procs[top[k]];
        EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 10, .align_y = EK_UI_ALIGN_CENTER) {
          ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(p->name), &(ek_ui_text_style_t){ .size = 12 },
                         &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(120), .flags = EK_UI_NO_WRAP, .clip = true });
          bar(ui, (f32)((f64)p->res / biggest), C_MEM, 5);
          ek_ui_text_box(ui, (sp_str_t){0}, fmt_bytes(a, sizeof(a), (f64)p->res), &(ek_ui_text_style_t){ .size = 12, .align = EK_ALIGN_END },
                         &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(48), .flags = EK_UI_NO_WRAP });
        }
      }
    }
    ek_ui_tab_end(ui);
  }
  ek_ui_tab_bar_end(ui);
  ek_ui_box_end(ui);
}

static void window_network(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[64], b[32];
  ek_ui_box_t *area = area_begin(ui, "net_area");
  if (!s->linux) {
    linux_only(ui, "Network rates");
  } else {
    EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 14, .align_y = EK_UI_ALIGN_CENTER) {
      text(ui, fmt_rate(a, sizeof(a), (f64)(s->rx_rate + s->tx_rate)), 22, t->text);
      title(ui, "rx", C_RX);
      text(ui, fmt_rate(a, sizeof(a), (f64)s->rx_rate), 12, t->text);
      title(ui, "tx", C_TX);
      text(ui, fmt_rate(a, sizeof(a), (f64)s->tx_rate), 12, t->text);
    }
    plot_t *p = &s->p_net;
    p->series = 0;
    plot_series(p, 0, s->rx_history, C_RX, "rx");
    plot_series(p, 1, s->tx_history, C_TX, "tx");
    p->unit = UNIT_RATE;
    p->step = true;
    plot(e, ui, s, sp_str_lit("net_plot"), p, fill_height(ui, area, 30.0f, 50.0f), true);
    text(ui, fmt(a, sizeof(a), "{}   {} since boot", sp_fmt_cstr(s->net_name[0] ? s->net_name : "no interface"),
                 sp_fmt_str(fmt_bytes(b, sizeof(b), (f64)s->net_total))), 12, t->text_weak);
  }
  ek_ui_box_end(ui);
}

static void window_disks(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[64];
  ek_ui_box_t *area = area_begin(ui, "disk_area");
  if (!s->linux) {
    linux_only(ui, "Disk rates and mounts");
  } else {
    EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 14, .align_y = EK_UI_ALIGN_CENTER) {
      text(ui, fmt_rate(a, sizeof(a), (f64)(s->read_rate + s->write_rate)), 22, t->text);
      title(ui, "read", C_CACHE);
      text(ui, fmt_rate(a, sizeof(a), (f64)s->read_rate), 12, t->text);
      title(ui, "write", C_DISK);
      text(ui, fmt_rate(a, sizeof(a), (f64)s->write_rate), 12, t->text);
    }
    plot_t *p = &s->p_disk;
    p->series = 0;
    plot_series(p, 0, s->read_history, C_CACHE, "read");
    plot_series(p, 1, s->write_history, C_DISK, "write");
    p->unit = UNIT_RATE;
    p->step = true;
    plot(e, ui, s, sp_str_lit("disk_plot"), p, fill_height(ui, area, 26.0f + 20.0f * (f32)s->mount_count, 50.0f), true);
    for (u32 m = 0; m < s->mount_count; m++) {
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
        ek_ui_icon(ui, EK_UI_ICON_FOLDER, 12, t->text_weak);
        text(ui, sp_cstr_as_str(s->mounts[m].path), 13, t->text);
        ek_ui_spacer(ui);
        text(ui, sp_cstr_as_str(s->mounts[m].device), 12, t->text_weak);
        text(ui, sp_cstr_as_str(s->mounts[m].type), 12, t->accent);
      }
    }
  }
  ek_ui_box_end(ui);
}

static void window_system(ek_t *e, ek_ui_t *ui, mon_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  c8 a[64], b[32];
  ek_stats_t st = ek_stats(e);
  EK_UI_BOX(ui, "sys_area", .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(10), .gap = 4) {
    text(ui, sp_str_lit("machine"), 12, t->accent);
    key_value(ui, sp_str_lit("host"), sp_cstr_as_str(s->sys.host[0] ? s->sys.host : "?"));
    key_value(ui, sp_str_lit("os"), sp_cstr_as_str(s->sys.os[0] ? s->sys.os : "?"));
    key_value(ui, sp_str_lit("uptime"), fmt_uptime(a, sizeof(a), s->sys.uptime));
    key_value(ui, sp_str_lit("cores"), fmt(a, sizeof(a), "{}", sp_fmt_uint(s->sys.cores)));
    key_value(ui, sp_str_lit("memory"), fmt_bytes(a, sizeof(a), (f64)s->sys.memory_total));
    if (s->linux) {
      key_value(ui, sp_str_lit("load"), fmt(a, sizeof(a), "{:.2}  {:.2}  {:.2}", sp_fmt_float((f64)s->load[0]), sp_fmt_float((f64)s->load[1]),
                                            sp_fmt_float((f64)s->load[2])));
      key_value(ui, sp_str_lit("processes"), fmt(a, sizeof(a), "{}", sp_fmt_uint(s->proc_count[s->cur])));
    }
    ek_ui_space(ui, 10);
    text(ui, sp_str_lit("engine"), 12, t->accent);
    key_value(ui, sp_str_lit("frame rate"), fmt(a, sizeof(a), "{:.1} fps{}", sp_fmt_float((f64)ek_fps(e)), sp_fmt_cstr(s->idle ? " (idle)" : "")));
    // The last second's worst frame, and the frame times: drops show as spikes.
    f32 worst = 0.0f;
    for (u32 i = 0; i < EK_MIN(s->frame_count, 60u); i++) worst = EK_MAX(worst, s->frame_ms[(s->frame_head + HISTORY - 1u - i) % HISTORY]);
    key_value(ui, sp_str_lit("worst frame"), fmt(a, sizeof(a), "{:.1} ms", sp_fmt_float((f64)worst)));
    plot_t *p = &s->p_frame;
    p->series = 0;
    plot_series(p, 0, s->frame_ms, worst > 20.0f ? C_TX : C_LOAD, "frame");
    p->unit = UNIT_MS;
    p->ring_head = &s->frame_head;
    p->ring_count = &s->frame_count;
    p->ring_hz = EK_MAX(ek_fps(e), 1.0f);
    plot(e, ui, s, sp_str_lit("frame_plot"), p, 60, true);
    key_value(ui, sp_str_lit("game"), fmt(a, sizeof(a), "{:.2} ms", sp_fmt_float((f64)st.game_ms)));
    key_value(ui, sp_str_lit("ui"), fmt(a, sizeof(a), "{:.2} ms", sp_fmt_float((f64)st.ui_ms)));
    key_value(ui, sp_str_lit("sampling"), fmt(a, sizeof(a), "{} ms", sp_fmt_uint((u64)s->sample_ms)));
    key_value(ui, sp_str_lit("ui boxes"), fmt(a, sizeof(a), "{}", sp_fmt_uint(st.ui_boxes)));
    key_value(ui, sp_str_lit("sprites"), fmt(a, sizeof(a), "{}", sp_fmt_uint(st.sprites)));
    key_value(ui, sp_str_lit("draw calls"), fmt(a, sizeof(a), "{}", sp_fmt_uint(st.batches)));
    key_value(ui, sp_str_lit("lanes"), fmt(a, sizeof(a), "{}", sp_fmt_uint(st.lanes)));
    key_value(ui, sp_str_lit("memory"), fmt_bytes(a, sizeof(a), (f64)s->sys.process_memory));
    key_value(ui, sp_str_lit("cpu"), fmt(a, sizeof(a), "{:.1}%", sp_fmt_float((f64)s->engine_cpu)));
    (void)b;
  }
}

// ---------------------------------------------------------------------------

// Keys typed (layout-independent: "q" is q on AZERTY too) and the arrows,
// unless the search field has the keyboard.
static void keys(ek_t *e, mon_t *s) {
  if (s->editing) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) s->filter[0] = 0, build_rows(s);
    return;
  }
  sp_str_t typed = ek_text_input(e);
  for (u32 i = 0; i < typed.len; i++) {
    c8 c = typed.data[i];
    if (c == 'q') ek_quit(e);
    if (c == 't') s->tree = !s->tree, build_rows(s);
    if (c == 'p') s->paused = !s->paused;
    if (c == '/') s->focus_filter = true;
  }
  if (ek_key_pressed(e, EK_KEY_ESCAPE) && s->filter[0]) s->filter[0] = 0, build_rows(s);
  s32 move = 0;
  if (ek_key_repeated(e, EK_KEY_UP)) move = -1;
  if (ek_key_repeated(e, EK_KEY_DOWN)) move = 1;
  if (ek_key_repeated(e, EK_KEY_PAGE_UP)) move = -20;
  if (ek_key_repeated(e, EK_KEY_PAGE_DOWN)) move = 20;
  if (ek_key_pressed(e, EK_KEY_HOME)) move = -(s32)PROCS;
  if (ek_key_pressed(e, EK_KEY_END)) move = (s32)PROCS;
  if (!move || !s->row_count) return;
  s32 at = 0;
  while (at < (s32)s->row_count && s->procs[s->cur][s->order[at]].pid != s->selected_pid) at++;
  if (at == (s32)s->row_count) at = move > 0 ? -1 : (s32)s->row_count;
  at = EK_CLAMP(at + move, 0, (s32)s->row_count - 1);
  s->selected_pid = s->procs[s->cur][s->order[at]].pid;
  s->scroll_to_selected = true;
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "pulse - ek 20 system monitor", .width = 1440, .height = 900, .resizable = true })) {
    return NULL;
  }
  mon_t *s = EK_PUSH(ek_arena(e), mon_t);
  s->theme = pulse_theme(e);
  s->rate_choice = 2; // 5 Hz
  s->hz = rates[s->rate_choice];
  for (u32 w = 0; w < WINDOWS; w++) s->show[w] = true;
  // Linux: /proc is there and has text (Wine shows a Windows build the host's /proc, empty).
  ek_temp_t tmp = ek_scratch_begin(NULL);
  sp_str_t self;
  s->linux = ek_fs_available(e) && read_text(e, tmp.arena, "/proc/self/status", &self) && self.len > 0;
  if (s->linux) {
    s32 uid = sp_str_find(self, sp_str_lit("\nUid:"));
    if (uid >= 0) {
      u32 i = (u32)uid + 5u;
      s->uid_self = (u32)next_u64(self, &i);
    }
    // The page size: AT_PAGESZ (6) in the auxiliary vector, pairs of u64 (type, value).
    s->page_size = 4096;
    sp_str_t auxv;
    if (read_text(e, tmp.arena, "/proc/self/auxv", &auxv)) {
      for (u32 i = 0; i + 16u <= auxv.len; i += 16u) {
        u64 pair[2];
        EK_MEM_COPY(pair, auxv.data + i, 16);
        if (pair[0] == 6u && pair[1]) s->page_size = pair[1];
      }
    }
    read_users(e, s, tmp.arena);
    read_disks(e, s, tmp.arena);
    read_mounts(e, s, tmp.arena);
  }
  ek_temp_end(tmp);
  // The windows' arrangement from the last run.
  ek_save_set_app(e, "ek", "20_system_monitor");
  s->layout_load = ek_save_read(e, "ui_windows");
  sample(e, s); // the baseline: usage and rates need two samples
  build_rows(s);
  s->until_sample = 1.0f / s->hz;
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  mon_t *s = state;
  // Pace frames to the display's refresh rate. Vsync alone dropped frames on
  // NVIDIA under XWayland (present blocking unevenly, 30-47 ms spikes, even in
  // sample 05); pacing on the CPU at the display's rate kept every frame under
  // 20 ms. Checked every couple of seconds: the window may move to another monitor.
  if (ek_frame_index(e) % 120u == 0u || ek_monitors_changed(e)) {
    f32 hz = ek_monitor(e, ek_window_monitor(e)).refresh;
    ek_frame_set_target(e, hz > 1.0f ? hz : 60.0f);
  }
  if (!s->idle && ek_frame_index(e) > 0) { // the last frame didn't sleep waiting for input: its time is real
    s->frame_ms[s->frame_head] = ek_frame_dt(e) * 1000.0f;
    s->frame_head = (s->frame_head + 1u) % HISTORY;
    s->frame_count = EK_MIN(s->frame_count + 1u, HISTORY);
  }
  s->hz = rates[EK_MIN(s->rate_choice, 3u)];
  s->until_sample -= ek_frame_dt(e);
  if (s->until_sample <= 0.0f) {
    s->until_sample += 1.0f / s->hz;
    if (s->until_sample < 0.0f) s->until_sample = 1.0f / s->hz;
    if (!s->paused) {
      sample(e, s);
      build_rows(s);
      if (!s->selected_pid && s->row_count) s->selected_pid = s->procs[s->cur][s->order[0]].pid;
    }
  }
  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  s->ui = ui;
  if (s->layout_load.v && ek_request_status(e, s->layout_load) != EK_REQUEST_PENDING) {
    ek_temp_t tmp = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = {0};
    if (ek_request_take(e, s->layout_load, tmp.arena, &bytes) == EK_OK) {
      ek_ui_windows_load(ui, (sp_str_t){ (const c8 *)bytes.data, (u32)bytes.len });
    }
    ek_temp_end(tmp);
    s->layout_load = (ek_request_t){0};
  }
  ek_ui_set_theme(ui, &s->theme);
  keys(e, s);
  ek_clear(e, EK_COLOR(0x09, 0x0c, 0x12, 255));
  EK_UI_BOX(ui, "app", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
    menus(e, ui, s);
    toolbar(e, ui, s);
    cards(e, ui, s);
    ek_ui_dockspace(ui, sp_str_lit("main"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW(), .padding = EK_UI_PAD(6) });
    status_bar(e, ui, s);
  }
  // The first layout: cpu, memory and network over the processes, the system on the left.
  if (!s->layout_load.v && ek_ui_dockspace_empty(ui, sp_str_lit("main"))) {
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Processes"), (sp_str_t){0}, EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("CPU"), sp_str_lit("Processes"), EK_UI_DOCK_TOP, 0.42f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Memory"), sp_str_lit("CPU"), EK_UI_DOCK_RIGHT, 0.58f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Network"), sp_str_lit("Memory"), EK_UI_DOCK_RIGHT, 0.5f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Disks"), sp_str_lit("Network"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("System"), (sp_str_t){0}, EK_UI_DOCK_LEFT, 0.17f);
  }
  EK_UI_WINDOW(ui, "Processes", .open = &s->show[W_PROCESSES], .icon = EK_UI_ICON_CONSOLE, .no_scroll = true) window_processes(ui, s);
  EK_UI_WINDOW(ui, "CPU", .open = &s->show[W_CPU], .icon = EK_UI_ICON_GEAR, .no_scroll = true) window_cpu(e, ui, s);
  EK_UI_WINDOW(ui, "Memory", .open = &s->show[W_MEMORY], .icon = EK_UI_ICON_SQUARE, .no_scroll = true) window_memory(e, ui, s);
  EK_UI_WINDOW(ui, "Network", .open = &s->show[W_NETWORK], .icon = EK_UI_ICON_ARROW_DOWN, .no_scroll = true) window_network(e, ui, s);
  EK_UI_WINDOW(ui, "Disks", .open = &s->show[W_DISKS], .icon = EK_UI_ICON_FOLDER, .no_scroll = true) window_disks(e, ui, s);
  EK_UI_WINDOW(ui, "System", .open = &s->show[W_SYSTEM], .icon = EK_UI_ICON_INFO) window_system(e, ui, s);
  if (ek_ui_modal_begin(ui, sp_str_lit("About pulse"), 420)) {
    ek_ui_heading(ui, sp_str_lit("pulse"));
    ek_ui_text_weak(ui, sp_str_lit("A system monitor built with ek's UI. The clock, memory and cpu times come from the engine on "
                                   "every desktop (ek_date_now, ek_system); processes, load, pressure, network and disks are read "
                                   "from /proc on Linux. Drag a window's tab to rearrange the panels: the layout is saved."));
    EK_UI_ROW(ui, .width = EK_UI_GROW()) {
      ek_ui_spacer(ui);
      if (ek_ui_button_accent(ui, sp_str_lit("Close")).clicked) ek_ui_popup_close(ui);
    }
    ek_ui_modal_end(ui);
  }
  ek_draw_end(e);
  // Idle: wait for input or the next sample instead of drawing 60 frames a
  // second of numbers that change 5 times. Input, and half a second after it
  // (hover and press animations), runs at the full rate.
  if (ek_events(e).count) s->active_until = ek_time(e) + 0.5;
  s->idle = ek_time(e) > s->active_until;
  ek_frame_wait_events(e, s->idle ? EK_MAX(s->until_sample, 0.001f) : 0.0f);
}

// The arrangement for next time (the write lands before the engine exits).
void ek_game_shutdown(ek_t *e, void *state) {
  mon_t *s = state;
  if (!s || !s->ui) return;
  ek_temp_t tmp = ek_scratch_begin(NULL);
  sp_str_t text_out = ek_ui_windows_save(s->ui, tmp.arena);
  ek_request_free(e, ek_save_write(e, "ui_windows", text_out.data, text_out.len));
  ek_temp_end(tmp);
}
