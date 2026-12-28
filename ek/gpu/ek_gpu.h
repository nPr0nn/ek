#ifndef EK_GPU_H
#define EK_GPU_H

#include "platform/ek_platform.h"

// The GPU interface (RHI). It sits at WebGPU's level of abstraction so the
// Vulkan, D3D12, Metal and WebGPU backends can share one renderer.
//
// - Resources are generational handles; a zeroed handle is null.
// - Creation can fail: it returns a null handle (or NULL) and logs why.
//   Per-frame calls return nothing and assert on misuse.
// - Backends track image layouts and barriers; callers never see them.
// - Clip space is y-up with depth 0..1 on every backend.
// - Viewport and scissor are not pipeline state: a pass sets them to cover
//   its targets.
// - Per-draw data lives in the frame's transient memory and is bound at
//   group (set) 0 for every pipeline:
//     binding 0: uniform buffer, EK_GPU_UNIFORM_RANGE bytes, dynamic offset
//     binding 1: read-only storage buffer, EK_GPU_STORAGE_RANGE bytes, dynamic offset
//     binding 2: read-only storage buffer over the whole frame's transient
//                memory from offset 0: data written once (during recording,
//                say) and found by its transient offset
//     binding 3: read-only storage buffer, global buffer 0
//                (ek_gpu_set_global_buffer): persistent data every draw
//                can read, such as glyph curves
//     binding 4: read-only storage buffer, global buffer 1 (mesh vertices)
//     bindings 5 to 8: the bound buffers (ek_gpu_bind_buffers): storage
//                buffers read-only in render pipelines, read-write in compute
//                ones (Bento's [[storage(4)]] to [[storage(7)]])
//   (shaders/ek_shared.slang declares them). This is the per-draw slot of the
//   design's binding convention. Compute pipelines see the same group 0;
//   they write only to the bound buffers, never to transient memory.
// - Group (set) 1 is EK_GPU_TEXTURE_SLOTS textures (bindings 0..7), a depth
//   texture (8) for shadow maps, and EK_GPU_RAW_SLOTS raw textures (9, 10):
//   read texel by texel, never filtered, so a scene's depth can be read there
//   while a shadow map sits in the depth slot. Group 2 is the textures'
//   samplers (0..7) and a comparison sampler (8). Set both with
//   ek_gpu_bind_textures(_pro). Group 3 holds the bindless arrays.
// - Triangles facing the viewer wind counter-clockwise (in y-up clip space).
// - Pipelines pull their own vertices from storage buffers (no vertex
//   layouts); in indexed draws SV_VertexID is the index (base_vertex is 0:
//   see ek_gpu_draw_indexed).
// - Textures are sampleable outside the passes that render into them: a pass
//   leaves its texture targets ready to sample (the backend handles layouts).

typedef struct ek_gpu ek_gpu_t;
typedef struct ek_gpu_loader ek_gpu_loader_t;
typedef struct ek_gpu_cmd ek_gpu_cmd_t; // commands for one frame

typedef struct { u32 v; } ek_gpu_shader_h;
typedef struct { u32 v; } ek_gpu_pipeline_h;
typedef struct { u32 v; } ek_gpu_texture_h;
typedef struct { u32 v; } ek_gpu_sampler_h;
typedef struct { u32 v; } ek_gpu_buffer_h;

// Live textures, render targets included (swapchain images count too).
#define EK_GPU_MAX_TEXTURES 4096u
#define EK_GPU_BINDLESS_TEXTURES EK_GPU_MAX_TEXTURES // must match ek_shared.slang
#define EK_GPU_BINDLESS_SAMPLERS 64u                 // must match ek_shared.slang

// Vulkan only guarantees 4 color attachments.
#define EK_GPU_MAX_COLOR_TARGETS 4u

// Transient memory: per frame in flight, bump-allocated, reset each frame.
// Offsets are 256-byte aligned (WebGPU's dynamic offset alignment, and the
// most any Vulkan device asks for).
#define EK_GPU_TRANSIENT_BYTES EK_MB(64) // WebGPU's default binding limit is 128 MB: binding 2 fits
#define EK_GPU_TEXTURE_SLOTS   8u        // WebGPU guarantees 16 textures and 16 samplers per stage
#define EK_GPU_RAW_SLOTS       2u        // textures read by texel, never filtered (ek_gpu_texture_bindings_t.raw)
#define EK_GPU_TRANSIENT_ALIGN 256u
#define EK_GPU_UNIFORM_RANGE   8192u // Vulkan guarantees 16 KB, WebGPU 64 KB: a 3D scene's lights and shadow views fit
#define EK_GPU_STORAGE_RANGE   EK_MB(1)

