// ek_extend.h: what an extension of the engine may reach of its insides.

ek_gpu_t *ek_extend_gpu(ek_t *e) {
  return e->render ? e->gpu : NULL;
}

ek_gpu_cmd_t *ek_extend_cmd(ek_t *e) {
  return e->render && e->drawing ? ek_render_cmd(e->render) : NULL;
}

bool ek_extend_passes_add(ek_t *e, ek_extend_passes_fn_t *fn, void *user) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  return e->render && ek_render_passes_add(e->render, fn, user);
}

void ek_extend_passes_remove(ek_t *e, ek_extend_passes_fn_t *fn, void *user) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  if (e->render) ek_render_passes_remove(e->render, fn, user);
}

static bool ek_extend_shader_path(ek_t *e, const char *path, c8 *buf, u32 size, sp_str_t *out) {
  sp_str_r r = sp_fmt_buf(buf, size, "{}{}", sp_fmt_cstr(path ? path : ""), sp_fmt_str(ek_gpu_shader_extension(e->gpu)));
  *out = r.value;
  return !r.err;
}

ek_gpu_shader_h ek_extend_shader(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0);
  c8 buf[256];
  sp_str_t file = {0};
  if (!e->render || !ek_extend_shader_path(e, path, buf, sizeof(buf), &file)) return (ek_gpu_shader_h){0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t code = {0};
  ek_err_t err = ek_platform_read_data(e->platform, scratch.arena, file, &code);
  ek_gpu_shader_h shader = {0};
  if (err) EK_LOG(EK_LOG_ERROR, "extend", "could not read {}: {}", sp_fmt_str(file), sp_fmt_cstr(ek_err_name(err)));
  else shader = ek_gpu_shader_create(e->gpu, &(ek_gpu_shader_desc_t){ .code = code });
  ek_temp_end(scratch);
  return shader;
}

u64 ek_extend_shader_stamp(ek_t *e, const char *path) {
  c8 buf[256];
  sp_str_t file = {0};
  if (!e->render || !ek_extend_shader_path(e, path, buf, sizeof(buf), &file)) return 0;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_file_info_t info = {0};
  bool found = ek_platform_data_info(e->platform, scratch.arena, file, &info) == EK_OK && info.size > 0;
  ek_temp_end(scratch);
  if (!found) return 0;
  return ((u64)info.modified * 1000000007ull + (u64)info.modified_ns) * 31ull + info.size + 1ull;
}
