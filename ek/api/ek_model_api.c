// ek.h's models: cooked glTF (asset/ek_model.h) loaded into meshes,
// materials and textures, drawn node by node. A unity fragment after
// ek_3d_api.c.

#define EK_MODELS 256u

typedef struct {
  ek_render_mesh_h mesh;
  ek_render_material_h material; // 0: the default
} ek_model_part_t;

typedef struct {
  u32 handle;
  ek_arena_t *arena; // everything below
  ek_model_part_t *parts; // by primitive
  u32 part_count;
  ek_mat4_t *world;       // by node
  s32 *node_mesh;         // by node: the mesh, or -1
  ek_model_mesh_t *meshes;
  u32 node_count;
  ek_render_material_h *materials;
  u32 material_count;
  ek_gpu_texture_h *textures; // two per image: colour, data (0: not used that way)
  u32 image_count;
  ek_aabb_t bounds;
} ek_model_slot_t;

struct ek_model_api {
  ek_pool_t pool;
  ek_model_slot_t slots[EK_MODELS];
};

static ek_model_api_t *ek_model_api(ek_t *e) {
  if (!e->models) {
    EK_ASSERT(ek_lane_idx() == 0);
    e->models = EK_PUSH(e->arena, ek_model_api_t);
    ek_pool_init(&e->models->pool, e->arena, EK_MODELS);
  }
  return e->models;
}

static void ek_model_free(ek_t *e, ek_model_slot_t *m) {
  for (u32 i = 0; i < m->part_count; i++) ek_render_mesh_destroy(e->render, m->parts[i].mesh);
  for (u32 i = 0; i < m->material_count; i++) ek_render_material_destroy(e->render, m->materials[i]);
  for (u32 i = 0; i < m->image_count * 2u; i++) {
    if (m->textures[i].v) ek_render_texture_destroy(e->render, m->textures[i]);
  }
  if (m->arena) ek_arena_destroy(m->arena);
  *m = (ek_model_slot_t){0};
}

static ek_color_t ek_model_srgb(const f32 *linear, f32 alpha) {
  u8 c[3];
  for (u32 k = 0; k < 3; k++) {
    f32 l = ek_clampf(linear[k], 0.0f, 1.0f);
    f32 s = l <= 0.0031308f ? l * 12.92f : 1.055f * ek_powf(l, 1.0f / 2.4f) - 0.055f;
    c[k] = (u8)(s * 255.0f + 0.5f);
  }
  return (ek_color_t){ c[0], c[1], c[2], (u8)(ek_clampf(alpha, 0.0f, 1.0f) * 255.0f + 0.5f) };
}

// The texture a material slot asks for, made the first time (colour or data).
static ek_gpu_texture_h ek_model_texture(ek_t *e, ek_model_slot_t *m, const ek_model_view_t *v, sp_mem_slice_t file,
                                         ek_model_texture_t ref, bool data) {
  if (ref.image < 0 || !v->images[ref.image].size) return (ek_gpu_texture_h){0};
  ek_gpu_texture_h *t = &m->textures[(u32)ref.image * 2u + (data ? 1u : 0u)];
  if (t->v) return *t;
  const ek_model_image_t *img = &v->images[ref.image];
  ek_temp_t work = ek_scratch_begin(NULL);
  ek_temp_t out = ek_scratch_begin(work.arena);
  ek_image_t image;
  ek_err_t err = ek_image_decode(out.arena, work.arena, (sp_mem_slice_t){ file.data + img->at, img->size }, &image);
  if (err == EK_OK) {
    *t = ek_render_texture_create_pro(e->render, image.width, image.height, image.rgba,
                                      EK_RENDER_TEXTURE_MIPMAPS | (data ? EK_RENDER_TEXTURE_LINEAR : 0u));
    s32 wrap = ref.wrap == EK_MODEL_WRAP_CLAMP ? EK_GPU_WRAP_CLAMP : ref.wrap == EK_MODEL_WRAP_MIRROR ? EK_GPU_WRAP_MIRROR : EK_GPU_WRAP_REPEAT;
    ek_render_texture_sampling_part(e->render, *t, ref.nearest ? EK_GPU_FILTER_NEAREST : EK_GPU_FILTER_LINEAR, wrap);
  } else {
    EK_LOG(EK_LOG_WARN, "model", "image {}: {}; drawn without it", sp_fmt_int(ref.image), sp_fmt_cstr(ek_err_name(err)));
  }
  ek_temp_end(out);
  ek_temp_end(work);
  return *t;
}

