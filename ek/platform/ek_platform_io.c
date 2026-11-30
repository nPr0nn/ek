// IO request slots and the desktop IO thread (ek_platform_io.h).

#define EK_IO_SLOT_ARENA EK_GB(1) // address space: the largest save or data file one request reads

void ek_io_set_name(c8 *dst, u32 cap, u32 *len, sp_str_t s) {
  u32 n = EK_MIN(s.len, cap - 1u);
  if (n) sp_mem_copy(dst, s.data, n);
  dst[n] = '\0';
  *len = n;
}

u32 ek_io_take(ek_io_t *io, ek_io_op_t op, sp_str_t name, sp_mem_slice_t data) {
  for (u32 i = 0; i < EK_IO_SLOTS; i++) {
    ek_io_slot_t *s = &io->slots[i];
    if (sp_atomic_u32_load(&s->state, SP_ATOMIC_ACQUIRE) != EK_IO_STATE_IDLE) continue;
    if (!s->arena) {
      s->arena = ek_arena_create(EK_IO_SLOT_ARENA);
      if (!s->arena) return EK_IO_SLOTS;
    }
    ek_arena_clear(s->arena);
    s->op = op;
    s->err = EK_OK;
    s->result = (sp_mem_slice_t){0};
    c8 *n = ek_arena_push(s->arena, (u64)name.len + 1, 1);
    if (name.len) sp_mem_copy(n, name.data, name.len);
    s->name = (sp_str_t){ .data = n, .len = name.len };
    s->data = (sp_mem_slice_t){0};
    if (data.len) {
      u8 *d = ek_arena_push(s->arena, data.len, 16);
      sp_mem_copy(d, data.data, data.len);
      s->data = (sp_mem_slice_t){ .data = d, .len = data.len };
    }
    sp_atomic_u32_store(&s->state, EK_IO_STATE_QUEUED, SP_ATOMIC_RELEASE);
    return i;
  }
  return EK_IO_SLOTS;
}

void ek_io_complete(ek_io_t *io, u32 slot, ek_err_t err, sp_mem_slice_t result) {
  ek_io_slot_t *s = &io->slots[slot];
  s->err = err;
  s->result = err == EK_OK ? result : (sp_mem_slice_t){0};
  sp_atomic_u32_store(&s->state, EK_IO_STATE_DONE, SP_ATOMIC_RELEASE); // release: the fields above go with it
}

// The save directory, resolved once on the thread.
static ek_err_t ek_io_save_dir(ek_io_t *io, sp_str_t *out) {
  if (!io->save_dir_ready) {
    io->save_dir_ready = true;
    if (!io->thread_arena) io->thread_arena = ek_arena_create(EK_MB(1));
    if (!io->thread_arena) {
      io->save_dir_err = EK_ERR_OUT_OF_MEMORY;
    } else if (io->dir_len) {
      io->save_dir = (sp_str_t){ .data = io->dir, .len = io->dir_len };
      io->save_dir_err = ek_platform_dir_create(io->p, io->thread_arena, io->save_dir);
    } else {
      sp_str_t app = io->app_len ? (sp_str_t){ .data = io->app, .len = io->app_len }
                                 : (sp_str_t){ .data = io->default_app, .len = io->default_app_len };
      if (!app.len) app = sp_str_lit("ek");
      io->save_dir_err = ek_platform_user_dir(io->p, io->thread_arena, (sp_str_t){ .data = io->org, .len = io->org_len },
                                              app, &io->save_dir);
    }
    if (io->save_dir_err == EK_OK) {
      EK_LOG(EK_LOG_DEBUG, "files", "saves: {}", sp_fmt_str(io->save_dir));
    } else {
      EK_LOG(EK_LOG_WARN, "files", "no save directory: {}", sp_fmt_cstr(ek_err_name(io->save_dir_err)));
    }
  }
  *out = io->save_dir;
  return io->save_dir_err;
}

void ek_io_run(ek_io_t *io, u32 slot) {
  ek_io_slot_t *s = &io->slots[slot];
  sp_mem_slice_t result = {0};
  ek_err_t err = EK_OK;
  if (s->op == EK_IO_DATA_READ) {
    err = ek_platform_read_data(io->p, s->arena, s->name, &result);
    ek_io_complete(io, slot, err, result);
    return;
  }
  sp_str_t dir = {0};
  err = ek_io_save_dir(io, &dir);
  if (err == EK_OK && s->op != EK_IO_SAVE_LIST && !ek_path_is_portable_name(s->name)) err = EK_ERR_INVALID_ARGUMENT;
  if (err == EK_OK) {
    sp_str_t path = s->op == EK_IO_SAVE_LIST ? dir : ek_path_join(s->arena, dir, s->name);
    switch (s->op) {
      case EK_IO_SAVE_READ:   err = ek_platform_file_read(io->p, s->arena, path, &result); break;
      case EK_IO_SAVE_WRITE:  err = ek_platform_file_write_atomic(io->p, s->arena, path, s->data); break;
      case EK_IO_SAVE_DELETE: err = ek_platform_file_delete(io->p, s->arena, path); break;
      case EK_IO_SAVE_LIST: {
        ek_file_info_t *all = NULL;
        u32 count = 0;
        err = ek_platform_dir_list(io->p, s->arena, path, &all, &count);
        if (err != EK_OK) break;
        // Saves only: files with portable names (temporaries start with a dot), oldest first, then by name.
        u32 kept = 0;
        for (u32 i = 0; i < count; i++) {
          if (!all[i].is_dir && ek_path_is_portable_name(all[i].name)) all[kept++] = all[i];
        }
        for (u32 i = 1; i < kept; i++) { // insertion sort: listings are short
          ek_file_info_t f = all[i];
          u32 j = i;
          for (; j > 0; j--) {
            ek_file_info_t g = all[j - 1];
            bool later = g.modified > f.modified ||
                         (g.modified == f.modified && sp_str_compare_alphabetical(g.name, f.name) == SP_QSORT_B_FIRST);
            if (!later) break;
            all[j] = g;
          }
          all[j] = f;
        }
        result = (sp_mem_slice_t){ .data = (u8 *)all, .len = (u64)kept * sizeof(ek_file_info_t) };
        break;
      }
      default: err = EK_ERR_INVALID_ARGUMENT; break;
    }
  }
  ek_io_complete(io, slot, err, result);
}

