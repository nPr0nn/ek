// What there is to build: programs, libraries and loose steps, and how the
// builder itself compiles and links them. ek_build_make turns them into steps.
//
// Unity fragment of ek_build.c.

// A program by its name; else whatever an extension makes of the name (a game's folder).
const ek_build_program_t *ek_build_find(ek_build_t *b, sp_str_t name) {
  while (name.len > 1 && (name.data[name.len - 1] == '/' || name.data[name.len - 1] == '\\')) name.len--;
  sp_da_for(b->programs, i) if (sp_str_equal_cstr(name, b->programs[i]->name)) return b->programs[i];
  return b->find ? b->find(b, name) : SP_NULLPTR;
}

static bool ek_build_is_group(ek_build_t *b, sp_str_t name) {
  sp_da_for(b->programs, i) if (b->programs[i]->group && sp_str_equal_cstr(name, b->programs[i]->group)) return true;
  return false;
}

// The file a program (or a library) is linked to.
sp_str_t ek_build_program_path(ek_build_t *b, const ek_build_program_t *p) {
  sp_str_t dir = p->out_dir ? sp_cstr_as_str(p->out_dir) : b->out;
  const c8 *ext = p->library ? ".a" : b->target == EK_BUILD_WINDOWS ? ".exe" : b->target == EK_BUILD_WEB ? ".wasm" : "";
  return EK_F(b, "{}/{}{}{}", EK_STR(dir), EK_CSTR(p->library ? "lib" : ""), EK_CSTR(p->name), EK_CSTR(ext));
}

bool ek_build_is_gcc(const ek_build_t *b) {
  if (b->compiler.len) return !sp_str_contains(b->compiler, EK_S("clang"));
  return sp_str_contains(b->cc, EK_S("gcc"));
}

static const c8 *ek_build_mode_flags(const ek_build_t *b) {
  bool windows = ek_build_host() == EK_BUILD_WINDOWS; // no UBSan runtime to count on there
  bool gcc = ek_build_is_gcc(b);
  switch (b->mode) {
    case EK_BUILD_VERIFICATION:
      if (windows) return "-gline-tables-only -O1";
      return gcc ? "-g1 -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all"
                 : "-gline-tables-only -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all";
    case EK_BUILD_DEFAULT: return "-g -O0";
    case EK_BUILD_TSAN: return gcc ? "-g1 -O1 -fno-omit-frame-pointer -fsanitize=thread"
                                   : "-gline-tables-only -O1 -fno-omit-frame-pointer -fsanitize=thread";
    default: return "-O2";
  }
}

static const c8 *ek_build_mode_link(const ek_build_t *b) {
  if (ek_build_host() == EK_BUILD_WINDOWS) return "";
  return b->mode == EK_BUILD_VERIFICATION ? "-fsanitize=address,undefined" : b->mode == EK_BUILD_TSAN ? "-fsanitize=thread" : "";
}

// The builder's own plan: clang on every source, then a link (or an archive).
static bool ek_build_plan(ek_build_t *b, const ek_build_program_t *p) {
  if (b->target != ek_build_host()) return true; // this machine only
  ek_build_strs_t flags = ek_build_list(b);
  if (!p->plain) ek_build_push_words(b, &flags, sp_cstr_as_str(ek_build_mode_flags(b)));
  ek_build_push_all(&flags, ek_build_words(b, p->flags));
  ek_build_push_common(b, &flags);
  ek_build_strs_t inputs = ek_build_list(b);
  for (u32 i = 0; i < EK_BUILD_MAX && p->sources[i]; i++) {
    // One object folder per program: the same source may be in several, with other flags.
    sp_str_t name = EK_F(b, "{}/{}", EK_CSTR(p->name), EK_CSTR(p->sources[i]));
    for (u32 k = sp_cstr_len(p->name) + 1u; k < name.len; k++) {
      if (name.data[k] == '/' || name.data[k] == '\\' || name.data[k] == ':') ((c8 *)name.data)[k] = '_';
    }
    sp_da_push(inputs, ek_build_add_compile(b, sp_cstr_as_str(p->sources[i]), name, flags, ".o"));
  }
  if (!sp_da_size(inputs)) {
    EK_ERROR(b, "{} has no sources", EK_CSTR(p->name));
    return false;
  }
  ek_build_job_t link = { .out = ek_build_program_path(b, p), .inputs = inputs, .verb = "link" };
  if (p->library) {
    const c8 *ar = ek_build_is_gcc(b) || !ek_build_on_path(b, EK_S("llvm-ar")) ? "ar" : "llvm-ar";
    if (!ek_build_need(b, ar, sp_cstr_equal(ar, "llvm-ar") ? "it comes with LLVM" : "it comes with binutils")) return false;
    link.args = ek_build_list(b);
    sp_da_push(link.args, sp_cstr_as_str(ar));
    sp_da_push(link.args, EK_S("rcs"));
    sp_da_push(link.args, link.out);
    ek_build_push_all(&link.args, inputs);
    ek_build_add(b, link);
    return true;
  }
  for (u32 i = 0; i < sizeof(p->uses) / sizeof(p->uses[0]) && p->uses[i]; i++) {
    const ek_build_program_t *lib = ek_build_find(b, sp_cstr_as_str(p->uses[i]));
    if (!lib || !lib->library) {
      EK_ERROR(b, "{} uses {}, which isn't a library declared with ek_build_library", EK_CSTR(p->name), EK_CSTR(p->uses[i]));
      return false;
    }
    if (!ek_build_plan(b, lib)) return false;
    sp_da_push(inputs, ek_build_program_path(b, lib));
    link.inputs = inputs;
  }
  link.args = ek_build_list(b);
  sp_da_push(link.args, b->cc);
  if (!p->plain) ek_build_push_words(b, &link.args, sp_cstr_as_str(ek_build_mode_link(b)));
  ek_build_push_all(&link.args, inputs);
  sp_da_push(link.args, EK_S("-o"));
  sp_da_push(link.args, link.out);
  ek_build_push_all(&link.args, ek_build_words(b, p->libs));
  ek_build_add(b, link);
  return true;
}

