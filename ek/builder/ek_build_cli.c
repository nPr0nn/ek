// The command line: options, commands, and rebuilding itself.
//
// Unity fragment of ek_build.c.

ek_build_target_t ek_build_target(const ek_build_t *b) { return b->target; }
ek_build_mode_t ek_build_mode(const ek_build_t *b) { return b->mode; }

ek_build_target_t ek_build_host(void) {
#if defined(SP_WIN32)
  return EK_BUILD_WINDOWS;
#else
  return EK_BUILD_LINUX;
#endif
}

static sp_str_t ek_build_out_dir(ek_build_t *b, ek_build_target_t target, ek_build_mode_t mode) {
  return mode == EK_BUILD_DEV ? EK_F(b, "out/{}", EK_CSTR(ek_build_target_names[target]))
                              : EK_F(b, "out/{}-{}", EK_CSTR(ek_build_target_names[target]), EK_CSTR(ek_build_mode_names[mode]));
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
  sp_log("rebuilding {}", EK_STR(sp_fs_get_name(exe)));
  sp_fs_create_dir(dir);
  // Beside the program, so moving it over is a rename.
  sp_str_t next = EK_F(b, "{}.new", EK_STR(exe)), old = EK_F(b, "{}.old", EK_STR(exe));
  sp_str_t deps = EK_F(b, "out/builder/{}.d", EK_STR(sp_fs_get_name(exe)));
  ek_build_strs_t args = ek_build_words(b, "clang -O1 -MMD -MF");
  sp_da_push(args, deps);
  sp_da_push(args, source);
  sp_da_push(args, EK_S("-o"));
  sp_da_push(args, next);
  if (ek_build_exec_args(b, args, SP_NULLPTR, (sp_str_t){0}) != 0) {
    sp_log_err("{} doesn't compile: nothing was built", EK_STR(source));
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
    sp_log_err("can't replace {}", EK_STR(exe));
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
      sp_log_err("{} wants a number", EK_CSTR(a));
      sp_sys_exit(2);
    }
    if (a[1] == 'j') b->jobs = n;
    else b->port = n;
    (*i)++;
  } else if (sp_cstr_equal(a, "-dev")) b->mode = EK_BUILD_DEV;
  else if (sp_cstr_equal(a, "-fast")) b->mode = EK_BUILD_FAST;
  else if (sp_cstr_equal(a, "-release")) b->mode = EK_BUILD_RELEASE;
  else if (sp_cstr_equal(a, "-tsan")) b->mode = EK_BUILD_TSAN;
  else if (sp_cstr_equal(a, "-linux")) b->target = EK_BUILD_LINUX;
  else if (sp_cstr_equal(a, "-windows")) b->target = EK_BUILD_WINDOWS;
  else if (sp_cstr_equal(a, "-web")) b->target = EK_BUILD_WEB;
  else if (sp_cstr_equal(a, "-ci")) b->ci = true;
  else if (sp_cstr_equal(a, "-v")) b->verbose = true;
  else if (sp_cstr_equal(a, "-force")) b->force = true;
  else if (sp_cstr_equal(a, "-no-open")) b->no_open = true;
  else if (a[0] == '-' && a[1] == 'D' && a[2]) sp_da_push(b->defines, sp_cstr_as_str(a));
  else return false;
  return true;
}

bool ek_build_flag(ek_build_t *b, const c8 *name, const c8 *help) {
  b->help_flags = EK_F(b, "{}  {}   {}\n", EK_STR(b->help_flags), EK_CSTR(name), EK_CSTR(help));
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
  *b = (ek_build_t){ .mem = mem, .target = ek_build_host() };
  u32 cores = ek_build_cores();
  b->jobs = cores / 4 < 2 ? 2 : cores / 4 > 8 ? 8 : cores / 4;
  b->ci = sp_os_env_get(EK_S("CI")).len > 0;
  b->color = sp_tty_supports_ansi(sp_sys_stdout);
  b->words = ek_build_list(b);
  b->rest = ek_build_list(b);
  b->defines = ek_build_list(b);
  b->programs = sp_da_new(mem, ek_build_program_t *);
  b->commands = sp_da_new(mem, ek_build_command_t);
  b->declared = sp_da_new(mem, ek_build_job_t);
  sp_fs_get_cwd_path(mem, &b->start_dir);
  sp_fs_get_exe_path(mem, &b->exe);
  sp_str_t source = sp_cstr_as_str(file);
  if (sp_fs_is_absolute(source)) {
    b->root = sp_fs_parent_path(source);
    source = sp_fs_get_name(source);
  } else if (!ek_build_find_root(b, source, &b->root)) {
    sp_log_err("can't find {} from here or from {}", EK_STR(source), EK_STR(b->exe));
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
    sp_log_err("-tsan is for Linux builds");
    sp_sys_exit(2);
  }
  b->out = ek_build_out_dir(b, b->target, b->mode);
  return b;
}

// --- commands ---

