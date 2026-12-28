// Scene programs and game buffers in the 3D renderer: see ek_render.h. A unity fragment after ek_render_splat.c (it
// draws inside the passes ek_render_mesh.c records).
//
// A scene program is a game's module with a vertex entry scene_vs and a fragment entry scene_fs (and shadow_vs, to
// cast shadows), lit through ek_scene_shared.bento. Its draws are recorded on lane 0 inside a scene: a record in frame memory
// (ek_scene_shared.bento's DRAW_HEADER u32x4s, then the game's params) bound as the draw's storage, up to
// EK_RENDER_PROGRAM3D_BUFFERS game buffers, up to EK_RENDER_PROGRAM3D_TEXTURES textures. They draw in the scene's HDR
// pass after its opaque meshes (before the sky), and in every shadow view their bounds touch.

#define EK_P3D_HEADER_BYTES 32u // ek_scene_shared.bento's DRAW_HEADER u32x4s

typedef struct {
  u32 handle;
  ek_gpu_shader_h shader;
  ek_gpu_pipeline_h main[2][2]; // [samples 1, 4][cull back, none]
  ek_gpu_pipeline_h shadow;     // 0: the program has no shadow_vs
} ek_render_program3d_t;

typedef struct {
  u32 handle;
  ek_gpu_buffer_h buffer;
  u64 size;
} ek_render_buffer_t;

typedef struct {
  u32 program; // handle index
  u32 vertices, instances, flags;
  ek_gpu_transient_t record;
  ek_gpu_buffer_h buffers[EK_RENDER_PROGRAM3D_BUFFERS];
  ek_gpu_texture_h textures[EK_RENDER_PROGRAM3D_TEXTURES];
  ek_gpu_buffer_h indices; // 0: none
  ek_aabb_t bounds;
  bool bounded;
  f32 shadow_distance; // casts into the sun's cascades that start nearer than this; 0: all
} ek_render_p3d_draw_t;

typedef struct {
  u32 handle;
  ek_gpu_pipeline_h pipeline;
} ek_render_compute_t;

typedef struct ek_render_p3d {
  ek_pool_t compute_pool;
  ek_render_compute_t computes[EK_RENDER_MAX_COMPUTES];
  ek_pool_t program_pool;
  ek_render_program3d_t programs[EK_RENDER_MAX_PROGRAMS3D];
  ek_pool_t buffer_pool;
  ek_render_buffer_t buffers[EK_RENDER_MAX_BUFFERS];
  ek_render_p3d_draw_t draws[EK_RENDER_MAX_SCENES][EK_RENDER_PROGRAM3D_DRAWS];
  u32 counts[EK_RENDER_MAX_SCENES];
  bool warned_draws, warned_memory;
} ek_render_p3d_t;

static ek_render_p3d_t *ek_render_p3d_init(ek_render_t *r, ek_arena_t *arena) {
  (void)r;
  ek_render_p3d_t *p = EK_PUSH(arena, ek_render_p3d_t);
  ek_pool_init(&p->program_pool, arena, EK_RENDER_MAX_PROGRAMS3D);
  ek_pool_init(&p->buffer_pool, arena, EK_RENDER_MAX_BUFFERS);
  ek_pool_init(&p->compute_pool, arena, EK_RENDER_MAX_COMPUTES);
  return p;
}

static void ek_render_program3d_free(ek_gpu_t *gpu, ek_render_program3d_t *p) {
  for (u32 s = 0; s < 2; s++) {
    for (u32 c = 0; c < 2; c++) ek_gpu_pipeline_destroy(gpu, p->main[s][c]);
  }
  ek_gpu_pipeline_destroy(gpu, p->shadow);
  ek_gpu_shader_destroy(gpu, p->shader);
  *p = (ek_render_program3d_t){0};
}

static void ek_render_p3d_shutdown(ek_render_t *r, ek_render_p3d_t *p) {
  if (!p) return;
  for (u32 i = 0; i < EK_RENDER_MAX_PROGRAMS3D; i++) {
    if (p->programs[i].handle) ek_render_program3d_free(r->gpu, &p->programs[i]);
  }
  for (u32 i = 0; i < EK_RENDER_MAX_BUFFERS; i++) {
    if (p->buffers[i].handle) ek_gpu_buffer_destroy(r->gpu, p->buffers[i].buffer);
  }
  for (u32 i = 0; i < EK_RENDER_MAX_COMPUTES; i++) {
    if (p->computes[i].handle) ek_gpu_pipeline_destroy(r->gpu, p->computes[i].pipeline);
  }
  *p = (ek_render_p3d_t){0};
}

