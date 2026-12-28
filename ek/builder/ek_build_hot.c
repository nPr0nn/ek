// Hot reload support for ek games (-hot): builds ek_host once per target/mode,
// builds each game as a shared library (.so/.dll) with an atomic .hot sentinel,
// and watches game sources, shaders, assets and data during `./build run -hot`.
//
// Unity fragment of ek_build_engine.c.

typedef sp_str_ht(bool) ek_hot_seen_t;

// Generates <out.def> from defined ek_* and sp_* code symbols in engine/vendor objects (Windows -hot).
static s32 ek_build_cmd_hot_def(ek_build_t *b, ek_build_strs_t args) {
  if (sp_da_size(args) < 2) return 2;
  sp_str_t out = args[0];
  ek_hot_seen_t seen = SP_NULLPTR;
  sp_str_ht_init(b->mem, seen);
  ek_build_strs_t names = ek_build_list(b);
  for (u32 k = 1; k < sp_da_size(args); k++) {
    sp_str_t syms = sp_cstr_as_str(ek_build_capture(b, ek_build_text(b, "llvm-nm --defined-only {}", sp_fmt_str(args[k]))));
    sp_str_split_it_t it = sp_str_split_it(syms, '\n');
    sp_str_t line = {0};
    while (sp_str_split_it_next(&it, &line)) {
      line = sp_str_trim(line);
      // Format: "<hex> <type> <name>" (e.g. "0000000000000000 T ek_draw_rect")
      s32 sp1 = sp_str_find_c8(line, ' ');
      if (sp1 < 0 || (u32)sp1 + 3 >= line.len || line.data[sp1 + 2] != ' ') continue;
      c8 type = line.data[sp1 + 1];
      if (type != 'T') continue;
      sp_str_t name = sp_str_sub(line, sp1 + 3, (s32)line.len - (sp1 + 3));
      if (!sp_str_starts_with(name, EK_S("ek_")) && !sp_str_starts_with(name, EK_S("sp_"))) continue;
      if (sp_str_equal_cstr(name, "ek_game_init") || sp_str_equal_cstr(name, "ek_game_frame") ||
          sp_str_equal_cstr(name, "ek_game_shutdown") || sp_str_equal_cstr(name, "ek_win32_entry")) continue;
      if (sp_str_ht_get(seen, name) != SP_NULLPTR) continue;
      sp_str_t copy = sp_str_copy(b->mem, name);
      sp_str_ht_insert(seen, copy, true);
      sp_da_push(names, copy);
    }
  }
  if (sp_da_size(names) > 1) sp_da_sort(names, ek_build_compare);
  sp_io_dyn_mem_writer_t w;
  sp_io_dyn_mem_writer_init(b->mem, &w);
  sp_io_write_str(&w.base, EK_S("EXPORTS\n"), SP_NULLPTR);
  sp_da_for(names, i) sp_fmt_io(&w.base, "  {}\n", EK_STR(names[i]));
  return ek_build_write_if_changed(b, out, sp_io_dyn_mem_writer_as_str(&w)) ? 0 : 1;
}

static void ek_build_hot_ensure_engine_objs(ek_build_t *b, ek_build_engine_t *e) {
  const c8 *ext = b->target == EK_BUILD_WINDOWS ? ".obj" : ".o";
  if (!e->vendors.len) {
    e->vendors = ek_build_add_compile(b, EK_F(b, "{}/ek_vendors.c", EK_STR(e->dir)), EK_S("ek_vendors"), e->compile, ext);
  }
  if (!e->object.len) {
    ek_build_strs_t engine_flags = ek_build_list(b);
    ek_build_push_all(&engine_flags, e->compile);
    sp_da_push(engine_flags, EK_S("-DEK_VENDORS_SEPARATE"));
    e->object = ek_build_add_compile(b, EK_F(b, "{}/ek_engine.c", EK_STR(e->dir)), EK_S("ek_engine"), engine_flags, ext);
  }
}