static void ek_build_help(ek_build_t *b) {
  sp_str_t me = sp_fs_get_name(b->exe);
  sp_log("./{} [NAME...]          build what changed: everything, or only these programs or groups", EK_STR(me));
  sp_log("./{} run NAME [ARGS...] build and run (after --, every argument is the program's)", EK_STR(me));
  sp_log("./{} test [NAME...]     build and run the tests", EK_STR(me));
  sp_log("./{} list               what there is to build", EK_STR(me));
  sp_log("./{} clean [all]        remove this target and mode's build, or every one", EK_STR(me));
  sp_da_for(b->commands, i) sp_log("./{} {}   {}", EK_STR(me), EK_CSTR(b->commands[i].name), EK_CSTR(b->commands[i].help));
  sp_log("");
  sp_log("  -dev -fast -release -tsan   how: -O1 with ASan and UBSan (the default), -O0, -O2, ThreadSanitizer");
  sp_log("  -linux -windows -web        for what (default: this machine)");
  sp_log("  -j N        steps at once (default {}: a quarter of the cores)", sp_fmt_uint(b->jobs));
  sp_log("  -ci         warnings are errors (also CI=1)");
  sp_log("  -DNAME      a define");
  sp_log("  -v          show the commands, and why each step runs");
  sp_log("  -force      rebuild what is up to date too");
  if (b->help_flags.len) sp_log("{}", EK_STR(sp_str_trim_right(b->help_flags)));
}

static s32 ek_build_run_program(ek_build_t *b, const ek_build_program_t *p, ek_build_strs_t args) {
  if (p->run) return p->run(b, p, args);
  ek_build_strs_t command = ek_build_list(b);
  sp_da_push(command, EK_F(b, "{}/{}", EK_STR(b->root), EK_STR(ek_build_program_path(b, p))));
  ek_build_push_all(&command, args);
  return ek_build_exec_args(b, command, SP_NULLPTR, b->start_dir);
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
      sp_log_err("run what? (see ./{} list)", EK_STR(sp_fs_get_name(b->exe)));
      return 2;
    }
  }
  if (!p || p->library) {
    sp_log_err("{}: not a program", EK_STR(words[0]));
    return 2;
  }
  ek_build_push_all(&args, b->rest);
  ek_build_strs_t one = ek_build_list(b);
  sp_da_push(one, sp_cstr_as_str(p->name));
  return ek_build_make_list(b, one) ? ek_build_run_program(b, p, args) : 1;
}

static s32 ek_build_cmd_test(ek_build_t *b, ek_build_strs_t words) {
  ek_build_strs_t names = ek_build_list(b);
  sp_da_for(b->programs, i) {
    const ek_build_program_t *p = b->programs[i];
    bool want = p->test && !sp_da_size(words);
    sp_da_for(words, k) want = want || (p->test && sp_str_equal_cstr(words[k], p->name));
    if (want) sp_da_push(names, sp_cstr_as_str(p->name));
  }
  if (!sp_da_size(names)) {
    sp_log_err("no tests{}", EK_CSTR(sp_da_size(words) ? " called that" : ""));
    return 2;
  }
  if (!ek_build_make_list(b, names)) return 1;
  s32 worst = 0;
  sp_da_for(names, i) {
    s32 code = ek_build_run_program(b, ek_build_find(b, names[i]), b->rest);
    if (code) sp_log("{}: FAILED ({})", EK_STR(names[i]), sp_fmt_int(code));
    else sp_log("{}: passed", EK_STR(names[i]));
    worst = worst ? worst : code;
  }
  return worst;
}

static s32 ek_build_cmd_list(ek_build_t *b) {
  sp_da_for(b->programs, i) {
    const ek_build_program_t *p = b->programs[i];
    sp_log("{}{}{}{}{}", EK_CSTR(p->name), EK_CSTR(p->group ? "   group: " : ""), EK_CSTR(p->group ? p->group : ""),
           EK_CSTR(p->library ? "   (library)" : p->test ? "   (test)" : ""), EK_CSTR(p->help ? ek_build_text(b, "   {}", EK_CSTR(p->help)) : ""));
  }
  return 0;
}

static s32 ek_build_cmd_clean(ek_build_t *b, ek_build_strs_t words) {
  bool all = sp_da_size(words) && sp_str_equal_cstr(words[0], "all");
  for (u32 t = 0; t < EK_BUILD_TARGETS; t++) {
    for (u32 m = 0; m < EK_BUILD_MODES; m++) {
      if (!all && (t != (u32)b->target || m != (u32)b->mode)) continue;
      sp_str_t dir = ek_build_out_dir(b, (ek_build_target_t)t, (ek_build_mode_t)m);
      if (!ek_build_has_dir(dir)) continue;
      sp_log("removing {}", EK_STR(dir));
      if (sp_fs_remove_dir(dir) != SP_OK) sp_log_err("can't remove all of {}", EK_STR(dir));
    }
  }
  return 0;
}

s32 ek_build_finish(ek_build_t *b) {
  sp_str_t command = sp_da_size(b->words) ? b->words[0] : (sp_str_t){0};
  bool run = sp_str_equal_cstr(command, "run");
  sp_da_for(b->words, i) {
    if (run && i >= 2) break; // the program's arguments
    if (b->words[i].data[0] != '-') continue;
    sp_log_err("{}: not an option (see ./{} help)", EK_STR(b->words[i]), EK_STR(sp_fs_get_name(b->exe)));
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
  if (sp_str_equal_cstr(command, "help")) {
    ek_build_help(b);
    return 0;
  }
  if (sp_str_equal_cstr(command, "build")) return ek_build_make_list(b, args) ? 0 : 1;
  return ek_build_make_list(b, b->words) ? 0 : 1;
}
