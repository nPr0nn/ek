// The command line: options, commands, and rebuilding itself.
//
// Unity fragment of ek_build.c.

ek_build_target_t ek_build_target(const ek_build_t *b) { return b->target; }
ek_build_mode_t ek_build_mode(const ek_build_t *b) { return b->mode; }
ek_build_arch_t ek_build_arch(const ek_build_t *b) { return b->arch; }
const c8 *ek_build_cc(const ek_build_t *b) { return ek_build_cstr((ek_build_t *)b, b->cc); }

ek_build_arch_t ek_build_host_arch(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
  return EK_BUILD_ARM64;
#else
  return EK_BUILD_X64;
#endif
}

ek_build_target_t ek_build_host(void) {
#if defined(SP_WIN32)
  return EK_BUILD_WINDOWS;
#else
  return EK_BUILD_LINUX;
#endif
}

// out/<target>[-arm64][-<mode>]: Windows on ARM gets its own folders.
static sp_str_t ek_build_out_dir(ek_build_t *b, ek_build_target_t target, ek_build_arch_t arch, ek_build_mode_t mode) {
  sp_str_t dir = EK_F(b, "out/{}", EK_CSTR(ek_build_target_names[target]));
  if (target == EK_BUILD_WINDOWS && arch == EK_BUILD_ARM64) dir = EK_F(b, "{}-arm64", EK_STR(dir));
  return mode == EK_BUILD_DEFAULT ? dir : EK_F(b, "{}-{}", EK_STR(dir), EK_CSTR(ek_build_mode_names[mode]));
}

// --- rebuilding itself ---

// <exe>.txt has the sources it was made from, with their contents' hashes. Any that changed: build again, then hand over.
static u64 ek_build_hash_file(ek_build_t *b, sp_str_t path) {
  sp_str_t text = {0};
  return sp_fs_read(b->mem, path, &text) == SP_OK ? sp_hash_bytes(text.data, text.len, 1) | 1u : 0;
}

static bool ek_build_self_fresh(ek_build_t *b, sp_str_t list) {
  sp_str_t text = {0}, line = {0};
  if (sp_fs_read(b->mem, list, &text) != SP_OK) return false;
  sp_str_split_it_t it = sp_str_split_it(text, '\n');
  while (sp_str_split_it_next(&it, &line)) {
    u64 hash = 0;
    if (line.len && (!ek_build_db_number(&line, &hash) || ek_build_hash_file(b, line) != hash)) return false;
  }
  return true;
}

static bool ek_build_rebuild_self(ek_build_t *b, sp_str_t source, int argc, char **argv, s32 *exit_code) {
  sp_str_t exe = b->exe;
  sp_str_t dir = EK_S("out/builder"), list = EK_F(b, "out/builder/{}.txt", EK_STR(sp_fs_get_name(exe)));
  if (sp_os_env_get(EK_S("EK_BUILD_CHILD")).len || ek_build_self_fresh(b, list)) return false;
#if defined(__clang__)
  const c8 *self_cc = "clang";
#elif defined(__GNUC__)
  const c8 *self_cc = "gcc";
#else
  const c8 *self_cc = "cc";
#endif
  if (!ek_build_need(b, self_cc, "it is the compiler the builder was built with: install it, or put it on PATH")) {
    *exit_code = 1;
    return true;
  }
  EK_SAY(b, "Rebuilding {} ({})...", EK_STR(b->me), EK_CSTR(ek_build_has_file(list) ? "build.c or the builder changed" : "its first run"));
  sp_fs_create_dir(dir);
  // Beside the program, so moving it over is a rename.
  sp_str_t next = EK_F(b, "{}.new", EK_STR(exe)), old = EK_F(b, "{}.old", EK_STR(exe));
  sp_str_t deps = EK_F(b, "out/builder/{}.d", EK_STR(sp_fs_get_name(exe)));
  ek_build_strs_t args = ek_build_list(b);
  sp_da_push(args, sp_cstr_as_str(self_cc));
  ek_build_push_words(b, &args, EK_S("-O0 -MMD -MF"));
  sp_da_push(args, deps);
  sp_da_push(args, source);
  sp_da_push(args, EK_S("-o"));
  sp_da_push(args, next);
  if (ek_build_exec_args(b, args, SP_NULLPTR, (sp_str_t){0}) != 0) {
    if (!ek_build_interrupted()) EK_ERROR(b, "{} doesn't compile (see above), so nothing was built", EK_STR(source));
    *exit_code = 1;
    return true;
  }
  ek_build_strs_t sources = ek_build_list(b);
  ek_build_parse_depfile(b, deps, &sources);
  sp_io_dyn_mem_writer_t w;
  sp_io_dyn_mem_writer_init(b->mem, &w);
  sp_da_for(sources, i) sp_fmt_io(&w.base, "{} {}\n", sp_fmt_uint(ek_build_hash_file(b, sources[i])), EK_STR(sources[i]));
  // A running program can be renamed everywhere, but not replaced on Windows.
  if (ek_build_move(exe, old) != SP_OK || ek_build_move(next, exe) != SP_OK) {
    EK_ERROR(b, "can't replace {}: is the folder writable?", EK_STR(exe));
    *exit_code = 1;
    return true;
  }
  ek_build_write(list, sp_io_dyn_mem_writer_as_str(&w));
  sp_fs_remove_file(old);
  ek_build_strs_t again = ek_build_list(b);
  sp_da_push(again, exe);
  for (int i = 1; i < argc; i++) sp_da_push(again, sp_cstr_as_str(argv[i]));
  *exit_code = ek_build_exec_args(b, again, "EK_BUILD_CHILD=1", b->start_dir);
  return true;
}