static void ek_render_p3d_reset(ek_render_p3d_t *p) {
  if (!p) return;
  for (u32 i = 0; i < EK_RENDER_MAX_SCENES; i++) p->counts[i] = 0;
}

static ek_render_p3d_t *ek_render_p3d_state(ek_render_t *r) {
  return r->r3d && r->r3d->ok ? r->r3d->p3d : NULL;
}

// Whether a compiled module names an entry point (SPIR-V keeps the names as strings, WGSL as "fn name(").
static bool ek_render_code_names(sp_mem_slice_t code, const c8 *name) {
  u64 n = 0;
  while (name[n]) n++;
  for (u64 i = 0; i + n <= code.len; i++) {
    if (code.data[i] != (u8)name[0]) continue;
    u64 k = 1;
    while (k < n && code.data[i + k] == (u8)name[k]) k++;
    if (k == n && (i + n == code.len || code.data[i + n] == 0 || code.data[i + n] == '(')) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Programs

ek_render_program3d_h ek_render_program3d_create(ek_render_t *r, sp_mem_slice_t code) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd && "scene programs are made on lane 0, outside frames");
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !code.len) return (ek_render_program3d_h){0};
  u32 handle = ek_pool_alloc(&p->program_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "render", "more than {} scene programs", sp_fmt_uint(EK_RENDER_MAX_PROGRAMS3D));
    return (ek_render_program3d_h){0};
  }
  ek_render_program3d_t *pr = &p->programs[ek_handle_index(handle)];
  *pr = (ek_render_program3d_t){ .handle = handle };
  pr->shader = ek_gpu_shader_create(r->gpu, &(ek_gpu_shader_desc_t){ .code = code });
  bool ok = pr->shader.v != 0;
  bool bindless = r->r3d->bindless;
  const ek_gpu_format_t hdr = EK_GPU_FORMAT_RGBA16_FLOAT, depth = EK_GPU_FORMAT_DEPTH32_FLOAT;
  for (u32 s = 0; s < 2 && ok; s++) {
    for (u32 c = 0; c < 2 && ok; c++) {
      pr->main[s][c] = ek_gpu_pipeline_create(r->gpu, &(ek_gpu_pipeline_desc_t){
        .vertex = { pr->shader, sp_str_lit("scene_vs") }, .fragment = { pr->shader, sp_str_lit("scene_fs") },
        .color_formats = { hdr }, .color_count = 1, .blend = EK_GPU_BLEND_NONE,
        .depth_format = depth, .depth_compare = EK_GPU_COMPARE_GREATER, .depth_write = true,
        .cull = c ? EK_GPU_CULL_NONE : EK_GPU_CULL_BACK, .samples = s ? 4u : 1u, .bindless = bindless,
      });
      ok = pr->main[s][c].v != 0;
    }
  }
  if (ok && ek_render_code_names(code, "shadow_vs")) {
    pr->shadow = ek_gpu_pipeline_create(r->gpu, &(ek_gpu_pipeline_desc_t){
      .vertex = { pr->shader, sp_str_lit("shadow_vs") },
      .depth_format = depth, .depth_compare = EK_GPU_COMPARE_GREATER, .depth_write = true,
      .depth_bias = -2.0f, .depth_bias_slope = -2.0f, .bindless = bindless,
    });
    if (!pr->shadow.v) EK_LOG(EK_LOG_WARN, "render", "a scene program's shadow_vs doesn't build: it casts no shadow");
  }
  if (!ok) {
    ek_render_program3d_free(r->gpu, pr);
    ek_pool_free(&p->program_pool, handle);
    return (ek_render_program3d_h){0};
  }
  return (ek_render_program3d_h){ handle };
}

void ek_render_program3d_destroy(ek_render_t *r, ek_render_program3d_h program) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd && "scene programs are destroyed on lane 0, outside frames");
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !program.v || !ek_pool_alive(&p->program_pool, program.v)) return;
  ek_render_program3d_free(r->gpu, &p->programs[ek_handle_index(program.v)]);
  ek_pool_free(&p->program_pool, program.v);
}

// ---------------------------------------------------------------------------
// Buffers

