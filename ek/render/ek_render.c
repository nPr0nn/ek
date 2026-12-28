// The renderer: see ek_render.h.
//
// Recording, on any lane while the game runs: a draw writes its 64-byte
// sprite straight into the frame's GPU memory, in chunks its lane owns, and
// a 16-byte side record (state, texture, depth) beside it in normal memory.
// Sprites never move after that: the GPU finds them through a list of 4-byte
// indices in draw order, so ordering a frame means writing indices.
//
// A frame, every lane:
//
//   lane 0   order the lanes' segments (stretches of draws with one
//            ek_lane_order), give each draw its place in call order, find
//            the targets, allocate the index list                  | sync
//   wide     call order: when every draw shares view, layer and depth
//            (tracked while recording), each lane batches its own
//            segments where they land.
//            sorted: a key per draw | sync, a stable radix sort (call order
//            breaks ties), then each lane batches a share of the result.
//            Under EK_RENDER_NARROW draws lane 0 does all of it alone:
//            syncs cost more than the work.                         | sync
//   wide     each lane empties its recording
//   lane 0   the window's image, a pass per target from the lanes' batch
//            lists in order, submit
//
// Batching: neighbours that share target, camera, blend and clip rectangle
// share a draw call, with up to EK_GPU_TEXTURE_SLOTS textures between them.
// A texture takes slot (handle index mod 8), so a batch's set of textures is
// the same whichever lane built it, and a texture whose slot is taken by
// another starts a new batch. The index's top 3 bits tell the shader which
// slot to sample.

#define EK_RENDER_CHUNK 1024u // draws a chunk, and sprites a block of frame memory
#define EK_RENDER_LIST 256u   // segments, states or batches per list chunk
#define EK_RENDER_LANE_ARENA EK_MB(128)
#define EK_RENDER_BATCH_ARENA EK_MB(64)
#define EK_RENDER_KEEP_ARENA EK_MB(64)
#define EK_RENDER_FRAME_ARENA EK_GB(1)
#define EK_RENDER_MAX_VIEWS 256u
#define EK_RENDER_MAX_TARGETS 64u
#define EK_RENDER_VIEW_STACK 16u
#define EK_RENDER_BATCH 65536u  // indices per draw call: 256 KB of the 1 MB storage binding
#define EK_RENDER_NARROW 16384u // frames with fewer draws order and batch on lane 0 alone
#define EK_RENDER_SLOT_SHIFT 29u // index list entries: slot | texture slot << 29
#define EK_RENDER_MAX_CLASSES 2048u
#define EK_RENDER_CLASS_SHIFT 21u // sort payloads: class << 21 | slot (a block << 10 | the sprite's place in it)
#define EK_RENDER_SLOT_MASK ((1u << EK_RENDER_CLASS_SHIFT) - 1u)
#define EK_RENDER_CLASS_CACHE 64u // per lane, direct-mapped
#define EK_RENDER_FORMAT_WINDOW 0u
#define EK_RENDER_FORMAT_TEXTURE 1u // EK_GPU_FORMAT_RGBA8_SRGB: canvases and render targets

// Must match Sprite in shaders/sprite.slang. 48 bytes: a parallelogram
// (corner 0 and the edges to corners 1 and 3; corner 2 is their sum) with
// uv in 65536ths (65535: 1). Most sprites are this. A quad that isn't a parallelogram,
// uv outside 0..1 (repeating textures) and Slug's em coordinates set
// EK_RENDER_WIDE: data then names a second record (ek_render_wide_t) in
// frame memory, outside the ordering, with what doesn't fit.
typedef struct {
  f32 p[2], e1[2], e3[2]; // corner 0, corner 1 - corner 0, corner 3 - corner 0
  u32 uv01, uv23;         // u0 | v0 << 16, u1 | v1 << 16 (65536ths, 65535: 1)
  u32 color;              // ek_color_t's bytes: sRGB, straight alpha (the shader converts)
  u32 kind;               // ek_render_kind_t, | EK_RENDER_WIDE
  u32 data;               // the kind's: a field's outline colour; a wide sprite's second record
  u32 extra;              // a field's effects (ek_render_field_effects)
} ek_render_sprite_t;

#define EK_RENDER_WIDE 0x100u

// The same sprite in less: the GPU reads frame memory over PCIe on a desktop, and a million 48-byte sprites 60 times a
// second is 3 GB/s. Draws repeat: the same part of a texture at the same size, thousands of times. The first one is
// written in full; the next ones name it (look: its place in frame memory, in 16-byte units) and hold only what
// differs. Small: the place and the colour. Spun: the cosine and sine of its angle too, the look being the sprite upright
// (a block has its 1024 small parts, then their angles). Loose: both edges (a size that doesn't repeat, a skewed quad).
typedef struct {
  f32 p[2];
  u32 color;
  u32 look;
} ek_render_small_t;

typedef struct {
  f32 p[2], e1[2], e3[2];
  u32 color;
  u32 look;
} ek_render_loose_t;

// A sprite's form is its size in 16-byte units, or 0: spun, 24 bytes. Blocks of EK_RENDER_CHUNK sprites hold one form; the frame's block
// table gives each block's first unit | form << 30.
#define EK_RENDER_FORM_SPUN 0u
#define EK_RENDER_FORM_SMALL 1u
#define EK_RENDER_FORM_LOOSE 2u
#define EK_RENDER_FORM_FULL 3u
#define EK_RENDER_BLOCKS ((EK_RENDER_SLOT_MASK + 1u) / EK_RENDER_CHUNK) // 2M sprites a frame
#define EK_RENDER_LOOKS 256u // per lane: the looks it remembers, direct-mapped
#define EK_RENDER_RECTS 256u  // per lane: ek_render_texture_rect's and _spun's

typedef struct {
  f32 p2[2]; // corner 2
  f32 uv[4]; // u0 v0 u1 v1, full precision
  u32 data, extra; // the sprite's own (a Slug glyph's offset in the global buffer)
  u32 pad[4];
} ek_render_wide_t;

_Static_assert(sizeof(ek_render_wide_t) == 48, "wide records share the sprites' 48-byte slots");
#define EK_RENDER_WIDE_CHUNK 256u // wide records a lane takes at once
_Static_assert(sizeof(ek_render_sprite_t) == 48 && sizeof(ek_render_loose_t) == 32 && sizeof(ek_render_small_t) == 16, "forms: 16-byte units");
_Static_assert(sizeof(ek_color_t) == 4, "colours pack into a u32");

// Frame memory for blocks (and the index each of their sprites takes) and wide records: what is left after 4 MB for
// uniforms, tables and points. Draws inside assists leave the last of it, and of the blocks, to the others.
#define EK_RENDER_BUDGET ((u32)(EK_GPU_TRANSIENT_BYTES - EK_MB(4)))
#define EK_RENDER_RESERVE_BLOCKS 16u
#define EK_RENDER_RESERVE (EK_RENDER_RESERVE_BLOCKS * EK_RENDER_CHUNK * 52u)

_Static_assert((u64)EK_RENDER_MAX_CLASSES << EK_RENDER_CLASS_SHIFT == 1ull << 32, "class and slot fill a u32");

// Must match Batch in shaders/sprite.slang.
typedef struct {
  f32 m0[4];
  f32 m1[4];
  f32 target_size[2];
  u32 base;
  u32 classes; // bindless: the frame's class table (its first word in frame memory), class -> texture | sampler << 16
  u32 blocks;  // the block table's first word
  u32 pad[3];
} ek_render_batch_uniform_t;

// Draw state as recorded: what a batch must share (and the layer).
typedef struct {
  u32 view;
  s32 layer;
  u32 blend;
  ek_render_clip_t clip;
} ek_render_state_t;

// A lane's current state.
typedef struct {
  ek_render_state_t s;
  f32 depth;
  bool aliased; // shapes with hard edges (ek_render_set_antialias)
  u32 params;   // the program's (ek_render_use_program)
} ek_render_cur_t;

// A state's blend word: the blend in the low byte, the game program's index + 1 above (0: the engine's).
#define EK_RENDER_PROGRAM_SHIFT 8u
#define EK_RENDER_BLEND_MASK 0xFFu

// A draw's class: its state and texture. Draws of one class batch together
// whenever they are neighbours; classes are numbered per frame, as lanes
// meet them (the same pair may get a number on each lane).
typedef struct {
  const ek_render_state_t *state;
  u32 texture; // handle; 0: white
  bool rich;   // some of its draws aren't EK_RENDER_KIND_TEXTURE
} ek_render_class_t;

typedef struct {
  const ek_render_state_t *state;
  u32 texture;
  u32 id;
  u64 stamp; // the frame it was found in
} ek_render_class_slot_t;

// Beside each sprite: what ordering and batching need.
typedef struct {
  u32 cls;
  f32 depth;
  u32 slot; // the sprite: block << 10 | place
} ek_render_side_t;

// The block a lane writes sprites of one form into.
typedef struct {
  u8 *data; // frame memory
  u32 slot; // its first sprite's slot
  u32 unit; // where it starts, in 16-byte units
  u32 count;
} ek_render_block_t;

// What sprites share, and the full sprite that has it (unit 0: none was written yet).
typedef struct {
  u32 key[9]; // edges (zero: any), uv01, uv23, kind, data, extra
  u32 unit;
  u64 stamp; // the frame
} ek_render_look_t;

// The same for ek_render_texture_rect and _spun, before any arithmetic on the rectangles: the look is the sprite
// upright at 0, 0 (unit 0: the size was met once).
typedef struct {
  u32 key[9]; // texture, src, the size drawn, the state's blend word (a program's), its params
  u32 unit;
  u64 stamp;
} ek_render_rect_look_t;

typedef struct ek_render_chunk ek_render_chunk_t;
struct ek_render_chunk {
  ek_render_chunk_t *next;
  u32 count;
  ek_render_side_t side[EK_RENDER_CHUNK];
};

// A stretch of one lane's draws with one ek_lane_order.
typedef struct {
  u64 order;
  u64 first;  // the lane's draw count when it began
  u64 count;
  u64 global; // its first draw's place in the frame's call order
} ek_render_segment_t;

typedef struct ek_render_segs ek_render_segs_t;
struct ek_render_segs {
  ek_render_segs_t *next;
  u32 count;
  ek_render_segment_t items[EK_RENDER_LIST];
};

typedef struct ek_render_states ek_render_states_t;
struct ek_render_states {
  ek_render_states_t *next;
  u32 count;
  ek_render_state_t items[EK_RENDER_LIST];
};

// One draw call's worth: a run of the index list.
typedef struct {
  u64 first; // its first index's place in the list
  u32 count;
  u32 rank;  // its target
  u32 view, blend;
  bool rich; // not only textures: fragment_main
  ek_render_clip_t clip;
  u32 textures[EK_GPU_TEXTURE_SLOTS]; // handles by slot; 0: unused
} ek_render_batch_t;

typedef struct ek_render_batches ek_render_batches_t;
struct ek_render_batches {
  ek_render_batches_t *next;
  u32 count;
  ek_render_batch_t items[EK_RENDER_LIST];
};

// One lane's recording, on its own cache lines so lanes never share one.
typedef struct {
  _Alignas(64) ek_arena_t *arena; // this frame's segments and states
  ek_arena_t *batch_arena;        // this frame's batches
  ek_arena_t *keep;               // chunk headers: kept across frames
  ek_render_chunk_t *first, *last; // this frame's chunks
  ek_render_chunk_t *spare;        // chunks to reuse
  u64 count;
  // Frame memory ran out for this lane: its later draws are dropped (and
  // counted) and the frame draws what fit.
  bool full;        // no frame memory left at all
  bool full_assist; // none left for draws inside assists (the reserve stays for lane 0)
  u64 dropped;
  ek_render_wide_t *wide; // the lane's wide records this frame: wide_count used of a chunk
  u32 wide_count, wide_slot0;
  ek_render_block_t blocks[4]; // by form
  ek_render_look_t *looks;
  ek_render_rect_look_t *rects;
  const ek_render_state_t *sig_state; // what the last draw added to sig_or, depth_min and the others: nothing new while
  f32 sig_depth;                      // both stay
  f32 depth_min, depth_max; // of its draws' depths
  ek_render_segs_t *segs_first, *segs_last;
  ek_render_segment_t *open; // the segment draws go to now
  ek_render_states_t *states_last;
  const ek_render_state_t *state; // the latest recorded state
  bool dirty;                     // the current state differs from it
  ek_render_cur_t task;           // state inside assist items
  u64 sig_or, sig_and;            // of every draw's view, layer and depth: equal means call order
  // The class of the last draw, and recently met classes (in keep: kept
  // across frames, valid while their stamp is the frame's).
  const ek_render_state_t *cls_state;
  u32 cls_texture, cls;
  ek_render_class_slot_t *cls_cache;
  bool cls_full; // a draw found no class number free: the frame is skipped
  ek_render_batches_t *batches_first, *batches_last;
} ek_render_lane_t;

typedef struct {
  ek_gpu_texture_h texture; // 0: the window
  bool clear;
  f32 clear_color[4];
  u32 width, height;
} ek_render_target_t;

// What the renderer knows of each texture, by handle index. handle is the
// live handle: a stale one finds another value there.
typedef struct {
  u32 handle;
  u32 width, height;
  u8 filter, wrap;
  u8 mips;   // 1: a full mip chain (sampled trilinear, anisotropic)
  u8 linear; // data, not colour: RGBA8 unorm, not premultiplied
} ek_render_texture_attr_t;

typedef struct {
  ek_render_batch_t *b;
  u32 cls; // the last draw's
} ek_render_builder_t;

// The 3D renderer (ek_render_mesh.c, a later unity fragment).
struct ek_render3d;

// A state's blend for a 3D scene's image drawn over (ek_render_scene_sprite): batches of their own, drawn with the
// pipeline after the blends', the sprite shader's scene_main (alpha blending). The full-screen draw of a scene then
// doesn't run fragment_main, which is big enough that Intel runs it 8 pixels at a time: 3.7 ms at 2560x1440 on an
// Iris Xe against ~0.5 ms.
#define EK_RENDER_BLEND_SCENE ((u32)EK_RENDER_BLEND_COUNT)
// Batches that hold only textures (most of a game's frame) skip fragment_main too: the sprite shader's texture_main,
// one pipeline per blend after the scene's.
#define EK_RENDER_PLAIN (EK_RENDER_BLEND_SCENE + 1u)
#define EK_RENDER_PIPELINES (EK_RENDER_PLAIN + EK_RENDER_BLEND_COUNT)

// A game's program (ek_render_program_create): its fragment module and a pipeline per blend and format.
typedef struct {
  u32 handle;
  ek_gpu_shader_h shader;
  c8 entry[64];
  u32 entry_len;
  ek_gpu_pipeline_h pipelines[EK_RENDER_BLEND_COUNT][2];
  ek_render_buffer_h buffers[EK_RENDER_PROGRAM_BUFFERS]; // ek_render_program_buffers: bound with its pipeline
} ek_render_program_t;

// A game buffer's GPU buffer (ek_render_program3d.c); 0 when it is gone.
static ek_gpu_buffer_h ek_render_buffer_gpu(ek_render_t *r, ek_render_buffer_h buffer);

struct ek_render {
  ek_gpu_t *gpu;
  struct ek_render3d *r3d;
  ek_gpu_pipeline_h pipelines[EK_RENDER_PIPELINES][2];
  ek_gpu_shader_h sprite_shader; // kept: game programs run after its vertex program
  ek_pool_t program_pool;
  ek_render_program_t programs[EK_RENDER_MAX_PROGRAMS];
  c8 shader_path[64];
  u32 shader_path_len;
  s64 shader_mtime;
  u32 shader_ns;
  u64 shader_size;
  ek_gpu_sampler_h samplers[2][3];     // [filter][wrap]
  ek_gpu_sampler_h mip_samplers[2][3]; // the same, between mip levels, anisotropic
  ek_gpu_texture_h white;
  // Blurs (ek_render_blur): the window drawn offscreen in a frame that has any,
  // and two half-size textures the blur passes go through.
  ek_gpu_texture_h blur_screen, blur_a, blur_b;
  u32 blur_w, blur_h;          // blur_screen's size (the window's)
  u32 blur_hw, blur_hh;        // blur_a/b's half-size dimensions (any target's)
  sp_atomic_u32_t blur_count;  // this frame's
  u8 *frame_base;              // frame memory's address at offset 0 (blur markers read back while recording)
  ek_gpu_buffer_h global; // the shaders' global buffer (Slug glyphs), if made
  ek_render_texture_attr_t attrs[EK_GPU_MAX_TEXTURES];
  u32 lane_count;
  ek_render_lane_t lanes[EK_LANE_MAX];
  f32 srgb_to_linear[256];
  u8 linear_to_srgb[4096];
  f32 clear[4]; // linear, premultiplied

  // The frame being recorded: lane 0's state between assists, the views,
  // the GPU frame (started at ek_render_begin, so draws can write into it).
  bool begun;
  ek_gpu_cmd_t *cmd;
  struct { ek_render_passes_fn_t *fn; void *user; } passes[EK_RENDER_MAX_PASSES]; // extensions', in the order they came
  u32 pass_count;
  u64 begin_ns;
  u64 stamp; // counts frames: class caches compare it
  sp_atomic_u32_t block_count, bytes_used; // EK_RENDER_BUDGET's
  u32 blocks[EK_RENDER_BLOCKS];
  u32 block_table; // its first word this frame
  sp_atomic_u32_t class_count;
  ek_render_class_t classes[EK_RENDER_MAX_CLASSES];
  ek_render_cur_t main;
  ek_render_view_desc_t views[EK_RENDER_MAX_VIEWS];
  u32 view_count;
  u32 view_stack[EK_RENDER_VIEW_STACK];
  u32 view_depth;

  // The canvas: the default target when set.
  ek_gpu_texture_h canvas;
  u32 canvas_width, canvas_height;
  ek_render_canvas_scale_t canvas_scale;
  f32 bars[4];
  ek_render_sprite_t canvas_quad; // the canvas as a sprite
  f32 box[4]; // the last frame's letterbox in the window: x, y, width, height