static void ek_build_hot_plan_host(ek_build_t *b, ek_build_engine_t *e) {
  if (e->host_exe.len) return;
  const c8 *ext = b->target == EK_BUILD_WINDOWS ? ".obj" : ".o";
  ek_build_hot_ensure_engine_objs(b, e);
  sp_str_t host_obj = ek_build_add_compile(b, EK_F(b, "{}/api/ek_hot_host.c", EK_STR(e->dir)), EK_S("ek_hot_host"), e->compile, ext);

  if (b->target == EK_BUILD_LINUX) {
    const c8 *const sanitizers[EK_BUILD_MODES] = { "", "-fsanitize=address,undefined", "", "-fsanitize=thread" };
    e->host_exe = EK_F(b, "{}/ek_host", EK_STR(b->out));
    ek_build_job_t s = { .verb = "link", .out = e->host_exe, .args = ek_build_list(b), .inputs = ek_build_list(b) };
    sp_da_push(s.inputs, e->vendors);
    sp_da_push(s.inputs, e->object);
    sp_da_push(s.inputs, host_obj);
    sp_da_push(s.args, b->cc);
    if (ek_build_is_file("/usr/bin/ld.lld")) sp_da_push(s.args, EK_S("-fuse-ld=lld"));
    ek_build_push_words(b, &s.args, sp_cstr_as_str(sanitizers[b->mode]));
    sp_da_push(s.args, EK_S("-Wl,--export-dynamic"));
    ek_build_push_all(&s.args, s.inputs);
    sp_da_push(s.args, EK_S("-o"));
    sp_da_push(s.args, s.out);
    ek_build_push_words(b, &s.args, EK_S("-ldl -lpthread -lm"));
    ek_build_add(b, s);
    return;
  }

  // Windows: generate ek_host.def from engine+vendor objects, then link ek_host.exe + ek_host.lib.
  sp_str_t def_path = EK_F(b, "{}/obj/ek_host.def", EK_STR(b->out));
  ek_build_job_t def = { .verb = "exports", .out = def_path, .inputs = ek_build_list(b), .args = ek_build_list(b) };
  sp_da_push(def.inputs, e->object);
  sp_da_push(def.inputs, e->vendors);
  sp_da_push(def.args, b->exe);
  sp_da_push(def.args, EK_S("_ek_hot_def"));
  sp_da_push(def.args, def_path);
  sp_da_push(def.args, e->object);
  sp_da_push(def.args, e->vendors);
  ek_build_add(b, def);

  e->hot_dll_stub = ek_build_add_compile(b, EK_F(b, "{}/api/ek_hot_dll.c", EK_STR(e->dir)), EK_S("ek_hot_dll"), e->compile, ".obj");
  e->host_exe = EK_F(b, "{}/ek_host.exe", EK_STR(b->out));
  e->host_lib = EK_F(b, "{}/obj/ek_host.lib", EK_STR(b->out));
  sp_str_t manifest = EK_F(b, "{}/platform/win32/ek_win32.manifest", EK_STR(e->dir));
  bool arm64 = b->arch == EK_BUILD_ARM64;
  bool cross = ek_build_host() != EK_BUILD_WINDOWS;

  ek_build_job_t s = { .verb = "link", .out = e->host_exe, .inputs = ek_build_list(b),
    .args = ek_build_words(b, "lld-link /nologo /entry:ek_win32_entry /nodefaultlib /stack:0x200000,0x200000 /dynamicbase "
                              "/highentropyva /nxcompat /release /brepro /opt:ref /pdbaltpath:%_PDB% /manifest:embed /debug:full /subsystem:console,10.0") };
  sp_da_push(s.args, arm64 ? EK_S("/machine:arm64") : EK_S("/machine:x64"));
  sp_da_push(s.args, EK_F(b, "/manifestinput:{}", EK_STR(manifest)));
  sp_da_push(s.args, EK_F(b, "/def:{}", EK_STR(def_path)));
  sp_da_push(s.args, EK_F(b, "/implib:{}", EK_STR(e->host_lib)));
  sp_da_push(s.args, EK_F(b, "/out:{}", EK_STR(e->host_exe)));
  sp_da_push(s.args, EK_F(b, "/pdb:{}/ek_host.pdb", EK_STR(b->out)));
  sp_da_push(s.inputs, e->vendors);
  sp_da_push(s.inputs, e->object);
  sp_da_push(s.inputs, host_obj);
  sp_da_push(s.args, e->vendors);
  sp_da_push(s.args, e->object);
  sp_da_push(s.args, host_obj);
  for (u32 k = 0; k < sizeof(ek_build_windows_libs) / sizeof(ek_build_windows_libs[0]); k++) {
    const c8 *lib = ek_build_windows_libs[k];
    if (e->import_dir.len) {
      sp_str_t path = EK_F(b, "{}/{}.lib", EK_STR(e->import_dir), EK_CSTR(lib));
      sp_da_push(s.args, path);
      sp_da_push(s.inputs, path);
    } else if (cross) sp_da_push(s.args, EK_F(b, "{}/lib{}.a", EK_STR(e->wine_lib), EK_CSTR(lib)));
    else if (sp_cstr_equal(lib, "ucrtbase")) sp_da_push(s.args, EK_S("ucrt.lib"));
    else if (sp_cstr_equal(lib, "kernelbase")) sp_da_push(s.args, EK_S("synchronization.lib"));
    else sp_da_push(s.args, EK_F(b, "{}.lib", EK_CSTR(lib)));
  }
  sp_da_push(s.inputs, def_path);
  sp_da_push(s.inputs, manifest);
  ek_build_add(b, s);
}