ek_render_buffer_h ek_render_buffer_create(ek_render_t *r, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !size) return (ek_render_buffer_h){0};
  u32 handle = ek_pool_alloc(&p->buffer_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "render", "more than {} game buffers", sp_fmt_uint(EK_RENDER_MAX_BUFFERS));
    return (ek_render_buffer_h){0};
  }
  // Rounded up to whole u32x4s: a program may read its buffer as any element type.
  u64 padded = (size + 15u) & ~(u64)15u;
  ek_gpu_buffer_h buffer = ek_gpu_buffer_create(r->gpu, padded);
  bool ok = buffer.v != 0;
  if (ok && data) {
    ok = ek_gpu_buffer_write(r->gpu, buffer, 0, data, size);
  } else if (ok) { // zeros, a piece at a time
    ek_temp_t scratch = ek_scratch_begin(NULL);
    const u64 piece = EK_MB(1);
    void *zeros = ek_arena_push(scratch.arena, EK_MIN(piece, padded), 16u);
    for (u64 at = 0; ok && at < padded; at += piece) ok = ek_gpu_buffer_write(r->gpu, buffer, at, zeros, EK_MIN(piece, padded - at));
    ek_temp_end(scratch);
  }
  if (!ok) {
    EK_LOG(EK_LOG_ERROR, "render", "no GPU memory for a game buffer of {} bytes", sp_fmt_uint(size));
    ek_gpu_buffer_destroy(r->gpu, buffer);
    ek_pool_free(&p->buffer_pool, handle);
    return (ek_render_buffer_h){0};
  }
  p->buffers[ek_handle_index(handle)] = (ek_render_buffer_t){ handle, buffer, size };
  return (ek_render_buffer_h){ handle };
}

static ek_render_buffer_t *ek_render_buffer_get(ek_render_p3d_t *p, ek_render_buffer_h h) {
  if (!p || !h.v || !ek_pool_alive(&p->buffer_pool, h.v)) return NULL;
  return &p->buffers[ek_handle_index(h.v)];
}

bool ek_render_buffer_update(ek_render_t *r, ek_render_buffer_h buffer, u64 offset, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_buffer_t *b = ek_render_buffer_get(ek_render_p3d_state(r), buffer);
  if (!b || !data || offset > b->size || size > b->size - offset) return false;
  if (!size) return true;
  if (r->cmd) { // inside a frame: through frame memory, ordered before this frame's draws
    ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, size);
    if (!t.data) return false;
    EK_MEM_COPY(t.data, data, size);
    return ek_gpu_buffer_upload(r->cmd, b->buffer, offset, t);
  }
  return ek_gpu_buffer_write(r->gpu, b->buffer, offset, data, size);
}

static ek_gpu_buffer_h ek_render_buffer_gpu(ek_render_t *r, ek_render_buffer_h buffer) {
  ek_render_buffer_t *b = ek_render_buffer_get(ek_render_p3d_state(r), buffer);
  return b ? b->buffer : (ek_gpu_buffer_h){0};
}

u32 ek_render_buffer_read(ek_render_t *r, ek_render_buffer_h buffer, u64 offset, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_buffer_t *b = ek_render_buffer_get(ek_render_p3d_state(r), buffer);
  if (!b || !size || offset % 4u || size % 4u || offset > b->size || size > b->size - offset) return 0;
  return ek_gpu_buffer_read(r->gpu, b->buffer, offset, size); // no EK_RENDER_READ_COLOR: bytes as they are
}

void ek_render_buffer_destroy(ek_render_t *r, ek_render_buffer_h buffer) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  ek_render_buffer_t *b = ek_render_buffer_get(p, buffer);
  if (!b) return;
  ek_gpu_buffer_destroy(r->gpu, b->buffer); // frames in flight keep it until they finish
  *b = (ek_render_buffer_t){0};
  ek_pool_free(&p->buffer_pool, buffer.v);
}

// ---------------------------------------------------------------------------
// Draws

