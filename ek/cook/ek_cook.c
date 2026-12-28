// The asset cook: glTF 2.0 (.gltf with its buffers and images, or .glb) to
// ek's cooked model (ek/asset/ek_model.h), and fonts drawn as text to TrueType
// (ek/text/ek_grid_font.h). The builder compiles it for the machine it runs on
// and cooks a game's assets/ with it (ek_build_engine.c); by hand:
//
//   out/tools/ek_cook model in.gltf|in.glb out.ekmodel
//   out/tools/ek_cook font in.grid out.ttf halves
//
// Meshes come out packed (octahedral normals, tangents made from uvs where
// the file has none), every primitive with its material, nodes in parent
// order with their local matrices, and the images' PNG/JPEG bytes as they
// were (the runtime decodes them, with mipmaps). Triangles only; skins,
// morph targets, animations, cameras, lights, KHR_texture_transform and
// second uv sets are left out (and named once).
//
// A program of its own, built on the engine's base layer: cgltf links only
// here, never into games (ek_engine.c leaves ek/cook out).
#define EK_BASE_ONLY
#define EK_CORE_ONLY // the base layer and the OS side: the meshes and the model format come below
#include "ek_engine.c"
#include "render/ek_mesh.h"
#include "render/ek_mesh.c"
#include "asset/ek_model.h"
#include "asset/ek_model.c"
#include "text/ek_grid_font.h"
#include "text/ek_grid_font.c"

#define CGLTF_IMPLEMENTATION
#include "cgltf/cgltf.h"

typedef struct {
  ek_arena_t *arena;
  cgltf_data *gltf;
  sp_str_t dir; // the .gltf's folder: images by uri are relative to it
  bool warned_texcoord, warned_transform, warned_mode, warned_skin;
  // What the file gets.
  ek_mesh_vertex_t *vertices;
  u32 *indices;
  ek_model_primitive_t *primitives;
  ek_model_mesh_t *meshes;
  ek_model_node_t *nodes;
  ek_model_material_t *materials;
  ek_model_image_t *images;
  sp_mem_slice_t *image_bytes;
  u32 *image_same; // by glTF image: the first one with the same file (exporters repeat them)
  u32 vertex_count, index_count, primitive_count, node_count;
} cook_t;

static void cook_warn(bool *once, const c8 *what) {
  if (*once) return;
  *once = true;
  EK_LOG(EK_LOG_WARN, "cook", "left out: {}", sp_fmt_cstr(what));
}

// sRGB byte of a linear value.
static u8 cook_srgb(f32 l) {
  l = ek_clampf(l, 0.0f, 1.0f);
  f32 s = l <= 0.0031308f ? l * 12.92f : 1.055f * __builtin_powf(l, 1.0f / 2.4f) - 0.055f;
  return (u8)(s * 255.0f + 0.5f);
}

static ek_model_texture_t cook_texture(cook_t *c, const cgltf_texture_view *view, u32 usage) {
  ek_model_texture_t t = { .image = -1, .wrap = EK_MODEL_WRAP_REPEAT };
  if (!view->texture || !view->texture->image) return t;
  if (view->texcoord != 0) cook_warn(&c->warned_texcoord, "textures on a second uv set (drawn with the first)");
  if (view->has_transform) cook_warn(&c->warned_transform, "KHR_texture_transform");
  t.image = (s32)c->image_same[cgltf_image_index(c->gltf, view->texture->image)];
  c->images[t.image].usage |= usage;
  const cgltf_sampler *s = view->texture->sampler;
  if (s) {
    t.wrap = s->wrap_s == 33071 ? EK_MODEL_WRAP_CLAMP : s->wrap_s == 33648 ? EK_MODEL_WRAP_MIRROR : EK_MODEL_WRAP_REPEAT;
    t.nearest = s->mag_filter == 9728;
  }
  return t;
}

