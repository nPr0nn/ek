// The 3D renderer: see the 3D section of ek_render.h. A unity fragment after ek_render.c,
// whose frame calls the ek_render3d_* functions here.
//
// Recording, on any lane inside a scene: a mesh draw (or a debug line)
// becomes a 112-byte packet in its lane's chunks: the GPU instance (model
// rows, material, tint), its world bounding sphere, whether the camera sees
// it, its distance key, and where it falls in program order (ek_lane_order
// and a count within it).
//
// The frame, lane 0, once the targets are known (ek_render3d_prepare):
//   - every scene's shadow atlas: the sun's cascades, then a tile for each
//     shadowed spot light and six for each point light, each a view;
//   - the material table and each scene's lights into frame memory;
//   - the lanes' packets merged into program order, so what follows is the
//     same on any lane count;
//   - keys: scene | blended | material | mesh | distance (blended: far
//     first) for what the camera sees; scene | view | mesh for shadow casters
//     each shadow view holds; a stable radix sort;
//   - runs of one mesh and material (or one mesh, for shadows) become
//     instanced draws, their instances copied into frame memory.
// Then, per target before its 2D pass (ek_render3d_record): each scene's
// shadow pass and its HDR pass. The 2D pass draws the image: a sprite
// (EK_RENDER_KIND_SCENE) ek_render_scene_begin recorded, so the scene sorts
// with the 2D draws around it.

#define EK_R3D_CHUNK 512u              // packets per chunk
#define EK_R3D_LANE_ARENA EK_MB(128)
#define EK_R3D_FRAME_ARENA EK_MB(512)
#define EK_R3D_FREE_RANGES 4096u       // the mesh buffer's free list
#define EK_R3D_ALIGN 32u               // mesh buffer allocations: a vertex's size
#define EK_R3D_PAYLOAD_BITS 22u        // sort keys: the packet's place in program order (4M a frame)
#define EK_R3D_MAX_PACKETS (1u << EK_R3D_PAYLOAD_BITS)

// Must match Instance in shaders/mesh.slang.
typedef struct {
  f32 r0[4], r1[4], r2[4]; // the model matrix's rows
  f32 uv[4];               // uv * zw + xy: a part of the texture (sprite sheets, billboards)
  u32 material;            // index into the frame's material table (0: the default)
  u32 tint;                // ek_color_t bytes
  u32 flags;               // EK_RENDER_MESH_* | the texture in place of the material's, its index + 1 << EK_R3D_TEXTURE_SHIFT
  u32 mesh;                // recording: the mesh's handle index; in frame memory: its first vertex
} ek_render_instance_t;

_Static_assert(sizeof(ek_render_instance_t) == 80, "instances are 80 bytes");
#define EK_R3D_TEXTURE_SHIFT 16u
_Static_assert(EK_GPU_MAX_TEXTURES < (1u << (32u - EK_R3D_TEXTURE_SHIFT)), "texture indices fit the flags' high half");
#define EK_R3D_RUN_MAX ((u32)(EK_GPU_STORAGE_RANGE / sizeof(ek_render_instance_t))) // instances per draw

enum {
  EK_R3D_KIND_MESH = 0,
  EK_R3D_KIND_LINE,     // instance r0: a, width; r1: b, colour bits
  EK_R3D_KIND_LINE_TOP,
  EK_R3D_KIND_MASK = 0x7Fu,
  EK_R3D_VISIBLE = 0x80u, // the camera's frustum holds it
};

typedef struct {
  ek_render_instance_t inst;
  f32 sphere[4]; // world centre and radius
  u64 order;     // ek_lane_order when drawn
  u32 seq;       // the draw's number within that order on its lane
  u8 scene;
  u8 kind;       // EK_R3D_KIND_* | EK_R3D_VISIBLE
  u16 depth;     // distance from the camera, log-scaled
} ek_render_packet_t;

_Static_assert(sizeof(ek_render_packet_t) == 112, "packets are 112 bytes");

typedef struct ek_render_packets ek_render_packets_t;
struct ek_render_packets {
  ek_render_packets_t *next;
  u32 count;
  ek_render_packet_t items[EK_R3D_CHUNK];
};

// One lane's recording, on its own cache lines.
typedef struct {
  _Alignas(64) ek_arena_t *arena; // this frame's chunks
  ek_render_packets_t *first, *last;
  u64 count;
  u64 order; // the order its last draw had, and the count within it
  u32 seq;
  bool warned_scene;
} ek_render3d_lane_t;

typedef struct {
  u32 handle;       // the live handle at this index (0: free)
  u32 vertex_first; // in vertices from the start of the mesh buffer
  u32 vertex_count;
  u64 index_at;     // byte offset of its indices in the mesh buffer
  u32 index_count;
  u64 vertex_bytes, index_bytes; // the allocations' sizes
  ek_aabb_t bounds;
  f32 center[3], radius;
} ek_render_mesh_t;

// Must match the material records mesh.slang reads (6 float4s).
typedef struct {
  f32 base[4];     // linear, straight alpha
  f32 emissive[4]; // linear, times strength; w: alpha cutoff
  f32 params[4];   // metallic, roughness, flags (u32 bits), normal scale
  f32 params2[4];  // occlusion strength, transmission, ior, thickness
  u32 tex[4];      // bindless: base, metal_rough, normal, occlusion (tex | smp << 16)
  u32 tex2[4];     // bindless: emissive, transmission, 0, 0
} ek_render_material_record_t;

// A material's own textures (indices into slot->textures[]).
enum {
  EK_R3D_TEX_BASE = 0,
  EK_R3D_TEX_METAL_ROUGH,
  EK_R3D_TEX_NORMAL,
  EK_R3D_TEX_OCCLUSION,
  EK_R3D_TEX_EMISSIVE,
  EK_R3D_TEX_TRANSMISSION,
  EK_R3D_MATERIAL_TEXTURES,
};

// Texture slots (groups 1 and 2) in 8-slot mode (WebGPU and EK_BINDLESS=0).
enum {
  EK_R3D_SLOT_BASE = 0,
  EK_R3D_SLOT_METAL_ROUGH = 1,
  EK_R3D_SLOT_NORMAL = 2,
  EK_R3D_SLOT_OCCLUSION = 3,
  EK_R3D_SLOT_EMISSIVE = 4,
  EK_R3D_SLOT_ENVIRONMENT = 5,  // the scene's radiance map (white without one)
  EK_R3D_SLOT_TRANSMISSION = 6, // transmission map (white without one)
  EK_R3D_SLOT_BACKDROP = 7,     // opaque scene copy for see-through glass (and source for copy_fs)
};

enum {
  EK_R3D_MATERIAL_MASK = 2u,
  EK_R3D_MATERIAL_BLEND = 4u,
  EK_R3D_MATERIAL_UNLIT = 8u,
  EK_R3D_MATERIAL_DOUBLE_SIDED = 16u,
  EK_R3D_MATERIAL_NORMAL_MAP = 32u,
  EK_R3D_MATERIAL_TRANSMISSIVE = 64u,
};

typedef struct {
  u32 handle;
  ek_gpu_texture_h textures[EK_R3D_MATERIAL_TEXTURES]; // 0: none (white; the normal map: flat)
  u32 flags;
  ek_render_material_record_t record;
} ek_render_material_slot_t;

// Must match the light records mesh.slang reads (4 float4s).
typedef struct {
  f32 l0[4]; // position, range
  f32 l1[4]; // direction (unit, where the light goes), kind (u32 bits)
  f32 l2[4]; // linear colour times intensity
  f32 l3[4]; // spot: cos(outer), 1 / (cos(inner) - cos(outer)); z: its first shadow view + 1 (u32 bits; 0: none)
} ek_render_light_record_t;

// Must match Scene in shaders/ek_scene_shared.bento (and mesh.slang).
typedef struct {
  ek_mat4_t view_proj;
  f32 camera[4];   // position, exposure
  f32 forward[4];  // the camera's forward; w: where the last cascade starts fading (view depth)
  f32 sky[4];      // ambient from above
  f32 ground[4];   // ambient from below
  f32 viewport[4]; // width, height, 1 / width, 1 / height
  f32 splits[4];   // each cascade's far end (view depth)
  f32 atlas[4];    // 1 / the shadow atlas's width, 1 / height; z: the last cascade's far end
  u32 info[4];     // lights, their first float4, materials' first float4, flags
  u32 info2[4];    // lines' first float4, shadow views' first float4, cascades, 0
  f32 fog[4];      // density at the base, its falloff per unit up, the base's height, the sun glow's anisotropy
  f32 fog_color[4];// the air's light (linear); w: 1 to use it, 0 for the environment's
  f32 fog_sun[4];  // towards the sun; w: the most the fog hides
  f32 fog_light[4];// the sunlight it scatters (linear); w: 0
} ek_render_scene_uniform_t;

// A shadow view's record (EK_R3D_VIEW_FLOAT4S float4s), for mesh.slang.
#define EK_R3D_VIEW_FLOAT4S 6u

#define EK_R3D_SCENE_SHADOWS 1u

// A draw call's worth of instances.
typedef struct {
  u32 view;     // shadows: the view it draws into
  u32 mesh;     // handle index
  u32 material; // table index (0: default)
  u32 texture;  // a texture index + 1 in place of the material's; 0: the material's
  u32 pipeline; // [blend][cull], or 0 for shadows
  u32 count;
  u64 first, slot; // its first sorted key; its first instance in the frame block
  ek_gpu_transient_t instances;
} ek_render_run_t;

typedef struct {
  u32 first, end; // runs [first, end)
} ek_render3d_runs_t;

// One lane's share of the wide prepare, on its own cache lines.
typedef struct {
  _Alignas(64) u64 n, n_shadow, meshes; // keys made (camera, shadows), meshes counted
  u64 or_main, and_main, or_shadow, and_shadow;
  u64 starts, starts_shadow;            // run starts found
  u8 trans_scenes;                      // bitmask: scenes with at least one visible transmissive mesh
} ek_render3d_share_t;

// The frame's sorting work (ek_render3d_sort_work).
typedef struct {
  const ek_render_packet_t **by_place; // the frame's packets in program order
  u64 total, cap;                      // packets; shadow views a packet may touch (the most a scene has)
  u64 *keys, *tmp;                     // the camera's keys (tmp: lanes' keys before, run starts after the sort)
  u64 *shadow_keys, *shadow_tmp;       // the same for shadows (total * cap)
  u64 n, n_shadow;
  u32 material_bits, mesh_bits, view_bits; // key fields as wide as this frame needs (the scene goes above)
  ek_render3d_runs_t main_runs, shadow_runs;
  ek_render3d_share_t share[EK_LANE_MAX];
  bool wide; // lane 0 asked every lane to run it (ek_render3d_prepare_wide)
} ek_render3d_work_t;

#define EK_R3D_MAX_CASCADES 4u
#define EK_R3D_MAX_TILES 24u // spot lights take one, point lights six
#define EK_R3D_MAX_VIEWS (EK_R3D_MAX_CASCADES + EK_R3D_MAX_TILES)

// What every lit pixel reads goes in the scene's uniform, after its header
// (Scene.data in mesh.slang): the environment's record, the shadow views, the
// lights. From frame memory (a storage buffer) those reads cost Intel's GPU
// about a third of sample 18's frame at 1440p; the constant cache serves them
// to every pixel at once. Float4 indices:
#define EK_R3D_UNIFORM_LIGHTS 64u // first 64 lights sit in the scene uniform's constant cache; rest in frame memory
#define EK_R3D_DATA_ENV    0u
#define EK_R3D_DATA_VIEWS  16u                                                     // EK_R3D_ENV_FLOAT4S
#define EK_R3D_DATA_LIGHTS (EK_R3D_DATA_VIEWS + EK_R3D_MAX_VIEWS * EK_R3D_VIEW_FLOAT4S)
#define EK_R3D_DATA_COUNT  (EK_R3D_DATA_LIGHTS + EK_R3D_UNIFORM_LIGHTS * 4u)
#define EK_R3D_SCENE_BYTES (sizeof(ek_render_scene_uniform_t) + EK_R3D_DATA_COUNT * 16u) // header and table
_Static_assert(EK_R3D_SCENE_BYTES <= EK_GPU_UNIFORM_RANGE, "the scene uniform and its table fit the binding");
_Static_assert(sizeof(ek_render_scene_uniform_t) % 16u == 0, "the table starts on a float4");

// One depth render into a tile of the scene's shadow atlas.
typedef struct {
  ek_mat4_t vp;           // world to the tile's clip space
  ek_frustum_t frustum;   // casters must touch it
  f32 reach[4];           // local lights: their position and range (casters outside can't shadow)
  f32 texel;              // a texel's world size: at distance 1 (perspective), or anywhere
  bool perspective;
  u32 x, y, size;         // the tile, in atlas pixels
  ek_gpu_transient_t uniform;
} ek_render_shadow_view_t;

typedef struct {
  ek_render_scene_desc_t desc;
  u32 view;      // the 2D view it draws into
  ek_mat4_t view_proj;
  ek_frustum_t frustum;
  ek_vec3_t camera;
  ek_render_light_record_t *lights; // EK_RENDER_MAX_LIGHTS, owned by ek_render3d_t
  u32 light_count;
  s32 sun;          // the light with cascades; -1: none
  ek_vec3_t sun_dir;
  ek_render_shadow_view_t views[EK_R3D_MAX_VIEWS]; // the sun's cascades first, then local lights' tiles
  u32 cascades;     // views of the sun (0 without one)
  u32 view_count;
  f32 splits[EK_R3D_MAX_CASCADES];
  bool warned_lights, warned_shadows;
  u32 samples;
  u32 width, height; // its image's
  bool failed;       // no targets: not drawn
  // Set by ek_render3d_prepare.
  u32 rank;
  bool shadows, any, has_transmission;
  ek_gpu_transient_t uniform, lines_uniform;
  u32 runs_first, runs_count, shadow_first, shadow_count;
  u32 lines, lines_top; // lines go first, then the ones on top
} ek_render_scene_t;

// An environment: its radiance (lat-long, RGBA16F, prefiltered mips) and harmonics.
typedef struct {
  ek_gpu_texture_h texture;
  u32 levels, height;
  f32 sh[9][3];
  f32 sun[8]; // towards the sun, its radius (radians), its radiance; all 0: none
} ek_render_environment_t;

// A scene's environment record in frame memory (float4s, mesh.slang reads it):
// 9 harmonics (rgb), the inverse view-projection's rows (the sky's rays), then
// x: intensity, y: the roughest level, z: the sky's level, w: 1 / level 0's height;
// then the sun the shader draws (towards it, radius; radiance), all 0 without one.
#define EK_R3D_ENV_FLOAT4S 16u
_Static_assert(EK_R3D_DATA_VIEWS == EK_R3D_DATA_ENV + EK_R3D_ENV_FLOAT4S && EK_R3D_DATA_COUNT == 440u,
               "the scene's table: mesh.slang's Scene.data has 440 float4s, the environment's record first");

// Bloom's chain: half the image's size, then half that, down to EK_R3D_BLOOM_LEVELS levels (or 2 pixels).
#define EK_R3D_BLOOM_LEVELS 6u

typedef struct {
  ek_gpu_texture_h color, depth, resolved, shadow, backdrop;
  ek_gpu_texture_h bloom[EK_R3D_BLOOM_LEVELS];
  // Ink (outlines, contact shadows: ek_render3d_ink): the opaque meshes' normals and view depth, their depth buffer,
  // and the image before the ink pass writes it into resolved. Made the first time a scene asks.
  ek_gpu_texture_h normals, normals_depth, pre;
  ek_gpu_texture_h ao; // ambient occlusion (x) and the view depth it was found at (y), half the image's size
  u32 width, height, samples, shadow_width, shadow_height, bloom_width, bloom_height, bloom_levels, ink_width, ink_height;
} ek_render_scene_targets_t;

typedef struct {
  u64 at, size;
} ek_render_range_t;

typedef struct ek_render3d {
  ek_gpu_buffer_h mesh_buffer;
  ek_render_range_t free[EK_R3D_FREE_RANGES]; // sorted by offset, coalesced
  u32 free_count;
  ek_pool_t mesh_pool;
  ek_render_mesh_t *meshes;
  ek_pool_t material_pool;
  ek_render_material_slot_t *materials; // by handle index + 1; 0: the default
  u32 material_high;                    // table entries in use (the default included)
  bool ok;                              // pipelines made: 3D works
  bool bindless;                        // mesh_bindless.spv: materials carry texture words, draws batch across materials
  c8 shader_path[64];
  u32 shader_path_len;
  s64 shader_mtime;
  u32 shader_ns;
  u64 shader_size;

  ek_gpu_pipeline_h mesh_pipelines[2][2][2]; // [samples 1, 4][opaque, blended][cull back, none]
  ek_gpu_pipeline_h shadow_pipeline;
  ek_gpu_pipeline_h line_pipelines[2][2];    // [samples][depth-tested, on top]
  ek_gpu_pipeline_h copy_pipeline;           // resolved opaque HDR -> backdrop (for see-through glass)
  ek_gpu_pipeline_h bloom_down_pipeline;     // bloom: a level from the one above (the first: the bright part)
  ek_gpu_pipeline_h bloom_up_pipeline;       // bloom: a level added into the one above
  ek_gpu_pipeline_h normals_pipeline;        // ink: the opaque meshes' normals and view depth
  ek_gpu_pipeline_h ao_pipeline;             // ambient occlusion from the normals and view depth
  ek_gpu_pipeline_h ink_pipeline;            // ink: outlines and contact shadows over the image
  ek_gpu_sampler_h shadow_sampler;
  ek_gpu_texture_h flat_normal; // 1x1 (128, 128, 255): the normal map of materials without one
  ek_gpu_pipeline_h sky_pipelines[2]; // [samples 1, 4]: the environment behind the scene
  ek_pool_t environment_pool;
  ek_render_environment_t environments[EK_RENDER_MAX_ENVIRONMENTS];
  ek_gpu_sampler_h environment_sampler; // linear, repeating (longitude wraps), between mips
  ek_render_light_record_t *light_pool; // EK_RENDER_MAX_SCENES * EK_RENDER_MAX_LIGHTS

  ek_render_scene_t scenes[EK_RENDER_MAX_SCENES];
  u32 scene_count;
  s32 current; // the scene draws go to; -1: none
  bool warned_scenes;
  ek_render_scene_targets_t targets[EK_RENDER_MAX_SCENES];
  ek_render3d_lane_t lanes[EK_LANE_MAX];

  ek_arena_t *frame;
  ek_render3d_work_t work;
  ek_render_run_t *runs;
  u32 run_count;
  u32 materials_first; // the material table's first float4 in frame memory
  bool prepared;
  struct ek_render_splat *splat; // ek_render_splat.c
  struct ek_render_p3d *p3d;     // ek_render_program3d.c
} ek_render3d_t;