  // Set by lane 0 between the sync points of ek_render_frame.
  ek_arena_t *frame;
  ek_render_target_t targets[EK_RENDER_MAX_TARGETS];
  u32 target_count, default_target, screen_target;
  u32 view_rank[EK_RENDER_MAX_VIEWS];
  bool ready; // this frame has its memory: draw it
  u64 total;
  bool sorting, narrow;
  // Per class, for ordering and batching: key bits above depth, texture
  // (white for 0) and its slot.
  u64 class_prefix[EK_RENDER_MAX_CLASSES];
  u32 class_texture[EK_RENDER_MAX_CLASSES];
  u8 class_ts[EK_RENDER_MAX_CLASSES];
  // Bindless textures (ek_gpu_bindless): index entries carry their class, and a table in frame memory gives each
  // class's texture and sampler, so texture changes don't end batches.
  bool bindless;
  u32 class_table; // the table's first word this frame

  // The sort: keys differ in bits [lo, hi); packed (hi - lo <= 32) keys
  // carry the payload in their low half, else values do.
  u32 sort_lo, sort_hi;
  bool packed;
  // Keys: group << depth_bits | depth. A group is a (target rank, layer)
  // pair, numbered densely in order among those present; depth is mapped
  // linearly onto depth_bits over the frame's [depth_min, depth_max]. Keys
  // then spread over the bits the sort splits on first: raw layer bits (a
  // HUD on layer 127) or float bits (y in 0..720) put nearly every key in one
  // or two of its buckets, and one lane sorted them alone. depth_bits 0: one
  // depth; depth_raw: a range that isn't finite, sorted by the floats' bits.
  f32 depth_min, depth_max;
  f64 depth_scale;
  u32 depth_bits;
  bool depth_raw;
  u16 class_group[EK_RENDER_MAX_CLASSES];
  u64 group_seen[65536u / 64u]; // groups present this frame (cleared as numbered)
  u16 group_id[65536];          // their dense numbers
  bool was_dropping; // the last frame dropped draws (warn once a streak)
  u32 *indices; // frame memory: the index list, total (+ the canvas's)
  u64 indices_offset;
  // The sorted path's arrays, by draw, kept from frame to frame (grown when
  // short, never cleared: every used entry is written each frame).
  u64 capacity;
  u64 *keys, *tmp_keys;
  u32 *values, *tmp_values;
  ek_sort_hist_t *hist;
  ek_render_stats_t stats; // lane 0's
};

ek_render_stats_t ek_render_stats(ek_render_t *r) {
  return r->stats;
}

// The 3D renderer's part of the frame (ek_render_mesh.c).
static struct ek_render3d *ek_render3d_init(ek_render_t *r, ek_arena_t *arena, ek_platform_t *platform);
static void ek_render3d_shutdown(ek_render_t *r, struct ek_render3d *d);
static void ek_render3d_begin(struct ek_render3d *d);
static void ek_render3d_prepare(ek_render_t *r, struct ek_render3d *d);
static void ek_render3d_prepare_wide(ek_render_t *r, struct ek_render3d *d);
static void ek_render3d_record(ek_render_t *r, struct ek_render3d *d, ek_gpu_cmd_t *cmd, u32 t);
static void ek_render3d_reset(ek_render_t *r, struct ek_render3d *d);
static void ek_render_splat_wide(ek_render_t *r, struct ek_render3d *d);
static bool ek_render_in_assist(u64 order);

static const ek_gpu_blend_t ek_render_gpu_blends[EK_RENDER_BLEND_COUNT] = {
  EK_GPU_BLEND_PREMULTIPLIED, EK_GPU_BLEND_ADDITIVE, EK_GPU_BLEND_MULTIPLY, EK_GPU_BLEND_NONE,
};

static f32 ek_render_srgb_decode(f32 c) {
  return c <= 0.04045f ? c / 12.92f : ek_powf((c + 0.055f) / 1.055f, 2.4f);
}

static f32 ek_render_srgb_encode(f32 l) {
  return l <= 0.0031308f ? l * 12.92f : 1.055f * ek_powf(l, 1.0f / 2.4f) - 0.055f;
}

// sRGB bytes, straight alpha -> linear, premultiplied (clear colours; sprites
// convert in the shader).
static void ek_render_color(const ek_render_t *r, ek_color_t c, f32 out[4]) {
  f32 a = (f32)c.a / 255.0f;
  out[0] = r->srgb_to_linear[c.r] * a;
  out[1] = r->srgb_to_linear[c.g] * a;
  out[2] = r->srgb_to_linear[c.b] * a;
  out[3] = a;
}

static void ek_render_attr_set(ek_render_t *r, ek_gpu_texture_h t, u32 w, u32 h, ek_gpu_filter_t filter) {
  r->attrs[ek_handle_index(t.v)] = (ek_render_texture_attr_t){
    .handle = t.v, .width = w, .height = h, .filter = (u8)filter, .wrap = EK_GPU_WRAP_CLAMP,
  };
}

static ek_gpu_texture_h ek_render_make_texture_format(ek_render_t *r, u32 width, u32 height, bool target,
                                                     ek_gpu_format_t format) {
  ek_gpu_texture_h t = ek_gpu_texture_create(r->gpu, &(ek_gpu_texture_desc_t){
    .width = width,
    .height = height,
    .format = format,
    .usage = target ? EK_GPU_TEXTURE_RENDER_TARGET : 0u,
  });
  if (t.v) ek_render_attr_set(r, t, width, height, EK_GPU_FILTER_LINEAR);
  return t;
}

static ek_gpu_texture_h ek_render_make_texture(ek_render_t *r, u32 width, u32 height, bool target) {
  return ek_render_make_texture_format(r, width, height, target, EK_GPU_FORMAT_RGBA8_SRGB);
}

static void ek_render_free_texture(ek_render_t *r, ek_gpu_texture_h t) {
  if (!t.v) return;
  ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(t.v)];
  if (a->handle == t.v) *a = (ek_render_texture_attr_t){0};
  ek_gpu_texture_destroy(r->gpu, t);
}

static bool ek_render_build_pipelines(ek_render_t *r, ek_gpu_shader_h shader, ek_gpu_pipeline_h out[EK_RENDER_PIPELINES][2]) {
  ek_gpu_format_t formats[2] = { ek_gpu_swapchain_format(r->gpu), EK_GPU_FORMAT_RGBA8_SRGB };
  for (u32 b = 0; b < EK_RENDER_PIPELINES; b++) {
    bool scene = b == EK_RENDER_BLEND_SCENE, plain = b >= EK_RENDER_PLAIN;
    for (u32 f = 0; f < 2; f++) {
      if (f == 1 && formats[1] == formats[0]) {
        out[b][1] = out[b][0];
        continue;
      }
      out[b][f] = ek_gpu_pipeline_create(r->gpu, &(ek_gpu_pipeline_desc_t){
        .vertex = { shader, sp_str_lit("vertex_main") },
        .fragment = { shader, scene ? sp_str_lit("scene_main") : plain ? sp_str_lit("texture_main") : sp_str_lit("fragment_main") },
        .color_formats = { formats[f] },
        .color_count = 1,
        .blend = ek_render_gpu_blends[scene ? EK_RENDER_BLEND_ALPHA : plain ? b - EK_RENDER_PLAIN : b],
        .bindless = r->bindless,
      });
      if (!out[b][f].v) {
        for (u32 db = 0; db <= b; db++) {
          for (u32 df = 0; df < 2; df++) {
            if (df == 1 && out[db][1].v == out[db][0].v) continue;
            ek_gpu_pipeline_destroy(r->gpu, out[db][df]);
          }
        }
        return false;
      }
    }
  }
  return true;
}

static bool ek_render3d_hot_reload_shaders(ek_render_t *r, ek_platform_t *platform);

// ---------------------------------------------------------------------------
// Game programs

static void ek_render_program_free_pipelines(ek_render_t *r, ek_render_program_t *p) {
  for (u32 b = 0; b < EK_RENDER_BLEND_COUNT; b++) {
    if (p->pipelines[b][1].v != p->pipelines[b][0].v) ek_gpu_pipeline_destroy(r->gpu, p->pipelines[b][1]);
    ek_gpu_pipeline_destroy(r->gpu, p->pipelines[b][0]);
    p->pipelines[b][0] = p->pipelines[b][1] = (ek_gpu_pipeline_h){0};
  }
}

// The engine's vertex program, the game's fragment program, every blend and format.
static bool ek_render_program_pipelines(ek_render_t *r, ek_render_program_t *p) {
  ek_gpu_format_t formats[2] = { ek_gpu_swapchain_format(r->gpu), EK_GPU_FORMAT_RGBA8_SRGB };
  sp_str_t entry = { .data = p->entry, .len = p->entry_len };
  for (u32 b = 0; b < EK_RENDER_BLEND_COUNT; b++) {
    for (u32 f = 0; f < 2; f++) {
      if (f == 1 && formats[1] == formats[0]) {
        p->pipelines[b][1] = p->pipelines[b][0];
        continue;
      }
      p->pipelines[b][f] = ek_gpu_pipeline_create(r->gpu, &(ek_gpu_pipeline_desc_t){
        .vertex = { r->sprite_shader, sp_str_lit("vertex_main") },
        .fragment = { p->shader, entry },
        .color_formats = { formats[f] },
        .color_count = 1,
        .blend = ek_render_gpu_blends[b],
        .bindless = r->bindless,
      });
      if (!p->pipelines[b][f].v) {
        ek_render_program_free_pipelines(r, p);
        return false;
      }
    }
  }
  return true;
}

static void ek_render_programs_rebuild(ek_render_t *r) {
  for (u32 i = 0; i < EK_RENDER_MAX_PROGRAMS; i++) {
    ek_render_program_t *p = &r->programs[i];
    if (!p->handle) continue;
    ek_render_program_free_pipelines(r, p);
    if (!ek_render_program_pipelines(r, p)) {
      EK_LOG(EK_LOG_ERROR, "render", "a game program doesn't build with the reloaded sprite program: drawn without it");
    }
  }
}

bool ek_render_bindless(ek_render_t *r) {
  return r->bindless;
}

ek_render_program_h ek_render_program_create(ek_render_t *r, sp_mem_slice_t code, sp_str_t entry) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd && "programs are made on lane 0, outside frames");
  if (!entry.len || entry.len >= sizeof(r->programs[0].entry) || !r->sprite_shader.v) return (ek_render_program_h){0};
  u32 handle = ek_pool_alloc(&r->program_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "render", "more than {} game programs", sp_fmt_uint(EK_RENDER_MAX_PROGRAMS));
    return (ek_render_program_h){0};
  }
  ek_render_program_t *p = &r->programs[ek_handle_index(handle)];
  *p = (ek_render_program_t){ .handle = handle, .entry_len = entry.len };
  EK_MEM_COPY(p->entry, entry.data, entry.len);
  p->shader = ek_gpu_shader_create(r->gpu, &(ek_gpu_shader_desc_t){ .code = code });
  if (!p->shader.v || !ek_render_program_pipelines(r, p)) {
    ek_gpu_shader_destroy(r->gpu, p->shader);
    *p = (ek_render_program_t){0};
    ek_pool_free(&r->program_pool, handle);
    return (ek_render_program_h){0};
  }
  return (ek_render_program_h){ handle };
}

void ek_render_program_destroy(ek_render_t *r, ek_render_program_h program) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd && "programs are destroyed on lane 0, outside frames");
  if (!program.v || !ek_pool_alive(&r->program_pool, program.v)) return;
  ek_render_program_t *p = &r->programs[ek_handle_index(program.v)];
  ek_render_program_free_pipelines(r, p);
  ek_gpu_shader_destroy(r->gpu, p->shader);
  *p = (ek_render_program_t){0};
  ek_pool_free(&r->program_pool, program.v);
}

void ek_render_program_buffers(ek_render_t *r, ek_render_program_h program,
                               const ek_render_buffer_h buffers[EK_RENDER_PROGRAM_BUFFERS]) {
  EK_ASSERT(ek_lane_idx() == 0 && "a program's buffers are set on lane 0");
  if (!program.v || !ek_pool_alive(&r->program_pool, program.v)) return;
  ek_render_program_t *p = &r->programs[ek_handle_index(program.v)];
  for (u32 k = 0; k < EK_RENDER_PROGRAM_BUFFERS; k++) p->buffers[k] = buffers ? buffers[k] : (ek_render_buffer_h){0};
}

static void ek_render_programs_shutdown(ek_render_t *r) {
  for (u32 i = 0; i < EK_RENDER_MAX_PROGRAMS; i++) {
    ek_render_program_t *p = &r->programs[i];
    if (!p->handle) continue;
    ek_render_program_free_pipelines(r, p);
    ek_gpu_shader_destroy(r->gpu, p->shader);
    *p = (ek_render_program_t){0};
  }
  ek_gpu_shader_destroy(r->gpu, r->sprite_shader);
  r->sprite_shader = (ek_gpu_shader_h){0};
}

bool ek_render_hot_reload_shaders(ek_render_t *r, ek_platform_t *platform) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd);
  bool reloaded = false;
  if (r->shader_path_len) {
    sp_str_t path = { .data = r->shader_path, .len = r->shader_path_len };
    ek_temp_t scratch = ek_scratch_begin(NULL);
    ek_file_info_t info = {0};
    if (ek_platform_data_info(platform, scratch.arena, path, &info) == EK_OK && info.size > 0 &&
        (info.modified != r->shader_mtime || info.modified_ns != r->shader_ns || info.size != r->shader_size)) {
      sp_mem_slice_t code = {0};
      if (ek_platform_read_data(platform, scratch.arena, path, &code) == EK_OK && code.len > 0) {
        r->shader_mtime = info.modified;
        r->shader_ns = info.modified_ns;
        r->shader_size = info.size;
        ek_gpu_shader_h shader = ek_gpu_shader_create(r->gpu, &(ek_gpu_shader_desc_t){ .code = code });
        ek_gpu_pipeline_h next[EK_RENDER_PIPELINES][2] = {0};
        if (shader.v && ek_render_build_pipelines(r, shader, next)) {
          for (u32 b = 0; b < EK_RENDER_PIPELINES; b++) {
            if (r->pipelines[b][1].v != r->pipelines[b][0].v) ek_gpu_pipeline_destroy(r->gpu, r->pipelines[b][1]);
            ek_gpu_pipeline_destroy(r->gpu, r->pipelines[b][0]);
            r->pipelines[b][0] = next[b][0];
            r->pipelines[b][1] = next[b][1];
          }
          ek_gpu_shader_destroy(r->gpu, r->sprite_shader);
          r->sprite_shader = shader;
          shader = (ek_gpu_shader_h){0};
          ek_render_programs_rebuild(r); // their vertex program changed
          EK_LOG(EK_LOG_INFO, "render", "reloaded {}", sp_fmt_str(path));
          reloaded = true;
        } else {
          EK_LOG(EK_LOG_ERROR, "render", "failed to reload {} (keeping previous shader)", sp_fmt_str(path));
        }
        if (shader.v) ek_gpu_shader_destroy(r->gpu, shader);
      }
    }
    ek_temp_end(scratch);
  }
  if (ek_render3d_hot_reload_shaders(r, platform)) reloaded = true;
  return reloaded;
}

ek_render_t *ek_render_init(ek_arena_t *arena, ek_platform_t *platform, ek_gpu_t *gpu) {
  ek_temp_t undo = ek_temp_begin(arena);
  ek_render_t *r = EK_PUSH(arena, ek_render_t);
  r->gpu = gpu;
  r->lane_count = ek_lane_count();
  for (u32 i = 0; i < 256; i++) r->srgb_to_linear[i] = ek_render_srgb_decode((f32)i / 255.0f);
  for (u32 i = 0; i < 4096; i++) r->linear_to_srgb[i] = (u8)(ek_render_srgb_encode((f32)i / 4095.0f) * 255.0f + 0.5f);
  ek_render_color(r, EK_BLACK, r->clear);
  ek_render_color(r, EK_BLACK, r->bars);
  r->hist = EK_PUSH(arena, ek_sort_hist_t);
  r->frame = ek_arena_create(EK_RENDER_FRAME_ARENA);
  if (!r->frame) goto fail;
  for (u32 i = 0; i < r->lane_count; i++) {
    ek_render_lane_t *lane = &r->lanes[i];
    lane->arena = ek_arena_create(EK_RENDER_LANE_ARENA);
    lane->batch_arena = ek_arena_create(EK_RENDER_BATCH_ARENA);
    lane->keep = ek_arena_create(EK_RENDER_KEEP_ARENA);
    if (!lane->arena || !lane->batch_arena || !lane->keep) goto fail;
    lane->cls_cache = EK_PUSH_ARRAY(lane->keep, ek_render_class_slot_t, EK_RENDER_CLASS_CACHE);
    lane->looks = EK_PUSH_ARRAY(lane->keep, ek_render_look_t, EK_RENDER_LOOKS);
    lane->rects = EK_PUSH_ARRAY(lane->keep, ek_render_rect_look_t, EK_RENDER_RECTS);
    lane->sig_and = ~(u64)0;
    lane->depth_min = 1e30f;
    lane->depth_max = -1e30f;
  }

  // shortcut: shaders are read from data/shaders/ until the asset system
  // hands out cooked shaders with reflection.
  ek_temp_t scratch = ek_scratch_begin(arena);
  r->bindless = ek_gpu_bindless(gpu);
  sp_str_r path = sp_fmt_buf(r->shader_path, sizeof(r->shader_path), "data/shaders/sprite{}{}",
                             sp_fmt_cstr(r->bindless ? "_bindless" : ""), sp_fmt_str(ek_gpu_shader_extension(gpu)));
  if (!path.err) r->shader_path_len = path.value.len;
  sp_mem_slice_t code = {0};
  ek_err_t err = path.err ? EK_ERR_NOT_FOUND : ek_platform_read_data(platform, scratch.arena, path.value, &code);
  ek_gpu_shader_h shader = {0};
  if (err) {
    EK_LOG(EK_LOG_ERROR, "render", "could not read {}: {}", sp_fmt_str(path.value), sp_fmt_cstr(ek_err_name(err)));
  } else {
    ek_file_info_t info = {0};
    if (ek_platform_data_info(platform, scratch.arena, path.value, &info) == EK_OK) {
      r->shader_mtime = info.modified;
      r->shader_ns = info.modified_ns;
      r->shader_size = info.size;
    }
    shader = ek_gpu_shader_create(gpu, &(ek_gpu_shader_desc_t){ .code = code });
  }
  ek_temp_end(scratch);
  if (!shader.v) goto fail;

  bool ok = ek_render_build_pipelines(r, shader, r->pipelines);
  r->sprite_shader = shader;
  if (!ok) goto fail;
  ek_pool_init(&r->program_pool, arena, EK_RENDER_MAX_PROGRAMS);
  for (u32 f = 0; f < 2; f++) {
    for (u32 w = 0; w < 3; w++) {
      r->samplers[f][w] = ek_gpu_sampler_create(gpu, &(ek_gpu_sampler_desc_t){ .filter = (ek_gpu_filter_t)f, .wrap = (ek_gpu_wrap_t)w });
      r->mip_samplers[f][w] = ek_gpu_sampler_create(gpu, &(ek_gpu_sampler_desc_t){
        .filter = (ek_gpu_filter_t)f, .wrap = (ek_gpu_wrap_t)w, .mipmaps = true, .anisotropy = 8 });
      if (!r->samplers[f][w].v || !r->mip_samplers[f][w].v) goto fail;
    }
  }
  r->white = ek_render_make_texture(r, 1, 1, false);
  u8 white[4] = { 255, 255, 255, 255 };
  if (!r->white.v || !ek_gpu_texture_write(gpu, r->white, 0, 0, 1, 1, white)) goto fail;
  r->view_count = 1;
  r->r3d = ek_render3d_init(r, arena, platform); // failing turns 3D off (logged), not the renderer
  return r;

fail:
  ek_render_shutdown(r);
  ek_temp_end(undo);
  return NULL;
}

