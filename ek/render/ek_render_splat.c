// Splat clouds in the 3D renderer: see ek_render.h. A unity fragment after
// ek_render_mesh.c (it reads the scenes that file prepares).
//
// Every cloud's splats live in one GPU buffer (32 bytes each, ek_splat_shared.bento's record). A frame's scene with
// splat draws gets a uniform (ek_render_splat_scene_t: the camera, its first lights, the draws) and then, on the GPU
// path, before its HDR pass:
//   splat_project   one thread a splat: projected record, sort key (far first, culled last), padding keys
//   sort_block      sorts each block of 512 key pairs in workgroup memory
//   sort_step       for each stage k past 512: one compare-swap at distance j across blocks, for j = k/2 .. 512,
//                   then sort_block finishes the stage inside blocks (j = 256 .. 1)
// and in it one instanced draw reads the sorted keys. The CPU path makes the same keys on the lanes, sorts them with
// the wide radix sort, and puts the order in frame memory for the vertex program, which projects as it draws.

#define EK_SPLAT_RECORD 32u        // a splat's bytes on the GPU
#define EK_SPLAT_FREE_RANGES 256u
#define EK_SPLAT_DRAW_FLOAT4S 5u
#define EK_SPLAT_SORT_BLOCK 512u   // sort.bento's BLOCK
#define EK_SPLAT_THREADS 256u      // the compute programs' workgroup size
#define EK_SPLAT_DRAW_SOFT 1u      // ek_splat_shared.bento's draw flags
#define EK_SPLAT_DRAW_UNLIT 2u
#define EK_SPLAT_CHECK_PAIRS 200003u // EK_SPLAT_CHECK's test: not a power of two, so the padding is tested too

// Must match SplatScene in shaders/ek_splat_shared.bento.
typedef struct {
  ek_mat4_t view, proj;
  f32 camera[4];   // position; w: 1 for orthographic
  f32 forward[4];
  f32 viewport[4]; // width, height, 1 / width, 1 / height
  f32 sky[4], ground[4];
  u32 info[4];     // instances, the sort's count, draws, lights
  u32 info2[4];    // 0, 0, the CPU's sorted list's first u32 in frame memory, 0
  f32 lights[EK_RENDER_SPLAT_LIGHTS * 4u][4];
  f32 draws[EK_RENDER_SPLAT_DRAWS * EK_SPLAT_DRAW_FLOAT4S][4];
} ek_render_splat_scene_t;

_Static_assert(sizeof(ek_render_splat_scene_t) == 2u * 64u + 7u * 16u + (EK_RENDER_SPLAT_LIGHTS * 4u + EK_RENDER_SPLAT_DRAWS * 5u) * 16u,
               "the splat scene has no hidden padding");
_Static_assert(sizeof(ek_render_splat_scene_t) <= EK_GPU_UNIFORM_RANGE, "the splat scene fits the uniform binding");
_Static_assert(sizeof(ek_render_light_record_t) == 64u, "light records are mesh.bento's");

// Must match Params in shaders/sort.bento.
typedef struct {
  u32 k, j, count, pad;
} ek_render_sort_params_t;

typedef struct {
  u32 handle;
  u32 first, count; // splats in the buffer
} ek_render_splat_cloud_t;

typedef struct {
  u32 cloud; // handle index
  ek_mat4_t transform;
  ek_render_splat_style_t style;
} ek_render_splat_draw_t;

// A scene's splats this frame.
typedef struct {
  u32 draws;
  u32 first[EK_RENDER_SPLAT_DRAWS + 1u]; // each draw's first instance
  u32 instances, sort_count;
  ek_gpu_transient_t uniform;
  u64 *keys, *tmp;      // CPU path, in the 3D frame arena
  u32 *list;            // CPU path: the sorted instances, in frame memory
} ek_render_splat_frame_t;

typedef enum {
  EK_SPLAT_CHECK_OFF = 0,
  EK_SPLAT_CHECK_DISPATCH, // the next frame sorts the test pairs
  EK_SPLAT_CHECK_WAIT,     // their read is on its way
  EK_SPLAT_CHECK_DONE,
} ek_splat_check_t;