// --- options ---

static bool ek_build_option(ek_build_t *b, int argc, char **argv, int *i) {
  const c8 *a = argv[*i];
  if (sp_cstr_equal(a, "-j") || sp_cstr_equal(a, "-port")) {
    u32 n = 0;
    if (*i + 1 >= argc || !sp_parse_u32_ex(sp_cstr_as_str(argv[*i + 1]), &n) || !n || n > 65535) {
      EK_ERROR(b, "{} needs a number after it, like {} {}", EK_CSTR(a), EK_CSTR(a), EK_CSTR(a[1] == 'j' ? "4" : "8080"));
      sp_sys_exit(2);
    }
    if (a[1] == 'j') b->jobs = n;
    else b->port = n;
    (*i)++;
  } else if (sp_cstr_equal(a, "-cc")) {
    if (*i + 1 >= argc || !argv[*i + 1][0] || argv[*i + 1][0] == '-') {
      EK_ERROR(b, "-cc needs a compiler name after it, like -cc gcc");
      sp_sys_exit(2);
    }
    b->cc = sp_cstr_as_str(argv[++(*i)]);
  } else if (sp_cstr_equal(a, "-verification")) b->mode = EK_BUILD_VERIFICATION;
  else if (sp_cstr_equal(a, "-release")) b->mode = EK_BUILD_RELEASE;
  else if (sp_cstr_equal(a, "-tsan")) b->mode = EK_BUILD_TSAN;
  else if (sp_cstr_equal(a, "-linux")) b->target = EK_BUILD_LINUX;
  else if (sp_cstr_equal(a, "-windows")) b->target = EK_BUILD_WINDOWS;
  else if (sp_cstr_equal(a, "-web")) b->target = EK_BUILD_WEB;
  else if (sp_cstr_equal(a, "-x64")) b->arch = EK_BUILD_X64;
  else if (sp_cstr_equal(a, "-arm64")) b->arch = EK_BUILD_ARM64;
  else if (sp_cstr_equal(a, "-ci")) b->ci = true;
  else if (sp_cstr_equal(a, "-v")) b->verbose = true;
  else if (sp_cstr_equal(a, "-force")) b->force = true;
  else if (sp_cstr_equal(a, "-no-open")) b->no_open = true;
  else if (a[0] == '-' && a[1] == 'D' && a[2]) sp_da_push(b->defines, sp_cstr_as_str(a));
  else return false;
  return true;
}