void ek_render_shutdown(ek_render_t *r) {
  if (r->cmd) {
    // A frame begun and never rendered: hand the slot back.
    ek_gpu_frame_end(r->gpu, r->cmd);
    r->cmd = NULL;
  }
  ek_render3d_shutdown(r, r->r3d);
  ek_render_programs_shutdown(r);
  for (u32 b = 0; b < EK_RENDER_PIPELINES; b++) {
    if (r->pipelines[b][1].v && r->pipelines[b][1].v != r->pipelines[b][0].v) ek_gpu_pipeline_destroy(r->gpu, r->pipelines[b][1]);
    if (r->pipelines[b][0].v) ek_gpu_pipeline_destroy(r->gpu, r->pipelines[b][0]);
  }
  for (u32 f = 0; f < 2; f++) {
    for (u32 w = 0; w < 3; w++) {
      ek_gpu_sampler_destroy(r->gpu, r->samplers[f][w]);
      ek_gpu_sampler_destroy(r->gpu, r->mip_samplers[f][w]);
    }
  }
  ek_render_free_texture(r, r->white);
  ek_render_free_texture(r, r->canvas);
  ek_render_free_texture(r, r->blur_screen);
  ek_render_free_texture(r, r->blur_a);
  ek_render_free_texture(r, r->blur_b);
  if (r->global.v) ek_gpu_buffer_destroy(r->gpu, r->global);
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    ek_render_lane_t *lane = &r->lanes[i];
    if (lane->arena) ek_arena_destroy(lane->arena);
    if (lane->batch_arena) ek_arena_destroy(lane->batch_arena);
    if (lane->keep) ek_arena_destroy(lane->keep);
  }
  if (r->frame) ek_arena_destroy(r->frame);
  *r = (ek_render_t){0};
}

// ---------------------------------------------------------------------------
// Textures

// sRGB straight alpha -> sRGB-encoded premultiplied, through linear light.
static void ek_render_premultiply(const ek_render_t *r, const u8 *in, u8 *out, u64 texels) {
  for (u64 i = 0; i < texels; i++) {
    const u8 *s = in + i * 4u;
    u8 *d = out + i * 4u;
    u8 a = s[3];
    if (a == 255) {
      EK_MEM_COPY(d, s, 4);
      continue;
    }
    f32 k = (f32)a / 255.0f * 4095.0f;
    for (u32 c = 0; c < 3; c++) d[c] = r->linear_to_srgb[(u32)(r->srgb_to_linear[s[c]] * k + 0.5f)];
    d[3] = a;
  }
}

// The next mip level: each texel the average of the 2x2 below it (clamped at
// odd edges). Colour averages premultiplied in linear light (texels are
// sRGB-encoded premultiplied), data as it is.
static void ek_render_downsample(const ek_render_t *r, const u8 *in, u32 w, u32 h, u8 *out, u32 ow, u32 oh, bool linear) {
  for (u32 y = 0; y < oh; y++) {
    u32 y0 = EK_MIN(y * 2u, h - 1u), y1 = EK_MIN(y * 2u + 1u, h - 1u);
    for (u32 x = 0; x < ow; x++) {
      u32 x0 = EK_MIN(x * 2u, w - 1u), x1 = EK_MIN(x * 2u + 1u, w - 1u);
      const u8 *p[4] = { in + ((u64)y0 * w + x0) * 4u, in + ((u64)y0 * w + x1) * 4u, in + ((u64)y1 * w + x0) * 4u,
                         in + ((u64)y1 * w + x1) * 4u };
      u8 *d = out + ((u64)y * ow + x) * 4u;
      for (u32 c = 0; c < 4; c++) {
        if (linear || c == 3) {
          d[c] = (u8)(((u32)p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2u) / 4u);
        } else {
          f32 l = (r->srgb_to_linear[p[0][c]] + r->srgb_to_linear[p[1][c]] + r->srgb_to_linear[p[2][c]] +
                   r->srgb_to_linear[p[3][c]]) * 0.25f;
          d[c] = r->linear_to_srgb[(u32)(l * 4095.0f + 0.5f)];
        }
      }
    }
  }
}

static bool ek_render_write(ek_render_t *r, ek_gpu_texture_h texture, const u8 *texels) {
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  u32 w = a->width, h = a->height;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u8 *level = (u8 *)texels;
  if (!a->linear) {
    level = ek_arena_push(scratch.arena, (u64)w * h * 4u, 16);
    ek_render_premultiply(r, texels, level, (u64)w * h);
  }
  bool ok = ek_gpu_texture_write(r->gpu, texture, 0, 0, w, h, level);
  u32 levels = a->mips ? ek_gpu_mip_count(w, h) : 1u;
  for (u32 k = 1; k < levels && ok; k++) {
    u32 nw = EK_MAX(w / 2u, 1u), nh = EK_MAX(h / 2u, 1u);
    u8 *next = ek_arena_push(scratch.arena, (u64)nw * nh * 4u, 16);
    ek_render_downsample(r, level, w, h, next, nw, nh, a->linear);
    ok = ek_gpu_texture_write_pro(r->gpu, texture, k, 0, 0, nw, nh, next);
    level = next;
    w = nw;
    h = nh;
  }
  ek_temp_end(scratch);
  return ok;
}

ek_gpu_texture_h ek_render_texture_create(ek_render_t *r, u32 width, u32 height, const u8 *texels, bool render_target) {
  return ek_render_texture_create_pro(r, width, height, texels, render_target ? EK_RENDER_TEXTURE_TARGET : 0u);
}

ek_gpu_texture_h ek_render_texture_create_pro(ek_render_t *r, u32 width, u32 height, const u8 *texels, u32 flags) {
  EK_ASSERT(ek_lane_idx() == 0);
  bool target = (flags & EK_RENDER_TEXTURE_TARGET) != 0, linear = (flags & EK_RENDER_TEXTURE_LINEAR) != 0;
  bool mips = (flags & EK_RENDER_TEXTURE_MIPMAPS) && !target;
  ek_gpu_texture_h t = ek_gpu_texture_create(r->gpu, &(ek_gpu_texture_desc_t){
    .width = width, .height = height, .format = linear ? EK_GPU_FORMAT_RGBA8_UNORM : EK_GPU_FORMAT_RGBA8_SRGB,
    .usage = target ? EK_GPU_TEXTURE_RENDER_TARGET : 0u, .mip_count = mips ? ek_gpu_mip_count(width, height) : 1u });
  if (!t.v) return t;
  ek_render_attr_set(r, t, width, height, EK_GPU_FILTER_LINEAR);
  r->attrs[ek_handle_index(t.v)].mips = mips;
  r->attrs[ek_handle_index(t.v)].linear = linear;
  if (texels && !ek_render_write(r, t, texels)) {
    ek_render_free_texture(r, t);
    return (ek_gpu_texture_h){0};
  }
  return t;
}

bool ek_render_texture_replace(ek_render_t *r, ek_gpu_texture_h dst, u32 width, u32 height, const u8 *texels, u32 flags) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->cmd);
  if (!dst.v || !texels || !width || !height) return false;
  u32 idx = ek_handle_index(dst.v);
  ek_render_texture_attr_t *a = &r->attrs[idx];
  if (a->handle != dst.v) return false;
  bool mips = (flags & EK_RENDER_TEXTURE_MIPMAPS) != 0;
  bool linear = (flags & EK_RENDER_TEXTURE_LINEAR) != 0;
  if (a->width == width && a->height == height && (a->mips != 0) == mips && (a->linear != 0) == linear) {
    return ek_render_write(r, dst, texels);
  }
  ek_gpu_texture_h fresh = ek_render_texture_create_pro(r, width, height, texels, flags);
  if (!fresh.v) return false;
  if (!ek_gpu_texture_replace(r->gpu, dst, fresh)) {
    ek_render_free_texture(r, fresh);
    return false;
  }
  r->attrs[ek_handle_index(fresh.v)] = (ek_render_texture_attr_t){0};
  a->width = width;
  a->height = height;
  a->mips = mips ? 1u : 0u;
  a->linear = linear ? 1u : 0u;
  return true;
}

ek_gpu_sampler_h ek_render_sampler(const ek_render_t *r, ek_gpu_texture_h texture) {
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  return a->mips ? r->mip_samplers[a->filter][a->wrap] : r->samplers[a->filter][a->wrap];
}

bool ek_render_global_create(ek_render_t *r, u64 bytes) {
  EK_ASSERT(ek_lane_idx() == 0 && !r->global.v);
  r->global = ek_gpu_buffer_create(r->gpu, (bytes + 3u) & ~(u64)3u);
  ek_gpu_set_global_buffer(r->gpu, 0, r->global);
  return r->global.v != 0;
}

bool ek_render_global_upload(ek_render_t *r, u64 offset, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!r->cmd || !r->global.v || !size) return false;
  ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, size);
  if (!t.data) return false;
  EK_MEM_COPY(t.data, data, size);
  return ek_gpu_buffer_upload(r->cmd, r->global, offset, t);
}

void ek_render_view_transform(ek_render_t *r, f32 *scale, f32 *rotation) {
  // Views change only on lane 0 outside assists, and assist items start with
  // lane 0's state: lane 0's current view is every lane's.
  const ek_render_view_desc_t *v = &r->views[r->main.s.view];
  *scale = v->has_camera && v->camera.zoom != 0.0f ? v->camera.zoom : 1.0f;
  *rotation = v->has_camera ? v->camera.rotation : 0.0f;
}

ek_gpu_texture_h ek_render_texture_create_raw(ek_render_t *r, u32 width, u32 height, ek_gpu_format_t format) {
  EK_ASSERT(ek_lane_idx() == 0);
  return ek_render_make_texture_format(r, width, height, false, format);
}

bool ek_render_texture_upload(ek_render_t *r, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                              const u8 *pixels, u64 stride, u32 texel_bytes) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!r->cmd || !texture.v || !width || !height) return false;
  u64 row = (u64)width * texel_bytes;
  ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, row * height);
  if (!t.data) return false;
  for (u32 i = 0; i < height; i++) EK_MEM_COPY((u8 *)t.data + i * row, pixels + (u64)i * stride, row);
  return ek_gpu_texture_upload(r->cmd, texture, x, y, width, height, t);
}

bool ek_render_texture_update(ek_render_t *r, ek_gpu_texture_h texture, const u8 *texels) {
  EK_ASSERT(ek_lane_idx() == 0);
  return texture.v && texels && r->attrs[ek_handle_index(texture.v)].handle == texture.v && ek_render_write(r, texture, texels);
}

bool ek_render_texture_update_rect(ek_render_t *r, ek_gpu_texture_h texture, const u8 *texels, u32 x, u32 y, u32 width, u32 height) {
  EK_ASSERT(ek_lane_idx() == 0);
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  if (!texture.v || !texels || a->handle != texture.v) return false;
  if (!width || !height || x >= a->width || y >= a->height || width > a->width - x || height > a->height - y) return false;
  if (a->mips) return !r->cmd && ek_render_write(r, texture, texels); // every level has to follow
  u64 row = (u64)width * 4u;
  // Frame memory while a frame is open; it holds other things too, so a big part goes in strips and may not all fit.
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u8 *line = ek_arena_push_no_zero(scratch.arena, row, 16);
  bool ok = true;
  if (r->cmd) {
    ek_gpu_transient_t t = row * height <= EK_GPU_TRANSIENT_BYTES / 2u ? ek_gpu_transient_alloc(r->cmd, row * height) : (ek_gpu_transient_t){0};
    ok = t.data != NULL;
    for (u32 i = 0; i < height && ok; i++) {
      const u8 *src = texels + ((u64)(y + i) * a->width + x) * 4u;
      if (!a->linear) ek_render_premultiply(r, src, line, width);
      EK_MEM_COPY((u8 *)t.data + i * row, a->linear ? src : line, row);
    }
    ok = ok && ek_gpu_texture_upload(r->cmd, texture, x, y, width, height, t);
  } else {
    u8 *part = ek_arena_push_no_zero(scratch.arena, row * height, 16);
    for (u32 i = 0; i < height; i++) {
      const u8 *src = texels + ((u64)(y + i) * a->width + x) * 4u;
      if (a->linear) EK_MEM_COPY(part + i * row, src, row);
      else ek_render_premultiply(r, src, part + i * row, width);
    }
    ok = ek_gpu_texture_write(r->gpu, texture, x, y, width, height, part);
  }
  ek_temp_end(scratch);
  return ok;
}

u32 ek_render_texture_read(ek_render_t *r, ek_gpu_texture_h texture) {
  EK_ASSERT(ek_lane_idx() == 0);
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  if (texture.v && a->handle != texture.v) return 0;
  u32 ticket = ek_gpu_texture_read(r->gpu, texture);
  return ticket && texture.v && !a->linear ? ticket | EK_RENDER_READ_COLOR : ticket;
}

ek_gpu_read_t ek_render_read_poll(ek_render_t *r, u32 ticket, u32 *width, u32 *height) {
  return ek_gpu_read_poll(r->gpu, ticket & ~EK_RENDER_READ_COLOR, width, height);
}

bool ek_render_read_take(ek_render_t *r, u32 ticket, u8 *rgba) {
  u32 w = 0, h = 0;
  if (ek_render_read_poll(r, ticket, &w, &h) != EK_GPU_READ_READY || !ek_gpu_read_take(r->gpu, ticket & ~EK_RENDER_READ_COLOR, rgba)) return false;
  if (!(ticket & EK_RENDER_READ_COLOR)) return true;
  for (u64 i = 0; i < (u64)w * h; i++) { // textures are premultiplied in linear light: back to straight alpha
    u8 *p = rgba + i * 4u;
    if (p[3] == 255u) continue;
    f32 k = p[3] ? 255.0f / (f32)p[3] : 0.0f;
    for (u32 c = 0; c < 3u; c++) p[c] = ek_srgb_from_linear(ek_srgb_linear[p[c]] * k);
  }
  return true;
}

void ek_render_read_free(ek_render_t *r, u32 ticket) { ek_gpu_read_free(r->gpu, ticket & ~EK_RENDER_READ_COLOR); }

void ek_render_texture_destroy(ek_render_t *r, ek_gpu_texture_h texture) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (texture.v == r->white.v || texture.v == r->canvas.v) return;
  ek_render_free_texture(r, texture);
}

void ek_render_texture_sampling_part(ek_render_t *r, ek_gpu_texture_h texture, s32 filter, s32 wrap) {
  if (!texture.v) return;
  ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  if (a->handle != texture.v) return;
  if (filter >= 0 && filter <= EK_GPU_FILTER_NEAREST) a->filter = (u8)filter;
  if (wrap >= 0 && wrap <= EK_GPU_WRAP_MIRROR) a->wrap = (u8)wrap;
}

void ek_render_texture_size(ek_render_t *r, ek_gpu_texture_h texture, u32 *width, u32 *height) {
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  bool alive = texture.v && a->handle == texture.v;
  *width = alive ? a->width : 0;
  *height = alive ? a->height : 0;
}

// ---------------------------------------------------------------------------
// Canvas

bool ek_render_set_canvas(ek_render_t *r, u32 width, u32 height, ek_render_canvas_scale_t scale, ek_color_t bars) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (bars.a) ek_render_color(r, bars, r->bars); // alpha 0: keep the bars as they are
  r->canvas_scale = scale;
  if (r->canvas.v && (r->canvas_width != width || r->canvas_height != height || !width || !height)) {
    ek_render_free_texture(r, r->canvas);
    r->canvas = (ek_gpu_texture_h){0};
  }
  r->canvas_width = width && height ? width : 0;
  r->canvas_height = width && height ? height : 0;
  if (r->canvas_width && !r->canvas.v) {
    r->canvas = ek_render_make_texture(r, width, height, true);
    if (!r->canvas.v) {
      r->canvas_width = r->canvas_height = 0;
      return false;
    }
  }
  if (r->canvas.v) {
    r->attrs[ek_handle_index(r->canvas.v)].filter = scale == EK_RENDER_CANVAS_INTEGER ? EK_GPU_FILTER_NEAREST : EK_GPU_FILTER_LINEAR;
  }
  return true;
}

void ek_render_canvas_bars(ek_render_t *r, ek_color_t bars) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_render_color(r, bars, r->bars);
}

void ek_render_target_size(ek_render_t *r, u32 window_width, u32 window_height, u32 *width, u32 *height) {
  *width = r->canvas.v ? r->canvas_width : window_width;
  *height = r->canvas.v ? r->canvas_height : window_height;
}

// Where the canvas goes in a window: centred, scaled by the canvas's rule.
static void ek_render_letterbox(ek_render_t *r, u32 ww, u32 wh, f32 box[4]) {
  f32 cw = (f32)r->canvas_width, ch = (f32)r->canvas_height;
  f32 sx = (f32)ww / cw, sy = (f32)wh / ch;
  if (r->canvas_scale != EK_RENDER_CANVAS_STRETCH) {
    f32 s = EK_MIN(sx, sy);
    // Whole steps for pixel art; a window smaller than the canvas scales down smoothly instead.
    if (r->canvas_scale == EK_RENDER_CANVAS_INTEGER && s >= 1.0f) s = (f32)(u32)s;
    sx = sy = s;
  }
  box[2] = cw * sx;
  box[3] = ch * sy;
  // Whole pixels, so integer scaling stays exact.
  box[0] = (f32)(s32)(((f32)ww - box[2]) * 0.5f);
  box[1] = (f32)(s32)(((f32)wh - box[3]) * 0.5f);
}

