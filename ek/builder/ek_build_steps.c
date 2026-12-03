// Steps: adding them, and running them side by side.
//
// Unity fragment of ek_build.c.

static s32 ek_build_find_job(ek_build_t *b, sp_str_t out) {
  sp_da_for(b->jobs_list, i) if (sp_str_equal(b->jobs_list[i].out, out)) return (s32)i;
  return -1;
}

// Added while planning it is part of this build; before, of every one.
u32 ek_build_add(ek_build_t *b, ek_build_job_t job) {
  if (!job.inputs) job.inputs = ek_build_list(b);
  if (!job.args) job.args = ek_build_list(b);
  if (!job.verb) job.verb = sp_da_size(job.args) ? "make" : "copy";
  if (!job.label.len) job.label = job.out;
  if (sp_str_starts_with(job.label, EK_S("./"))) job.label = sp_str_sub(job.label, 2, (s32)job.label.len - 2);
  if (!b->planning) {
    sp_da_push(b->declared, job);
    return 0;
  }
  s32 have = ek_build_find_job(b, job.out);
  if (have >= 0) return (u32)have;
  sp_da_push(b->jobs_list, job);
  return (u32)sp_da_size(b->jobs_list) - 1;
}

void ek_build_add_copy(ek_build_t *b, sp_str_t from, sp_str_t to) {
  ek_build_job_t s = { .out = to, .inputs = ek_build_list(b) };
  sp_da_push(s.inputs, from);
  ek_build_add(b, s);
}

void ek_build_add_copy_dir(ek_build_t *b, sp_str_t from, sp_str_t to) {
  ek_build_strs_t files = ek_build_dir(b, from, SP_FS_KIND_FILE, true);
  sp_da_for(files, i) ek_build_add_copy(b, EK_F(b, "{}/{}", EK_STR(from), EK_STR(files[i])), EK_F(b, "{}/{}", EK_STR(to), EK_STR(files[i])));
}

void ek_build_push_common(ek_build_t *b, ek_build_strs_t *flags) {
  if (b->ci) sp_da_push(*flags, EK_S("-Werror"));
  ek_build_push_all(flags, b->defines);
}

sp_str_t ek_build_add_compile(ek_build_t *b, sp_str_t source, sp_str_t name, ek_build_strs_t flags, const c8 *suffix) {
  sp_str_t out = EK_F(b, "{}/obj/{}{}", EK_STR(b->out), EK_STR(name), EK_CSTR(suffix));
  ek_build_job_t s = { .out = out, .depfile = EK_F(b, "{}/obj/{}.d", EK_STR(b->out), EK_STR(name)), .color = true,
                       .verb = "compile", .label = source, .inputs = ek_build_list(b), .args = ek_build_list(b) };
  sp_da_push(s.args, b->cc);
  ek_build_push_all(&s.args, flags);
  ek_build_push_words(b, &s.args, EK_S("-MD -MF"));
  sp_da_push(s.args, s.depfile);
  sp_da_push(s.args, EK_S("-c"));
  sp_da_push(s.args, source);
  sp_da_push(s.args, EK_S("-o"));
  sp_da_push(s.args, out);
  sp_da_push(s.inputs, source);
  ek_build_add(b, s);
  return out;
}

// Why a step has to run; empty when it is up to date.
static sp_str_t ek_build_job_stale(ek_build_t *b, ek_build_job_t *s) {
  if (b->force) return EK_S("-force");
  ek_build_record_t *r = sp_str_ht_get(b->records, s->out);
  if (!r) return EK_S("never built");
  if (!r->command) return EK_S("its last build didn't finish, or a file changed during it");
  if (r->command != ek_build_command_hash(b, s)) return EK_S("its command or the compiler changed");
  ek_build_file_t *out = ek_build_file(b, s->out);
  if (!out->exists) return EK_S("the output is missing");
  if (out->hash != r->output) return EK_S("something else changed the output");
  sp_da_for(r->deps, i) if (ek_build_file(b, r->deps[i])->hash != r->hashes[i]) return EK_F(b, "{} changed", EK_STR(r->deps[i]));
  return (sp_str_t){0};
}