static void ek_build_json(sp_io_writer_t *w, sp_str_t s) {
  sp_io_write_str(w, EK_S("\""), SP_NULLPTR);
  for (u32 i = 0; i < s.len; i++) {
    if (s.data[i] == '"' || s.data[i] == '\\') sp_io_write_str(w, EK_S("\\"), SP_NULLPTR);
    sp_io_write_str(w, sp_str_sub(s, (s32)i, 1), SP_NULLPTR);
  }
  sp_io_write_str(w, EK_S("\""), SP_NULLPTR);
}

// For editors (clangd): from this machine's default build of everything.
static void ek_build_compile_commands(ek_build_t *b) {
  sp_io_dyn_mem_writer_t out;
  sp_io_dyn_mem_writer_init(b->mem, &out);
  const c8 *between = "[\n";
  sp_da_for(b->jobs_list, i) {
    ek_build_job_t *s = &b->jobs_list[i];
    if (!s->color) continue; // not a compile
    sp_io_write_str(&out.base, sp_cstr_as_str(between), SP_NULLPTR);
    sp_io_write_str(&out.base, EK_S("  { \"directory\": "), SP_NULLPTR);
    ek_build_json(&out.base, b->root);
    sp_io_write_str(&out.base, EK_S(", \"file\": "), SP_NULLPTR);
    ek_build_json(&out.base, s->inputs[0]);
    sp_io_write_str(&out.base, EK_S(", \"arguments\": ["), SP_NULLPTR);
    sp_da_for(s->args, k) {
      if (k) sp_io_write_str(&out.base, EK_S(", "), SP_NULLPTR);
      ek_build_json(&out.base, s->args[k]);
    }
    sp_io_write_str(&out.base, EK_S("] }"), SP_NULLPTR);
    between = ",\n";
  }
  sp_io_write_str(&out.base, EK_S("\n]\n"), SP_NULLPTR);
  ek_build_write_if_changed(b, EK_S("compile_commands.json"), sp_io_dyn_mem_writer_as_str(&out));
}

static bool ek_build_make_list(ek_build_t *b, ek_build_strs_t wanted);

bool ek_build_make(ek_build_t *b, const c8 *names) {
  ek_build_strs_t wanted = ek_build_words(b, names);
  return ek_build_make_list(b, wanted);
}

