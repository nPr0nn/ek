#ifndef EK_RENDER_H
#define EK_RENDER_H

#include "base/ek_lane.h"
#include "base/ek_math.h"
#include "base/ek_sort.h"
#include "gpu/ek_gpu.h"
#include "render/ek_mesh.h"
#include "render/ek_environment.h"
#include "render/ek_surfel.h"

// The 2D renderer: draw calls record, they don't draw. Each lane writes its
// sprites straight into the frame's GPU memory (no locks, no copies later);
// once a frame, ek_render_frame orders them (by index: sprites never move)
// and batches them wide, and lane 0 records the passes.
//
// Order. Draws go to a target: a texture, the default target (the canvas
// when there is one, else the window), or the window over the canvas. Within
// a target they sort by layer, then depth, then the order the program issued
// them, whichever lane ran the code (ek_lane_order): the same picture on any
// lane count. Views change only the camera and the target, so a
// view's draws interleave with the rest by that order.
//
// Batching. Neighbours in that order that share camera, blend and clip
// rectangle become one instanced draw (up to 65536 sprites), across up to 8
// textures (each takes slot handle-index mod 8; a clash starts a new draw).
// A frame holds 2M sprites that repeat a few sizes and texture parts, about 1.2M that
// are all different (frame memory, EK_GPU_TRANSIENT_BYTES); past that, later draws are dropped (with a warning) and the rest drawn.
//
// Colour. The API's colours are sRGB with straight alpha (the shader makes
// them linear and premultiplied); textures are premultiplied (in linear
// light) when uploaded, so filtering has no dark fringes, and everything
// blends premultiplied on sRGB targets.
//
// render/ builds on gpu/ (the RHI): the one include between L2 services.

typedef struct ek_render ek_render_t;

typedef enum {
  EK_RENDER_BLEND_ALPHA = 0, // over: the default
  EK_RENDER_BLEND_ADD,       // light: dst + src
  EK_RENDER_BLEND_MULTIPLY,  // shade: dst * src
  EK_RENDER_BLEND_OPAQUE,    // replace
  EK_RENDER_BLEND_COUNT
} ek_render_blend_t;

typedef struct {
  bool on;
  ek_rect_t rect; // target pixels, from the top left; unaffected by cameras
} ek_render_clip_t;

typedef enum {
  EK_RENDER_CANVAS_INTEGER = 0, // the largest whole scale that fits, nearest filtering: pixel-perfect
  EK_RENDER_CANVAS_FIT,         // as large as fits, keeping the aspect ratio, linear filtering
  EK_RENDER_CANVAS_STRETCH,     // fills the window, distorting it
} ek_render_canvas_scale_t;

typedef struct {
  ek_gpu_texture_h target; // a render target texture; 0: the default target
  bool screen;             // the window itself, over the canvas (UI at window pixels); same as default without one. Not with target
  bool has_camera;
  ek_camera2d_t camera;
  bool clear;              // clear the target before its first draw this frame (the default and screen targets: the colour)
  ek_color_t clear_color;
} ek_render_view_desc_t;

// Passes an engine extension records into the frame before the renderer's own (ek_extend.h): lane 0, once a frame that
// has a GPU frame slot. visible: the window takes this frame (else only uploads make sense).
#define EK_RENDER_MAX_PASSES 8u
typedef void ek_render_passes_fn_t(ek_gpu_cmd_t *cmd, bool visible, void *user);

// Loads the sprite shader for the GPU's backend (data/shaders/sprite.spv or
// .wgsl) and makes its pipelines. Call on lane 0 with the lane group running.
// NULL (and a log) on failure.
ek_render_t *ek_render_init(ek_arena_t *arena, ek_platform_t *platform, ek_gpu_t *gpu);
void         ek_render_shutdown(ek_render_t *r);
bool         ek_render_passes_add(ek_render_t *r, ek_render_passes_fn_t *fn, void *user); // false: EK_RENDER_MAX_PASSES are set
void         ek_render_passes_remove(ek_render_t *r, ek_render_passes_fn_t *fn, void *user);
// The frame being recorded, between ek_render_begin and ek_render_frame; NULL: none (no frame slot came free).
ek_gpu_cmd_t *ek_render_cmd(ek_render_t *r);

// Textures. Lane 0, outside ek_render_frame. texels: rows of sRGB RGBA bytes
// with straight alpha (NULL: transparent black); they are premultiplied on
// the way to the GPU.
ek_gpu_texture_h ek_render_texture_create(ek_render_t *r, u32 width, u32 height, const u8 *texels, bool render_target);
enum {
  EK_RENDER_TEXTURE_TARGET = 1u << 0,  // views can draw into it
  EK_RENDER_TEXTURE_MIPMAPS = 1u << 1, // a full mip chain, made on the CPU (in linear light), sampled trilinear
                                       // (3D: anisotropic too; 2D: the level of a sprite's size on the target)
  EK_RENDER_TEXTURE_LINEAR = 1u << 2,  // data, not colour (normal maps, metal-rough): RGBA8 unorm, not premultiplied
};
ek_gpu_texture_h ek_render_texture_create_pro(ek_render_t *r, u32 width, u32 height, const u8 *texels, u32 flags);
// The sampler a texture's filter, wrap and mipmaps ask for.
ek_gpu_sampler_h ek_render_sampler(const ek_render_t *r, ek_gpu_texture_h texture);
bool             ek_render_texture_update(ek_render_t *r, ek_gpu_texture_h texture, const u8 *texels);
// The global buffer every draw can read (group 0 binding 3: Slug glyphs).
// Lane 0, once. Uploads: lane 0, between ek_render_begin and ek_render_frame,
// inside the frame.
bool ek_render_global_create(ek_render_t *r, u64 bytes);
bool ek_render_global_upload(ek_render_t *r, u64 offset, const void *data, u64 size);
// A texture of another format, its texels taken as they are (R8 coverage,
// RGBA8 linear fields); starts transparent.
ek_gpu_texture_h ek_render_texture_create_raw(ek_render_t *r, u32 width, u32 height, ek_gpu_format_t format);
// Lane 0, between ek_render_begin and ek_render_frame: rows of pixels
// (stride bytes apart) into a region, inside this frame (no waits). False
// when there is no frame or no frame memory: try again next frame.
bool             ek_render_texture_upload(ek_render_t *r, ek_gpu_texture_h texture, u32 x, u32 y, u32 width,
                                          u32 height, const u8 *pixels, u64 stride, u32 texel_bytes);