bool ek_render_canvas_box(ek_render_t *r, u32 window_width, u32 window_height, f32 box[4]) {
  if (!r->canvas.v || !window_width || !window_height) return false;
  ek_render_letterbox(r, window_width, window_height, box);
  return box[2] > 0.0f && box[3] > 0.0f;
}

// ---------------------------------------------------------------------------
// Recording

static bool ek_render_in_assist(u64 order) {
  return (order >> 32) & 1u;
}

// The state this lane's draws use now. A change of ek_lane_order opens a
// segment; an assist item starts from lane 0's state at the assist.
static ek_render_cur_t *ek_render_cur(ek_render_t *r, ek_render_lane_t *lane) {
  u64 order = ek_lane_order();
  bool assist = ek_render_in_assist(order);
  EK_ASSERT((assist || lane == &r->lanes[0]) && "draws on lanes other than 0 run inside ek_lane_assist");
  if (!lane->open || lane->open->order != order) {
    if (!lane->segs_last || lane->segs_last->count == EK_RENDER_LIST) {
      ek_render_segs_t *c = EK_PUSH(lane->arena, ek_render_segs_t);
      if (lane->segs_last) lane->segs_last->next = c;
      else lane->segs_first = c;
      lane->segs_last = c;
    }
    lane->open = &lane->segs_last->items[lane->segs_last->count++];
    *lane->open = (ek_render_segment_t){ .order = order, .first = lane->count };
    if (assist) lane->task = r->main;
    lane->dirty = true;
  }
  return assist ? &lane->task : &r->main;
}

static bool ek_render_rect_eq(ek_rect_t a, ek_rect_t b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static bool ek_render_clip_eq(ek_render_clip_t a, ek_render_clip_t b) {
  return a.on == b.on && (!a.on || ek_render_rect_eq(a.rect, b.rect));
}

static void ek_render_mark(ek_render_lane_t *lane, const ek_render_cur_t *before, const ek_render_cur_t *now) {
  const ek_render_state_t *a = &before->s, *b = &now->s;
  if (a->view != b->view || a->layer != b->layer || a->blend != b->blend || !ek_render_clip_eq(a->clip, b->clip)) {
    lane->dirty = true;
  }
}

static void ek_render_push_state(ek_render_lane_t *lane, const ek_render_cur_t *cur) {
  // The same as the last one (a new segment, a set that changed nothing
  // back): keep it, so its draws keep their class.
  const ek_render_state_t *last = lane->state;
  if (last && last->view == cur->s.view && last->layer == cur->s.layer && last->blend == cur->s.blend &&
      ek_render_clip_eq(last->clip, cur->s.clip)) {
    lane->dirty = false;
    return;
  }
  if (!lane->states_last || lane->states_last->count == EK_RENDER_LIST) {
    ek_render_states_t *c = EK_PUSH(lane->arena, ek_render_states_t);
    if (lane->states_last) lane->states_last->next = c;
    lane->states_last = c;
  }
  ek_render_state_t *s = &lane->states_last->items[lane->states_last->count++];
  *s = cur->s;
  lane->state = s;
  lane->dirty = false;
}

// n slots (48 bytes each) of frame memory: their first slot's number and
// where they are. Transient offsets are 256-aligned and 48 doesn't divide
// 256, so the allocation has 48 bytes of slack to start on a slot boundary.
static void *ek_render_slots(ek_render_t *r, u32 n, u32 *slot0) {
  ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, (u64)n * sizeof(ek_render_sprite_t) + sizeof(ek_render_sprite_t));
  if (!t.data) return NULL;
  u64 first = (t.offset + sizeof(ek_render_sprite_t) - 1u) / sizeof(ek_render_sprite_t);
  *slot0 = (u32)first;
  return (u8 *)t.data + (first * sizeof(ek_render_sprite_t) - t.offset);
}

// Takes bytes from the frame's budget for a block or wide records; false when this lane's draws have no more (until
// the frame ends). Draws inside ek_lane_assist (bulk work: particles, crowds) stop EK_RENDER_RESERVE early, keeping
// room for what lane 0 draws itself, usually last: the HUD survives a flood.
static bool ek_render_take(ek_render_t *r, ek_render_lane_t *lane, u32 bytes) {
  bool assist = ek_render_in_assist(ek_lane_order());
  bool *full = assist ? &lane->full_assist : &lane->full;
  if (*full || lane->full || !r->cmd) return false;
  if (sp_atomic_u32_add(&r->bytes_used, bytes, SP_ATOMIC_RELAXED) + bytes <= EK_RENDER_BUDGET - (assist ? EK_RENDER_RESERVE : 0u)) return true;
  sp_atomic_u32_add(&r->bytes_used, 0u - bytes, SP_ATOMIC_RELAXED); // a failed take doesn't count
  *full = true;
  return false;
}

// The lane's block for a form, with room for a sprite; NULL when the frame has no more.
static ek_render_block_t *ek_render_block(ek_render_t *r, ek_render_lane_t *lane, u32 form) {
  ek_render_block_t *b = &lane->blocks[form];
  if (b->data && b->count < EK_RENDER_CHUNK) return b;
  u32 bytes = EK_RENDER_CHUNK * (form == EK_RENDER_FORM_SPUN ? 24u : form * 16u);
  if (!ek_render_take(r, lane, bytes + EK_RENDER_CHUNK * 4u)) return NULL;
  bool assist = ek_render_in_assist(ek_lane_order());
  u32 id = sp_atomic_u32_add(&r->block_count, 1, SP_ATOMIC_RELAXED);
  if (id >= EK_RENDER_BLOCKS - 1u - (assist ? EK_RENDER_RESERVE_BLOCKS : 0u)) { // the last is the canvas's
    sp_atomic_u32_add(&r->block_count, UINT32_MAX, SP_ATOMIC_RELAXED); // minus one
    *(assist ? &lane->full_assist : &lane->full) = true;
    return NULL;
  }
  ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, bytes);
  if (!t.data) {
    r->blocks[id] = 0;
    lane->full = true; // the transient memory itself: nothing more fits
    return NULL;
  }
  *b = (ek_render_block_t){ .data = t.data, .slot = id * EK_RENDER_CHUNK, .unit = (u32)(t.offset / 16u) };
  r->blocks[id] = b->unit | form << 30;
  return b;
}

static ek_render_chunk_t *ek_render_chunk_new(ek_render_lane_t *lane) {
  ek_render_chunk_t *c = lane->spare;
  if (c) lane->spare = c->next;
  else c = ek_arena_push(lane->keep, sizeof(ek_render_chunk_t), _Alignof(ek_render_chunk_t));
  c->next = NULL;
  c->count = 0;
  if (lane->last) lane->last->next = c;
  else lane->first = c;
  lane->last = c;
  return c;
}

// The number of the lane's current state with this texture: from the last
// draw, the lane's cache, or a new one.
static void ek_render_class_find(ek_render_t *r, ek_render_lane_t *lane, u32 texture) {
  const ek_render_state_t *state = lane->state;
  u32 h = (u32)(((uintptr_t)state >> 4) ^ (texture * 2654435761u)) % EK_RENDER_CLASS_CACHE;
  ek_render_class_slot_t *e = &lane->cls_cache[h];
  if (e->stamp != r->stamp || e->state != state || e->texture != texture) {
    u32 id = sp_atomic_u32_add(&r->class_count, 1, SP_ATOMIC_RELAXED);
    if (id >= EK_RENDER_MAX_CLASSES) {
      lane->cls_full = true;
      id = 0;
    } else {
      r->classes[id] = (ek_render_class_t){ state, texture, false };
    }
    *e = (ek_render_class_slot_t){ .state = state, .texture = texture, .id = id, .stamp = r->stamp };
  }
  lane->cls = e->id;
  lane->cls_state = state;
  lane->cls_texture = texture;
}

bool ek_render_passes_add(ek_render_t *r, ek_render_passes_fn_t *fn, void *user) {
  EK_ASSERT(ek_lane_idx() == 0 && fn);
  if (r->pass_count == EK_RENDER_MAX_PASSES) return false;
  r->passes[r->pass_count].fn = fn;
  r->passes[r->pass_count++].user = user;
  return true;
}

void ek_render_passes_remove(ek_render_t *r, ek_render_passes_fn_t *fn, void *user) {
  EK_ASSERT(ek_lane_idx() == 0);
  u32 kept = 0;
  for (u32 i = 0; i < r->pass_count; i++) {
    if (r->passes[i].fn != fn || r->passes[i].user != user) r->passes[kept++] = r->passes[i];
  }
  r->pass_count = kept;
}

ek_gpu_cmd_t *ek_render_cmd(ek_render_t *r) {
  return r->begun ? r->cmd : NULL;
}

void ek_render_begin(ek_render_t *r) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (r->begun) return; // a second ek_draw_begin in a frame keeps drawing into it
  r->begun = true;
  r->main = (ek_render_cur_t){0};
  r->views[0] = (ek_render_view_desc_t){0};
  r->view_count = 1;
  r->view_depth = 0;
  r->lanes[0].dirty = true;
  sp_atomic_u32_store(&r->block_count, 0, SP_ATOMIC_RELAXED);
  sp_atomic_u32_store(&r->bytes_used, 0, SP_ATOMIC_RELAXED);
  sp_atomic_u32_store(&r->class_count, 0, SP_ATOMIC_RELAXED);
  r->stamp++;
  sp_atomic_u32_store(&r->blur_count, 0, SP_ATOMIC_RELAXED);
  ek_render3d_begin(r->r3d);
  u64 t0 = ek_platform_time_ns();
  r->cmd = ek_gpu_frame_begin(r->gpu);
  if (r->cmd) {
    ek_gpu_transient_t probe = ek_gpu_transient_alloc(r->cmd, 16);
    r->frame_base = probe.data ? (u8 *)probe.data - probe.offset : NULL;
  }
  r->begin_ns = ek_platform_time_ns() - t0;
}

void ek_render_clear(ek_render_t *r, ek_color_t color) {
  ek_render_color(r, color, r->clear);
}

s32 ek_render_set_layer(ek_render_t *r, s32 layer) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane), before = *cur;
  cur->s.layer = EK_CLAMP(layer, -128, 127);
  ek_render_mark(lane, &before, cur);
  return before.s.layer;
}

f32 ek_render_set_depth(ek_render_t *r, f32 depth) {
  ek_render_cur_t *cur = ek_render_cur(r, &r->lanes[ek_lane_idx()]);
  f32 before = cur->depth;
  cur->depth = depth;
  return before;
}

ek_render_blend_t ek_render_set_blend(ek_render_t *r, ek_render_blend_t blend) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane), before = *cur;
  cur->s.blend = (cur->s.blend & ~EK_RENDER_BLEND_MASK) | ((u32)blend < EK_RENDER_BLEND_COUNT ? (u32)blend : 0u);
  ek_render_mark(lane, &before, cur);
  return (ek_render_blend_t)(before.s.blend & EK_RENDER_BLEND_MASK);
}

ek_render_clip_t ek_render_set_clip(ek_render_t *r, ek_render_clip_t clip) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane), before = *cur;
  cur->s.clip = clip.on ? clip : (ek_render_clip_t){0};
  ek_render_mark(lane, &before, cur);
  return before.s.clip;
}

ek_render_program_use_t ek_render_use_program(ek_render_t *r, ek_render_program_use_t use) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane), before = *cur;
  u32 index = use.program.v && ek_pool_alive(&r->program_pool, use.program.v) ? ek_handle_index(use.program.v) + 1u : 0u;
  cur->s.blend = (cur->s.blend & EK_RENDER_BLEND_MASK) | index << EK_RENDER_PROGRAM_SHIFT;
  cur->params = index ? use.params : 0u;
  ek_render_mark(lane, &before, cur);
  u32 was = before.s.blend >> EK_RENDER_PROGRAM_SHIFT;
  return (ek_render_program_use_t){ { was ? r->programs[was - 1u].handle : 0u }, before.params };
}

u32 ek_render_params(ek_render_t *r, const void *data, u32 size) {
  if (!r->cmd || size > EK_RENDER_PARAMS_MAX) return UINT32_MAX;
  ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, EK_MAX(size, 4u));
  if (!t.data) return UINT32_MAX;
  if (size) EK_MEM_COPY(t.data, data, size);
  return (u32)(t.offset / 4u);
}

void ek_render_view_begin(ek_render_t *r, const ek_render_view_desc_t *desc) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  EK_ASSERT(lane == &r->lanes[0] && !ek_render_in_assist(ek_lane_order()) && "views begin on lane 0, outside assists");
  if (r->view_count == EK_RENDER_MAX_VIEWS || r->view_depth == EK_RENDER_VIEW_STACK) {
    EK_LOG(EK_LOG_ERROR, "render", "more than {} views a frame or {} nested", sp_fmt_uint(EK_RENDER_MAX_VIEWS),
           sp_fmt_uint(EK_RENDER_VIEW_STACK));
    r->view_stack[EK_MIN(r->view_depth, EK_RENDER_VIEW_STACK - 1u)] = r->main.s.view;
    r->view_depth = EK_MIN(r->view_depth + 1u, EK_RENDER_VIEW_STACK);
    return;
  }
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  r->views[r->view_count] = *desc;
  r->view_stack[r->view_depth++] = cur->s.view;
  cur->s.view = r->view_count++;
  lane->dirty = true;
}

void ek_render_view_end(ek_render_t *r) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  EK_ASSERT(r->view_depth > 0 && "ek_render_view_end without a begin");
  if (!r->view_depth) return;
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  cur->s.view = r->view_stack[--r->view_depth];
  lane->dirty = true;
}

void ek_render_view_size(ek_render_t *r, u32 window_width, u32 window_height, u32 *width, u32 *height) {
  const ek_render_view_desc_t *v = &r->views[r->main.s.view < r->view_count ? r->main.s.view : 0];
  *width = *height = 0;
  if (v->target.v) ek_render_texture_size(r, v->target, width, height);
  if (*width && *height) return;
  if (v->screen) {
    *width = window_width;
    *height = window_height;
    return;
  }
  ek_render_target_size(r, window_width, window_height, width, height);
}

// How a texture is drawn in the current state: its kind, data and extra.
static void ek_render_textured_kind(ek_render_t *r, ek_gpu_texture_h texture, const ek_render_cur_t *cur, ek_render_sprite_t *s) {
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  bool live = texture.v && a->handle == texture.v;
  if (cur->s.blend >> EK_RENDER_PROGRAM_SHIFT) { // a game's program: its params, and the texture's size
    s->kind = EK_RENDER_KIND_CUSTOM;
    s->data = cur->params;
    s->extra = live ? a->width | a->height << 16 : 1u | 1u << 16;
  } else { // the shader picks a level by the size
    s->kind = EK_RENDER_KIND_TEXTURE;
    s->data = live && a->mips ? a->width | a->height << 16 : 0u;
    s->extra = 0;
  }
}

void ek_render_sprite(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], const f32 uv[4],
                      ek_color_t color) {
  ek_render_sprite_t s;
  ek_render_textured_kind(r, texture, ek_render_cur(r, &r->lanes[ek_lane_idx()]), &s);
  ek_render_sprite_pro(r, texture, corners, uv, color, (ek_render_kind_t)s.kind, s.data, s.extra);
}

// uv in 0..1 into a sprite's words; false: outside.
static bool ek_render_pack_uv(const f32 uv[4], ek_render_sprite_t *s) {
  u32 q[4];
  // v / 65536 (65535: exactly 1): a texel's edge in a power-of-two texture up
  // to 32768 wide is then exact. As v / 65535 an atlas glyph's uv was up to
  // 0.008 texel off, by its place in the atlas, which lanes decide by who
  // gets there first: text differed run to run in its antialiasing.
  for (u32 k = 0; k < 4; k++) {
    if (!(uv[k] >= 0.0f && uv[k] <= 1.0f)) return false;
    q[k] = uv[k] >= 1.0f - 0.5f / 65536.0f ? 65535u : EK_MIN((u32)(uv[k] * 65536.0f + 0.5f), 65534u);
  }
  s->uv01 = q[0] | q[1] << 16;
  s->uv23 = q[2] | q[3] << 16;
  return true;
}

// src (texels) as uv. A negative size flips the same rectangle: src.x, src.y stay its top left.
static void ek_render_src_uv(const ek_render_texture_attr_t *a, ek_rect_t src, f32 uv[4]) {
  f32 w = (f32)a->width, h = (f32)a->height, sw = ek_absf(src.width), sh = ek_absf(src.height);
  f32 u0 = src.x / w, v0 = src.y / h, u1 = (src.x + sw) / w, v1 = (src.y + sh) / h;
  uv[0] = src.width < 0.0f ? u1 : u0;
  uv[1] = src.height < 0.0f ? v1 : v0;
  uv[2] = src.width < 0.0f ? u0 : u1;
  uv[3] = src.height < 0.0f ? v0 : v1;
}

static void *ek_render_records(ek_render_t *r, ek_render_lane_t *lane, u32 n, u32 *slot);

// Wide records for this lane (EK_RENDER_WIDE_CHUNK); NULL: the frame is full.
static ek_render_wide_t *ek_render_wide_chunk(ek_render_t *r, ek_render_lane_t *lane) {
  if (!ek_render_take(r, lane, (EK_RENDER_WIDE_CHUNK + 6u) * (u32)sizeof(ek_render_wide_t))) return NULL; // and what alignment wastes
  ek_render_wide_t *at = ek_render_slots(r, EK_RENDER_WIDE_CHUNK, &lane->wide_slot0);
  if (!at) lane->full = true;
  return at;
}

// A sprite written at slot joins the lane's draws.
static void ek_render_place_draw(ek_render_t *r, ek_render_lane_t *lane, const ek_render_cur_t *cur, u32 texture, u32 slot) {
  ek_render_chunk_t *c = lane->last;
  if (!c || c->count == EK_RENDER_CHUNK) c = ek_render_chunk_new(lane);
  if (lane->state != lane->cls_state || texture != lane->cls_texture) ek_render_class_find(r, lane, texture);
  ek_render_side_t *side = &c->side[c->count++];
  f32 depth = cur->depth;
  side->cls = lane->cls;
  side->depth = depth;
  side->slot = slot;
  if (lane->state != lane->sig_state || depth != lane->sig_depth) { // NaN: every time
    u64 sig = (u64)cur->s.view << 40 | (u64)(u32)(cur->s.layer + 128) << 32 | ek_sort_f32_key(depth);
    lane->sig_or |= sig;
    lane->sig_and &= sig;
    lane->depth_min = EK_MIN(lane->depth_min, depth);
    lane->depth_max = EK_MAX(lane->depth_max, depth);
    lane->sig_state = lane->state;
    lane->sig_depth = depth;
  }
  lane->open->count++;
  lane->count++;
}