static void ek_build_hot_plan_game(ek_build_t *b, ek_build_engine_t *e, const ek_build_program_t *p, const ek_build_game_t *g) {
  ek_build_hot_plan_host(b, e);
  const c8 *ext = b->target == EK_BUILD_WINDOWS ? ".obj" : ".o";
  ek_build_strs_t flags = ek_build_list(b), objects = ek_build_list(b);
  ek_build_push_all(&flags, e->compile);
  if (b->target == EK_BUILD_LINUX) sp_da_push(flags, EK_S("-fPIC"));
  ek_build_push_all(&flags, ek_build_words(b, g->flags));
  sp_str_t name = EK_F(b, "{}_hot", EK_CSTR(g->name));
  sp_da_push(objects, ek_build_add_compile(b, sp_cstr_as_str(g->source), name, flags, ext));
  for (u32 i = 0; i < EK_BUILD_MAX && g->sources[i]; i++) {
    sp_str_t part = EK_F(b, "{}.{}", EK_STR(name), sp_fmt_uint(i));
    sp_da_push(objects, ek_build_add_compile(b, sp_cstr_as_str(g->sources[i]), part, flags, ext));
  }

  ek_build_hot_game_t hg = { .program = p, .game = g, .objects = objects };
  if (b->target == EK_BUILD_LINUX) {
    hg.staged = EK_F(b, "{}/obj/{}_hot.so", EK_STR(b->out), EK_CSTR(g->name));
    ek_build_job_t s = { .verb = "link", .out = hg.staged, .args = ek_build_list(b), .inputs = ek_build_list(b) };
    sp_da_push(s.args, b->cc);
    if (ek_build_is_file("/usr/bin/ld.lld")) sp_da_push(s.args, EK_S("-fuse-ld=lld"));
    sp_da_push(s.args, EK_S("-shared"));
    ek_build_push_all(&s.args, objects);
    ek_build_push_all(&s.inputs, objects);
    sp_da_push(s.args, EK_S("-o"));
    sp_da_push(s.args, s.out);
    ek_build_push_words(b, &s.args, EK_S("-lm"));
    ek_build_push_all(&s.args, ek_build_words(b, g->libs));
    ek_build_add(b, s);
  }
  sp_da_push(e->hot_games, hg);
}