// A part of texels (the whole texture's) into the texture: in the frame when one is open (no waits; false when its
// memory doesn't take it), else waiting for the GPU. One with mipmaps is written whole, outside frames only.
bool             ek_render_texture_update_rect(ek_render_t *r, ek_gpu_texture_h texture, const u8 *texels, u32 x, u32 y, u32 width, u32 height);
// Copies out (ek_gpu_texture_read's, with the alpha straight again): a ticket, 0 when none is free.
#define EK_RENDER_READ_COLOR (1u << 31) // in a ticket
u32              ek_render_texture_read(ek_render_t *r, ek_gpu_texture_h texture);
ek_gpu_read_t    ek_render_read_poll(ek_render_t *r, u32 ticket, u32 *width, u32 *height);
bool             ek_render_read_take(ek_render_t *r, u32 ticket, u8 *rgba);
void             ek_render_read_free(ek_render_t *r, u32 ticket);
void             ek_render_texture_destroy(ek_render_t *r, ek_gpu_texture_h texture);
// Sampling: filter or wrap below 0 keeps that one as it is.
void             ek_render_texture_sampling_part(ek_render_t *r, ek_gpu_texture_h texture, s32 filter, s32 wrap);
void             ek_render_texture_size(ek_render_t *r, ek_gpu_texture_h texture, u32 *width, u32 *height);

// The canvas (a virtual resolution): with width and height set, the default
// target is a texture of that size, letterboxed into the window. 0 x 0: draw
// to the window. Lane 0, outside ek_render_frame.
// bars with alpha 0 keeps the current bars colour.
bool ek_render_set_canvas(ek_render_t *r, u32 width, u32 height, ek_render_canvas_scale_t scale, ek_color_t bars);
// The bars' colour (alpha 0 included: as given). Lane 0.
void ek_render_canvas_bars(ek_render_t *r, ek_color_t bars);
// The default target's size: the canvas, or (window_width, window_height).
void ek_render_target_size(ek_render_t *r, u32 window_width, u32 window_height, u32 *width, u32 *height);
// Where the canvas lands in a window of that size: x, y, width, height in
// window pixels. False without a canvas.
bool ek_render_canvas_box(ek_render_t *r, u32 window_width, u32 window_height, f32 box[4]);

// Recording: any lane, between ek_render_begin and ek_render_frame. Draw
// state is per lane: an assist item starts with lane 0's at the assist.
// lane 0, before the frame's first draw: starts the GPU frame (waiting for a
// free frame slot), resets views and lane 0's state. Again in the same frame: nothing.
void ek_render_begin(ek_render_t *r);
void ek_render_clear(ek_render_t *r, ek_color_t color); // the default target's clear colour
s32  ek_render_set_layer(ek_render_t *r, s32 layer);    // returns the previous one; -128..127
f32  ek_render_set_depth(ek_render_t *r, f32 depth);
ek_render_blend_t ek_render_set_blend(ek_render_t *r, ek_render_blend_t blend);
ek_render_clip_t  ek_render_set_clip(ek_render_t *r, ek_render_clip_t clip);
// Views: lane 0, outside assists, nested up to 16 deep.
void ek_render_view_begin(ek_render_t *r, const ek_render_view_desc_t *desc);
void ek_render_view_end(ek_render_t *r);
// The size of the current view's target: a target texture's, the window's
// for screen views, else the default target's. Lane 0.
void ek_render_view_size(ek_render_t *r, u32 window_width, u32 window_height, u32 *width, u32 *height);

// texture 0: untextured (white). corners go around the quad; uv is u0 v0 u1
// v1 for corners 0 (u0 v0), 1 (u1 v0), 2 (u1 v1), 3 (u0 v1).
void ek_render_sprite(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], const f32 uv[4],
                      ek_color_t color);
// src (texels; a negative size flips it) of a texture, stretched over dst: the fast one, for crowds.
void ek_render_texture_rect(ek_render_t *r, ek_gpu_texture_h texture, ek_rect_t src, ek_rect_t dst, ek_color_t color);
// The same turned by angle (radians) about origin, a point of dst's size that lands on dst's x, y.
void ek_render_texture_spun(ek_render_t *r, ek_gpu_texture_h texture, ek_rect_t src, ek_rect_t dst, ek_vec2_t origin, f32 angle,
                            ek_color_t color);
