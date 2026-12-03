#ifndef EK_MODEL_H
#define EK_MODEL_H

#include "base/ek_base.h"
#include "base/ek_math.h"

// Cooked models (.ekmodel): what ek/cook/ek_cook.c makes from glTF and the
// runtime loads without parsing JSON. Pure: no GPU, no files; builds with the
// base layer. Little-endian, every section 16-byte aligned, offsets from the
// start of the file:
//
//   header                          ek_model_header_t
//   vertices                        ek_mesh_vertex_t[vertex_count] (packed: octahedral normals, tangents)
//   indices                         u32[index_count], each primitive's from its first vertex (0-based)
//   primitives                      ek_model_primitive_t[primitive_count]: a mesh and a material each
//   meshes                          ek_model_mesh_t[mesh_count]: runs of primitives (glTF's meshes)
//   nodes                           ek_model_node_t[node_count], parents before children
//   materials                       ek_model_material_t[material_count]
//   images                          ek_model_image_t[image_count]
//   image bytes                     the PNG or JPEG files as they were
//
// glTF's conventions are ek's (right-handed, +Y up, metres, uv (0, 0) at the
// image's top left), so nothing is converted but colours: material colours
// here are linear, as glTF has them.

#define EK_MODEL_MAGIC 0x314D4B45u // "EKM1"
#define EK_MODEL_VERSION 2u

typedef struct {
  u32 magic, version;
  u32 vertex_count, index_count;
  u32 primitive_count, mesh_count, node_count, material_count, image_count;
  u32 pad;
  u64 vertices_at, indices_at, primitives_at, meshes_at, nodes_at, materials_at, images_at;
  u64 size; // the whole file's
  f32 bounds[6]; // of every node's meshes where they stand: min xyz, max xyz
} ek_model_header_t;

typedef struct {
  u32 vertex_first, vertex_count; // into the vertices
  u32 index_first, index_count;   // into the indices
  s32 material;                   // -1: the default
  f32 bounds[6];                  // model space: min xyz, max xyz
  u32 pad;
} ek_model_primitive_t;

typedef struct {
  u32 primitive_first, primitive_count;
} ek_model_mesh_t;

typedef struct {
  ek_mat4_t local; // relative to its parent
  s32 parent;      // -1: a root
  s32 mesh;        // -1: none
  u32 pad[2];
} ek_model_node_t;

enum {
  EK_MODEL_ALPHA_OPAQUE = 0,
  EK_MODEL_ALPHA_MASK,
  EK_MODEL_ALPHA_BLEND,
};

enum {
  EK_MODEL_WRAP_CLAMP = 0,
  EK_MODEL_WRAP_REPEAT,
  EK_MODEL_WRAP_MIRROR,
};

typedef struct {
  s32 image;  // -1: none
  u8 wrap;    // EK_MODEL_WRAP_* (both directions: glTF's s)
  u8 nearest; // magnification nearest (pixel art); else linear
  u8 pad[2];
} ek_model_texture_t;

// A material's textures, in this order (ek_model_material_t.textures).
enum {
  EK_MODEL_TEX_BASE = 0,
  EK_MODEL_TEX_METAL_ROUGH,
  EK_MODEL_TEX_NORMAL,
  EK_MODEL_TEX_OCCLUSION,
  EK_MODEL_TEX_EMISSIVE,
  EK_MODEL_TEX_TRANSMISSION,
  EK_MODEL_TEX_COUNT,
};

typedef struct {
  f32 base[4];       // linear, straight alpha
  f32 emissive[3];   // linear
  f32 emissive_strength;
  f32 metallic, roughness;
  f32 normal_scale, occlusion_strength;
  f32 alpha_cutoff;
  f32 transmission, ior, thickness;
  u8 alpha;          // EK_MODEL_ALPHA_*
  u8 double_sided, unlit;
  u8 pad;
  u32 pad2;
  ek_model_texture_t textures[EK_MODEL_TEX_COUNT];
} ek_model_material_t;

enum {
  EK_MODEL_IMAGE_COLOR = 1u << 0, // used as colour (base, emissive): sRGB
  EK_MODEL_IMAGE_DATA = 1u << 1,  // used as data (metal-rough, normal, occlusion): linear
};

typedef struct {
  u64 at, size; // the encoded file's bytes
  u32 usage;    // EK_MODEL_IMAGE_*
  u32 pad;
} ek_model_image_t;

_Static_assert(sizeof(ek_model_header_t) == 128, "the model header is 128 bytes");
_Static_assert(sizeof(ek_model_primitive_t) == 48 && sizeof(ek_model_node_t) == 80 && sizeof(ek_model_material_t) == 120 &&
               sizeof(ek_model_image_t) == 24, "model records have no hidden padding");

// A loaded file seen in place: pointers into its bytes.
typedef struct {
  const ek_model_header_t *header;
  const ek_mesh_vertex_t *vertices;
  const u32 *indices;
  const ek_model_primitive_t *primitives;
  const ek_model_mesh_t *meshes;
  const ek_model_node_t *nodes;
  const ek_model_material_t *materials;
  const ek_model_image_t *images;
} ek_model_view_t;

// Checks every count, offset and index against the file (a truncated or
// corrupt file is an error, never a read out of bounds). file.data must be
// 16-byte aligned (arena pushes are).
ek_err_t ek_model_parse(sp_mem_slice_t file, ek_model_view_t *out);
// Each node's world matrix (parents first). out: node_count.
void     ek_model_world_matrices(const ek_model_view_t *model, ek_mat4_t *out);

#endif