static bool ek_build_hot_parse(sp_str_t text, u64 *seq, u64 *hash, sp_str_t *mod) {
  *seq = 0;
  *hash = 0;
  *mod = (sp_str_t){0};
  sp_str_split_it_t it = sp_str_split_it(text, '\n');
  sp_str_t line = {0};
  while (sp_str_split_it_next(&it, &line)) {
    line = sp_str_trim(line);
    if (sp_str_starts_with(line, EK_S("seq "))) sp_parse_u64_ex(sp_str_trim(sp_str_sub(line, 4, (s32)line.len - 4)), seq);
    else if (sp_str_starts_with(line, EK_S("hash "))) sp_parse_u64_ex(sp_str_trim(sp_str_sub(line, 5, (s32)line.len - 5)), hash);
    else if (sp_str_starts_with(line, EK_S("module "))) *mod = sp_str_trim(sp_str_sub(line, 7, (s32)line.len - 7));
  }
  return *seq > 0 && mod->len > 0;
}

static bool ek_build_hot_source_has(ek_build_t *b, const ek_build_game_t *g, sp_str_t needle) {
  sp_str_t text = {0};
  if (sp_fs_read(b->mem, sp_cstr_as_str(g->source), &text) == SP_OK && sp_str_contains(text, needle)) return true;
  for (u32 i = 0; i < EK_BUILD_MAX && g->sources[i]; i++) {
    if (sp_fs_read(b->mem, sp_cstr_as_str(g->sources[i]), &text) == SP_OK && sp_str_contains(text, needle)) return true;
  }
  return false;
}

static bool ek_build_hot_link_win_dll(ek_build_t *b, ek_build_engine_t *e, const ek_build_hot_game_t *hg, sp_str_t dll_out, sp_str_t pdb_out) {
  bool arm64 = b->arch == EK_BUILD_ARM64;
  bool cross = ek_build_host() != EK_BUILD_WINDOWS;
  ek_build_strs_t args = ek_build_words(b, "lld-link /nologo /dll /noentry /nodefaultlib /dynamicbase /highentropyva /nxcompat "
                                           "/brepro /pdbaltpath:%_PDB% /debug:full");
  sp_da_push(args, arm64 ? EK_S("/machine:arm64") : EK_S("/machine:x64"));
  sp_da_push(args, EK_F(b, "/out:{}", EK_STR(dll_out)));
  sp_da_push(args, EK_F(b, "/pdb:{}", EK_STR(pdb_out)));
  ek_build_push_words(b, &args, EK_S("/export:ek_game_init /export:ek_game_frame /export:ek_game_shutdown"));
  if (ek_build_hot_source_has(b, hg->game, EK_S("ek_game_before_reload"))) sp_da_push(args, EK_S("/export:ek_game_before_reload"));
  if (ek_build_hot_source_has(b, hg->game, EK_S("ek_game_after_reload"))) sp_da_push(args, EK_S("/export:ek_game_after_reload"));
  if (ek_build_hot_source_has(b, hg->game, EK_S("EK_GAME_STATE("))) sp_da_push(args, EK_S("/export:ek_game_state_type"));
  ek_build_push_all(&args, hg->objects);
  sp_da_push(args, e->hot_dll_stub);
  sp_da_push(args, e->host_lib);
  const c8 *dll_libs[2] = { "ucrtbase", "kernel32" };
  for (u32 k = 0; k < 2; k++) {
    if (e->import_dir.len) sp_da_push(args, EK_F(b, "{}/{}.lib", EK_STR(e->import_dir), EK_CSTR(dll_libs[k])));
    else if (cross) sp_da_push(args, EK_F(b, "{}/lib{}.a", EK_STR(e->wine_lib), EK_CSTR(dll_libs[k])));
    else if (sp_cstr_equal(dll_libs[k], "ucrtbase")) sp_da_push(args, EK_S("ucrt.lib"));
    else sp_da_push(args, EK_F(b, "{}.lib", EK_CSTR(dll_libs[k])));
  }
  ek_build_push_all(&args, ek_build_words(b, hg->game->libs));
  return ek_build_exec_args(b, args, SP_NULLPTR, b->root) == 0;
}

