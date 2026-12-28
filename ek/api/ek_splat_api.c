// ek.h's splats: clouds made from splat values or surfelised from a cooked
// model (render/ek_surfel.c), drawn by the 3D renderer (ek_render_splat.c).
// A unity fragment after ek_model_api.c.

ek_splats_t ek_splats_create(ek_t *e, const ek_splat_t *splats, u32 count) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "splats are made on lane 0, outside ek_draw_begin/end");
  if (!e->render || !splats || !count) return (ek_splats_t){0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_surfel_t *s = ek_arena_try_push(scratch.arena, (u64)count * sizeof(ek_surfel_t), 16u, false);
  ek_splats_t out = {0};
  if (s) {
    for (u32 i = 0; i < count; i++) {
      const ek_splat_t *p = &splats[i];
      s[i] = (ek_surfel_t){ { p->position.x, p->position.y, p->position.z }, p->radius,
                            ek_mesh_oct_encode(ek_vec3_normalize(p->normal)), 0 };
      EK_MEM_COPY(&s[i].color, &p->color, sizeof(u32));
    }
    out.v = ek_render_splats_create(e->render, s, count).v;
  } else {
    EK_LOG(EK_LOG_ERROR, "splats", "no memory to make {} splats", sp_fmt_uint(count));
  }
  ek_temp_end(scratch);
  return out;
}

// The model at path surfelised into arena: their count (0 on failure, logged).
static u64 ek_splats_surfelize(ek_t *e, const char *path, f32 spacing, ek_arena_t *arena, ek_surfel_t **out) {
  *out = NULL;
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  u64 t0 = ek_platform_time_ns();
  ek_temp_t file_scope = ek_scratch_begin(arena);
  sp_mem_slice_t file;
  ek_model_view_t v;
  ek_err_t err = ek_platform_read_data(e->platform, file_scope.arena, name, &file);
  if (err == EK_OK) err = ek_model_parse(file, &v);
  ek_surfels_t surfels = {0};
  if (err == EK_OK) {
    const ek_model_header_t *h = v.header;
    ek_mat4_t *world = EK_PUSH_ARRAY(file_scope.arena, ek_mat4_t, h->node_count + 1u);
    ek_model_world_matrices(&v, world);
    ek_image_t *images = EK_PUSH_ARRAY(file_scope.arena, ek_image_t, h->image_count + 1u);
    bool *tried = EK_PUSH_ARRAY(file_scope.arena, bool, h->image_count + 1u);
    u32 count = 0;
    for (u32 n = 0; n < h->node_count; n++) {
      if (v.nodes[n].mesh >= 0) count += v.meshes[v.nodes[n].mesh].primitive_count;
    }
    ek_surfel_part_t *parts = EK_PUSH_ARRAY(file_scope.arena, ek_surfel_part_t, count + 1u);
    u32 at = 0;
    for (u32 n = 0; n < h->node_count; n++) {
      if (v.nodes[n].mesh < 0) continue;
      const ek_model_mesh_t *me = &v.meshes[v.nodes[n].mesh];
      for (u32 q = me->primitive_first; q < me->primitive_first + me->primitive_count; q++) {
        const ek_model_primitive_t *p = &v.primitives[q];
        ek_surfel_part_t *pt = &parts[at++];
        *pt = (ek_surfel_part_t){
          .vertices = v.vertices + p->vertex_first, .vertex_count = p->vertex_count,
          .indices = v.indices + p->index_first, .index_count = p->index_count,
          .transform = world[n], .color = { 1.0f, 1.0f, 1.0f, 1.0f }, .opaque = true,
        };
        if (p->material < 0) continue;
        const ek_model_material_t *m = &v.materials[p->material];
        EK_MEM_COPY(pt->color, m->base, sizeof(pt->color));
        pt->opaque = m->alpha == EK_MODEL_ALPHA_OPAQUE;
        ek_model_texture_t ref = m->textures[EK_MODEL_TEX_BASE];
        if (ref.image < 0 || !v.images[ref.image].size) continue;
        u32 im = (u32)ref.image;
        if (!tried[im]) { // decoded once, into the file's scope
          tried[im] = true;
          ek_temp_t work = ek_scratch_begin(file_scope.arena);
          const ek_model_image_t *img = &v.images[im];
          if (ek_image_decode(file_scope.arena, work.arena, (sp_mem_slice_t){ file.data + img->at, img->size }, &images[im]) != EK_OK) {
            EK_LOG(EK_LOG_WARN, "splats", "{}: image {} doesn't decode; its colour is left out", sp_fmt_str(name), sp_fmt_uint(im));
          }
          ek_temp_end(work);
        }
        pt->texture = images[im].rgba;
        pt->texture_width = images[im].width;
        pt->texture_height = images[im].height;
        pt->texture_clamp = ref.wrap == EK_MODEL_WRAP_CLAMP;
      }
    }
    err = ek_surfelize(arena, parts, at, spacing, &surfels);
  }
  ek_temp_end(file_scope);
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "splats", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
    return 0;
  }
  if (!surfels.count || surfels.count > EK_RENDER_SPLAT_CAPACITY) {
    EK_LOG(EK_LOG_ERROR, "splats", "{}: {} splats at spacing {} (1 to {} fit)", sp_fmt_str(name), sp_fmt_uint(surfels.count),
           sp_fmt_float(spacing), sp_fmt_uint(EK_RENDER_SPLAT_CAPACITY));
    return 0;
  }
  EK_LOG(EK_LOG_INFO, "splats", "{}: {} splats from {} samples at spacing {} ({} ms)", sp_fmt_str(name),
         sp_fmt_uint(surfels.count), sp_fmt_uint(surfels.samples), sp_fmt_float(spacing),
         sp_fmt_uint((ek_platform_time_ns() - t0) / 1000000u));
  *out = surfels.surfels;
  return surfels.count;
}

