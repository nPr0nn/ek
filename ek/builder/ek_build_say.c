// What the builder says: messages, the loading bar, and help when something
// isn't found. All on standard error, so a program's own output stays clean.
//
// Unity fragment of ek_build.c.

#define EK_BUILD_BAR_AFTER 0.08 // seconds before the bar shows: builds with nothing to do don't flash one
#define EK_BUILD_BAR_EVERY 0.1
#define EK_BUILD_QUIET_FOR 10.0 // without a terminal: a sign of life this often

static void ek_build_put(sp_str_t text) {
  sp_io_write_str(sp_io_get_std_err(), text, SP_NULLPTR);
}

static f64 ek_build_seconds(sp_tm_point_t since) {
  return (f64)sp_tm_point_diff(sp_tm_now_point(), since) * 1e-9;
}

// "12 ms", "3.4 s", "1 min 5 s"
static sp_str_t ek_build_time(ek_build_t *b, f64 seconds) {
  if (seconds < 1.0) return EK_F(b, "{} ms", sp_fmt_uint((u64)(seconds * 1e3)));
  if (seconds < 60.0) return EK_F(b, "{}.{} s", sp_fmt_uint((u64)seconds), sp_fmt_uint((u64)(seconds * 10.0) % 10u));
  return EK_F(b, "{} min {} s", sp_fmt_uint((u64)seconds / 60u), sp_fmt_uint((u64)seconds % 60u));
}

static void ek_build_bar_clear(ek_build_t *b) {
  if (!b->bar_shown) return;
  ek_build_put(EK_S("\r\x1b[K"));
  b->bar_shown = false;
}

void ek_build_say(ek_build_t *b, ek_build_tone_t tone, sp_str_t text) {
  const c8 *const colors[] = { [EK_BUILD_PLAIN] = "", [EK_BUILD_GOOD] = "\x1b[32m", [EK_BUILD_BAD] = "\x1b[31m", [EK_BUILD_DIM] = "\x1b[2m" };
  ek_build_bar_clear(b);
  bool color = b->color && tone != EK_BUILD_PLAIN;
  ek_build_put(EK_F(b, "{}{}{}{}\n", EK_CSTR(color ? colors[tone] : ""), EK_CSTR(tone == EK_BUILD_BAD ? "error: " : ""), EK_STR(text), EK_CSTR(color ? "\x1b[0m" : "")));
  b->said = sp_tm_now_point();
}

// --- the bar ---

#if defined(SP_WIN32)
static u32 ek_build_columns(void) {
  CONSOLE_SCREEN_BUFFER_INFO info;
  return GetConsoleScreenBufferInfo(GetStdHandle(STD_ERROR_HANDLE), &info) ? (u32)(info.srWindow.Right - info.srWindow.Left + 1) : 80u;
}
#else
#include <sys/ioctl.h>
static u32 ek_build_columns(void) {
  struct winsize size = {0};
  return ioctl(2, TIOCGWINSZ, &size) == 0 && size.ws_col ? size.ws_col : 80u;
}
#endif

// [=======>            ]  34/137  12.4 s  compile ek/ek_engine.c
// Without a terminal, a line every now and then instead.
static void ek_build_bar(ek_build_t *b, sp_tm_point_t start) {
  f64 seconds = ek_build_seconds(start);
  if (b->live ? (seconds < EK_BUILD_BAR_AFTER || (b->bar_shown && ek_build_seconds(b->bar_drawn) < EK_BUILD_BAR_EVERY))
              : ek_build_seconds(b->said) < EK_BUILD_QUIET_FOR) return;
  u32 done = 0, total = (u32)sp_da_size(b->jobs_list);
  sp_str_t now = {0};
  sp_da_for(b->jobs_list, i) {
    const ek_build_job_t *s = &b->jobs_list[i];
    done += s->state != EK_STEP_WAITING && s->state != EK_STEP_RUNNING;
    if (s->state == EK_STEP_RUNNING) now = EK_F(b, "{}{}{} {}", EK_STR(now), EK_CSTR(now.len ? ", " : ""), EK_CSTR(s->verb), EK_STR(s->label));
  }
  if (!b->live) {
    ek_build_say(b, EK_BUILD_DIM, EK_F(b, "  {}/{}  {}  {}", sp_fmt_uint(done), sp_fmt_uint(total), EK_STR(ek_build_time(b, seconds)), EK_STR(now)));
    return;
  }
  c8 bar[21];
  u32 full = total ? done * 20u / total : 20u;
  for (u32 i = 0; i < 20; i++) bar[i] = i < full ? '=' : i == full ? '>' : ' ';
  sp_str_t line = EK_F(b, "[{}]  {}/{}  {}  {}", EK_STR(((sp_str_t){ bar, 20 })), sp_fmt_uint(done), sp_fmt_uint(total), EK_STR(ek_build_time(b, seconds)), EK_STR(now));
  u32 columns = ek_build_columns();
  if (line.len >= columns) line = sp_str_sub(line, 0, (s32)columns - 1);
  ek_build_put(EK_F(b, "\r{}\x1b[K", EK_STR(line)));
  b->bar_shown = true;
  b->bar_drawn = sp_tm_now_point();
}