// Splat clouds (ek_render_splat.c, the next unity fragment).
struct ek_render_splat;
static struct ek_render_splat *ek_render_splat_init(ek_render_t *r, ek_arena_t *arena, ek_platform_t *platform);
static void ek_render_splat_shutdown(ek_render_t *r, struct ek_render_splat *s);
static void ek_render_splat_prepare(ek_render_t *r, ek_render3d_t *d);
static void ek_render_splat_compute_scene(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i);
static void ek_render_splat_draw_scene(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i);
static void ek_render_splat_reset(struct ek_render_splat *s);
// Scene programs (ek_render_program3d.c, after it).
struct ek_render_p3d;
static struct ek_render_p3d *ek_render_p3d_init(ek_render_t *r, ek_arena_t *arena);
static void ek_render_p3d_shutdown(ek_render_t *r, struct ek_render_p3d *p);
static void ek_render_p3d_reset(struct ek_render_p3d *p);
static void ek_render_p3d_draw_scene(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i, ek_gpu_texture_h shadow,
                                     ek_gpu_texture_h environment);
static void ek_render_p3d_draw_shadow(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 i, u32 v);
static bool ek_render_p3d_casts(ek_render3d_t *d, u32 i);

// ---------------------------------------------------------------------------
// Buffer allocators (the mesh buffer, the splat buffer): first fit over a free
// list sorted by offset and coalesced, of at most cap ranges.

static bool ek_render_ranges_alloc(ek_render_range_t *free, u32 *count, u64 size, u64 *at) {
  for (u32 i = 0; i < *count; i++) {
    if (free[i].size < size) continue;
    *at = free[i].at;
    free[i].at += size;
    free[i].size -= size;
    if (!free[i].size) {
      for (u32 j = i + 1; j < *count; j++) free[j - 1] = free[j];
      (*count)--;
    }
    return true;
  }
  return false;
}

static void ek_render_ranges_release(ek_render_range_t *free, u32 *count, u32 cap, u64 at, u64 size, const c8 *what) {
  if (!size) return;
  u32 i = 0;
  while (i < *count && free[i].at < at) i++;
  bool joins_prev = i > 0 && free[i - 1].at + free[i - 1].size == at;
  bool joins_next = i < *count && at + size == free[i].at;
  if (joins_prev && joins_next) {
    free[i - 1].size += size + free[i].size;
    for (u32 j = i + 1; j < *count; j++) free[j - 1] = free[j];
    (*count)--;
  } else if (joins_prev) {
    free[i - 1].size += size;
  } else if (joins_next) {
    free[i].at = at;
    free[i].size += size;
  } else {
    if (*count == cap) { // too fragmented to track: the space is lost until restart
      EK_LOG(EK_LOG_WARN, "render", "{} memory too fragmented: {} not reused", sp_fmt_cstr(what), sp_fmt_uint(size));
      return;
    }
    for (u32 j = *count; j > i; j--) free[j] = free[j - 1];
    free[i] = (ek_render_range_t){ at, size };
    (*count)++;
  }
}

static bool ek_render3d_alloc(ek_render3d_t *d, u64 size, u64 *at) {
  size = (size + EK_R3D_ALIGN - 1u) & ~(u64)(EK_R3D_ALIGN - 1u);
  return ek_render_ranges_alloc(d->free, &d->free_count, size, at);
}

static void ek_render3d_release(ek_render3d_t *d, u64 at, u64 size) {
  size = (size + EK_R3D_ALIGN - 1u) & ~(u64)(EK_R3D_ALIGN - 1u);
  ek_render_ranges_release(d->free, &d->free_count, EK_R3D_FREE_RANGES, at, size, "mesh");
}

// ---------------------------------------------------------------------------
// Init

static ek_gpu_pipeline_h ek_render3d_pipeline(ek_gpu_t *gpu, ek_gpu_shader_h shader, const c8 *vs, const c8 *fs,
                                             ek_gpu_pipeline_desc_t desc) {
  desc.vertex = (ek_gpu_stage_t){ shader, sp_cstr_as_str(vs) };
  if (fs) desc.fragment = (ek_gpu_stage_t){ shader, sp_cstr_as_str(fs) };
  return ek_gpu_pipeline_create(gpu, &desc);
}

static void ek_render3d_material_record(ek_render_t *r, const ek_render_material_t *m, ek_render_material_slot_t *slot);
static bool ek_render3d_targets(ek_render_t *r, ek_render_scene_targets_t *t, u32 w, u32 h, u32 samples);
static bool ek_render3d_ink_targets(ek_render_t *r, ek_render_scene_targets_t *t);
static void ek_render3d_bind(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 material, u32 texture, ek_gpu_texture_h shadow,
                             ek_gpu_texture_h environment, ek_gpu_texture_h backdrop);

typedef struct {
  ek_gpu_pipeline_h mesh[2][2][2];
  ek_gpu_pipeline_h line[2][2];
  ek_gpu_pipeline_h sky[2];
  ek_gpu_pipeline_h copy;
  ek_gpu_pipeline_h bloom_down, bloom_up;
  ek_gpu_pipeline_h shadow;
  ek_gpu_pipeline_h normals, ao, ink;
} ek_render3d_pipes_t;

static void ek_render3d_destroy_pipes(ek_gpu_t *gpu, const ek_render3d_pipes_t *p) {
  for (u32 s = 0; s < 2; s++) {
    for (u32 b = 0; b < 2; b++) {
      for (u32 c = 0; c < 2; c++) ek_gpu_pipeline_destroy(gpu, p->mesh[s][b][c]);
      ek_gpu_pipeline_destroy(gpu, p->line[s][b]);
    }
    ek_gpu_pipeline_destroy(gpu, p->sky[s]);
  }
  ek_gpu_pipeline_destroy(gpu, p->copy);
  ek_gpu_pipeline_destroy(gpu, p->bloom_down);
  ek_gpu_pipeline_destroy(gpu, p->bloom_up);
  ek_gpu_pipeline_destroy(gpu, p->shadow);
  ek_gpu_pipeline_destroy(gpu, p->normals);
  ek_gpu_pipeline_destroy(gpu, p->ao);
  ek_gpu_pipeline_destroy(gpu, p->ink);
}

static bool ek_render3d_build_pipes(ek_gpu_t *gpu, ek_gpu_shader_h shader, bool bindless, ek_render3d_pipes_t *out) {
  *out = (ek_render3d_pipes_t){0};
  bool ok = true;
  const ek_gpu_format_t hdr = EK_GPU_FORMAT_RGBA16_FLOAT, depth = EK_GPU_FORMAT_DEPTH32_FLOAT;
  for (u32 s = 0; s < 2 && ok; s++) {
    for (u32 b = 0; b < 2 && ok; b++) {
      for (u32 c = 0; c < 2 && ok; c++) {
        out->mesh[s][b][c] = ek_render3d_pipeline(gpu, shader, "mesh_vs", "mesh_fs", (ek_gpu_pipeline_desc_t){
          .color_formats = { hdr }, .color_count = 1,
          .blend = b ? EK_GPU_BLEND_PREMULTIPLIED : EK_GPU_BLEND_NONE,
          .depth_format = depth, .depth_compare = EK_GPU_COMPARE_GREATER, .depth_write = b == 0,
          .cull = c ? EK_GPU_CULL_NONE : EK_GPU_CULL_BACK, .samples = s ? 4u : 1u, .bindless = bindless,
        });
        ok = out->mesh[s][b][c].v != 0;
      }
    }
    for (u32 top = 0; top < 2 && ok; top++) {
      out->line[s][top] = ek_render3d_pipeline(gpu, shader, "line_vs", "line_fs", (ek_gpu_pipeline_desc_t){
        .color_formats = { hdr }, .color_count = 1, .blend = EK_GPU_BLEND_PREMULTIPLIED,
        .depth_format = depth, .depth_compare = top ? EK_GPU_COMPARE_NONE : EK_GPU_COMPARE_GREATER_EQUAL,
        .samples = s ? 4u : 1u, .bindless = bindless,
      });
      ok = out->line[s][top].v != 0;
    }
    // Behind everything: drawn after the opaque meshes at the far plane (reverse-Z: 0).
    out->sky[s] = ek_render3d_pipeline(gpu, shader, "sky_vs", "sky_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .depth_format = depth, .depth_compare = EK_GPU_COMPARE_GREATER_EQUAL,
      .samples = s ? 4u : 1u, .bindless = bindless,
    });
    ok = ok && out->sky[s].v != 0;
  }
  if (ok) {
    out->copy = ek_render3d_pipeline(gpu, shader, "copy_vs", "copy_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .samples = 1u, .bindless = bindless,
    });
    ok = out->copy.v != 0;
  }
  if (ok) {
    out->bloom_down = ek_render3d_pipeline(gpu, shader, "copy_vs", "bloom_down_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .samples = 1u, .bindless = bindless,
    });
    out->bloom_up = ek_render3d_pipeline(gpu, shader, "copy_vs", "bloom_up_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .samples = 1u, .bindless = bindless, .blend = EK_GPU_BLEND_ADDITIVE,
    });
    ok = out->bloom_down.v && out->bloom_up.v;
  }
  if (ok) {
    out->shadow = ek_render3d_pipeline(gpu, shader, "shadow_vs", NULL, (ek_gpu_pipeline_desc_t){
      .depth_format = depth, .depth_compare = EK_GPU_COMPARE_GREATER, .depth_write = true,
      .depth_bias = -2.0f, .depth_bias_slope = -2.0f,
    });
    ok = out->shadow.v != 0;
  }
  if (ok) {
    // Ink: a single-sampled pass of the opaque meshes (both faces), then a full-screen pass over the image.
    out->normals = ek_render3d_pipeline(gpu, shader, "mesh_vs", "normals_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .depth_format = depth, .depth_compare = EK_GPU_COMPARE_GREATER,
      .depth_write = true, .cull = EK_GPU_CULL_NONE, .samples = 1u, .bindless = bindless,
    });
    out->ao = ek_render3d_pipeline(gpu, shader, "copy_vs", "ao_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .samples = 1u, .bindless = bindless,
    });
    out->ink = ek_render3d_pipeline(gpu, shader, "copy_vs", "ink_fs", (ek_gpu_pipeline_desc_t){
      .color_formats = { hdr }, .color_count = 1, .samples = 1u, .bindless = bindless,
    });
    ok = out->normals.v && out->ao.v && out->ink.v;
  }
  if (!ok) ek_render3d_destroy_pipes(gpu, out);
  return ok;
}

static void ek_render3d_apply_pipes(ek_render3d_t *d, const ek_render3d_pipes_t *p) {
  EK_MEM_COPY(d->mesh_pipelines, p->mesh, sizeof(d->mesh_pipelines));
  EK_MEM_COPY(d->line_pipelines, p->line, sizeof(d->line_pipelines));
  EK_MEM_COPY(d->sky_pipelines, p->sky, sizeof(d->sky_pipelines));
  d->copy_pipeline = p->copy;
  d->bloom_down_pipeline = p->bloom_down;
  d->bloom_up_pipeline = p->bloom_up;
  d->shadow_pipeline = p->shadow;
  d->normals_pipeline = p->normals;
  d->ao_pipeline = p->ao;
  d->ink_pipeline = p->ink;
}

static bool ek_render3d_hot_reload_shaders(ek_render_t *r, ek_platform_t *platform) {
  ek_render3d_t *d = r->r3d;
  if (!d || !d->ok || !d->shader_path_len) return false;
  sp_str_t path = { .data = d->shader_path, .len = d->shader_path_len };
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_file_info_t info = {0};
  bool reloaded = false;
  if (ek_platform_data_info(platform, scratch.arena, path, &info) == EK_OK && info.size > 0 &&
      (info.modified != d->shader_mtime || info.modified_ns != d->shader_ns || info.size != d->shader_size)) {
    sp_mem_slice_t code = {0};
    if (ek_platform_read_data(platform, scratch.arena, path, &code) == EK_OK && code.len > 0) {
      d->shader_mtime = info.modified;
      d->shader_ns = info.modified_ns;
      d->shader_size = info.size;
      ek_gpu_shader_h shader = ek_gpu_shader_create(r->gpu, &(ek_gpu_shader_desc_t){ .code = code });
      ek_render3d_pipes_t next = {0};
      if (shader.v && ek_render3d_build_pipes(r->gpu, shader, d->bindless, &next)) {
        ek_render3d_pipes_t old = {0};
        EK_MEM_COPY(old.mesh, d->mesh_pipelines, sizeof(old.mesh));
        EK_MEM_COPY(old.line, d->line_pipelines, sizeof(old.line));
        EK_MEM_COPY(old.sky, d->sky_pipelines, sizeof(old.sky));
        old.copy = d->copy_pipeline;
        old.bloom_down = d->bloom_down_pipeline;
        old.bloom_up = d->bloom_up_pipeline;
        old.shadow = d->shadow_pipeline;
        old.normals = d->normals_pipeline;
        old.ao = d->ao_pipeline;
        old.ink = d->ink_pipeline;
        ek_render3d_destroy_pipes(r->gpu, &old);
        ek_render3d_apply_pipes(d, &next);
        EK_LOG(EK_LOG_INFO, "render", "reloaded {}", sp_fmt_str(path));
        reloaded = true;
      } else {
        EK_LOG(EK_LOG_ERROR, "render", "failed to reload {} (keeping previous shader)", sp_fmt_str(path));
      }
      if (shader.v) ek_gpu_shader_destroy(r->gpu, shader);
    }
  }
  ek_temp_end(scratch);
  return reloaded;
}

// Lane 0, from ek_render_init. Failing leaves 3D off (with a log); 2D works.
static ek_render3d_t *ek_render3d_init(ek_render_t *r, ek_arena_t *arena, ek_platform_t *platform) {
  ek_render3d_t *d = EK_PUSH(arena, ek_render3d_t);
  d->current = -1;
  d->bindless = r->bindless;
  ek_gpu_t *gpu = r->gpu;
  ek_pool_init(&d->mesh_pool, arena, EK_RENDER_MAX_MESHES);
  d->meshes = EK_PUSH_ARRAY(arena, ek_render_mesh_t, EK_RENDER_MAX_MESHES);
  ek_pool_init(&d->material_pool, arena, EK_RENDER_MAX_MATERIALS);
  ek_pool_init(&d->environment_pool, arena, EK_RENDER_MAX_ENVIRONMENTS);
  d->materials = EK_PUSH_ARRAY(arena, ek_render_material_slot_t, EK_RENDER_MAX_MATERIALS + 1u);
  d->light_pool = EK_PUSH_ARRAY(arena, ek_render_light_record_t, EK_RENDER_MAX_SCENES * EK_RENDER_MAX_LIGHTS);
  ek_render3d_material_record(r, &(ek_render_material_t){0}, &d->materials[0]);
  d->material_high = 1;
  d->frame = ek_arena_create(EK_R3D_FRAME_ARENA);
  for (u32 i = 0; i < r->lane_count; i++) {
    d->lanes[i].arena = ek_arena_create(EK_R3D_LANE_ARENA);
    if (!d->lanes[i].arena) return d;
  }
  if (!d->frame) return d;

  d->free[0] = (ek_render_range_t){ 0, EK_RENDER_MESH_BYTES };
  d->free_count = 1;

  ek_temp_t scratch = ek_scratch_begin(arena);
  sp_str_r path = sp_fmt_buf(d->shader_path, sizeof(d->shader_path), "data/shaders/mesh{}{}",
                             sp_fmt_cstr(d->bindless ? "_bindless" : ""), sp_fmt_str(ek_gpu_shader_extension(gpu)));
  if (!path.err) d->shader_path_len = path.value.len;
  sp_mem_slice_t code = {0};
  ek_err_t err = path.err ? EK_ERR_NOT_FOUND : ek_platform_read_data(platform, scratch.arena, path.value, &code);
  ek_gpu_shader_h shader = {0};
  if (err) {
    EK_LOG(EK_LOG_ERROR, "render", "3D is off: could not read {}: {}", sp_fmt_str(path.value), sp_fmt_cstr(ek_err_name(err)));
  } else {
    ek_file_info_t info = {0};
    if (ek_platform_data_info(platform, scratch.arena, path.value, &info) == EK_OK) {
      d->shader_mtime = info.modified;
      d->shader_ns = info.modified_ns;
      d->shader_size = info.size;
    }
    shader = ek_gpu_shader_create(gpu, &(ek_gpu_shader_desc_t){ .code = code });
  }
  ek_temp_end(scratch);
  if (!shader.v) return d;

  ek_render3d_pipes_t pipes = {0};
  bool ok = ek_render3d_build_pipes(gpu, shader, d->bindless, &pipes);
  ek_gpu_shader_destroy(gpu, shader);
  if (!ok) return d;
  ek_render3d_apply_pipes(d, &pipes);
  d->shadow_sampler = ek_gpu_sampler_create(gpu, &(ek_gpu_sampler_desc_t){ .compare = EK_GPU_COMPARE_GREATER_EQUAL });
  d->environment_sampler = ek_gpu_sampler_create(gpu, &(ek_gpu_sampler_desc_t){
    .filter = EK_GPU_FILTER_LINEAR, .wrap = EK_GPU_WRAP_REPEAT, .mipmaps = true });
  const u8 flat[4] = { 128, 128, 255, 255 };
  d->flat_normal = ek_render_texture_create_pro(r, 1, 1, flat, EK_RENDER_TEXTURE_LINEAR);
  d->ok = d->shadow_sampler.v != 0 && d->environment_sampler.v != 0 && d->flat_normal.v != 0;
  if (d->ok) d->splat = ek_render_splat_init(r, arena, platform);
  if (d->ok) d->p3d = ek_render_p3d_init(r, arena);
  return d;
}