typedef enum {
  EK_GPU_FORMAT_UNDEFINED = 0,
  EK_GPU_FORMAT_RGBA8_UNORM,
  EK_GPU_FORMAT_RGBA8_SRGB,
  EK_GPU_FORMAT_BGRA8_UNORM,
  EK_GPU_FORMAT_BGRA8_SRGB,
  EK_GPU_FORMAT_R8_UNORM,      // one channel: coverage, distance fields (textures only, not swapchains)
  EK_GPU_FORMAT_RGBA16_FLOAT,  // HDR colour
  EK_GPU_FORMAT_DEPTH32_FLOAT, // depth targets; sampled through the depth slot (shadow maps)
} ek_gpu_format_t;

// Bytes per texel.
static inline u32 ek_gpu_format_bytes(ek_gpu_format_t format) {
  switch (format) {
    case EK_GPU_FORMAT_UNDEFINED:    return 0;
    case EK_GPU_FORMAT_R8_UNORM:     return 1;
    case EK_GPU_FORMAT_RGBA16_FLOAT: return 8;
    default:                         return 4;
  }
}

static inline bool ek_gpu_format_is_depth(ek_gpu_format_t format) { return format == EK_GPU_FORMAT_DEPTH32_FLOAT; }

// Depth tests and comparison samplers: pass when "new OP stored". NONE: no
// test (pipelines) or no comparison (samplers).
typedef enum {
  EK_GPU_COMPARE_NONE = 0,
  EK_GPU_COMPARE_LESS,
  EK_GPU_COMPARE_LESS_EQUAL,
  EK_GPU_COMPARE_GREATER, // reverse-Z depth tests (ek_math.h): nearer is greater
  EK_GPU_COMPARE_GREATER_EQUAL,
  EK_GPU_COMPARE_EQUAL,
  EK_GPU_COMPARE_NOT_EQUAL,
  EK_GPU_COMPARE_ALWAYS,
  EK_GPU_COMPARE_NEVER,
  EK_GPU_COMPARE_COUNT
} ek_gpu_compare_t;

typedef enum {
  EK_GPU_CULL_NONE = 0,
  EK_GPU_CULL_BACK, // clockwise triangles (facing away)
  EK_GPU_CULL_FRONT,
} ek_gpu_cull_t;

typedef enum {
  EK_GPU_TOPOLOGY_TRIANGLES = 0,
  EK_GPU_TOPOLOGY_LINES,
} ek_gpu_topology_t;

typedef enum {
  EK_GPU_INDEX_U32 = 0,
  EK_GPU_INDEX_U16,
} ek_gpu_index_t;

typedef enum {
  EK_GPU_LOAD_CLEAR = 0,
  EK_GPU_LOAD_LOAD,
  EK_GPU_LOAD_DONT_CARE,
} ek_gpu_load_t;

typedef enum {
  EK_GPU_STORE_STORE = 0,
  EK_GPU_STORE_DONT_CARE,
} ek_gpu_store_t;

typedef struct {
  f32 r, g, b, a;
} ek_gpu_color_t;

// How frames reach the screen. Each falls back to the next one the driver
// has, ending at vsync (the only mode every driver must offer).
typedef enum {
  EK_GPU_PRESENT_VSYNC = 0,     // wait for the display: no tearing, steady
  EK_GPU_PRESENT_LOW_LATENCY,   // the newest finished frame at each refresh (mailbox): no tearing, less lag
  EK_GPU_PRESENT_IMMEDIATE,     // right away: least lag, may tear
} ek_gpu_present_t;

typedef struct {
  const ek_gpu_loader_t *loader; // from ek_gpu_loader_open
  ek_native_window_t window;
  bool validation; // debug layers, when they are installed
  // Which GPU: "discrete", "integrated", or part of the device name (any case).
  // Empty prefers a discrete GPU.
  sp_str_t device;
  // Present with the framebuffer's alpha (premultiplied) for a transparent
  // window. Drivers that can't log a warning and present opaque.
  bool transparent;
  // Draw into offscreen images instead of the window: no surface, no
  // presenting, no vsync (frames go as fast as the GPU allows). The "swapchain
  // texture" is an RGBA8 sRGB image of the size frame_begin asks for. For
  // automated runs: replays, screenshots, CI. window may be empty.
  bool headless;
  ek_gpu_present_t present;
  bool no_pacing; // ek_gpu_frame_pace only watches (EK_PRESENT_WAIT=0, to compare)
  bool no_bindless; // no bindless textures even where the device has them (EK_BINDLESS=0, to compare)
  // Log the driver's statistics of each pipeline's compiled shaders (registers, instructions, spills: whatever it
  // reports) where it can (Vulkan: VK_KHR_pipeline_executable_properties). EK_SHADER_STATS=1; to compare shaders.
  bool shader_stats;
  // Buffers and textures past this many bytes together are refused (0: whatever the GPU gives). EK_GPU_MOST, in MB: to
  // see what a program does on a GPU without room.
  u64 most;
} ek_gpu_desc_t;