static void cook_material(cook_t *c, const cgltf_material *src, ek_model_material_t *m) {
  *m = (ek_model_material_t){ .base = { 1, 1, 1, 1 }, .metallic = 1.0f, .roughness = 1.0f, .emissive_strength = 1.0f,
                              .normal_scale = 1.0f, .occlusion_strength = 1.0f, .alpha_cutoff = 0.5f, .ior = 1.5f };
  for (u32 t = 0; t < EK_MODEL_TEX_COUNT; t++) m->textures[t] = (ek_model_texture_t){ .image = -1 };
  if (src->has_pbr_metallic_roughness) {
    const cgltf_pbr_metallic_roughness *p = &src->pbr_metallic_roughness;
    EK_MEM_COPY(m->base, p->base_color_factor, sizeof(m->base));
    m->metallic = p->metallic_factor;
    m->roughness = p->roughness_factor;
    m->textures[EK_MODEL_TEX_BASE] = cook_texture(c, &p->base_color_texture, EK_MODEL_IMAGE_COLOR);
    m->textures[EK_MODEL_TEX_METAL_ROUGH] = cook_texture(c, &p->metallic_roughness_texture, EK_MODEL_IMAGE_DATA);
  }
  EK_MEM_COPY(m->emissive, src->emissive_factor, sizeof(m->emissive));
  if (src->has_emissive_strength) m->emissive_strength = src->emissive_strength.emissive_strength;
  m->textures[EK_MODEL_TEX_NORMAL] = cook_texture(c, &src->normal_texture, EK_MODEL_IMAGE_DATA);
  if (src->normal_texture.texture) m->normal_scale = src->normal_texture.scale;
  m->textures[EK_MODEL_TEX_OCCLUSION] = cook_texture(c, &src->occlusion_texture, EK_MODEL_IMAGE_DATA);
  if (src->occlusion_texture.texture) m->occlusion_strength = src->occlusion_texture.scale;
  m->textures[EK_MODEL_TEX_EMISSIVE] = cook_texture(c, &src->emissive_texture, EK_MODEL_IMAGE_COLOR);
  if (src->has_transmission) {
    m->transmission = src->transmission.transmission_factor;
    m->textures[EK_MODEL_TEX_TRANSMISSION] = cook_texture(c, &src->transmission.transmission_texture, EK_MODEL_IMAGE_DATA);
  }
  if (src->has_ior) m->ior = src->ior.ior;
  if (src->has_volume) m->thickness = src->volume.thickness_factor;
  m->alpha = src->alpha_mode == cgltf_alpha_mode_mask ? EK_MODEL_ALPHA_MASK
             : src->alpha_mode == cgltf_alpha_mode_blend ? EK_MODEL_ALPHA_BLEND
                                                         : EK_MODEL_ALPHA_OPAQUE;
  m->alpha_cutoff = src->alpha_cutoff;
  m->double_sided = src->double_sided ? 1u : 0u;
  m->unlit = src->unlit ? 1u : 0u;
}

// An attribute as floats (normalized integers made 0..1), comps a vertex; NULL when absent.
static f32 *cook_floats(cook_t *c, const cgltf_primitive *p, cgltf_attribute_type type, u32 comps, u32 count) {
  for (cgltf_size i = 0; i < p->attributes_count; i++) {
    const cgltf_attribute *a = &p->attributes[i];
    if (a->type != type || a->index != 0 || a->data->count != count) continue;
    u32 have = (u32)cgltf_num_components(a->data->type);
    if (have < comps - (type == cgltf_attribute_type_color ? 1u : 0u)) return NULL;
    f32 *all = EK_PUSH_ARRAY(c->arena, f32, (u64)count * have);
    cgltf_accessor_unpack_floats(a->data, all, (cgltf_size)count * have);
    if (have == comps) return all;
    f32 *out = EK_PUSH_ARRAY(c->arena, f32, (u64)count * comps);
    for (u32 v = 0; v < count; v++) {
      for (u32 k = 0; k < comps; k++) out[v * comps + k] = k < have ? all[v * have + k] : 1.0f; // RGB colours: alpha 1
    }
    return out;
  }
  return NULL;
}

