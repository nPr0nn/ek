// Files in ek.h: packaged data, save and data requests (over the platform's
// IO slots), and the desktop file system.

// A request is its slot + 1 in the low byte and the slot's generation above,
// so a freed request's handle stops matching the slot's next use.
static u32 ek_request_slot(ek_t *e, ek_request_t r) {
  u32 slot = (r.v & 0xFFu) - 1u;
  if (!r.v || slot >= EK_IO_SLOTS || !e->io_live[slot] || e->io_gen[slot] != r.v >> 8) return EK_IO_SLOTS;
  return slot;
}

static ek_request_t ek_request_start(ek_t *e, ek_io_op_t op, sp_str_t name, sp_mem_slice_t data) {
  EK_ASSERT(ek_lane_idx() == 0);
  bool save = op != EK_IO_DATA_READ;
  if ((save && op != EK_IO_SAVE_LIST && !ek_path_is_portable_name(name)) || (!save && !name.len)) {
    EK_LOG(EK_LOG_WARN, "files", "\"{}\" is not a valid {} name", sp_fmt_str(name), sp_fmt_cstr(save ? "save" : "data"));
    e->io_start_err = EK_ERR_INVALID_ARGUMENT;
    return (ek_request_t){0};
  }
  u32 slot = ek_platform_io_submit(e->platform, op, name, data);
  if (slot >= EK_IO_SLOTS) {
    EK_LOG(EK_LOG_WARN, "files", "all {} requests are in flight; free finished ones", sp_fmt_uint(EK_IO_SLOTS));
    e->io_start_err = EK_ERR_BUSY;
    return (ek_request_t){0};
  }
  e->io_gen[slot] = (e->io_gen[slot] + 1u) & 0xFFFFFFu;
  if (!e->io_gen[slot]) e->io_gen[slot] = 1;
  e->io_live[slot] = true;
  if (save) e->saves_started = true;
  e->io_forget[slot] = false;
  return (ek_request_t){ .v = e->io_gen[slot] << 8 | (slot + 1u) };
}

static void ek_request_release(ek_t *e, u32 slot) {
  ek_platform_io_free(e->platform, slot);
  e->io_live[slot] = false;
}

// Begin, lane 0: forgotten requests give their slots back when they finish.
static void ek_files_begin(ek_t *e) {
  for (u32 slot = 0; slot < EK_IO_SLOTS; slot++) {
    if (!e->io_live[slot] || !e->io_forget[slot]) continue;
    ek_err_t err = EK_OK;
    sp_mem_slice_t result = {0};
    if (!ek_platform_io_done(e->platform, slot, &err, &result)) continue;
    if (err != EK_OK) {
      // Nobody will look: say so here.
      EK_LOG(EK_LOG_WARN, "files", "a request nobody kept failed: {}", sp_fmt_cstr(ek_err_name(err)));
    }
    ek_request_release(e, slot);
  }
}

static void ek_files_init(ek_t *e) {
  sp_str_t dir = ek_platform_env(e->platform, "EK_SAVE_DIR");
  if (dir.len) ek_platform_io_set_dir(e->platform, dir);
}

ek_err_t ek_data_read(ek_t *e, ek_arena_t *arena, const char *path, sp_mem_slice_t *out) {
  return ek_platform_read_data(e->platform, arena, sp_cstr_as_str(path), out);
}

void ek_save_set_app(ek_t *e, const char *org, const char *app) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->saves_started) { // the IO thread has its directory already
    EK_LOG(EK_LOG_WARN, "files", "ek_save_set_app after the first save request; saves stay where they were");
    return;
  }
  ek_platform_io_set_app(e->platform, sp_cstr_as_str(org ? org : ""), sp_cstr_as_str(app ? app : ""));
}

ek_request_t ek_save_write(ek_t *e, const char *name, const void *data, u64 size) {
  return ek_request_start(e, EK_IO_SAVE_WRITE, sp_cstr_as_str(name), (sp_mem_slice_t){ .data = (u8 *)data, .len = size });
}

ek_request_t ek_save_write_value(ek_t *e, const char *name, const ek_type_t *type, const void *value, u32 version) {
  ek_temp_t t = ek_scratch_begin(NULL);
  sp_mem_slice_t bytes = ek_reflect_save(t.arena, type, value, version);
  ek_request_t r = ek_save_write(e, name, bytes.data, bytes.len);
  ek_temp_end(t);
  return r;
}

