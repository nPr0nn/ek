// Windows: the OS side of the platform (time, threads, waits, memory, files,
// libraries, environment, logging, the entry point). The window lives in
// ek_platform_win32_window.c.
//
// Windows 10 1607 or later. Every string crossing the API is UTF-16 there and
// UTF-8 here: ek_win32_wide and ek_win32_utf8 convert. Built without a C
// runtime's startup code (see ek_win32_nocrt.c): ek_win32_entry is the
// process entry point, and the C library functions the compiler calls
// (memcpy, memset) come from ucrtbase.dll.

#include <shlobj.h>
#include <psapi.h>

#define EK_WIN32_PATH_MAX 32768u

// Windows 10 1803; missing from some SDKs (Wine's among them).
#if !defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
  #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif // the longest path Windows accepts, in UTF-16 units
#define EK_WIN32_CLIPBOARD_MAX EK_MB(64)

typedef struct ek_win32_window ek_win32_window_t;

typedef struct ek_win32_pads ek_win32_pads_t; // ek_platform_win32_pads.c

struct ek_platform {
  ek_arena_t *arena;
  ek_event_queue_t events;
  ek_window_state_t window;  // kept current by the window code
  ek_win32_window_t *win;    // NULL until a window opens
  ek_arena_t *clipboard;     // scratch for clipboard conversions
  sp_str_t env;              // the environment at startup, UTF-8: "NAME=value\0NAME=value\0"
  sp_str_t *argv;            // after the program name, UTF-8
  u32 argc;
  sp_str_t exe_dir;          // UTF-8, no trailing separator
  ek_win32_pads_t *pads;     // NULL until the first poll
  ek_io_t io;                // saves and data requests (ek_platform_io.c)
  ek_audio_device_t audio;   // the sound device (ek_platform_audio.c)
  ek_audio_device_t audio_in; // the input (a microphone)
};

// ---------------------------------------------------------------------------
// UTF-8 <-> UTF-16. Invalid input becomes U+FFFD, as Windows itself does.

// A null-terminated UTF-16 copy of s, from arena.
static wchar_t *ek_win32_wide(ek_arena_t *arena, sp_str_t s) {
  int len = s.len ? MultiByteToWideChar(CP_UTF8, 0, s.data, (int)s.len, NULL, 0) : 0;
  wchar_t *out = ek_arena_push(arena, ((u64)len + 1) * sizeof(wchar_t), _Alignof(wchar_t));
  if (len) MultiByteToWideChar(CP_UTF8, 0, s.data, (int)s.len, out, len);
  out[len] = 0;
  return out;
}

// A UTF-8 copy of len UTF-16 units (len < 0: up to the terminator), from arena.
static sp_str_t ek_win32_utf8(ek_arena_t *arena, const wchar_t *w, int len) {
  if (len < 0) len = lstrlenW(w);
  int n = len ? WideCharToMultiByte(CP_UTF8, 0, w, len, NULL, 0, NULL, NULL) : 0;
  c8 *out = ek_arena_push(arena, (u64)n + 1, 1);
  if (n) WideCharToMultiByte(CP_UTF8, 0, w, len, out, n, NULL, NULL);
  out[n] = '\0';
  return (sp_str_t){ .data = out, .len = (u32)n };
}

// Into a fixed buffer, for short strings on paths that can't allocate
// (library names, logging). False when it doesn't fit.
static bool ek_win32_wide_buf(wchar_t *out, u32 cap, sp_str_t s) {
  int len = s.len ? MultiByteToWideChar(CP_UTF8, 0, s.data, (int)s.len, NULL, 0) : 0;
  if (len < 0 || (u32)len + 1 > cap) return false;
  if (len) MultiByteToWideChar(CP_UTF8, 0, s.data, (int)s.len, out, len);
  out[len] = 0;
  return true;
}

// ---------------------------------------------------------------------------
ek_events_t ek_platform_events(ek_platform_t *p) {
  return ek_event_queue_events(&p->events);
}

// ---------------------------------------------------------------------------
// Time. The performance counter is invariant and monotonic on every machine
// Windows 10 supports.
u64 ek_platform_time_ns(void) {
  LARGE_INTEGER freq, now;
  QueryPerformanceFrequency(&freq); // constant, and cheap to read
  QueryPerformanceCounter(&now);
  u64 f = (u64)freq.QuadPart, t = (u64)now.QuadPart;
  return t / f * 1000000000ull + t % f * 1000000000ull / f; // no overflow for centuries of uptime
}

// A high-resolution waitable timer sleeps to the microsecond; Sleep() rounds
// to the scheduler tick (up to 15.6 ms) and is the fallback.
bool ek_platform_frame_driven(void) {
  return false;
}
u64 ek_platform_frame_time_ns(ek_platform_t *p) {
  (void)p;
  return ek_platform_time_ns();
}