typedef struct {
  sp_mem_slice_t code; // the backend's format: SPIR-V for Vulkan (or a shader pack: ek_gpu_pack.h)
} ek_gpu_shader_desc_t;

typedef struct {
  ek_gpu_shader_h shader;
  sp_str_t entry;
} ek_gpu_stage_t;

// Shaders output premultiplied colour for all but NONE.
typedef enum {
  EK_GPU_BLEND_NONE = 0,      // src: opaque
  EK_GPU_BLEND_PREMULTIPLIED, // src + dst * (1 - src.a)
  EK_GPU_BLEND_ADDITIVE,      // src + dst
  EK_GPU_BLEND_MULTIPLY,      // src * dst + dst * (1 - src.a)
  EK_GPU_BLEND_COUNT
} ek_gpu_blend_t;

// Textures: 2D, with mip_count levels (level k is max(1, width >> k) by
// max(1, height >> k)); ek_gpu_mip_count gives a full chain's. Textures with
// more than one level are sampled only: not render targets, depth or
// multisampled.
enum {
  EK_GPU_TEXTURE_RENDER_TARGET = 1u << 0, // a pass may render into it (every texture can be sampled)
};

// Depth textures are render targets whatever usage says. Multisampled
// textures (samples 4) are render targets only: never sampled, written or
// uploaded to, they start undefined (clear them in their first pass) and
// resolve into a single-sampled texture at the end of a pass.
typedef struct {
  u32 width, height;
  ek_gpu_format_t format;
  u32 usage;     // EK_GPU_TEXTURE_*
  u32 samples;   // 1 or 4; 0 counts as 1
  u32 mip_count; // 0 counts as 1
} ek_gpu_texture_desc_t;

static inline u32 ek_gpu_mip_count(u32 width, u32 height) {
  u32 n = 1, m = width > height ? width : height;
  while (m > 1u) {
    m >>= 1;
    n++;
  }
  return n;
}

typedef enum {
  EK_GPU_FILTER_LINEAR = 0,
  EK_GPU_FILTER_NEAREST,
} ek_gpu_filter_t;

typedef enum {
  EK_GPU_WRAP_CLAMP = 0,
  EK_GPU_WRAP_REPEAT,
  EK_GPU_WRAP_MIRROR,
} ek_gpu_wrap_t;

typedef struct {
  ek_gpu_filter_t filter;   // minification and magnification
  ek_gpu_wrap_t wrap;       // both directions
  ek_gpu_compare_t compare; // not NONE: a comparison sampler, for the depth slot only
  bool mipmaps;             // blends between levels (trilinear); else samples level 0 only
  u32 anisotropy;           // 0 or 1: off; up to 16 (clamped to the device's), with mipmaps and linear filtering
} ek_gpu_sampler_desc_t;

// A pipeline matches the passes it draws in: color formats, depth format and
// sample count.
typedef struct {
  ek_gpu_stage_t vertex;
  ek_gpu_stage_t fragment; // shader 0: no fragment stage (depth-only passes, color_count 0)
  ek_gpu_format_t color_formats[EK_GPU_MAX_COLOR_TARGETS];
  u32 color_count;      // 0 to EK_GPU_MAX_COLOR_TARGETS; 0 needs a depth format
  ek_gpu_blend_t blend; // the same for every color target
  ek_gpu_format_t depth_format;   // UNDEFINED: for passes without depth
  ek_gpu_compare_t depth_compare; // NONE: every fragment passes
  bool depth_write;
  // Depth offsets for shadow maps, added to the fragment's depth: constant (in
  // steps of the depth format; WebGPU rounds to whole steps) and per unit of
  // slope. Reverse-Z: negative values push away from the viewer.
  f32 depth_bias;
  f32 depth_bias_slope;
  ek_gpu_cull_t cull;
  ek_gpu_topology_t topology;
  u32 samples; // 1 or 4; 0 counts as 1
  bool bindless; // group 3 is the bindless arrays (ek_gpu_bindless); its shaders leave groups 1 and 2 alone
} ek_gpu_pipeline_desc_t;