ek_request_t ek_save_read(ek_t *e, const char *name) {
  return ek_request_start(e, EK_IO_SAVE_READ, sp_cstr_as_str(name), (sp_mem_slice_t){0});
}

ek_request_t ek_save_delete(ek_t *e, const char *name) {
  return ek_request_start(e, EK_IO_SAVE_DELETE, sp_cstr_as_str(name), (sp_mem_slice_t){0});
}

ek_request_t ek_save_list(ek_t *e) {
  return ek_request_start(e, EK_IO_SAVE_LIST, (sp_str_t){0}, (sp_mem_slice_t){0});
}

ek_request_t ek_data_request(ek_t *e, const char *path) {
  return ek_request_start(e, EK_IO_DATA_READ, sp_cstr_as_str(path), (sp_mem_slice_t){0});
}

ek_request_status_t ek_request_status(ek_t *e, ek_request_t r) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!r.v) return EK_REQUEST_FAILED;
  u32 slot = ek_request_slot(e, r);
  if (slot >= EK_IO_SLOTS || e->io_forget[slot]) return EK_REQUEST_NONE;
  ek_err_t err = EK_OK;
  sp_mem_slice_t result = {0};
  if (!ek_platform_io_done(e->platform, slot, &err, &result)) return EK_REQUEST_PENDING;
  return err == EK_OK ? EK_REQUEST_DONE : EK_REQUEST_FAILED;
}

ek_err_t ek_request_error(ek_t *e, ek_request_t r) {
  if (!r.v) return e->io_start_err;
  u32 slot = ek_request_slot(e, r);
  if (slot >= EK_IO_SLOTS || e->io_forget[slot]) return EK_ERR_INVALID_ARGUMENT;
  ek_err_t err = EK_OK;
  sp_mem_slice_t result = {0};
  if (!ek_platform_io_done(e->platform, slot, &err, &result)) return EK_OK;
  return err;
}

// The finished slot's result, or why there is none.
static ek_err_t ek_request_finished(ek_t *e, ek_request_t r, u32 *slot, sp_mem_slice_t *result) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!r.v) return e->io_start_err;
  *slot = ek_request_slot(e, r);
  if (*slot >= EK_IO_SLOTS || e->io_forget[*slot]) return EK_ERR_INVALID_ARGUMENT;
  ek_err_t err = EK_OK;
  if (!ek_platform_io_done(e->platform, *slot, &err, result)) return EK_ERR_BUSY;
  return err;
}

ek_err_t ek_request_take(ek_t *e, ek_request_t r, ek_arena_t *arena, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  u32 slot = EK_IO_SLOTS;
  sp_mem_slice_t result = {0};
  ek_err_t err = ek_request_finished(e, r, &slot, &result);
  if (err == EK_ERR_BUSY || slot >= EK_IO_SLOTS) return err;
  if (err == EK_OK) {
    // One spare zero byte: text saves read as C strings.
    u8 *copy = ek_arena_push(arena, result.len + 1, 16);
    if (result.len) EK_MEM_COPY(copy, result.data, result.len);
    *out = (sp_mem_slice_t){ .data = copy, .len = result.len };
  }
  ek_request_release(e, slot);
  return err;
}

ek_err_t ek_request_take_value(ek_t *e, ek_request_t r, const ek_type_t *type, void *value, u32 *version) {
  ek_temp_t t = ek_scratch_begin(NULL);
  sp_mem_slice_t bytes;
  ek_err_t err = ek_request_take(e, r, t.arena, &bytes);
  if (err == EK_OK) err = ek_reflect_load(type, value, bytes, version);
  ek_temp_end(t);
  return err;
}