void ek_platform_sleep_ns(u64 ns) {
  HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (timer) {
    LARGE_INTEGER due = { .QuadPart = -(LONGLONG)((ns + 99) / 100) }; // relative, in 100 ns units
    if (SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(timer, INFINITE);
    CloseHandle(timer);
    return;
  }
  Sleep((DWORD)EK_MIN((ns + 999999ull) / 1000000ull, (u64)INFINITE - 1));
}

// ---------------------------------------------------------------------------
// Environment and arguments: copied to UTF-8 once at startup, so lookups
// return strings that live as long as the process, as on Linux.

static bool ek_win32_name_equal(sp_str_t a, sp_str_t b) {
  if (a.len != b.len) return false;
  for (u32 i = 0; i < a.len; i++) {
    c8 x = a.data[i], y = b.data[i];
    if (x >= 'a' && x <= 'z') x = (c8)(x - 32);
    if (y >= 'a' && y <= 'z') y = (c8)(y - 32);
    if (x != y) return false; // Windows names are case-insensitive
  }
  return true;
}

sp_str_t ek_platform_env(ek_platform_t *p, const c8 *name) {
  sp_str_t want = sp_cstr_as_str(name);
  u32 i = 0;
  while (i < p->env.len) {
    u32 start = i;
    while (i < p->env.len && p->env.data[i]) i++;
    sp_str_t entry = { .data = p->env.data + start, .len = i - start };
    i++; // the terminator
    // Entries like "=C:=C:\dir" (per-drive directories) start with '='.
    u32 eq = 1;
    while (eq < entry.len && entry.data[eq] != '=') eq++;
    if (eq >= entry.len) continue;
    if (ek_win32_name_equal((sp_str_t){ .data = entry.data, .len = eq }, want)) {
      return (sp_str_t){ .data = entry.data + eq + 1, .len = entry.len - eq - 1 };
    }
  }
  return (sp_str_t){0};
}

u32 ek_platform_arg_count(ek_platform_t *p) {
  return p->argc;
}

sp_str_t ek_platform_arg(ek_platform_t *p, u32 index) {
  return index < p->argc ? p->argv[index] : (sp_str_t){0};
}

// ---------------------------------------------------------------------------
// Threads and waits

u32 ek_platform_core_count(void) {
  DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  return n > 0 ? (u32)n : 1;
}

// ---------------------------------------------------------------------------
// The machine: the clock and the system's state.

static s64 ek_win32_filetime(FILETIME ft) { // 100 ns units
  return (s64)(((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
}

bool ek_platform_date_now(ek_date_t *out) {
  *out = (ek_date_t){0};
  FILETIME now, local_ft;
  SYSTEMTIME utc, local;
  GetSystemTimePreciseAsFileTime(&now);
  if (!FileTimeToSystemTime(&now, &utc) || !SystemTimeToTzSpecificLocalTime(NULL, &utc, &local) ||
      !SystemTimeToFileTime(&local, &local_ft)) {
    return false;
  }
  s64 t = ek_win32_filetime(now);
  *out = (ek_date_t){
    .year = local.wYear, .month = local.wMonth, .day = local.wDay, .weekday = local.wDayOfWeek,
    .hour = local.wHour, .minute = local.wMinute, .second = local.wSecond, .millisecond = local.wMilliseconds,
    // Rounded to minutes: the SYSTEMTIME round trip drops the sub-millisecond part.
    .utc_offset = (s32)((ek_win32_filetime(local_ft) - t + (t < 0 ? 0 : 300000000)) / 600000000),
    .unix_ms = (t - 116444736000000000ll) / 10000, // FILETIME counts from 1601
  };
  return true;
}

// ntdll's per-core times (SystemProcessorPerformanceInformation), loaded at
// call time: the documented APIs only give the total.
typedef struct {
  LARGE_INTEGER idle, kernel, user, dpc, interrupt; // kernel includes idle, dpc and interrupt
  ULONG interrupts;
} ek_win32_cpu_times_t;
typedef LONG(WINAPI ek_win32_query_system_fn)(ULONG klass, void *info, ULONG size, ULONG *got);
typedef LONG(WINAPI ek_win32_get_version_fn)(OSVERSIONINFOW *info);

static void ek_win32_utf8_buf(c8 *out, u32 cap, const wchar_t *w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
  out[n > 0 ? (u32)n - 1u : 0u] = 0;
}

bool ek_platform_system(ek_platform_t *p, ek_arena_t *arena, ek_system_t *out) {
  (void)p;
  EK_MEM_ZERO(out, sizeof(*out));
  out->cores = ek_platform_core_count();
  ek_temp_t t = ek_temp_begin(arena);

  wchar_t name[64];
  DWORD name_len = EK_ARRAY_COUNT(name);
  if (GetComputerNameExW(ComputerNameDnsHostname, name, &name_len)) ek_win32_utf8_buf(out->host, sizeof(out->host), name);

  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  ek_win32_get_version_fn *get_version =
    ntdll ? (ek_win32_get_version_fn *)(uintptr_t)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
  OSVERSIONINFOW version = { .dwOSVersionInfoSize = sizeof(version) };
  if (get_version && get_version(&version) == 0) {
    // The struct is zeroed and one byte is held back: the text ends in a null.
    sp_fmt_buf(out->os, sizeof(out->os) - 1u, "Windows {}.{}.{}", sp_fmt_uint(version.dwMajorVersion),
               sp_fmt_uint(version.dwMinorVersion), sp_fmt_uint(version.dwBuildNumber));
  }
  out->uptime = (f64)GetTickCount64() * 1e-3;

  MEMORYSTATUSEX mem = { .dwLength = sizeof(mem) };
  if (GlobalMemoryStatusEx(&mem)) {
    out->memory_total = mem.ullTotalPhys;
    out->memory_available = mem.ullAvailPhys;
    // The page file's share of the commit limit, and of what is committed.
    out->swap_total = mem.ullTotalPageFile > mem.ullTotalPhys ? mem.ullTotalPageFile - mem.ullTotalPhys : 0;
    u64 committed = mem.ullTotalPageFile - mem.ullAvailPageFile, in_ram = mem.ullTotalPhys - mem.ullAvailPhys;
    out->swap_used = EK_MIN(committed > in_ram ? committed - in_ram : 0, out->swap_total);
  }
  PERFORMANCE_INFORMATION perf = { .cb = sizeof(perf) };
  if (GetPerformanceInfo(&perf, sizeof(perf))) out->memory_cached = (u64)perf.SystemCache * perf.PageSize;

  const f64 unit = 1e-7; // FILETIME and LARGE_INTEGER times are 100 ns
  FILETIME kernel, user, created, exited;
  ek_win32_query_system_fn *query =
    ntdll ? (ek_win32_query_system_fn *)(uintptr_t)GetProcAddress(ntdll, "NtQuerySystemInformation") : NULL;
  ek_win32_cpu_times_t *cpus = EK_PUSH_ARRAY(arena, ek_win32_cpu_times_t, EK_SYSTEM_CPUS);
  ULONG got = 0;
  if (query && query(8 /* SystemProcessorPerformanceInformation */, cpus,
                     (ULONG)(sizeof(*cpus) * EK_SYSTEM_CPUS), &got) == 0) {
    out->cpu_count = (u32)EK_MIN(got / sizeof(*cpus), EK_SYSTEM_CPUS); // the calling thread's processor group
    for (u32 c = 0; c < out->cpu_count; c++) {
      out->cpus[c] = (ek_cpu_time_t){ .busy = (f64)(cpus[c].kernel.QuadPart - cpus[c].idle.QuadPart + cpus[c].user.QuadPart) * unit,
                                      .idle = (f64)cpus[c].idle.QuadPart * unit };
      // The total is the cores' sum (GetSystemTimes would do, but Wine's SDK doesn't declare it).
      out->cpu.busy += out->cpus[c].busy;
      out->cpu.idle += out->cpus[c].idle;
    }
  }

  PROCESS_MEMORY_COUNTERS pmc = { .cb = sizeof(pmc) };
  if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) out->process_memory = pmc.WorkingSetSize;
  if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
    out->process_cpu = (f64)(ek_win32_filetime(kernel) + ek_win32_filetime(user)) * unit;
  }
  ek_temp_end(t);
  out->available = out->memory_total > 0;
  return out->available;
}

static DWORD WINAPI ek_win32_thread_main(LPVOID arg) {
  ek_thread_t *thread = arg;
  if (thread->name[0]) {
    wchar_t name[EK_ARRAY_COUNT(thread->name)];
    if (ek_win32_wide_buf(name, EK_ARRAY_COUNT(name), sp_cstr_as_str(thread->name))) {
      SetThreadDescription(GetCurrentThread(), name);
    }
  }
  thread->fn(thread->arg);
  return 0;
}

bool ek_platform_thread_start(ek_thread_t *thread, ek_thread_fn_t *fn, void *arg, const c8 *name) {
  *thread = (ek_thread_t){ .fn = fn, .arg = arg };
  sp_str_t n = sp_cstr_as_str(name ? name : "");
  u32 len = EK_MIN(n.len, (u32)sizeof(thread->name) - 1);
  if (len) sp_mem_copy(thread->name, n.data, len);

  // Stack size 0: the executable's own, which the build commits in full (we
  // have no stack probes; see build.c).
  HANDLE handle = CreateThread(NULL, 0, ek_win32_thread_main, thread, 0, NULL);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "platform", "could not start thread {} (error {})", sp_fmt_cstr(thread->name),
           sp_fmt_uint(GetLastError()));
    return false;
  }
  thread->os = (u64)(uintptr_t)handle;
  return true;
}