static bool cook_primitive(cook_t *c, const cgltf_primitive *p, ek_model_primitive_t *out) {
  const cgltf_accessor *pos = NULL;
  for (cgltf_size i = 0; i < p->attributes_count; i++) {
    if (p->attributes[i].type == cgltf_attribute_type_position) pos = p->attributes[i].data;
  }
  if (!pos || !pos->count) return false;
  u32 n = (u32)pos->count;
  f32 *positions = cook_floats(c, p, cgltf_attribute_type_position, 3, n);
  f32 *normals = cook_floats(c, p, cgltf_attribute_type_normal, 3, n);
  f32 *tangents = cook_floats(c, p, cgltf_attribute_type_tangent, 4, n);
  f32 *uvs = cook_floats(c, p, cgltf_attribute_type_texcoord, 2, n);
  f32 *colors = cook_floats(c, p, cgltf_attribute_type_color, 4, n);
  ek_color_t *srgb = NULL;
  if (colors) {
    srgb = EK_PUSH_ARRAY(c->arena, ek_color_t, n);
    for (u32 v = 0; v < n; v++) {
      const f32 *k = colors + (u64)v * 4u;
      srgb[v] = (ek_color_t){ cook_srgb(k[0]), cook_srgb(k[1]), cook_srgb(k[2]), (u8)(ek_clampf(k[3], 0.0f, 1.0f) * 255.0f + 0.5f) };
    }
  }
  u32 index_count = p->indices ? (u32)p->indices->count : n;
  u32 *indices = EK_PUSH_ARRAY(c->arena, u32, index_count);
  for (u32 i = 0; i < index_count; i++) indices[i] = p->indices ? (u32)cgltf_accessor_read_index(p->indices, i) : i;
  ek_mesh_data_t data = {
    .positions = (const ek_vec3_t *)positions, .normals = (const ek_vec3_t *)normals, .uvs = (const ek_vec2_t *)uvs,
    .colors = srgb, .tangents = (const ek_vec4_t *)tangents, .vertex_count = n, .indices = indices, .index_count = index_count,
  };
  if (!ek_mesh_data_check(&data)) return false;
  ek_mesh_pack(&data, c->vertices + c->vertex_count);
  EK_MEM_COPY(c->indices + c->index_count, indices, (u64)index_count * sizeof(u32));
  ek_aabb_t b = ek_mesh_data_bounds(&data);
  *out = (ek_model_primitive_t){
    .vertex_first = c->vertex_count, .vertex_count = n, .index_first = c->index_count, .index_count = index_count,
    .material = p->material ? (s32)cgltf_material_index(c->gltf, p->material) : -1,
    .bounds = { b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z },
  };
  c->vertex_count += n;
  c->index_count += index_count;
  return true;
}

// Nodes depth first from the roots: parents before children.
static void cook_node(cook_t *c, const cgltf_node *node, s32 parent) {
  if (node->skin) cook_warn(&c->warned_skin, "skins (drawn in their bind pose)");
  s32 me = (s32)c->node_count++;
  ek_model_node_t *out = &c->nodes[me];
  out->parent = parent;
  out->mesh = node->mesh ? (s32)cgltf_mesh_index(c->gltf, node->mesh) : -1;
  cgltf_node_transform_local(node, &out->local.m[0][0]);
  for (cgltf_size i = 0; i < node->children_count; i++) cook_node(c, node->children[i], me);
}

static ek_err_t cook_image(cook_t *c, const cgltf_image *img, sp_mem_slice_t *out) {
  if (img->buffer_view) {
    const u8 *data = cgltf_buffer_view_data(img->buffer_view);
    if (!data) return EK_ERR_INVALID_DATA;
    *out = (sp_mem_slice_t){ (u8 *)data, img->buffer_view->size };
    return EK_OK;
  }
  if (!img->uri) return EK_ERR_INVALID_DATA;
  sp_str_t uri = sp_cstr_as_str(img->uri);
  if (uri.len > 5 && EK_MEM_EQ(uri.data, "data:", 5)) {
    const c8 *comma = img->uri;
    while (*comma && *comma != ',') comma++;
    if (!*comma) return EK_ERR_INVALID_DATA;
    sp_str_t b64 = sp_cstr_as_str(comma + 1);
    u64 size = b64.len / 4u * 3u;
    while (b64.len && b64.data[b64.len - 1] == '=') {
      b64.len--;
      size--;
    }
    void *bytes = NULL;
    cgltf_options options = {0};
    if (cgltf_load_buffer_base64(&options, size, comma + 1, &bytes) != cgltf_result_success) return EK_ERR_INVALID_DATA;
    u8 *copy = EK_PUSH_ARRAY(c->arena, u8, size);
    EK_MEM_COPY(copy, bytes, size);
    free(bytes);
    *out = (sp_mem_slice_t){ copy, size };
    return EK_OK;
  }
  c8 *decoded = EK_PUSH_ARRAY(c->arena, c8, uri.len + 1u);
  EK_MEM_COPY(decoded, uri.data, uri.len);
  cgltf_decode_uri(decoded);
  sp_str_t path = ek_path_join(c->arena, c->dir, sp_cstr_as_str(decoded));
  return ek_platform_file_read(NULL, c->arena, path, out);
}