static u32 ek_render_hash9(const u32 k[9]) {
  u32 h = k[0] * 0x9E3779B1u ^ k[1] * 0x85EBCA77u ^ k[2] * 0xC2B2AE3Du ^ k[3] * 0x27D4EB2Fu ^ k[4] * 0x165667B1u ^
          k[5] * 0xD6E8FEB9u ^ k[6] * 0xA5CB9243u ^ k[7] * 0xE7037ED1u ^ k[8] * 0x8EBC6AF1u;
  h = (h ^ h >> 16) * 0x85EBCA6Bu; // sizes and handles differ in their high bits only: spread them
  return h ^ h >> 13;
}

static bool ek_render_eq9(const u32 a[9], const u32 b[9]) {
  return !((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3]) | (a[4] ^ b[4]) | (a[5] ^ b[5]) | (a[6] ^ b[6]) |
           (a[7] ^ b[7]) | (a[8] ^ b[8]));
}

// A size as the caller likely had it: x + w - x loses bits of w that x + w rounded away, so equal sizes come out
// different. A multiple of 1/64 that gives the same far edge is as good, and repeats.
static f32 ek_render_snap_size(f32 at, f32 far_edge) {
  f32 size = far_edge - at;
  if (!(ek_absf(size) < 65536.0f)) return size;
  f32 snapped = (f32)(s32)(size * 64.0f + (size < 0.0f ? -0.5f : 0.5f)) / 64.0f;
  return at + snapped == far_edge ? snapped : size;
}

void ek_render_sprite_pro(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], const f32 uv[4],
                          ek_color_t color, ek_render_kind_t kind, u32 data, u32 extra) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  if (lane->dirty) ek_render_push_state(lane, cur);
  // Built here, stored in one go: frame memory may be write-combined.
  ek_render_sprite_t s;
  s.p[0] = corners[0].x;
  s.p[1] = corners[0].y;
  s.e1[0] = corners[1].x - corners[0].x;
  s.e1[1] = corners[1].y - corners[0].y;
  s.e3[0] = corners[3].x - corners[0].x;
  s.e3[1] = corners[3].y - corners[0].y;
  EK_MEM_COPY(&s.color, &color, sizeof(s.color));
  s.kind = (u32)kind;
  s.data = data;
  s.extra = extra;
  // Corner 2 where the edges put it (to a thousandth of a pixel), and uv in
  // 0..1: the compact form. Else a wide record carries the rest.
  f32 dx = corners[1].x + s.e3[0] - corners[2].x, dy = corners[1].y + s.e3[1] - corners[2].y;
  f32 tol = 1e-3f + 1e-6f * (ek_absf(corners[2].x) + ek_absf(corners[2].y));
  u32 base = (u32)kind & 0xFFu;
  bool compact = base != (u32)EK_RENDER_KIND_SLUG && ek_absf(dx) <= tol && ek_absf(dy) <= tol;
  compact = compact && ek_render_pack_uv(uv, &s);
  if (!compact) {
    if (!lane->wide || lane->wide_count == EK_RENDER_WIDE_CHUNK) {
      lane->wide = ek_render_wide_chunk(r, lane);
      lane->wide_count = 0;
      if (!lane->wide) {
        lane->dropped++;
        return;
      }
    }
    ek_render_wide_t w = { .p2 = { corners[2].x, corners[2].y }, .uv = { uv[0], uv[1], uv[2], uv[3] },
                           .data = data, .extra = extra };
    EK_MEM_COPY(&lane->wide[lane->wide_count], &w, sizeof(w));
    s.kind |= EK_RENDER_WIDE;
    s.data = lane->wide_slot0 + lane->wide_count++;
    s.uv01 = s.uv23 = 0;
  }

  // Shorter forms, for the kinds whose sprites look alike (a shape's data is its own record).
  u32 form = EK_RENDER_FORM_FULL, look = 0;
  ek_render_look_t *exact = NULL, *any = NULL;
  if (compact && (base == EK_RENDER_KIND_TEXTURE || base == EK_RENDER_KIND_COVERAGE || base == EK_RENDER_KIND_SDF ||
                  base == EK_RENDER_KIND_MTSDF || base == EK_RENDER_KIND_CUSTOM)) {
    u32 key[9] = { 0, 0, 0, 0, s.uv01, s.uv23, s.kind, s.data, s.extra };
    any = &lane->looks[ek_render_hash9(key) % EK_RENDER_LOOKS];
    if (any->stamp == r->stamp && ek_render_eq9(any->key, key)) {
      form = EK_RENDER_FORM_LOOSE;
      look = any->unit;
    } else {
      EK_MEM_COPY(any->key, key, sizeof(key));
      any->stamp = 0; // until something is written with it
    }
    if (s.e1[1] == 0.0f && s.e3[0] == 0.0f) {
      s.e1[0] = ek_render_snap_size(corners[0].x, corners[1].x);
      s.e3[1] = ek_render_snap_size(corners[0].y, corners[3].y);
      EK_MEM_COPY(&key[0], s.e1, sizeof(s.e1));
      EK_MEM_COPY(&key[2], s.e3, sizeof(s.e3));
      exact = &lane->looks[ek_render_hash9(key) % EK_RENDER_LOOKS];
      if (exact == any) {
        exact = NULL;
      } else if (exact->stamp == r->stamp && ek_render_eq9(exact->key, key)) {
        // Met before: small, or now written in full for the ones to come (sizes that never repeat stay loose).
        form = exact->unit ? EK_RENDER_FORM_SMALL : EK_RENDER_FORM_FULL;
        look = exact->unit;
      } else {
        EK_MEM_COPY(exact->key, key, sizeof(key));
        exact->unit = 0;
        exact->stamp = r->stamp;
      }
    }
  }

  ek_render_block_t *b = ek_render_block(r, lane, form);
  if (!b) {
    lane->dropped++;
    return;
  }
  u32 i = b->count++;
  if (form == EK_RENDER_FORM_SMALL) {
    ek_render_small_t *at = (ek_render_small_t *)(void *)b->data + i;
    *at = (ek_render_small_t){ { s.p[0], s.p[1] }, s.color, look };
    if (any->stamp != r->stamp) {
      any->unit = look;
      any->stamp = r->stamp;
    }
  } else if (form == EK_RENDER_FORM_LOOSE) {
    ek_render_loose_t *at = (ek_render_loose_t *)(void *)b->data + i;
    *at = (ek_render_loose_t){ { s.p[0], s.p[1] }, { s.e1[0], s.e1[1] }, { s.e3[0], s.e3[1] }, s.color, look };
  } else {
    EK_MEM_COPY((ek_render_sprite_t *)(void *)b->data + i, &s, sizeof(s));
    look = b->unit + i * EK_RENDER_FORM_FULL;
    if (any) {
      any->unit = look;
      any->stamp = r->stamp;
    }
    if (exact) exact->unit = look;
  }
  ek_render_place_draw(r, lane, cur, texture.v, b->slot + i);
  if (base != EK_RENDER_KIND_TEXTURE) r->classes[lane->cls].rich = true;
}

// The look of src of a texture drawn width by height in the current state; 0: none (yet): draw it the long way.
static u32 ek_render_rect_look(ek_render_t *r, ek_render_lane_t *lane, const ek_render_cur_t *cur, ek_gpu_texture_h texture,
                               const ek_render_texture_attr_t *a, ek_rect_t src, f32 width, f32 height) {
  u32 program = cur->s.blend >> EK_RENDER_PROGRAM_SHIFT;
  u32 key[9] = { texture.v, 0, 0, 0, 0, 0, 0, program, cur->params };
  EK_MEM_COPY(&key[1], &src, sizeof(src));
  EK_MEM_COPY(&key[5], &width, sizeof(width));
  EK_MEM_COPY(&key[6], &height, sizeof(height));
  ek_render_rect_look_t *known = &lane->rects[ek_render_hash9(key) % EK_RENDER_RECTS];
  if (known->stamp != r->stamp || !ek_render_eq9(known->key, key)) { // a first time
    EK_MEM_COPY(known->key, key, sizeof(key));
    known->unit = 0;
    known->stamp = r->stamp;
    return 0;
  }
  if (known->unit) return known->unit;
  f32 uv[4];
  ek_render_src_uv(a, src, uv);
  ek_render_sprite_t s = { .e1 = { width, 0.0f }, .e3 = { 0.0f, height } };
  if (!ek_render_pack_uv(uv, &s)) return 0;
  ek_render_textured_kind(r, texture, cur, &s);
  u32 slot;
  void *at = ek_render_records(r, lane, 1, &slot);
  if (!at) return 0;
  EK_MEM_COPY(at, &s, sizeof(s));
  known->unit = slot * EK_RENDER_FORM_FULL;
  return known->unit;
}

void ek_render_texture_rect(ek_render_t *r, ek_gpu_texture_h texture, ek_rect_t src, ek_rect_t dst, ek_color_t color) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  if (!texture.v || a->handle != texture.v) return; // a dead or zero handle draws nothing
  if (lane->dirty) ek_render_push_state(lane, cur);
  u32 look = ek_render_rect_look(r, lane, cur, texture, a, src, dst.width, dst.height);
  if (!look) {
    f32 uv[4], x1 = dst.x + dst.width, y1 = dst.y + dst.height;
    ek_render_src_uv(a, src, uv);
    ek_vec2_t corners[4] = { { dst.x, dst.y }, { x1, dst.y }, { x1, y1 }, { dst.x, y1 } };
    ek_render_sprite(r, texture, corners, uv, color);
    return;
  }
  ek_render_block_t *b = ek_render_block(r, lane, EK_RENDER_FORM_SMALL);
  if (!b) {
    lane->dropped++;
    return;
  }
  ek_render_small_t *at = (ek_render_small_t *)(void *)b->data + b->count;
  at->p[0] = dst.x;
  at->p[1] = dst.y;
  EK_MEM_COPY(&at->color, &color, sizeof(at->color));
  at->look = look;
  ek_render_place_draw(r, lane, cur, texture.v, b->slot + b->count++);
}

void ek_render_texture_spun(ek_render_t *r, ek_gpu_texture_h texture, ek_rect_t src, ek_rect_t dst, ek_vec2_t origin, f32 angle,
                            ek_color_t color) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture.v)];
  if (!texture.v || a->handle != texture.v) return;
  if (lane->dirty) ek_render_push_state(lane, cur);
  f32 c, s;
  ek_sincosf(angle, &s, &c);
  u32 look = ek_render_rect_look(r, lane, cur, texture, a, src, dst.width, dst.height);
  if (!look) {
    // The rectangle's corners relative to origin, turned, then placed at dst.
    const f32 local[4][2] = { { 0, 0 }, { dst.width, 0 }, { dst.width, dst.height }, { 0, dst.height } };
    ek_vec2_t corners[4];
    for (u32 i = 0; i < 4; i++) {
      f32 x = local[i][0] - origin.x, y = local[i][1] - origin.y;
      corners[i] = (ek_vec2_t){ dst.x + c * x - s * y, dst.y + s * x + c * y };
    }
    f32 uv[4];
    ek_render_src_uv(a, src, uv);
    ek_render_sprite(r, texture, corners, uv, color);
    return;
  }
  ek_render_block_t *b = ek_render_block(r, lane, EK_RENDER_FORM_SPUN);
  if (!b) {
    lane->dropped++;
    return;
  }
  ek_render_small_t *at = (ek_render_small_t *)(void *)b->data + b->count;
  f32 *turn = (f32 *)(void *)(b->data + EK_RENDER_CHUNK * sizeof(ek_render_small_t)) + (u64)b->count * 2u;
  at->p[0] = dst.x - c * origin.x + s * origin.y;
  at->p[1] = dst.y - s * origin.x - c * origin.y;
  EK_MEM_COPY(&at->color, &color, sizeof(at->color));
  at->look = look;
  turn[0] = c;
  turn[1] = s;
  ek_render_place_draw(r, lane, cur, texture.v, b->slot + b->count++);
}

static const f32 ek_render_full_uv[4] = { 0.0f, 0.0f, 1.0f, 1.0f };

void ek_render_quad(ek_render_t *r, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_vec2_t d, ek_color_t color) {
  ek_vec2_t corners[4] = { a, b, c, d };
  ek_render_sprite(r, (ek_gpu_texture_h){0}, corners, ek_render_full_uv, color);
}

void ek_render_rect(ek_render_t *r, ek_rect_t rect, ek_color_t color) {
  f32 x1 = rect.x + rect.width, y1 = rect.y + rect.height;
  ek_render_quad(r, (ek_vec2_t){ rect.x, rect.y }, (ek_vec2_t){ x1, rect.y }, (ek_vec2_t){ x1, y1 },
                 (ek_vec2_t){ rect.x, y1 }, color);
}

// ---------------------------------------------------------------------------
// Vector shapes

_Static_assert(sizeof(ek_render_shape_t) == 96, "a shape's parameters are two 48-byte records");
#define EK_RENDER_SLUG_FRAME 0x200u // kind flag: the Slug record is in frame memory, data its word offset

bool ek_render_set_antialias(ek_render_t *r, bool on) {
  ek_render_cur_t *cur = ek_render_cur(r, &r->lanes[ek_lane_idx()]);
  bool before = !cur->aliased;
  cur->aliased = !on;
  return before;
}

// n records (at most a chunk) from the lane's pool, the one wide records come
// from: outside the ordering, alive until the frame ends. NULL: the frame is full.
static void *ek_render_records(ek_render_t *r, ek_render_lane_t *lane, u32 n, u32 *slot) {
  EK_ASSERT(n <= EK_RENDER_WIDE_CHUNK);
  if (!lane->wide || lane->wide_count + n > EK_RENDER_WIDE_CHUNK) {
    lane->wide = ek_render_wide_chunk(r, lane);
    lane->wide_count = 0;
    if (!lane->wide) return NULL;
  }
  *slot = lane->wide_slot0 + lane->wide_count;
  void *at = &lane->wide[lane->wide_count];
  lane->wide_count += n;
  return at;
}

static const f32 ek_render_unit_uv[4] = { 0.0f, 0.0f, 1.0f, 1.0f };

void ek_render_shape(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], ek_color_t color,
                     const ek_render_shape_t *shape) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  u32 slot;
  void *at = ek_render_records(r, lane, 2, &slot);
  if (!at) {
    lane->dropped++;
    return;
  }
  ek_render_shape_t p = *shape;
  p.type_flags |= cur->aliased ? EK_RENDER_SHAPE_ALIASED << 8 : 0u;
  if (!texture.v) p.type_flags &= ~((u32)EK_RENDER_TEXTURED << 8);
  EK_MEM_COPY(at, &p, sizeof(p));
  ek_render_sprite_pro(r, texture, corners, ek_render_unit_uv, color, EK_RENDER_KIND_SHAPE, slot, 0);
}

#define EK_RENDER_STROKE_RUN 8u // segments a stroke quad covers

void ek_render_stroke(ek_render_t *r, const ek_vec2_t *points, u32 count, ek_color_t color, const ek_render_stroke_t *stroke) {
  if (count < 2) return;
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  // Points three to a record: x, y, the arc length to them, and a spare.
  // Repeated points are left out: a segment needs a direction for its joins.
  u32 slot0;
  f32 *pts = r->cmd && !lane->full ? ek_render_slots(r, (count + 2u) / 3u, &slot0) : NULL;
  if (!pts) {
    lane->dropped++;
    return;
  }
  f32 length = 0.0f;
  u32 n = 0;
  ek_vec2_t prev = points[0];
  for (u32 i = 0; i < count; i++) {
    f32 dx = points[i].x - prev.x, dy = points[i].y - prev.y;
    if (n && dx == 0.0f && dy == 0.0f) continue;
    length += ek_sqrtf(dx * dx + dy * dy);
    f32 v[4] = { points[i].x, points[i].y, length, 0.0f };
    EK_MEM_COPY(pts + (u64)n * 4u, v, sizeof(v));
    prev = points[i];
    n++;
  }
  // A closed polyline whose last point repeats its first: the closing segment is that one.
  bool closed = (stroke->flags & EK_RENDER_CLOSED) != 0;
  if (closed && n > 2 && points[0].x == prev.x && points[0].y == prev.y) n--;
  closed = closed && n > 2;
  u32 segments = closed ? n : n - 1u;
  if (!segments) return; // one point: nothing to draw (the frame memory it took stays unused)
  f32 scale, rotation;
  ek_render_view_transform(r, &scale, &rotation);
  f32 half = stroke->width * 0.5f;
  u32 join = stroke->flags & EK_RENDER_JOIN_MASK;
  f32 limit = stroke->miter_limit > 0.0f ? stroke->miter_limit : 4.0f;
  // Miters reach up to limit half widths from their point; square caps half a width further along.
  f32 reach = join == EK_RENDER_JOIN_MITER ? half * EK_MAX(limit, 1.0f) : half;
  if ((stroke->flags & EK_RENDER_CAP_MASK) == EK_RENDER_CAP_SQUARE) reach = EK_MAX(reach, half * 1.4143f);
  f32 margin = reach + (1.5f + stroke->softness) / EK_MAX(scale, 1e-3f);
  u32 keep = EK_RENDER_CAP_MASK | EK_RENDER_JOIN_MASK | EK_RENDER_GRADIENT_MASK;
  u32 flags = (stroke->flags & keep) | (closed ? EK_RENDER_CLOSED : 0u) | (cur->aliased ? EK_RENDER_SHAPE_ALIASED : 0u);
  if ((flags & EK_RENDER_GRADIENT_MASK) == EK_RENDER_GRADIENT_CORNERS) flags &= ~(u32)EK_RENDER_GRADIENT_MASK; // not for strokes
  if (stroke->dash > 0.0f) flags |= EK_RENDER_DASHED;
  const f32 *xy = pts;
  for (u32 first = 0; first < segments; first += EK_RENDER_STROKE_RUN) {
    u32 run = EK_MIN(EK_RENDER_STROKE_RUN, segments - first);
    f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (u32 k = first; k <= first + run; k++) {
      const f32 *q = xy + (u64)(k % n) * 4u;
      x0 = EK_MIN(x0, q[0]);
      y0 = EK_MIN(y0, q[1]);
      x1 = EK_MAX(x1, q[0]);
      y1 = EK_MAX(y1, q[1]);
    }
    x0 -= margin;
    y0 -= margin;
    x1 += margin;
    y1 += margin;
    u32 p0_bits = slot0, count_bits = n, first_bits = first, run_bits = run;
    ek_render_shape_t p = {
      .type_flags = flags << 8,
      .thickness = stroke->width,
      .softness = stroke->softness,
      .color2 = stroke->color2,
      .origin = { x0, y0 },
      .extent = { x1 - x0, y1 - y0 },
      .g = { stroke->g[0], stroke->g[1], stroke->g[2], 0.0f },
      .p = { 0.0f, 0.0f, 0.0f, 0.0f, stroke->phase, limit, 0.0f, 0.0f },
      .dash = stroke->dash,
      .gap = stroke->gap,
    };
    EK_MEM_COPY(&p.p[0], &p0_bits, 4);
    EK_MEM_COPY(&p.p[1], &count_bits, 4);
    EK_MEM_COPY(&p.p[2], &first_bits, 4);
    EK_MEM_COPY(&p.p[3], &run_bits, 4);
    u32 slot;
    void *at = ek_render_records(r, lane, 2, &slot);
    if (!at) {
      lane->dropped++;
      return;
    }
    EK_MEM_COPY(at, &p, sizeof(p));
    ek_vec2_t corners[4] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
    ek_render_sprite_pro(r, (ek_gpu_texture_h){0}, corners, ek_render_unit_uv, color, EK_RENDER_KIND_STROKE, slot, 0);
  }
}