typedef struct ek_render_splat {
  bool ok;       // drawing pipelines made
  bool gpu_sort; // compute pipelines made and not EK_SPLAT_SORT=cpu
  ek_gpu_buffer_h buffer;               // EK_RENDER_SPLAT_CAPACITY records, made with the first cloud
  ek_gpu_buffer_h keys, projected;      // the GPU path's, grown to the frame's largest scene
  u64 keys_cap, projected_cap;          // pairs, splats
  ek_render_range_t free[EK_SPLAT_FREE_RANGES];
  u32 free_count;
  ek_pool_t pool;
  ek_render_splat_cloud_t clouds[EK_RENDER_MAX_SPLAT_CLOUDS];
  f32 *positions; // CPU path: every splat's position, as in the buffer
  ek_gpu_pipeline_h draw[2][2]; // [samples 1, 4][GPU sorted, CPU sorted]
  ek_gpu_pipeline_h project, sort_block, sort_step;
  ek_render_splat_draw_t draws[EK_RENDER_MAX_SCENES][EK_RENDER_SPLAT_DRAWS];
  ek_render_splat_frame_t frames[EK_RENDER_MAX_SCENES];
  bool wide;      // the CPU path has keys to make this frame (every lane in ek_render_splat_wide)
  bool warned_draws, warned_scene, warned_memory;
  ek_splat_check_t check;
  u32 check_ticket;
  ek_gpu_buffer_h check_buffer;
  ek_arena_t *positions_arena;
} ek_render_splat_t;

// ---------------------------------------------------------------------------
// Init

static ek_gpu_shader_h ek_render_splat_shader(ek_render_t *r, ek_platform_t *platform, const c8 *name) {
  ek_temp_t scratch = ek_scratch_begin(NULL);
  c8 buf[64];
  sp_str_r path = sp_fmt_buf(buf, sizeof(buf), "data/shaders/{}{}", sp_fmt_cstr(name), sp_fmt_str(ek_gpu_shader_extension(r->gpu)));
  sp_mem_slice_t code = {0};
  ek_err_t err = path.err ? EK_ERR_NOT_FOUND : ek_platform_read_data(platform, scratch.arena, path.value, &code);
  ek_gpu_shader_h shader = {0};
  if (err) {
    EK_LOG(EK_LOG_WARN, "render", "splats: could not read {}: {}", sp_fmt_str(path.err ? sp_str_lit("?") : path.value),
           sp_fmt_cstr(ek_err_name(err)));
  } else {
    shader = ek_gpu_shader_create(r->gpu, &(ek_gpu_shader_desc_t){ .code = code });
  }
  ek_temp_end(scratch);
  return shader;
}

static ek_gpu_pipeline_h ek_render_splat_compute(ek_gpu_t *gpu, ek_gpu_shader_h shader, const c8 *entry) {
  if (!shader.v) return (ek_gpu_pipeline_h){0};
  return ek_gpu_compute_pipeline_create(gpu, &(ek_gpu_compute_desc_t){ .compute = { shader, sp_cstr_as_str(entry) } });
}