static void ek_build_job_done(ek_build_t *b, ek_build_job_t *s) {
  ek_build_record_t r = { .deps = ek_build_list(b), .hashes = sp_da_new(b->mem, u64) };
  ek_build_push_all(&r.deps, s->inputs);
  if (s->depfile.len) ek_build_parse_depfile(b, s->depfile, &r.deps);
  // Something edited while the step ran may or may not be in it: the next build runs it again.
  bool edited = false;
  sp_da_for(r.deps, i) {
    ek_build_file_t *f = ek_build_file(b, r.deps[i]);
    ek_build_file_forget(b, r.deps[i]);
    f = ek_build_file(b, r.deps[i]);
    sp_da_push(r.hashes, f->hash);
    edited = edited || f->sec > (s64)s->started.s || (f->sec == (s64)s->started.s && f->nsec >= (s64)s->started.ns);
  }
  ek_build_file_forget(b, s->out);
  r.command = edited ? 0 : ek_build_command_hash(b, s);
  r.output = ek_build_file(b, s->out)->hash;
  sp_str_ht_insert(b->records, s->out, r);
  if (!edited) {
    sp_io_dyn_mem_writer_t w;
    sp_io_dyn_mem_writer_init(b->mem, &w);
    ek_build_db_write_record(&w.base, s->out, &r);
    ek_build_db_append(b, sp_io_dyn_mem_writer_as_str(&w));
  }
  s->state = EK_STEP_DONE;
  b->built++;
}

static bool ek_build_job_copy(ek_build_t *b, const ek_build_job_t *s) {
  sp_mem_arena_t *arena = sp_mem_arena_new(sp_mem_os_new());
  sp_str_t bytes = {0};
  bool ok = sp_fs_read(sp_mem_arena_as_allocator(arena), s->inputs[0], &bytes) == SP_OK && ek_build_write(s->out, bytes);
  sp_mem_arena_destroy(arena);
  if (!ok) EK_ERROR(b, "can't copy {} to {}", EK_STR(s->inputs[0]), EK_STR(s->out));
  return ok;
}

static void ek_build_job_start(ek_build_t *b, ek_build_job_t *s) {
  sp_fs_create_dir(sp_fs_parent_path(s->out));
  ek_build_db_append(b, EK_F(b, "X {}\n", EK_STR(s->out)));
  s->started = sp_tm_now_epoch();
  s->timer = sp_tm_now_point();
  if (!sp_da_size(s->args)) {
    s->state = EK_STEP_FAILED;
    if (ek_build_job_copy(b, s)) ek_build_job_done(b, s);
    else b->failed++;
    return;
  }
  ek_build_strs_t args = ek_build_list(b);
  if (ek_build_host() != EK_BUILD_WINDOWS) ek_build_push_words(b, &args, EK_S("nice -n 15"));
  ek_build_push_all(&args, s->args);
  if (s->color && b->color) sp_da_push(args, ek_build_is_gcc(b) ? EK_S("-fdiagnostics-color=always") : EK_S("-fcolor-diagnostics"));
  if (b->verbose) {
    sp_str_t line = sp_str_join_n(b->mem, s->args, (u32)sp_da_size(s->args), EK_S(" "));
    ek_build_say(b, EK_BUILD_DIM, line);
  }
  s->log_path = EK_F(b, "{}.log", EK_STR(s->out));
  sp_ps_config_t config = { .command = args[0] };
  config.dyn_args = ek_build_list(b);
  for (u32 i = 1; i < sp_da_size(args); i++) sp_da_push(config.dyn_args, args[i]);
  config.io.in.mode = SP_PS_IO_MODE_NULL;
  s->log_fd = SP_SYS_INVALID_FD;
  if (sp_sys_open_s(sp_fs_get_cwd(), s->log_path, SP_SYS_OPEN_MODE_WO, SP_SYS_OPEN_CREATE | SP_SYS_OPEN_TRUNCATE,
                    sp_sys_default_file_perms, &s->log_fd) == SP_OK) {
    config.io.out = (sp_ps_io_out_config_t){ .mode = SP_PS_IO_MODE_EXISTING, .fd = s->log_fd };
    config.io.err = (sp_ps_io_out_config_t){ .mode = SP_PS_IO_MODE_REDIRECT };
  }
  s->ps = sp_ps_create(b->mem, config);
  s->state = EK_STEP_RUNNING;
}