_Static_assert(sizeof(ek_render_paint_t) == 48, "a paint is one 48-byte record");

void ek_render_fill(ek_render_t *r, const ek_render_fill_part_t *parts, u32 count, ek_color_t color, const ek_render_fill_t *fill) {
  if (!count) return;
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane);
  u32 kind = EK_RENDER_KIND_SLUG, data = fill->offset;
  if (fill->words) {
    u32 slot0;
    u32 *at = fill->count && r->cmd && !lane->full ? ek_render_slots(r, (fill->count + 11u) / 12u, &slot0) : NULL;
    if (!at) {
      if (fill->count) lane->dropped++;
      return;
    }
    EK_MEM_COPY(at, fill->words, (u64)fill->count * 4u);
    kind |= EK_RENDER_SLUG_FRAME;
    data = slot0 * 12u;
  }
  // extra: hard edges | even-odd << 1 | solid << 2 | (the paint's record + 1) << 3.
  u32 extra = (cur->aliased ? 1u : 0u) | (fill->even_odd ? 2u : 0u);
  ek_gpu_texture_h texture = {0};
  if (fill->paint) {
    u32 slot;
    void *at = ek_render_records(r, lane, 1, &slot);
    if (!at) {
      lane->dropped++;
      return;
    }
    EK_MEM_COPY(at, fill->paint, sizeof(*fill->paint));
    extra |= (slot + 1u) << 3;
    if ((fill->paint->flags & EK_RENDER_PAINT_KIND_MASK) == EK_RENDER_PAINT_TEXTURE) texture = fill->texture;
  }
  for (u32 i = 0; i < count; i++) {
    ek_render_sprite_pro(r, texture, parts[i].corners, parts[i].uv, color, (ek_render_kind_t)kind, data,
                         extra | (parts[i].solid ? 4u : 0u));
  }
}

// ---------------------------------------------------------------------------
// Ordering and batching

// The frame's targets in pass order: texture targets as views first named
// them, then the default target, then the window over a canvas.
static void ek_render_find_targets(ek_render_t *r, u32 ww, u32 wh) {
  r->target_count = 0;
  for (u32 v = 1; v < r->view_count; v++) {
    const ek_render_view_desc_t *d = &r->views[v];
    if (!d->target.v) continue;
    u32 t = 0;
    while (t < r->target_count && r->targets[t].texture.v != d->target.v) t++;
    if (t == r->target_count) {
      if (t == EK_RENDER_MAX_TARGETS - 2u) continue; // room for the default and screen targets
      r->targets[t] = (ek_render_target_t){ .texture = d->target };
      ek_render_texture_size(r, d->target, &r->targets[t].width, &r->targets[t].height);
      if (!r->targets[t].width) continue; // not a live texture: its draws go to the default target
      r->target_count++;
    }
    if (d->clear && !r->targets[t].clear) {
      r->targets[t].clear = true;
      ek_render_color(r, d->clear_color, r->targets[t].clear_color);
    }
  }
  r->default_target = r->target_count++;
  ek_render_target_t *def = &r->targets[r->default_target];
  *def = (ek_render_target_t){ .texture = r->canvas, .clear = true, .width = ww, .height = wh };
  EK_MEM_COPY(def->clear_color, r->clear, sizeof(r->clear));
  if (r->canvas.v) {
    def->width = r->canvas_width;
    def->height = r->canvas_height;
    r->screen_target = r->target_count++;
    ek_render_target_t *screen = &r->targets[r->screen_target];
    *screen = (ek_render_target_t){ .clear = true, .width = ww, .height = wh };
    EK_MEM_COPY(screen->clear_color, r->bars, sizeof(r->bars));
  } else {
    r->screen_target = r->default_target;
  }
  for (u32 v = 0; v < r->view_count; v++) {
    const ek_render_view_desc_t *d = &r->views[v];
    u32 rank = d->screen ? r->screen_target : r->default_target;
    if (d->target.v) {
      for (u32 t = 0; t < r->default_target; t++) {
        if (r->targets[t].texture.v == d->target.v) rank = t;
      }
    } else if (v && d->clear) {
      // The default target and the screen clear every frame anyway: the view picks the colour.
      ek_render_color(r, d->clear_color, r->targets[rank].clear_color);
    }
    r->view_rank[v] = rank;
  }
}

// Orders every lane's segments by ek_lane_order (each lane's list is already
// in order: a merge), giving each its first place in the frame's call order.
static u64 ek_render_place(ek_render_t *r) {
  ek_render_segs_t *chunk[EK_LANE_MAX];
  u32 at[EK_LANE_MAX];
  for (u32 l = 0; l < r->lane_count; l++) {
    chunk[l] = r->lanes[l].segs_first;
    at[l] = 0;
  }
  u64 global = 0;
  for (;;) {
    u32 best = EK_LANE_MAX;
    u64 best_order = 0;
    for (u32 l = 0; l < r->lane_count; l++) {
      while (chunk[l] && at[l] == chunk[l]->count) {
        chunk[l] = chunk[l]->next;
        at[l] = 0;
      }
      if (!chunk[l]) continue;
      u64 order = chunk[l]->items[at[l]].order;
      if (best == EK_LANE_MAX || order < best_order) {
        best = l;
        best_order = order;
      }
    }
    if (best == EK_LANE_MAX) break;
    ek_render_segment_t *s = &chunk[best]->items[at[best]++];
    s->global = global;
    global += s->count;
  }
  return global;
}

static ek_render_batch_t *ek_render_batch_open(ek_render_t *r, ek_render_lane_t *into, u64 first,
                                               const ek_render_state_t *state) {
  if (!into->batches_last || into->batches_last->count == EK_RENDER_LIST) {
    ek_render_batches_t *c = EK_PUSH(into->batch_arena, ek_render_batches_t);
    if (into->batches_last) into->batches_last->next = c;
    else into->batches_first = c;
    into->batches_last = c;
  }
  ek_render_batch_t *b = &into->batches_last->items[into->batches_last->count++];
  *b = (ek_render_batch_t){
    .first = first,
    .rank = r->view_rank[state->view],
    .view = state->view,
    .blend = state->blend,
    .clip = state->clip,
  };
  return b;
}

// The draw at place j of the index list joins the open batch or starts one.
static inline void ek_render_feed(ek_render_t *r, ek_render_lane_t *into, ek_render_builder_t *bld, u64 j, u32 cls,
                                  u32 slot) {
  ek_render_batch_t *b = bld->b;
  if (r->bindless) { // textures come from the class table: only the view, blend and clip end a batch
    if (!b || cls != bld->cls || b->count == EK_RENDER_BATCH) {
      const ek_render_state_t *state = r->classes[cls].state;
      bool same = b && b->count < EK_RENDER_BATCH && b->view == state->view && b->blend == state->blend &&
                  ek_render_clip_eq(b->clip, state->clip);
      if (!same) bld->b = b = ek_render_batch_open(r, into, j, state);
      bld->cls = cls;
      b->rich |= r->classes[cls].rich;
    }
    b->count++;
    r->indices[j] = slot | cls << EK_RENDER_CLASS_SHIFT;
    return;
  }
  u32 ts = r->class_ts[cls];
  if (!b || cls != bld->cls || b->count == EK_RENDER_BATCH) {
    u32 tex = r->class_texture[cls];
    const ek_render_state_t *state = r->classes[cls].state;
    bool same = b && b->count < EK_RENDER_BATCH && (!b->textures[ts] || b->textures[ts] == tex) &&
                b->view == state->view && b->blend == state->blend && ek_render_clip_eq(b->clip, state->clip);
    if (!same) {
      b = ek_render_batch_open(r, into, j, state);
      bld->b = b;
    }
    b->textures[ts] = tex;
    b->rich |= r->classes[cls].rich;
    bld->cls = cls;
  }
  b->count++;
  r->indices[j] = slot | ts << EK_RENDER_SLOT_SHIFT;
}

// Call order: a lane's draws go where their segments landed. A batch starts
// at each segment (the next one is elsewhere in the list).
static void ek_render_batch_direct(ek_render_t *r, const ek_render_lane_t *lane, ek_render_lane_t *into) {
  const ek_render_chunk_t *c = lane->first;
  u32 i = 0;
  for (const ek_render_segs_t *sc = lane->segs_first; sc; sc = sc->next) {
    for (u32 si = 0; si < sc->count; si++) {
      const ek_render_segment_t *seg = &sc->items[si];
      ek_render_builder_t bld = {0};
      for (u64 k = 0; k < seg->count; k++, i++) {
        if (i == c->count) {
          c = c->next;
          i = 0;
        }
        ek_render_feed(r, into, &bld, seg->global + k, c->side[i].cls, c->side[i].slot);
      }
    }
  }
}

// Narrow, unsorted: every lane's segments merged in call order (by where they
// landed), so the batches in `into` come out in the order they draw. Lane by
// lane would put a helper lane's assist items before lane 0's earlier ones
// when the helper's index is lower.
static void ek_render_batch_direct_all(ek_render_t *r, ek_render_lane_t *into) {
  const ek_render_segs_t *sc[EK_LANE_MAX];
  const ek_render_chunk_t *c[EK_LANE_MAX];
  u32 si[EK_LANE_MAX], ci[EK_LANE_MAX];
  for (u32 l = 0; l < r->lane_count; l++) {
    sc[l] = r->lanes[l].segs_first;
    c[l] = r->lanes[l].first;
    si[l] = ci[l] = 0;
  }
  for (;;) {
    u32 best = EK_LANE_MAX;
    u64 best_global = 0;
    for (u32 l = 0; l < r->lane_count; l++) {
      while (sc[l] && si[l] == sc[l]->count) {
        sc[l] = sc[l]->next;
        si[l] = 0;
      }
      if (!sc[l]) continue;
      u64 g = sc[l]->items[si[l]].global;
      if (best == EK_LANE_MAX || g < best_global) {
        best = l;
        best_global = g;
      }
    }
    if (best == EK_LANE_MAX) break;
    const ek_render_segment_t *seg = &sc[best]->items[si[best]++];
    ek_render_builder_t bld = {0};
    for (u64 k = 0; k < seg->count; k++, ci[best]++) {
      if (ci[best] == c[best]->count) {
        c[best] = c[best]->next;
        ci[best] = 0;
      }
      ek_render_feed(r, into, &bld, seg->global + k, c[best]->side[ci[best]].cls, c[best]->side[ci[best]].slot);
    }
  }
}

// Sorted: a key per draw, by place in call order, with its class and slot.
// A depth's bits in the key (ek_render_classes chose how).
static inline u64 ek_render_depth_key(const ek_render_t *r, f32 depth) {
  if (r->depth_raw) return ek_sort_f32_key(depth);
  f64 d = (f64)depth - (f64)r->depth_min; // NaN: compares false, goes to the bottom
  return d > 0.0 ? (u64)(d * r->depth_scale) : 0u;
}

static void ek_render_keys(ek_render_t *r, const ek_render_lane_t *lane) {
  const ek_render_chunk_t *c = lane->first;
  u32 i = 0;
  u32 lo = r->sort_lo;
  u64 mask = r->sort_hi - lo >= 64u ? ~(u64)0 : ((u64)1 << (r->sort_hi - lo)) - 1u;
  for (const ek_render_segs_t *sc = lane->segs_first; sc; sc = sc->next) {
    for (u32 si = 0; si < sc->count; si++) {
      const ek_render_segment_t *seg = &sc->items[si];
      for (u64 k = 0; k < seg->count; k++, i++) {
        if (i == c->count) {
          c = c->next;
          i = 0;
        }
        const ek_render_side_t *side = &c->side[i];
        u64 g = seg->global + k;
        u64 key = r->class_prefix[side->cls] | ek_render_depth_key(r, side->depth);
        u32 payload = side->cls << EK_RENDER_CLASS_SHIFT | side->slot;
        if (r->packed) {
          r->keys[g] = ((key >> lo) & mask) << 32 | payload;
        } else {
          r->keys[g] = key;
          r->values[g] = payload;
        }
      }
    }
  }
}

// Sorted: batches over places [min, max) of the result.
static void ek_render_batch_sorted(ek_render_t *r, ek_render_lane_t *into, u64 min, u64 max) {
  ek_render_builder_t bld = {0};
  for (u64 j = min; j < max; j++) {
    u32 payload = r->packed ? (u32)r->keys[j] : r->values[j];
    ek_render_feed(r, into, &bld, j, payload >> EK_RENDER_CLASS_SHIFT, payload & EK_RENDER_SLOT_MASK);
  }
}

// A texture as the bindless shader names it: its place in the texture array | its sampler's << 16 (the one its
// filter, wrap and mipmaps ask for; linear: the filter forced to linear, as blur passes read).
static u32 ek_render_texture_word(ek_render_t *r, u32 texture, bool linear) {
  const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(texture)];
  ek_gpu_sampler_h sampler = linear ? r->samplers[EK_GPU_FILTER_LINEAR][a->wrap]
                           : a->mips ? r->mip_samplers[a->filter][a->wrap] : r->samplers[a->filter][a->wrap];
  return ek_gpu_texture_index(r->gpu, (ek_gpu_texture_h){ texture }) | ek_gpu_sampler_index(r->gpu, sampler) << 16;
}

// The frame's classes: key bits, textures, slots; and the bits keys differ
// in, from what recording saw of layers and depths and the classes' targets.
static void ek_render_classes(ek_render_t *r, u64 sig_or, u64 sig_and) {
  u32 count = EK_MIN(sp_atomic_u32_load(&r->class_count, SP_ATOMIC_RELAXED), EK_RENDER_MAX_CLASSES);
  // Each class's group: its target's rank and its layer, (rank << 8 | layer + 128).
  // The groups present get dense numbers in that order, so keys spend
  // only as many bits on them as there are groups (a HUD over a scene: 1).
  for (u32 c = 0; c < count; c++) {
    const ek_render_class_t *k = &r->classes[c];
    u32 group = (u32)r->view_rank[k->state->view] << 8 | (u32)(k->state->layer + 128);
    r->class_group[c] = (u16)group;
    r->group_seen[group >> 6] |= (u64)1 << (group & 63u);
    r->class_texture[c] = k->texture ? k->texture : r->white.v;
    // A game program's batches sample slot 0 (one texture each).
    r->class_ts[c] = k->state->blend >> EK_RENDER_PROGRAM_SHIFT
                       ? 0u : (u8)(ek_handle_index(r->class_texture[c]) & (EK_GPU_TEXTURE_SLOTS - 1u));
  }
  u32 blocks = EK_MIN(sp_atomic_u32_load(&r->block_count, SP_ATOMIC_RELAXED), EK_RENDER_BLOCKS);
  ek_gpu_transient_t t = ek_gpu_transient_alloc(r->cmd, ((u64)blocks + count + 1u) * 4u);
  if (!t.data) {
    r->ready = false;
    r->total = 0;
    return;
  }
  u32 *table = t.data;
  EK_MEM_COPY(table, r->blocks, (u64)blocks * 4u);
  r->block_table = (u32)(t.offset / 4u);
  r->class_table = r->block_table + blocks;
  table += blocks;
  for (u32 c = 0; r->bindless && c < count; c++) { // textures destroyed since they were drawn sample white
    u32 tex = r->class_texture[c];
    if (r->attrs[ek_handle_index(tex)].handle != tex) tex = r->white.v;
    table[c] = ek_render_texture_word(r, tex, false);
  }
  u32 groups = 0;
  for (u32 w = 0; w < EK_ARRAY_COUNT(r->group_seen); w++) {
    for (u64 bits = r->group_seen[w]; bits; bits &= bits - 1u) r->group_id[w * 64u + EK_CTZ64(bits)] = (u16)groups++;
    r->group_seen[w] = 0;
  }
  u32 group_bits = groups > 1u ? 64u - EK_CLZ64((u64)groups - 1u) : 0u;
  // Depth: the rest of 32 bits (at least 16), linear over the frame's range.
  f64 range = (f64)r->depth_max - (f64)r->depth_min;
  r->depth_raw = false;
  r->depth_bits = 0;
  r->depth_scale = 0.0;
  u64 depth_or = 0, depth_and = 0;
  if (range > 0.0 && range < 1e300) {
    r->depth_bits = EK_MAX(32u - group_bits, 16u);
    f64 top = (f64)(((u64)1 << r->depth_bits) - 1u);
    r->depth_scale = top / range * (1.0 - 1e-12); // the largest depth stays inside the field
    depth_or = (u64)top;
  } else if (range != 0.0 && (sig_or & 0xFFFFFFFFu) != (sig_and & 0xFFFFFFFFu)) {
    r->depth_raw = true; // infinities or NaNs among the depths: their floats' bits
    r->depth_bits = 32;
    depth_or = sig_or & 0xFFFFFFFFu;
    depth_and = sig_and & 0xFFFFFFFFu;
  }
  for (u32 c = 0; c < count; c++) r->class_prefix[c] = (u64)r->group_id[r->class_group[c]] << r->depth_bits;
  u64 group_or = ek_sort_count_or(groups) << r->depth_bits; // every group's bits (ek_sort_bits wants an OR)
  ek_sort_bits(group_or | depth_or, depth_and, &r->sort_lo, &r->sort_hi);
  r->packed = r->sort_hi - r->sort_lo <= 32u;
}