// A compute pipeline: one entry point. It sees group 0 (and no textures).
typedef struct {
  ek_gpu_stage_t compute;
} ek_gpu_compute_desc_t;

// A piece of the frame's transient memory. data is CPU-writable until
// ek_gpu_frame_end; offset is what ek_gpu_bind takes. data is NULL when the
// frame's transient memory ran out.
typedef struct {
  void *data;
  u64 offset;
  u64 size;
} ek_gpu_transient_t;

typedef struct {
  ek_gpu_texture_h texture;
  ek_gpu_load_t load;
  ek_gpu_store_t store;
  ek_gpu_color_t clear;
  // For a multisampled texture: a single-sampled texture of the same size
  // and format (or the swapchain's) that gets the average of its samples at
  // the end of the pass. 0: none.
  ek_gpu_texture_h resolve;
} ek_gpu_color_target_t;

typedef struct {
  ek_gpu_texture_h texture; // 0: no depth
  ek_gpu_load_t load;
  ek_gpu_store_t store;
  f32 clear; // reverse-Z clears to 0
} ek_gpu_depth_target_t;

// All targets share one size and sample count. A pass may have no colour
// targets when it has depth (shadow maps).
typedef struct {
  ek_gpu_color_target_t colors[EK_GPU_MAX_COLOR_TARGETS];
  u32 color_count;
  ek_gpu_depth_target_t depth;
} ek_gpu_pass_desc_t;

// Groups 1 and 2 in full: group 1 the textures (bindings 0-7) and the depth
// texture (8), group 2 the samplers (0-7) and depth_sampler (8). depth 0: a
// 1x1 texture at depth 0; depth_sampler 0: a
// GREATER_EQUAL comparison sampler, so with reverse-Z a shadow map tells
// whether a fragment is at least as near the light as the stored depth.
typedef struct {
  ek_gpu_texture_h textures[EK_GPU_TEXTURE_SLOTS];
  ek_gpu_sampler_h samplers[EK_GPU_TEXTURE_SLOTS];
  ek_gpu_texture_h depth;         // a single-sampled DEPTH32_FLOAT texture
  ek_gpu_sampler_h depth_sampler; // a comparison sampler
  // Any single-sampled texture, depth included, for shaders that index texels
  // (tex[x, y]: no sampler). 0: a 1x1 texture at depth 0.
  ek_gpu_texture_h raw[EK_GPU_RAW_SLOTS];
} ek_gpu_texture_bindings_t;

#define EK_GPU_GLOBAL_BUFFERS 2u
#define EK_GPU_BOUND_BUFFERS 4u // group 0 bindings 5 to 8 (ek_gpu_bind_buffers)

// The memory of the buffers and textures made here, those waiting to be freed included; the driver's own and the
// window's images come on top.
typedef struct {
  u64 buffers, textures;
  u64 uploads; // transient memory, and what carries it to the GPU
  u64 peak;    // the most of all three together so far
  // Buffers and textures the GPU had no room for so far. On WebGPU the news comes some frames later: until then the
  // handle is a live one, and nothing can be drawn with it.
  u32 refused;
  bool lost;   // the device is gone and nothing will be drawn any more (WebGPU: the page has to start again)
} ek_gpu_memory_t;
ek_gpu_memory_t ek_gpu_memory(const ek_gpu_t *gpu);

// The driver's loader (Vulkan: the loader library), opened once for the process and kept: ek_gpu_window_kinds and
// ek_gpu_init take it, and it closes after ek_gpu_shutdown. Opening and closing it again would unload the drivers and
// load them again. NULL (and an error log) when there is no driver.
ek_gpu_loader_t *ek_gpu_loader_open(ek_arena_t *arena);
void             ek_gpu_loader_close(ek_gpu_loader_t *loader);
// scratch is only used during the call.
ek_gpu_t *ek_gpu_init(ek_arena_t *arena, ek_arena_t *scratch, const ek_gpu_desc_t *desc);
// The kinds of window this backend can draw to on this machine, bits 1 << ek_native_window_kind_t, before any window
// opens (so the platform picks a window system the GPU can use: a Vulkan layer may hide VK_KHR_wayland_surface).
// 0: unknown (no driver): any.
u32 ek_gpu_window_kinds(const ek_gpu_loader_t *loader, ek_arena_t *scratch);
void      ek_gpu_shutdown(ek_gpu_t *gpu); // waits for the GPU to finish first