static u64 cook_align(u64 at) {
  return (at + 15u) & ~(u64)15u;
}

static int cook_model(ek_arena_t *arena, sp_str_t in, sp_str_t out_path) {
  cgltf_options options = {0};
  cgltf_data *gltf = NULL;
  c8 *in_c = EK_PUSH_ARRAY(arena, c8, in.len + 1u);
  EK_MEM_COPY(in_c, in.data, in.len);
  cgltf_result res = cgltf_parse_file(&options, in_c, &gltf);
  if (res == cgltf_result_success) res = cgltf_load_buffers(&options, gltf, in_c);
  if (res == cgltf_result_success) res = cgltf_validate(gltf);
  if (res != cgltf_result_success) {
    EK_LOG(EK_LOG_ERROR, "cook", "{}: not a glTF this tool reads (cgltf error {})", sp_fmt_str(in), sp_fmt_int((s64)res));
    if (gltf) cgltf_free(gltf);
    return 1;
  }
  cook_t c = { .arena = arena, .gltf = gltf, .dir = ek_path_parent(in) };
  // Sizes first: every count the file will have.
  u64 vertices = 0, indices = 0, primitives = 0;
  for (cgltf_size m = 0; m < gltf->meshes_count; m++) {
    for (cgltf_size p = 0; p < gltf->meshes[m].primitives_count; p++) {
      const cgltf_primitive *pr = &gltf->meshes[m].primitives[p];
      for (cgltf_size a = 0; a < pr->attributes_count; a++) {
        if (pr->attributes[a].type == cgltf_attribute_type_position) vertices += pr->attributes[a].data->count;
      }
      indices += pr->indices ? pr->indices->count : 0u;
      if (!pr->indices) {
        for (cgltf_size a = 0; a < pr->attributes_count; a++) {
          if (pr->attributes[a].type == cgltf_attribute_type_position) indices += pr->attributes[a].data->count;
        }
      }
      primitives++;
    }
  }
  c.vertices = EK_PUSH_ARRAY(arena, ek_mesh_vertex_t, vertices + 1u);
  c.indices = EK_PUSH_ARRAY(arena, u32, indices + 1u);
  c.primitives = EK_PUSH_ARRAY(arena, ek_model_primitive_t, primitives + 1u);
  c.meshes = EK_PUSH_ARRAY(arena, ek_model_mesh_t, gltf->meshes_count + 1u);
  c.nodes = EK_PUSH_ARRAY(arena, ek_model_node_t, gltf->nodes_count + 1u);
  c.materials = EK_PUSH_ARRAY(arena, ek_model_material_t, gltf->materials_count + 1u);
  c.images = EK_PUSH_ARRAY(arena, ek_model_image_t, gltf->images_count + 1u);
  c.image_bytes = EK_PUSH_ARRAY(arena, sp_mem_slice_t, gltf->images_count + 1u);
  c.image_same = EK_PUSH_ARRAY(arena, u32, gltf->images_count + 1u);
  for (cgltf_size i = 0; i < gltf->images_count; i++) {
    c.image_same[i] = (u32)i;
    const cgltf_image *a = &gltf->images[i];
    for (cgltf_size j = 0; j < i; j++) {
      const cgltf_image *b = &gltf->images[j];
      bool same = (a->uri && b->uri && sp_cstr_equal(a->uri, b->uri)) || (a->buffer_view && a->buffer_view == b->buffer_view);
      if (same) {
        c.image_same[i] = (u32)j;
        break;
      }
    }
  }

  for (cgltf_size i = 0; i < gltf->materials_count; i++) cook_material(&c, &gltf->materials[i], &c.materials[i]);
  for (cgltf_size m = 0; m < gltf->meshes_count; m++) {
    c.meshes[m].primitive_first = c.primitive_count;
    for (cgltf_size p = 0; p < gltf->meshes[m].primitives_count; p++) {
      const cgltf_primitive *pr = &gltf->meshes[m].primitives[p];
      if (pr->type != cgltf_primitive_type_triangles) {
        cook_warn(&c.warned_mode, "primitives that aren't triangle lists");
        continue;
      }
      if (cook_primitive(&c, pr, &c.primitives[c.primitive_count])) c.primitive_count++;
    }
    c.meshes[m].primitive_count = c.primitive_count - c.meshes[m].primitive_first;
  }
  const cgltf_scene *scene = gltf->scene ? gltf->scene : gltf->scenes_count ? &gltf->scenes[0] : NULL;
  if (scene) {
    for (cgltf_size i = 0; i < scene->nodes_count; i++) cook_node(&c, scene->nodes[i], -1);
  } else {
    for (cgltf_size i = 0; i < gltf->nodes_count; i++) {
      if (!gltf->nodes[i].parent) cook_node(&c, &gltf->nodes[i], -1);
    }
  }
  for (cgltf_size i = 0; i < gltf->images_count; i++) {
    if (!c.images[i].usage) continue; // unused: left out
    ek_err_t err = cook_image(&c, &gltf->images[i], &c.image_bytes[i]);
    if (err != EK_OK) {
      EK_LOG(EK_LOG_ERROR, "cook", "image {} ({}): {}", sp_fmt_uint(i), sp_fmt_cstr(gltf->images[i].uri ? gltf->images[i].uri : "embedded"),
             sp_fmt_cstr(ek_err_name(err)));
      cgltf_free(gltf);
      return 1;
    }
  }

  // Bounds of everything where the nodes put it.
  ek_model_header_t h = {
    .magic = EK_MODEL_MAGIC, .version = EK_MODEL_VERSION, .vertex_count = c.vertex_count, .index_count = c.index_count,
    .primitive_count = c.primitive_count, .mesh_count = (u32)gltf->meshes_count, .node_count = c.node_count,
    .material_count = (u32)gltf->materials_count, .image_count = (u32)gltf->images_count,
  };
  {
    ek_model_view_t view = { .header = &h, .nodes = c.nodes };
    ek_mat4_t *world = EK_PUSH_ARRAY(arena, ek_mat4_t, c.node_count + 1u);
    ek_model_world_matrices(&view, world);
    ek_aabb_t all = { { 1e30f, 1e30f, 1e30f }, { -1e30f, -1e30f, -1e30f } };
    for (u32 i = 0; i < c.node_count; i++) {
      if (c.nodes[i].mesh < 0) continue;
      const ek_model_mesh_t *me = &c.meshes[c.nodes[i].mesh];
      for (u32 p = me->primitive_first; p < me->primitive_first + me->primitive_count; p++) {
        const f32 *b = c.primitives[p].bounds;
        ek_aabb_t box = ek_aabb_transform((ek_aabb_t){ { b[0], b[1], b[2] }, { b[3], b[4], b[5] } }, world[i]);
        all = ek_aabb_union(all, box);
      }
    }
    if (all.min.x > all.max.x) all = (ek_aabb_t){0};
    f32 bounds[6] = { all.min.x, all.min.y, all.min.z, all.max.x, all.max.y, all.max.z };
    EK_MEM_COPY(h.bounds, bounds, sizeof(bounds));
  }
  // Layout.
  u64 at = sizeof(h);
  h.vertices_at = at = cook_align(at);
  at += (u64)c.vertex_count * sizeof(ek_mesh_vertex_t);
  h.indices_at = at = cook_align(at);
  at += (u64)c.index_count * sizeof(u32);
  h.primitives_at = at = cook_align(at);
  at += (u64)c.primitive_count * sizeof(ek_model_primitive_t);
  h.meshes_at = at = cook_align(at);
  at += (u64)h.mesh_count * sizeof(ek_model_mesh_t);
  h.nodes_at = at = cook_align(at);
  at += (u64)c.node_count * sizeof(ek_model_node_t);
  h.materials_at = at = cook_align(at);
  at += (u64)h.material_count * sizeof(ek_model_material_t);
  h.images_at = at = cook_align(at);
  at += (u64)h.image_count * sizeof(ek_model_image_t);
  for (u32 i = 0; i < h.image_count; i++) {
    at = cook_align(at);
    c.images[i].at = at;
    c.images[i].size = c.image_bytes[i].len;
    at += c.image_bytes[i].len;
  }
  h.size = cook_align(at);
  u8 *file = ek_arena_push(arena, h.size, 16);
  EK_MEM_COPY(file, &h, sizeof(h));
  EK_MEM_COPY(file + h.vertices_at, c.vertices, (u64)c.vertex_count * sizeof(ek_mesh_vertex_t));
  EK_MEM_COPY(file + h.indices_at, c.indices, (u64)c.index_count * sizeof(u32));
  EK_MEM_COPY(file + h.primitives_at, c.primitives, (u64)c.primitive_count * sizeof(ek_model_primitive_t));
  EK_MEM_COPY(file + h.meshes_at, c.meshes, (u64)h.mesh_count * sizeof(ek_model_mesh_t));
  EK_MEM_COPY(file + h.nodes_at, c.nodes, (u64)c.node_count * sizeof(ek_model_node_t));
  EK_MEM_COPY(file + h.materials_at, c.materials, (u64)h.material_count * sizeof(ek_model_material_t));
  EK_MEM_COPY(file + h.images_at, c.images, (u64)h.image_count * sizeof(ek_model_image_t));
  for (u32 i = 0; i < h.image_count; i++) {
    if (c.image_bytes[i].len) EK_MEM_COPY(file + c.images[i].at, c.image_bytes[i].data, c.image_bytes[i].len);
  }
  cgltf_free(gltf);
  sp_mem_slice_t bytes = { file, h.size };
  ek_model_view_t check;
  if (ek_model_parse(bytes, &check) != EK_OK) return 1; // our own output must read back
  ek_err_t err = ek_platform_file_write_atomic(NULL, arena, out_path, bytes);
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "cook", "{}: {}", sp_fmt_str(out_path), sp_fmt_cstr(ek_err_name(err)));
    return 1;
  }
  EK_LOG(EK_LOG_INFO, "cook", "{}: {} vertices, {} triangles, {} primitives, {} nodes, {} materials, {} images, {} KB",
         sp_fmt_str(out_path), sp_fmt_uint(c.vertex_count), sp_fmt_uint(c.index_count / 3u), sp_fmt_uint(c.primitive_count),
         sp_fmt_uint(c.node_count), sp_fmt_uint(h.material_count), sp_fmt_uint(h.image_count), sp_fmt_uint(h.size / 1024u));
  return 0;
}