static ek_render_splat_t *ek_render_splat_init(ek_render_t *r, ek_arena_t *arena, ek_platform_t *platform) {
  ek_render_splat_t *s = EK_PUSH(arena, ek_render_splat_t);
  ek_pool_init(&s->pool, arena, EK_RENDER_MAX_SPLAT_CLOUDS);
  s->free[0] = (ek_render_range_t){ 0, EK_RENDER_SPLAT_CAPACITY };
  s->free_count = 1;
  ek_gpu_t *gpu = r->gpu;

  ek_gpu_shader_h draw = ek_render_splat_shader(r, platform, "splat");
  if (draw.v) {
    bool ok = true;
    for (u32 m = 0; m < 2 && ok; m++) {
      for (u32 cpu = 0; cpu < 2 && ok; cpu++) {
        s->draw[m][cpu] = ek_gpu_pipeline_create(gpu, &(ek_gpu_pipeline_desc_t){
          .vertex = { draw, sp_cstr_as_str(cpu ? "splat_direct_vs" : "splat_vs") },
          .fragment = { draw, sp_cstr_as_str("splat_fs") },
          .color_formats = { EK_GPU_FORMAT_RGBA16_FLOAT }, .color_count = 1, .blend = EK_GPU_BLEND_PREMULTIPLIED,
          .depth_format = EK_GPU_FORMAT_DEPTH32_FLOAT, .depth_compare = EK_GPU_COMPARE_GREATER,
          .cull = EK_GPU_CULL_NONE, .samples = m ? 4u : 1u,
        });
        ok = s->draw[m][cpu].v != 0;
      }
    }
    s->ok = ok;
    ek_gpu_shader_destroy(gpu, draw);
  }
  if (!s->ok) {
    EK_LOG(EK_LOG_WARN, "render", "splats are off: their programs didn't load");
    return s;
  }

  // The sort is made either way: games sort with it too (ek_render_sort_pairs).
  ek_gpu_shader_h sort = ek_render_splat_shader(r, platform, "sort");
  s->sort_block = ek_render_splat_compute(gpu, sort, "sort_block");
  s->sort_step = ek_render_splat_compute(gpu, sort, "sort_step");
  ek_gpu_shader_destroy(gpu, sort);
  sp_str_t forced = ek_platform_env(platform, "EK_SPLAT_SORT");
  if (!sp_str_equal(forced, sp_str_lit("cpu"))) {
    ek_gpu_shader_h project = ek_render_splat_shader(r, platform, "splat_project");
    s->project = ek_render_splat_compute(gpu, project, "splat_project");
    ek_gpu_shader_destroy(gpu, project);
    s->gpu_sort = s->project.v && s->sort_block.v && s->sort_step.v;
    if (!s->gpu_sort) EK_LOG(EK_LOG_WARN, "render", "splats: no compute programs; the lanes sort them");
  }
  if (!s->gpu_sort) {
    // The keys come from positions: the CPU keeps them (address space reserved, pages used as clouds fill it).
    ek_arena_t *pa = ek_arena_create((u64)EK_RENDER_SPLAT_CAPACITY * 12u + EK_KB(64));
    s->positions = pa ? EK_PUSH_ARRAY_NO_ZERO(pa, f32, (u64)EK_RENDER_SPLAT_CAPACITY * 3u) : NULL;
    s->positions_arena = pa;
    if (!s->positions) s->ok = false;
  } else if (ek_platform_env(platform, "EK_SPLAT_CHECK").len) {
    s->check = EK_SPLAT_CHECK_DISPATCH;
  }
  return s;
}

static void ek_render_splat_shutdown(ek_render_t *r, ek_render_splat_t *s) {
  if (!s) return;
  ek_gpu_t *gpu = r->gpu;
  for (u32 m = 0; m < 2; m++) {
    for (u32 c = 0; c < 2; c++) ek_gpu_pipeline_destroy(gpu, s->draw[m][c]);
  }
  ek_gpu_pipeline_destroy(gpu, s->project);
  ek_gpu_pipeline_destroy(gpu, s->sort_block);
  ek_gpu_pipeline_destroy(gpu, s->sort_step);
  ek_gpu_buffer_destroy(gpu, s->buffer);
  ek_gpu_buffer_destroy(gpu, s->keys);
  ek_gpu_buffer_destroy(gpu, s->projected);
  ek_gpu_buffer_destroy(gpu, s->check_buffer);
  if (s->check_ticket) ek_gpu_read_free(gpu, s->check_ticket);
  if (s->positions_arena) ek_arena_destroy(s->positions_arena);
  *s = (ek_render_splat_t){0};
}

// ---------------------------------------------------------------------------
// Clouds

static ek_render_splat_t *ek_render_splat_state(ek_render_t *r) {
  return r->r3d ? r->r3d->splat : NULL;
}