// The per-draw arrays of the sorted path, for count draws: grown (doubling) when short.
static void ek_render_reserve(ek_render_t *r, u64 count) {
  if (count <= r->capacity) return;
  u64 cap = EK_MAX(r->capacity * 2u, (u64)65536);
  while (cap < count) cap *= 2u;
  ek_arena_clear(r->frame);
  r->keys = EK_PUSH_ARRAY(r->frame, u64, cap);
  r->tmp_keys = EK_PUSH_ARRAY(r->frame, u64, cap);
  r->values = EK_PUSH_ARRAY(r->frame, u32, cap);
  r->tmp_values = EK_PUSH_ARRAY(r->frame, u32, cap);
  r->capacity = cap;
}

// Empties a lane's recording and batches. The chunks go to the spare list:
// their side records are written before read, so they are reused without
// clearing.
static void ek_render_lane_reset(ek_render_lane_t *lane) {
  if (lane->last) {
    lane->last->next = lane->spare;
    lane->spare = lane->first;
  }
  ek_render_lane_t kept = {
    .arena = lane->arena,
    .batch_arena = lane->batch_arena,
    .keep = lane->keep,
    .spare = lane->spare,
    .cls_cache = lane->cls_cache,
    .looks = lane->looks,
    .rects = lane->rects,
    .sig_and = ~(u64)0,
    .depth_min = 1e30f,
    .depth_max = -1e30f,
  };
  *lane = kept;
  ek_arena_clear(lane->arena);
  ek_arena_clear(lane->batch_arena);
}

// ---------------------------------------------------------------------------
// Recording the passes

static void ek_render_view_uniform(ek_render_t *r, u32 v, const ek_render_target_t *target, ek_render_batch_uniform_t *u) {
  f32 m[6] = { 1, 0, 0, 0, 1, 0 };
  if (v < r->view_count && r->views[v].has_camera) ek_camera2d_matrix(&r->views[v].camera, m);
  *u = (ek_render_batch_uniform_t){
    .m0 = { m[0], m[1], m[2], 0 },
    .m1 = { m[3], m[4], m[5], 0 },
    .target_size = { (f32)target->width, (f32)target->height },
  };
}

// One instanced draw of indices [first, first + count).
static void ek_render_draw(ek_render_t *r, ek_gpu_cmd_t *cmd, const ek_render_batch_uniform_t *view, u64 first, u64 count) {
  ek_gpu_transient_t uniform = ek_gpu_transient_alloc(cmd, sizeof(ek_render_batch_uniform_t));
  if (!uniform.data) return;
  // The storage binding starts 256-byte aligned (64 indices); base is the rest.
  u64 bytes = r->indices_offset + first * 4u;
  u64 aligned = bytes & ~(u64)(EK_GPU_TRANSIENT_ALIGN - 1);
  ek_render_batch_uniform_t *u = uniform.data;
  *u = *view;
  u->base = (u32)((bytes - aligned) / 4u);
  u->classes = r->class_table;
  u->blocks = r->block_table;
  ek_gpu_transient_t storage = { .offset = aligned, .size = (u64)(u->base + count) * 4u };
  ek_gpu_bind(cmd, uniform, storage);
  ek_gpu_draw(cmd, 6, (u32)count, 0, 0);
  r->stats.batches++;
}

// A batch's pipeline: the engine's for its blend, or its game program's (the engine's if that one is gone).
static ek_gpu_pipeline_h ek_render_batch_pipeline(ek_render_t *r, u32 blend, bool rich, u32 format) {
  u32 program = blend >> EK_RENDER_PROGRAM_SHIFT, b = blend & EK_RENDER_BLEND_MASK;
  if (program && program <= EK_RENDER_MAX_PROGRAMS && b < EK_RENDER_BLEND_COUNT) {
    const ek_render_program_t *p = &r->programs[program - 1u];
    if (p->handle && p->pipelines[b][format].v) return p->pipelines[b][format];
  }
  return r->pipelines[rich || b >= EK_RENDER_BLEND_COUNT ? b : EK_RENDER_PLAIN + b][format];
}

typedef struct {
  u32 textures[EK_GPU_TEXTURE_SLOTS];
  u32 view, blend;
  bool clipped, any, rich;
} ek_render_bound_t;

static void ek_render_bind_batch(ek_render_t *r, ek_gpu_cmd_t *cmd, const ek_render_batch_t *b, u32 format,
                                 const ek_render_target_t *target, ek_render_bound_t *bound,
                                 ek_render_batch_uniform_t *view_uniform) {
  if (!bound->any || b->blend != bound->blend || b->rich != bound->rich) {
    ek_gpu_set_pipeline(cmd, ek_render_batch_pipeline(r, b->blend, b->rich, format));
    bound->blend = b->blend;
    bound->rich = b->rich;
    // A game program's buffers (storage(4) to (7)); the engine's programs read none, so they stay bound.
    u32 program = b->blend >> EK_RENDER_PROGRAM_SHIFT;
    const ek_render_program_t *p = program && program <= EK_RENDER_MAX_PROGRAMS ? &r->programs[program - 1u] : NULL;
    if (p && p->handle) {
      ek_gpu_buffer_h buffers[EK_GPU_BOUND_BUFFERS] = {0};
      bool any = false;
      for (u32 k = 0; k < EK_RENDER_PROGRAM_BUFFERS; k++) {
        buffers[k] = ek_render_buffer_gpu(r, p->buffers[k]);
        any |= buffers[k].v != 0;
      }
      if (any) ek_gpu_bind_buffers(cmd, buffers);
    }
  }
  if (r->bindless) ek_gpu_bind_bindless(cmd); // once a pass (it says so itself when it is bound already)
  // Empty slots, and textures destroyed since they were drawn, sample white.
  u32 textures[EK_GPU_TEXTURE_SLOTS];
  for (u32 s = 0; s < EK_GPU_TEXTURE_SLOTS; s++) {
    u32 t = b->textures[s];
    textures[s] = t && r->attrs[ek_handle_index(t)].handle == t ? t : r->white.v;
  }
  if (!r->bindless && (!bound->any || !sp_mem_is_equal(textures, bound->textures, sizeof(textures)))) {
    ek_gpu_texture_h th[EK_GPU_TEXTURE_SLOTS];
    ek_gpu_sampler_h sh[EK_GPU_TEXTURE_SLOTS];
    for (u32 s = 0; s < EK_GPU_TEXTURE_SLOTS; s++) {
      const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(textures[s])];
      th[s] = (ek_gpu_texture_h){ textures[s] };
      sh[s] = a->mips ? r->mip_samplers[a->filter][a->wrap] : r->samplers[a->filter][a->wrap];
    }
    ek_gpu_bind_textures(cmd, th, sh);
    EK_MEM_COPY(bound->textures, textures, sizeof(textures));
  }
  if (b->clip.on) {
    ek_rect_t c = b->clip.rect;
    ek_gpu_set_scissor(cmd, (s32)c.x, (s32)c.y, (u32)EK_MAX(c.width, 0.0f), (u32)EK_MAX(c.height, 0.0f));
    bound->clipped = true;
  } else if (bound->clipped) {
    ek_gpu_set_scissor(cmd, 0, 0, target->width, target->height);
    bound->clipped = false;
  }
  if (!bound->any || b->view != bound->view) {
    ek_render_view_uniform(r, b->view, target, view_uniform);
    bound->view = b->view;
  }
  bound->any = true;
}

// The lanes' batch lists, merged by place: each list is in order.
typedef struct {
  const ek_render_batches_t *chunk[EK_LANE_MAX];
  u32 at[EK_LANE_MAX];
} ek_render_merge_t;

static const ek_render_batch_t *ek_render_merge_peek(ek_render_t *r, ek_render_merge_t *m, u32 *lane) {
  const ek_render_batch_t *best = NULL;
  for (u32 l = 0; l < r->lane_count; l++) {
    while (m->chunk[l] && m->at[l] == m->chunk[l]->count) {
      m->chunk[l] = m->chunk[l]->next;
      m->at[l] = 0;
    }
    if (!m->chunk[l]) continue;
    const ek_render_batch_t *b = &m->chunk[l]->items[m->at[l]];
    if (!best || b->first < best->first) {
      best = b;
      *lane = l;
    }
  }
  return best;
}

// ---------------------------------------------------------------------------
// Blurs

#define EK_RENDER_BLEND_BLUR 7u // a state's blend for blur markers: their own batches, never a pipeline

void ek_render_blur(ek_render_t *r, ek_rect_t rect, f32 radius, const f32 radii[4]) {
  if (rect.width < 1.0f || rect.height < 1.0f || radius <= 0.0f) return;
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane), before = *cur;
  cur->s.blend = EK_RENDER_BLEND_BLUR;
  ek_render_mark(lane, &before, cur);
  // The marker: its corners are the rect, extra the radius, data a record of the corners' radii.
  u32 slot;
  f32 *rec = ek_render_records(r, lane, 1, &slot);
  if (!rec) {
    lane->dropped++;
    *cur = before;
    lane->dirty = true;
    return;
  }
  f32 words[12] = { radii ? radii[0] : 0.0f, radii ? radii[1] : 0.0f, radii ? radii[2] : 0.0f, radii ? radii[3] : 0.0f };
  EK_MEM_COPY(rec, words, sizeof(words));
  u32 bits;
  EK_MEM_COPY(&bits, &radius, 4);
  ek_vec2_t corners[4] = { { rect.x, rect.y }, { rect.x + rect.width, rect.y }, { rect.x + rect.width, rect.y + rect.height },
                           { rect.x, rect.y + rect.height } };
  ek_render_sprite_pro(r, (ek_gpu_texture_h){0}, corners, ek_render_unit_uv, EK_WHITE, EK_RENDER_KIND_BLUR, slot, bits);
  ek_render_cur_t *now = ek_render_cur(r, lane), mid = *now;
  now->s.blend = before.s.blend;
  ek_render_mark(lane, &mid, now);
  sp_atomic_u32_add(&r->blur_count, 1, SP_ATOMIC_RELAXED);
}

// A 3D scene's image over its viewport (ek_render_scene_begin), drawn over with the scene pipeline: a batch of its
// own (EK_RENDER_BLEND_SCENE). Under another blend it stays a sprite like any other (fragment_main draws it too).
// grade tints the tonemapped image; vignette (0..255) darkens its edges (the sprite's extra).
static void ek_render_scene_sprite(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], u32 exposure_bits, ek_color_t grade,
                                   u32 vignette) {
  ek_render_lane_t *lane = &r->lanes[ek_lane_idx()];
  ek_render_cur_t *cur = ek_render_cur(r, lane), before = *cur;
  bool own = (cur->s.blend & EK_RENDER_BLEND_MASK) == EK_RENDER_BLEND_ALPHA; // a game program's skipped: its own pipeline
  if (own) {
    cur->s.blend = EK_RENDER_BLEND_SCENE;
    ek_render_mark(lane, &before, cur);
  }
  ek_render_sprite_pro(r, texture, corners, ek_render_full_uv, grade, EK_RENDER_KIND_SCENE, exposure_bits, vignette);
  if (own) {
    ek_render_cur_t *now = ek_render_cur(r, lane), mid = *now;
    now->s.blend = before.s.blend;
    ek_render_mark(lane, &mid, now);
  }
}

// The offscreen window (when need_screen) and the half-size blur targets for w x h.
static bool ek_render_blur_targets(ek_render_t *r, u32 w, u32 h, bool need_screen) {
  if (!w || !h) return false;
  u32 hw = (w + 1u) / 2u, hh = (h + 1u) / 2u;
  if (need_screen && (!r->blur_screen.v || r->blur_w != w || r->blur_h != h)) {
    ek_render_free_texture(r, r->blur_screen);
    r->blur_screen = ek_render_make_texture(r, w, h, true);
    r->blur_w = r->blur_screen.v ? w : 0u;
    r->blur_h = r->blur_screen.v ? h : 0u;
  }
  if (!r->blur_a.v || !r->blur_b.v || r->blur_hw != hw || r->blur_hh != hh) {
    ek_render_free_texture(r, r->blur_a);
    ek_render_free_texture(r, r->blur_b);
    r->blur_a = ek_render_make_texture(r, hw, hh, true);
    r->blur_b = ek_render_make_texture(r, hw, hh, true);
    r->blur_hw = (r->blur_a.v && r->blur_b.v) ? hw : 0u;
    r->blur_hh = (r->blur_a.v && r->blur_b.v) ? hh : 0u;
  }
  return (!need_screen || r->blur_screen.v) && r->blur_a.v && r->blur_b.v;
}

// The renderer's own sprites, drawn now (blur passes, the composite, the
// offscreen window's copy): written to frame memory with their own indices.
static void ek_render_draw_own(ek_render_t *r, ek_gpu_cmd_t *cmd, const ek_render_batch_uniform_t *view, const ek_render_sprite_t *sprites,
                               const u32 *ts, u32 count) {
  u32 slot0;
  ek_render_sprite_t *at = ek_render_slots(r, count, &slot0);
  ek_gpu_transient_t idx = ek_gpu_transient_alloc(cmd, (u64)count * 4u);
  ek_gpu_transient_t uniform = ek_gpu_transient_alloc(cmd, sizeof(ek_render_batch_uniform_t));
  if (!at || !idx.data || !uniform.data) return;
  EK_MEM_COPY(at, sprites, (u64)count * sizeof(ek_render_sprite_t));
  u32 *ix = idx.data;
  ek_render_batch_uniform_t *u = uniform.data;
  *u = *view;
  u->base = 0;
  // A table of their own: one block, then (bindless, where ts holds texture words) sprite i of class i.
  EK_ASSERT(count <= EK_RENDER_CHUNK);
  ek_gpu_transient_t table = ek_gpu_transient_alloc(cmd, ((u64)count + 1u) * 4u);
  if (!table.data) return;
  u32 *words = table.data;
  words[0] = slot0 * EK_RENDER_FORM_FULL | EK_RENDER_FORM_FULL << 30;
  u->blocks = (u32)(table.offset / 4u);
  u->classes = u->blocks + 1u;
  for (u32 i = 0; i < count; i++) {
    words[1u + i] = ts[i];
    ix[i] = i | (r->bindless ? i << EK_RENDER_CLASS_SHIFT : ts[i] << EK_RENDER_SLOT_SHIFT);
  }
  ek_gpu_bind(cmd, uniform, (ek_gpu_transient_t){ .offset = idx.offset, .size = (u64)count * 4u });
  ek_gpu_draw(cmd, 6, count, 0, 0);
}

// A sprite over rect (target pixels) with uv in 0..1 of its texture.
static ek_render_sprite_t ek_render_own_sprite(ek_rect_t rect, const f32 uv[4], ek_render_kind_t kind, u32 data, u32 extra) {
  ek_render_sprite_t s = { .p = { rect.x, rect.y }, .e1 = { rect.width, 0 }, .e3 = { 0, rect.height }, .kind = (u32)kind,
                           .data = data, .extra = extra };
  u32 q[4];
  for (u32 k = 0; k < 4; k++) q[k] = uv[k] >= 1.0f - 0.5f / 65536.0f ? 65535u : EK_MIN((u32)(EK_MAX(uv[k], 0.0f) * 65536.0f + 0.5f), 65534u);
  s.uv01 = q[0] | q[1] << 16;
  s.uv23 = q[2] | q[3] << 16;
  ek_color_t white = EK_WHITE;
  EK_MEM_COPY(&s.color, &white, sizeof(s.color));
  return s;
}

// One texture bound at its slot, white elsewhere: the slot (bindless: the arrays bound, and the texture's word).
static u32 ek_render_bind_one(ek_render_t *r, ek_gpu_cmd_t *cmd, ek_gpu_texture_h t) {
  if (r->bindless) {
    ek_gpu_bind_bindless(cmd);
    return ek_render_texture_word(r, t.v, true);
  }
  ek_gpu_texture_h th[EK_GPU_TEXTURE_SLOTS];
  ek_gpu_sampler_h sh[EK_GPU_TEXTURE_SLOTS];
  u32 slot = ek_handle_index(t.v) & (EK_GPU_TEXTURE_SLOTS - 1u);
  for (u32 s = 0; s < EK_GPU_TEXTURE_SLOTS; s++) {
    th[s] = s == slot ? t : r->white;
    const ek_render_texture_attr_t *a = &r->attrs[ek_handle_index(th[s].v)];
    sh[s] = r->samplers[EK_GPU_FILTER_LINEAR][a->wrap];
  }
  ek_gpu_bind_textures(cmd, th, sh);
  return slot;
}

