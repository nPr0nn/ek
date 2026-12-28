// ek.h's game shaders: a game's fragment program (ek/shaders/ek_sprite_shared.bento) loaded from its data and put in
// the 2D renderer's state (ek_render_use_program). A unity fragment after ek_api.c.

// A game shader's compiled module from its data: the bindless build where the renderer is bindless (Vulkan), else the
// one build (.spv or .wgsl). Logs what went wrong; code.len 0 then.
static sp_mem_slice_t ek_shader_read(ek_t *e, ek_arena_t *arena, const char *name, sp_str_t *path_out, c8 *buf, u64 cap) {
  bool bindless = ek_render_bindless(e->render);
  sp_str_r path = sp_fmt_buf(buf, cap, "data/{}{}", sp_fmt_cstr(name), sp_fmt_cstr(bindless ? "_bindless.spv" : ""));
  if (!bindless && !path.err) {
    path = sp_fmt_buf(buf, cap, "data/{}{}", sp_fmt_cstr(name), sp_fmt_str(ek_gpu_shader_extension(e->gpu)));
  }
  sp_mem_slice_t code = {0};
  if (path.err) return code;
  *path_out = path.value;
  ek_err_t err = ek_platform_read_data(e->platform, arena, path.value, &code);
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "shader", "{}: {}", sp_fmt_str(path.value), sp_fmt_cstr(ek_err_name(err)));
    code = (sp_mem_slice_t){0};
  }
  return code;
}

ek_shader_t ek_shader_load(ek_t *e, const char *name) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "shaders load on lane 0, outside ek_draw_begin/end");
  if (!e->render || !name) return (ek_shader_t){0};
  c8 buf[256];
  sp_str_t path = {0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t code = ek_shader_read(e, scratch.arena, name, &path, buf, sizeof(buf));
  ek_shader_t out = {0};
  if (code.len) {
    out.v = ek_render_program_create(e->render, code, sp_str_lit("effect_fs")).v;
    if (!out.v) EK_LOG(EK_LOG_ERROR, "shader", "{}: no program with a fragment entry effect_fs", sp_fmt_str(path));
  }
  ek_temp_end(scratch);
  return out;
}

void ek_shader_unload(ek_t *e, ek_shader_t shader) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "shaders unload on lane 0, outside ek_draw_begin/end");
  if (e->render) ek_render_program_destroy(e->render, (ek_render_program_h){ shader.v });
}

u32 ek_shader_params(ek_t *e, const void *params, u32 size) {
  return e->render ? ek_render_params(e->render, params, size) : UINT32_MAX;
}

ek_shader_use_t ek_draw_shader(ek_t *e, ek_shader_use_t use) {
  if (!e->render) return (ek_shader_use_t){0};
  // Params that didn't fit: drawn without the program (it would read someone else's).
  ek_render_program_use_t u = { { use.params == UINT32_MAX ? 0u : use.shader.v }, use.params };
  ek_render_program_use_t before = ek_render_use_program(e->render, u);
  return (ek_shader_use_t){ { before.program.v }, before.params };
}

void ek_shader_set_buffers(ek_t *e, ek_shader_t shader, const ek_buffer_t buffers[4]) {
  EK_ASSERT(ek_lane_idx() == 0 && "a shader's buffers are set on lane 0");
  if (!e->render) return;
  ek_render_buffer_h b[EK_RENDER_PROGRAM_BUFFERS] = {0};
  for (u32 k = 0; buffers && k < EK_RENDER_PROGRAM_BUFFERS; k++) b[k] = (ek_render_buffer_h){ buffers[k].v };
  ek_render_program_buffers(e->render, (ek_render_program_h){ shader.v }, b);
}

// ---------------------------------------------------------------------------
// Scene programs and game buffers (render/ek_render_program3d.c)

ek_shader3d_t ek_shader3d_load(ek_t *e, const char *name) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "shaders load on lane 0, outside ek_draw_begin/end");
  if (!e->render || !name) return (ek_shader3d_t){0};
  c8 buf[256];
  sp_str_t path = {0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t code = ek_shader_read(e, scratch.arena, name, &path, buf, sizeof(buf));
  ek_shader3d_t out = {0};
  if (code.len) {
    out.v = ek_render_program3d_create(e->render, code).v;
    if (!out.v) EK_LOG(EK_LOG_ERROR, "shader", "{}: no scene program (entries scene_vs and scene_fs)", sp_fmt_str(path));
  }
  ek_temp_end(scratch);
  return out;
}

void ek_shader3d_unload(ek_t *e, ek_shader3d_t shader) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "shaders unload on lane 0, outside ek_draw_begin/end");
  if (e->render) ek_render_program3d_destroy(e->render, (ek_render_program3d_h){ shader.v });
}

