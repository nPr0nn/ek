#ifndef EK_IMAGE_H
#define EK_IMAGE_H

#include "base/ek_arena.h"
#include "base/ek_color.h"
#include "base/ek_noise.h"
#include "base/ek_raster.h"

// Pictures in memory: made, read, edited, drawn on and written by the CPU
// (L2, pure). 8-bit RGBA, sRGB with straight alpha, rows packed, the top row
// first. An ek_image_t is a value that points at its pixels.
//
// Calls that make an image take the arena it goes in (what they need on the
// way is taken from it too and given back); those that change one in place
// don't. The zero image is empty and every call takes it: errors needn't be
// checked at each step. Filters, resizes and blends work in linear light with
// premultiplied alpha, whatever is put on what: no dark fringes, no halos.
// Big images are split across lanes when the caller is lane 0 (not inside an
// ek_lane_assist task); the bytes are the same on any lane count and platform.
#define EK_IMAGE_MAX_SIDE 16384u
#define EK_IMAGE_MAX_PIXELS (1u << 26) // decoders refuse more: 256 MB

typedef struct {
  u8 *rgba;
  u32 width, height;
} ek_image_t;

typedef struct { s32 x, y, width, height; } ek_image_rect_t;

static inline bool ek_image_valid(ek_image_t i) { return i.rgba && i.width && i.height; }

// --- files ---

// PNG, JPEG, BMP, TGA, GIF (first frame), QOI, PSD, PIC or PNM bytes to RGBA8. The
// pixels land in arena; scratch holds the decoder's working memory during the
// call. EK_ERR_INVALID_DATA (and a log naming why) when stb can't read it.
ek_err_t ek_image_decode(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_image_t *out);

typedef enum { EK_IMAGE_PNG = 0, EK_IMAGE_JPEG, EK_IMAGE_BMP, EK_IMAGE_QOI, EK_IMAGE_GIF, EK_IMAGE_FORMATS } ek_image_format_t;
typedef struct {
  ek_image_format_t format;
  u32 quality; // JPEG's, 1..100; 0: 90. JPEG and BMP have no alpha: the colours as they are
} ek_image_encode_t;
// A file of the image, in arena (PNG: RGB when every pixel is opaque, RGBA otherwise); scratch only during the call.
// how NULL: PNG. Empty on failure.
sp_mem_slice_t ek_image_encode(ek_arena_t *arena, ek_arena_t *scratch, ek_image_t image, const ek_image_encode_t *how);

// Moving pictures: GIF's frames with how long each shows (any other image: one frame).
typedef struct {
  ek_image_t image;
  f32 seconds;
} ek_image_frame_t;
typedef struct {
  ek_image_frame_t *frames;
  u32 count;
} ek_image_anim_t;
ek_err_t ek_image_decode_anim(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_image_anim_t *out);
typedef enum { EK_DITHER_NONE = 0, EK_DITHER_ORDERED, EK_DITHER_DIFFUSE, EK_DITHERS } ek_dither_t;
typedef struct {
  u32 colors;         // a frame's; 0: 255
  ek_dither_t dither; // ORDERED moves the least from frame to frame, so the file is smaller
  u32 loops;          // 0: forever
} ek_gif_desc_t;
// A GIF of frames, all of one size; alpha under a half is transparent. how NULL: the defaults.
sp_mem_slice_t ek_image_encode_gif(ek_arena_t *arena, ek_arena_t *scratch, const ek_image_frame_t *frames, u32 count, const ek_gif_desc_t *how);

// --- making ---

ek_image_t ek_image_make(ek_arena_t *arena, u32 width, u32 height, ek_color_t color);
ek_image_t ek_image_checker(ek_arena_t *arena, u32 width, u32 height, u32 cell, ek_color_t a, ek_color_t b);
typedef enum { EK_IMAGE_LINEAR = 0, EK_IMAGE_RADIAL, EK_IMAGE_SQUARE, EK_IMAGE_CONIC } ek_image_gradient_kind_t;
typedef struct {
  ek_image_gradient_kind_t kind;
  ek_vec2_t from, to;       // pixels; both zero: across the image (linear: down it; others: from its middle to its edge)
  const ek_color_t *colors; // evenly spaced, mixed in OKLab
  u32 count;
} ek_image_gradient_t;
ek_image_t ek_image_gradient(ek_arena_t *arena, u32 width, u32 height, const ek_image_gradient_t *g);
// scale: pixels a feature. low where the noise is -1, high where it is 1.
ek_image_t ek_image_noise(ek_arena_t *arena, u32 width, u32 height, const ek_noise_pattern_t *pattern, f32 scale, ek_color_t low,
                          ek_color_t high);

// --- pixels ---