static bool ek_build_make_list(ek_build_t *b, ek_build_strs_t wanted) {
  bool all = !sp_da_size(wanted);
  sp_da(const ek_build_program_t *) programs = sp_da_new(b->mem, const ek_build_program_t *);
  sp_da_for(wanted, i) {
    if (ek_build_is_group(b, wanted[i])) {
      sp_da_for(b->programs, k) {
        const ek_build_program_t *p = b->programs[k];
        if (p->group && sp_str_equal_cstr(wanted[i], p->group)) sp_da_push(programs, p);
      }
      continue;
    }
    const ek_build_program_t *p = ek_build_find(b, wanted[i]);
    if (!p) {
      if (!b->explained) ek_build_say_unknown(b, wanted[i], !i && sp_da_size(b->words) && sp_str_equal(b->words[0], wanted[i]));
      return false;
    }
    if (!p->plan && b->target != ek_build_host()) {
      EK_ERROR(b, "{} builds for this machine only, not for {}", EK_CSTR(p->name), EK_CSTR(ek_build_target_names[b->target]));
      return false;
    }
    sp_da_push(programs, p);
  }
  if (all) sp_da_for(b->programs, i) if (!b->programs[i]->group) sp_da_push(programs, (const ek_build_program_t *)b->programs[i]);

  if (!b->loaded) {
    const c8 *cc = ek_build_cstr(b, b->cc);
    if (!ek_build_need(b, cc, "install it, put it on PATH, or pick another compiler with -cc")) return false;
    b->compiler = sp_cstr_as_str(ek_build_capture(b, ek_build_text(b, "{} --version", EK_CSTR(cc))));
    if (!b->compiler.len) {
      EK_ERROR(b, "{} is there but doesn't run (try {} --version)", EK_CSTR(cc), EK_CSTR(cc));
      return false;
    }
    sp_str_ht_init(b->mem, b->records);
    sp_str_ht_init(b->mem, b->files);
    ek_build_db_load(b);
    b->loaded = true;
  }
  sp_str_ht_for(b->files, it) sp_str_ht_it_getp(b->files, it)->seen = false;
  b->jobs_list = sp_da_new(b->mem, ek_build_job_t);
  b->built = b->failed = 0;
  b->builds++;
  b->planning = true;
  sp_da_for(b->declared, i) ek_build_add(b, b->declared[i]);
  b->own_steps = (u32)sp_da_size(b->jobs_list);
  bool ok = true;
  sp_da_for(programs, i) ok = ok && (programs[i]->plan ? programs[i]->plan : ek_build_plan)(b, programs[i]);
  b->planning = false;
  if (!ok) return false;
  if (!sp_da_size(b->jobs_list)) {
    EK_SAY(b, "There is nothing to build{}.", EK_CSTR(sp_da_size(b->programs) ? " for this target" : ": build.c declares no programs"));
    return true;
  }
  if (all && b->target == ek_build_host() && b->mode == EK_BUILD_DEFAULT) ek_build_compile_commands(b);
  return ek_build_run_jobs(b) && (!b->after || b->after(b));
}

// --- declaring ---

ek_build_program_t *ek_build_program(ek_build_t *b, const ek_build_program_t *program) {
  ek_build_program_t *p = sp_alloc_type(b->mem, ek_build_program_t);
  *p = *program;
  if (!p->name || !p->name[0]) {
    EK_ERROR(b, "a program has no name");
    sp_sys_exit(2);
  }
  sp_da_for(b->programs, i) if (sp_cstr_equal(b->programs[i]->name, p->name)) {
    EK_ERROR(b, "two programs are called {}", EK_CSTR(p->name));
    sp_sys_exit(2);
  }
  sp_da_push(b->programs, p);
  return p;
}

ek_build_program_t *ek_build_library(ek_build_t *b, const ek_build_program_t *library) {
  ek_build_program_t *p = ek_build_program(b, library);
  p->library = true;
  return p;
}

void ek_build_command(ek_build_t *b, const c8 *name, const c8 *help, ek_build_command_fn *fn) {
  ek_build_command_t c = { name, help, fn };
  sp_da_push(b->commands, c);
}

void ek_build_step(ek_build_t *b, const ek_build_step_t *step) {
  ek_build_job_t job = { .out = sp_cstr_as_str(step->output), .args = ek_build_list(b), .inputs = ek_build_list(b) };
  if (step->depfile) job.depfile = sp_cstr_as_str(step->depfile);
  for (u32 i = 0; i < EK_BUILD_MAX && step->args[i]; i++) sp_da_push(job.args, sp_cstr_as_str(step->args[i]));
  for (u32 i = 0; i < EK_BUILD_MAX && step->inputs[i]; i++) sp_da_push(job.inputs, sp_cstr_as_str(step->inputs[i]));
  ek_build_add(b, job);
}

void ek_build_copy(ek_build_t *b, const c8 *from, const c8 *to) {
  ek_build_add_copy(b, sp_str_copy(b->mem, sp_cstr_as_str(from)), sp_str_copy(b->mem, sp_cstr_as_str(to)));
}

void ek_build_copy_dir(ek_build_t *b, const c8 *from, const c8 *to) {
  ek_build_add_copy_dir(b, sp_str_copy(b->mem, sp_cstr_as_str(from)), sp_str_copy(b->mem, sp_cstr_as_str(to)));
}

void ek_build_each_dir(ek_build_t *b, const c8 *dir, void (*declare)(ek_build_t *b, const c8 *name, const c8 *path)) {
  ek_build_strs_t names = ek_build_dir(b, sp_cstr_as_str(dir), SP_FS_KIND_DIR, false);
  sp_da_for(names, i) {
    sp_str_t path = EK_F(b, "{}/{}", EK_CSTR(dir), EK_STR(names[i]));
    if (ek_build_has_file(EK_F(b, "{}/main.c", EK_STR(path)))) declare(b, ek_build_cstr(b, names[i]), ek_build_cstr(b, path));
  }
}