static int cook_font(ek_arena_t *arena, sp_str_t in, sp_str_t out_path, u32 halves) {
  sp_mem_slice_t text = {0};
  ek_err_t err = ek_platform_file_read(NULL, arena, in, &text);
  if (err == EK_OK) {
    sp_mem_slice_t ttf = ek_grid_font_cook(arena, (sp_str_t){ .data = (const c8 *)text.data, .len = (u32)text.len }, halves);
    if (!ttf.len) return 1;
    err = ek_platform_file_write_atomic(NULL, arena, out_path, ttf);
  }
  if (err != EK_OK) EK_LOG(EK_LOG_ERROR, "cook", "{} to {}: {}", sp_fmt_str(in), sp_fmt_str(out_path), sp_fmt_cstr(ek_err_name(err)));
  return err != EK_OK;
}

int main(int argc, char **argv) {
  bool model = argc == 4 && sp_cstr_equal(argv[1], "model");
  bool font = argc == 5 && sp_cstr_equal(argv[1], "font") && argv[4][0] >= '1' && argv[4][0] <= '9' && !argv[4][1];
  if (!model && !font) {
    EK_LOG(EK_LOG_ERROR, "cook", "usage: ek_cook model in.gltf|in.glb out.ekmodel, or ek_cook font in.grid out.ttf halves (1 .. 9)");
    return 2;
  }
  ek_arena_t *arena = ek_arena_create(EK_GB(16));
  // One lane: the mesh code's scratch arenas.
  ek_lane_group_t *lanes = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(lanes, 0));
  sp_str_t in = sp_cstr_as_str(argv[2]), out = sp_cstr_as_str(argv[3]);
  int status = model ? cook_model(arena, in, out) : cook_font(arena, in, out, (u32)(argv[4][0] - '0'));
  ek_lane_enter(NULL);
  ek_lane_group_destroy(lanes);
  ek_arena_destroy(arena);
  return status;
}