void ek_platform_thread_yields(void) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

u64 ek_platform_thread_ran_ns(void) {
  FILETIME born, gone, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &born, &gone, &kernel, &user)) return 0;
  return (((u64)kernel.dwHighDateTime << 32 | kernel.dwLowDateTime) + ((u64)user.dwHighDateTime << 32 | user.dwLowDateTime)) * 100ull;
}

void ek_platform_thread_join(ek_thread_t *thread) {
  if (!thread->os) return;
  HANDLE handle = (HANDLE)(uintptr_t)thread->os;
  WaitForSingleObject(handle, INFINITE);
  CloseHandle(handle);
  thread->os = 0;
}

void ek_platform_wait(u32 *addr, u32 expected) {
  WaitOnAddress(addr, &expected, sizeof(expected), INFINITE);
}

void ek_platform_wait_for(u32 *addr, u32 expected, u64 timeout_ns) {
  WaitOnAddress(addr, &expected, sizeof(expected), (DWORD)EK_MIN((timeout_ns + 999999ull) / 1000000ull, 0xFFFFFFFEull));
}

void ek_platform_wake_all(u32 *addr) {
  WakeByAddressAll(addr);
}

// ---------------------------------------------------------------------------
// Virtual memory. Never executable: nothing here hands out code pages.
void *ek_platform_vm_reserve(u64 size) {
  return VirtualAlloc(NULL, (SIZE_T)size, MEM_RESERVE, PAGE_NOACCESS);
}

u64 ek_platform_vm_reserve_limit(void) {
  return UINT64_MAX; // 128 TB of user address space on 64-bit Windows 10
}

bool ek_platform_vm_commit(void *ptr, u64 size) {
  return VirtualAlloc(ptr, (SIZE_T)size, MEM_COMMIT, PAGE_READWRITE) != NULL;
}

void ek_platform_vm_decommit(void *ptr, u64 size) {
  VirtualFree(ptr, (SIZE_T)size, MEM_DECOMMIT); // reads as zero if committed again
}