ek_gpu_shader_h   ek_gpu_shader_create(ek_gpu_t *gpu, const ek_gpu_shader_desc_t *desc);
void              ek_gpu_shader_destroy(ek_gpu_t *gpu, ek_gpu_shader_h shader);
ek_gpu_pipeline_h ek_gpu_pipeline_create(ek_gpu_t *gpu, const ek_gpu_pipeline_desc_t *desc);
ek_gpu_pipeline_h ek_gpu_compute_pipeline_create(ek_gpu_t *gpu, const ek_gpu_compute_desc_t *desc);
void              ek_gpu_pipeline_destroy(ek_gpu_t *gpu, ek_gpu_pipeline_h pipeline);

// Textures start as transparent black (RGBA zero) and ready to sample.
ek_gpu_texture_h ek_gpu_texture_create(ek_gpu_t *gpu, const ek_gpu_texture_desc_t *desc);
// Writes a region from tightly packed rows of texels (ek_gpu_format_bytes
// each). On lane 0,
// outside passes; a frame being recorded sees the new texels. It waits for
// the GPU to finish with the texture: for loading, not every frame. False
// when the region doesn't fit.
bool ek_gpu_texture_write(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                          const void *texels);
// The same into a mip level (x, y, width and height in that level's texels).
bool ek_gpu_texture_write_pro(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 level, u32 x, u32 y, u32 width, u32 height,
                              const void *texels);
// Frames still in flight may use it: the backend frees it once they finish.
void ek_gpu_texture_destroy(ek_gpu_t *gpu, ek_gpu_texture_h texture);
// Dev hot reload: swaps src's backing image into dst (keeping dst's handle alive) and destroys src.
bool ek_gpu_texture_replace(ek_gpu_t *gpu, ek_gpu_texture_h dst, ek_gpu_texture_h src);
void ek_gpu_texture_size(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 *width, u32 *height);

ek_gpu_sampler_h ek_gpu_sampler_create(ek_gpu_t *gpu, const ek_gpu_sampler_desc_t *desc);
void             ek_gpu_sampler_destroy(ek_gpu_t *gpu, ek_gpu_sampler_h sampler);

// Storage buffers: persistent, in GPU memory, zeroed at creation; shaders
// read them as global buffers (group 0 bindings 3 and 4) or bound buffers
// (bindings 5 to 8, which compute shaders write), and any of them can hold
// indices (ek_gpu_set_index_buffer). Filled with ek_gpu_buffer_upload or by
// compute shaders. size is a multiple of 4.
ek_gpu_buffer_h ek_gpu_buffer_create(ek_gpu_t *gpu, u64 size);
// Writes size bytes at offset (both multiples of 4). Lane 0, outside passes;
// a frame being recorded sees the new bytes. Like ek_gpu_texture_write it may
// wait for the GPU: for loading, not every frame (ek_gpu_buffer_upload is
// the in-frame way). False when the range doesn't fit.
bool            ek_gpu_buffer_write(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 offset, const void *data, u64 size);
// Makes a buffer larger, keeping its handle and contents (the new part is undefined). Lane 0, between frames; it may
// wait for the GPU, and both sizes take memory while the old one is copied. False when there is no room: the buffer
// stays as it was. size: at least the current one, a multiple of 4.
bool            ek_gpu_buffer_grow(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 size);
// Frames still in flight may use it: the backend frees it once they finish.
void            ek_gpu_buffer_destroy(ek_gpu_t *gpu, ek_gpu_buffer_h buffer);
// Global buffer slot (0 or 1: group 0 binding 3 or 4) from the next
// ek_gpu_frame_begin on. 0: a small empty buffer (what every frame sees until
// this is called).
void            ek_gpu_set_global_buffer(ek_gpu_t *gpu, u32 slot, ek_gpu_buffer_h buffer);