// How a sprite's texture is read (sprite.slang): premultiplied colour, or
// coverage in the red channel (glyph atlases) that the colour fills.
// Slug: uv are the corners' ems in the glyph (y up), data the glyph's word
// offset in the global buffer, texture 0.
typedef enum {
  EK_RENDER_KIND_TEXTURE = 0,
  EK_RENDER_KIND_COVERAGE = 1,
  EK_RENDER_KIND_SLUG = 2,
  EK_RENDER_KIND_SDF = 3,   // a distance field in red (0.5 on the edge)
  EK_RENDER_KIND_MTSDF = 4, // the median of RGB is the distance (alpha the true one)
  EK_RENDER_KIND_SHAPE = 5, // an analytic shape (ek_render_shape)
  EK_RENDER_KIND_STROKE = 6, // a run of a polyline (ek_render_stroke)
  EK_RENDER_KIND_BLUR = 7,   // the renderer's own (ek_render_blur): data 0/1 a Gaussian pass along x/y, 2 the result in a rounded rect
  EK_RENDER_KIND_SCENE = 8,  // the renderer's own: a 3D scene's HDR image (premultiplied), tonemapped; data: exposure's bits
  EK_RENDER_KIND_CUSTOM = 9, // a texture drawn through a game's program (ek_render_use_program): data the params' first
                             // u32 in frame memory, extra the texture's width | height << 16
} ek_render_kind_t;
// Fields' effects, packed into a sprite's extra word (sprite.slang reads
// them), with data the outline's colour (ek_color_t bytes). Distances are
// field pixels (EK_FIELD_SIZE per em), softness target pixels.
static inline u32 ek_render_field_effects(f32 outline, f32 weight, f32 softness) {
  u32 o = (u32)EK_CLAMP(outline * 32.0f + 0.5f, 0.0f, 255.0f);
  u32 w = (u32)(s32)EK_CLAMP(weight * 16.0f + (weight >= 0.0f ? 0.5f : -0.5f), -127.0f, 127.0f) & 0xFFu;
  u32 s = (u32)EK_CLAMP(softness * 16.0f + 0.5f, 0.0f, 255.0f);
  return o | w << 8 | s << 16;
}
// A blur of what was drawn under rect (target pixels, through the view's
// camera), radius pixels across, shown inside the rounded rect (radii: top
// left, top right, bottom right, bottom left); later draws go over it (a
// floating panel's background). Each one breaks the pass, blurs the region at
// half resolution (two passes) and puts it back: keep them few. A frame with
// any draws the window through an offscreen texture.
void ek_render_blur(ek_render_t *r, ek_rect_t rect, f32 radius, const f32 radii[4]);
// A glyph's kind word: its coverage grows by contrast (hundredths, up to 255; 0 none).
static inline ek_render_kind_t ek_render_kind_text(ek_render_kind_t kind, u32 contrast) {
  return (ek_render_kind_t)((u32)kind | contrast << 16);
}
// Programs: a game's fragment program (ek/shaders/ek_sprite_shared.bento) that texture draws go through, after
// the engine's vertex program, under the current blend. While one is in use (any lane, like the other state) each
// texture sprite gets EK_RENDER_KIND_CUSTOM with the params; other draws go through it too, with their own kinds.
// Its batches hold one texture (slot 0) where textures are bound eight at a time.
typedef struct { u32 v; } ek_render_program_h;

#define EK_RENDER_MAX_PROGRAMS 32u
#define EK_RENDER_PARAMS_MAX 4096u // bytes of params a draw

// Lane 0, outside ek_render_frame. code: the program's SPIR-V or WGSL (its bindless build where the renderer is
// bindless: ek_render_bindless); entry: its fragment entry point. 0 (and a log) when it doesn't build.
ek_render_program_h ek_render_program_create(ek_render_t *r, sp_mem_slice_t code, sp_str_t entry);
void                ek_render_program_destroy(ek_render_t *r, ek_render_program_h program);
bool                ek_render_bindless(ek_render_t *r);

typedef struct {
  ek_render_program_h program; // 0: the engine's
  u32 params;                  // the params' first u32 in frame memory (ek_render_params)
} ek_render_program_use_t;

// Returns the one in use before.
ek_render_program_use_t ek_render_use_program(ek_render_t *r, ek_render_program_use_t use);
// The game buffers (ek_render_buffer_create) the program reads at storage(4) to (7) in its draws, from the next
// ek_render_frame on; NULL: none. Lane 0.
#define EK_RENDER_PROGRAM_BUFFERS 4u
typedef struct { u32 v; } ek_render_buffer_h;
void ek_render_program_buffers(ek_render_t *r, ek_render_program_h program,
                               const ek_render_buffer_h buffers[EK_RENDER_PROGRAM_BUFFERS]);
// size bytes (at most EK_RENDER_PARAMS_MAX) copied into this frame's memory: their first u32's index there, or
// UINT32_MAX when the frame has no room (or none began). Any lane.
u32 ek_render_params(ek_render_t *r, const void *data, u32 size);

// ek_render_sprite with everything: the kind and its data and extra words.
void ek_render_sprite_pro(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], const f32 uv[4],
                          ek_color_t color, ek_render_kind_t kind, u32 data, u32 extra);
// The current view's camera zoom (1 without one) and rotation (degrees), as
// draws on any lane see it.
void ek_render_view_transform(ek_render_t *r, f32 *scale, f32 *rotation);
void ek_render_quad(ek_render_t *r, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_vec2_t d, ek_color_t color);

// ---------------------------------------------------------------------------
// Vector shapes: distances evaluated per
// pixel, so they are exact at any zoom. Antialiased unless the lane's state
// says otherwise (hard edges, sampled at pixel centres).
bool ek_render_set_antialias(ek_render_t *r, bool on); // returns the previous one