static void ek_render3d_shutdown(ek_render_t *r, ek_render3d_t *d) {
  if (!d) return;
  ek_gpu_t *gpu = r->gpu;
  ek_render_splat_shutdown(r, d->splat);
  ek_render_p3d_shutdown(r, d->p3d);
  for (u32 s = 0; s < 2; s++) {
    for (u32 b = 0; b < 2; b++) {
      for (u32 c = 0; c < 2; c++) ek_gpu_pipeline_destroy(gpu, d->mesh_pipelines[s][b][c]);
      ek_gpu_pipeline_destroy(gpu, d->line_pipelines[s][b]);
    }
  }
  ek_gpu_pipeline_destroy(gpu, d->shadow_pipeline);
  ek_gpu_pipeline_destroy(gpu, d->copy_pipeline);
  ek_gpu_pipeline_destroy(gpu, d->bloom_down_pipeline);
  ek_gpu_pipeline_destroy(gpu, d->bloom_up_pipeline);
  ek_gpu_pipeline_destroy(gpu, d->normals_pipeline);
  ek_gpu_pipeline_destroy(gpu, d->ao_pipeline);
  ek_gpu_pipeline_destroy(gpu, d->ink_pipeline);
  ek_gpu_sampler_destroy(gpu, d->shadow_sampler);
  for (u32 s = 0; s < 2; s++) ek_gpu_pipeline_destroy(gpu, d->sky_pipelines[s]);
  for (u32 i = 0; i < EK_RENDER_MAX_ENVIRONMENTS; i++) ek_gpu_texture_destroy(gpu, d->environments[i].texture);
  ek_gpu_sampler_destroy(gpu, d->environment_sampler);
  ek_render_free_texture(r, d->flat_normal);
  for (u32 i = 0; i < EK_RENDER_MAX_SCENES; i++) {
    ek_render_scene_targets_t *t = &d->targets[i];
    if (t->resolved.v != t->color.v) ek_render_free_texture(r, t->resolved);
    ek_render_free_texture(r, t->color);
    ek_render_free_texture(r, t->backdrop);
    for (u32 k = 0; k < EK_R3D_BLOOM_LEVELS; k++) ek_render_free_texture(r, t->bloom[k]);
    ek_render_free_texture(r, t->normals);
    ek_render_free_texture(r, t->pre);
    ek_render_free_texture(r, t->ao);
    ek_gpu_texture_destroy(gpu, t->normals_depth);
    ek_gpu_texture_destroy(gpu, t->depth);
    ek_gpu_texture_destroy(gpu, t->shadow);
  }
  if (d->mesh_buffer.v) {
    ek_gpu_set_global_buffer(gpu, 1, (ek_gpu_buffer_h){0});
    ek_gpu_buffer_destroy(gpu, d->mesh_buffer);
  }
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    if (d->lanes[i].arena) ek_arena_destroy(d->lanes[i].arena);
  }
  if (d->frame) ek_arena_destroy(d->frame);
  *d = (ek_render3d_t){0};
}

// ---------------------------------------------------------------------------
// Meshes

// ---------------------------------------------------------------------------
// Environments

ek_render_environment_h ek_render_environment_create(ek_render_t *r, const ek_env_t *env) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0);
  if (!d || !d->ok || !env->levels) return (ek_render_environment_h){0};
  u32 handle = ek_pool_alloc(&d->environment_pool);
  if (!handle) {
    EK_LOG(EK_LOG_WARN, "render", "more than {} environments", sp_fmt_uint(EK_RENDER_MAX_ENVIRONMENTS));
    return (ek_render_environment_h){0};
  }
  ek_gpu_texture_h t = ek_gpu_texture_create(r->gpu, &(ek_gpu_texture_desc_t){
    .width = env->width, .height = env->height, .format = EK_GPU_FORMAT_RGBA16_FLOAT, .mip_count = env->levels });
  bool ok = t.v != 0;
  ek_temp_t tmp = ek_scratch_begin(NULL);
  for (u32 k = 0; k < env->levels && ok; k++) {
    u32 w = ek_env_level_width(env, k), h = ek_env_level_height(env, k);
    u64 count = (u64)w * h * 4u;
    u16 *half = EK_PUSH_ARRAY(tmp.arena, u16, count);
    for (u64 i = 0; i < count; i++) half[i] = ek_env_half(env->level[k][i]);
    ok = ek_gpu_texture_write_pro(r->gpu, t, k, 0, 0, w, h, half);
  }
  ek_temp_end(tmp);
  if (!ok) {
    ek_gpu_texture_destroy(r->gpu, t);
    ek_pool_free(&d->environment_pool, handle);
    return (ek_render_environment_h){0};
  }
  ek_render_environment_t *e = &d->environments[ek_handle_index(handle)];
  *e = (ek_render_environment_t){ .texture = t, .levels = env->levels, .height = env->height };
  EK_MEM_COPY(e->sh, env->sh, sizeof(e->sh));
  const f32 sun[8] = { env->sun_to.x, env->sun_to.y, env->sun_to.z, env->sun_radius, env->sun[0], env->sun[1], env->sun[2], 0.0f };
  EK_MEM_COPY(e->sun, sun, sizeof(sun));
  return (ek_render_environment_h){ handle };
}

void ek_render_environment_destroy(ek_render_t *r, ek_render_environment_h environment) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0);
  if (!d || !ek_pool_alive(&d->environment_pool, environment.v)) return;
  ek_render_environment_t *e = &d->environments[ek_handle_index(environment.v)];
  ek_gpu_texture_destroy(r->gpu, e->texture);
  *e = (ek_render_environment_t){0};
  ek_pool_free(&d->environment_pool, environment.v);
}

static const ek_render_environment_t *ek_render3d_environment(ek_render3d_t *d, const ek_render_scene_t *s) {
  if (!ek_pool_alive(&d->environment_pool, s->desc.environment.v)) return NULL;
  return &d->environments[ek_handle_index(s->desc.environment.v)];
}

ek_render_mesh_h ek_render_mesh_create(ek_render_t *r, const ek_mesh_data_t *data) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!ek_mesh_data_check(data)) return (ek_render_mesh_h){0};
  u32 index_count = data->indices ? data->index_count : data->vertex_count;
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_mesh_vertex_t *vertices = EK_PUSH_ARRAY(t.arena, ek_mesh_vertex_t, data->vertex_count);
  ek_mesh_pack(data, vertices);
  const u32 *indices = data->indices;
  if (!indices) {
    u32 *made = EK_PUSH_ARRAY(t.arena, u32, index_count);
    for (u32 i = 0; i < index_count; i++) made[i] = i;
    indices = made;
  }
  ek_render_mesh_h h = ek_render_mesh_create_packed(r, vertices, data->vertex_count, indices, index_count);
  ek_temp_end(t);
  return h;
}

ek_render_mesh_h ek_render_mesh_create_packed(ek_render_t *r, const ek_mesh_vertex_t *vertices, u32 vertex_count,
                                              const u32 *indices, u32 index_count) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0);
  if (!d->ok) {
    EK_LOG(EK_LOG_ERROR, "render", "no 3D: the mesh shader or pipelines failed to load");
    return (ek_render_mesh_h){0};
  }
  if (!vertex_count || !index_count || index_count % 3u) {
    EK_LOG(EK_LOG_ERROR, "render", "a mesh of {} vertices and {} indices: not whole triangles", sp_fmt_uint(vertex_count),
           sp_fmt_uint(index_count));
    return (ek_render_mesh_h){0};
  }
  u64 vbytes = (u64)vertex_count * sizeof(ek_mesh_vertex_t), ibytes = (u64)index_count * 4u;
  u64 vat = 0, iat = 0;
  if (!d->mesh_buffer.v) { // with the first mesh: whoever has none doesn't pay for it
    d->mesh_buffer = ek_gpu_buffer_create(r->gpu, EK_RENDER_MESH_BYTES);
    if (!d->mesh_buffer.v) return (ek_render_mesh_h){0};
    ek_gpu_set_global_buffer(r->gpu, 1, d->mesh_buffer);
  }
  u32 handle = ek_pool_alloc(&d->mesh_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "render", "mesh pool full ({} meshes)", sp_fmt_uint(EK_RENDER_MAX_MESHES));
    return (ek_render_mesh_h){0};
  }
  if (!ek_render3d_alloc(d, vbytes, &vat)) goto full;
  if (!ek_render3d_alloc(d, ibytes, &iat)) {
    ek_render3d_release(d, vat, vbytes);
    goto full;
  }
  if (!ek_gpu_buffer_write(r->gpu, d->mesh_buffer, vat, vertices, vbytes) ||
      !ek_gpu_buffer_write(r->gpu, d->mesh_buffer, iat, indices, ibytes)) {
    ek_render3d_release(d, vat, vbytes);
    ek_render3d_release(d, iat, ibytes);
    ek_pool_free(&d->mesh_pool, handle);
    EK_LOG(EK_LOG_ERROR, "render", "could not upload a mesh of {} vertices", sp_fmt_uint(vertex_count));
    return (ek_render_mesh_h){0};
  }
  ek_aabb_t b = { { vertices[0].position[0], vertices[0].position[1], vertices[0].position[2] },
                  { vertices[0].position[0], vertices[0].position[1], vertices[0].position[2] } };
  for (u32 i = 1; i < vertex_count; i++) {
    ek_vec3_t p = { vertices[i].position[0], vertices[i].position[1], vertices[i].position[2] };
    b.min = ek_vec3_min(b.min, p);
    b.max = ek_vec3_max(b.max, p);
  }
  ek_vec3_t c = ek_aabb_center(b);
  f32 radius = 0.0f;
  for (u32 i = 0; i < vertex_count; i++) {
    ek_vec3_t p = { vertices[i].position[0], vertices[i].position[1], vertices[i].position[2] };
    radius = EK_MAX(radius, ek_vec3_distance(c, p));
  }
  d->meshes[ek_handle_index(handle)] = (ek_render_mesh_t){
    .handle = handle, .vertex_first = (u32)(vat / sizeof(ek_mesh_vertex_t)), .vertex_count = vertex_count,
    .index_at = iat, .index_count = index_count, .vertex_bytes = vbytes, .index_bytes = ibytes, .bounds = b,
    .center = { c.x, c.y, c.z }, .radius = radius,
  };
  return (ek_render_mesh_h){ handle };

full:
  ek_pool_free(&d->mesh_pool, handle);
  EK_LOG(EK_LOG_ERROR, "render", "mesh memory full ({} bytes): a mesh of {} vertices doesn't fit",
         sp_fmt_uint(EK_RENDER_MESH_BYTES), sp_fmt_uint(vertex_count));
  return (ek_render_mesh_h){0};
}

// Its range is reused at once: ek_gpu_buffer_write waits for frames in
// flight before writing over it, and this frame's draws of it are dropped.
bool ek_render_mesh_update(ek_render_t *r, ek_render_mesh_h mesh, const ek_mesh_data_t *data) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0);
  if (!d || !d->ok || !mesh.v || !ek_pool_alive(&d->mesh_pool, mesh.v) || !ek_mesh_data_check(data)) return false;
  ek_render_mesh_t *m = &d->meshes[ek_handle_index(mesh.v)];
  if (data->vertex_count != m->vertex_count) return false;
  // Inside a frame the vertices go through its memory and an upload (nothing waits: frames in flight finish reading
  // the old ones first); outside one (loading) a write, which may wait for the GPU.
  ek_temp_t t = ek_scratch_begin(NULL);
  u64 vat = (u64)m->vertex_first * sizeof(ek_mesh_vertex_t);
  ek_gpu_transient_t staged = r->cmd ? ek_gpu_transient_alloc(r->cmd, m->vertex_bytes) : (ek_gpu_transient_t){0};
  ek_mesh_vertex_t *vertices = staged.data ? (ek_mesh_vertex_t *)staged.data
                                           : EK_PUSH_ARRAY(t.arena, ek_mesh_vertex_t, data->vertex_count);
  ek_mesh_pack(data, vertices);
  bool ok = staged.data ? ek_gpu_buffer_upload(r->cmd, d->mesh_buffer, vat, staged)
                        : ek_gpu_buffer_write(r->gpu, d->mesh_buffer, vat, vertices, m->vertex_bytes);
  if (ok) {
    ek_aabb_t b = { { vertices[0].position[0], vertices[0].position[1], vertices[0].position[2] },
                    { vertices[0].position[0], vertices[0].position[1], vertices[0].position[2] } };
    for (u32 i = 1; i < data->vertex_count; i++) {
      ek_vec3_t p = { vertices[i].position[0], vertices[i].position[1], vertices[i].position[2] };
      b.min = ek_vec3_min(b.min, p);
      b.max = ek_vec3_max(b.max, p);
    }
    ek_vec3_t c = ek_aabb_center(b);
    f32 radius = 0.0f;
    for (u32 i = 0; i < data->vertex_count; i++) {
      ek_vec3_t p = { vertices[i].position[0], vertices[i].position[1], vertices[i].position[2] };
      radius = EK_MAX(radius, ek_vec3_distance(c, p));
    }
    m->bounds = b;
    m->center[0] = c.x; m->center[1] = c.y; m->center[2] = c.z;
    m->radius = radius;
  }
  ek_temp_end(t);
  return ok;
}

void ek_render_mesh_destroy(ek_render_t *r, ek_render_mesh_h mesh) {
  ek_render3d_t *d = r->r3d;
  if (!mesh.v || !ek_pool_alive(&d->mesh_pool, mesh.v)) return;
  ek_render_mesh_t *m = &d->meshes[ek_handle_index(mesh.v)];
  ek_render3d_release(d, (u64)m->vertex_first * sizeof(ek_mesh_vertex_t), m->vertex_bytes);
  ek_render3d_release(d, m->index_at, m->index_bytes);
  *m = (ek_render_mesh_t){0};
  ek_pool_free(&d->mesh_pool, mesh.v);
}

ek_aabb_t ek_render_mesh_bounds(ek_render_t *r, ek_render_mesh_h mesh) {
  ek_render3d_t *d = r->r3d;
  if (!mesh.v || !ek_pool_alive(&d->mesh_pool, mesh.v)) return (ek_aabb_t){0};
  return d->meshes[ek_handle_index(mesh.v)].bounds;
}

// ---------------------------------------------------------------------------
// Materials

static void ek_render3d_linear(const ek_render_t *r, ek_color_t c, f32 scale, f32 out[3]) {
  out[0] = r->srgb_to_linear[c.r] * scale;
  out[1] = r->srgb_to_linear[c.g] * scale;
  out[2] = r->srgb_to_linear[c.b] * scale;
}

static bool ek_render3d_color_zero(ek_color_t c) {
  return !c.r && !c.g && !c.b && !c.a;
}

static void ek_render3d_material_record(ek_render_t *r, const ek_render_material_t *m, ek_render_material_slot_t *slot) {
  ek_color_t base = ek_render3d_color_zero(m->base_color) ? EK_WHITE : m->base_color;
  f32 transmission = ek_clampf(m->transmission, 0.0f, 1.0f);
  u32 flags = (m->alpha == EK_RENDER_ALPHA_MASK ? EK_R3D_MATERIAL_MASK : 0u) |
              (m->alpha == EK_RENDER_ALPHA_BLEND ? EK_R3D_MATERIAL_BLEND : 0u) |
              (m->unlit ? EK_R3D_MATERIAL_UNLIT : 0u) | (m->double_sided ? EK_R3D_MATERIAL_DOUBLE_SIDED : 0u) |
              (m->normal_texture.v ? EK_R3D_MATERIAL_NORMAL_MAP : 0u) |
              (transmission > 0.0f ? EK_R3D_MATERIAL_TRANSMISSIVE : 0u);
  ek_render_material_record_t rec = {0};
  ek_render3d_linear(r, base, 1.0f, rec.base);
  rec.base[3] = (f32)base.a / 255.0f;
  ek_render3d_linear(r, m->emissive, m->emissive_strength > 0.0f ? m->emissive_strength : 1.0f, rec.emissive);
  rec.emissive[3] = m->alpha_cutoff > 0.0f ? m->alpha_cutoff : 0.5f;
  rec.params[0] = ek_clampf(m->metallic, 0.0f, 1.0f);
  rec.params[1] = m->roughness > 0.0f ? ek_clampf(m->roughness, 0.0f, 1.0f) : 0.5f;
  EK_MEM_COPY(&rec.params[2], &flags, sizeof(flags));
  rec.params[3] = m->normal_scale != 0.0f ? m->normal_scale : 1.0f;
  rec.params2[0] = m->occlusion_strength > 0.0f ? ek_clampf(m->occlusion_strength, 0.0f, 1.0f) : 1.0f;
  rec.params2[1] = transmission;
  rec.params2[2] = m->ior > 0.0f ? m->ior : 1.5f;
  rec.params2[3] = m->thickness > 0.0f ? m->thickness : 0.5f;
  slot->textures[EK_R3D_TEX_BASE] = m->base_texture;
  slot->textures[EK_R3D_TEX_METAL_ROUGH] = m->metal_rough_texture;
  slot->textures[EK_R3D_TEX_NORMAL] = m->normal_texture;
  slot->textures[EK_R3D_TEX_OCCLUSION] = m->occlusion_texture;
  slot->textures[EK_R3D_TEX_EMISSIVE] = m->emissive_texture;
  slot->textures[EK_R3D_TEX_TRANSMISSION] = m->transmission_texture;
  slot->flags = flags;
  slot->record = rec;
}