// A frame in two steps, so transient memory is writable before the window's
// image is known (the renderer records sprites straight into it):
//
// ek_gpu_frame_begin waits for a free frame slot (at most ~100 ms) and starts
// its commands and transient memory. NULL: no slot came free; skip the frame.
//
// ek_gpu_frame_acquire gets the window's image, sized width x height. False:
// nothing to draw into this frame (zero-size window, swapchain out of date,
// or the compositor not taking frames, which waits at most ~100 ms); record
// no pass that targets it. Call it once, after recording into transient
// memory and before the first pass.
//
// ek_gpu_frame_end submits, and presents when the image was acquired.
// Before a frame reads its input: waits (at most ~100 ms) until at most queued frames wait to be shown, so the input
// is read as late as the display allows. 1: the frame before the last is on screen; the next has about one refresh for
// its work, the CPU's and the GPU's, and one that takes longer is missed. 2: one more refresh, and one more of delay. Without it a driver may queue
// as many frames as the swapchain has images (Mesa through XWayland: 3, about 50 ms at 60 Hz). Vulkan with
// VK_KHR_present_wait; elsewhere it returns at once. Returns the newest present known to be on screen (0: none known),
// counted like ek_gpu_frame_presented.
u64           ek_gpu_frame_pace(ek_gpu_t *gpu, u32 queued);
u64           ek_gpu_frame_presented(ek_gpu_t *gpu); // the last frame presented, 1, 2, ... (0: unknown)
// Milliseconds the GPU spent in a recent frame's passes and runs of compute dispatches (the newest whose times are
// back: two or three frames ago; waits for the window's image left out), or 0 where the device can't time them.
// Vulkan timestamps, WebGPU's timestamp-query (Chromium rounds them to 0.1 ms).
f32           ek_gpu_frame_time(ek_gpu_t *gpu);
// Copying a recent frame's frame memory to the GPU's own, in ms: beside the drawing, on its own queue, so not in
// ek_gpu_frame_time. 0 where the CPU and the GPU share memory (and on WebGPU).
f32           ek_gpu_copy_time(ek_gpu_t *gpu);
// The part of it spent in one zone's dispatches (ek_gpu_zone); 0 for zone 0 (not kept) or a zone the frame didn't use.
#define EK_GPU_ZONES 32u
f32           ek_gpu_zone_time(ek_gpu_t *gpu, u32 zone);
// True on an integrated GPU (one sharing the CPU's memory and power: laptops, most phones). WebGPU doesn't say:
// true there, the web's common case.
bool          ek_gpu_integrated(ek_gpu_t *gpu);
ek_gpu_cmd_t *ek_gpu_frame_begin(ek_gpu_t *gpu);
bool          ek_gpu_frame_acquire(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd, u32 width, u32 height);
void          ek_gpu_frame_end(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd);

// Takes effect at the next frame (the swapchain is rebuilt). Backends that
// don't choose (WebGPU: the browser presents) ignore it.
void ek_gpu_set_present(ek_gpu_t *gpu, ek_gpu_present_t present);

// Screenshots. A request before ek_gpu_frame_end makes that frame copy its
// swapchain image out; ek_gpu_screenshot_read then waits for that frame's GPU
// work and returns the pixels: RGBA8, sRGB-encoded as shown, rows packed
// (alpha 255 unless the window is transparent). False when no frame was
// captured since the request (nothing drawn, or the backend can't read its
// swapchain back: WebGPU for now). Read in the same frame, before the next
// ek_gpu_frame_begin; reading again that frame gives the same pixels (a
// screenshot and the video capture both take them).
typedef struct {
  u8 *rgba;
  u32 width, height;
} ek_gpu_image_t;

void ek_gpu_screenshot_request(ek_gpu_t *gpu);
bool ek_gpu_screenshot_waits(ek_gpu_t *gpu); // false (the web): nothing can wait for pixels, use ek_gpu_texture_read
bool ek_gpu_screenshot_read(ek_gpu_t *gpu, ek_arena_t *arena, ek_gpu_image_t *out);

// Asynchronous readback ring (live video capture): 4 host-visible staging
// buffers so the GPU never waits on a copy. request schedules this frame's
// image into a free ring slot at ek_gpu_frame_end; acquire returns a view
// directly into mapped host memory once the oldest slot's copy finishes (or
// waits when wait is true); release frees that slot back to the ring.
typedef struct {
  const u8 *pixels; // 4 bytes per pixel, tightly packed rows (RGBA or BGRA)
  u32 width, height;
  bool bgra;        // true: B,G,R,A byte order; false: R,G,B,A
  bool opaque;      // true: treat alpha as 255
  u64 tag;          // caller's frame tag
} ek_gpu_readback_t;

bool ek_gpu_readback_request(ek_gpu_t *gpu, u64 tag);
bool ek_gpu_readback_acquire(ek_gpu_t *gpu, ek_gpu_readback_t *out, bool wait);
void ek_gpu_readback_release(ek_gpu_t *gpu);
void ek_gpu_readback_discard(ek_gpu_t *gpu);