static ek_model_t ek_model_load_raw(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "models load on lane 0, outside ek_draw_begin/end");
  if (!e->render) return (ek_model_t){0};
  ek_3d_api(e);
  ek_model_api_t *api = ek_model_api(e);
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  ek_temp_t file_scope = ek_scratch_begin(NULL);
  sp_mem_slice_t file;
  ek_model_view_t v;
  ek_err_t err = ek_platform_read_data(e->platform, file_scope.arena, name, &file);
  if (err == EK_OK) err = ek_model_parse(file, &v);
  u32 handle = err == EK_OK ? ek_pool_alloc(&api->pool) : 0u;
  if (err == EK_OK && !handle) err = EK_ERR_OUT_OF_MEMORY;
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "model", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
    ek_temp_end(file_scope);
    return (ek_model_t){0};
  }
  const ek_model_header_t *h = v.header;
  ek_model_slot_t *m = &api->slots[ek_handle_index(handle)];
  u64 bytes = EK_KB(64) + (u64)h->primitive_count * sizeof(ek_model_part_t) +
              (u64)h->node_count * (sizeof(ek_mat4_t) + sizeof(s32)) + (u64)h->mesh_count * sizeof(ek_model_mesh_t) +
              (u64)h->material_count * sizeof(ek_render_material_h) + (u64)h->image_count * 2u * sizeof(ek_gpu_texture_h);
  *m = (ek_model_slot_t){ .handle = handle, .arena = ek_arena_create(bytes * 2u) };
  m->parts = EK_PUSH_ARRAY(m->arena, ek_model_part_t, h->primitive_count + 1u);
  m->world = EK_PUSH_ARRAY(m->arena, ek_mat4_t, h->node_count + 1u);
  m->node_mesh = EK_PUSH_ARRAY(m->arena, s32, h->node_count + 1u);
  m->meshes = EK_PUSH_ARRAY(m->arena, ek_model_mesh_t, h->mesh_count + 1u);
  m->materials = EK_PUSH_ARRAY(m->arena, ek_render_material_h, h->material_count + 1u);
  m->textures = EK_PUSH_ARRAY(m->arena, ek_gpu_texture_h, (u64)h->image_count * 2u + 1u);
  m->image_count = h->image_count;
  m->node_count = h->node_count;
  m->bounds = (ek_aabb_t){ { h->bounds[0], h->bounds[1], h->bounds[2] }, { h->bounds[3], h->bounds[4], h->bounds[5] } };
  ek_model_world_matrices(&v, m->world);
  for (u32 i = 0; i < h->node_count; i++) m->node_mesh[i] = v.nodes[i].mesh;
  if (h->mesh_count) EK_MEM_COPY(m->meshes, v.meshes, (u64)h->mesh_count * sizeof(ek_model_mesh_t));

  for (u32 i = 0; i < h->material_count; i++) {
    const ek_model_material_t *src = &v.materials[i];
    ek_render_material_t mat = {
      .base_color = ek_model_srgb(src->base, src->base[3]),
      .base_texture = ek_model_texture(e, m, &v, file, src->textures[EK_MODEL_TEX_BASE], false),
      .metallic = src->metallic,
      .roughness = EK_MAX(src->roughness, 0.02f),
      .metal_rough_texture = ek_model_texture(e, m, &v, file, src->textures[EK_MODEL_TEX_METAL_ROUGH], true),
      .normal_texture = ek_model_texture(e, m, &v, file, src->textures[EK_MODEL_TEX_NORMAL], true),
      .normal_scale = src->normal_scale,
      .occlusion_texture = ek_model_texture(e, m, &v, file, src->textures[EK_MODEL_TEX_OCCLUSION], true),
      .occlusion_strength = src->occlusion_strength,
      .emissive_texture = ek_model_texture(e, m, &v, file, src->textures[EK_MODEL_TEX_EMISSIVE], false),
      .alpha = src->alpha == EK_MODEL_ALPHA_MASK ? EK_RENDER_ALPHA_MASK
               : src->alpha == EK_MODEL_ALPHA_BLEND ? EK_RENDER_ALPHA_BLEND
                                                   : EK_RENDER_ALPHA_OPAQUE,
      .alpha_cutoff = src->alpha_cutoff,
      .transmission = src->transmission,
      .ior = src->ior,
      .thickness = src->thickness,
      .transmission_texture = ek_model_texture(e, m, &v, file, src->textures[EK_MODEL_TEX_TRANSMISSION], true),
      .double_sided = src->double_sided != 0,
      .unlit = src->unlit != 0,
    };
    // Emissive: the brightest channel in strength, the colour as sRGB bytes.
    f32 peak = EK_MAX(src->emissive[0], EK_MAX(src->emissive[1], src->emissive[2]));
    if (peak > 0.0f) {
      f32 unit[3] = { src->emissive[0] / peak, src->emissive[1] / peak, src->emissive[2] / peak };
      mat.emissive = ek_model_srgb(unit, 1.0f);
      mat.emissive_strength = peak * src->emissive_strength;
    }
    m->materials[i] = ek_render_material_create(e->render, &mat);
    m->material_count = i + 1u;
  }
  for (u32 i = 0; i < h->primitive_count; i++) {
    const ek_model_primitive_t *p = &v.primitives[i];
    m->parts[i] = (ek_model_part_t){
      .mesh = ek_render_mesh_create_packed(e->render, v.vertices + p->vertex_first, p->vertex_count, v.indices + p->index_first,
                                           p->index_count),
      .material = p->material >= 0 ? m->materials[p->material] : (ek_render_material_h){0},
    };
    m->part_count = i + 1u;
    if (!m->parts[i].mesh.v) {
      EK_LOG(EK_LOG_ERROR, "model", "{}: its meshes don't fit", sp_fmt_str(name));
      ek_model_free(e, m);
      ek_pool_free(&api->pool, handle);
      ek_temp_end(file_scope);
      return (ek_model_t){0};
    }
  }
  ek_temp_end(file_scope);
  return (ek_model_t){ handle };
}