static void ek_io_thread_main(void *arg) {
  ek_io_t *io = arg;
  for (;;) {
    u32 signal = sp_atomic_u32_load(&io->signal, SP_ATOMIC_ACQUIRE);
    u32 tail = sp_atomic_u32_load(&io->tail, SP_ATOMIC_ACQUIRE);
    if (tail != sp_atomic_u32_load(&io->head, SP_ATOMIC_ACQUIRE)) {
      ek_io_run(io, io->ring[tail % EK_IO_SLOTS]);
      sp_atomic_u32_store(&io->tail, tail + 1u, SP_ATOMIC_RELEASE);
      continue;
    }
    if (sp_atomic_u32_load(&io->quit, SP_ATOMIC_ACQUIRE)) return; // the queue is empty: every save landed
    ek_platform_wait(&io->signal, signal);
  }
}

void ek_io_thread_queue(ek_io_t *io, u32 slot) {
  if (!io->started) {
    io->started = ek_platform_thread_start(&io->thread, ek_io_thread_main, io, "ek io");
    if (!io->started) { // no thread: run it here, blocking
      ek_io_run(io, slot);
      return;
    }
  }
  u32 head = sp_atomic_u32_load(&io->head, SP_ATOMIC_ACQUIRE);
  io->ring[head % EK_IO_SLOTS] = slot; // never full: a slot is queued at most once
  sp_atomic_u32_store(&io->head, head + 1u, SP_ATOMIC_RELEASE);
  sp_atomic_u32_add(&io->signal, 1u, SP_ATOMIC_SEQ_CST);
  ek_platform_wake_all(&io->signal);
}

// ---------------------------------------------------------------------------
// The platform calls every backend shares; each backend provides
// ek_platform_io_state and ek_platform_io_submit.

static ek_io_t *ek_platform_io_state(ek_platform_t *p);

void ek_platform_io_set_app(ek_platform_t *p, sp_str_t org, sp_str_t app) {
  ek_io_t *io = ek_platform_io_state(p);
  ek_io_set_name(io->org, sizeof(io->org), &io->org_len, org);
  ek_io_set_name(io->app, sizeof(io->app), &io->app_len, app);
}

void ek_platform_io_set_dir(ek_platform_t *p, sp_str_t dir) {
  ek_io_t *io = ek_platform_io_state(p);
  ek_io_set_name(io->dir, sizeof(io->dir), &io->dir_len, dir);
}

bool ek_platform_io_done(ek_platform_t *p, u32 slot, ek_err_t *err, sp_mem_slice_t *result) {
  ek_io_t *io = ek_platform_io_state(p);
  if (slot >= EK_IO_SLOTS) return false;
  ek_io_slot_t *s = &io->slots[slot];
  if (sp_atomic_u32_load(&s->state, SP_ATOMIC_ACQUIRE) != EK_IO_STATE_DONE) return false; // acquire
  *err = s->err;
  *result = s->result;
  return true;
}

void ek_platform_io_free(ek_platform_t *p, u32 slot) {
  ek_io_t *io = ek_platform_io_state(p);
  if (slot >= EK_IO_SLOTS) return;
  EK_ASSERT(sp_atomic_u32_load(&io->slots[slot].state, SP_ATOMIC_ACQUIRE) == EK_IO_STATE_DONE);
  sp_atomic_u32_store(&io->slots[slot].state, EK_IO_STATE_IDLE, SP_ATOMIC_RELEASE);
}

void ek_platform_io_finish(ek_platform_t *p) {
  ek_io_t *io = ek_platform_io_state(p);
  if (!io->started) return;
  sp_atomic_u32_store(&io->quit, 1u, SP_ATOMIC_RELEASE);
  sp_atomic_u32_add(&io->signal, 1u, SP_ATOMIC_SEQ_CST);
  ek_platform_wake_all(&io->signal);
  ek_platform_thread_join(&io->thread);
  io->started = false;
  sp_atomic_u32_store(&io->quit, 0u, SP_ATOMIC_RELEASE);
}