// Copies of textures (RGBA8) or the window's image (handle 0) out of the GPU, without waiting: asked for any time, made
// at the next ek_gpu_frame_end (after everything drawn; the window's, at the next one that has an image), ready a few
// frames later. Up to EK_GPU_READS at once; 0 when none is free or the texture can't be read. take copies rows of RGBA
// bytes, packed, and frees the ticket. Textures come as they are: premultiplied.
#define EK_GPU_READS 8u
typedef enum { EK_GPU_READ_PENDING = 0, EK_GPU_READ_READY, EK_GPU_READ_FAILED } ek_gpu_read_t;
u32           ek_gpu_texture_read(ek_gpu_t *gpu, ek_gpu_texture_h texture);
// The same for size bytes of a buffer from offset (both multiples of 4), as they are once the frame's commands ran
// (compute results): poll gives width size / 4 and height 1, take copies the size bytes.
u32           ek_gpu_buffer_read(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 offset, u64 size);
ek_gpu_read_t ek_gpu_read_poll(ek_gpu_t *gpu, u32 ticket, u32 *width, u32 *height);
bool          ek_gpu_read_take(ek_gpu_t *gpu, u32 ticket, u8 *rgba);
void          ek_gpu_read_free(ek_gpu_t *gpu, u32 ticket);

// Hardware H.264 video encoder (Vulkan Video on GPUs that offer it; unsupported
// on WebGPU). Takes planar I420 frames and produces Annex B H.264 NALUs (with
// SPS + PPS prepended on keyframes) for ek_mp4_video. Create/destroy on lane 0;
// encode may run on the capture encoder thread.
typedef struct ek_gpu_video_enc ek_gpu_video_enc_t;

typedef struct {
  u32 width, height; // even pixels
  u32 quality;       // 1..100 (quantizer 51..14); 0: 70
  u32 gop;           // frames between IDR keyframes; 0: 60
  f32 fps;           // nominal framerate for VUI; 0: 60
} ek_gpu_video_enc_desc_t;

bool                ek_gpu_video_encode_supported(ek_gpu_t *gpu);
ek_gpu_video_enc_t *ek_gpu_video_enc_create(ek_gpu_t *gpu, ek_arena_t *arena, const ek_gpu_video_enc_desc_t *desc);
bool                ek_gpu_video_enc_encode(ek_gpu_video_enc_t *enc, const u8 *y, const u8 *u, const u8 *v,
                                            sp_mem_slice_t *out, bool *keyframe);
void                ek_gpu_video_enc_destroy(ek_gpu_video_enc_t *enc);

// The image acquired by ek_gpu_frame_begin; valid until ek_gpu_frame_end.
ek_gpu_texture_h ek_gpu_swapchain_texture(ek_gpu_t *gpu);
ek_gpu_format_t  ek_gpu_swapchain_format(ek_gpu_t *gpu);

// The file extension of this backend's cooked shaders: ".spv" (Vulkan),
// ".wgsl" (WebGPU). A shader cooks to one file per backend.
sp_str_t ek_gpu_shader_extension(ek_gpu_t *gpu);

// Between ek_gpu_frame_begin and ek_gpu_frame_end; any lane may call it
// (lock-free bump allocation). Logs and returns NULL data when full.
ek_gpu_transient_t ek_gpu_transient_alloc(ek_gpu_cmd_t *cmd, u64 size);

// Uploads inside a frame, from its transient memory (src, written by the
// CPU) into a texture region (tightly packed rows) or a buffer range (offset
// and size multiples of 4). Lane 0, outside passes and before the frame's
// first pass. Nothing waits: frames already submitted finish reading first
// (Vulkan: a barrier; WebGPU: queue order), and this frame's passes see the
// new data. False when the region doesn't fit or src is too small.
bool ek_gpu_texture_upload(ek_gpu_cmd_t *cmd, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                           ek_gpu_transient_t src);
bool ek_gpu_buffer_upload(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset, ek_gpu_transient_t src);
// Many ranges into one buffer behind a single pair of barriers, for a frame that streams hundreds of small pieces. The
// ranges must not overlap. False, and nothing copied, when any range doesn't fit.
typedef struct {
  ek_gpu_transient_t src;
  u64 offset; // in the buffer
} ek_gpu_buffer_region_t;
bool ek_gpu_buffer_upload_regions(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, const ek_gpu_buffer_region_t *regions,
                                  u32 count);