ek_color_t ek_image_at(ek_image_t image, s32 x, s32 y); // outside: transparent
void       ek_image_set(ek_image_t image, s32 x, s32 y, ek_color_t color);
ek_color_t ek_image_sample(ek_image_t image, f32 x, f32 y); // between pixels too (0.5, 0.5: the first one's middle); outside: the edge's
// The smallest rect with every pixel whose alpha is over threshold; empty when none is.
ek_image_rect_t ek_image_bounds(ek_image_t image, u8 threshold);

// --- shape ---

// The pixels in a rect: a crop, a copy ((ek_image_rect_t){0}: everything), a larger canvas (outside: fill).
ek_image_t ek_image_copy(ek_arena_t *arena, ek_image_t image, ek_image_rect_t rect, ek_color_t fill);
void       ek_image_flip(ek_image_t image, bool left_right, bool top_bottom);
ek_image_t ek_image_turn(ek_arena_t *arena, ek_image_t image, s32 quarters); // clockwise
typedef enum {
  EK_RESIZE_MITCHELL = 0, // smooth either way
  EK_RESIZE_LANCZOS,      // the sharpest; rings a little at hard edges
  EK_RESIZE_AREA,         // each pixel the average of what it covers: thumbnails, whole factors
  EK_RESIZE_BILINEAR,
  EK_RESIZE_NEAREST,      // pixel art
  EK_RESIZE_FILTERS,
} ek_resize_filter_t;
ek_image_t ek_image_resize(ek_arena_t *arena, ek_image_t image, u32 width, u32 height, ek_resize_filter_t filter);

// --- colour ---

typedef struct {
  f32 exposure;        // stops: 1 doubles the light
  f32 contrast;        // -1 (flat) .. 1
  f32 saturation;      // -1 (grey) .. 1 (twice)
  f32 hue;             // degrees
  f32 temperature;     // -1 (blue) .. 1 (orange)
  f32 gamma;           // 0: 1. Over 1 lifts the darks
  f32 black, white;    // levels, 0..1 of lightness: what becomes black, what becomes white (white 0: 1)
  bool invert;
  ek_color_t tint;     // times this; all zero: none
} ek_image_adjust_t;
void ek_image_adjust(ek_image_t image, const ek_image_adjust_t *a); // in place, everything at once
// Pixels within tolerance (0..1, a distance in OKLab) of from become to, softly towards its end; their alpha scales to's.
void ek_image_replace(ek_image_t image, ek_color_t from, ek_color_t to, f32 tolerance);
typedef enum { EK_CHANNEL_RED = 0, EK_CHANNEL_GREEN, EK_CHANNEL_BLUE, EK_CHANNEL_ALPHA, EK_CHANNEL_LUMA, EK_CHANNEL_ONE, EK_CHANNEL_ZERO } ek_channel_t;
// Any channel of one image into any of another, where they overlap: masks, packed maps. invert: 255 minus it.
void ek_image_channel(ek_image_t to, ek_channel_t into, ek_image_t from, ek_channel_t which, bool invert);

// --- drawing one image on another ---

typedef enum {
  EK_IMAGE_OVER = 0, EK_IMAGE_REPLACE, EK_IMAGE_ADD, EK_IMAGE_SUBTRACT, EK_IMAGE_MULTIPLY, EK_IMAGE_SCREEN, EK_IMAGE_OVERLAY,
  EK_IMAGE_DARKEN, EK_IMAGE_LIGHTEN, EK_IMAGE_DIFFERENCE,
  EK_IMAGE_ERASE, // takes alpha away
  EK_IMAGE_KEEP,  // leaves only what it covers
  EK_IMAGE_BLENDS,
} ek_image_blend_t;
const char *ek_image_blend_name(ek_image_blend_t blend);

typedef struct {
  ek_image_rect_t src;   // all zero: the whole image
  ek_vec2_t position;    // where origin lands
  ek_vec2_t origin;      // in src's pixels
  ek_vec2_t scale;       // zero: 1
  f32 rotation;          // degrees, clockwise
  bool nearest;          // pixels with hard edges; else smooth (and averaged when shrunk)
  ek_color_t tint;       // all zero: white
  ek_image_blend_t blend;
  ek_image_rect_t clip;  // all zero: the whole target
  ek_image_t mask;       // the target's size (else it is ignored): draws as strongly as its alpha
} ek_image_draw_t;
void ek_image_draw(ek_image_t target, ek_image_t image, s32 x, s32 y);
void ek_image_draw_pro(ek_image_t target, ek_image_t image, const ek_image_draw_t *how);
void ek_image_fill_rect(ek_image_t target, ek_image_rect_t rect, ek_color_t color, ek_image_blend_t blend);