static void ek_build_job_finish(ek_build_t *b, ek_build_job_t *s, s32 exit_code) {
  if (s->ps.os) sp_ps_free(&s->ps);
  if (s->log_fd != SP_SYS_INVALID_FD) sp_sys_close(s->log_fd);
  bool ok = exit_code == 0 && ek_build_has_file(s->out);
  if (b->interrupted && !ok) { // Ctrl+C ended it: not a failure of its own
    sp_fs_remove_file(s->log_path);
    s->state = EK_STEP_SKIPPED;
    return;
  }
  sp_str_t log = {0};
  sp_fs_read(b->mem, s->log_path, &log);
  sp_fs_remove_file(s->log_path);
  if (!ok) EK_ERROR(b, "{} {}", EK_CSTR(s->verb), EK_STR(s->label));
  else if (!b->live || b->verbose) EK_SAY(b, "  {} {} ({})", EK_CSTR(s->verb), EK_STR(s->label), EK_STR(ek_build_time(b, ek_build_seconds(s->timer))));
  else if (log.len) EK_SAY(b, "{} {}", EK_CSTR(s->verb), EK_STR(s->label));
  if (log.len) EK_SAY(b, "{}", EK_STR(sp_str_trim_right(log)));
  if (ok) {
    ek_build_job_done(b, s);
    return;
  }
  if (exit_code == 0) EK_SAY(b, "  {} worked, but didn't write {}", EK_STR(s->args[0]), EK_STR(s->out));
  else if (exit_code == 127 && !ek_build_on_path(b, s->args[0])) EK_SAY(b, "  {} isn't installed (or isn't on PATH)", EK_STR(s->args[0]));
  else if (!log.len) EK_SAY(b, "  {} said nothing; exit code {}", EK_STR(s->args[0]), sp_fmt_int(exit_code));
  s->state = EK_STEP_FAILED;
  b->failed++;
}