void ek_draw_shader3d(ek_t *e, ek_shader3d_t shader, const ek_shader3d_draw_t *draw) {
  if (!e->render || !draw) return;
  ek_render_program3d_draw_t d = {
    .vertices = draw->vertices,
    .instances = draw->instances,
    .indices = { draw->indices.v },
    .params = draw->params,
    .params_size = draw->params_size,
    .bounds = draw->bounds,
    .shadow_distance = EK_MAX(draw->shadow_distance, 0.0f),
    .bounded = draw->bounds.max.x > draw->bounds.min.x || draw->bounds.max.y > draw->bounds.min.y ||
               draw->bounds.max.z > draw->bounds.min.z,
    .flags = (draw->flags & EK_MESH_NO_SHADOW ? EK_RENDER_MESH_NO_SHADOW : 0u) |
             (draw->flags & EK_SHADER3D_CULL_BACK ? EK_RENDER_PROGRAM3D_CULL_BACK : 0u),
  };
  for (u32 k = 0; k < 4; k++) {
    d.buffers[k] = (ek_render_buffer_h){ draw->buffers[k].v };
    d.textures[k] = (ek_gpu_texture_h){ draw->textures[k].v };
  }
  ek_render_program3d_draw(e->render, (ek_render_program3d_h){ shader.v }, &d);
}

ek_buffer_t ek_buffer_create(ek_t *e, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0 && "buffers are made on lane 0");
  return e->render ? (ek_buffer_t){ ek_render_buffer_create(e->render, data, size).v } : (ek_buffer_t){0};
}

bool ek_buffer_update(ek_t *e, ek_buffer_t buffer, u64 offset, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0 && "buffers change on lane 0");
  return e->render && ek_render_buffer_update(e->render, (ek_render_buffer_h){ buffer.v }, offset, data, size);
}

ek_readback_t ek_buffer_read(ek_t *e, ek_buffer_t buffer, u64 offset, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0 && "buffers are read back on lane 0");
  return (ek_readback_t){ e->render ? ek_render_buffer_read(e->render, (ek_render_buffer_h){ buffer.v }, offset, size) : 0u };
}

void ek_buffer_unload(ek_t *e, ek_buffer_t buffer) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "buffers unload on lane 0, outside ek_draw_begin/end");
  if (e->render) ek_render_buffer_destroy(e->render, (ek_render_buffer_h){ buffer.v });
}

// ---------------------------------------------------------------------------
// Compute programs (render/ek_render_program3d.c)

ek_compute_t ek_compute_load(ek_t *e, const char *name, const char *entry) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "compute programs load on lane 0, outside ek_draw_begin/end");
  if (!e->render || !name || !entry) return (ek_compute_t){0};
  // One build: a compute program reads no textures, so it has no bindless twin.
  c8 buf[256];
  sp_str_r path = sp_fmt_buf(buf, sizeof(buf), "data/{}{}", sp_fmt_cstr(name), sp_fmt_str(ek_gpu_shader_extension(e->gpu)));
  if (path.err) return (ek_compute_t){0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t code = {0};
  ek_err_t err = ek_platform_read_data(e->platform, scratch.arena, path.value, &code);
  ek_compute_t out = {0};
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "shader", "{}: {}", sp_fmt_str(path.value), sp_fmt_cstr(ek_err_name(err)));
  } else {
    out.v = ek_render_compute_create(e->render, code, sp_cstr_as_str(entry)).v;
    if (!out.v) EK_LOG(EK_LOG_ERROR, "shader", "{}: no compute entry {}", sp_fmt_str(path.value), sp_fmt_cstr(entry));
  }
  ek_temp_end(scratch);
  return out;
}

void ek_compute_unload(ek_t *e, ek_compute_t program) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "compute programs unload on lane 0, outside ek_draw_begin/end");
  if (e->render) ek_render_compute_destroy(e->render, (ek_render_compute_h){ program.v });
}

bool ek_compute_dispatch(ek_t *e, ek_compute_t program, const ek_compute_dispatch_t *dispatch) {
  EK_ASSERT(ek_lane_idx() == 0 && e->drawing && "dispatches are made on lane 0, between ek_draw_begin and ek_draw_end");
  if (!e->render || !dispatch) return false;
  ek_render_compute_dispatch_t d = {
    .groups = { dispatch->groups[0], dispatch->groups[1], dispatch->groups[2] },
    .params = dispatch->params,
    .params_size = dispatch->params_size,
    .zone = dispatch->zone < EK_GPU_ZONES ? dispatch->zone : 0u,
    .indirect = { dispatch->indirect.v },
    .indirect_at = dispatch->indirect_at,
  };
  for (u32 k = 0; k < 4; k++) d.buffers[k] = (ek_render_buffer_h){ dispatch->buffers[k].v };
  return ek_render_compute_dispatch(e->render, (ek_render_compute_h){ program.v }, &d);
}

f32 ek_compute_zone_ms(ek_t *e, u32 zone) {
  return e->gpu ? ek_gpu_zone_time(e->gpu, zone) : 0.0f;
}

bool ek_compute_sort(ek_t *e, ek_buffer_t pairs, u32 count) {
  EK_ASSERT(ek_lane_idx() == 0 && e->drawing && "the GPU sort runs on lane 0, between ek_draw_begin and ek_draw_end");
  return e->render && ek_render_sort_pairs(e->render, (ek_render_buffer_h){ pairs.v }, count);
}