void ek_render_program3d_draw(ek_render_t *r, ek_render_program3d_h program, const ek_render_program3d_draw_t *desc) {
  EK_ASSERT(ek_lane_idx() == 0 && "scene programs draw from lane 0");
  ek_render3d_t *d = r->r3d;
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !desc || d->current < 0 || !r->cmd || !program.v || !ek_pool_alive(&p->program_pool, program.v)) return;
  if (!desc->vertices) return;
  u32 *count = &p->counts[d->current];
  if (*count == EK_RENDER_PROGRAM3D_DRAWS) {
    if (!p->warned_draws) {
      EK_LOG(EK_LOG_WARN, "render", "more than {} scene program draws in a scene: the rest are dropped",
             sp_fmt_uint(EK_RENDER_PROGRAM3D_DRAWS));
    }
    p->warned_draws = true;
    return;
  }
  u32 params = desc->params ? desc->params_size : 0u;
  if (params > EK_RENDER_PROGRAM3D_PARAMS) {
    EK_LOG(EK_LOG_ERROR, "render", "a scene program's params pass {} bytes: not drawn", sp_fmt_uint(EK_RENDER_PROGRAM3D_PARAMS));
    return;
  }
  ek_gpu_transient_t record = ek_gpu_transient_alloc(r->cmd, EK_P3D_HEADER_BYTES + ((params + 15u) & ~15u));
  if (!record.data) {
    if (!p->warned_memory) EK_LOG(EK_LOG_ERROR, "render", "no frame memory for a scene program's draw");
    p->warned_memory = true;
    return;
  }
  ek_render_p3d_draw_t *dr = &p->draws[d->current][(*count)++];
  *dr = (ek_render_p3d_draw_t){
    .program = ek_handle_index(program.v),
    .vertices = desc->vertices,
    .instances = desc->instances ? desc->instances : 1u,
    .flags = desc->flags,
    .record = record,
    .bounds = desc->bounds,
    .bounded = desc->bounded,
    .shadow_distance = desc->shadow_distance,
  };
  u32 header[8] = {0};
  for (u32 k = 0; k < EK_RENDER_PROGRAM3D_TEXTURES; k++) {
    ek_gpu_texture_h t = desc->textures[k];
    if (!t.v || r->attrs[ek_handle_index(t.v)].handle != t.v) t = r->white;
    dr->textures[k] = t;
    header[k] = d->bindless ? ek_render_texture_word(r, t.v, false) : 0u;
  }
  header[4] = dr->vertices;
  header[5] = dr->instances;
  header[6] = dr->flags;
  header[7] = params;
  EK_MEM_COPY(record.data, header, sizeof(header));
  if (params) EK_MEM_COPY((u8 *)record.data + EK_P3D_HEADER_BYTES, desc->params, params);
  for (u32 k = 0; k < EK_RENDER_PROGRAM3D_BUFFERS; k++) {
    ek_render_buffer_t *b = ek_render_buffer_get(p, desc->buffers[k]);
    dr->buffers[k] = b ? b->buffer : (ek_gpu_buffer_h){0};
  }
  if (desc->indices.v) {
    ek_render_buffer_t *b = ek_render_buffer_get(p, desc->indices);
    if (!b || (u64)desc->vertices * 4u > b->size) {
      EK_LOG(EK_LOG_ERROR, "render", "a scene program's index buffer is gone or holds fewer than {} indices: not drawn",
             sp_fmt_uint(desc->vertices));
      (*count)--;
      return;
    }
    dr->indices = b->buffer;
  }
}

static void ek_render_p3d_issue(ek_gpu_cmd_t *cmd, const ek_render_p3d_draw_t *dr) {
  if (dr->indices.v) {
    ek_gpu_set_index_buffer(cmd, dr->indices, 0, EK_GPU_INDEX_U32);
    ek_gpu_draw_indexed(cmd, dr->vertices, dr->instances, 0, 0);
  } else {
    ek_gpu_draw(cmd, dr->vertices, dr->instances, 0, 0);
  }
}

static void ek_render_p3d_bind(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, const ek_render_p3d_draw_t *dr,
                               ek_gpu_texture_h shadow, ek_gpu_texture_h environment) {
  if (d->bindless) {
    ek_gpu_bind_bindless(cmd);
    return;
  }
  ek_gpu_texture_bindings_t b = { .depth = shadow, .depth_sampler = d->shadow_sampler };
  for (u32 s = 0; s < EK_GPU_TEXTURE_SLOTS; s++) {
    ek_gpu_texture_h t = s < EK_RENDER_PROGRAM3D_TEXTURES ? dr->textures[s] : r->white;
    b.textures[s] = t;
    b.samplers[s] = ek_render_sampler(r, t);
  }
  if (environment.v) {
    b.textures[EK_R3D_SLOT_ENVIRONMENT] = environment;
    b.samplers[EK_R3D_SLOT_ENVIRONMENT] = d->environment_sampler;
  }
  ek_gpu_bind_textures_pro(cmd, &b);
}