static bool ek_build_run_jobs(ek_build_t *b) {
  sp_tm_point_t start = sp_tm_now_point();
  sp_fs_create_dir(b->out);
  // A step waits for the steps that make its inputs (the ones it was given, and the ones it turned out to read last
  // time), and a plan's for every step of build.c's own: what those make, generated headers say, isn't known before
  // the first compile reads it.
  sp_str_ht(u32) makers = SP_NULLPTR;
  sp_str_ht_init(b->mem, makers);
  sp_da_for(b->jobs_list, i) sp_str_ht_insert(makers, b->jobs_list[i].out, (u32)i);
  u32 declared = b->own_steps;
  sp_da_for(b->jobs_list, i) {
    ek_build_job_t *s = &b->jobs_list[i];
    ek_build_record_t *r = sp_str_ht_get(b->records, s->out);
    s->after = sp_da_new(b->mem, u32);
    if (i >= declared) for (u32 k = 0; k < declared; k++) sp_da_push(s->after, k);
    sp_da_for(s->inputs, k) {
      u32 *from = sp_str_ht_get(makers, s->inputs[k]);
      if (from && *from != i) sp_da_push(s->after, *from);
    }
    if (r) sp_da_for(r->deps, k) {
      u32 *from = sp_str_ht_get(makers, r->deps[k]);
      if (from && *from != i && (*from < declared || i >= declared)) sp_da_push(s->after, *from);
    }
  }
  ek_build_low_priority(true);
  ek_build_catch_interrupt(true);
  b->interrupted = false;
  b->said = start;
  for (;;) {
    b->interrupted = b->interrupted || ek_build_interrupted();
    bool progress = false;
    u32 running = 0, waiting = 0;
    sp_da_for(b->jobs_list, i) if (b->jobs_list[i].state == EK_STEP_RUNNING) {
      ek_build_job_t *s = &b->jobs_list[i];
      sp_ps_status_t status = s->ps.os ? sp_ps_poll(&s->ps, 0) : (sp_ps_status_t){ SP_PS_STATE_DONE, -1 };
      if (status.state != SP_PS_STATE_DONE) {
        running++;
        continue;
      }
      ek_build_job_finish(b, s, status.exit_code);
      progress = true;
    }
    sp_da_for(b->jobs_list, i) if (b->jobs_list[i].state == EK_STEP_WAITING) {
      if (b->interrupted) break;
      ek_build_bar(b, start);
      ek_build_job_t *s = &b->jobs_list[i];
      bool ready = true, broken = false;
      sp_da_for(s->after, k) {
        ek_build_state_t st = b->jobs_list[s->after[k]].state;
        ready = ready && st == EK_STEP_DONE;
        broken = broken || st == EK_STEP_FAILED || st == EK_STEP_SKIPPED;
      }
      if (broken) {
        s->state = EK_STEP_SKIPPED;
        progress = true;
      } else if (!ready) {
        waiting++;
      } else if (sp_da_size(s->args) && running >= b->jobs) {
        waiting++;
      } else {
        sp_str_t why = ek_build_job_stale(b, s);
        if (!why.len) {
          s->state = EK_STEP_DONE;
          progress = true;
          continue;
        }
        if (b->verbose) EK_SAY(b, "{}: {}", EK_STR(s->out), EK_STR(why));
        ek_build_job_start(b, s);
        if (s->state == EK_STEP_RUNNING) running++;
        progress = true;
      }
    }
    if (b->interrupted && !running) break;
    if (!running && !progress) {
      if (waiting) EK_ERROR(b, "{} steps wait for each other", sp_fmt_uint(waiting));
      b->failed += waiting;
      break;
    }
    ek_build_bar(b, start);
    if (!progress) sp_os_sleep_ms(2);
  }
  ek_build_bar_clear(b);
  ek_build_catch_interrupt(false);
  ek_build_low_priority(false);
  if (b->built || b->failed) ek_build_db_save(b);
  if (b->interrupted) {
    EK_SAY(b, "Stopped. The next build carries on from here.");
    sp_sys_exit(130);
  }
  u32 total = (u32)sp_da_size(b->jobs_list), skipped = 0;
  sp_da_for(b->jobs_list, i) skipped += b->jobs_list[i].state == EK_STEP_SKIPPED;
  sp_str_t time = ek_build_time(b, ek_build_seconds(start));
  if (b->failed) {
    ek_build_say(b, EK_BUILD_BAD, EK_F(b, "the build failed: {} of {} steps went wrong, {} weren't tried", sp_fmt_uint(b->failed), sp_fmt_uint(total), sp_fmt_uint(skipped)));
  } else if (!b->built) {
    ek_build_say(b, EK_BUILD_DIM, EK_F(b, "Up to date: 0 of {} steps to do ({}, {})", sp_fmt_uint(total), EK_STR(b->out), EK_STR(time)));
  } else {
    ek_build_say(b, EK_BUILD_GOOD, EK_F(b, "Done: {} of {} steps in {} ({})", sp_fmt_uint(b->built), sp_fmt_uint(total), EK_STR(time), EK_STR(b->out)));
  }
  return !b->failed;
}