// --- Ctrl+C ---

// The terminal sends it to the whole group, so the steps (or the program being run) end by themselves: the builder
// stays to say so. A handler can only reach a global.
#if defined(SP_WIN32)
static bool ek_build_interrupted(void) { return false; }
static void ek_build_catch_interrupt(bool on) { (void)on; }
#else
#include <signal.h>
static volatile sig_atomic_t ek_build_interrupts;
static void ek_build_on_interrupt(int number) {
  (void)number;
  ek_build_interrupts = 1;
}
static bool ek_build_interrupted(void) { return ek_build_interrupts != 0; }
static void ek_build_catch_interrupt(bool on) {
  if (on) ek_build_interrupts = 0;
  signal(SIGINT, on ? ek_build_on_interrupt : SIG_DFL);
}
#endif

// How a program that didn't end with 0 ended.
static sp_str_t ek_build_ending(ek_build_t *b, s32 code) {
  if (code == 127) return EK_S("couldn't be started");
  switch (code - 128) {
    case 2: return EK_S("was stopped (Ctrl+C)");
    case 4: return EK_S("crashed: illegal instruction");
    case 6: return EK_S("crashed: it called abort, or an assertion failed");
    case 7: return EK_S("crashed: bus error");
    case 8: return EK_S("crashed: arithmetic error (a division by zero?)");
    case 9: return EK_S("was killed");
    case 11: return EK_S("crashed: segmentation fault");
    case 15: return EK_S("was terminated");
    default: return EK_F(b, "ended with exit code {}", sp_fmt_int(code));
  }
}

// --- not found ---

static c8 ek_build_lower(c8 c) { return c >= 'A' && c <= 'Z' ? (c8)(c + 32) : c; }

// Letters to add, drop, change or swap to get from one to the other.
static u32 ek_build_distance(sp_str_t a, sp_str_t b) {
  u32 row[3][64];
  if (a.len > 62 || b.len > 62) return 64;
  for (u32 k = 0; k <= b.len; k++) row[0][k] = k;
  for (u32 i = 1; i <= a.len; i++) {
    u32 *now = row[i % 3], *last = row[(i + 2) % 3], *before = row[(i + 1) % 3];
    now[0] = i;
    for (u32 k = 1; k <= b.len; k++) {
      c8 x = ek_build_lower(a.data[i - 1]), y = ek_build_lower(b.data[k - 1]);
      u32 best = last[k - 1] + (x != y);
      if (last[k] + 1 < best) best = last[k] + 1;
      if (now[k - 1] + 1 < best) best = now[k - 1] + 1;
      if (i > 1 && k > 1 && x == ek_build_lower(b.data[k - 2]) && ek_build_lower(a.data[i - 2]) == y && before[k - 2] + 1 < best) best = before[k - 2] + 1;
      now[k] = best;
    }
  }
  return row[a.len % 3][b.len];
}

static bool ek_build_alike(sp_str_t word, sp_str_t name) {
  if (word.len >= 2 && sp_str_contains(name, word)) return true;
  return ek_build_distance(word, name) <= (word.len < 4 ? 1u : word.len < 8 ? 2u : 3u);
}