ek_render_splats_h ek_render_splats_create(ek_render_t *r, const ek_surfel_t *surfels, u32 count) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_splat_t *s = ek_render_splat_state(r);
  if (!s || !s->ok || !count) return (ek_render_splats_h){0};
  if (!s->buffer.v) {
    s->buffer = ek_gpu_buffer_create(r->gpu, (u64)EK_RENDER_SPLAT_CAPACITY * EK_SPLAT_RECORD);
    if (!s->buffer.v) {
      EK_LOG(EK_LOG_ERROR, "render", "splats: no memory for their buffer");
      s->ok = false;
      return (ek_render_splats_h){0};
    }
  }
  u64 at = 0;
  u32 handle = ek_pool_alloc(&s->pool);
  if (!handle || !ek_render_ranges_alloc(s->free, &s->free_count, count, &at)) {
    if (handle) ek_pool_free(&s->pool, handle);
    EK_LOG(EK_LOG_ERROR, "render", "splats: no room for {} more (every cloud together holds {}, {} clouds)",
           sp_fmt_uint(count), sp_fmt_uint(EK_RENDER_SPLAT_CAPACITY), sp_fmt_uint(EK_RENDER_MAX_SPLAT_CLOUDS));
    return (ek_render_splats_h){0};
  }
  // Records in pieces through scratch: position and radius, then normal and colour.
  ek_temp_t scratch = ek_scratch_begin(NULL);
  const u32 piece = 1u << 16;
  u32 *rec = EK_PUSH_ARRAY_NO_ZERO(scratch.arena, u32, (u64)piece * 8u);
  bool ok = true;
  for (u32 from = 0; from < count && ok; from += piece) {
    u32 n = EK_MIN(piece, count - from);
    for (u32 i = 0; i < n; i++) {
      const ek_surfel_t *f = &surfels[from + i];
      u32 *o = rec + (u64)i * 8u;
      EK_MEM_COPY(o, f->position, 12);
      EK_MEM_COPY(o + 3, &f->radius, 4);
      o[4] = f->normal;
      o[5] = f->color;
      o[6] = 0;
      o[7] = 0;
      if (s->positions) EK_MEM_COPY(s->positions + (at + from + i) * 3u, f->position, 12);
    }
    ok = ek_gpu_buffer_write(r->gpu, s->buffer, (at + from) * EK_SPLAT_RECORD, rec, (u64)n * EK_SPLAT_RECORD);
  }
  ek_temp_end(scratch);
  if (!ok) {
    ek_render_ranges_release(s->free, &s->free_count, EK_SPLAT_FREE_RANGES, at, count, "splat");
    ek_pool_free(&s->pool, handle);
    return (ek_render_splats_h){0};
  }
  s->clouds[ek_handle_index(handle)] = (ek_render_splat_cloud_t){ handle, (u32)at, count };
  return (ek_render_splats_h){ handle };
}

static ek_render_splat_cloud_t *ek_render_splat_cloud(ek_render_splat_t *s, ek_render_splats_h h) {
  if (!s || !h.v || !ek_pool_alive(&s->pool, h.v)) return NULL;
  return &s->clouds[ek_handle_index(h.v)];
}

void ek_render_splats_destroy(ek_render_t *r, ek_render_splats_h splats) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_splat_t *s = ek_render_splat_state(r);
  ek_render_splat_cloud_t *c = ek_render_splat_cloud(s, splats);
  if (!c) return;
  // Draws recorded this frame still name it: they're dropped when prepared (the handle is dead).
  ek_render_ranges_release(s->free, &s->free_count, EK_SPLAT_FREE_RANGES, c->first, c->count, "splat");
  *c = (ek_render_splat_cloud_t){0};
  ek_pool_free(&s->pool, splats.v);
}

u32 ek_render_splats_count(ek_render_t *r, ek_render_splats_h splats) {
  ek_render_splat_cloud_t *c = ek_render_splat_cloud(ek_render_splat_state(r), splats);
  return c ? c->count : 0u;
}

// ---------------------------------------------------------------------------
// Draws

void ek_render_splats_draw(ek_render_t *r, ek_render_splats_h splats, const ek_mat4_t *transform,
                           const ek_render_splat_style_t *style) {
  EK_ASSERT(ek_lane_idx() == 0 && "splats draw from lane 0");
  ek_render3d_t *d = r->r3d;
  ek_render_splat_t *s = ek_render_splat_state(r);
  if (!d || !s || !s->ok || d->current < 0 || !ek_render_splat_cloud(s, splats)) return;
  ek_render_splat_frame_t *f = &s->frames[d->current];
  if (f->draws == EK_RENDER_SPLAT_DRAWS) {
    if (!s->warned_draws) {
      EK_LOG(EK_LOG_WARN, "render", "more than {} splat draws in a scene: the rest are dropped",
             sp_fmt_uint(EK_RENDER_SPLAT_DRAWS));
    }
    s->warned_draws = true;
    return;
  }
  s->draws[d->current][f->draws++] = (ek_render_splat_draw_t){
    .cloud = ek_handle_index(splats.v), .transform = transform ? *transform : EK_MAT4_IDENTITY,
    .style = style ? *style : (ek_render_splat_style_t){0},
  };
}

