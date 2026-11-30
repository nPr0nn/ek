// Cooked models: see ek_model.h.

// The section [at, at + count * size) inside the file, 16-byte aligned.
static bool ek_model_section(sp_mem_slice_t file, u64 at, u64 count, u64 size) {
  u64 bytes;
  if (!ek_mul_ok(count, size, &bytes) || at % 16u || at > file.len) return false;
  return bytes <= file.len - at;
}

static bool ek_model_bad(const c8 *why) {
  EK_LOG(EK_LOG_ERROR, "model", "not a usable .ekmodel: {}", sp_fmt_cstr(why));
  return false;
}

static bool ek_model_check(sp_mem_slice_t file, ek_model_view_t *m) {
  if (file.len < sizeof(ek_model_header_t) || ((uintptr_t)file.data & 15u)) return ek_model_bad("too short or unaligned");
  const ek_model_header_t *h = (const ek_model_header_t *)file.data;
  if (h->magic != EK_MODEL_MAGIC) return ek_model_bad("wrong magic");
  if (h->version != EK_MODEL_VERSION) return ek_model_bad("another version: cook it again");
  if (h->size != file.len) return ek_model_bad("its size doesn't match the file's");
  if (!ek_model_section(file, h->vertices_at, h->vertex_count, sizeof(ek_mesh_vertex_t)) ||
      !ek_model_section(file, h->indices_at, h->index_count, sizeof(u32)) ||
      !ek_model_section(file, h->primitives_at, h->primitive_count, sizeof(ek_model_primitive_t)) ||
      !ek_model_section(file, h->meshes_at, h->mesh_count, sizeof(ek_model_mesh_t)) ||
      !ek_model_section(file, h->nodes_at, h->node_count, sizeof(ek_model_node_t)) ||
      !ek_model_section(file, h->materials_at, h->material_count, sizeof(ek_model_material_t)) ||
      !ek_model_section(file, h->images_at, h->image_count, sizeof(ek_model_image_t))) {
    return ek_model_bad("a section runs past the end");
  }
  const u8 *b = file.data;
  *m = (ek_model_view_t){
    .header = h,
    .vertices = (const ek_mesh_vertex_t *)(b + h->vertices_at),
    .indices = (const u32 *)(b + h->indices_at),
    .primitives = (const ek_model_primitive_t *)(b + h->primitives_at),
    .meshes = (const ek_model_mesh_t *)(b + h->meshes_at),
    .nodes = (const ek_model_node_t *)(b + h->nodes_at),
    .materials = (const ek_model_material_t *)(b + h->materials_at),
    .images = (const ek_model_image_t *)(b + h->images_at),
  };
  for (u32 i = 0; i < h->primitive_count; i++) {
    const ek_model_primitive_t *p = &m->primitives[i];
    if (p->vertex_first > h->vertex_count || p->vertex_count > h->vertex_count - p->vertex_first ||
        p->index_first > h->index_count || p->index_count > h->index_count - p->index_first || p->index_count % 3u ||
        !p->index_count || p->material < -1 || p->material >= (s32)h->material_count) {
      return ek_model_bad("a primitive's ranges");
    }
    for (u32 k = 0; k < p->index_count; k++) {
      if (m->indices[p->index_first + k] >= p->vertex_count) return ek_model_bad("an index past its primitive's vertices");
    }
  }
  for (u32 i = 0; i < h->mesh_count; i++) {
    const ek_model_mesh_t *me = &m->meshes[i];
    if (me->primitive_first > h->primitive_count || me->primitive_count > h->primitive_count - me->primitive_first) {
      return ek_model_bad("a mesh's primitives");
    }
  }
  for (u32 i = 0; i < h->node_count; i++) {
    const ek_model_node_t *n = &m->nodes[i];
    if (n->parent < -1 || n->parent >= (s32)i || n->mesh < -1 || n->mesh >= (s32)h->mesh_count) {
      return ek_model_bad("a node's parent or mesh");
    }
  }
  for (u32 i = 0; i < h->material_count; i++) {
    for (u32 t = 0; t < EK_MODEL_TEX_COUNT; t++) {
      s32 img = m->materials[i].textures[t].image;
      if (img < -1 || img >= (s32)h->image_count) return ek_model_bad("a material's image");
    }
  }
  for (u32 i = 0; i < h->image_count; i++) {
    const ek_model_image_t *im = &m->images[i];
    if (im->at > file.len || im->size > file.len - im->at) return ek_model_bad("an image's bytes");
  }
  return true;
}

ek_err_t ek_model_parse(sp_mem_slice_t file, ek_model_view_t *out) {
  EK_MEM_ZERO(out, sizeof(*out));
  ek_model_view_t m;
  if (!ek_model_check(file, &m)) return EK_ERR_INVALID_DATA;
  *out = m;
  return EK_OK;
}

void ek_model_world_matrices(const ek_model_view_t *model, ek_mat4_t *out) {
  for (u32 i = 0; i < model->header->node_count; i++) {
    const ek_model_node_t *n = &model->nodes[i];
    out[i] = n->parent < 0 ? n->local : ek_mat4_mul(out[n->parent], n->local);
  }
}