ek_err_t ek_request_take_list(ek_t *e, ek_request_t r, ek_arena_t *arena, ek_file_info_t **out, u32 *count) {
  *out = NULL;
  *count = 0;
  u32 slot = EK_IO_SLOTS;
  sp_mem_slice_t result = {0};
  ek_err_t err = ek_request_finished(e, r, &slot, &result);
  if (err == EK_ERR_BUSY || slot >= EK_IO_SLOTS) return err;
  if (err == EK_OK) {
    u32 n = (u32)(result.len / sizeof(ek_file_info_t));
    const ek_file_info_t *src = (const ek_file_info_t *)(void *)result.data;
    ek_file_info_t *list = EK_PUSH_ARRAY(arena, ek_file_info_t, n ? n : 1u);
    for (u32 i = 0; i < n; i++) {
      list[i] = src[i];
      c8 *name = ek_arena_push(arena, (u64)src[i].name.len + 1, 1);
      if (src[i].name.len) EK_MEM_COPY(name, src[i].name.data, src[i].name.len);
      list[i].name = (sp_str_t){ .data = name, .len = src[i].name.len };
    }
    *out = list;
    *count = n;
  }
  ek_request_release(e, slot);
  return err;
}

void ek_request_free(ek_t *e, ek_request_t r) {
  EK_ASSERT(ek_lane_idx() == 0);
  u32 slot = ek_request_slot(e, r);
  if (slot >= EK_IO_SLOTS) return;
  ek_err_t err = EK_OK;
  sp_mem_slice_t result = {0};
  if (ek_platform_io_done(e->platform, slot, &err, &result)) {
    ek_request_release(e, slot);
  } else {
    e->io_forget[slot] = true; // ek_files_begin frees it once it finishes
  }
}

// ---------------------------------------------------------------------------
// The file system

bool ek_fs_available(ek_t *e) {
  sp_str_t cwd = {0};
  ek_temp_t t = ek_scratch_begin(NULL);
  bool ok = ek_platform_working_dir(e->platform, t.arena, &cwd) != EK_ERR_UNSUPPORTED;
  ek_temp_end(t);
  return ok;
}

ek_err_t ek_fs_read(ek_t *e, ek_arena_t *arena, const char *path, sp_mem_slice_t *out) {
  return ek_platform_file_read(e->platform, arena, sp_cstr_as_str(path), out);
}

ek_err_t ek_fs_write(ek_t *e, const char *path, const void *data, u64 size) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_write_atomic(e->platform, t.arena, sp_cstr_as_str(path),
                                               (sp_mem_slice_t){ .data = (u8 *)data, .len = size });
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_delete(ek_t *e, const char *path) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_delete(e->platform, t.arena, sp_cstr_as_str(path));
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_rename(ek_t *e, const char *from, const char *to) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_rename(e->platform, t.arena, sp_cstr_as_str(from), sp_cstr_as_str(to));
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_copy(ek_t *e, const char *from, const char *to) {
  ek_temp_t t = ek_scratch_begin(NULL);
  sp_mem_slice_t data = {0};
  ek_err_t err = ek_platform_file_read(e->platform, t.arena, sp_cstr_as_str(from), &data);
  if (err == EK_OK) err = ek_platform_file_write_atomic(e->platform, t.arena, sp_cstr_as_str(to), data);
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_make_dir(ek_t *e, const char *path) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_dir_create(e->platform, t.arena, sp_cstr_as_str(path));
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_info(ek_t *e, const char *path, ek_file_info_t *out) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_info(e->platform, t.arena, sp_cstr_as_str(path), out);
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_list(ek_t *e, ek_arena_t *arena, const char *dir, ek_file_info_t **out, u32 *count) {
  return ek_platform_dir_list(e->platform, arena, sp_cstr_as_str(dir), out, count);
}

ek_err_t ek_fs_working_dir(ek_t *e, ek_arena_t *arena, sp_str_t *out) {
  return ek_platform_working_dir(e->platform, arena, out);
}

ek_err_t ek_fs_known_dir(ek_t *e, ek_arena_t *arena, ek_known_dir_t dir, sp_str_t *out) {
  return ek_platform_known_dir(e->platform, arena, dir, out);
}

bool ek_fs_open(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!path || !path[0]) return false;
  return ek_platform_open_path(e->platform, sp_cstr_as_str(path));
}

bool ek_fs_open_terminal(ek_t *e, const char *dir) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!dir || !dir[0]) return false;
  return ek_platform_open_terminal(e->platform, sp_cstr_as_str(dir));
}

ek_err_t ek_fs_trash(ek_t *e, const char *path) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_trash(e->platform, t.arena, sp_cstr_as_str(path));
  ek_temp_end(t);
  return err;
}

ek_err_t ek_fs_volumes(ek_t *e, ek_arena_t *arena, ek_volume_info_t **out, u32 *count) {
  return ek_platform_volumes(e->platform, arena, out, count);
}