// The view depth's bits as an unsigned integer that orders like the float, inverted (far first); culled: last.
static u32 ek_render_splat_depth_key(f32 z) {
  u32 bits;
  EK_MEM_COPY(&bits, &z, 4);
  u32 ordered = (bits & 0x80000000u) ? ~bits : bits | 0x80000000u;
  return ~ordered;
}

static u32 ek_render_splat_pow2(u32 n) {
  u32 p = EK_SPLAT_SORT_BLOCK;
  while (p < n) p <<= 1;
  return p;
}

static bool ek_render_splat_grow(ek_render_t *r, ek_gpu_buffer_h *b, u64 *cap, u64 need, u64 unit) {
  if (*cap >= need) return true;
  ek_gpu_buffer_destroy(r->gpu, *b); // frames in flight keep it until they finish
  *b = ek_gpu_buffer_create(r->gpu, need * unit);
  *cap = b->v ? need : 0;
  return b->v != 0;
}

// Lane 0, at the end of ek_render3d_prepare: each scene's uniform; the GPU path's buffers; the CPU path's arrays.
static void ek_render_splat_prepare(ek_render_t *r, ek_render3d_t *d) {
  ek_render_splat_t *s = d->splat;
  if (!s || !s->ok) return;
  s->wide = false;
  r->stats.splats = 0;
  r->stats.splats_cpu = !s->gpu_sort;
  for (u32 i = 0; i < d->scene_count; i++) {
    ek_render_scene_t *sc = &d->scenes[i];
    ek_render_splat_frame_t *f = &s->frames[i];
    f->instances = 0;
    f->keys = NULL;
    f->list = NULL;
    f->uniform = (ek_gpu_transient_t){0};
    if (!f->draws || sc->rank == UINT32_MAX || !sc->any || !sc->uniform.data) continue;
    ek_render_splat_scene_t u = {
      .view = sc->desc.view,
      .proj = sc->desc.projection,
      .camera = { sc->camera.x, sc->camera.y, sc->camera.z, sc->desc.projection.m[3][3] == 1.0f ? 1.0f : 0.0f },
      .viewport = { (f32)sc->width, (f32)sc->height, 1.0f / (f32)sc->width, 1.0f / (f32)sc->height },
    };
    const ek_render_scene_uniform_t *su = sc->uniform.data;
    EK_MEM_COPY(u.forward, su->forward, 12);
    EK_MEM_COPY(u.sky, su->sky, 12);
    EK_MEM_COPY(u.ground, su->ground, 12);
    u32 lights = EK_MIN(sc->light_count, EK_RENDER_SPLAT_LIGHTS);
    EK_MEM_COPY(u.lights, sc->lights, (u64)lights * sizeof(ek_render_light_record_t));
    u32 kept = 0, total = 0;
    for (u32 k = 0; k < f->draws; k++) {
      const ek_render_splat_draw_t *dr = &s->draws[i][k];
      const ek_render_splat_cloud_t *c = &s->clouds[dr->cloud];
      if (!c->handle) continue; // destroyed since
      if ((u64)total + c->count > EK_RENDER_SPLAT_SCENE_MAX) {
        if (!s->warned_scene) {
          EK_LOG(EK_LOG_WARN, "render", "a scene's splat draws pass {} splats: the rest are dropped",
                 sp_fmt_uint(EK_RENDER_SPLAT_SCENE_MAX));
        }
        s->warned_scene = true;
        break;
      }
      const ek_render_splat_style_t *st = &dr->style;
      f32 *o = u.draws[kept * EK_SPLAT_DRAW_FLOAT4S];
      for (u32 row = 0; row < 3; row++) {
        for (u32 col = 0; col < 4; col++) o[row * 4u + col] = dr->transform.m[col][row];
      }
      u32 flags = (st->soft ? EK_SPLAT_DRAW_SOFT : 0u) | (st->unlit ? EK_SPLAT_DRAW_UNLIT : 0u) | EK_MIN(st->bands, 255u) << 8;
      u32 info[4] = { c->first, c->count, total, flags };
      EK_MEM_COPY(o + 12, info, sizeof(info));
      // Soft: the radius is two standard deviations, the quad reaches three.
      f32 scale = st->scale > 0.0f ? st->scale : 1.0f;
      o[16] = st->soft ? scale * 0.5f : scale;
      o[17] = st->opacity > 0.0f ? EK_MIN(st->opacity, 1.0f) : 1.0f;
      o[18] = st->thickness > 0.0f ? st->thickness : 0.45f;
      o[19] = st->soft ? 3.0f : 1.0f;
      s->draws[i][kept] = *dr;
      f->first[kept] = total;
      total += c->count;
      kept++;
    }
    f->first[kept] = total;
    f->draws = kept;
    if (!total) continue;
    f->instances = total;
    f->sort_count = s->gpu_sort ? ek_render_splat_pow2(total) : 0u;
    u.info[0] = total;
    u.info[1] = f->sort_count;
    u.info[2] = kept;
    u.info[3] = lights;
    if (s->gpu_sort) {
      bool ok = ek_render_splat_grow(r, &s->keys, &s->keys_cap, f->sort_count, 8u) &&
                ek_render_splat_grow(r, &s->projected, &s->projected_cap, f->sort_count, EK_SPLAT_RECORD);
      if (!ok) {
        if (!s->warned_memory) EK_LOG(EK_LOG_ERROR, "render", "splats: no GPU memory to sort {}", sp_fmt_uint(total));
        s->warned_memory = true;
        f->instances = 0;
        continue;
      }
    } else {
      ek_gpu_transient_t list = ek_gpu_transient_alloc(r->cmd, (u64)total * 4u);
      f->keys = ek_arena_try_push(d->frame, (u64)total * 8u, 8u, false);
      f->tmp = ek_arena_try_push(d->frame, (u64)total * 8u, 8u, false);
      if (!list.data || !f->keys || !f->tmp) {
        if (!s->warned_memory) EK_LOG(EK_LOG_ERROR, "render", "splats: no frame memory to sort {}", sp_fmt_uint(total));
        s->warned_memory = true;
        f->instances = 0;
        continue;
      }
      f->list = list.data;
      u.info2[2] = (u32)(list.offset / 4u);
      s->wide = true;
    }
    f->uniform = ek_gpu_transient_alloc(r->cmd, sizeof(u));
    if (!f->uniform.data) {
      f->instances = 0;
      continue;
    }
    EK_MEM_COPY(f->uniform.data, &u, sizeof(u));
    r->stats.splats += total;
  }
}