// Outlines filled with exact antialiasing: shapes, text and SVG paths by ek.h's ek_image_fill_shape and
// ek_image_draw_text, or curves as they are (target's pixels; open contours must be closed).
typedef struct {
  ek_color_t color;                    // all zero: white (with a pattern: its tint)
  const ek_image_gradient_t *gradient; // instead of color; in the target's pixels
  ek_image_t pattern;                  // repeated across the target, times color
  ek_image_blend_t blend;
  bool even_odd;                       // holes where outlines overlap; else the union
  ek_image_rect_t clip;                // all zero: the whole target
  ek_image_t mask;                     // the target's size (else it is ignored)
} ek_image_paint_t;
void ek_image_fill_curves(ek_arena_t *scratch, ek_image_t target, const ek_curve_t *curves, u32 count, const ek_image_paint_t *paint);
// A line through points, with round corners and ends. One point: a dot.
void ek_image_stroke(ek_arena_t *scratch, ek_image_t target, const ek_vec2_t *points, u32 count, f32 width, bool closed, const ek_image_paint_t *paint);

// --- filters (in place unless they give an image back) ---

void ek_image_blur(ek_arena_t *scratch, ek_image_t image, f32 sigma); // Gaussian; pixels
void ek_image_sharpen(ek_arena_t *scratch, ek_image_t image, f32 sigma, f32 amount); // an unsharp mask
// width x height weights around each pixel. scale 0: one over their sum (or 1). bias is added (0.5: emboss). Alpha stays.
void ek_image_convolve(ek_arena_t *scratch, ek_image_t image, const f32 *kernel, u32 width, u32 height, f32 scale, f32 bias);
// Gives transparent pixels the colour of the nearest one that isn't (alpha stays 0): what filtering and mipmaps mix in
// at a sprite's edge is then its own colour.
void ek_image_bleed(ek_arena_t *scratch, ek_image_t image);
// The distance to the alpha's edge as a white image's alpha: 0.5 on it, more inside, 0 at range pixels outside. Larger by
// range (rounded up) on every side. Scales like vector art: compare with 0.5 in a shader.
ek_image_t ek_image_field(ek_arena_t *arena, ek_image_t image, f32 range);
typedef struct {
  f32 width, softness; // pixels
  ek_color_t color;
  bool only;           // without the picture: a glow to draw under it
} ek_image_outline_t;
// Larger by width + softness + 1 (rounded up) on every side.
ek_image_t ek_image_outline(ek_arena_t *arena, ek_image_t image, const ek_image_outline_t *o);
// Heights (the mean of red, green and blue, as bytes) to a normal map (+Y up, like ek_material_t wants).
ek_image_t ek_image_normal_map(ek_arena_t *arena, ek_image_t image, f32 strength, bool tiles);

// --- palettes ---

// The colours that stand for the image best: up to cap (256), how many there are. Alpha under a half doesn't count;
// colours less than 8 steps apart count as one.
u32  ek_image_palette(ek_arena_t *scratch, ek_image_t image, ek_color_t *out, u32 cap);
void ek_image_quantize(ek_arena_t *scratch, ek_image_t image, const ek_color_t *palette, u32 count, ek_dither_t dither);

// --- selections, sheets, comparing ---

// A mask (white where selected, for ek_image_draw_t.mask): what is like the pixel at x, y (tolerance 0..1, in OKLab),
// only what touches it or everywhere.
ek_image_t ek_image_select(ek_arena_t *arena, ek_image_t image, s32 x, s32 y, f32 tolerance, bool connected);
// Many images into one, the smallest power-of-two sheet that holds them; rects[i] is where image i is. Empty when
// they don't fit in EK_IMAGE_MAX_SIDE.
ek_image_t ek_image_pack(ek_arena_t *arena, const ek_image_t *images, u32 count, u32 padding, ek_image_rect_t *rects);
typedef struct {
  u32 largest; // in any channel, 0..255
  f32 mean;    // over every channel
  u64 pixels;  // that differ at all
  bool same_size;
} ek_image_diff_t;
// How two images differ, and a picture of where (red to yellow). out may be NULL.
ek_image_t ek_image_diff(ek_arena_t *arena, ek_image_t a, ek_image_t b, ek_image_diff_t *out);

// --- HDR ---

// High dynamic range images: linear RGB floats, rows packed, the top row first.
typedef struct {
  f32 *rgb;
  u32 width, height;
} ek_image_hdr_t;

// Radiance RGBE (.hdr) bytes to linear RGB, in arena. Our own decoder, not
// stb's (no C library needed, the same bits everywhere): the -Y H +X W
// orientation, flat or run-length scanlines. EK_ERR_INVALID_DATA (and a log)
// when it isn't one.
ek_err_t ek_image_decode_hdr(ek_arena_t *arena, sp_mem_slice_t file, ek_image_hdr_t *out);

#endif