// Publishes versioned <name>_<seq>.so/.dll and atomically updates <name>.hot whenever outputs changed.
static bool ek_build_hot_publish(ek_build_t *b, ek_build_engine_t *e) {
  if (!e->hot || !sp_da_size(e->hot_games)) return true;
  bool win = b->target == EK_BUILD_WINDOWS;
  sp_da_for(e->hot_games, i) {
    const ek_build_hot_game_t *hg = &e->hot_games[i];
    u64 hash = 14695981039346656037ull;
    if (!win) {
      hash = ek_build_hash_file(b, hg->staged);
    } else {
      sp_da_for(hg->objects, k) hash ^= ek_build_hash_file(b, hg->objects[k]) * 1099511628211ull;
      hash ^= ek_build_hash_file(b, e->host_lib) * 1099511628211ull;
    }
    if (!hash) hash = 1u;

    sp_str_t sentinel = EK_F(b, "{}/{}.hot", EK_STR(b->out), EK_CSTR(hg->game->name));
    u64 prev_seq = 0, prev_hash = 0;
    sp_str_t prev_mod = {0}, old_text = {0};
    bool had = sp_fs_read(b->mem, sentinel, &old_text) == SP_OK && ek_build_hot_parse(old_text, &prev_seq, &prev_hash, &prev_mod);
    bool mod_exists = had && ek_build_has_file(EK_F(b, "{}/{}", EK_STR(b->out), EK_STR(prev_mod)));
    if (had && mod_exists && prev_hash == hash && !b->force) continue;

    u64 seq = prev_seq + 1u;
    sp_str_t mod_name = EK_F(b, "{}_{}.{}", EK_CSTR(hg->game->name), sp_fmt_uint(seq), EK_CSTR(win ? "dll" : "so"));
    sp_str_t mod_path = EK_F(b, "{}/{}", EK_STR(b->out), EK_STR(mod_name));

    if (!win) {
      sp_str_t tmp = EK_F(b, "{}.tmp", EK_STR(mod_path));
      sp_str_t bytes = {0};
      if (sp_fs_read(b->mem, hg->staged, &bytes) != SP_OK || !ek_build_write(tmp, bytes) || ek_build_move(tmp, mod_path) != SP_OK) {
        EK_ERROR(b, "hot: couldn't publish {}", EK_STR(mod_path));
        return false;
      }
    } else {
      sp_str_t pdb_path = EK_F(b, "{}/{}_{}.pdb", EK_STR(b->out), EK_CSTR(hg->game->name), sp_fmt_uint(seq));
      if (!ek_build_hot_link_win_dll(b, e, hg, mod_path, pdb_path)) {
        EK_ERROR(b, "hot: failed to link {}", EK_STR(mod_path));
        return false;
      }
    }

    sp_str_t sentinel_tmp = EK_F(b, "{}.tmp", EK_STR(sentinel));
    sp_str_t content = EK_F(b, "seq {}\nmodule {}\nhash {}\n", sp_fmt_uint(seq), EK_STR(mod_name), sp_fmt_uint(hash));
    if (!ek_build_write(sentinel_tmp, content) || ek_build_move(sentinel_tmp, sentinel) != SP_OK) {
      EK_ERROR(b, "hot: couldn't write {}", EK_STR(sentinel));
      return false;
    }
    ek_build_say(b, EK_BUILD_GOOD, EK_F(b, "hot: published {} (seq {})", EK_STR(mod_name), sp_fmt_uint(seq)));
  }
  return true;
}

// --- watcher for `./build run -hot <game>` ---

typedef struct {
  sp_str_t path;
  s64 size, sec, nsec;
} ek_hot_watch_t;

static void ek_build_hot_watch_add(ek_build_t *b, sp_da(ek_hot_watch_t) *list, ek_hot_seen_t *seen, sp_str_t path) {
  if (!path.len || sp_str_ht_get(*seen, path) != SP_NULLPTR) return;
  sp_sys_file_meta_t meta = {0};
  if (sp_fs_get_path_metadata(path, &meta) != SP_OK || meta.kind != SP_FS_KIND_FILE) return;
  sp_str_t copy = sp_str_copy(b->mem, path);
  sp_str_ht_insert(*seen, copy, true);
  ek_hot_watch_t w = { .path = copy, .size = (s64)meta.size, .sec = meta.mtime.tv_sec, .nsec = meta.mtime.tv_nsec };
  sp_da_push(*list, w);
}