// Inside scene i's HDR pass, after its opaque meshes.
static void ek_render_p3d_draw_scene(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i, ek_gpu_texture_h shadow,
                                     ek_gpu_texture_h environment) {
  ek_render_p3d_t *p = d->p3d;
  if (!p || !p->counts[i]) return;
  const ek_render_scene_t *s = &d->scenes[i];
  for (u32 k = 0; k < p->counts[i]; k++) {
    const ek_render_p3d_draw_t *dr = &p->draws[i][k];
    const ek_render_program3d_t *pr = &p->programs[dr->program];
    if (!pr->handle) continue; // destroyed since
    if (dr->bounded && !ek_frustum_aabb(&s->frustum, dr->bounds)) continue;
    bool cull_none = !(dr->flags & EK_RENDER_PROGRAM3D_CULL_BACK);
    ek_gpu_set_pipeline(cmd, pr->main[s->samples > 1][cull_none]);
    ek_render_p3d_bind(r, d, cmd, dr, shadow, environment);
    ek_gpu_bind(cmd, s->uniform, dr->record);
    ek_gpu_bind_buffers(cmd, dr->buffers);
    ek_render_p3d_issue(cmd, dr);
    r->stats.draws3d++;
  }
}

// Inside scene i's shadow pass, into view v (its viewport set): the draws that cast shadows and touch it.
static void ek_render_p3d_draw_shadow(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i, u32 v) {
  ek_render_p3d_t *p = d->p3d;
  if (!p || !p->counts[i]) return;
  const ek_render_scene_t *s = &d->scenes[i];
  const ek_render_shadow_view_t *sv = &s->views[v];
  for (u32 k = 0; k < p->counts[i]; k++) {
    const ek_render_p3d_draw_t *dr = &p->draws[i][k];
    const ek_render_program3d_t *pr = &p->programs[dr->program];
    if (!pr->handle || !pr->shadow.v || (dr->flags & EK_RENDER_MESH_NO_SHADOW)) continue;
    if (dr->bounded && !ek_frustum_aabb(&sv->frustum, dr->bounds)) continue;
    // Views 0 .. cascades - 1 are the sun's cascades; cascade v starts where v - 1 ends.
    if (dr->shadow_distance > 0.0f && v < s->cascades && v > 0 && s->splits[v - 1u] >= dr->shadow_distance) continue;
    ek_gpu_set_pipeline(cmd, pr->shadow);
    if (d->bindless) ek_gpu_bind_bindless(cmd);
    ek_gpu_bind(cmd, sv->uniform, dr->record);
    ek_gpu_bind_buffers(cmd, dr->buffers);
    ek_render_p3d_issue(cmd, dr);
    r->stats.draws3d++;
  }
}

// Whether scene i has program draws that cast shadows (its shadow pass then visits every view).
static bool ek_render_p3d_casts(ek_render3d_t *d, u32 i) {
  ek_render_p3d_t *p = d->p3d;
  if (!p) return false;
  for (u32 k = 0; k < p->counts[i]; k++) {
    const ek_render_p3d_draw_t *dr = &p->draws[i][k];
    if (p->programs[dr->program].shadow.v && !(dr->flags & EK_RENDER_MESH_NO_SHADOW)) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Compute programs

ek_render_compute_h ek_render_compute_create(ek_render_t *r, sp_mem_slice_t code, sp_str_t entry) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd && "compute programs are made on lane 0, outside frames");
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !code.len || !entry.len) return (ek_render_compute_h){0};
  u32 handle = ek_pool_alloc(&p->compute_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "render", "more than {} compute programs", sp_fmt_uint(EK_RENDER_MAX_COMPUTES));
    return (ek_render_compute_h){0};
  }
  ek_gpu_shader_h shader = ek_gpu_shader_create(r->gpu, &(ek_gpu_shader_desc_t){ .code = code });
  ek_gpu_pipeline_h pipeline = {0};
  if (shader.v) pipeline = ek_gpu_compute_pipeline_create(r->gpu, &(ek_gpu_compute_desc_t){ .compute = { shader, entry } });
  ek_gpu_shader_destroy(r->gpu, shader); // the pipeline keeps what it needs
  if (!pipeline.v) {
    ek_pool_free(&p->compute_pool, handle);
    return (ek_render_compute_h){0};
  }
  p->computes[ek_handle_index(handle)] = (ek_render_compute_t){ handle, pipeline };
  return (ek_render_compute_h){ handle };
}

