#ifndef EK_QOI_H
#define EK_QOI_H

#include "base/ek_base.h"
#include "base/ek_arena.h"

// QOI, the "Quite OK Image" format (qoiformat.org): lossless RGB or RGBA,
// encoded and decoded in one pass many times faster than PNG, files a little
// bigger. Ours, pure (L2, base only), byte for byte what the reference writes,
// every read bounds-checked.
//
// A file is a 14-byte header ("qoif", width, height big-endian, channels 3 or
// 4, colorspace), ops, and an 8-byte end marker (seven 0x00, one 0x01).
// channels and colorspace only describe the pixels: decoding gives any
// channel count asked for.

#define EK_QOI_HEADER_SIZE 14u
#define EK_QOI_END_SIZE    8u
#define EK_QOI_MAX_PIXELS  400000000u // the reference's limit

typedef enum {
  EK_QOI_SRGB = 0,   // sRGB colour, linear alpha
  EK_QOI_LINEAR = 1, // every channel linear
} ek_qoi_colorspace_t;

typedef struct {
  u32 width;
  u32 height;
  u32 channels; // 3 (RGB) or 4 (RGBA)
  ek_qoi_colorspace_t colorspace;
} ek_qoi_desc_t;

// Whether file starts like a QOI file; ek_qoi_info reads and checks its header
// (and that the file is long enough to hold that many pixels at all).
bool     ek_qoi_is(sp_mem_slice_t file);
ek_err_t ek_qoi_info(sp_mem_slice_t file, ek_qoi_desc_t *desc);

// Encodes width x height pixels of desc->channels bytes each (rows top to
// bottom, RGB or RGBA) into arena: the file, or empty on a bad desc or no
// memory. The worst case is taken, then what isn't used goes back.
sp_mem_slice_t ek_qoi_encode(ek_arena_t *arena, const u8 *pixels, const ek_qoi_desc_t *desc);
// The worst case, and encoding into memory the caller has (at least that much):
// the bytes written, 0 on a bad desc or too little room.
u64 ek_qoi_encode_max_bytes(const ek_qoi_desc_t *desc);
u64 ek_qoi_encode_into(const u8 *pixels, const ek_qoi_desc_t *desc, u8 *out, u64 out_cap);

// Decodes into out, channels bytes a pixel (3 or 4; 0: the file's), which
// holds out_cap bytes: width * height * channels are needed (ek_qoi_info says
// the size first). desc gets the file's header.
ek_err_t ek_qoi_decode(sp_mem_slice_t file, u32 channels, u8 *out, u64 out_cap, ek_qoi_desc_t *desc);

#endif