static void ek_build_hot_watch_dir(ek_build_t *b, sp_da(ek_hot_watch_t) *list, ek_hot_seen_t *seen, sp_str_t dir, bool recurse) {
  if (!dir.len || !ek_build_has_dir(dir)) return;
  ek_build_strs_t files = ek_build_dir(b, dir, SP_FS_KIND_FILE, recurse);
  sp_da_for(files, i) ek_build_hot_watch_add(b, list, seen, EK_F(b, "{}/{}", EK_STR(dir), EK_STR(files[i])));
}

static sp_da(ek_hot_watch_t) ek_build_hot_watch_collect(ek_build_t *b, ek_build_engine_t *e, const ek_build_game_t *g) {
  sp_da(ek_hot_watch_t) list = sp_da_new(b->mem, ek_hot_watch_t);
  ek_hot_seen_t seen = SP_NULLPTR;
  sp_str_ht_init(b->mem, seen);
  const c8 *ext = b->target == EK_BUILD_WINDOWS ? ".obj" : ".o";
  sp_str_t dep = EK_F(b, "{}/obj/{}_hot{}.d", EK_STR(b->out), EK_CSTR(g->name), EK_CSTR(ext));
  ek_build_strs_t deps = ek_build_list(b);
  ek_build_parse_depfile(b, dep, &deps);
  sp_da_for(deps, i) ek_build_hot_watch_add(b, &list, &seen, deps[i]);
  for (u32 i = 0; i < EK_BUILD_MAX && g->sources[i]; i++) {
    sp_str_t pdep = EK_F(b, "{}/obj/{}_hot.{}{}.d", EK_STR(b->out), EK_CSTR(g->name), sp_fmt_uint(i), EK_CSTR(ext));
    ek_build_strs_t pdeps = ek_build_list(b);
    ek_build_parse_depfile(b, pdep, &pdeps);
    sp_da_for(pdeps, k) ek_build_hot_watch_add(b, &list, &seen, pdeps[k]);
  }
  ek_build_hot_watch_add(b, &list, &seen, sp_cstr_as_str(g->source));
  ek_build_hot_watch_dir(b, &list, &seen, EK_F(b, "{}/shaders", EK_STR(e->dir)), false);
  if (g->dir) ek_build_hot_watch_dir(b, &list, &seen, sp_cstr_as_str(g->dir), false);
  if (g->data) ek_build_hot_watch_dir(b, &list, &seen, sp_cstr_as_str(g->data), true);
  if (g->assets) ek_build_hot_watch_dir(b, &list, &seen, sp_cstr_as_str(g->assets), true);
  return list;
}

static bool ek_build_hot_watch_changed(sp_da(ek_hot_watch_t) list, sp_str_t *first_changed) {
  sp_da_for(list, i) {
    sp_sys_file_meta_t meta = {0};
    if (sp_fs_get_path_metadata(list[i].path, &meta) != SP_OK) continue;
    if ((s64)meta.size != list[i].size || meta.mtime.tv_sec != list[i].sec || meta.mtime.tv_nsec != list[i].nsec) {
      *first_changed = list[i].path;
      return true;
    }
  }
  return false;
}