static void ek_build_guess(ek_build_strs_t *guesses, sp_str_t word, sp_str_t name) {
  sp_da_for(*guesses, i) if (sp_str_equal((*guesses)[i], name)) return;
  if (sp_da_size(*guesses) < 6 && ek_build_alike(word, name)) sp_da_push(*guesses, name);
}

static sp_str_t ek_build_did_you_mean(ek_build_t *b, ek_build_strs_t guesses) {
  sp_str_t text = {0};
  sp_da_for(guesses, i) {
    const c8 *between = !i ? "" : i + 1 == sp_da_size(guesses) ? " or " : ", ";
    text = EK_F(b, "{}{}{}", EK_STR(text), EK_CSTR(between), EK_STR(guesses[i]));
  }
  return text.len ? EK_F(b, "  did you mean {}?", EK_STR(text)) : text;
}

// commands: the word came first on the command line, so it may have been meant as one.
static void ek_build_say_unknown(ek_build_t *b, sp_str_t word, bool commands) {
  ek_build_strs_t guesses = ek_build_list(b);
  if (commands) {
    const c8 *const own[] = { "run", "test", "list", "clean", "help" };
    for (u32 i = 0; i < sizeof(own) / sizeof(own[0]); i++) ek_build_guess(&guesses, word, sp_cstr_as_str(own[i]));
    sp_da_for(b->commands, i) ek_build_guess(&guesses, word, sp_cstr_as_str(b->commands[i].name));
  }
  sp_da_for(b->programs, i) {
    ek_build_guess(&guesses, word, sp_cstr_as_str(b->programs[i]->name));
    if (b->programs[i]->group) ek_build_guess(&guesses, word, sp_cstr_as_str(b->programs[i]->group));
  }
  EK_ERROR(b, "there is no {}program called {}", EK_CSTR(commands ? "command or " : ""), EK_STR(word));
  sp_str_t hint = ek_build_did_you_mean(b, guesses);
  if (hint.len) EK_SAY(b, "{}", EK_STR(hint));
  EK_SAY(b, "  ./{} list shows the programs, ./{} help the commands", EK_STR(b->me), EK_STR(b->me));
}

static void ek_build_say_option(ek_build_t *b, sp_str_t word) {
  const c8 *const own[] = { "-verification", "-release", "-tsan", "-linux", "-windows", "-web", "-x64", "-arm64", "-cc", "-ci", "-force", "-no-open", "-port", "-j", "-v" };
  ek_build_strs_t guesses = ek_build_list(b);
  for (u32 i = 0; i < sizeof(own) / sizeof(own[0]); i++) ek_build_guess(&guesses, word, sp_cstr_as_str(own[i]));
  sp_da_for(b->flags, i) ek_build_guess(&guesses, word, sp_cstr_as_str(b->flags[i].name));
  EK_ERROR(b, "there is no option called {}", EK_STR(word));
  sp_str_t hint = ek_build_did_you_mean(b, guesses);
  if (hint.len) EK_SAY(b, "{}", EK_STR(hint));
  EK_SAY(b, "  ./{} help shows the options", EK_STR(b->me));
}

// --- tools ---

static bool ek_build_on_path(ek_build_t *b, sp_str_t tool) {
  const c8 *ext = ek_build_host() == EK_BUILD_WINDOWS && !sp_str_ends_with(tool, EK_S(".exe")) ? ".exe" : "";
  if (sp_str_find_c8(tool, '/') >= 0 || sp_str_find_c8(tool, '\\') >= 0) return ek_build_has_file(tool);
  sp_da(sp_str_t) dirs = sp_str_split_c8(b->mem, sp_os_env_get(EK_S("PATH")), ek_build_host() == EK_BUILD_WINDOWS ? ';' : ':');
  sp_da_for(dirs, i) if (dirs[i].len && ek_build_has_file(EK_F(b, "{}/{}{}", EK_STR(dirs[i]), EK_STR(tool), EK_CSTR(ext)))) return true;
  return false;
}

bool ek_build_need(ek_build_t *b, const c8 *tool, const c8 *hint) {
  if (ek_build_on_path(b, sp_cstr_as_str(tool))) return true;
  EK_ERROR(b, "this build needs {}, which isn't installed (or isn't on PATH)", EK_CSTR(tool));
  if (hint) EK_SAY(b, "  {}", EK_CSTR(hint));
  return false;
}