ek_model_t ek_model_load(ek_t *e, const char *path) {
  ek_model_t model = ek_model_load_raw(e, path);
  if (model.v && path) ek_reload_watch_model(e, model.v, sp_cstr_as_str(path));
  return model;
}

static const ek_model_slot_t *ek_model_get(ek_t *e, ek_model_t model) {
  ek_model_api_t *api = e->models;
  if (!api || !model.v || !ek_pool_alive(&api->pool, model.v)) return NULL;
  return &api->slots[ek_handle_index(model.v)];
}

void ek_draw_model_pro(ek_t *e, ek_model_t model, ek_mat4_t transform, ek_color_t tint, u32 flags) {
  const ek_model_slot_t *m = e->render ? ek_model_get(e, model) : NULL;
  if (!m) return;
  for (u32 n = 0; n < m->node_count; n++) {
    if (m->node_mesh[n] < 0) continue;
    ek_mat4_t world = ek_mat4_mul(transform, m->world[n]);
    const ek_model_mesh_t *me = &m->meshes[m->node_mesh[n]];
    for (u32 p = me->primitive_first; p < me->primitive_first + me->primitive_count; p++) {
      ek_render_mesh_draw(e->render, m->parts[p].mesh, m->parts[p].material, &world, tint, flags);
    }
  }
}

void ek_draw_model(ek_t *e, ek_model_t model, ek_mat4_t transform) {
  ek_draw_model_pro(e, model, transform, EK_BLANK, 0);
}

ek_aabb_t ek_model_bounds(ek_t *e, ek_model_t model) {
  const ek_model_slot_t *m = ek_model_get(e, model);
  return m ? m->bounds : (ek_aabb_t){0};
}

void ek_model_unload(ek_t *e, ek_model_t model) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_reload_unwatch_model(e, model.v);
  ek_model_api_t *api = e->models;
  if (!api || !model.v || !ek_pool_alive(&api->pool, model.v)) return;
  ek_model_free(e, &api->slots[ek_handle_index(model.v)]);
  ek_pool_free(&api->pool, model.v);
}