void ek_platform_vm_release(void *ptr, u64 size) {
  (void)size; // Windows releases a whole reservation by its base
  VirtualFree(ptr, 0, MEM_RELEASE);
}

// ---------------------------------------------------------------------------
// Libraries. The search skips the working directory (no DLL planting): the
// executable's directory, System32 and directories added on purpose only.
void *ek_platform_library_open(const c8 *name) {
  wchar_t wide[MAX_PATH];
  sp_str_t s = sp_cstr_as_str(name);
  if (!ek_win32_wide_buf(wide, MAX_PATH, s)) return NULL;
  bool is_path = false;
  for (u32 i = 0; i < MAX_PATH && wide[i]; i++) {
    if (wide[i] == L'/') { wide[i] = L'\\'; is_path = true; }
    else if (wide[i] == L'\\' || wide[i] == L':') is_path = true;
  }
  return (void *)LoadLibraryExW(wide, NULL, is_path ? 0u : LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}

void *ek_platform_library_symbol(void *library, const c8 *name) {
  return (void *)(uintptr_t)GetProcAddress((HMODULE)library, name);
}

void ek_platform_library_close(void *library) {
  FreeLibrary((HMODULE)library);
}

// ---------------------------------------------------------------------------
// Log. A console gets UTF-16 (WriteConsoleW shows UTF-8 right whatever the
// console's code page); a file or pipe gets the UTF-8 bytes. With a debugger
// attached, lines go to its output too.
void ek_platform_log_write(ek_log_level_t level, sp_str_t line) {
  (void)level;
  HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
  bool console = false;
  DWORD mode = 0;
  if (out && out != INVALID_HANDLE_VALUE) console = GetConsoleMode(out, &mode) != 0;
  bool debugger = IsDebuggerPresent() != 0;
  if (!console && !debugger) {
    if (!out || out == INVALID_HANDLE_VALUE) return;
    u64 done = 0;
    while (done < line.len) {
      DWORD n = 0;
      DWORD chunk = (DWORD)EK_MIN(line.len - done, (u64)(1u << 30));
      if (!WriteFile(out, line.data + done, chunk, &n, NULL) || n == 0) return;
      done += n;
    }
    return;
  }
  // Convert in pieces through a stack buffer: logging can't allocate. Cuts
  // fall on UTF-8 character boundaries.
  wchar_t wide[1024];
  u32 at = 0;
  while (at < line.len) {
    u32 take = EK_MIN(line.len - at, 1000u);
    while (take > 0 && at + take < line.len && ((u8)line.data[at + take] & 0xC0) == 0x80) take--;
    if (take == 0) take = EK_MIN(line.len - at, 1000u);
    int n = MultiByteToWideChar(CP_UTF8, 0, line.data + at, (int)take, wide, 1023);
    if (n <= 0) return;
    if (console) {
      DWORD written = 0;
      WriteConsoleW(out, wide, (DWORD)n, &written, NULL);
    }
    if (debugger) {
      wide[n] = 0;
      OutputDebugStringW(wide);
    }
    at += take;
  }
}

// ---------------------------------------------------------------------------
// shortcut: blocking read on the calling thread; move to overlapped requests
// on the IO timeline when assets stream.
// Opens path for reading; INVALID_HANDLE_VALUE and *err on failure.
static HANDLE ek_win32_open_read(const wchar_t *path, ek_err_t *err) {
  HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
  if (file == INVALID_HANDLE_VALUE) {
    DWORD e = GetLastError();
    *err = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? EK_ERR_NOT_FOUND : EK_ERR_IO;
  }
  return file;
}

// Reads all of an open file into arena and closes it.
static ek_err_t ek_win32_read_all(ek_arena_t *arena, HANDLE file, sp_mem_slice_t *out) {
  LARGE_INTEGER size = {0};
  if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
    CloseHandle(file);
    return EK_ERR_IO;
  }
  u64 total = (u64)size.QuadPart;
  ek_temp_t undo = ek_temp_begin(arena);
  u8 *data = ek_arena_push(arena, total, 16);
  u64 got = 0;
  while (got < total) {
    DWORD n = 0;
    DWORD chunk = (DWORD)EK_MIN(total - got, (u64)(1u << 30));
    if (!ReadFile(file, data + got, chunk, &n, NULL) || n == 0) break;
    got += n;
  }
  CloseHandle(file);
  if (got != total) {
    ek_temp_end(undo);
    return EK_ERR_IO;
  }
  *out = (sp_mem_slice_t){ .data = data, .len = total };
  return EK_OK;
}

ek_err_t ek_platform_read_data(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  if ((u64)p->exe_dir.len + 1 + path.len > EK_WIN32_PATH_MAX - 8) return EK_ERR_NOT_FOUND;

  ek_temp_t scratch = ek_temp_begin(arena); // the caller's: the IO thread reads data too
  c8 *joined = ek_arena_push(arena, (u64)p->exe_dir.len + 1 + path.len, 1);
  sp_mem_copy(joined, p->exe_dir.data, p->exe_dir.len);
  joined[p->exe_dir.len] = '\\';
  for (u32 i = 0; i < path.len; i++) joined[p->exe_dir.len + 1 + i] = path.data[i] == '/' ? '\\' : path.data[i];
  wchar_t *wide = ek_win32_wide(arena, (sp_str_t){ .data = joined, .len = p->exe_dir.len + 1 + path.len });
  ek_err_t err = EK_OK;
  HANDLE file = ek_win32_open_read(wide, &err);
  ek_temp_end(scratch);
  if (file == INVALID_HANDLE_VALUE) return err;
  return ek_win32_read_all(arena, file, out);
}