typedef enum {
  EK_RENDER_SHAPE_BOX = 0,  // p0 p1: half size; p2..p5: corner radii (top left, top right, bottom right, bottom left)
  EK_RENDER_SHAPE_ELLIPSE,  // p0 p1: radii
  EK_RENDER_SHAPE_RING,     // p0: inner radius, p1: outer, p2 p3: start and end angle (radians, clockwise)
  EK_RENDER_SHAPE_SEGMENT,  // p0 p1 to p2 p3; thickness: its width
  EK_RENDER_SHAPE_TRIANGLE, // p0..p5: three corners
  EK_RENDER_SHAPE_NGON,     // p0: circumradius, p1: sides (a vertex straight down from the centre)
} ek_render_shape_type_t;

enum {
  EK_RENDER_SHAPE_ALIASED = 1u << 0,   // set by the renderer from the lane's state
  EK_RENDER_GRADIENT_LINEAR = 1u << 1, // t = g0 x + g1 y + g2
  EK_RENDER_GRADIENT_RADIAL = 2u << 1, // t = |(x, y) - (g0, g1)| * g2
  EK_RENDER_GRADIENT_CORNERS = 3u << 1, // boxes: bilinear over the quad; triangles: barycentric
  EK_RENDER_GRADIENT_MASK = 3u << 1,
  EK_RENDER_CAP_ROUND = 0u << 3,
  EK_RENDER_CAP_BUTT = 1u << 3,
  EK_RENDER_CAP_SQUARE = 2u << 3,
  EK_RENDER_CAP_MASK = 3u << 3,
  EK_RENDER_DASHED = 1u << 5,
  EK_RENDER_CLOSED = 1u << 6, // strokes: the last point joins the first
  EK_RENDER_JOIN_ROUND = 0u << 7, // strokes' joins
  EK_RENDER_JOIN_MITER = 1u << 7,
  EK_RENDER_JOIN_BEVEL = 2u << 7,
  EK_RENDER_JOIN_MASK = 3u << 7,
  EK_RENDER_TEXTURED = 1u << 9, // shapes: the texture, at uv = (x g0 + g2, y g1 + g3), times the colour (no gradient)
};

// A shape's parameters: two 48-byte records in frame memory (sprite.slang's
// Shape). Coordinates are the shape's own ("local"): the quad's uv 0..1 spans
// origin .. origin + extent there.
typedef struct {
  u32 type_flags;  // type | flags << 8
  f32 thickness;   // > 0: an outline this wide inside the edge (segments: the width)
  f32 softness;    // target pixels of blur
  u32 color2;      // the gradient's other colour (ek_color_t bytes), the top right corner's
  f32 origin[2];
  f32 extent[2];
  f32 g[4];        // the gradient's line or centre; textured: the texture's mapping
  f32 p[8];        // the geometry (ek_render_shape_type_t)
  u32 colors[2];   // corner gradients: bottom right, bottom left (triangles: the third corner)
  f32 dash, gap;   // segments: dash and gap lengths (local units), with EK_RENDER_DASHED
} ek_render_shape_t;

// The shape over the quad corners (the box origin .. origin + extent maps to,
// in order: top left, top right, bottom right, bottom left of local space).
// color is the fill, or the gradient's first colour (textured: the tint).
// texture: 0, or EK_RENDER_TEXTURED's.
void ek_render_shape(ek_render_t *r, ek_gpu_texture_h texture, const ek_vec2_t corners[4], ek_color_t color,
                     const ek_render_shape_t *shape);

// A polyline of count points (in draw coordinates), width wide, as distance
// fields: every pixel covered once, joins round, mitred (up to miter_limit
// times the half width from the point, else bevelled) or bevelled, caps at
// open ends, dashes along its length (dash > 0). flags: EK_RENDER_CAP_*,
// EK_RENDER_JOIN_*, EK_RENDER_CLOSED, EK_RENDER_GRADIENT_LINEAR or _RADIAL
// (g and color2 as in ek_render_shape_t, in draw coordinates).
typedef struct {
  f32 width;
  f32 softness;
  u32 flags;
  f32 dash, gap, phase;
  f32 miter_limit; // 0: 4 (SVG's default)
  f32 g[3];
  u32 color2;
} ek_render_stroke_t;
void ek_render_stroke(ek_render_t *r, const ek_vec2_t *points, u32 count, ek_color_t color, const ek_render_stroke_t *stroke);

// Paints for fills: what colours a Slug fill (text/ek_slug.c's records:
// polygons, paths, SVG) gets at each point p of the record's space, times
// the sprite's colour. q = (m0 x + m1 y + m2, m3 x + m4 y + m5); linear: t =
// q.x, radial: t = |q|, then t through up to 4 stops (spread outside 0..1);
// texture: the texture at uv = q.
enum {
  EK_RENDER_PAINT_LINEAR = 1u,
  EK_RENDER_PAINT_RADIAL = 2u,
  EK_RENDER_PAINT_TEXTURE = 3u,
  EK_RENDER_PAINT_KIND_MASK = 3u,
  EK_RENDER_PAINT_STOPS_SHIFT = 4u,  // the stop count, 1..4
  EK_RENDER_PAINT_SPREAD_SHIFT = 8u, // 0 pad, 1 reflect, 2 repeat
};

typedef struct {
  u32 flags;
  f32 m[6];
  u32 colors[4]; // ek_color_t bytes (sRGB, straight alpha)
  u32 stops;     // 4 offsets, a byte each (255: 1), the first lowest
} ek_render_paint_t;

typedef struct {
  const u32 *words;  // a record copied into frame memory (made this frame), or, NULL...
  u32 count;         // ...its words
  u32 offset;        // ...its offset in the global buffer (ek_render_global_upload)
  bool even_odd;     // the fill rule: nonzero, or even-odd
  const ek_render_paint_t *paint; // NULL: the colour alone
  ek_gpu_texture_h texture;       // EK_RENDER_PAINT_TEXTURE's
} ek_render_fill_t;