ek_render_material_h ek_render_material_create(ek_render_t *r, const ek_render_material_t *desc) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0);
  u32 handle = ek_pool_alloc(&d->material_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "render", "material pool full ({} materials)", sp_fmt_uint(EK_RENDER_MAX_MATERIALS));
    return (ek_render_material_h){0};
  }
  u32 index = ek_handle_index(handle) + 1u;
  ek_render_material_slot_t *slot = &d->materials[index];
  ek_render3d_material_record(r, desc, slot);
  slot->handle = handle;
  d->material_high = EK_MAX(d->material_high, index + 1u);
  return (ek_render_material_h){ handle };
}

void ek_render_material_update(ek_render_t *r, ek_render_material_h material, const ek_render_material_t *desc) {
  ek_render3d_t *d = r->r3d;
  if (!material.v || !ek_pool_alive(&d->material_pool, material.v)) return;
  ek_render_material_slot_t *slot = &d->materials[ek_handle_index(material.v) + 1u];
  ek_render3d_material_record(r, desc, slot);
}

void ek_render_material_destroy(ek_render_t *r, ek_render_material_h material) {
  ek_render3d_t *d = r->r3d;
  if (!material.v || !ek_pool_alive(&d->material_pool, material.v)) return;
  d->materials[ek_handle_index(material.v) + 1u] = (ek_render_material_slot_t){0};
  ek_pool_free(&d->material_pool, material.v);
}

// ---------------------------------------------------------------------------
// Scenes, lights and draws

void ek_render_scene_begin(ek_render_t *r, const ek_render_scene_desc_t *desc) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0 && !ek_render_in_assist(ek_lane_order()) && "scenes begin on lane 0, outside assists");
  EK_ASSERT(d->current < 0 && "ek_render_scene_begin inside a scene");
  if (d->scene_count == EK_RENDER_MAX_SCENES) {
    if (!d->warned_scenes) {
      d->warned_scenes = true;
      EK_LOG(EK_LOG_WARN, "render", "more than {} 3D scenes a frame: the rest are dropped", sp_fmt_uint(EK_RENDER_MAX_SCENES));
    }
    return;
  }
  ek_rect_t vp = desc->viewport;
  u32 vw = (u32)EK_MAX(vp.width, 0.0f), vh = (u32)EK_MAX(vp.height, 0.0f);
  if (!d->ok || !vw || !vh) return;
  // The image's size: the viewport's, or a fraction of it (stretched over it in the 2D pass).
  f32 scale = desc->scale > 0.0f ? ek_clampf(desc->scale, 0.25f, 1.0f) : 1.0f;
  u32 w = scale < 1.0f ? EK_MAX((u32)((f32)vw * scale + 0.5f), 1u) : vw;
  u32 h = scale < 1.0f ? EK_MAX((u32)((f32)vh * scale + 0.5f), 1u) : vh;
  u32 index = d->scene_count;
  ek_render_scene_t *s = &d->scenes[index];
  *s = (ek_render_scene_t){ .desc = *desc, .view = r->main.s.view, .lights = d->light_pool + (u64)index * EK_RENDER_MAX_LIGHTS, .sun = -1 };
  s->samples = desc->samples == 1 ? 1u : 4u;
  s->width = w;
  s->height = h;
  s->view_proj = ek_mat4_mul(desc->projection, desc->view);
  s->frustum = ek_frustum_from_mat4(s->view_proj);
  ek_mat4_t inv = ek_mat4_invert_affine(desc->view);
  s->camera = (ek_vec3_t){ inv.m[3][0], inv.m[3][1], inv.m[3][2] };
  d->current = (s32)d->scene_count++;
  // Its image, where 2D draws would be now: a sprite over the viewport.
  ek_render_scene_targets_t *t = &d->targets[index];
  if (!ek_render3d_targets(r, t, w, h, s->samples)) {
    s->failed = true;
    return;
  }
  f32 exposure = desc->exposure > 0.0f ? desc->exposure : 1.0f;
  u32 bits;
  EK_MEM_COPY(&bits, &exposure, sizeof(bits));
  f32 x = vp.x, y = vp.y, fw = (f32)vw, fh = (f32)vh;
  const ek_vec2_t corners[4] = { { x, y }, { x + fw, y }, { x + fw, y + fh }, { x, y + fh } };
  ek_color_t grade = desc->grade;
  if (!grade.r && !grade.g && !grade.b && !grade.a) grade = EK_WHITE;
  grade.a = 255;
  ek_render_scene_sprite(r, t->resolved, corners, bits, grade, (u32)(ek_clampf(desc->vignette, 0.0f, 1.0f) * 255.0f + 0.5f));
}

void ek_render_scene_end(ek_render_t *r) {
  EK_ASSERT(ek_lane_idx() == 0);
  r->r3d->current = -1;
}

ek_gpu_texture_h ek_render_scene_depth(ek_render_t *r) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render3d_t *d = r->r3d;
  if (!d->ok || !d->scene_count) return (ek_gpu_texture_h){0};
  const ek_render_scene_t *s = &d->scenes[d->scene_count - 1u];
  ek_render_scene_targets_t *t = &d->targets[d->scene_count - 1u];
  if (s->failed || !s->desc.depth || !ek_render3d_ink_targets(r, t)) return (ek_gpu_texture_h){0};
  return t->normals;
}

// Shadow views for a light that asks: the sun's cascades (fitted at
// ek_render3d_prepare, once the frame's camera is final), a spot's one
// perspective tile, a point light's six cube faces.
static void ek_render3d_light_shadows(ek_render_scene_t *s, const ek_render_light_t *light, ek_vec3_t dir, f32 outer,
                                      ek_render_light_record_t *rec) {
  u32 first = 0, count = 0;
  if (light->kind == EK_RENDER_LIGHT_DIRECTIONAL) {
    if (s->sun >= 0) return; // one sun casts cascades
    u32 cascades = s->desc.shadow_cascades ? EK_MIN(s->desc.shadow_cascades, EK_R3D_MAX_CASCADES) : EK_R3D_MAX_CASCADES;
    // The cascades are views 0..: local lights before the sun move up.
    if (s->view_count + cascades > EK_R3D_MAX_VIEWS) goto full;
    for (u32 v = s->view_count; v-- > 0;) s->views[v + cascades] = s->views[v];
    for (u32 l = 0; l < s->light_count; l++) {
      u32 bits;
      EK_MEM_COPY(&bits, &s->lights[l].l3[2], sizeof(bits));
      if (bits) {
        bits += cascades;
        EK_MEM_COPY(&s->lights[l].l3[2], &bits, sizeof(bits));
      }
    }
    s->view_count += cascades;
    s->cascades = cascades;
    s->sun = (s32)s->light_count;
    s->sun_dir = dir;
    first = 0;
  } else {
    count = light->kind == EK_RENDER_LIGHT_POINT ? 6u : 1u;
    if (s->view_count + count > EK_R3D_MAX_VIEWS || s->view_count - s->cascades + count > EK_R3D_MAX_TILES) goto full;
    first = s->view_count;
    f32 range = light->range > 0.0f ? light->range : 10.0f, z_near = EK_MAX(range * 0.005f, 0.02f);
    ek_vec3_t p = light->position;
    for (u32 k = 0; k < count; k++) {
      ek_mat4_t view, proj;
      f32 fov;
      if (light->kind == EK_RENDER_LIGHT_POINT) {
        // Cube faces +X -X +Y -Y +Z -Z, a little over 90 degrees so filtering
        // near an edge stays inside the face (mesh.slang picks the face).
        const f32 dirs[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        const f32 ups[6][3] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };
        ek_vec3_t f = { dirs[k][0], dirs[k][1], dirs[k][2] }, up = { ups[k][0], ups[k][1], ups[k][2] };
        view = ek_mat4_look_at(p, ek_vec3_add(p, f), up);
        fov = 2.0f * ek_atanf(1.0f + 4.0f / 256.0f);
      } else {
        ek_vec3_t up = ek_absf(dir.y) > 0.99f ? (ek_vec3_t){ 0, 0, 1 } : (ek_vec3_t){ 0, 1, 0 };
        view = ek_mat4_look_at(p, ek_vec3_add(p, dir), up);
        fov = EK_MIN(2.0f * outer * 1.05f + 0.02f, ek_radians(170.0f));
      }
      proj = ek_mat4_perspective(fov, 1.0f, z_near, range);
      ek_render_shadow_view_t *v = &s->views[s->view_count++];
      *v = (ek_render_shadow_view_t){ .vp = ek_mat4_mul(proj, view), .reach = { p.x, p.y, p.z, range }, .perspective = true,
                                      .texel = 2.0f * ek_tanf(0.5f * fov) };
      v->frustum = ek_frustum_from_mat4(v->vp);
    }
  }
  u32 bits = first + 1u;
  EK_MEM_COPY(&rec->l3[2], &bits, sizeof(bits));
  return;
full:
  if (!s->warned_shadows) {
    s->warned_shadows = true;
    EK_LOG(EK_LOG_WARN, "render", "more than {} shadow tiles in a scene: the rest of the lights cast none",
           sp_fmt_uint(EK_R3D_MAX_TILES));
  }
}

void ek_render_light(ek_render_t *r, const ek_render_light_t *light) {
  ek_render3d_t *d = r->r3d;
  EK_ASSERT(ek_lane_idx() == 0 && "lights are set on lane 0");
  if (d->current < 0) return;
  ek_render_scene_t *s = &d->scenes[d->current];
  if (s->light_count == EK_RENDER_MAX_LIGHTS) {
    if (!s->warned_lights) {
      s->warned_lights = true;
      EK_LOG(EK_LOG_WARN, "render", "more than {} lights in a scene: the rest are dropped", sp_fmt_uint(EK_RENDER_MAX_LIGHTS));
    }
    return;
  }
  ek_vec3_t dir = ek_vec3_length_sq(light->direction) > 0.0f ? ek_vec3_normalize(light->direction) : (ek_vec3_t){ 0, -1, 0 };
  ek_color_t color = ek_render3d_color_zero(light->color) ? EK_WHITE : light->color;
  f32 outer = light->outer_angle > 0.0f ? light->outer_angle : 0.25f * EK_PI;
  f32 inner = light->inner_angle > 0.0f ? EK_MIN(light->inner_angle, outer) : 0.8f * outer;
  f32 co = ek_cosf(outer), ci = ek_cosf(inner);
  u32 kind = (u32)light->kind;
  ek_render_light_record_t rec = {
    .l0 = { light->position.x, light->position.y, light->position.z, light->range > 0.0f ? light->range : 10.0f },
    .l1 = { dir.x, dir.y, dir.z, 0.0f },
    .l3 = { co, 1.0f / EK_MAX(ci - co, 1e-4f), 0.0f, 0.0f },
  };
  EK_MEM_COPY(&rec.l1[3], &kind, sizeof(kind));
  ek_render3d_linear(r, color, light->intensity > 0.0f ? light->intensity : 1.0f, rec.l2);
  if (light->shadows) ek_render3d_light_shadows(s, light, dir, outer, &rec);
  s->lights[s->light_count++] = rec;
}

// The calling lane's next packet, or NULL outside a scene.
static ek_render_packet_t *ek_render3d_packet(ek_render_t *r, u8 kind) {
  ek_render3d_t *d = r->r3d;
  ek_render3d_lane_t *lane = &d->lanes[ek_lane_idx()];
  if (d->current < 0 || !d->ok) {
    if (!lane->warned_scene && d->ok) {
      lane->warned_scene = true;
      EK_LOG(EK_LOG_WARN, "render", "a 3D draw outside a 3D view (ek_view_t.camera3d) is dropped");
    }
    return NULL;
  }
  u64 order = ek_lane_order();
  EK_ASSERT((ek_render_in_assist(order) || lane == &d->lanes[0]) && "3D draws on lanes other than 0 run inside ek_lane_assist");
  if (!lane->count || lane->order != order) {
    lane->order = order;
    lane->seq = 0;
  }
  if (!lane->last || lane->last->count == EK_R3D_CHUNK) {
    ek_render_packets_t *c = EK_PUSH(lane->arena, ek_render_packets_t);
    if (lane->last) lane->last->next = c;
    else lane->first = c;
    lane->last = c;
  }
  ek_render_packet_t *p = &lane->last->items[lane->last->count++];
  lane->count++;
  p->order = order;
  p->seq = lane->seq++;
  p->scene = (u8)d->current;
  p->kind = kind;
  return p;
}

static u16 ek_render3d_depth_key(f32 distance) {
  // log2(1 + d) in 1/2048ths: 0.03% steps, up to beyond 1e9 units.
  f32 k = 0.0f, x = 1.0f + EK_MAX(distance, 0.0f);
  // log2 from the float's exponent and a cubic on the mantissa: ordering, not accuracy.
  u32 bits;
  EK_MEM_COPY(&bits, &x, sizeof(bits));
  f32 m;
  u32 mb = (bits & 0x007FFFFFu) | 0x3F800000u;
  EK_MEM_COPY(&m, &mb, sizeof(m));
  k = (f32)((s32)(bits >> 23) - 127) + (m - 1.0f) * (1.3465552f - 0.3465552f * (m - 1.0f));
  return (u16)ek_clampf(k * 2048.0f, 0.0f, 65535.0f);
}

void ek_render_mesh_draw(ek_render_t *r, ek_render_mesh_h mesh, ek_render_material_h material, const ek_mat4_t *transform,
                         ek_color_t tint, u32 flags) {
  ek_render_mesh_draw_pro(r, mesh, material, transform, tint, flags, (ek_gpu_texture_h){0}, NULL);
}

void ek_render_mesh_draw_pro(ek_render_t *r, ek_render_mesh_h mesh, ek_render_material_h material, const ek_mat4_t *transform,
                             ek_color_t tint, u32 flags, ek_gpu_texture_h texture, const f32 uv[4]) {
  ek_render3d_t *d = r->r3d;
  if (!mesh.v || !ek_pool_alive(&d->mesh_pool, mesh.v)) return;
  ek_render_packet_t *p = ek_render3d_packet(r, EK_R3D_KIND_MESH);
  if (!p) return;
  const ek_render_mesh_t *m = &d->meshes[ek_handle_index(mesh.v)];
  const ek_mat4_t *t = transform;
  u32 mat = material.v && ek_pool_alive(&d->material_pool, material.v) ? ek_handle_index(material.v) + 1u : 0u;
  ek_color_t c = ek_render3d_color_zero(tint) ? EK_WHITE : tint;
  u32 tint_bits;
  EK_MEM_COPY(&tint_bits, &c, sizeof(tint_bits));
  p->inst = (ek_render_instance_t){
    .r0 = { t->m[0][0], t->m[1][0], t->m[2][0], t->m[3][0] },
    .r1 = { t->m[0][1], t->m[1][1], t->m[2][1], t->m[3][1] },
    .r2 = { t->m[0][2], t->m[1][2], t->m[2][2], t->m[3][2] },
    .uv = { 0.0f, 0.0f, 1.0f, 1.0f },
    .material = mat, .tint = tint_bits, .flags = flags & 0xFFFFu, .mesh = ek_handle_index(mesh.v),
  };
  if (uv) EK_MEM_COPY(p->inst.uv, uv, sizeof(p->inst.uv));
  if (texture.v && ek_handle_index(texture.v) < EK_GPU_MAX_TEXTURES && r->attrs[ek_handle_index(texture.v)].handle == texture.v) {
    p->inst.flags |= (ek_handle_index(texture.v) + 1u) << EK_R3D_TEXTURE_SHIFT;
  }
  // World bounds: the centre moved, the radius scaled by the longest axis.
  ek_vec3_t centre = ek_mat4_transform_point(*t, (ek_vec3_t){ m->center[0], m->center[1], m->center[2] });
  f32 sx = ek_vec3_length_sq((ek_vec3_t){ t->m[0][0], t->m[0][1], t->m[0][2] });
  f32 sy = ek_vec3_length_sq((ek_vec3_t){ t->m[1][0], t->m[1][1], t->m[1][2] });
  f32 sz = ek_vec3_length_sq((ek_vec3_t){ t->m[2][0], t->m[2][1], t->m[2][2] });
  f32 radius = m->radius * ek_sqrtf(EK_MAX(sx, EK_MAX(sy, sz)));
  p->sphere[0] = centre.x;
  p->sphere[1] = centre.y;
  p->sphere[2] = centre.z;
  p->sphere[3] = radius;
  const ek_render_scene_t *s = &d->scenes[p->scene];
  if (ek_frustum_sphere(&s->frustum, centre, radius)) p->kind |= EK_R3D_VISIBLE;
  p->depth = ek_render3d_depth_key(ek_vec3_distance(centre, s->camera));
}

void ek_render_line3d(ek_render_t *r, ek_vec3_t a, ek_vec3_t b, ek_color_t color, f32 width, bool on_top) {
  ek_render_packet_t *p = ek_render3d_packet(r, on_top ? EK_R3D_KIND_LINE_TOP : EK_R3D_KIND_LINE);
  if (!p) return;
  u32 bits;
  EK_MEM_COPY(&bits, &color, sizeof(bits));
  f32 colour;
  EK_MEM_COPY(&colour, &bits, sizeof(colour));
  p->inst = (ek_render_instance_t){ .r0 = { a.x, a.y, a.z, width > 0.0f ? width : 1.5f }, .r1 = { b.x, b.y, b.z, colour } };
}

// ---------------------------------------------------------------------------
// The frame