ek_err_t ek_platform_file_read(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out) {
  (void)p;
  *out = (sp_mem_slice_t){0};
  if (!path.len) return EK_ERR_NOT_FOUND;
  ek_temp_t scratch = ek_temp_begin(arena);
  ek_err_t err = EK_OK;
  HANDLE file = ek_win32_open_read(ek_win32_wide(arena, path), &err);
  ek_temp_end(scratch);
  if (file == INVALID_HANDLE_VALUE) return err;
  return ek_win32_read_all(arena, file, out);
}

ek_err_t ek_platform_file_create(ek_platform_t *p, ek_file_t *file, sp_str_t path) {
  *file = (ek_file_t){0};
  if (!path.len) return EK_ERR_NOT_FOUND;
  ek_temp_t scratch = ek_temp_begin(p->arena);
  HANDLE h = CreateFileW(ek_win32_wide(p->arena, path), GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  ek_temp_end(scratch);
  if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_PATH_NOT_FOUND ? EK_ERR_NOT_FOUND : EK_ERR_IO;
  file->os = (u64)(uintptr_t)h;
  return EK_OK;
}

ek_err_t ek_platform_file_write(ek_file_t *file, sp_mem_slice_t data) {
  if (!file->os) return EK_ERR_IO;
  HANDLE h = (HANDLE)(uintptr_t)file->os;
  u64 done = 0;
  while (done < data.len) {
    DWORD n = 0;
    DWORD chunk = (DWORD)EK_MIN(data.len - done, (u64)(1u << 30));
    if (!WriteFile(h, data.data + done, chunk, &n, NULL) || n == 0) return EK_ERR_IO;
    done += n;
  }
  return EK_OK;
}

void ek_platform_file_close(ek_file_t *file) {
  if (!file->os) return;
  CloseHandle((HANDLE)(uintptr_t)file->os);
  file->os = 0;
}

// ---------------------------------------------------------------------------
// The file system (ek_fs_*, saves). Paths take '/' or '\'; Windows turns '/'
// into '\' itself. Temporaries go to the caller's arena.

static ek_err_t ek_win32_error(DWORD e) {
  switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_DRIVE: return EK_ERR_NOT_FOUND;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_WRITE_PROTECT:
      return EK_ERR_DENIED;
    case ERROR_INVALID_NAME: case ERROR_FILENAME_EXCED_RANGE: case ERROR_DIRECTORY: return EK_ERR_INVALID_ARGUMENT;
    default: return EK_ERR_IO;
  }
}

// FILETIME (100 ns since 1601) as seconds since 1970, and sub-second nanoseconds.
static s64 ek_win32_unix_time(FILETIME t) {
  u64 ticks = (u64)t.dwHighDateTime << 32 | t.dwLowDateTime;
  return (s64)(ticks / 10000000ull) - 11644473600ll;
}

static u32 ek_win32_unix_ns(FILETIME t) {
  u64 ticks = (u64)t.dwHighDateTime << 32 | t.dwLowDateTime;
  return (u32)((ticks % 10000000ull) * 100ull);
}