bool ek_build_flag(ek_build_t *b, const c8 *name, const c8 *help) {
  ek_build_flag_t flag = { name, help };
  sp_da_push(b->flags, flag);
  bool given = false;
  ek_build_strs_t left = ek_build_list(b);
  sp_da_for(b->words, i) {
    if (sp_str_equal_cstr(b->words[i], name)) given = true;
    else sp_da_push(left, b->words[i]);
  }
  b->words = left;
  return given;
}

// The folder build.c is in: the nearest up from the working directory, or the program's own.
static bool ek_build_find_root(ek_build_t *b, sp_str_t source, sp_str_t *root) {
  sp_str_t starts[2] = { b->start_dir, sp_fs_parent_path(b->exe) };
  for (u32 k = 0; k < 2; k++) {
    for (sp_str_t dir = starts[k]; dir.len;) {
      if (ek_build_has_file(EK_F(b, "{}/{}", EK_STR(dir), EK_STR(source)))) {
        *root = dir;
        return true;
      }
      sp_str_t up = sp_fs_parent_path(dir);
      if (up.len >= dir.len) break;
      dir = up;
    }
  }
  return false;
}

ek_build_t *ek_build_start_from(const c8 *file, int argc, char **argv) {
  sp_mem_t mem = sp_mem_arena_as_allocator(sp_mem_arena_new(sp_mem_os_new()));
  ek_build_t *b = sp_alloc_type(mem, ek_build_t);
  *b = (ek_build_t){ .mem = mem, .argc = argc, .argv = argv, .target = ek_build_host(), .arch = ek_build_host_arch(), .cc = EK_S("clang") };
  u32 cores = ek_build_cores();
  b->jobs = cores / 4 < 2 ? 2 : cores / 4 > 8 ? 8 : cores / 4;
  b->ci = sp_os_env_get(EK_S("CI")).len > 0;
  bool dumb = sp_str_equal_cstr(sp_os_env_get(EK_S("TERM")), "dumb");
  b->color = !dumb && sp_tty_color_detect(sp_sys_stderr) != SP_TTY_COLOR_NONE;
  b->live = !dumb && !b->ci && sp_tty_supports_ansi(sp_sys_stderr);
  b->said = sp_tm_now_point();
  b->words = ek_build_list(b);
  b->rest = ek_build_list(b);
  b->defines = ek_build_list(b);
  b->flags = sp_da_new(mem, ek_build_flag_t);
  b->programs = sp_da_new(mem, ek_build_program_t *);
  b->commands = sp_da_new(mem, ek_build_command_t);
  b->declared = sp_da_new(mem, ek_build_job_t);
  sp_fs_get_cwd_path(mem, &b->start_dir);
  sp_fs_get_exe_path(mem, &b->exe);
  b->me = sp_fs_get_name(b->exe);
  sp_str_t source = sp_cstr_as_str(file);
  if (sp_fs_is_absolute(source)) {
    b->root = sp_fs_parent_path(source);
    source = sp_fs_get_name(source);
  } else if (!ek_build_find_root(b, source, &b->root)) {
    EK_ERROR(b, "there is no {} here, in a folder above, or beside {}", EK_STR(source), EK_STR(b->exe));
    sp_sys_exit(2);
  }
  sp_sys_chdir_s(b->root);
  s32 code = 0;
  if (ek_build_rebuild_self(b, source, argc, argv, &code)) sp_sys_exit(code); // before the options: the new one may know more
  bool own = false; // past --
  for (int i = 1; i < argc; i++) {
    if (own) sp_da_push(b->rest, sp_cstr_as_str(argv[i]));
    else if (sp_cstr_equal(argv[i], "--")) own = true;
    else if (!ek_build_option(b, argc, argv, &i)) sp_da_push(b->words, sp_cstr_as_str(argv[i]));
  }
  if (b->mode == EK_BUILD_TSAN && b->target != EK_BUILD_LINUX) {
    EK_ERROR(b, "-tsan (ThreadSanitizer) is for Linux builds only");
    sp_sys_exit(2);
  }
  if (b->arch != ek_build_host_arch() && b->target != EK_BUILD_WINDOWS) {
    EK_ERROR(b, "{} is for Windows builds (-windows {}); Linux and web builds are for this machine's processor",
             EK_CSTR(b->arch == EK_BUILD_ARM64 ? "-arm64" : "-x64"), EK_CSTR(b->arch == EK_BUILD_ARM64 ? "-arm64" : "-x64"));
    sp_sys_exit(2);
  }
  if (b->verbose) b->live = false; // commands and reasons are the progress
  b->out = ek_build_out_dir(b, b->target, b->arch, b->mode);
  return b;
}

