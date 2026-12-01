// Strings, files, processes, and the two OS calls sp.h doesn't have.
//
// Unity fragment of ek_build.c.

static void ek_build_catch_interrupt(bool on);
static sp_str_t ek_build_ending(ek_build_t *b, s32 code);

#if defined(SP_WIN32)
static u32 ek_build_cores(void) {
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return info.dwNumberOfProcessors;
}
static void ek_build_low_priority(bool low) {
  SetPriorityClass(GetCurrentProcess(), low ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
}
#else
static u32 ek_build_cores(void) {
  long n = sysconf(_SC_NPROCESSORS_ONLN);
  return n > 0 ? (u32)n : 1;
}
// Steps run through nice(1) instead: a lowered priority can't be raised again for what ./build run runs.
static void ek_build_low_priority(bool low) { (void)low; }
#endif

ek_build_strs_t ek_build_list(ek_build_t *b) {
  return sp_da_new(b->mem, sp_str_t);
}

void ek_build_push_words(ek_build_t *b, ek_build_strs_t *list, sp_str_t words) {
  sp_da(sp_str_t) parts = sp_str_split_c8(b->mem, words, ' ');
  sp_da_for(parts, i) {
    sp_str_t w = sp_str_trim(parts[i]);
    if (w.len) sp_da_push(*list, w);
  }
}

ek_build_strs_t ek_build_words(ek_build_t *b, const c8 *text) {
  ek_build_strs_t list = ek_build_list(b);
  if (text) ek_build_push_words(b, &list, sp_str_copy(b->mem, sp_cstr_as_str(text)));
  return list;
}

void ek_build_push_all(ek_build_strs_t *list, ek_build_strs_t more) {
  sp_da_for(more, i) sp_da_push(*list, more[i]);
}

const c8 *ek_build_cstr(ek_build_t *b, sp_str_t s) {
  return sp_str_to_cstr(b->mem, s);
}

const c8 *ek_build_text(ek_build_t *b, const c8 *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  sp_io_dyn_mem_writer_t w;
  sp_io_dyn_mem_writer_init(b->mem, &w);
  sp_fmt_io_v(&w.base, sp_cstr_as_str(fmt), args);
  va_end(args);
  return ek_build_cstr(b, sp_io_dyn_mem_writer_as_str(&w));
}

const c8 *ek_build_out(ek_build_t *b, const c8 *path) {
  return ek_build_cstr(b, EK_F(b, "{}/{}", EK_STR(b->out), EK_CSTR(path)));
}

static bool ek_build_path_is(sp_str_t path, sp_fs_kind_t kind) {
  sp_sys_file_meta_t meta = {0};
  return sp_fs_get_path_metadata(path, &meta) == SP_OK && meta.kind == kind;
}
bool ek_build_has_file(sp_str_t path) { return ek_build_path_is(path, SP_FS_KIND_FILE); }
bool ek_build_has_dir(sp_str_t path) { return ek_build_path_is(path, SP_FS_KIND_DIR); }
bool ek_build_is_file(const c8 *path) { return ek_build_has_file(sp_cstr_as_str(path)); }
bool ek_build_is_dir(const c8 *path) { return ek_build_has_dir(sp_cstr_as_str(path)); }

static s32 ek_build_compare(const void *a, const void *b) {
  sp_str_t x = *(const sp_str_t *)a, y = *(const sp_str_t *)b;
  u32 n = x.len < y.len ? x.len : y.len;
  for (u32 i = 0; i < n; i++) {
    if (x.data[i] != y.data[i]) return (u8)x.data[i] < (u8)y.data[i] ? -1 : 1;
  }
  return x.len == y.len ? 0 : x.len < y.len ? -1 : 1;
}

ek_build_strs_t ek_build_dir(ek_build_t *b, sp_str_t dir, sp_fs_kind_t kind, bool recurse) {
  ek_build_strs_t list = ek_build_list(b);
  sp_sys_dir_t handle;
  if (sp_fs_open_dir_at(sp_path_from_str(dir), &handle) != SP_OK) return list;
  sp_fs_it_t it = sp_fs_it(b->mem, handle);
  sp_fs_it_entry_t entry;
  while (sp_fs_it_next(&it, &entry)) {
    if (!recurse) sp_fs_it_skip(&it);
    if (entry.kind == kind) sp_da_push(list, sp_str_copy(b->mem, entry.path));
  }
  sp_fs_it_deinit(&it);
  sp_fs_close_dir(handle);
  if (sp_da_size(list) > 1) sp_da_sort(list, ek_build_compare);
  return list;
}

bool ek_build_write(sp_str_t path, sp_str_t content) {
  sp_str_t dir = sp_fs_parent_path(path);
  if (dir.len) sp_fs_create_dir(dir);
  return sp_fs_write(path, content, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms) == SP_OK;
}

bool ek_build_write_if_changed(ek_build_t *b, sp_str_t path, sp_str_t content) {
  sp_str_t old = {0};
  if (sp_fs_read(b->mem, path, &old) == SP_OK && sp_str_equal(old, content)) return true;
  return ek_build_write(path, content);
}

sp_err_t ek_build_move(sp_str_t from, sp_str_t to) {
  sp_sys_dir_t cwd = sp_fs_get_cwd();
  return sp_sys_rename_s(cwd, from, cwd, to, (sp_sys_rename_flags_t)0);
}

static sp_ps_config_t ek_build_ps(ek_build_t *b, ek_build_strs_t args) {
  sp_ps_config_t config = { .command = args[0], .dyn_args = ek_build_list(b) };
  for (u32 i = 1; i < sp_da_size(args); i++) sp_da_push(config.dyn_args, args[i]);
  return config;
}

// On this terminal, to its end. env: "KEY=VALUE ...".
s32 ek_build_exec_args(ek_build_t *b, ek_build_strs_t args, const c8 *env, sp_str_t cwd) {
  if (!sp_da_size(args)) return 127;
  sp_ps_config_t config = ek_build_ps(b, args);
  config.cwd = cwd;
  ek_build_strs_t vars = ek_build_words(b, env);
  u32 n = 0;
  sp_da_for(vars, i) {
    s32 eq = sp_str_find_c8(vars[i], '=');
    if (eq <= 0 || n == SP_PS_MAX_ENV) continue;
    config.env.extra[n++] = (sp_env_var_t){ sp_str_sub(vars[i], 0, eq), sp_str_sub(vars[i], eq + 1, (s32)vars[i].len - eq - 1) };
  }
  ek_build_catch_interrupt(true);
  sp_ps_t ps = sp_ps_create(b->mem, config);
  s32 code = ps.os ? sp_ps_wait(&ps).exit_code : 127;
  ek_build_catch_interrupt(false);
  if (!ps.os) EK_ERROR(b, "can't start {}", EK_STR(args[0]));
  return code < 0 ? 128 - code : code;
}

s32 ek_build_exec(ek_build_t *b, const c8 *command, const c8 *env) {
  ek_build_strs_t args = ek_build_words(b, command);
  s32 code = ek_build_exec_args(b, args, env, b->root);
  if (code > 128) EK_ERROR(b, "{} {}", EK_STR(args[0]), EK_STR(ek_build_ending(b, code)));
  return code;
}

void ek_build_spawn(ek_build_t *b, ek_build_strs_t args) {
  sp_ps_config_t config = ek_build_ps(b, args);
  config.io = (sp_ps_io_config_t)SP_PS_NO_STDIO;
  sp_ps_create(b->mem, config);
}

const c8 *ek_build_capture(ek_build_t *b, const c8 *command) {
  ek_build_strs_t args = ek_build_words(b, command);
  sp_ps_config_t config = ek_build_ps(b, args);
  config.io.in.mode = SP_PS_IO_MODE_NULL;
  config.io.err.mode = SP_PS_IO_MODE_NULL;
  sp_ps_output_t out = sp_ps_run(b->mem, config);
  return out.status.exit_code == 0 ? ek_build_cstr(b, sp_str_trim(out.out)) : "";
}