ek_err_t ek_platform_file_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out) {
  (void)p;
  *out = (ek_file_info_t){0};
  if (!path.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_temp_begin(arena);
  WIN32_FILE_ATTRIBUTE_DATA data;
  BOOL ok = GetFileAttributesExW(ek_win32_wide(arena, path), GetFileExInfoStandard, &data);
  DWORD e = GetLastError();
  ek_temp_end(t);
  if (!ok) return ek_win32_error(e);
  bool dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  bool symlink = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  sp_str_t name = ek_path_name(path);
  bool hidden = (data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0 || (name.len > 0 && name.data[0] == '.');
  *out = (ek_file_info_t){ .name = name, .is_dir = dir, .is_symlink = symlink, .is_hidden = hidden,
                           .size = dir ? 0u : (u64)data.nFileSizeHigh << 32 | data.nFileSizeLow,
                           .modified = ek_win32_unix_time(data.ftLastWriteTime),
                           .modified_ns = ek_win32_unix_ns(data.ftLastWriteTime) };
  return EK_OK;
}

ek_err_t ek_platform_data_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out) {
  *out = (ek_file_info_t){0};
  if (!p || !path.len || (u64)p->exe_dir.len + 1 + path.len > EK_WIN32_PATH_MAX - 8) return EK_ERR_NOT_FOUND;
  ek_temp_t t = ek_temp_begin(arena);
  c8 *joined = ek_arena_push(arena, (u64)p->exe_dir.len + 1 + path.len, 1);
  sp_mem_copy(joined, p->exe_dir.data, p->exe_dir.len);
  joined[p->exe_dir.len] = '\\';
  for (u32 i = 0; i < path.len; i++) joined[p->exe_dir.len + 1 + i] = path.data[i] == '/' ? '\\' : path.data[i];
  ek_err_t err = ek_platform_file_info(p, arena, (sp_str_t){ .data = joined, .len = p->exe_dir.len + 1 + path.len }, out);
  ek_temp_end(t);
  return err;
}

ek_err_t ek_platform_file_write_atomic(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t data) {
  (void)p;
  sp_str_t name = ek_path_name(path), parent = ek_path_parent(path);
  if (!name.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_temp_begin(arena);
  // .<name>.<pid>-<time>.tmp next to it: same volume, so the move is a rename.
  c8 tmp_name[512];
  sp_io_mem_writer_t w;
  sp_io_mem_writer_from_buffer(&w, tmp_name, sizeof(tmp_name));
  sp_fmt_io(&w.base, ".{}.{}-{}.tmp", sp_fmt_str(name), sp_fmt_uint(GetCurrentProcessId()),
            sp_fmt_uint(ek_platform_time_ns()));
  sp_str_t tmp = ek_path_join(arena, parent, (sp_str_t){ .data = tmp_name, .len = (u32)w.pos });
  wchar_t *wtmp = ek_win32_wide(arena, tmp);
  wchar_t *wdst = ek_win32_wide(arena, path);

  ek_err_t err = EK_OK;
  HANDLE h = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    err = ek_win32_error(GetLastError());
    ek_temp_end(t);
    return err;
  }
  u64 done = 0;
  while (done < data.len && err == EK_OK) {
    DWORD wrote = 0;
    DWORD chunk = (DWORD)EK_MIN(data.len - done, (u64)(1u << 30));
    if (!WriteFile(h, data.data + done, chunk, &wrote, NULL) || wrote == 0) err = ek_win32_error(GetLastError());
    done += wrote;
  }
  if (err == EK_OK && !FlushFileBuffers(h)) err = ek_win32_error(GetLastError());
  CloseHandle(h);
  // MOVEFILE_WRITE_THROUGH: returns once the rename is on the disk.
  if (err == EK_OK && !MoveFileExW(wtmp, wdst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    err = ek_win32_error(GetLastError());
  }
  if (err != EK_OK) DeleteFileW(wtmp);
  ek_temp_end(t);
  return err;
}

ek_err_t ek_platform_file_delete(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  if (!path.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_temp_begin(arena);
  wchar_t *w = ek_win32_wide(arena, path);
  DWORD attrs = GetFileAttributesW(w);
  BOOL ok = attrs != INVALID_FILE_ATTRIBUTES &&
            ((attrs & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(w) : DeleteFileW(w));
  DWORD e = GetLastError();
  ek_temp_end(t);
  return ok ? EK_OK : ek_win32_error(e);
}

ek_err_t ek_platform_file_rename(ek_platform_t *p, ek_arena_t *arena, sp_str_t from, sp_str_t to) {
  (void)p;
  if (!from.len || !to.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_temp_begin(arena);
  BOOL ok = MoveFileExW(ek_win32_wide(arena, from), ek_win32_wide(arena, to), MOVEFILE_REPLACE_EXISTING);
  DWORD e = GetLastError();
  ek_temp_end(t);
  return ok ? EK_OK : ek_win32_error(e);
}

ek_err_t ek_platform_dir_create(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  if (!path.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_temp_begin(arena);
  ek_err_t err = EK_OK;
  // Each parent in turn, then the directory itself.
  for (u32 i = ek_path_root_len(path); i <= path.len && err == EK_OK; i++) {
    if (i < path.len && path.data[i] != '/' && path.data[i] != '\\') continue;
    if (i == 0) continue;
    if (!CreateDirectoryW(ek_win32_wide(arena, (sp_str_t){ .data = path.data, .len = i }), NULL)) {
      DWORD e = GetLastError();
      if (e != ERROR_ALREADY_EXISTS) err = ek_win32_error(e);
    }
  }
  if (err == EK_OK) {
    DWORD attrs = GetFileAttributesW(ek_win32_wide(arena, path));
    if (attrs == INVALID_FILE_ATTRIBUTES) err = ek_win32_error(GetLastError());
    else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) err = EK_ERR_INVALID_ARGUMENT; // a file is in the way
  }
  ek_temp_end(t);
  return err;
}

ek_err_t ek_platform_dir_list(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t **out, u32 *count) {
  (void)p;
  *out = NULL;
  *count = 0;
  if (!path.len) return EK_ERR_INVALID_ARGUMENT;
  wchar_t *pattern = ek_win32_wide(arena, ek_path_join(arena, path, sp_str_lit("*")));
  // Count, then fill: the array stays contiguous in the arena.
  u32 total = 0;
  for (u32 pass = 0; pass < 2; pass++) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
      DWORD e = GetLastError();
      return e == ERROR_FILE_NOT_FOUND ? EK_OK : ek_win32_error(e); // FILE_NOT_FOUND: empty
    }
    ek_file_info_t *list = pass ? EK_PUSH_ARRAY(arena, ek_file_info_t, total ? total : 1u) : NULL;
    u32 n = 0;
    do {
      if (fd.cFileName[0] == L'.' && (!fd.cFileName[1] || (fd.cFileName[1] == L'.' && !fd.cFileName[2]))) continue;
      if (!pass) {
        total++;
        continue;
      }
      if (n == total) break;
      bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
      bool symlink = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
      sp_str_t ename = ek_win32_utf8(arena, fd.cFileName, -1);
      bool hidden = (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0 || (ename.len > 0 && ename.data[0] == '.');
      list[n++] = (ek_file_info_t){ .name = ename, .is_dir = dir, .is_symlink = symlink, .is_hidden = hidden,
                                    .size = dir ? 0u : (u64)fd.nFileSizeHigh << 32 | fd.nFileSizeLow,
                                    .modified = ek_win32_unix_time(fd.ftLastWriteTime) };
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    if (pass) {
      *out = list;
      *count = n;
    }
  }
  return EK_OK;
}

ek_err_t ek_platform_working_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t *out) {
  (void)p;
  *out = (sp_str_t){0};
  DWORD len = GetCurrentDirectoryW(0, NULL);
  if (!len) return ek_win32_error(GetLastError());
  ek_temp_t t = ek_temp_begin(arena);
  wchar_t *w = EK_PUSH_ARRAY(arena, wchar_t, len);
  DWORD got = GetCurrentDirectoryW(len, w);
  if (!got || got >= len) {
    ek_temp_end(t);
    return EK_ERR_IO;
  }
  // The UTF-8 copy lands after the UTF-16 scratch; the scratch stays (a few hundred bytes).
  *out = ek_win32_utf8(arena, w, (int)got);
  return EK_OK;
}

// FOLDERID_RoamingAppData, spelled here so we need no uuid library.
static const GUID ek_win32_roaming_app_data = { 0x3EB685DB, 0x65F9, 0x4CF6, { 0xA0, 0x3A, 0xE3, 0xEF, 0x65, 0x72, 0x9F, 0x3D } };

ek_err_t ek_platform_user_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t org, sp_str_t app, sp_str_t *out) {
  *out = (sp_str_t){0};
  wchar_t *w = NULL;
  if (SHGetKnownFolderPath(&ek_win32_roaming_app_data, KF_FLAG_CREATE, NULL, &w) != S_OK || !w) {
    if (w) CoTaskMemFree(w);
    return EK_ERR_NOT_FOUND;
  }
  sp_str_t base = ek_win32_utf8(arena, w, -1);
  CoTaskMemFree(w);
  sp_str_t dir = org.len ? ek_path_join(arena, base, org) : base;
  dir = ek_path_join(arena, dir, app);
  ek_err_t err = ek_platform_dir_create(p, arena, dir);
  if (err == EK_OK) *out = dir;
  return err;
}

// FOLDERID_Profile, _Desktop, _Documents, _Downloads, _Music, _Pictures, _Videos (knownfolders.h).
static const GUID ek_win32_known_dirs[EK_DIR_COUNT] = {
  { 0x5E6C858F, 0x0E22, 0x4760, { 0x9A, 0xFE, 0xEA, 0x33, 0x17, 0xB6, 0x71, 0x73 } },
  { 0xB4BFCC3A, 0xDB2C, 0x424C, { 0xB0, 0x29, 0x7F, 0xE9, 0x9A, 0x87, 0xC6, 0x41 } },
  { 0xFDD39AD0, 0x238F, 0x46AF, { 0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7 } },
  { 0x374DE290, 0x123F, 0x4565, { 0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B } },
  { 0x4BD8D571, 0x6D19, 0x48D3, { 0xBE, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0E, 0x43 } },
  { 0x33E28130, 0x4E1E, 0x4676, { 0x83, 0x5A, 0x98, 0x39, 0x5C, 0x3B, 0xC3, 0xBB } },
  { 0x18989B1D, 0x99B5, 0x455B, { 0x84, 0x1C, 0xAB, 0x7C, 0x74, 0xE4, 0xDD, 0xFC } },
};

ek_err_t ek_platform_known_dir(ek_platform_t *p, ek_arena_t *arena, ek_known_dir_t dir, sp_str_t *out) {
  (void)p;
  *out = (sp_str_t){0};
  if ((u32)dir >= EK_DIR_COUNT) return EK_ERR_INVALID_ARGUMENT;
  wchar_t *w = NULL;
  if (SHGetKnownFolderPath(&ek_win32_known_dirs[dir], 0, NULL, &w) != S_OK || !w) {
    if (w) CoTaskMemFree(w);
    return EK_ERR_NOT_FOUND;
  }
  *out = ek_win32_utf8(arena, w, -1);
  CoTaskMemFree(w);
  return EK_OK;
}

ek_err_t ek_platform_file_trash(ek_platform_t *p, ek_arena_t *arena, sp_str_t path) {
  (void)p;
  if (!path.len) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t t = ek_temp_begin(arena);
  int wlen = MultiByteToWideChar(CP_UTF8, 0, path.data, (int)path.len, NULL, 0);
  if (wlen <= 0) { ek_temp_end(t); return EK_ERR_INVALID_ARGUMENT; }
  wchar_t *w = EK_PUSH_ARRAY(arena, wchar_t, (u64)wlen + 2u);
  MultiByteToWideChar(CP_UTF8, 0, path.data, (int)path.len, w, wlen);
  for (int i = 0; i < wlen; i++) if (w[i] == L'/') w[i] = L'\\';
  w[wlen] = 0;
  w[wlen + 1] = 0; // SHFileOperationW requires a double-null-terminated list
  SHFILEOPSTRUCTW op = {
    .wFunc = FO_DELETE,
    .pFrom = w,
    .fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT,
  };
  int res = SHFileOperationW(&op);
  ek_temp_end(t);
  return res == 0 && !op.fAnyOperationsAborted ? EK_OK : EK_ERR_IO;
}

ek_err_t ek_platform_volumes(ek_platform_t *p, ek_arena_t *arena, ek_volume_info_t **out, u32 *count) {
  (void)p;
  *out = NULL;
  *count = 0;
  wchar_t buf[512];
  DWORD len = GetLogicalDriveStringsW((DWORD)EK_ARRAY_COUNT(buf) - 1u, buf);
  if (!len || len >= EK_ARRAY_COUNT(buf)) return EK_OK;
  ek_volume_info_t tmp[32];
  u32 n = 0;
  for (wchar_t *cur = buf; *cur && n < EK_ARRAY_COUNT(tmp);) {
    u32 dlen = 0;
    while (cur[dlen]) dlen++;
    ULARGE_INTEGER avail = {0}, total = {0}, total_free = {0};
    if (GetDiskFreeSpaceExW(cur, &avail, &total, &total_free) && total.QuadPart > 0) {
      wchar_t vname[128] = {0};
      GetVolumeInformationW(cur, vname, (DWORD)EK_ARRAY_COUNT(vname), NULL, NULL, NULL, NULL, 0);
      sp_str_t pstr = ek_win32_utf8(arena, cur, (int)dlen);
      sp_str_t lstr = vname[0] ? ek_win32_utf8(arena, vname, -1) : pstr;
      tmp[n++] = (ek_volume_info_t){ .path = pstr, .label = lstr, .total = total.QuadPart, .free = avail.QuadPart };
    }
    cur += dlen + 1;
  }
  if (n) {
    ek_volume_info_t *list = EK_PUSH_ARRAY(arena, ek_volume_info_t, n);
    EK_MEM_COPY(list, tmp, (u64)n * sizeof(ek_volume_info_t));
    *out = list;
    *count = n;
  }
  return EK_OK;
}

#if !defined(EK_BASE_ONLY)
// ---------------------------------------------------------------------------
// IO requests: on the IO thread (ek_platform_io.c).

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
// Process setup, shared by the engine's entry and the tests'.

#if !defined(EK_BASE_ONLY) || defined(EK_WIN32_NOCRT) // programs with our entry point (not tools with a C runtime)
// Release builds are GUI programs (no console window of their own). Started
// from a console, they log to it; with stderr redirected, to the file.
static void ek_win32_attach_console(void) {
  HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
  if (err && err != INVALID_HANDLE_VALUE) return; // a console program, or redirected
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
  HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
  if (con != INVALID_HANDLE_VALUE) SetStdHandle(STD_ERROR_HANDLE, con);
}

static void ek_win32_process_init(void) {
  // DLLs load from the executable's directory and System32, never the
  // working directory.
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  // No "the program can't find a disk" or GPF dialogs from inside drivers.
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
  ek_win32_attach_console();
}
#endif

#if defined(EK_BASE_ONLY)

#if defined(EK_WIN32_NOCRT)
// Tests bring their own main. (Tools built with a C runtime have its startup and their own main(argc, argv).)
int main(void);

void ek_win32_entry(void);
void ek_win32_entry(void) {
  ek_win32_process_init();
  ExitProcess((UINT)main());
}
#endif

#else

static ek_platform_t *ek_win32_create(void) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_arena_t *clipboard = ek_arena_create(EK_WIN32_CLIPBOARD_MAX * 3 + EK_MB(1)); // UTF-16 and UTF-8 copies
  if (!arena || !clipboard) {
    if (arena) ek_arena_destroy(arena);
    if (clipboard) ek_arena_destroy(clipboard);
    return NULL;
  }
  ek_platform_t *p = EK_PUSH(arena, ek_platform_t);
  p->arena = arena;
  p->clipboard = clipboard;
  p->io.p = p;

  // The environment, once.
  wchar_t *block = GetEnvironmentStringsW();
  if (block) {
    const wchar_t *end = block;
    while (end[0] || end[1]) end++; // the block ends with two terminators
    p->env = ek_win32_utf8(arena, block, (int)(end - block + 1));
    FreeEnvironmentStringsW(block);
  }

  // Arguments after the program name.
  int argc = 0;
  wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv) {
    if (argc > 1) {
      p->argc = (u32)(argc - 1);
      p->argv = EK_PUSH_ARRAY(arena, sp_str_t, p->argc);
      for (u32 i = 0; i < p->argc; i++) p->argv[i] = ek_win32_utf8(arena, argv[i + 1], -1);
    }
    LocalFree(argv);
  }

  // Packaged data sits next to the executable. The UTF-16 path is scratch
  // in the clipboard arena, empty at this point.
  ek_temp_t temp = ek_temp_begin(clipboard);
  wchar_t *path = EK_PUSH_ARRAY(clipboard, wchar_t, EK_WIN32_PATH_MAX);
  DWORD n = GetModuleFileNameW(NULL, path, EK_WIN32_PATH_MAX);
  u32 len = n > 0 && n < EK_WIN32_PATH_MAX ? (u32)n : 0;
  while (len > 0 && path[len - 1] != L'\\' && path[len - 1] != L'/') len--;
  if (len > 0) len--; // drop the separator
  p->exe_dir = len ? ek_win32_utf8(arena, path, (int)len) : (sp_str_t){0};
  if (n > 0 && n < EK_WIN32_PATH_MAX) { // saves go under the executable's name unless the game names itself
    sp_str_t exe = ek_win32_utf8(clipboard, path, (int)n);
    ek_io_set_name(p->io.default_app, sizeof(p->io.default_app), &p->io.default_app_len, ek_path_stem(exe));
  }
  ek_temp_end(temp);
  if (!p->exe_dir.len) {
    EK_LOG(EK_LOG_WARN, "platform", "could not find the executable's directory; reading data from the working directory");
    p->exe_dir = sp_cstr_as_str(".");
  }
  return p;
}

static void ek_win32_pads_close(ek_platform_t *p); // ek_platform_win32_pads.c

void ek_win32_entry(void);
void ek_win32_entry(void) {
  ek_win32_process_init();
  ek_platform_t *p = ek_win32_create();
  if (!p) ExitProcess(1);

  int status = 1;
  ek_t *e = ek_engine_init(p);
  if (e) {
    while (ek_engine_frame(e)) {}
    status = ek_engine_shutdown(e);
  }

  ek_win32_pads_close(p);
  ek_platform_window_close(p);
  ek_arena_destroy(p->clipboard);
  ek_arena_destroy(p->arena);
  ExitProcess((UINT)status);
}

#endif