// A quad of a fill: uv are the corners' coordinates in the record's space
// (u0 v0 at corner 0, as sprites). Solid: wholly inside the outline (no
// curve passes through it), drawn without evaluating the curves.
typedef struct {
  ek_vec2_t corners[4];
  f32 uv[4];
  bool solid;
} ek_render_fill_part_t;

// A filled outline over one or more quads that tile it (big fills are cut so
// only the quads along the outline evaluate curves): the record and the paint
// are written once for all of them.
void ek_render_fill(ek_render_t *r, const ek_render_fill_part_t *parts, u32 count, ek_color_t color, const ek_render_fill_t *fill);
void ek_render_rect(ek_render_t *r, ek_rect_t rect, ek_color_t color);

// ---------------------------------------------------------------------------
// 3D (ek_math.h's conventions: right-handed, +Y up, reverse-Z). A scene is a block of 3D
// draws through one camera into a viewport of the current view's target: it
// renders before that target's 2D pass (shadow map, then a 4x MSAA HDR pass
// with depth), and its image is a sprite of the 2D pass (tonemapped,
// EK_RENDER_KIND_SCENE) recorded at ek_render_scene_begin: it sorts with the
// 2D draws by layer, depth and call order. Meshes draw as instances: draws of
// one mesh and material share a draw call, sorted opaque front to back, then
// blended back to front.

typedef struct { u32 v; } ek_render_mesh_h;
typedef struct { u32 v; } ek_render_material_h; // 0: the default material (white, roughness 0.5)
typedef struct { u32 v; } ek_render_environment_h; // 0: none (the scene's hemisphere ambient)

#define EK_RENDER_MAX_MESHES 4096u
#define EK_RENDER_MAX_MATERIALS 1024u
#define EK_RENDER_MAX_ENVIRONMENTS 16u
#define EK_RENDER_MAX_LIGHTS 1024u   // per scene (first 64 in uniform constant cache, rest in frame memory)
#define EK_RENDER_MAX_SCENES 8u      // per frame
#define EK_RENDER_MESH_BYTES EK_MB(64) // every mesh's vertices (32 bytes each) and indices (4)

// Lane 0, outside ek_render_frame; uploads at once (waiting for the GPU:
// for loading). 0 (and a log) when the data is wrong or the mesh memory full.
ek_render_mesh_h ek_render_mesh_create(ek_render_t *r, const ek_mesh_data_t *data);
// Vertices packed already (cooked models); indices from the first vertex, in range (checked by the caller).
ek_render_mesh_h ek_render_mesh_create_packed(ek_render_t *r, const ek_mesh_vertex_t *vertices, u32 vertex_count,
                                              const u32 *indices, u32 index_count);
// Replaces a mesh's vertices in-place (same vertex_count; for live morphing). Lane 0, outside passes. Inside a frame
// (game code) it uploads through the frame and never waits; outside one it writes and may wait for the GPU.
bool             ek_render_mesh_update(ek_render_t *r, ek_render_mesh_h mesh, const ek_mesh_data_t *data);
void             ek_render_mesh_destroy(ek_render_t *r, ek_render_mesh_h mesh);
ek_aabb_t        ek_render_mesh_bounds(ek_render_t *r, ek_render_mesh_h mesh);

typedef enum {
  EK_RENDER_ALPHA_OPAQUE = 0,
  EK_RENDER_ALPHA_MASK,  // cut out below alpha_cutoff
  EK_RENDER_ALPHA_BLEND, // see-through, drawn after the opaque, back to front
} ek_render_alpha_t;

// glTF's metallic-roughness model. Zeroed: white, rough plastic. Textures
// are sampled with their own filter, wrap and mipmaps; the data maps
// (metal-rough, normal, occlusion) should be EK_RENDER_TEXTURE_LINEAR.
typedef struct {
  ek_color_t base_color;          // sRGB, straight alpha; all zero: white
  ek_gpu_texture_h base_texture;  // 0: none; else its texels times base_color
  f32 metallic;                   // 0..1
  f32 roughness;                  // 0..1; 0 counts as 0.5 (a mirror: 0.02)
  ek_gpu_texture_h metal_rough_texture; // glTF's: green times roughness, blue times metallic
  ek_gpu_texture_h normal_texture;      // tangent space, +Y up the texture (OpenGL's, glTF's)
  f32 normal_scale;                     // the map's x and y times this; 0 counts as 1
  ek_gpu_texture_h occlusion_texture;   // red: how much ambient light reaches
  f32 occlusion_strength;               // 0 counts as 1
  ek_gpu_texture_h emissive_texture;    // sRGB, times emissive
  ek_color_t emissive;            // sRGB light the surface gives off, times emissive_strength (0: 1)
  f32 emissive_strength;
  ek_render_alpha_t alpha;
  f32 alpha_cutoff;               // MASK: 0 counts as 0.5
  f32 transmission;               // 0..1: see-through glass refracting the scene behind
  f32 ior;                        // index of refraction; 0 counts as 1.5
  f32 thickness;                  // refraction thickness in world units; 0 counts as 0.5
  ek_gpu_texture_h transmission_texture; // linear; red multiplies transmission
  bool double_sided;              // no back-face culling, the back lit as a front
  bool unlit;                     // base colour as it is: no lighting, no shadows
} ek_render_material_t;