// Every lane, after ek_render3d_prepare_wide (CPU path): keys, the wide sort, the list.
static void ek_render_splat_wide(ek_render_t *r, ek_render3d_t *d) {
  ek_render_splat_t *s = d ? d->splat : NULL;
  if (!s || !s->wide) return;
  for (u32 i = 0; i < d->scene_count; i++) {
    ek_render_splat_frame_t *f = &s->frames[i];
    if (!f->instances || !f->keys) continue;
    const ek_render_scene_t *sc = &d->scenes[i];
    const ek_render_scene_uniform_t *su = sc->uniform.data;
    ek_vec3_t forward = { su->forward[0], su->forward[1], su->forward[2] };
    ek_range_t range = ek_lane_range(f->instances);
    u32 k = 0;
    for (u64 g = range.min; g < range.max; g++) {
      while (g >= f->first[k + 1u]) k++; // the draw g belongs to
      const ek_render_splat_draw_t *dr = &s->draws[i][k];
      const f32 *p = s->positions + ((u64)s->clouds[dr->cloud].first + (g - f->first[k])) * 3u;
      ek_vec3_t world = ek_mat4_transform_point(dr->transform, (ek_vec3_t){ p[0], p[1], p[2] });
      f32 z = ek_vec3_dot(ek_vec3_sub(world, sc->camera), forward);
      f->keys[g] = (u64)ek_render_splat_depth_key(z) << 32 | g;
    }
    ek_lane_sync();
    ek_sort_u64_wide(f->keys, NULL, f->tmp, NULL, f->instances, 0u, 64u, r->hist);
    for (u64 g = range.min; g < range.max; g++) f->list[g] = (u32)f->keys[g];
    ek_lane_sync();
  }
  ek_lane_sync();
  if (ek_lane_idx() == 0) s->wide = false;
}

