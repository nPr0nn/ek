#ifndef EK_IMAGE_H
#define EK_IMAGE_H

#include "base/ek_arena.h"

// Images in memory: 8-bit RGBA, rows packed, the top row first. Decoding and
// PNG writing go through stb_image and stb_image_write (this module is their
// one adapter), with every allocation in arenas.
//
// Desktop only for now: the web build has no C library headers for stb, and
// there the browser's own decoders (createImageBitmap) are the better fit.
// Cooked textures (ek_cook) stay the fast path for shipped games.

typedef struct {
  u8 *rgba;
  u32 width, height;
} ek_image_t;

// PNG, JPEG, BMP, TGA, GIF (first frame), PSD, PIC or PNM bytes to RGBA8. The
// pixels land in arena; scratch holds the decoder's working memory during the
// call. EK_ERR_INVALID_DATA (and a log naming why) when stb can't read it.
ek_err_t ek_image_decode(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_image_t *out);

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

// A PNG file of the image in arena (RGB when every pixel is opaque, RGBA
// otherwise); scratch only during the call. Empty on failure.
sp_mem_slice_t ek_image_encode_png(ek_arena_t *arena, ek_arena_t *scratch, ek_image_t image);

#endif