// Lane 0, outside ek_render_frame. 0 (and a log) when the pool is full.
ek_render_material_h ek_render_material_create(ek_render_t *r, const ek_render_material_t *desc);
void                 ek_render_material_update(ek_render_t *r, ek_render_material_h material, const ek_render_material_t *desc);
void                 ek_render_material_destroy(ek_render_t *r, ek_render_material_h material);

typedef enum {
  EK_RENDER_LIGHT_DIRECTIONAL = 0, // the sun: parallel rays along direction
  EK_RENDER_LIGHT_POINT,
  EK_RENDER_LIGHT_SPOT,
} ek_render_light_kind_t;

// Intensity 1 is a white light that shows a white surface facing it at its
// full colour.
typedef struct {
  ek_render_light_kind_t kind;
  ek_vec3_t position;       // point, spot
  ek_vec3_t direction;      // directional, spot: where the light goes; zero: straight down
  ek_color_t color;         // sRGB; all zero: white
  f32 intensity;            // 0 counts as 1
  f32 range;                // point, spot: where it fades out; 0 counts as 10
  f32 inner_angle;          // spot: radians from the axis at full strength; 0 counts as 0.8 outer
  f32 outer_angle;          // spot: radians from the axis where it ends; 0 counts as pi/4
  bool shadows;             // directional: cascaded shadows (the first one that asks); spot: one map; point: six
} ek_render_light_t;

typedef struct {
  ek_mat4_t view;           // world to camera (ek_mat4_look_at)
  ek_mat4_t projection;     // ek_mat4_perspective(_infinite) or ek_mat4_ortho: reverse-Z
  ek_color_t ambient_sky;   // sRGB light from above, faded to ambient_ground below;
  ek_color_t ambient_ground;// both all zero: a soft grey-blue sky over brown ground
  f32 exposure;             // 0 counts as 1
  f32 shadow_distance;      // how far from the camera the sun's shadows reach (world units); 0 counts as 40
  u32 shadow_size;          // a sun cascade's side in texels (spot and point light faces: half); 0 counts as 1024
  u32 shadow_cascades;      // the sun's: 1 to 4; 0 counts as 4
  f32 shadow_softness;      // the sun's shadow edges blurred over about this many world units; 0: hard
  u32 samples;              // 1 or 4 (MSAA); 0 counts as 4
  f32 scale;                // the image's size against the viewport's, 0.25 to 1; 0 counts as 1
  ek_rect_t viewport;       // target pixels (whole ones) the scene fills; its image is this size. Required
  ek_render_environment_h environment; // image-based lighting in place of the ambient pair; 0: none
  f32 environment_intensity;           // 0 counts as 1
  bool sky;                            // draw the environment behind everything (the image is then opaque)
  f32 sky_blur;                        // 0 sharp .. 1 its roughest level
  f32 bloom;                           // glow added before tonemapping (ek_render_mesh.c's chain); 0: none
  f32 bloom_threshold;                 // after exposure; 0 counts as 1
  f32 vignette;                        // 0 .. 1, at the composite
  ek_color_t grade;                    // sRGB, multiplied after tonemapping; all zero: white
  f32 outline;                         // ink lines round silhouettes and along creases, this many pixels wide; 0: none
  ek_color_t outline_color;            // sRGB, alpha its opacity; all zero: a warm near-black
  f32 contact_shadows;                 // 0 .. 1: short shadows marched on the image towards the sun; 0: none
  f32 contact_length;                  // how far they reach (world units); 0 counts as 0.5
  f32 occlusion;                       // ambient occlusion on the image: 0 none, 1 what the geometry says, up to 4 darker
  f32 occlusion_radius;                // how far what is near shades (world units); 0 counts as 0.5
  bool depth;                          // keep the normals and view depth for ek_render_scene_depth
  // Exponential height fog (ek_scene_shared.bento's fog): density fog at height fog_base, falling by e every fog_height up.
  f32 fog;                             // per world unit; 0: none
  f32 fog_height;                      // 0 counts as 30
  f32 fog_base;
  ek_color_t fog_color;                // sRGB; all zero: the environment's sky near the horizon (or the ambient pair)
  f32 fog_sun;                         // the glow towards the sun (the first directional light): 0 none .. 1
  f32 fog_max;                         // the most it hides, 0..1; 0 counts as 1
} ek_render_scene_desc_t;

// Environments: a baked ek_env_t (render/ek_environment.h) uploaded as an
// RGBA16F lat-long texture with its prefiltered mips, and its harmonics.
// The bake's memory can go once this returns. Lane 0.
ek_render_environment_h ek_render_environment_create(ek_render_t *r, const ek_env_t *env);
void                    ek_render_environment_destroy(ek_render_t *r, ek_render_environment_h environment);

// Lane 0, outside assists, between ek_render_begin and ek_render_frame; no
// nesting. Draws go to the current view's target; the scene's image lands
// there at the current layer and depth, after the draws before it.
// EK_RENDER_MAX_SCENES a frame.
void ek_render_scene_begin(ek_render_t *r, const ek_render_scene_desc_t *desc);
void ek_render_scene_end(ek_render_t *r);
// The last scene's opaque meshes: normals (world, xyz) and view depth (w; negative: casts no shadow, 0: nothing there),
// the scene image's size, for draws after ek_render_scene_end in the same frame; 0 unless its desc asked (.depth).
ek_gpu_texture_h ek_render_scene_depth(ek_render_t *r);
// Inside a scene, lane 0. EK_RENDER_MAX_LIGHTS a scene (more are dropped, with a warning).
void ek_render_light(ek_render_t *r, const ek_render_light_t *light);

enum {
  EK_RENDER_MESH_NO_SHADOW = 1u << 0, // casts no shadow (flags use the low 16 bits)
};