static void ek_render3d_begin(ek_render3d_t *d) {
  if (!d) return;
  ek_render_splat_reset(d->splat);
  ek_render_p3d_reset(d->p3d);
  d->scene_count = 0;
  d->current = -1;
  d->prepared = false;
}

// Lane 0, at the end of ek_render_frame: every lane's recording emptied.
static void ek_render3d_reset(ek_render_t *r, ek_render3d_t *d) {
  if (!d) return;
  for (u32 l = 0; l < r->lane_count; l++) {
    ek_render3d_lane_t *lane = &d->lanes[l];
    if (lane->arena) ek_arena_clear(lane->arena);
    lane->first = lane->last = NULL;
    lane->count = 0;
  }
  ek_render_splat_reset(d->splat);
  ek_render_p3d_reset(d->p3d);
  d->scene_count = 0;
  d->current = -1;
  d->prepared = false;
}

static void ek_render3d_texture(ek_gpu_t *gpu, ek_gpu_texture_h *t, ek_gpu_texture_desc_t desc) {
  ek_gpu_texture_destroy(gpu, *t);
  *t = ek_gpu_texture_create(gpu, &desc);
}

// The scene's HDR, depth and resolve textures at size and sample count (the
// one sprites sample, resolved, known to the 2D renderer); false when one
// can't be made.
static bool ek_render3d_targets(ek_render_t *r, ek_render_scene_targets_t *t, u32 w, u32 h, u32 samples) {
  ek_gpu_t *gpu = r->gpu;
  if (t->width == w && t->height == h && t->samples == samples && t->color.v) return true;
  if (t->resolved.v != t->color.v) ek_render_free_texture(r, t->resolved);
  ek_render_free_texture(r, t->color);
  ek_render_free_texture(r, t->backdrop);
  t->resolved = t->color = t->backdrop = (ek_gpu_texture_h){0};
  if (samples > 1) {
    t->color = ek_gpu_texture_create(gpu, &(ek_gpu_texture_desc_t){
      .width = w, .height = h, .format = EK_GPU_FORMAT_RGBA16_FLOAT, .usage = EK_GPU_TEXTURE_RENDER_TARGET, .samples = samples });
    t->resolved = ek_render_make_texture_format(r, w, h, true, EK_GPU_FORMAT_RGBA16_FLOAT);
  } else {
    t->color = t->resolved = ek_render_make_texture_format(r, w, h, true, EK_GPU_FORMAT_RGBA16_FLOAT);
  }
  ek_render3d_texture(gpu, &t->depth, (ek_gpu_texture_desc_t){
    .width = w, .height = h, .format = EK_GPU_FORMAT_DEPTH32_FLOAT, .samples = samples });
  t->width = w;
  t->height = h;
  t->samples = samples;
  if (!t->color.v || !t->depth.v || !t->resolved.v) {
    t->width = 0; // try again next frame
    return false;
  }
  return true;
}

// Ink's targets at the image's size (made the first time a scene asks for outlines, contact shadows, ambient occlusion
// or its depth); false when
// one can't be made.
static bool ek_render3d_ink_targets(ek_render_t *r, ek_render_scene_targets_t *t) {
  if (t->ink_width == t->width && t->ink_height == t->height && t->normals.v && t->pre.v && t->normals_depth.v && t->ao.v) return true;
  ek_render_free_texture(r, t->normals);
  ek_render_free_texture(r, t->pre);
  ek_render_free_texture(r, t->ao);
  t->ao = ek_render_make_texture_format(r, (t->width + 1u) / 2u, (t->height + 1u) / 2u, true, EK_GPU_FORMAT_RGBA16_FLOAT);
  t->normals = ek_render_make_texture_format(r, t->width, t->height, true, EK_GPU_FORMAT_RGBA16_FLOAT);
  t->pre = ek_render_make_texture_format(r, t->width, t->height, true, EK_GPU_FORMAT_RGBA16_FLOAT);
  ek_render3d_texture(r->gpu, &t->normals_depth, (ek_gpu_texture_desc_t){
    .width = t->width, .height = t->height, .format = EK_GPU_FORMAT_DEPTH32_FLOAT });
  bool ok = t->normals.v && t->pre.v && t->normals_depth.v && t->ao.v;
  t->ink_width = ok ? t->width : 0u;
  t->ink_height = ok ? t->height : 0u;
  return ok;
}

// Ink (ek_render_scene_desc_t.outline, .contact_shadows): a full-screen pass reading the image (pre, in the
// backdrop's binding) and the normals pass (in the environment's), writing the scene's image (resolved). The
// uniform's header, as ink_fs reads it: view_proj the camera's; camera: position, outline width (image pixels);
// forward: the camera's forward, contact strength; sky: right / the projection's x scale, the normals' word;
// ground: up / the projection's y scale, 1 for orthographic; splits: outline colour (linear), contact length;
// atlas: towards the sun (unit), the image's word; viewport: the image's size and texel.
static void ek_render3d_ink(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, const ek_render_scene_t *s,
                            ek_render_scene_targets_t *tg) {
  const ek_render_scene_desc_t *desc = &s->desc;
  bool occlusion = desc->occlusion > 0.0f;
  ek_gpu_transient_t u = ek_gpu_transient_alloc(cmd, sizeof(ek_render_scene_uniform_t));
  ek_gpu_transient_t au = occlusion ? ek_gpu_transient_alloc(cmd, sizeof(ek_render_scene_uniform_t)) : (ek_gpu_transient_t){0};
  if (!u.data || (occlusion && !au.data)) return;
  const ek_mat4_t *v = &desc->view, *p = &desc->projection;
  ek_vec3_t right = { v->m[0][0], v->m[1][0], v->m[2][0] }, up = { v->m[0][1], v->m[1][1], v->m[2][1] };
  ek_vec3_t forward = { -v->m[0][2], -v->m[1][2], -v->m[2][2] };
  f32 sx = p->m[0][0] != 0.0f ? 1.0f / p->m[0][0] : 1.0f, sy = p->m[1][1] != 0.0f ? 1.0f / p->m[1][1] : 1.0f;
  f32 scale = desc->scale > 0.0f ? ek_clampf(desc->scale, 0.25f, 1.0f) : 1.0f;
  ek_color_t ink = desc->outline_color;
  if (!ink.r && !ink.g && !ink.b && !ink.a) ink = EK_COLOR(28, 22, 20, 255);
  ek_render_scene_uniform_t cu = {0};
  cu.view_proj = s->view_proj;
  cu.camera[0] = s->camera.x;
  cu.camera[1] = s->camera.y;
  cu.camera[2] = s->camera.z;
  cu.camera[3] = EK_MAX(desc->outline, 0.0f) * scale;
  cu.forward[0] = forward.x;
  cu.forward[1] = forward.y;
  cu.forward[2] = forward.z;
  cu.forward[3] = s->sun >= 0 ? ek_clampf(desc->contact_shadows, 0.0f, 1.0f) : 0.0f;
  cu.sky[0] = right.x * sx;
  cu.sky[1] = right.y * sx;
  cu.sky[2] = right.z * sx;
  cu.ground[0] = up.x * sy;
  cu.ground[1] = up.y * sy;
  cu.ground[2] = up.z * sy;
  cu.ground[3] = p->m[3][3] != 0.0f ? 1.0f : 0.0f; // orthographic: the rays are parallel
  f32 a = (f32)ink.a / 255.0f;
  cu.splits[0] = ek_srgb_to_linear(ink.r);
  cu.splits[1] = ek_srgb_to_linear(ink.g);
  cu.splits[2] = ek_srgb_to_linear(ink.b);
  cu.splits[3] = desc->contact_length > 0.0f ? desc->contact_length : 0.5f;
  cu.atlas[0] = -s->sun_dir.x;
  cu.atlas[1] = -s->sun_dir.y;
  cu.atlas[2] = -s->sun_dir.z;
  cu.info[0] = (u32)(a * 255.0f + 0.5f); // the outline's opacity, 0..255
  cu.viewport[0] = (f32)tg->width;
  cu.viewport[1] = (f32)tg->height;
  cu.viewport[2] = 1.0f / (f32)tg->width;
  cu.viewport[3] = 1.0f / (f32)tg->height;
  if (d->bindless) {
    u32 nw = ek_render_texture_word(r, tg->normals.v, true), iw = ek_render_texture_word(r, tg->pre.v, true);
    EK_MEM_COPY(&cu.sky[3], &nw, sizeof(nw));
    EK_MEM_COPY(&cu.atlas[3], &iw, sizeof(iw));
  }
  if (occlusion) {
    u32 aw = (tg->width + 1u) / 2u, ah = (tg->height + 1u) / 2u;
    ek_render_scene_uniform_t ou = cu; // the camera's fields are ink_fs's
    ou.camera[3] = desc->occlusion_radius > 0.0f ? desc->occlusion_radius : 0.5f;
    ou.viewport[0] = (f32)aw;
    ou.viewport[1] = (f32)ah;
    ou.viewport[2] = 1.0f / (f32)aw;
    ou.viewport[3] = 1.0f / (f32)ah;
    ou.atlas[0] = (f32)tg->width;
    ou.atlas[1] = (f32)tg->height;
    EK_MEM_COPY(au.data, &ou, sizeof(ou));
    ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
      .colors[0] = { .texture = tg->ao, .load = EK_GPU_LOAD_DONT_CARE, .store = EK_GPU_STORE_STORE },
      .color_count = 1,
    });
    ek_render3d_bind(r, d, cmd, 0, 0, (ek_gpu_texture_h){0}, tg->normals, (ek_gpu_texture_h){0});
    ek_gpu_set_pipeline(cmd, d->ao_pipeline);
    ek_gpu_bind(cmd, au, (ek_gpu_transient_t){0});
    ek_gpu_draw(cmd, 3, 1, 0, 0);
    ek_gpu_pass_end(cmd);
    r->stats.draws3d++;
    cu.fog[0] = ek_clampf(desc->occlusion, 0.0f, 4.0f);
    cu.fog[1] = (f32)aw;
    cu.fog[2] = (f32)ah;
  }
  if (d->bindless) {
    u32 ow = ek_render_texture_word(r, tg->ao.v, true);
    EK_MEM_COPY(&cu.fog[3], &ow, sizeof(ow));
  }
  EK_MEM_COPY(u.data, &cu, sizeof(cu));
  ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
    .colors[0] = { .texture = tg->resolved, .load = EK_GPU_LOAD_DONT_CARE, .store = EK_GPU_STORE_STORE },
    .color_count = 1,
  });
  ek_render3d_bind(r, d, cmd, 0, ek_handle_index(tg->ao.v) + 1u, (ek_gpu_texture_h){0}, tg->normals, tg->pre);
  ek_gpu_set_pipeline(cmd, d->ink_pipeline);
  ek_gpu_bind(cmd, u, (ek_gpu_transient_t){0});
  ek_gpu_draw(cmd, 3, 1, 0, 0);
  ek_gpu_pass_end(cmd);
  r->stats.draws3d++;
}

// Bloom's levels for the scene's image (made the first time a scene asks for bloom); false when one can't be made.
static bool ek_render3d_bloom_targets(ek_render_t *r, ek_render_scene_targets_t *t) {
  if (t->bloom_width == t->width && t->bloom_height == t->height && t->bloom_levels) return true;
  for (u32 k = 0; k < EK_R3D_BLOOM_LEVELS; k++) {
    ek_render_free_texture(r, t->bloom[k]);
    t->bloom[k] = (ek_gpu_texture_h){0};
  }
  t->bloom_width = t->bloom_height = t->bloom_levels = 0;
  u32 w = t->width, h = t->height, levels = 0;
  while (levels < EK_R3D_BLOOM_LEVELS && w >= 4u && h >= 4u) {
    w /= 2u;
    h /= 2u;
    t->bloom[levels] = ek_render_make_texture_format(r, w, h, true, EK_GPU_FORMAT_RGBA16_FLOAT);
    if (!t->bloom[levels].v) return false;
    levels++;
  }
  if (!levels) return false;
  t->bloom_width = t->width;
  t->bloom_height = t->height;
  t->bloom_levels = levels;
  return true;
}

// One of bloom's passes: src (w x h) drawn over the whole of dst by pipeline, add: keep what dst has (the up passes
// add to it). The uniform's header only: src's texel size, then threshold, strength and whether src is the image.
static void ek_render3d_bloom_pass(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, ek_gpu_pipeline_h pipeline, ek_gpu_texture_h src,
                                   u32 w, u32 h, ek_gpu_texture_h dst, bool add, f32 threshold, f32 strength, bool first) {
  ek_gpu_transient_t u = ek_gpu_transient_alloc(cmd, sizeof(ek_render_scene_uniform_t));
  if (!u.data) return;
  ek_render_scene_uniform_t cu = {0};
  cu.viewport[0] = (f32)w;
  cu.viewport[1] = (f32)h;
  cu.viewport[2] = 1.0f / (f32)w;
  cu.viewport[3] = 1.0f / (f32)h;
  cu.camera[0] = threshold;
  cu.camera[1] = strength;
  cu.camera[2] = first ? 1.0f : 0.0f;
  if (d->bindless) {
    u32 word = ek_render_texture_word(r, src.v, true);
    EK_MEM_COPY(&cu.atlas[3], &word, sizeof(word));
  }
  EK_MEM_COPY(u.data, &cu, sizeof(cu));
  ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
    .colors[0] = { .texture = dst, .load = add ? EK_GPU_LOAD_LOAD : EK_GPU_LOAD_DONT_CARE, .store = EK_GPU_STORE_STORE },
    .color_count = 1,
  });
  ek_render3d_bind(r, d, cmd, 0, 0, (ek_gpu_texture_h){0}, (ek_gpu_texture_h){0}, src);
  ek_gpu_set_pipeline(cmd, pipeline);
  ek_gpu_bind(cmd, u, (ek_gpu_transient_t){0});
  ek_gpu_draw(cmd, 3, 1, 0, 0);
  ek_gpu_pass_end(cmd);
  r->stats.draws3d++;
}

// Bloom (ek_render_scene_desc_t.bloom): what is brighter than the threshold, blurred wider and wider down the chain
// (13 taps a level, Jimenez's "next generation post processing" filter; the first level weighs each tap's group by
// 1 / (1 + luma) so lone bright pixels don't flicker), then added back up level by level with a 3x3 tent, and the
// sum added into the image before it is tonemapped.
static void ek_render3d_bloom(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, const ek_render_scene_t *s, ek_render_scene_targets_t *tg) {
  if (!ek_render3d_bloom_targets(r, tg)) return;
  f32 exposure = s->desc.exposure > 0.0f ? s->desc.exposure : 1.0f;
  f32 threshold = (s->desc.bloom_threshold > 0.0f ? s->desc.bloom_threshold : 1.0f) / exposure;
  u32 n = tg->bloom_levels, ws[EK_R3D_BLOOM_LEVELS + 1], hs[EK_R3D_BLOOM_LEVELS + 1];
  ws[0] = tg->width;
  hs[0] = tg->height;
  for (u32 k = 0; k < n; k++) { // as ek_render3d_bloom_targets made them: level k is ws[k + 1] x hs[k + 1]
    ws[k + 1] = ws[k] / 2u;
    hs[k + 1] = hs[k] / 2u;
  }
  ek_gpu_texture_h src = tg->resolved;
  for (u32 k = 0; k < n; k++) {
    ek_render3d_bloom_pass(r, d, cmd, d->bloom_down_pipeline, src, ws[k], hs[k], tg->bloom[k], false, threshold, 1.0f, k == 0);
    src = tg->bloom[k];
  }
  for (u32 k = n - 1; k > 0; k--) {
    ek_render3d_bloom_pass(r, d, cmd, d->bloom_up_pipeline, tg->bloom[k], ws[k + 1], hs[k + 1], tg->bloom[k - 1], true, 0.0f, 1.0f, false);
  }
  ek_render3d_bloom_pass(r, d, cmd, d->bloom_up_pipeline, tg->bloom[0], ws[1], hs[1], tg->resolved, true, 0.0f, s->desc.bloom / (f32)n, false);
}

static bool ek_render3d_shadow_target(ek_render_t *r, ek_render_scene_targets_t *t, u32 w, u32 h) {
  if (t->shadow_width == w && t->shadow_height >= h && t->shadow.v) return true; // a taller atlas from before serves
  ek_render3d_texture(r->gpu, &t->shadow, (ek_gpu_texture_desc_t){ .width = w, .height = h, .format = EK_GPU_FORMAT_DEPTH32_FLOAT });
  t->shadow_width = t->shadow.v ? w : 0u;
  t->shadow_height = t->shadow.v ? h : 0u;
  return t->shadow.v != 0;
}