u32 ek_splats_from_model(ek_t *e, const char *path, f32 spacing, ek_arena_t *arena, ek_splat_t **out) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "splats are made on lane 0, outside ek_draw_begin/end");
  *out = NULL;
  ek_temp_t scratch = ek_scratch_begin(arena);
  ek_surfel_t *s;
  u64 n = ek_splats_surfelize(e, path, spacing, scratch.arena, &s);
  ek_splat_t *o = n ? ek_arena_try_push(arena, n * sizeof(ek_splat_t), 16u, false) : NULL;
  if (n && !o) EK_LOG(EK_LOG_ERROR, "splats", "no room in the arena for {} splats", sp_fmt_uint(n));
  for (u64 i = 0; o && i < n; i++) {
    o[i] = (ek_splat_t){ { s[i].position[0], s[i].position[1], s[i].position[2] }, s[i].radius,
                         ek_mesh_oct_decode(s[i].normal), {0} };
    EK_MEM_COPY(&o[i].color, &s[i].color, sizeof(u32));
  }
  ek_temp_end(scratch);
  *out = o;
  return o ? (u32)n : 0u;
}

ek_splats_t ek_splats_load(ek_t *e, const char *path, f32 spacing) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "splats are made on lane 0, outside ek_draw_begin/end");
  if (!e->render) return (ek_splats_t){0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_surfel_t *s;
  u64 n = ek_splats_surfelize(e, path, spacing, scratch.arena, &s);
  ek_splats_t out = { n ? ek_render_splats_create(e->render, s, (u32)n).v : 0u };
  ek_temp_end(scratch);
  return out;
}

void ek_splats_destroy(ek_t *e, ek_splats_t splats) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->render) ek_render_splats_destroy(e->render, (ek_render_splats_h){ splats.v });
}

u32 ek_splats_count(ek_t *e, ek_splats_t splats) {
  return e->render ? ek_render_splats_count(e->render, (ek_render_splats_h){ splats.v }) : 0u;
}

void ek_draw_splats_pro(ek_t *e, ek_splats_t splats, ek_mat4_t transform, const ek_splat_style_t *style) {
  if (!e->render) return;
  ek_render_splat_style_t st = {0};
  if (style) {
    st = (ek_render_splat_style_t){ .scale = style->scale, .opacity = style->opacity, .thickness = style->thickness,
                                    .bands = style->bands, .soft = style->soft, .unlit = style->unlit };
  }
  ek_render_splats_draw(e->render, (ek_render_splats_h){ splats.v }, &transform, &st);
}

void ek_draw_splats(ek_t *e, ek_splats_t splats, ek_mat4_t transform) {
  ek_draw_splats_pro(e, splats, transform, NULL);
}