static void ek_render_splat_sort_params(ek_gpu_cmd_t *cmd, u32 k, u32 j, u32 count) {
  ek_gpu_transient_t p = ek_gpu_transient_alloc(cmd, sizeof(ek_render_sort_params_t));
  if (!p.data) return;
  ek_render_sort_params_t v = { k, j, count, 0 };
  EK_MEM_COPY(p.data, &v, sizeof(v));
  ek_gpu_bind(cmd, p, (ek_gpu_transient_t){0});
}

// Sorts count (a power of two, 512 or more) key pairs in keys, ascending.
static void ek_render_splat_sort(ek_render_splat_t *s, ek_gpu_cmd_t *cmd, ek_gpu_buffer_h keys, u32 count) {
  ek_gpu_bind_buffers(cmd, (ek_gpu_buffer_h[EK_GPU_BOUND_BUFFERS]){ keys });
  ek_gpu_set_pipeline(cmd, s->sort_block);
  ek_render_splat_sort_params(cmd, 0, 0, count);
  ek_gpu_dispatch(cmd, count / EK_SPLAT_SORT_BLOCK, 1, 1);
  for (u32 k = EK_SPLAT_SORT_BLOCK * 2u; k <= count && k; k <<= 1) {
    ek_gpu_set_pipeline(cmd, s->sort_step);
    for (u32 j = k / 2u; j >= EK_SPLAT_SORT_BLOCK; j >>= 1) {
      ek_render_splat_sort_params(cmd, k, j, count);
      ek_gpu_dispatch(cmd, count / 2u / EK_SPLAT_THREADS, 1, 1);
    }
    ek_gpu_set_pipeline(cmd, s->sort_block);
    ek_render_splat_sort_params(cmd, k, 0, count);
    ek_gpu_dispatch(cmd, count / EK_SPLAT_SORT_BLOCK, 1, 1);
  }
}