// A cascade's light box: around the bounding sphere of the camera's view
// between two distances ahead, its centre snapped to whole texels (in the
// light's space) so the shadows don't shimmer as the camera moves.
static void ek_render3d_cascade_fit(ek_render_scene_t *s, ek_render_shadow_view_t *v, f32 from, f32 to, u32 size) {
  ek_mat4_t inv = ek_mat4_invert(s->view_proj);
  ek_mat4_t inv_view = ek_mat4_invert_affine(s->desc.view);
  ek_vec3_t forward = ek_vec3_normalize(ek_mat4_transform_dir(inv_view, (ek_vec3_t){ 0, 0, -1 }));
  // The depths (reverse-Z) of the slice's ends.
  f32 d0 = ek_clampf(ek_mat4_project_point(s->view_proj, ek_vec3_mad(s->camera, forward, EK_MAX(from, 1e-4f))).z, 0.0f, 1.0f);
  f32 d1 = ek_clampf(ek_mat4_project_point(s->view_proj, ek_vec3_mad(s->camera, forward, to)).z, 0.0f, 1.0f);
  ek_vec3_t corners[8];
  ek_vec3_t centre = { 0, 0, 0 };
  for (u32 i = 0; i < 8; i++) {
    ek_vec3_t ndc = { (i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? d1 : d0 };
    corners[i] = ek_mat4_project_point(inv, ndc);
    centre = ek_vec3_add(centre, ek_vec3_scale(corners[i], 0.125f));
  }
  f32 radius = 0.0f;
  for (u32 i = 0; i < 8; i++) radius = EK_MAX(radius, ek_vec3_distance(centre, corners[i]));
  radius = EK_MAX(radius, 0.01f);
  // Stabilise the radius so float rounding as the camera turns never shifts texel size.
  radius = ek_ceilf(radius * 16.0f) / 16.0f;
  ek_vec3_t dir = s->sun_dir;
  ek_vec3_t up = ek_absf(dir.y) > 0.99f ? (ek_vec3_t){ 0, 0, 1 } : (ek_vec3_t){ 0, 1, 0 };
  ek_mat4_t light_view = ek_mat4_look_at((ek_vec3_t){ 0, 0, 0 }, dir, up);
  ek_vec3_t c = ek_mat4_transform_point(light_view, centre);
  f32 texel = 2.0f * radius / (f32)size;
  c.x = ek_floorf(c.x / texel) * texel;
  c.y = ek_floorf(c.y / texel) * texel;
  // Casters between the light and the box still shadow it: reach back 4 radii.
  f32 back = 4.0f * radius + 20.0f;
  ek_mat4_t proj = ek_mat4_ortho(c.x - radius, c.x + radius, c.y - radius, c.y + radius, -(c.z + radius + back), -(c.z - radius));
  v->vp = ek_mat4_mul(proj, light_view);
  v->frustum = ek_frustum_from_mat4(v->vp);
  v->texel = texel;
  v->perspective = false;
}

// Cascade ends between the near plane and the shadow distance: halfway
// between even and logarithmic steps (the practical split scheme).
static void ek_render3d_splits(ek_render_scene_t *s, f32 z_near, f32 distance) {
  for (u32 i = 0; i < s->cascades; i++) {
    f32 t = (f32)(i + 1u) / (f32)s->cascades;
    f32 lin = z_near + (distance - z_near) * t, log = z_near * ek_powf(distance / z_near, t);
    s->splits[i] = 0.25f * lin + 0.75f * log;
  }
}

// The atlas: cascades in a 2-wide grid of size-texel tiles on top, local
// tiles (half that) four to a row below. Returns its height (its width is 2 size).
static u32 ek_render3d_pack(ek_render_scene_t *s, u32 size) {
  u32 y = 0;
  for (u32 i = 0; i < s->cascades; i++) {
    s->views[i].x = (i & 1u) * size;
    s->views[i].y = (i / 2u) * size;
    s->views[i].size = size;
  }
  y = (s->cascades + 1u) / 2u * size;
  u32 tile = size / 2u;
  for (u32 i = s->cascades, k = 0; i < s->view_count; i++, k++) {
    s->views[i].x = (k % 4u) * tile;
    s->views[i].y = y + (k / 4u) * tile;
    s->views[i].size = tile;
  }
  u32 locals = s->view_count - s->cascades;
  return y + (locals + 3u) / 4u * tile;
}

// Sorting into draws, in ek_render3d_prepare_wide: lane 0 sets the work up in
// ek_render3d_prepare; then every lane builds keys for its share of the
// packets, the keys are sorted (wide), each lane finds where runs start in its
// share of the sorted keys, lane 0 makes the runs (one transient block each
// for the camera's and the shadows' instances), and every lane copies its
// share of instances in. Small frames do it all on lane 0.
_Static_assert(EK_RENDER_MAX_SCENES <= 8u && EK_R3D_MAX_VIEWS <= 32u, "scene and view indices fit their key fields");
#define EK_R3D_NARROW 8192u // packets below which lane 0 prepares alone (waking lanes costs more)
#define EK_R3D_RUN_ALIGN (EK_GPU_TRANSIENT_ALIGN / 16u) // instances: a run's start is 256-byte aligned (80 * 16 = 1280)

// A run's instance count rounded up to the alignment.
static u64 ek_render3d_run_slots(u64 count) {
  return (count + EK_R3D_RUN_ALIGN - 1u) / EK_R3D_RUN_ALIGN * EK_R3D_RUN_ALIGN;
}

static ek_range_t ek_render3d_range(u64 count, u32 lane, u32 lanes) {
  u64 share = count / lanes, extra = count % lanes;
  u64 min = lane * share + EK_MIN((u64)lane, extra);
  return (ek_range_t){ .min = min, .max = min + share + (lane < extra ? 1u : 0u) };
}

static const ek_render_packet_t *ek_render3d_keyed(const ek_render3d_work_t *w, u64 key) {
  return w->by_place[key & (EK_R3D_MAX_PACKETS - 1u)];
}

// Keys for packets [range): the camera's at w->tmp + range.min, the shadows'
// at w->shadow_tmp + range.min * cap. Main: scene | blended 1 | (opaque:
// material | mesh | depth 16; blended: far-first depth 16 | material | mesh)
// | place 22. Shadows: scene | view | mesh | place 22 (a packet once per view
// it touches). Material, mesh and view are as wide as the frame's biggest (at
// most 10, 12 and 5 bits; wider indices are cut, which only costs runs), the
// scene (3 bits) right above: the sort's first pass splits on the top bits
// that vary, and fixed-width fields left those mostly zero.
static void ek_render3d_keys(ek_render3d_t *d, ek_render3d_share_t *sh, ek_range_t range) {
  ek_render3d_work_t *w = &d->work;
  u64 *out = w->tmp + range.min, *out_s = w->shadow_tmp + range.min * w->cap;
  u64 n = 0, ns = 0, meshes = 0, or_m = 0, and_m = ~(u64)0, or_s = 0, and_s = ~(u64)0;
  u8 trans_scenes = 0;
  u32 mb = w->material_bits, hb = w->mesh_bits, vb = w->view_bits;
  u64 mat_mask = ((u64)1 << mb) - 1u, mesh_mask = ((u64)1 << hb) - 1u;
  for (u64 g = range.min; g < range.max; g++) {
    const ek_render_packet_t *p = w->by_place[g];
    if ((p->kind & EK_R3D_KIND_MASK) != EK_R3D_KIND_MESH) continue;
    const ek_render_scene_t *s = &d->scenes[p->scene];
    if (s->rank == UINT32_MAX || !d->meshes[p->inst.mesh].handle) continue; // no target, or the mesh destroyed since
    meshes++;
    u32 mflags = d->materials[p->inst.material].flags;
    bool transparent = (mflags & (EK_R3D_MATERIAL_BLEND | EK_R3D_MATERIAL_TRANSMISSIVE)) != 0;
    u64 mesh = p->inst.mesh & mesh_mask;
    // Bindless: draws batch across materials, so sort by cull state (1 bit) instead of material index.
    u64 group = d->bindless ? ((mflags & EK_R3D_MATERIAL_DOUBLE_SIDED) ? 1u : 0u) : (p->inst.material & mat_mask);
    if (p->kind & EK_R3D_VISIBLE) {
      if (mflags & EK_R3D_MATERIAL_TRANSMISSIVE) trans_scenes |= (u8)(1u << p->scene);
      u64 fields = transparent ? (u64)1 << (16u + mb + hb) | (u64)(u16)~p->depth << (mb + hb) | group << hb | mesh
                               : group << (hb + 16u) | mesh << 16 | p->depth;
      u64 key = ((u64)p->scene << (17u + mb + hb) | fields) << EK_R3D_PAYLOAD_BITS | g;
      out[n++] = key;
      or_m |= key;
      and_m &= key;
    }
    if (s->shadows && !(p->inst.flags & EK_RENDER_MESH_NO_SHADOW) &&
        !(mflags & (EK_R3D_MATERIAL_UNLIT | EK_R3D_MATERIAL_BLEND | EK_R3D_MATERIAL_TRANSMISSIVE))) {
      ek_vec3_t c = { p->sphere[0], p->sphere[1], p->sphere[2] };
      for (u32 v = 0; v < s->view_count; v++) {
        const ek_render_shadow_view_t *sv = &s->views[v];
        if (sv->perspective) { // a local light: within its reach first (cheap, and rules most out)
          f32 dx = c.x - sv->reach[0], dy = c.y - sv->reach[1], dz = c.z - sv->reach[2], rr = sv->reach[3] + p->sphere[3];
          if (dx * dx + dy * dy + dz * dz > rr * rr) continue;
        }
        if (!ek_frustum_sphere(&sv->frustum, c, p->sphere[3])) continue;
        u64 key = ((u64)p->scene << (vb + hb) | (u64)v << hb | mesh) << EK_R3D_PAYLOAD_BITS | g;
        out_s[ns++] = key;
        or_s |= key;
        and_s &= key;
      }
    }
  }
  *sh = (ek_render3d_share_t){ .n = n, .n_shadow = ns, .meshes = meshes, .or_main = or_m, .and_main = and_m,
                               .or_shadow = or_s, .and_shadow = and_s, .trans_scenes = trans_scenes };
}

// The bits that order keys: where they differ, above the payload.
static void ek_render3d_sort_bits(u64 keys_or, u64 keys_and, u32 *lo, u32 *hi) {
  u64 payload = ((u64)1 << EK_R3D_PAYLOAD_BITS) - 1u;
  ek_sort_bits(keys_or & ~payload, keys_and & ~payload, lo, hi);
}

// A shadow key's view.
static u32 ek_render3d_key_view(const ek_render3d_work_t *w, u64 key) {
  return (u32)(key >> (EK_R3D_PAYLOAD_BITS + w->mesh_bits)) & ((1u << w->view_bits) - 1u);
}

static u32 ek_render3d_pipeline_key(u32 mflags) {
  u32 blended = (mflags & (EK_R3D_MATERIAL_BLEND | EK_R3D_MATERIAL_TRANSMISSIVE)) ? 1u : 0u;
  u32 cull = (mflags & EK_R3D_MATERIAL_DOUBLE_SIDED) ? 1u : 0u;
  return blended * 2u + cull;
}

// Does sorted key b start a new run after a?
static bool ek_render3d_breaks(const ek_render3d_t *d, u64 ka, u64 kb, bool shadow) {
  const ek_render3d_work_t *w = &d->work;
  const ek_render_packet_t *a = ek_render3d_keyed(w, ka), *b = ek_render3d_keyed(w, kb);
  if (a->scene != b->scene || a->inst.mesh != b->inst.mesh) return true;
  if (shadow) return ek_render3d_key_view(w, ka) != ek_render3d_key_view(w, kb);
  if (d->bindless) {
    return ek_render3d_pipeline_key(d->materials[a->inst.material].flags) != ek_render3d_pipeline_key(d->materials[b->inst.material].flags);
  }
  return a->inst.material != b->inst.material || a->inst.flags >> EK_R3D_TEXTURE_SHIFT != b->inst.flags >> EK_R3D_TEXTURE_SHIFT;
}

// Run starts among sorted keys [range), written at out + range.min.
static u64 ek_render3d_starts(const ek_render3d_t *d, const u64 *keys, ek_range_t range, bool shadow, u64 *out) {
  u64 c = 0;
  for (u64 k = range.min; k < range.max; k++) {
    if (k == 0 || ek_render3d_breaks(d, keys[k - 1u], keys[k], shadow)) out[range.min + c++] = k;
  }
  return c;
}

// Lane 0: the runs from every lane's starts (split at EK_R3D_RUN_MAX), and
// one block of frame memory for their instances.
static void ek_render3d_make_runs(ek_render_t *r, ek_render3d_t *d, u32 lanes, bool shadow) {
  ek_render3d_work_t *w = &d->work;
  const u64 *keys = shadow ? w->shadow_keys : w->keys, *starts = shadow ? w->shadow_tmp : w->tmp;
  u64 n = shadow ? w->n_shadow : w->n;
  u32 first_run = d->run_count;
  u64 slots = 0;
  for (u32 l = 0; l < lanes; l++) {
    ek_range_t range = ek_render3d_range(n, l, lanes);
    u64 count = shadow ? w->share[l].starts_shadow : w->share[l].starts;
    for (u64 i = 0; i < count; i++) {
      u64 at = starts[range.min + i];
      // Its end: the next start (this lane's next, or a later lane's first), or the last key.
      u64 end = n;
      if (i + 1u < count) {
        end = starts[range.min + i + 1u];
      } else {
        for (u32 m = l + 1u; m < lanes; m++) {
          u64 mc = shadow ? w->share[m].starts_shadow : w->share[m].starts;
          if (mc) {
            end = starts[ek_render3d_range(n, m, lanes).min];
            break;
          }
        }
      }
      const ek_render_packet_t *p = ek_render3d_keyed(w, keys[at]);
      u32 scene = p->scene, mesh = p->inst.mesh, material = p->inst.material;
      u32 view = shadow ? ek_render3d_key_view(w, keys[at]) : 0u;
      u32 texture = shadow ? 0u : p->inst.flags >> EK_R3D_TEXTURE_SHIFT;
      const ek_render_material_slot_t *ms = &d->materials[material];
      u32 pipeline = shadow ? 0u : ek_render3d_pipeline_key(ms->flags);
      while (at < end) {
        u32 count_run = (u32)EK_MIN(end - at, (u64)EK_R3D_RUN_MAX);
        ek_render_scene_t *s = &d->scenes[scene];
        if (shadow) {
          if (!s->shadow_count) s->shadow_first = d->run_count;
          s->shadow_count++;
        } else {
          if (!s->runs_count) s->runs_first = d->run_count;
          s->runs_count++;
        }
        d->runs[d->run_count++] = (ek_render_run_t){
          .view = view, .mesh = mesh, .material = material, .texture = texture, .pipeline = pipeline,
          .count = count_run, .first = at, .slot = slots,
        };
        slots += ek_render3d_run_slots(count_run);
        at += count_run;
      }
    }
  }
  ek_gpu_transient_t block = ek_gpu_transient_alloc(r->cmd, EK_MAX(slots, 1u) * sizeof(ek_render_instance_t));
  if (!block.data) { // frame memory full (logged): these runs don't draw
    for (u32 i = 0; i < d->scene_count; i++) {
      if (shadow) d->scenes[i].shadow_count = 0;
      else d->scenes[i].runs_count = 0;
    }
    d->run_count = first_run;
    return;
  }
  for (u32 i = first_run; i < d->run_count; i++) {
    ek_render_run_t *run = &d->runs[i];
    u64 bytes = run->slot * sizeof(ek_render_instance_t);
    run->instances = (ek_gpu_transient_t){ .data = (u8 *)block.data + bytes, .offset = block.offset + bytes,
                                           .size = (u64)run->count * sizeof(ek_render_instance_t) };
    if (!shadow) r->stats.meshes_drawn += run->count;
  }
  if (shadow) w->shadow_runs = (ek_render3d_runs_t){ first_run, d->run_count };
  else w->main_runs = (ek_render3d_runs_t){ first_run, d->run_count };
}

// Copies sorted keys [range)'s instances into their runs.
static void ek_render3d_gather(ek_render_t *r, ek_render3d_t *d, ek_render3d_runs_t runs, const u64 *keys, ek_range_t range) {
  if (range.min >= range.max || runs.first == runs.end) return;
  const ek_render3d_work_t *w = &d->work;
  // The run holding range.min: the last whose first is at or before it.
  u32 lo = runs.first, hi = runs.end;
  while (hi - lo > 1u) {
    u32 mid = lo + (hi - lo) / 2u;
    if (d->runs[mid].first <= range.min) lo = mid;
    else hi = mid;
  }
  u32 i = lo;
  const ek_render_run_t *run = &d->runs[i];
  ek_render_instance_t *out = run->instances.data;
  u32 vertex_first = d->meshes[run->mesh].vertex_first; // the shader adds it to SV_VertexID (ek_gpu_draw_indexed)
  for (u64 k = range.min; k < range.max; k++) {
    while (k >= run->first + run->count) {
      if (++i == runs.end) return;
      run = &d->runs[i];
      out = run->instances.data;
      vertex_first = d->meshes[run->mesh].vertex_first;
    }
    ek_render_instance_t *o = &out[k - run->first];
    *o = ek_render3d_keyed(w, keys[k])->inst;
    o->mesh = vertex_first;
    // The shader's flags: bit 31 and the word of a texture overriding the base colour's (bindless; the word stays
    // under bit 23: 64 samplers), bit 30 casts no shadow (ink's contact shadows skip it).
    u32 shader_flags = o->flags & EK_RENDER_MESH_NO_SHADOW ? 0x40000000u : 0u;
    u32 ov = o->flags >> EK_R3D_TEXTURE_SHIFT;
    if (d->bindless && ov) {
      u32 h = r->attrs[ov - 1u].handle;
      if (h) shader_flags |= 0x80000000u | ek_render_texture_word(r, h, false);
    }
    o->flags = shader_flags;
  }
}

// Every lane when w->wide (lanes = the lane count), or lane 0 alone (lanes 1).
static void ek_render3d_sort_work(ek_render_t *r, ek_render3d_t *d, u32 lane, u32 lanes) {
  ek_render3d_work_t *w = &d->work;
  bool wide = lanes > 1u;
  ek_render3d_keys(d, &w->share[lane], ek_render3d_range(w->total, lane, lanes));
  if (wide) ek_lane_sync();
  // Each lane moves its keys next to the lanes' before it.
  u64 n = 0, ns = 0, at = 0, at_s = 0, or_m = 0, and_m = ~(u64)0, or_s = 0, and_s = ~(u64)0;
  u8 trans_scenes = 0;
  for (u32 l = 0; l < lanes; l++) {
    const ek_render3d_share_t *sh = &w->share[l];
    if (l == lane) at = n, at_s = ns;
    n += sh->n;
    ns += sh->n_shadow;
    if (sh->n) or_m |= sh->or_main, and_m &= sh->and_main;
    if (sh->n_shadow) or_s |= sh->or_shadow, and_s &= sh->and_shadow;
    trans_scenes |= sh->trans_scenes;
  }
  ek_range_t mine = ek_render3d_range(w->total, lane, lanes);
  EK_MEM_COPY(w->keys + at, w->tmp + mine.min, w->share[lane].n * sizeof(u64));
  EK_MEM_COPY(w->shadow_keys + at_s, w->shadow_tmp + mine.min * w->cap, w->share[lane].n_shadow * sizeof(u64));
  if (lane == 0) {
    w->n = n;
    w->n_shadow = ns;
    u64 meshes = 0;
    for (u32 l = 0; l < lanes; l++) meshes += w->share[l].meshes;
    r->stats.meshes = meshes;
    for (u32 s = 0; s < d->scene_count; s++) d->scenes[s].has_transmission = (trans_scenes & (1u << s)) != 0;
  }
  if (wide) ek_lane_sync();
  u32 lo, hi, lo_s, hi_s;
  ek_render3d_sort_bits(or_m, and_m, &lo, &hi);
  ek_render3d_sort_bits(or_s, and_s, &lo_s, &hi_s);
  if (wide) {
    ek_sort_u64_wide(w->keys, NULL, w->tmp, NULL, n, lo, hi, r->hist);
    ek_sort_u64_wide(w->shadow_keys, NULL, w->shadow_tmp, NULL, ns, lo_s, hi_s, r->hist);
  } else {
    ek_sort_u64(w->keys, NULL, w->tmp, NULL, n, lo, hi);
    ek_sort_u64(w->shadow_keys, NULL, w->shadow_tmp, NULL, ns, lo_s, hi_s);
  }
  if (wide) ek_lane_sync(); // (the wide sort ends with one; tmp is free again everywhere)
  // Run starts, into the tmp arrays (free after the sort).
  w->share[lane].starts = ek_render3d_starts(d, w->keys, ek_render3d_range(n, lane, lanes), false, w->tmp);
  w->share[lane].starts_shadow = ek_render3d_starts(d, w->shadow_keys, ek_render3d_range(ns, lane, lanes), true, w->shadow_tmp);
  if (wide) ek_lane_sync();
  if (lane == 0) {
    d->runs = EK_PUSH_ARRAY_NO_ZERO(d->frame, ek_render_run_t, n + ns + 1u);
    r->stats.meshes_drawn = 0;
    ek_render3d_make_runs(r, d, lanes, false);
    ek_render3d_make_runs(r, d, lanes, true);
  }
  if (wide) ek_lane_sync();
  ek_render3d_gather(r, d, w->main_runs, w->keys, ek_render3d_range(n, lane, lanes));
  ek_render3d_gather(r, d, w->shadow_runs, w->shadow_keys, ek_render3d_range(ns, lane, lanes));
}

// Every lane, after the frame's narrow start (ek_render_frame): the wide part
// of prepare when lane 0 asked for it.
static void ek_render3d_prepare_wide(ek_render_t *r, ek_render3d_t *d) {
  if (!d || !d->work.wide) return;
  u64 t0 = ek_lane_idx() == 0 ? ek_platform_time_ns() : 0;
  ek_render3d_sort_work(r, d, ek_lane_idx(), r->lane_count);
  ek_lane_sync(); // every instance copied before lane 0 records
  if (ek_lane_idx() == 0) {
    d->work.wide = false;
    d->prepared = true;
    r->stats.prepare3d_ns += ek_platform_time_ns() - t0;
  }
}

static u32 ek_render3d_raw_word(ek_gpu_t *gpu, ek_gpu_texture_h tex, ek_gpu_sampler_h smp) {
  return ek_gpu_texture_index(gpu, tex) | ek_gpu_sampler_index(gpu, smp) << 16;
}

static u32 ek_render3d_mat_word(ek_render_t *r, ek_render3d_t *d, ek_gpu_texture_h tex, bool is_normal) {
  if (!tex.v || r->attrs[ek_handle_index(tex.v)].handle != tex.v) tex = is_normal ? d->flat_normal : r->white;
  return ek_render_texture_word(r, tex.v, false);
}

// The scene's fog (ek_scene_shared.bento's fog): its density and falloff, its colour, and the sun it glows towards (the
// shadowing directional light, else the first directional one).
static void ek_render3d_fog(ek_render_t *r, const ek_render_scene_t *s, ek_render_scene_uniform_t *u) {
  const ek_render_scene_desc_t *desc = &s->desc;
  if (desc->fog <= 0.0f) return;
  f32 height = desc->fog_height > 0.0f ? desc->fog_height : 30.0f;
  f32 glow = ek_clampf(desc->fog_sun, 0.0f, 1.0f);
  u->fog[0] = desc->fog;
  u->fog[1] = 1.0f / height;
  u->fog[2] = desc->fog_base;
  u->fog[3] = 0.0f;
  if (!ek_render3d_color_zero(desc->fog_color)) {
    ek_render3d_linear(r, desc->fog_color, 1.0f, u->fog_color);
    u->fog_color[3] = 1.0f;
  }
  u->fog_sun[3] = desc->fog_max > 0.0f ? ek_clampf(desc->fog_max, 0.0f, 1.0f) : 1.0f;
  s32 sun = s->sun;
  for (u32 l = 0; sun < 0 && l < s->light_count; l++) {
    u32 kind;
    EK_MEM_COPY(&kind, &s->lights[l].l1[3], 4);
    if (kind == EK_RENDER_LIGHT_DIRECTIONAL) sun = (s32)l;
  }
  if (sun >= 0 && glow > 0.0f) {
    const ek_render_light_record_t *rec = &s->lights[sun];
    // Towards the sun; a forward lobe (g = 0.75) scaled so the glow is about the sun's light times glow / 8 off-axis.
    for (u32 k = 0; k < 3; k++) {
      u->fog_sun[k] = -rec->l1[k];
      u->fog_light[k] = rec->l2[k] * glow * 0.08f;
    }
    u->fog[3] = 0.75f;
  }
}

// Lane 0, in ek_render_frame once the targets are known and before any pass.
static void ek_render3d_prepare(ek_render_t *r, ek_render3d_t *d) {
  if (!d || !d->ok || !d->scene_count || !r->cmd) return;
  u64 t0 = ek_platform_time_ns();
  ek_arena_clear(d->frame);
  d->run_count = 0;

  // Materials (with fresh bindless texture words on Vulkan).
  u64 mat_bytes = (u64)d->material_high * sizeof(ek_render_material_record_t);
  ek_gpu_transient_t mats = ek_gpu_transient_alloc(r->cmd, mat_bytes);
  if (!mats.data) return;
  ek_render_material_record_t *mat_out = mats.data;
  for (u32 i = 0; i < d->material_high; i++) {
    ek_render_material_record_t rec = d->materials[i].record;
    if (d->bindless) {
      const ek_gpu_texture_h *t = d->materials[i].textures;
      rec.tex[0] = ek_render3d_mat_word(r, d, t[EK_R3D_TEX_BASE], false);
      rec.tex[1] = ek_render3d_mat_word(r, d, t[EK_R3D_TEX_METAL_ROUGH], false);
      rec.tex[2] = ek_render3d_mat_word(r, d, t[EK_R3D_TEX_NORMAL], true);
      rec.tex[3] = ek_render3d_mat_word(r, d, t[EK_R3D_TEX_OCCLUSION], false);
      rec.tex2[0] = ek_render3d_mat_word(r, d, t[EK_R3D_TEX_EMISSIVE], false);
      rec.tex2[1] = ek_render3d_mat_word(r, d, t[EK_R3D_TEX_TRANSMISSION], false);
    }
    mat_out[i] = rec;
  }
  d->materials_first = (u32)(mats.offset / 16u);

  // The packets in program order: each lane's are in order already; merge.
  u64 total = 0;
  for (u32 l = 0; l < r->lane_count; l++) total += d->lanes[l].count;
  r->stats.meshes = 0;
  if (total > EK_R3D_MAX_PACKETS) {
    EK_LOG(EK_LOG_WARN, "render", "{} 3D draws: past {} a frame, the rest are dropped", sp_fmt_uint(total),
           sp_fmt_uint(EK_R3D_MAX_PACKETS));
    total = EK_R3D_MAX_PACKETS;
  }
  ek_render3d_work_t *w = &d->work;
  w->by_place = EK_PUSH_ARRAY_NO_ZERO(d->frame, const ek_render_packet_t *, total + 1u);
  u64 *line_places = EK_PUSH_ARRAY_NO_ZERO(d->frame, u64, total + 1u); // the lines' places, in order
  u64 line_total = 0;
  u32 materials_or = 0, meshes_or = 0; // the widths key fields need
  {
    const ek_render_packets_t *chunk[EK_LANE_MAX];
    u32 at[EK_LANE_MAX];
    for (u32 l = 0; l < r->lane_count; l++) {
      chunk[l] = d->lanes[l].first;
      at[l] = 0;
    }
    u64 placed = 0;
    while (placed < total) {
      u32 best = EK_LANE_MAX;
      for (u32 l = 0; l < r->lane_count; l++) {
        while (chunk[l] && at[l] == chunk[l]->count) {
          chunk[l] = chunk[l]->next;
          at[l] = 0;
        }
        if (chunk[l] && (best == EK_LANE_MAX || chunk[l]->items[at[l]].order < chunk[best]->items[at[best]].order)) best = l;
      }
      if (best == EK_LANE_MAX) break;
      // The whole stretch with this order: one lane ran it.
      u64 order = chunk[best]->items[at[best]].order;
      while (placed < total && chunk[best] && chunk[best]->items[at[best]].order == order) {
        const ek_render_packet_t *p = &chunk[best]->items[at[best]++];
        u32 kind = p->kind & EK_R3D_KIND_MASK;
        if (kind == EK_R3D_KIND_LINE) d->scenes[p->scene].lines++;
        if (kind == EK_R3D_KIND_LINE_TOP) d->scenes[p->scene].lines_top++;
        if (kind != EK_R3D_KIND_MESH) line_places[line_total++] = placed;
        else materials_or |= p->inst.material, meshes_or |= p->inst.mesh;
        w->by_place[placed++] = p;
        if (at[best] == chunk[best]->count) {
          chunk[best] = chunk[best]->next;
          at[best] = 0;
        }
      }
    }
    total = placed;
  }

  // Per scene: targets, shadow box, lights, line counts.
  for (u32 i = 0; i < d->scene_count; i++) {
    ek_render_scene_t *s = &d->scenes[i];
    s->rank = s->failed ? UINT32_MAX : r->view_rank[s->view];
    u32 size = s->desc.shadow_size ? EK_CLAMP(s->desc.shadow_size, 128u, 4096u) : 1024u;
    s->shadows = s->view_count > 0 && s->rank != UINT32_MAX;
    if (!s->shadows) continue;
    f32 distance = s->desc.shadow_distance > 0.0f ? s->desc.shadow_distance : 40.0f;
    if (s->cascades) {
      // The near plane: the depth-1 point's distance along forward.
      ek_mat4_t inv_view = ek_mat4_invert_affine(s->desc.view);
      ek_vec3_t forward = ek_vec3_normalize(ek_mat4_transform_dir(inv_view, (ek_vec3_t){ 0, 0, -1 }));
      ek_vec3_t near_point = ek_mat4_project_point(ek_mat4_invert(s->view_proj), (ek_vec3_t){ 0, 0, 1 });
      f32 z_near = EK_MAX(ek_vec3_dot(ek_vec3_sub(near_point, s->camera), forward), 1e-3f);
      ek_render3d_splits(s, z_near, EK_MAX(distance, z_near * 2.0f));
      for (u32 c = 0; c < s->cascades; c++) {
        ek_render3d_cascade_fit(s, &s->views[c], c ? s->splits[c - 1] : z_near, s->splits[c], size);
      }
    }
    u32 height = ek_render3d_pack(s, size);
    if (!ek_render3d_shadow_target(r, &d->targets[i], 2u * size, height)) s->shadows = false;
  }

  // Lines and uniforms, per scene.
  for (u32 i = 0; i < d->scene_count; i++) {
    ek_render_scene_t *s = &d->scenes[i];
    if (s->rank == UINT32_MAX) continue;
    u64 line_count = (u64)s->lines + s->lines_top;
    ek_gpu_transient_t lines = ek_gpu_transient_alloc(r->cmd, EK_MAX(line_count, 1u) * 32u);
    s->uniform = ek_gpu_transient_alloc(r->cmd, EK_R3D_SCENE_BYTES);
    s->lines_uniform = ek_gpu_transient_alloc(r->cmd, sizeof(ek_render_scene_uniform_t));
    const ek_render_environment_t *env = ek_render3d_environment(d, s);
    f32 (*table)[4] = s->uniform.data ? (f32(*)[4])((u8 *)s->uniform.data + sizeof(ek_render_scene_uniform_t)) : NULL;
    if (env && table) {
      f32 *o = table[EK_R3D_DATA_ENV];
      for (u32 k = 0; k < 9; k++) o[k * 4u] = env->sh[k][0], o[k * 4u + 1u] = env->sh[k][1], o[k * 4u + 2u] = env->sh[k][2], o[k * 4u + 3u] = 0.0f;
      ek_mat4_t inv = ek_mat4_invert(s->view_proj);
      for (u32 row = 0; row < 4; row++) {
        for (u32 col = 0; col < 4; col++) o[36u + row * 4u + col] = inv.m[col][row];
      }
      f32 top = (f32)(env->levels - 1u);
      o[52] = s->desc.environment_intensity > 0.0f ? s->desc.environment_intensity : 1.0f;
      o[53] = top;
      o[54] = ek_clampf(s->desc.sky_blur, 0.0f, 1.0f) * top;
      o[55] = 1.0f / (f32)env->height; // level 0's texel in v: lookups keep half a texel from the poles
      EK_MEM_COPY(o + 56, env->sun, sizeof(env->sun));
    }
    bool views_ok = table != NULL;
    for (u32 v = 0; v < s->view_count && s->shadows; v++) {
      s->views[v].uniform = ek_gpu_transient_alloc(r->cmd, sizeof(ek_render_scene_uniform_t));
      views_ok = views_ok && s->views[v].uniform.data;
    }
    if (!views_ok) s->shadows = false;
    if (!lines.data || !table || !s->lines_uniform.data) {
      s->rank = UINT32_MAX;
      continue;
    }
    u32 uniform_lights = EK_MIN(s->light_count, EK_R3D_UNIFORM_LIGHTS);
    EK_MEM_COPY(table[EK_R3D_DATA_LIGHTS], s->lights, (u64)uniform_lights * sizeof(ek_render_light_record_t));
    u32 extra_first = 0;
    if (s->light_count > EK_R3D_UNIFORM_LIGHTS) {
      u32 extra_count = s->light_count - EK_R3D_UNIFORM_LIGHTS;
      ek_gpu_transient_t extra = ek_gpu_transient_alloc(r->cmd, (u64)extra_count * sizeof(ek_render_light_record_t));
      if (extra.data) {
        EK_MEM_COPY(extra.data, s->lights + EK_R3D_UNIFORM_LIGHTS, (u64)extra_count * sizeof(ek_render_light_record_t));
        extra_first = (u32)(extra.offset / 16u);
      } else {
        s->light_count = EK_R3D_UNIFORM_LIGHTS;
      }
    }
    // Lines in program order: depth-tested first, then those on top.
    f32 *lt = lines.data, *top = (f32 *)lines.data + (u64)s->lines * 8u;
    for (u64 g = 0; g < line_total && line_count; g++) {
      const ek_render_packet_t *p = w->by_place[line_places[g]];
      u32 kind = p->kind & EK_R3D_KIND_MASK;
      if (p->scene != i) continue;
      f32 *o = kind == EK_R3D_KIND_LINE ? lt : top;
      EK_MEM_COPY(o, p->inst.r0, 16);
      EK_MEM_COPY(o + 4, p->inst.r1, 16);
      if (kind == EK_R3D_KIND_LINE) lt += 8;
      else top += 8;
    }
    ek_color_t sky_c = s->desc.ambient_sky, ground_c = s->desc.ambient_ground;
    bool default_ambient = ek_render3d_color_zero(sky_c) && ek_render3d_color_zero(ground_c);
    f32 sky[3] = { 0.30f, 0.34f, 0.42f }, ground[3] = { 0.10f, 0.08f, 0.06f };
    if (!default_ambient) {
      ek_render3d_linear(r, sky_c, 1.0f, sky);
      ek_render3d_linear(r, ground_c, 1.0f, ground);
    }
    const ek_render_scene_targets_t *tg = &d->targets[i];
    ek_mat4_t inv_view = ek_mat4_invert_affine(s->desc.view);
    ek_vec3_t forward = ek_vec3_normalize(ek_mat4_transform_dir(inv_view, (ek_vec3_t){ 0, 0, -1 }));
    f32 last = s->cascades ? s->splits[s->cascades - 1u] : 0.0f;
    u32 env_word = d->bindless ? (env ? ek_render3d_raw_word(r->gpu, env->texture, d->environment_sampler)
                                      : ek_render_texture_word(r, r->white.v, false))
                               : 0u;
    u32 shadow_word = d->bindless && s->shadows ? ek_render3d_raw_word(r->gpu, tg->shadow, d->shadow_sampler) : 0u;
    u32 backdrop_word = d->bindless ? ek_render_texture_word(r, r->white.v, true) : 0u;
    ek_render_scene_uniform_t u = {
      .view_proj = s->view_proj,
      .camera = { s->camera.x, s->camera.y, s->camera.z, s->desc.exposure > 0.0f ? s->desc.exposure : 1.0f },
      .forward = { forward.x, forward.y, forward.z, last * 0.9f },
      .sky = { sky[0], sky[1], sky[2], 0.0f },
      .ground = { ground[0], ground[1], ground[2], 0.0f },
      .viewport = { (f32)s->width, (f32)s->height, 1.0f / (f32)s->width, 1.0f / (f32)s->height },
      .atlas = { s->shadows ? 1.0f / (f32)tg->shadow_width : 0.0f, s->shadows ? 1.0f / (f32)tg->shadow_height : 0.0f, last, 0.0f },
      .info = { s->light_count, extra_first, d->materials_first, s->shadows ? EK_R3D_SCENE_SHADOWS : 0u },
      .info2 = { (u32)(lines.offset / 16u), EK_R3D_DATA_VIEWS, s->cascades, env ? EK_R3D_DATA_ENV + 1u : 0u },
    };
    EK_MEM_COPY(&u.sky[3], &env_word, sizeof(env_word));
    EK_MEM_COPY(&u.ground[3], &shadow_word, sizeof(shadow_word));
    ek_render3d_fog(r, s, &u);
    EK_MEM_COPY(&u.atlas[3], &backdrop_word, sizeof(backdrop_word));
    for (u32 c = 0; c < s->cascades; c++) u.splits[c] = s->splits[c];
    for (u32 c = s->cascades; c < EK_R3D_MAX_CASCADES; c++) u.splits[c] = last;
    EK_MEM_COPY(s->uniform.data, &u, sizeof(u));
    EK_MEM_COPY(s->lines_uniform.data, &u, sizeof(u));
    for (u32 v = 0; v < s->view_count && s->shadows; v++) {
      ek_render_shadow_view_t *sv = &s->views[v];
      // Records: the matrix's rows, the tile in atlas uv, then its texel's world size and kind.
      f32 *o = table[EK_R3D_DATA_VIEWS + v * EK_R3D_VIEW_FLOAT4S];
      for (u32 row = 0; row < 4; row++) {
        for (u32 col = 0; col < 4; col++) o[row * 4u + col] = sv->vp.m[col][row];
      }
      f32 rect[4] = { (f32)sv->x * u.atlas[0], (f32)sv->y * u.atlas[1], (f32)sv->size * u.atlas[0], (f32)sv->size * u.atlas[1] };
      // A texel's world size: a sun cascade's view holds it as it is; a perspective view, its width at distance 1.
      // Soft shadows' radius in texels: the cascades', the same world size in each, the filter kept a few texels
      // from the tile's edge (the spiral's widest reach is the radius).
      f32 texel = sv->perspective ? sv->texel / (f32)sv->size : sv->texel;
      f32 soft = !sv->perspective && s->desc.shadow_softness > 0.0f
                   ? ek_clampf(0.5f * s->desc.shadow_softness / texel, 1.0f, (f32)sv->size * 0.05f) : 0.0f;
      f32 info[4] = { texel, sv->perspective ? 1.0f : 0.0f, soft, 0.0f };
      EK_MEM_COPY(o + 16, rect, sizeof(rect));
      EK_MEM_COPY(o + 20, info, sizeof(info));
      ek_render_scene_uniform_t vu = u;
      vu.view_proj = sv->vp;
      EK_MEM_COPY(sv->uniform.data, &vu, sizeof(vu));
    }
  }

  // Sorting into runs: wide when there are many.
  u64 cap = 0;
  for (u32 i = 0; i < d->scene_count; i++) cap = EK_MAX(cap, (u64)d->scenes[i].view_count);
  w->total = total;
  w->cap = cap;
  w->material_bits = d->bindless ? 1u : EK_MIN(materials_or ? 64u - EK_CLZ64(materials_or) : 0u, 10u);
  w->mesh_bits = EK_MIN(meshes_or ? 64u - EK_CLZ64(meshes_or) : 0u, 12u);
  w->view_bits = cap > 1 ? 64u - EK_CLZ64(cap - 1u) : 0u;
  w->keys = EK_PUSH_ARRAY_NO_ZERO(d->frame, u64, total + 1u);
  w->tmp = EK_PUSH_ARRAY_NO_ZERO(d->frame, u64, total + 1u);
  w->shadow_keys = EK_PUSH_ARRAY_NO_ZERO(d->frame, u64, total * cap + 1u);
  w->shadow_tmp = EK_PUSH_ARRAY_NO_ZERO(d->frame, u64, total * cap + 1u);
  for (u32 i = 0; i < d->scene_count; i++) {
    ek_render_scene_t *s = &d->scenes[i];
    s->any = s->rank != UINT32_MAX; // drawn even when empty: its image is cleared
  }
  w->wide = total >= EK_R3D_NARROW && r->lane_count > 1;
  if (!w->wide) {
    ek_render3d_sort_work(r, d, 0, 1);
    d->prepared = true;
  }
  ek_render_splat_prepare(r, d);
  r->stats.prepare3d_ns = ek_platform_time_ns() - t0;
}

// Binds groups 1 and 2 for a material (8-slot mode; in bindless mode binds the arrays once).
static void ek_render3d_bind(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 material, u32 texture, ek_gpu_texture_h shadow,
                             ek_gpu_texture_h environment, ek_gpu_texture_h backdrop) {
  if (d->bindless) {
    ek_gpu_bind_bindless(cmd);
    return;
  }
  ek_gpu_texture_bindings_t b = { .depth = shadow, .depth_sampler = d->shadow_sampler };
  for (u32 s = 0; s < EK_GPU_TEXTURE_SLOTS; s++) {
    if (s == EK_R3D_SLOT_ENVIRONMENT && environment.v) {
      b.textures[s] = environment;
      b.samplers[s] = d->environment_sampler;
      continue;
    }
    if (s == EK_R3D_SLOT_BACKDROP) {
      ek_gpu_texture_h bg = backdrop.v ? backdrop : r->white;
      b.textures[s] = bg;
      b.samplers[s] = r->samplers[EK_GPU_FILTER_LINEAR][EK_GPU_WRAP_CLAMP];
      continue;
    }
    ek_gpu_texture_h tex = {0};
    if (s <= EK_R3D_SLOT_EMISSIVE) tex = d->materials[material].textures[s];
    else if (s == EK_R3D_SLOT_TRANSMISSION) tex = d->materials[material].textures[EK_R3D_TEX_TRANSMISSION];
    if (s == EK_R3D_SLOT_BASE && texture) tex = (ek_gpu_texture_h){ r->attrs[texture - 1u].handle };
    if (!tex.v || r->attrs[ek_handle_index(tex.v)].handle != tex.v) tex = s == EK_R3D_SLOT_NORMAL ? d->flat_normal : r->white;
    b.textures[s] = tex;
    b.samplers[s] = ek_render_sampler(r, tex); // its own filter, wrap and mipmaps
  }
  ek_gpu_bind_textures_pro(cmd, &b);
}

static void ek_render3d_draw_runs(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, ek_gpu_transient_t uniform, u32 first,
                                  u32 count, ek_gpu_texture_h shadow, ek_gpu_texture_h environment, ek_gpu_texture_h backdrop,
                                  u32 samples, bool shadow_pass) {
  u32 mesh = UINT32_MAX, material = UINT32_MAX, texture = UINT32_MAX, pipeline = UINT32_MAX;
  if (!shadow_pass && d->bindless && count) ek_gpu_bind_bindless(cmd);
  for (u32 i = first; i < first + count; i++) {
    const ek_render_run_t *run = &d->runs[i];
    if (!shadow_pass && run->pipeline != pipeline) {
      pipeline = run->pipeline;
      ek_gpu_set_pipeline(cmd, d->mesh_pipelines[samples > 1][pipeline >> 1][pipeline & 1u]);
    }
    if (!shadow_pass && !d->bindless && (run->material != material || run->texture != texture)) {
      material = run->material;
      texture = run->texture;
      ek_render3d_bind(r, d, cmd, material, texture, shadow, environment, backdrop);
    }
    const ek_render_mesh_t *m = &d->meshes[run->mesh];
    if (run->mesh != mesh) {
      mesh = run->mesh;
      ek_gpu_set_index_buffer(cmd, d->mesh_buffer, m->index_at, EK_GPU_INDEX_U32);
    }
    ek_gpu_bind(cmd, uniform, run->instances);
    ek_gpu_draw_indexed(cmd, m->index_count, run->count, 0, 0);
    r->stats.draws3d++;
  }
}

// Lane 0, for target rank t before its 2D pass: its scenes' shadow and HDR passes.
static void ek_render3d_record(ek_render_t *r, ek_render3d_t *d, ek_gpu_cmd_t *cmd, u32 t) {
  if (!d || !d->prepared) return;
  for (u32 i = 0; i < d->scene_count; i++) {
    ek_render_scene_t *s = &d->scenes[i];
    if (s->rank != t || !s->any) continue;
    ek_render_scene_targets_t *tg = &d->targets[i];
    ek_render_splat_compute_scene(r, d, cmd, i); // outside passes: projected and sorted before they draw
    ek_gpu_texture_h shadow = {0};
    if (s->shadows) {
      shadow = tg->shadow;
      ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
        .depth = { .texture = tg->shadow, .load = EK_GPU_LOAD_CLEAR, .store = EK_GPU_STORE_STORE, .clear = 0.0f } });
      bool programs = ek_render_p3d_casts(d, i);
      if (s->shadow_count || programs) {
        // A view at a time: its tile, its uniform; the mesh runs (sorted by view), then scene programs.
        u32 at = s->shadow_first, end = s->shadow_first + s->shadow_count;
        for (u32 v = 0; v < s->view_count; v++) {
          u32 stop = at;
          while (stop < end && d->runs[stop].view == v) stop++;
          if (stop == at && !programs) continue;
          const ek_render_shadow_view_t *sv = &s->views[v];
          ek_gpu_set_viewport(cmd, (s32)sv->x, (s32)sv->y, sv->size, sv->size);
          ek_gpu_set_scissor(cmd, (s32)sv->x, (s32)sv->y, sv->size, sv->size);
          if (stop > at) {
            ek_gpu_set_pipeline(cmd, d->shadow_pipeline);
            ek_render3d_draw_runs(r, d, cmd, sv->uniform, at, stop - at, shadow, (ek_gpu_texture_h){0}, (ek_gpu_texture_h){0}, 1, true);
          }
          if (programs) ek_render_p3d_draw_shadow(r, d, cmd, i, v);
          at = stop;
        }
      }
      ek_gpu_pass_end(cmd);
    }
    bool trans = s->has_transmission;
    if (trans && !tg->backdrop.v) {
      tg->backdrop = ek_render_make_texture_format(r, tg->width, tg->height, true, EK_GPU_FORMAT_RGBA16_FLOAT);
      if (!tg->backdrop.v) trans = false;
    }
    if (trans && d->bindless) {
      u32 bw = ek_render_texture_word(r, tg->backdrop.v, true);
      ek_render_scene_uniform_t *su = s->uniform.data;
      EK_MEM_COPY(&su->atlas[3], &bw, sizeof(bw));
    }
    // Runs sort opaque first.
    u32 opaque = 0;
    while (opaque < s->runs_count && !(d->runs[s->runs_first + opaque].pipeline >> 1)) opaque++;
    // Ink: the opaque meshes' normals and view depth first; the passes below then make the image in pre, and the
    // ink pass writes it into resolved (where bloom and the composite read it).
    bool ink = (s->desc.outline > 0.0f || (s->desc.contact_shadows > 0.0f && s->sun >= 0) || s->desc.occlusion > 0.0f) &&
               d->ink_pipeline.v && ek_render3d_ink_targets(r, tg);
    if (ink || (s->desc.depth && ek_render3d_ink_targets(r, tg))) {
      ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
        .colors[0] = { .texture = tg->normals, .load = EK_GPU_LOAD_CLEAR, .store = EK_GPU_STORE_STORE },
        .color_count = 1,
        .depth = { .texture = tg->normals_depth, .load = EK_GPU_LOAD_CLEAR, .store = EK_GPU_STORE_DONT_CARE, .clear = 0.0f },
      });
      ek_render3d_bind(r, d, cmd, 0, 0, shadow, (ek_gpu_texture_h){0}, (ek_gpu_texture_h){0});
      ek_gpu_set_pipeline(cmd, d->normals_pipeline);
      ek_render3d_draw_runs(r, d, cmd, s->uniform, s->runs_first, opaque, shadow, (ek_gpu_texture_h){0}, (ek_gpu_texture_h){0}, 1, true);
      ek_gpu_pass_end(cmd);
    }
    ek_gpu_texture_h image = ink ? tg->pre : tg->resolved;           // where the scene's image is made
    ek_gpu_texture_h target = s->samples > 1 ? tg->color : image;    // what the passes draw into
    // With MSAA and see-through glass, the opaque pass resolves straight into the backdrop the glass refracts (the
    // transparent pass resolves the final image): no copy pass. Without MSAA the image is the colour target, copied.
    ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
      .colors[0] = { .texture = target, .load = EK_GPU_LOAD_CLEAR,
                     .store = trans || s->samples <= 1 ? EK_GPU_STORE_STORE : EK_GPU_STORE_DONT_CARE,
                     .resolve = s->samples <= 1 ? (ek_gpu_texture_h){0} : trans ? tg->backdrop : image },
      .color_count = 1,
      .depth = { .texture = tg->depth, .load = EK_GPU_LOAD_CLEAR,
                 .store = trans ? EK_GPU_STORE_STORE : EK_GPU_STORE_DONT_CARE, .clear = 0.0f },
    });
    const ek_render_environment_t *env = ek_render3d_environment(d, s);
    ek_gpu_texture_h env_texture = env ? env->texture : (ek_gpu_texture_h){0};
    ek_gpu_texture_h backdrop = {0};
    // Opaque runs, then the sky behind them (a full-screen triangle at the far plane, shaded only where
    // nothing is), then the blended/transmissive runs over both.
    ek_render3d_draw_runs(r, d, cmd, s->uniform, s->runs_first, opaque, shadow, env_texture, backdrop, s->samples, false);
    ek_render_p3d_draw_scene(r, d, cmd, i, shadow, env_texture);
    if (env && s->desc.sky) {
      ek_render3d_bind(r, d, cmd, 0, 0, shadow, env_texture, backdrop);
      ek_gpu_set_pipeline(cmd, d->sky_pipelines[s->samples > 1]);
      ek_gpu_bind(cmd, s->uniform, (ek_gpu_transient_t){0});
      ek_gpu_draw(cmd, 3, 1, 0, 0);
      r->stats.draws3d++;
    }
    ek_render_splat_draw_scene(r, d, cmd, i); // over the opaque image, under glass (which refracts them)
    if (trans) {
      // Snapshot the opaque + sky image into tg->backdrop so see-through glass can refract it.
      ek_gpu_pass_end(cmd);
      ek_gpu_transient_t copy_u = s->samples > 1 ? (ek_gpu_transient_t){0}
                                                 : ek_gpu_transient_alloc(cmd, sizeof(ek_render_scene_uniform_t));
      if (s->samples > 1) {
        backdrop = tg->backdrop; // resolved there
      } else if (copy_u.data) {
        ek_render_scene_uniform_t cu = {0};
        if (d->bindless) {
          u32 rw = ek_render_texture_word(r, image.v, true);
          EK_MEM_COPY(&cu.atlas[3], &rw, sizeof(rw));
        }
        EK_MEM_COPY(copy_u.data, &cu, sizeof(cu));
        ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
          .colors[0] = { .texture = tg->backdrop, .load = EK_GPU_LOAD_DONT_CARE, .store = EK_GPU_STORE_STORE },
          .color_count = 1,
        });
        ek_render3d_bind(r, d, cmd, 0, 0, shadow, env_texture, image);
        ek_gpu_set_pipeline(cmd, d->copy_pipeline);
        ek_gpu_bind(cmd, copy_u, (ek_gpu_transient_t){0});
        ek_gpu_draw(cmd, 3, 1, 0, 0);
        ek_gpu_pass_end(cmd);
        backdrop = tg->backdrop;
      }
      ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
        .colors[0] = { .texture = target, .load = EK_GPU_LOAD_LOAD,
                       .store = s->samples > 1 ? EK_GPU_STORE_DONT_CARE : EK_GPU_STORE_STORE,
                       .resolve = s->samples > 1 ? image : (ek_gpu_texture_h){0} },
        .color_count = 1,
        .depth = { .texture = tg->depth, .load = EK_GPU_LOAD_LOAD, .store = EK_GPU_STORE_DONT_CARE },
      });
    }
    ek_render3d_draw_runs(r, d, cmd, s->uniform, s->runs_first + opaque, s->runs_count - opaque, shadow, env_texture, backdrop,
                          s->samples, false);
    if (s->lines || s->lines_top) {
      ek_render3d_bind(r, d, cmd, 0, 0, shadow, env_texture, backdrop);
      ek_render_scene_uniform_t *lu = s->lines_uniform.data;
      if (s->lines) {
        ek_gpu_set_pipeline(cmd, d->line_pipelines[s->samples > 1][0]);
        ek_gpu_bind(cmd, s->lines_uniform, (ek_gpu_transient_t){0});
        ek_gpu_draw(cmd, s->lines * 6u, 1, 0, 0);
      }
      if (s->lines_top) {
        // The on-top lines follow the others in frame memory: a uniform whose base points at them.
        ek_gpu_transient_t top = ek_gpu_transient_alloc(cmd, sizeof(ek_render_scene_uniform_t));
        if (top.data) {
          ek_render_scene_uniform_t u = *lu;
          u.info2[0] += s->lines * 2u;
          EK_MEM_COPY(top.data, &u, sizeof(u));
          ek_gpu_set_pipeline(cmd, d->line_pipelines[s->samples > 1][1]);
          ek_gpu_bind(cmd, top, (ek_gpu_transient_t){0});
          ek_gpu_draw(cmd, s->lines_top * 6u, 1, 0, 0);
        }
      }
      r->stats.draws3d += (s->lines ? 1u : 0u) + (s->lines_top ? 1u : 0u);
    }
    ek_gpu_pass_end(cmd);
    if (ink) ek_render3d_ink(r, d, cmd, s, tg);
    if (s->desc.bloom > 0.0f) ek_render3d_bloom(r, d, cmd, s, tg);
  }
}