// --- commands ---

s32 ek_build_rerun(ek_build_t *b, ek_build_mode_t mode) {
  ek_build_strs_t args = ek_build_list(b);
  sp_da_push(args, b->exe);
  if (mode != EK_BUILD_DEFAULT) sp_da_push(args, EK_F(b, "-{}", EK_CSTR(ek_build_mode_names[mode])));
  bool own = false; // past --
  for (int i = 1; i < b->argc; i++) {
    sp_str_t a = sp_cstr_as_str(b->argv[i]);
    own = own || sp_str_equal_cstr(a, "--");
    bool is_mode = false;
    for (u32 m = 1; m < EK_BUILD_MODES && !own; m++) is_mode = is_mode || sp_str_equal(a, EK_F(b, "-{}", EK_CSTR(ek_build_mode_names[m])));
    if (!is_mode) sp_da_push(args, a);
  }
  return ek_build_exec_args(b, args, SP_NULLPTR, b->start_dir);
}

// Two columns, on standard output: help and lists are answers, and may be piped.
static void ek_build_row(sp_str_t left, u32 width, sp_str_t right) {
  sp_str_t pad = EK_S("                                        ");
  u32 n = left.len < width ? width - left.len : 0u;
  if (n > pad.len) n = pad.len;
  if (right.len) sp_log("  {}{}  {}", EK_STR(left), EK_STR(sp_str_sub(pad, 0, (s32)n)), EK_STR(right));
  else sp_log("  {}", EK_STR(left));
}

static void ek_build_help_row(const c8 *left, const c8 *right) {
  ek_build_row(sp_cstr_as_str(left), 18, sp_cstr_as_str(right));
}

static s32 ek_build_cmd_help(ek_build_t *b) {
  const c8 *example = "NAME";
  sp_da_for(b->programs, i) if (!b->programs[i]->group && !b->programs[i]->test && !b->programs[i]->library) {
    example = b->programs[i]->name;
    break;
  }
  sp_log("Usage: ./{} [COMMAND or NAMES] [OPTIONS]", EK_STR(b->me));
  sp_log("\nCommands");
  ek_build_help_row("(nothing)", "build everything that changed");
  ek_build_help_row("NAME...", "build only these programs or groups");
  ek_build_help_row("run NAME [ARGS]", "build and run one; after --, every argument is the program's");
  ek_build_help_row("test [NAME...]", "build and run the tests");
  ek_build_help_row("list", "what there is to build");
  ek_build_help_row("clean [all]", "remove this target and mode's build, or every one");
  sp_da_for(b->commands, i) if (b->commands[i].help) ek_build_help_row(b->commands[i].name, b->commands[i].help);
  ek_build_help_row("help", "this");
  sp_log("\nHow");
  ek_build_help_row("(nothing)", "quick to compile: -O0");
  ek_build_help_row("-verification", "finds hidden bugs (bad memory, undefined behaviour): -O1, ASan and UBSan; develop with this one");
  ek_build_help_row("-release", "for players: -O2");
  ek_build_help_row("-tsan", "finds data races: ThreadSanitizer (Linux)");
  sp_log("\nFor what (this machine, if nothing is said)");
  ek_build_help_row("-linux", "");
  ek_build_help_row("-windows", "");
  ek_build_help_row("-web", "");
  ek_build_help_row("-arm64", "with -windows: Windows on ARM (Snapdragon laptops); -x64 the usual PCs");
  sp_log("\nOptions");
  ek_build_help_row("-j N", ek_build_text(b, "steps at once ({}: a quarter of the cores)", sp_fmt_uint(b->jobs)));
  ek_build_help_row("-cc NAME", "the C compiler (default: clang; gcc works on Linux)");
  ek_build_help_row("-v", "show the commands, and why each step runs");
  ek_build_help_row("-force", "build what is up to date too");
  ek_build_help_row("-ci", "warnings are errors (also CI=1)");
  ek_build_help_row("-DNAME", "a define for every compile");
  sp_da_for(b->flags, i) ek_build_help_row(b->flags[i].name, b->flags[i].help);
  sp_log("\nExamples");
  sp_log("  ./{} run {}", EK_STR(b->me), EK_CSTR(example));
  sp_log("  ./{} run -verification {}", EK_STR(b->me), EK_CSTR(example));
  return 0;
}