static s32 ek_build_run_hot(ek_build_t *b, ek_build_engine_t *e, const ek_build_program_t *p, const ek_build_game_t *g, ek_build_strs_t args) {
  bool win = b->target == EK_BUILD_WINDOWS;
  bool wine = win && ek_build_host() != EK_BUILD_WINDOWS;
  sp_str_t host_path = EK_F(b, "{}/{}", EK_STR(b->root), EK_STR(e->host_exe));
  sp_str_t sentinel_rel = EK_F(b, "{}/{}.hot", EK_STR(b->out), EK_CSTR(p->name));
  sp_str_t sentinel_env = wine ? EK_F(b, "Z:{}/{}", EK_STR(b->root), EK_STR(sentinel_rel))
                               : EK_F(b, "{}/{}", EK_STR(b->root), EK_STR(sentinel_rel));

  sp_ps_config_t config = { .dyn_args = ek_build_list(b), .cwd = b->start_dir };
  u32 env_n = 0;
  config.env.extra[env_n++] = (sp_env_var_t){ EK_S("EK_HOT_FILE"), sentinel_env };
  if (wine) {
    if (!ek_build_need(b, "wine", "Windows programs run under it here")) return 127;
    sp_str_t prefix = sp_os_env_get(EK_S("EK_WINEPREFIX")), debug = sp_os_env_get(EK_S("WINEDEBUG"));
    if (!prefix.len) prefix = EK_F(b, "{}/out/wineprefix", EK_STR(b->root));
    config.command = EK_S("wine");
    sp_da_push(config.dyn_args, host_path);
    config.env.extra[env_n++] = (sp_env_var_t){ EK_S("WINEPREFIX"), prefix };
    config.env.extra[env_n++] = (sp_env_var_t){ EK_S("WINEDEBUG"), debug.len ? debug : EK_S("-all") };
  } else {
    config.command = host_path;
  }
  ek_build_push_all(&config.dyn_args, args);

  sp_ps_t ps = sp_ps_create(b->mem, config);
  if (!ps.os) {
    EK_ERROR(b, "can't start {}", EK_STR(host_path));
    return 127;
  }

  bool watch = sp_os_env_get(EK_S("EK_HOT_NO_WATCH")).len == 0 && sp_os_env_get(EK_S("EK_HEADLESS")).len == 0;
  sp_da(ek_hot_watch_t) watched = watch ? ek_build_hot_watch_collect(b, e, g) : SP_NULLPTR;
  if (watch) EK_SAY(b, "Watching {} files for {} (edit and save to hot-reload; Ctrl+C stops)", sp_fmt_uint(sp_da_size(watched)), EK_CSTR(p->name));

  // Build command used whenever a watched file changes.
  ek_build_strs_t rebuild = ek_build_list(b);
  sp_da_push(rebuild, b->exe);
  sp_da_push(rebuild, EK_S("-hot"));
  if (b->mode != EK_BUILD_DEFAULT) sp_da_push(rebuild, EK_F(b, "-{}", EK_CSTR(ek_build_mode_names[b->mode])));
  if (win) sp_da_push(rebuild, EK_S("-windows"));
  if (win && b->arch == EK_BUILD_ARM64) sp_da_push(rebuild, EK_S("-arm64"));
  if (!sp_str_equal_cstr(b->cc, "clang")) {
    sp_da_push(rebuild, EK_S("-cc"));
    sp_da_push(rebuild, b->cc);
  }
  if (b->ci) sp_da_push(rebuild, EK_S("-ci"));
  sp_da_for(b->defines, i) sp_da_push(rebuild, b->defines[i]);
  sp_da_push(rebuild, sp_cstr_as_str(p->name));

  ek_build_catch_interrupt(true);
  s32 code = 0;
  for (;;) {
    sp_ps_status_t st = sp_ps_poll(&ps, 150);
    if (st.state == SP_PS_STATE_DONE) {
      code = st.exit_code;
      break;
    }
    if (ek_build_interrupted()) {
      sp_ps_kill(&ps);
      sp_ps_wait(&ps);
      code = 130;
      break;
    }
    sp_str_t changed = {0};
    if (watch && ek_build_hot_watch_changed(watched, &changed)) {
      sp_sleep_ms(50.0); // debounce multi-file editor saves
      EK_SAY(b, "Changed: {} — rebuilding...", EK_STR(changed));
      s32 rc = ek_build_exec_args(b, rebuild, SP_NULLPTR, b->root);
      ek_build_catch_interrupt(true);
      if (rc != 0) ek_build_say(b, EK_BUILD_DIM, EK_S("build failed; game stays on previous version (waiting for next save)"));
      watched = ek_build_hot_watch_collect(b, e, g);
    }
  }
  ek_build_catch_interrupt(false);
  return code < 0 ? 128 - code : code;
}