// EK_SPLAT_CHECK: once, the GPU sort over made-up pairs against ek_sort_u64; the verdict goes to the log.
static void ek_render_splat_check(ek_render_t *r, ek_render_splat_t *s, ek_gpu_cmd_t *cmd) {
  u32 count = ek_render_splat_pow2(EK_SPLAT_CHECK_PAIRS);
  if (s->check == EK_SPLAT_CHECK_DISPATCH) {
    s->check_buffer = ek_gpu_buffer_create(r->gpu, (u64)count * 8u);
    ek_temp_t scratch = ek_scratch_begin(NULL);
    u32 *pairs = EK_PUSH_ARRAY_NO_ZERO(scratch.arena, u32, (u64)count * 2u);
    for (u32 i = 0; i < count; i++) {
      // Few distinct keys, so equal keys are ordered by their values; then the padding.
      pairs[i * 2u] = i < EK_SPLAT_CHECK_PAIRS ? ek_hash_rand(7u, i) % 50000u : 0xFFFFFFFFu;
      pairs[i * 2u + 1u] = i < EK_SPLAT_CHECK_PAIRS ? ek_hash_rand(8u, i) : 0xFFFFFFFFu;
    }
    bool ok = s->check_buffer.v && ek_gpu_buffer_write(r->gpu, s->check_buffer, 0, pairs, (u64)count * 8u);
    ek_temp_end(scratch);
    if (!ok) {
      EK_LOG(EK_LOG_ERROR, "render", "splat sort check: no buffer");
      s->check = EK_SPLAT_CHECK_DONE;
      return;
    }
    ek_render_splat_sort(s, cmd, s->check_buffer, count);
    s->check_ticket = ek_gpu_buffer_read(r->gpu, s->check_buffer, 0, (u64)count * 8u);
    s->check = s->check_ticket ? EK_SPLAT_CHECK_WAIT : EK_SPLAT_CHECK_DONE;
    return;
  }
  u32 w = 0, h = 0;
  ek_gpu_read_t st = ek_gpu_read_poll(r->gpu, s->check_ticket, &w, &h);
  if (st == EK_GPU_READ_PENDING) return;
  s->check = EK_SPLAT_CHECK_DONE;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u64 n = EK_SPLAT_CHECK_PAIRS;
  u32 *got = EK_PUSH_ARRAY_NO_ZERO(scratch.arena, u32, (u64)count * 2u);
  u64 *want = EK_PUSH_ARRAY_NO_ZERO(scratch.arena, u64, n), *tmp = EK_PUSH_ARRAY_NO_ZERO(scratch.arena, u64, n);
  bool read = st == EK_GPU_READ_READY && (u64)w * 4u == (u64)count * 8u && ek_gpu_read_take(r->gpu, s->check_ticket, (u8 *)got);
  ek_gpu_read_free(r->gpu, s->check_ticket);
  s->check_ticket = 0;
  if (!read) {
    EK_LOG(EK_LOG_ERROR, "render", "splat sort check: the read failed");
  } else {
    for (u64 i = 0; i < n; i++) want[i] = (u64)(ek_hash_rand(7u, (u32)i) % 50000u) << 32 | ek_hash_rand(8u, (u32)i);
    ek_sort_u64(want, NULL, tmp, NULL, n, 0u, 64u);
    u64 wrong = 0;
    for (u64 i = 0; i < n; i++) wrong += ((u64)got[i * 2u] << 32 | got[i * 2u + 1u]) != want[i];
    for (u64 i = n; i < count; i++) wrong += got[i * 2u] != 0xFFFFFFFFu;
    if (wrong) {
      EK_LOG(EK_LOG_ERROR, "render", "splat sort check: {} of {} pairs out of place", sp_fmt_uint(wrong), sp_fmt_uint(n));
    } else {
      EK_LOG(EK_LOG_INFO, "render", "splat sort check: the GPU's order is the CPU's ({} pairs)", sp_fmt_uint(n));
    }
  }
  ek_temp_end(scratch);
  ek_gpu_buffer_destroy(r->gpu, s->check_buffer);
  s->check_buffer = (ek_gpu_buffer_h){0};
}

// Outside passes, before scene i's HDR pass: the GPU path's projection and sort.
static void ek_render_splat_compute_scene(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i) {
  ek_render_splat_t *s = d->splat;
  if (!s || !s->gpu_sort) return;
  if (s->check == EK_SPLAT_CHECK_DISPATCH || s->check == EK_SPLAT_CHECK_WAIT) ek_render_splat_check(r, s, cmd);
  const ek_render_splat_frame_t *f = &s->frames[i];
  if (!f->instances) return;
  ek_gpu_set_pipeline(cmd, s->project);
  ek_gpu_bind(cmd, f->uniform, (ek_gpu_transient_t){0});
  ek_gpu_bind_buffers(cmd, (ek_gpu_buffer_h[EK_GPU_BOUND_BUFFERS]){ s->buffer, s->keys, s->projected });
  ek_gpu_dispatch(cmd, f->sort_count / EK_SPLAT_THREADS, 1, 1);
  ek_render_splat_sort(s, cmd, s->keys, f->sort_count);
}

// Inside scene i's HDR pass, after the opaque meshes and the sky.
static void ek_render_splat_draw_scene(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i) {
  ek_render_splat_t *s = d->splat;
  if (!s || !s->ok) return;
  const ek_render_splat_frame_t *f = &s->frames[i];
  if (!f->instances) return;
  ek_gpu_set_pipeline(cmd, s->draw[d->scenes[i].samples > 1][s->gpu_sort ? 0 : 1]);
  ek_gpu_bind(cmd, f->uniform, (ek_gpu_transient_t){0});
  ek_gpu_bind_buffers(cmd, (ek_gpu_buffer_h[EK_GPU_BOUND_BUFFERS]){ s->buffer, s->keys, s->projected });
  ek_gpu_draw(cmd, 6, f->instances, 0, 0);
  r->stats.draws3d++;
}

// Lane 0, when a frame's recording is emptied.
static void ek_render_splat_reset(ek_render_splat_t *s) {
  if (!s) return;
  for (u32 i = 0; i < EK_RENDER_MAX_SCENES; i++) s->frames[i] = (ek_render_splat_frame_t){0};
}