// Runs what has been built, and says how it went.
static s32 ek_build_run_program(ek_build_t *b, const ek_build_program_t *p, ek_build_strs_t args) {
  ek_build_bar_clear(b);
  if (b->target != EK_BUILD_WEB || p->test) ek_build_say(b, EK_BUILD_DIM, EK_F(b, "Running {}", EK_CSTR(p->name)));
  sp_tm_point_t start = sp_tm_now_point();
  s32 code = 0;
  if (p->run) {
    code = p->run(b, p, args);
  } else {
    ek_build_strs_t command = ek_build_list(b);
    sp_da_push(command, EK_F(b, "{}/{}", EK_STR(b->root), EK_STR(ek_build_program_path(b, p))));
    ek_build_push_all(&command, args);
    code = ek_build_exec_args(b, command, SP_NULLPTR, b->start_dir);
  }
  sp_str_t time = ek_build_time(b, ek_build_seconds(start));
  if (code == 0) ek_build_say(b, EK_BUILD_DIM, EK_F(b, "{} {} ({})", EK_CSTR(p->name), EK_CSTR(p->test ? "passed" : "finished"), EK_STR(time)));
  else if (code == 130) EK_SAY(b, "{} {}", EK_CSTR(p->name), EK_STR(ek_build_ending(b, code)));
  else EK_ERROR(b, "{} {} ({})", EK_CSTR(p->name), EK_STR(ek_build_ending(b, code)), EK_STR(time));
  if (code > 130 && b->mode == EK_BUILD_DEFAULT) {
    bool named = sp_da_size(b->words) > 1 && sp_str_equal_cstr(b->words[0], "run"); // as it was typed: it may be a path
    EK_SAY(b, "  the verification build can often say where: ./{} {} -verification {}", EK_STR(b->me), EK_CSTR(p->test ? "test" : "run"),
           EK_STR(named ? b->words[1] : sp_cstr_as_str(p->name)));
  }
  return code;
}

static s32 ek_build_cmd_run(ek_build_t *b, ek_build_strs_t words) {
  const ek_build_program_t *p = SP_NULLPTR;
  ek_build_strs_t args = ek_build_list(b);
  if (sp_da_size(words)) {
    p = ek_build_find(b, words[0]);
    for (u32 i = 1; i < sp_da_size(words); i++) sp_da_push(args, words[i]);
  } else {
    u32 count = 0; // the only program there is
    sp_da_for(b->programs, i) {
      const ek_build_program_t *q = b->programs[i];
      if (!q->group && !q->test && !q->library) p = q, count++;
    }
    if (count != 1) {
      EK_ERROR(b, "run needs a program's name{}", EK_STR(p ? EK_F(b, ", like ./{} run {}", EK_STR(b->me), EK_CSTR(p->name)) : EK_S("")));
      EK_SAY(b, "  ./{} list shows them", EK_STR(b->me));
      return 2;
    }
  }
  if (!p) {
    if (!b->explained) ek_build_say_unknown(b, words[0], false);
    return 2;
  }
  if (p->library) {
    EK_ERROR(b, "{} is a library: there is nothing to run", EK_CSTR(p->name));
    return 2;
  }
  ek_build_push_all(&args, b->rest);
  ek_build_strs_t one = ek_build_list(b);
  sp_da_push(one, sp_cstr_as_str(p->name));
  return ek_build_make_list(b, one) ? ek_build_run_program(b, p, args) : 1;
}