// Inside a scene, any lane (others inside ek_lane_assist). tint multiplies
// the material's base colour (all zero: white).
void ek_render_mesh_draw(ek_render_t *r, ek_render_mesh_h mesh, ek_render_material_h material, const ek_mat4_t *transform,
                         ek_color_t tint, u32 flags);
// texture (not 0) samples in place of the material's base texture (billboards:
// one material, many textures); uv (NULL: the whole texture) is offset x, y
// and scale x, y: the mesh's uv * scale + offset.
void ek_render_mesh_draw_pro(ek_render_t *r, ek_render_mesh_h mesh, ek_render_material_h material, const ek_mat4_t *transform,
                             ek_color_t tint, u32 flags, ek_gpu_texture_h texture, const f32 uv[4]);
// A line width pixels wide (0: 1.5), lit by nothing; on_top: drawn over the
// scene instead of hidden by it. Inside a scene, any lane.
void ek_render_line3d(ek_render_t *r, ek_vec3_t a, ek_vec3_t b, ek_color_t color, f32 width, bool on_top);

// ---------------------------------------------------------------------------
// Splats (ek_render_splat.c): clouds of small discs (surfels: render/ek_surfel.h) drawn in a 3D scene's HDR pass,
// after its opaque meshes and its sky and before its see-through ones, depth tested against them (not written),
// back to front among themselves and blended. Each disc is a flat Gaussian projected to the screen (EWA splatting,
// with its pixel's worth of blur), cut to a crisp disc or faded softly, lit by the scene's ambient pair and its first
// EK_RENDER_SPLAT_LIGHTS lights (no shadows, no environment). On the GPU a compute pass projects and keys every splat
// and a bitonic sort orders the keys; with EK_SPLAT_SORT=cpu, or where the compute programs don't load, the lanes
// make the keys and sort them (ek_sort_u64_wide) and the vertex program projects. Both draw the same order.

typedef struct { u32 v; } ek_render_splats_h;

#define EK_RENDER_MAX_SPLAT_CLOUDS 256u
#define EK_RENDER_SPLAT_CAPACITY (1u << 21)  // splats in every cloud together (32 bytes each on the GPU)
#define EK_RENDER_SPLAT_DRAWS 32u            // cloud draws a scene
#define EK_RENDER_SPLAT_SCENE_MAX (1u << 22) // splats a scene's draws add up to
#define EK_RENDER_SPLAT_LIGHTS 16u           // a scene's lights the splats see

typedef struct {
  f32 scale;     // the discs' radius times this; 0 counts as 1
  f32 opacity;   // 0 counts as 1
  f32 thickness; // a disc's depth against its radius; 0 counts as 0.45
  u32 bands;     // the light in this many steps (a toon look); 0: smooth
  bool soft;     // a Gaussian's falloff, not a crisp edge
  bool unlit;    // the colours as they are
} ek_render_splat_style_t;

// Lane 0, outside ek_render_frame; uploads at once (waiting for the GPU: for
// loading). 0 (and a log) when the splat memory or the pool is full.
ek_render_splats_h ek_render_splats_create(ek_render_t *r, const ek_surfel_t *surfels, u32 count);
void               ek_render_splats_destroy(ek_render_t *r, ek_render_splats_h splats);
u32                ek_render_splats_count(ek_render_t *r, ek_render_splats_h splats);
// Inside a scene, lane 0. style NULL: crisp, lit discs. EK_RENDER_SPLAT_DRAWS
// a scene (more are dropped, with a warning).
void ek_render_splats_draw(ek_render_t *r, ek_render_splats_h splats, const ek_mat4_t *transform,
                           const ek_render_splat_style_t *style);

// ---------------------------------------------------------------------------
// Scene programs and game buffers (ek_render_program3d.c): a game's own vertex and fragment program in a 3D scene
// (entries scene_vs and scene_fs, and shadow_vs to cast shadows), lit through ek/shaders/ek_scene_shared.bento, drawn in the
// scene's HDR pass after its opaque meshes and into the shadow views its bounds touch. Each draw is a record in frame
// memory (a header, then the game's params) bound as its storage, with game buffers at storage(4..7) and textures in
// slots 0..3 (or their bindless words in the header).

typedef struct { u32 v; } ek_render_program3d_h;

#define EK_RENDER_MAX_PROGRAMS3D 32u
#define EK_RENDER_MAX_BUFFERS 64u
#define EK_RENDER_PROGRAM3D_DRAWS 64u          // a scene's
#define EK_RENDER_PROGRAM3D_PARAMS 65536u       // a draw's params, bytes
#define EK_RENDER_PROGRAM3D_BUFFERS 4u
#define EK_RENDER_PROGRAM3D_TEXTURES 4u

enum {
  EK_RENDER_PROGRAM3D_CULL_BACK = 1u << 1, // with EK_RENDER_MESH_NO_SHADOW: back faces (clockwise) are not drawn
};

typedef struct {
  u32 vertices, instances;  // instances 0 counts as 1; with indices, vertices counts indices
  ek_render_buffer_h indices; // u32 indices from the buffer's start (the same for every instance); 0: none
  const void *params;       // copied into frame memory after the draw's header
  u32 params_size;          // at most EK_RENDER_PROGRAM3D_PARAMS
  ek_render_buffer_h buffers[EK_RENDER_PROGRAM3D_BUFFERS];
  ek_gpu_texture_h textures[EK_RENDER_PROGRAM3D_TEXTURES]; // 0: white
  ek_aabb_t bounds;         // world: culled against the camera and the shadow views when bounded
  bool bounded;
  u32 flags;                // EK_RENDER_MESH_NO_SHADOW, EK_RENDER_PROGRAM3D_CULL_BACK
  f32 shadow_distance;      // casts only into the sun's cascades that start nearer the camera than this; 0: all
} ek_render_program3d_draw_t;