void ek_gpu_pass_begin(ek_gpu_cmd_t *cmd, const ek_gpu_pass_desc_t *desc);
void ek_gpu_pass_end(ek_gpu_cmd_t *cmd);
// A render pipeline inside a pass, a compute pipeline outside one.
void ek_gpu_set_pipeline(ek_gpu_cmd_t *cmd, ek_gpu_pipeline_h pipeline);
// Binds per-draw data (see the top of this file): uniform at binding 0 and
// storage at binding 1, each from its offset. A zero transient binds offset 0,
// and so does every pass until its first ek_gpu_bind. Outside a pass it binds
// for the following dispatches.
void ek_gpu_bind(ek_gpu_cmd_t *cmd, ek_gpu_transient_t uniform, ek_gpu_transient_t storage);
// Buffers at group 0 bindings 5 to 8, whole, for the following draws (inside a pass) or dispatches (outside); 0: a
// small empty buffer. They stay until the next call, or until a pass begins or ends (each starts with none). Keep
// the offsets of the last ek_gpu_bind.
void ek_gpu_bind_buffers(ek_gpu_cmd_t *cmd, const ek_gpu_buffer_h buffers[EK_GPU_BOUND_BUFFERS]);
// Runs the compute pipeline set (outside passes) over x * y * z workgroups. Its writes are seen by everything
// recorded after it (later dispatches, draws, index reads, buffer reads); what was recorded before it finished
// reading first.
void ek_gpu_dispatch(ek_gpu_cmd_t *cmd, u32 x, u32 y, u32 z);
// The same with x, y and z read on the GPU from three u32s of a buffer (offset: a multiple of 4), as an earlier
// dispatch wrote them. Not a buffer bound to this dispatch (WebGPU refuses it).
void ek_gpu_dispatch_indirect(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset);
// What the dispatches from here on are timed as: 1 to EK_GPU_ZONES - 1, 0 (each frame's start) for none. A change
// between dispatches costs two timestamps, and a frame has 256 timed spans (64 on the web): name stages, not single dispatches.
void ek_gpu_zone(ek_gpu_cmd_t *cmd, u32 zone);
// Groups 1 and 2 for the following draws: EK_GPU_TEXTURE_SLOTS textures and
// their samplers (sets of their own: a change of textures alone binds one), all live and single-sampled colour textures (repeat one to fill
// unused slots). Inside a pass; none may be a target of that pass. The plain
// call leaves the depth slot at its default.
void ek_gpu_bind_textures(ek_gpu_cmd_t *cmd, const ek_gpu_texture_h textures[EK_GPU_TEXTURE_SLOTS],
                          const ek_gpu_sampler_h samplers[EK_GPU_TEXTURE_SLOTS]);
void ek_gpu_bind_textures_pro(ek_gpu_cmd_t *cmd, const ek_gpu_texture_bindings_t *bindings);

// Bindless textures (Vulkan with descriptor indexing; WebGPU has none): every
// sampleable colour texture and every sampler also sits in one of two arrays,
// which pipelines made with .bindless see as group 3 (textures at binding 0,
// EK_GPU_BINDLESS_TEXTURES of them; samplers at binding 2,
// EK_GPU_BINDLESS_SAMPLERS, comparison samplers among them), indexed in the shader: draws stop rebinding
// textures between them. A destroyed texture's place is reused only once the
// frames that could read it are done.
bool ek_gpu_bindless(ek_gpu_t *gpu);
u32  ek_gpu_texture_index(ek_gpu_t *gpu, ek_gpu_texture_h texture); // its place in the texture array
u32  ek_gpu_sampler_index(ek_gpu_t *gpu, ek_gpu_sampler_h sampler); // its place in the sampler array
void ek_gpu_bind_bindless(ek_gpu_cmd_t *cmd); // group 3 = the arrays, for the following draws
// Draws outside the rectangle (target pixels, from the top left) are cut.
// A pass starts with it covering its targets.
void ek_gpu_set_scissor(ek_gpu_cmd_t *cmd, s32 x, s32 y, u32 width, u32 height);
// Where clip space lands in the pass's targets, in pixels from the top left
// (tiles of a shadow atlas); every pass starts with the whole target. Leaves
// the scissor as it is.
void ek_gpu_set_viewport(ek_gpu_cmd_t *cmd, s32 x, s32 y, u32 width, u32 height);
// first_instance must be 0: SV_InstanceID counts from 0 on Vulkan but from
// first_instance on WebGPU. Offset the storage binding instead.
void ek_gpu_draw(ek_gpu_cmd_t *cmd, u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance);
// The indices of following ek_gpu_draw_indexed calls, from offset bytes into a
// buffer (a multiple of 4). buffer 0: the frame's transient memory, offset
// being an ek_gpu_transient_t's. Inside a pass.
void ek_gpu_set_index_buffer(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset, ek_gpu_index_t type);
// Instances count from 0 (see ek_gpu_draw). base_vertex must be 0: Slang's
// SV_VertexID leaves it out on Vulkan, WGSL's vertex_index adds it. Offset
// the vertices in the shader instead.
void ek_gpu_draw_indexed(ek_gpu_cmd_t *cmd, u32 index_count, u32 instance_count, u32 first_index, s32 base_vertex);

#endif