void ek_render_compute_destroy(ek_render_t *r, ek_render_compute_h program) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd && "compute programs are destroyed on lane 0, outside frames");
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !program.v || !ek_pool_alive(&p->compute_pool, program.v)) return;
  ek_render_compute_t *c = &p->computes[ek_handle_index(program.v)];
  ek_gpu_pipeline_destroy(r->gpu, c->pipeline);
  *c = (ek_render_compute_t){0};
  ek_pool_free(&p->compute_pool, program.v);
}

bool ek_render_compute_dispatch(ek_render_t *r, ek_render_compute_h program, const ek_render_compute_dispatch_t *desc) {
  EK_ASSERT(ek_lane_idx() == 0 && "compute programs are dispatched from lane 0");
  ek_render_p3d_t *p = ek_render_p3d_state(r);
  if (!p || !desc || !r->cmd || !program.v || !ek_pool_alive(&p->compute_pool, program.v)) return false;
  u32 params = desc->params ? desc->params_size : 0u;
  if (params > EK_RENDER_COMPUTE_PARAMS) {
    EK_LOG(EK_LOG_ERROR, "render", "a dispatch's params pass {} bytes: not run", sp_fmt_uint(EK_RENDER_COMPUTE_PARAMS));
    return false;
  }
  ek_gpu_buffer_h buffers[EK_GPU_BOUND_BUFFERS] = {0};
  for (u32 k = 0; k < EK_RENDER_PROGRAM3D_BUFFERS; k++) {
    if (!desc->buffers[k].v) continue;
    buffers[k] = ek_render_buffer_gpu(r, desc->buffers[k]);
    if (!buffers[k].v) return false; // destroyed: the program would write into the empty buffer
  }
  ek_gpu_buffer_h args = {0};
  if (desc->indirect.v) {
    ek_render_buffer_t *b = ek_render_buffer_get(p, desc->indirect);
    if (!b || ((u64)desc->indirect_at + 3u) * 4u > b->size) return false;
    args = b->buffer;
    for (u32 k = 0; k < EK_RENDER_PROGRAM3D_BUFFERS; k++) EK_ASSERT(desc->buffers[k].v != desc->indirect.v && "an indirect buffer isn't bound too");
  }
  // The params as the uniform, whole u32x4s (the program's std140 struct may be larger than what was given: zeros).
  ek_gpu_transient_t uniform = ek_gpu_transient_alloc(r->cmd, EK_MAX((params + 15u) & ~15u, 16u));
  if (!uniform.data) {
    if (!p->warned_memory) EK_LOG(EK_LOG_ERROR, "render", "no frame memory for a dispatch's params");
    p->warned_memory = true;
    return false;
  }
  EK_MEM_ZERO(uniform.data, uniform.size);
  if (params) EK_MEM_COPY(uniform.data, desc->params, params);
  ek_gpu_set_pipeline(r->cmd, p->computes[ek_handle_index(program.v)].pipeline);
  ek_gpu_bind(r->cmd, uniform, (ek_gpu_transient_t){0});
  ek_gpu_bind_buffers(r->cmd, buffers);
  ek_gpu_zone(r->cmd, desc->zone);
  if (args.v) {
    ek_gpu_dispatch_indirect(r->cmd, args, (u64)desc->indirect_at * 4u);
  } else {
    ek_gpu_dispatch(r->cmd, EK_MAX(desc->groups[0], 1u), EK_MAX(desc->groups[1], 1u), EK_MAX(desc->groups[2], 1u));
  }
  ek_gpu_zone(r->cmd, 0);
  return true;
}

bool ek_render_sort_pairs(ek_render_t *r, ek_render_buffer_h pairs, u32 count) {
  EK_ASSERT(ek_lane_idx() == 0 && "the GPU sort runs from lane 0");
  ek_render_buffer_t *b = ek_render_buffer_get(ek_render_p3d_state(r), pairs);
  ek_render_splat_t *s = r->r3d ? r->r3d->splat : NULL;
  if (!b || !r->cmd || !s || !s->sort_block.v || !s->sort_step.v) return false;
  if (count < EK_SPLAT_SORT_BLOCK || (count & (count - 1u)) || (u64)count * 8u > b->size) {
    EK_LOG(EK_LOG_ERROR, "render", "the GPU sort takes a power of two from {} pairs that fit the buffer, not {}",
           sp_fmt_uint(EK_SPLAT_SORT_BLOCK), sp_fmt_uint(count));
    return false;
  }
  ek_gpu_zone(r->cmd, EK_GPU_ZONES - 1u);
  ek_render_splat_sort(s, r->cmd, b->buffer, count);
  ek_gpu_zone(r->cmd, 0);
  return true;
}