static s32 ek_build_cmd_test(ek_build_t *b, ek_build_strs_t words) {
  ek_build_strs_t names = ek_build_list(b);
  sp_da_for(words, k) {
    const ek_build_program_t *p = ek_build_find(b, words[k]);
    if (p && p->test) continue;
    if (p) EK_ERROR(b, "{} isn't a test (./{} run {} runs it)", EK_STR(words[k]), EK_STR(b->me), EK_STR(words[k]));
    else if (!b->explained) ek_build_say_unknown(b, words[k], false);
    return 2;
  }
  sp_da_for(b->programs, i) {
    const ek_build_program_t *p = b->programs[i];
    bool want = p->test && !sp_da_size(words);
    sp_da_for(words, k) want = want || (p->test && sp_str_equal_cstr(words[k], p->name));
    if (want) sp_da_push(names, sp_cstr_as_str(p->name));
  }
  if (!sp_da_size(names)) {
    EK_ERROR(b, "there are no tests here: a program is one when build.c gives it .test = true");
    return 2;
  }
  if (!ek_build_make_list(b, names)) return 1;
  s32 worst = 0;
  sp_da_for(names, i) {
    s32 code = ek_build_run_program(b, ek_build_find(b, names[i]), b->rest);
    worst = worst ? worst : code;
  }
  return worst;
}

// What a program is, for the list: its help, or its source's first sentence when that starts with a comment.
static sp_str_t ek_build_about(ek_build_t *b, const ek_build_program_t *p) {
  if (p->help) return sp_cstr_as_str(p->help);
  sp_str_t text = {0}, line = {0}, about = {0};
  if (!p->sources[0] || sp_fs_read(b->mem, sp_cstr_as_str(p->sources[0]), &text) != SP_OK) return about;
  sp_str_split_it_t it = sp_str_split_it(text, '\n');
  while (sp_str_split_it_next(&it, &line) && sp_str_starts_with(line, EK_S("// "))) {
    about = EK_F(b, "{}{}{}", EK_STR(about), EK_CSTR(about.len ? " " : ""), EK_STR(sp_str_trim(sp_str_sub(line, 3, (s32)line.len - 3))));
    s32 stop = -1;
    for (u32 i = 0; i < about.len && stop < 0; i++) if (about.data[i] == '.' && (i + 1 == about.len || about.data[i + 1] == ' ')) stop = (s32)i;
    if (stop >= 0) {
      about = sp_str_sub(about, 0, stop);
      break;
    }
  }
  // "Sample 05: shapes": the name is in the other column.
  if (sp_str_starts_with(about, EK_S("Sample "))) {
    s32 colon = sp_str_find_c8(about, ':');
    if (colon > 0 && (u32)colon + 2 < about.len) about = sp_str_sub(about, colon + 2, (s32)about.len - colon - 2);
  }
  for (u32 i = 0; about.len > 76 && i + 1 < about.len; i++) if (about.data[i] == ':' && about.data[i + 1] == ' ') about.len = i;
  return about.len > 76 ? EK_F(b, "{}...", EK_STR(sp_str_sub(about, 0, 73))) : about;
}

static void ek_build_list_group(ek_build_t *b, const c8 *title, const c8 *group, bool tests, u32 width) {
  bool titled = false;
  sp_da_for(b->programs, i) {
    const ek_build_program_t *p = b->programs[i];
    if ((p->group != SP_NULLPTR) != (group != SP_NULLPTR) || (group && !sp_cstr_equal(group, p->group)) || (!group && p->test != tests)) continue;
    if (!titled) sp_log("{}{}", EK_CSTR(title), EK_STR(group ? EK_F(b, " (./{} {} builds them)", EK_STR(b->me), EK_CSTR(group)) : EK_S("")));
    titled = true;
    ek_build_row(sp_cstr_as_str(p->name), width, p->library && !p->help ? EK_S("a library") : ek_build_about(b, p));
  }
}

static s32 ek_build_cmd_list(ek_build_t *b) {
  if (!sp_da_size(b->programs)) EK_SAY(b, "There is nothing to build: build.c declares no programs.");
  u32 width = 8;
  sp_da_for(b->programs, i) if (sp_cstr_len(b->programs[i]->name) > width) width = sp_cstr_len(b->programs[i]->name);
  ek_build_list_group(b, "Programs", SP_NULLPTR, false, width);
  ek_build_list_group(b, "Tests", SP_NULLPTR, true, width);
  sp_da_for(b->programs, i) {
    const c8 *group = b->programs[i]->group;
    bool first = group != SP_NULLPTR;
    for (u32 k = 0; k < i && first; k++) first = !b->programs[k]->group || !sp_cstr_equal(group, b->programs[k]->group);
    if (first) ek_build_list_group(b, group, group, false, width);
  }
  return 0;
}