// Lane 0, outside frames. 0 (and a log) when the module has no scene_vs and scene_fs, or the pool is full.
ek_render_program3d_h ek_render_program3d_create(ek_render_t *r, sp_mem_slice_t code);
void                  ek_render_program3d_destroy(ek_render_t *r, ek_render_program3d_h program);
// Inside a scene, lane 0 (EK_RENDER_PROGRAM3D_DRAWS a scene).
void ek_render_program3d_draw(ek_render_t *r, ek_render_program3d_h program, const ek_render_program3d_draw_t *draw);
// Lane 0. data NULL: zeros. Updates inside a frame go through frame memory, before that frame's draws.
ek_render_buffer_h ek_render_buffer_create(ek_render_t *r, const void *data, u64 size);
bool               ek_render_buffer_update(ek_render_t *r, ek_render_buffer_h buffer, u64 offset, const void *data, u64 size);
void               ek_render_buffer_destroy(ek_render_t *r, ek_render_buffer_h buffer);
// size bytes from offset (both multiples of 4) as the frame's commands leave them: a ticket for ek_render_read_poll,
// _take and _free (0: none free, or out of range). Lane 0.
u32                ek_render_buffer_read(ek_render_t *r, ek_render_buffer_h buffer, u64 offset, u64 size);

// Compute programs (ek_render_program3d.c): a game's compute entry point. Its dispatches go into the frame's commands
// as they are made (lane 0, between ek_render_begin and ek_render_frame), so they run before the frame's draws, in
// order, each seeing what the ones before it wrote. A dispatch sees its params as constant(0) (a uniform, at most
// EK_RENDER_COMPUTE_PARAMS bytes) and up to 4 game buffers at storage(4) to (7), read and written.
typedef struct { u32 v; } ek_render_compute_h;

#define EK_RENDER_MAX_COMPUTES 64u
#define EK_RENDER_COMPUTE_PARAMS 4096u

typedef struct {
  u32 groups[3];            // workgroups along x, y and z; 0 counts as 1
  const void *params;
  u32 params_size;
  ek_render_buffer_h buffers[EK_RENDER_PROGRAM3D_BUFFERS];
  u32 zone;                 // what it is timed as (ek_gpu_zone); 0: none
  ek_render_buffer_h indirect; // not 0: groups is read from it on the GPU, from word indirect_at
  u32 indirect_at;
} ek_render_compute_dispatch_t;

// Lane 0, outside frames. 0 (and a log) when the entry doesn't build or the pool is full.
ek_render_compute_h ek_render_compute_create(ek_render_t *r, sp_mem_slice_t code, sp_str_t entry);
void                ek_render_compute_destroy(ek_render_t *r, ek_render_compute_h program);
// Lane 0, in a frame (false when there is none: the GPU skipped the frame, or the program or a buffer is gone).
bool ek_render_compute_dispatch(ek_render_t *r, ek_render_compute_h program, const ek_render_compute_dispatch_t *dispatch);
// The engine's GPU sort (sort.bento, the splats' own) over a game buffer: count u32 pairs (key, value) from its
// start, ascending by key then value. count is a power of two from 512 (pad with 0xFFFFFFFF pairs). Lane 0, in a
// frame, like a dispatch; false when it can't (no compute programs, a count it doesn't take, a buffer too small).
bool ek_render_sort_pairs(ek_render_t *r, ek_render_buffer_h pairs, u32 count);

// Lane 0's time in each part of the last ek_render_frame, for EK_PERF.
typedef struct {
  u64 acquire_ns; // waiting for a frame slot (at ek_render_begin) and the window's image
  u64 wait_ns;    // the frame slot part, spent inside the game's frame (ek_draw_begin)
  u64 place_ns;   // ordering the lanes' segments, targets, the index list
  u64 copy_ns;    // lane 0's share of keys, sort and batching, syncs included
  u64 record_ns;  // recording the passes
  u64 submit_ns;  // ek_gpu_frame_end: submit and present (blocks on vsync)
  u64 quads;
  u64 dropped;    // draws past frame memory, not drawn
  u32 batches;
  u64 prepare3d_ns; // culling, sorting and writing the 3D instances
  u64 meshes;       // mesh draws recorded, and drawn (after culling)
  u64 meshes_drawn;
  u32 draws3d;      // 3D draw calls, shadow passes included
  u64 splats;       // splats drawn (every cloud draw's)
  bool splats_cpu;  // sorted on the lanes, not the GPU
} ek_render_stats_t;

ek_render_stats_t ek_render_stats(ek_render_t *r);

// Every lane calls it, together, in a frame ek_render_begin started. Renders
// what was recorded (the window is window_width x window_height pixels), then
// empties the recordings. Nothing is drawn when the GPU has no frame to give
// (zero size, minimized, compositor stalled); the recording is dropped.
void ek_render_frame(ek_render_t *r, u32 window_width, u32 window_height);

// Dev hot reload (lane 0, outside ek_render_frame): reloads modified 2D/3D shader binaries in place
// and replaces a texture's backing image while keeping its handle alive.
bool ek_render_hot_reload_shaders(ek_render_t *r, ek_platform_t *platform);
bool ek_render_texture_replace(ek_render_t *r, ek_gpu_texture_h dst, u32 width, u32 height, const u8 *texels, u32 flags);

#endif