// A blur batch: for each marker, the pass ends; the region under it (grown by
// its radius) is blurred across into blur_a and down into blur_b at half
// size; the pass starts again on the same texture, loading it, and the result
// goes inside the marker's rounded rect. The next batch binds everything anew.
static void ek_render_do_blur(ek_render_t *r, ek_gpu_cmd_t *cmd, const ek_render_batch_t *b, ek_gpu_texture_h color,
                              u32 format, const ek_render_target_t *target, ek_render_batch_uniform_t *view_uniform) {
  if (!r->frame_base) return;
  u32 tw = target->width, th = target->height, hw = (tw + 1u) / 2u, hh = (th + 1u) / 2u;
  for (u64 j = b->first; j < b->first + b->count; j++) {
    u32 slot = r->indices[j] & EK_RENDER_SLOT_MASK, block = r->blocks[slot / EK_RENDER_CHUNK];
    EK_ASSERT(block >> 30 == EK_RENDER_FORM_FULL); // markers are never shortened
    ek_render_sprite_t s;
    EK_MEM_COPY(&s, r->frame_base + (u64)(block & 0x3FFFFFFFu) * 16u + (u64)(slot % EK_RENDER_CHUNK) * sizeof(s), sizeof(s));
    f32 radius, radii[12];
    EK_MEM_COPY(&radius, &s.extra, 4);
    EK_MEM_COPY(radii, r->frame_base + (u64)s.data * sizeof(ek_render_sprite_t), sizeof(radii));
    // The rect on the target, through the view's camera.
    f32 m[6] = { 1, 0, 0, 0, 1, 0 };
    if (b->view < r->view_count && r->views[b->view].has_camera) ek_camera2d_matrix(&r->views[b->view].camera, m);
    f32 xs[4] = { s.p[0], s.p[0] + s.e1[0], s.p[0] + s.e1[0] + s.e3[0], s.p[0] + s.e3[0] };
    f32 ys[4] = { s.p[1], s.p[1] + s.e1[1], s.p[1] + s.e1[1] + s.e3[1], s.p[1] + s.e3[1] };
    f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (u32 k = 0; k < 4; k++) {
      f32 x = m[0] * xs[k] + m[1] * ys[k] + m[2], y = m[3] * xs[k] + m[4] * ys[k] + m[5];
      x0 = EK_MIN(x0, x), y0 = EK_MIN(y0, y), x1 = EK_MAX(x1, x), y1 = EK_MAX(y1, y);
    }
    f32 zoom = ek_sqrtf(m[0] * m[0] + m[3] * m[3]);
    radius *= zoom;
    // The region read: the rect grown by the radius, inside the target.
    f32 gx0 = EK_MAX(ek_floorf(x0 - radius), 0.0f), gy0 = EK_MAX(ek_floorf(y0 - radius), 0.0f);
    f32 gx1 = EK_MIN(ek_ceilf(x1 + radius), (f32)tw), gy1 = EK_MIN(ek_ceilf(y1 + radius), (f32)th);
    if (gx1 - gx0 < 2.0f || gy1 - gy0 < 2.0f) continue;
    ek_rect_t g = { gx0, gy0, gx1 - gx0, gy1 - gy0 };
    ek_rect_t gh = { ek_floorf(gx0 * 0.5f), ek_floorf(gy0 * 0.5f), ek_ceilf(g.width * 0.5f) + 1.0f, ek_ceilf(g.height * 0.5f) + 1.0f };
    gh.width = EK_MIN(gh.width, (f32)hw - gh.x);
    gh.height = EK_MIN(gh.height, (f32)hh - gh.y);
    // Back to full-size coordinates of what blur_a/b hold (texel aligned).
    ek_rect_t gf = { gh.x * 2.0f, gh.y * 2.0f, gh.width * 2.0f, gh.height * 2.0f };
    ek_gpu_pass_end(cmd);
    ek_render_batch_uniform_t half = { .m0 = { 1, 0, 0, 0 }, .m1 = { 0, 1, 0, 0 }, .target_size = { (f32)hw, (f32)hh } };
    f32 step;
    // Across: the target into blur_a (taps radius / 6 apart, 13 of them: about the radius each way).
    ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){ .colors[0] = { .texture = r->blur_a, .load = EK_GPU_LOAD_CLEAR }, .color_count = 1 });
    ek_gpu_set_pipeline(cmd, r->pipelines[EK_RENDER_BLEND_OPAQUE][EK_RENDER_FORMAT_TEXTURE]);
    u32 ts = ek_render_bind_one(r, cmd, color);
    ek_gpu_set_scissor(cmd, 0, 0, hw, hh);
    step = radius / 6.0f / (f32)tw;
    u32 bits;
    EK_MEM_COPY(&bits, &step, 4);
    f32 uv_g[4] = { gf.x / (f32)tw, gf.y / (f32)th, (gf.x + gf.width) / (f32)tw, (gf.y + gf.height) / (f32)th };
    ek_render_sprite_t sa = ek_render_own_sprite(gh, uv_g, EK_RENDER_KIND_BLUR, 0, bits);
    ek_render_draw_own(r, cmd, &half, &sa, &ts, 1);
    ek_gpu_pass_end(cmd);
    // Down: blur_a into blur_b.
    ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){ .colors[0] = { .texture = r->blur_b, .load = EK_GPU_LOAD_CLEAR }, .color_count = 1 });
    ek_gpu_set_pipeline(cmd, r->pipelines[EK_RENDER_BLEND_OPAQUE][EK_RENDER_FORMAT_TEXTURE]);
    ts = ek_render_bind_one(r, cmd, r->blur_a);
    ek_gpu_set_scissor(cmd, 0, 0, hw, hh);
    step = radius * 0.5f / 6.0f / (f32)hh;
    EK_MEM_COPY(&bits, &step, 4);
    f32 uv_h[4] = { gh.x / (f32)hw, gh.y / (f32)hh, (gh.x + gh.width) / (f32)hw, (gh.y + gh.height) / (f32)hh };
    ek_render_sprite_t sb = ek_render_own_sprite(gh, uv_h, EK_RENDER_KIND_BLUR, 1, bits);
    ek_render_draw_own(r, cmd, &half, &sb, &ts, 1);
    ek_gpu_pass_end(cmd);
    // Back on the target: the blurred pixels inside the rounded rect.
    ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){ .colors[0] = { .texture = color, .load = EK_GPU_LOAD_LOAD }, .color_count = 1 });
    ek_gpu_set_pipeline(cmd, r->pipelines[EK_RENDER_BLEND_ALPHA][format]);
    ts = ek_render_bind_one(r, cmd, r->blur_b);
    if (b->clip.on) {
      ek_rect_t c = b->clip.rect;
      ek_gpu_set_scissor(cmd, (s32)c.x, (s32)c.y, (u32)EK_MAX(c.width, 0.0f), (u32)EK_MAX(c.height, 0.0f));
    } else {
      ek_gpu_set_scissor(cmd, 0, 0, tw, th);
    }
    // The composite's record: radii, its size, and where it reads blur_b (uv).
    u32 rslot;
    f32 *rec = ek_render_slots(r, 1, &rslot);
    if (!rec) continue;
    ek_rect_t rr = { x0, y0, x1 - x0, y1 - y0 };
    f32 words[12] = { radii[0] * zoom, radii[1] * zoom, radii[2] * zoom, radii[3] * zoom, rr.width, rr.height, 0, 0,
                      x0 * 0.5f / (f32)hw, y0 * 0.5f / (f32)hh, x1 * 0.5f / (f32)hw, y1 * 0.5f / (f32)hh };
    EK_MEM_COPY(rec, words, sizeof(words));
    f32 uv_c[4] = { words[8], words[9], words[10], words[11] };
    ek_render_batch_uniform_t full = { .m0 = { 1, 0, 0, 0 }, .m1 = { 0, 1, 0, 0 }, .target_size = { (f32)tw, (f32)th } };
    ek_render_sprite_t sc = ek_render_own_sprite(rr, uv_c, EK_RENDER_KIND_BLUR, 2, rslot);
    ek_render_draw_own(r, cmd, &full, &sc, &ts, 1);
  }
  (void)view_uniform;
}

static void ek_render_record(ek_render_t *r, ek_gpu_cmd_t *cmd) {
  ek_render_merge_t merge;
  for (u32 l = 0; l < r->lane_count; l++) {
    merge.chunk[l] = r->lanes[l].batches_first;
    merge.at[l] = 0;
  }
  for (u32 t = 0; t < r->target_count; t++) {
    const ek_render_target_t *target = &r->targets[t];
    ek_gpu_texture_h texture = target->texture.v ? target->texture : ek_gpu_swapchain_texture(r->gpu);
    // A frame with blurs draws the window offscreen (a blur reads what's drawn), copied over at the end.
    bool has_blurs = sp_atomic_u32_load(&r->blur_count, SP_ATOMIC_RELAXED) != 0;
    bool offscreen = !target->texture.v && has_blurs && ek_render_blur_targets(r, target->width, target->height, true);
    bool target_blur = target->texture.v && has_blurs && ek_render_blur_targets(r, target->width, target->height, false);
    if (offscreen) texture = r->blur_screen;
    ek_render3d_record(r, r->r3d, cmd, t); // 3D scenes drawn into this target: their own passes first
    ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
      .colors[0] = {
        .texture = texture,
        .load = target->clear ? EK_GPU_LOAD_CLEAR : EK_GPU_LOAD_LOAD,
        .clear = { target->clear_color[0], target->clear_color[1], target->clear_color[2], target->clear_color[3] },
      },
      .color_count = 1,
    });
    u32 format = target->texture.v || offscreen ? EK_RENDER_FORMAT_TEXTURE : EK_RENDER_FORMAT_WINDOW;
    ek_render_bound_t bound = {0};
    ek_render_batch_uniform_t view_uniform;

    // The canvas, letterboxed, under everything drawn at window pixels.
    if (r->canvas.v && t == r->screen_target && r->bindless) { // the renderer's own sprite: its own table
      ek_gpu_set_pipeline(cmd, r->pipelines[EK_RENDER_BLEND_ALPHA][format]);
      u32 word = ek_render_texture_word(r, r->canvas.v, false);
      ek_gpu_bind_bindless(cmd);
      ek_gpu_set_scissor(cmd, 0, 0, target->width, target->height);
      ek_render_batch_uniform_t full = { .m0 = { 1, 0, 0, 0 }, .m1 = { 0, 1, 0, 0 },
                                         .target_size = { (f32)target->width, (f32)target->height } };
      ek_render_draw_own(r, cmd, &full, &r->canvas_quad, &word, 1);
    } else if (r->canvas.v && t == r->screen_target) {
      ek_render_batch_t quad = { .first = r->total, .count = 1, .rank = t, .view = ~0u };
      quad.textures[ek_handle_index(r->canvas.v) & (EK_GPU_TEXTURE_SLOTS - 1u)] = r->canvas.v;
      ek_render_bind_batch(r, cmd, &quad, format, target, &bound, &view_uniform);
      ek_render_draw(r, cmd, &view_uniform, quad.first, 1);
    }

    u32 lane = 0;
    const ek_render_batch_t *b;
    while ((b = ek_render_merge_peek(r, &merge, &lane)) && b->rank == t) {
      merge.at[lane]++;
      if (b->blend == EK_RENDER_BLEND_BLUR) {
        if (target_blur || offscreen) ek_render_do_blur(r, cmd, b, texture, format, target, &view_uniform);
        bound = (ek_render_bound_t){0}; // the pass started again: bind everything anew
        continue;
      }
      ek_render_bind_batch(r, cmd, b, format, target, &bound, &view_uniform);
      ek_render_draw(r, cmd, &view_uniform, b->first, b->count);
    }
    ek_gpu_pass_end(cmd);
    if (offscreen) { // onto the window
      ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
        .colors[0] = { .texture = ek_gpu_swapchain_texture(r->gpu), .load = EK_GPU_LOAD_DONT_CARE }, .color_count = 1 });
      ek_gpu_set_pipeline(cmd, r->pipelines[EK_RENDER_BLEND_OPAQUE][EK_RENDER_FORMAT_WINDOW]);
      u32 ts = ek_render_bind_one(r, cmd, r->blur_screen);
      ek_gpu_set_scissor(cmd, 0, 0, target->width, target->height);
      ek_render_batch_uniform_t full = { .m0 = { 1, 0, 0, 0 }, .m1 = { 0, 1, 0, 0 },
                                         .target_size = { (f32)target->width, (f32)target->height } };
      const f32 unit[4] = { 0, 0, 1, 1 };
      ek_render_sprite_t s = ek_render_own_sprite((ek_rect_t){ 0, 0, (f32)target->width, (f32)target->height }, unit,
                                                  EK_RENDER_KIND_TEXTURE, 0, 0);
      ek_render_draw_own(r, cmd, &full, &s, &ts, 1);
      ek_gpu_pass_end(cmd);
    }
  }
}

// The canvas quad's sprite and index (the last entry of the list).
static bool ek_render_canvas_quad(ek_render_t *r, u32 ww, u32 wh) {
  ek_render_letterbox(r, ww, wh, r->box);
  ek_gpu_transient_t quad = ek_gpu_transient_alloc(r->cmd, sizeof(ek_render_sprite_t));
  if (!quad.data) return false;
  ek_color_t white = EK_WHITE;
  ek_render_sprite_t s = { .p = { r->box[0], r->box[1] }, .e1 = { r->box[2], 0 }, .e3 = { 0, r->box[3] },
                           .uv01 = 0, .uv23 = 0xFFFFu | 0xFFFFu << 16 };
  EK_MEM_COPY(&s.color, &white, sizeof(s.color));
  EK_MEM_COPY(quad.data, &s, sizeof(s));
  r->canvas_quad = s;
  u32 block = sp_atomic_u32_add(&r->block_count, 1, SP_ATOMIC_RELAXED); // lanes leave one free
  r->blocks[block] = (u32)(quad.offset / 16u) | EK_RENDER_FORM_FULL << 30;
  u32 ts = ek_handle_index(r->canvas.v) & (EK_GPU_TEXTURE_SLOTS - 1u);
  r->indices[r->total] = block * EK_RENDER_CHUNK | ts << EK_RENDER_SLOT_SHIFT;
  return true;
}

// ---------------------------------------------------------------------------
// The frame

void ek_render_frame(ek_render_t *r, u32 window_width, u32 window_height) {
  u32 idx = ek_lane_idx();
  ek_render_lane_t *lane = &r->lanes[idx];

  // Narrow: every draw's place, the targets, the index list.
  u64 t0 = idx == 0 ? ek_platform_time_ns() : 0;
  if (idx == 0) {
    r->stats = (ek_render_stats_t){ .acquire_ns = r->begin_ns, .wait_ns = r->begin_ns };
    r->total = 0;
    r->ready = false;
    bool cls_full = false;
    u64 dropped = 0;
    for (u32 l = 0; l < r->lane_count; l++) {
      dropped += r->lanes[l].dropped;
      cls_full = cls_full || r->lanes[l].cls_full;
    }
    u64 total = ek_render_place(r);
    // Past frame memory: draw what fit, and say so when it starts (not every frame).
    if (r->cmd && dropped && !r->was_dropping) {
      EK_LOG(EK_LOG_WARN, "render", "{} draws dropped: past a frame's memory; drawing the {} that fit", sp_fmt_uint(dropped),
             sp_fmt_uint(total));
    }
    if (r->cmd) r->was_dropping = dropped != 0;
    r->stats.dropped = dropped;
    if (r->cmd && cls_full) {
      EK_LOG(EK_LOG_WARN, "render", "more than {} state and texture pairs in a frame; frame skipped",
             sp_fmt_uint(EK_RENDER_MAX_CLASSES));
    } else if (r->cmd) {
      ek_render_find_targets(r, window_width, window_height);
      ek_gpu_transient_t list = ek_gpu_transient_alloc(r->cmd, (total + 1u) * 4u);
      r->indices = list.data;
      r->indices_offset = list.offset;
      r->total = total;
      r->ready = list.data && (!r->canvas.v || ek_render_canvas_quad(r, window_width, window_height));
      if (!r->ready) r->total = 0;
      if (r->ready) ek_render3d_prepare(r, r->r3d);
      u64 sig_or = 0, sig_and = ~(u64)0;
      r->depth_min = 1e30f;
      r->depth_max = -1e30f;
      for (u32 l = 0; l < r->lane_count; l++) {
        sig_or |= r->lanes[l].sig_or;
        sig_and &= r->lanes[l].sig_and;
        r->depth_min = EK_MIN(r->depth_min, r->lanes[l].depth_min);
        r->depth_max = EK_MAX(r->depth_max, r->lanes[l].depth_max);
      }
      r->sorting = sig_or != sig_and;
      r->narrow = r->total < EK_RENDER_NARROW || r->lane_count == 1;
      ek_render_classes(r, sig_or, sig_and);
      if (r->sorting) ek_render_reserve(r, r->total);
    }
    r->stats.quads = r->total;
    r->stats.place_ns = ek_platform_time_ns() - t0;
    t0 = ek_platform_time_ns();
  }
  ek_lane_sync();

  // 3D: sorting many meshes into draws goes wide (lane 0 asked in prepare;
  // its time counts in prepare3d_ns and, being in this phase, in copy_ns).
  if (r->ready) ek_render3d_prepare_wide(r, r->r3d);
  if (r->ready) ek_render_splat_wide(r, r->r3d); // the lanes sort splats on the CPU path

  // Order and batch.
  if (r->total && r->narrow) {
    if (idx == 0) {
      ek_render_lane_t *into = &r->lanes[0];
      if (!r->sorting) {
        ek_render_batch_direct_all(r, into);
      } else {
        for (u32 l = 0; l < r->lane_count; l++) ek_render_keys(r, &r->lanes[l]);
        if (r->packed) {
          ek_sort_u64(r->keys, NULL, r->tmp_keys, NULL, r->total, 32u, 32u + r->sort_hi - r->sort_lo);
        } else {
          ek_sort_u64(r->keys, r->values, r->tmp_keys, r->tmp_values, r->total, r->sort_lo, r->sort_hi);
        }
        ek_render_batch_sorted(r, into, 0, r->total);
      }
    }
  } else if (r->total && !r->sorting) {
    ek_render_batch_direct(r, lane, lane);
  } else if (r->total) {
    ek_render_keys(r, lane);
    ek_lane_sync();
    if (r->packed) {
      ek_sort_u64_wide(r->keys, NULL, r->tmp_keys, NULL, r->total, 32u, 32u + r->sort_hi - r->sort_lo, r->hist);
    } else {
      ek_sort_u64_wide(r->keys, r->values, r->tmp_keys, r->tmp_values, r->total, r->sort_lo, r->sort_hi, r->hist);
    }
    ek_range_t range = ek_lane_range(r->total);
    ek_render_batch_sorted(r, lane, range.min, range.max);
  }
  ek_lane_sync(); // every lane is done ordering and batching

  // Narrow: the window's image, the passes, submit. (The WebGPU backend
  // records on one lane by design; Vulkan gets a command buffer per lane
  // when passes are long.)
  if (idx == 0) {
    r->stats.copy_ns = ek_platform_time_ns() - t0;
    if (r->cmd) {
      t0 = ek_platform_time_ns();
      bool image = r->ready && ek_gpu_frame_acquire(r->gpu, r->cmd, window_width, window_height);
      r->stats.acquire_ns += ek_platform_time_ns() - t0;
      t0 = ek_platform_time_ns();
      for (u32 i = 0; i < r->pass_count; i++) r->passes[i].fn(r->cmd, image, r->passes[i].user);
      if (image) ek_render_record(r, r->cmd);
      r->stats.record_ns = ek_platform_time_ns() - t0;
      t0 = ek_platform_time_ns();
      ek_gpu_frame_end(r->gpu, r->cmd);
      r->stats.submit_ns = ek_platform_time_ns() - t0;
      r->cmd = NULL;
    }
    // Every lane's recording is emptied here, by lane 0: the others don't
    // touch theirs again until the next frame's draws, which start after this.
    for (u32 l = 0; l < r->lane_count; l++) ek_render_lane_reset(&r->lanes[l]);
    ek_render3d_reset(r, r->r3d);
    r->begun = false;
  }
}