static s32 ek_build_cmd_clean(ek_build_t *b, ek_build_strs_t words) {
  bool all = sp_da_size(words) && sp_str_equal_cstr(words[0], "all");
  if (sp_da_size(words) > (all ? 1u : 0u)) {
    EK_ERROR(b, "clean takes nothing (this target and mode's build) or all, not {}", EK_STR(words[all ? 1 : 0]));
    return 2;
  }
  u32 found = 0;
  s32 code = 0;
  for (u32 t = 0; t < EK_BUILD_TARGETS; t++) {
    for (u32 m = 0; m < EK_BUILD_MODES * EK_BUILD_ARCHES; m++) {
      ek_build_arch_t arch = (ek_build_arch_t)(m / EK_BUILD_MODES);
      ek_build_mode_t mode = (ek_build_mode_t)(m % EK_BUILD_MODES);
      if (!all && (t != (u32)b->target || mode != b->mode || arch != b->arch)) continue;
      if (arch != EK_BUILD_X64 && t != EK_BUILD_WINDOWS) continue;
      sp_str_t dir = ek_build_out_dir(b, (ek_build_target_t)t, arch, mode);
      if (!ek_build_has_dir(dir)) continue;
      found++;
      if (sp_fs_remove_dir(dir) == SP_OK) {
        EK_SAY(b, "Removed {}", EK_STR(dir));
      } else {
        EK_ERROR(b, "couldn't remove all of {}", EK_STR(dir));
        code = 1;
      }
    }
  }
  if (!found) EK_SAY(b, "Already clean: {}", EK_STR(all ? EK_S("there are no builds") : EK_F(b, "there is no {}", EK_STR(b->out))));
  return code;
}

// Builds the programs named; a single one gets told how to start it.
static s32 ek_build_cmd_build(ek_build_t *b, ek_build_strs_t names) {
  if (!ek_build_make_list(b, names)) return 1;
  if (sp_da_size(names) != 1) return 0;
  const ek_build_program_t *p = ek_build_is_group(b, names[0]) ? SP_NULLPTR : ek_build_find(b, names[0]);
  if (p && !p->library) ek_build_say(b, EK_BUILD_DIM, EK_F(b, "{} is ready", EK_STR(ek_build_program_path(b, p))));
  return 0;
}

s32 ek_build_finish(ek_build_t *b) {
  sp_str_t command = sp_da_size(b->words) ? b->words[0] : (sp_str_t){0};
  if (sp_str_equal_cstr(command, "help") || sp_str_equal_cstr(command, "-h") || sp_str_equal_cstr(command, "-help") || sp_str_equal_cstr(command, "--help")) {
    return ek_build_cmd_help(b);
  }
  bool run = sp_str_equal_cstr(command, "run");
  sp_da_for(b->words, i) {
    if (run && i >= 2) break; // the program's arguments
    if (b->words[i].data[0] != '-') continue;
    ek_build_say_option(b, b->words[i]);
    return 2;
  }
  ek_build_strs_t args = ek_build_list(b);
  for (u32 i = 1; i < sp_da_size(b->words); i++) sp_da_push(args, b->words[i]);
  sp_da_for(b->commands, i) if (sp_str_equal_cstr(command, b->commands[i].name)) {
    ek_build_push_all(&args, b->rest);
    return b->commands[i].fn(b, args);
  }
  if (run) return ek_build_cmd_run(b, args);
  if (sp_str_equal_cstr(command, "test")) return ek_build_cmd_test(b, args);
  if (sp_str_equal_cstr(command, "list")) return ek_build_cmd_list(b);
  if (sp_str_equal_cstr(command, "clean")) return ek_build_cmd_clean(b, args);
  return ek_build_cmd_build(b, sp_str_equal_cstr(command, "build") ? args : b->words);
}
