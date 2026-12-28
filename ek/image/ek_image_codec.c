// Image files (ek_image.h): the stb_image / stb_image_write adapter, the only
// file that includes them, and our Radiance reader.
//
// stb allocates through malloc-style macros with no context argument, so the
// arena they use is reached through ek_image_arena, a _Thread_local set only
// for the length of one call (one of the documented exceptions to "no
// mutable globals"). Frees are no-ops: everything lives in the call's
// scratch scope, and results are copied out to the caller's arena.


static _Thread_local ek_arena_t *ek_image_arena;

// Each block starts with its size, so realloc knows how much to copy.
#define EK_IMAGE_HEADER 16u

void *ek_image_malloc(u64 size) {
  EK_ASSERT(ek_image_arena && "stb called outside ek_image_*");
  u8 *block = ek_arena_try_push(ek_image_arena, size + EK_IMAGE_HEADER, 16, true);
  if (!block) return NULL; // stb says so: a file too big fails
  EK_MEM_COPY(block, &size, sizeof(size));
  return block + EK_IMAGE_HEADER;
}

void *ek_image_realloc(void *p, u64 size) {
  if (!p) return ek_image_malloc(size);
  u64 old = 0;
  EK_MEM_COPY(&old, (u8 *)p - EK_IMAGE_HEADER, sizeof(old));
  if (size <= old) return p;
  void *grown = ek_image_malloc(size);
  if (!grown) return NULL;
  EK_MEM_COPY(grown, p, old);
  return grown;
}

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb/stb_image.h"

#define STBI_WRITE_NO_STDIO
#include "stb/stb_image_write.h"
// Public in stb_image_write, but declared only in its implementation (ek_vendors.c).
unsigned char *stbi_write_png_to_mem(const unsigned char *pixels, ptrdiff_t stride_bytes, int x, int y, int n, int *out_len);

ek_err_t ek_image_decode(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_image_t *out) {
  EK_ASSERT(arena != scratch);
  *out = (ek_image_t){0};
  if (!file.len || file.len > 0x7FFFFFFFu) return EK_ERR_INVALID_DATA;
  if (ek_qoi_is(file)) {
    ek_qoi_desc_t desc;
    ek_err_t err = ek_qoi_info(file, &desc);
    if (err == EK_OK && (desc.width > EK_IMAGE_MAX_SIDE || desc.height > EK_IMAGE_MAX_SIDE ||
                         (u64)desc.width * desc.height > EK_IMAGE_MAX_PIXELS)) {
      err = EK_ERR_INVALID_DATA;
    }
    if (err == EK_OK) {
      ek_temp_t undo = ek_temp_begin(arena);
      *out = ek_image_alloc(arena, desc.width, desc.height, false);
      err = !out->rgba ? EK_ERR_OUT_OF_MEMORY
                       : ek_qoi_decode(file, 4, out->rgba, (u64)desc.width * desc.height * 4u, &desc);
      if (err != EK_OK) {
        ek_temp_end(undo);
        *out = (ek_image_t){0};
      }
    }
    if (err != EK_OK) EK_LOG(EK_LOG_WARN, "image", "can't decode {} bytes: corrupt QOI", sp_fmt_uint(file.len));
    return err;
  }
  ek_temp_t temp = ek_temp_begin(scratch);
  ek_image_arena = scratch;
  int w = 0, h = 0, channels = 0;
  // What the header claims, before anything is taken for it.
  if (stbi_info_from_memory(file.data, (int)file.len, &w, &h, &channels) && (u64)w * (u64)h > EK_IMAGE_MAX_PIXELS) {
    ek_image_arena = NULL;
    EK_LOG(EK_LOG_WARN, "image", "can't decode {}x{}: too big", sp_fmt_int(w), sp_fmt_int(h));
    ek_temp_end(temp);
    return EK_ERR_INVALID_DATA;
  }
  stbi_uc *px = stbi_load_from_memory(file.data, (int)file.len, &w, &h, &channels, 4);
  ek_image_arena = NULL;
  if (!px || w <= 0 || h <= 0) {
    EK_LOG(EK_LOG_WARN, "image", "can't decode {} bytes: {}", sp_fmt_uint(file.len), sp_fmt_cstr(stbi_failure_reason()));
    ek_temp_end(temp);
    return EK_ERR_INVALID_DATA;
  }
  u64 size = (u64)w * (u64)h * 4u;
  u8 *rgba = ek_arena_try_push(arena, size, 16, false);
  if (!rgba) {
    ek_temp_end(temp);
    return EK_ERR_OUT_OF_MEMORY;
  }
  EK_MEM_COPY(rgba, px, size);
  ek_temp_end(temp);
  *out = (ek_image_t){ .rgba = rgba, .width = (u32)w, .height = (u32)h };
  return EK_OK;
}

ek_err_t ek_image_decode_anim(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_image_anim_t *out) {
  EK_ASSERT(arena != scratch);
  *out = (ek_image_anim_t){0};
  if (file.len < 6u || file.len > 0x7FFFFFFFu || !EK_MEM_EQ(file.data, "GIF8", 4)) { // one frame
    ek_image_t image;
    ek_err_t err = ek_image_decode(arena, scratch, file, &image);
    if (err != EK_OK) return err;
    out->frames = EK_PUSH(arena, ek_image_frame_t);
    out->frames[0].image = image;
    out->count = 1;
    return EK_OK;
  }
  ek_temp_t temp = ek_temp_begin(scratch);
  ek_image_arena = scratch;
  int w = 0, h = 0, count = 0, channels = 0, *delays = NULL;
  bool sane = stbi_info_from_memory(file.data, (int)file.len, &w, &h, &channels) && (u64)w * (u64)h <= EK_IMAGE_MAX_PIXELS;
  stbi_uc *px = sane ? stbi_load_gif_from_memory(file.data, (int)file.len, &delays, &w, &h, &count, &channels, 4) : NULL;
  ek_image_arena = NULL;
  ek_err_t err = EK_OK;
  u64 size = (u64)EK_MAX(w, 0) * (u64)EK_MAX(h, 0) * 4u;
  if (!px || !delays || !size || count <= 0) err = EK_ERR_INVALID_DATA;
  if (err == EK_OK) {
    out->frames = EK_PUSH_ARRAY(arena, ek_image_frame_t, (u32)count);
    out->count = (u32)count;
    for (u32 i = 0; i < out->count; i++) {
      u8 *rgba = ek_arena_try_push(arena, size, 16, false);
      if (!rgba) { // as many as fit
        out->count = i;
        break;
      }
      EK_MEM_COPY(rgba, px + size * i, size);
      out->frames[i] = (ek_image_frame_t){ { rgba, (u32)w, (u32)h }, (f32)delays[i] / 1000.0f };
    }
  } else {
    EK_LOG(EK_LOG_WARN, "image", "can't decode a GIF of {} bytes: {}", sp_fmt_uint(file.len), sp_fmt_cstr(stbi_failure_reason()));
  }
  ek_temp_end(temp);
  return err;
}

// ---------------------------------------------------------------------------
// Radiance RGBE (.hdr): a text header ("#?RADIANCE", lines of variables, a
// blank line, then "-Y H +X W"), then H scanlines of W pixels: R, G, B
// mantissas and a shared exponent. Scanlines from 8 to 32767 wide may be
// run-length coded per channel ("2 2 hi lo", then for each channel runs:
// a count over 128 repeats the next byte count - 128 times, else that many
// literal bytes).

static ek_err_t ek_image_hdr_fail(const char *why) {
  EK_LOG(EK_LOG_WARN, "image", "not a Radiance HDR file: {}", sp_fmt_cstr(why));
  return EK_ERR_INVALID_DATA;
}

// mantissa * 2^(e - 136), as stb_image reads it; e 0 is black.
static f32 ek_image_rgbe(u8 m, u8 e) {
  if (e < 10u) return 0.0f; // below 2^-126: nothing the eye or a half float keeps
  u32 bits = (u32)(e - 9u) << 23;
  f32 scale;
  EK_MEM_COPY(&scale, &bits, 4);
  return (f32)m * scale;
}

ek_err_t ek_image_decode_hdr(ek_arena_t *arena, sp_mem_slice_t file, ek_image_hdr_t *out) {
  *out = (ek_image_hdr_t){0};
  if (file.len < 11) return ek_image_hdr_fail("no #?RADIANCE line");
  const u8 *p = file.data, *end = p + file.len;
  if (!EK_MEM_EQ(p, "#?RADIANCE", 10) && !EK_MEM_EQ(p, "#?RGBE", 6)) return ek_image_hdr_fail("no #?RADIANCE line");
  // Header lines until a blank one (files without a FORMAT line are RGBE).
  for (;;) {
    const u8 *line = p;
    while (p < end && *p != '\n') p++;
    if (p >= end) return ek_image_hdr_fail("the header has no end");
    u64 len = (u64)(p - line);
    if (len && line[len - 1u] == '\r') len--;
    p++;
    if (len == 0) break;
    if (len >= 22 && EK_MEM_EQ(line, "FORMAT=32-bit_rle_xyze", 22)) return ek_image_hdr_fail("XYZE colours");
  }
  // "-Y height +X width": rows top first, pixels left to right (the only orientation read).
  u32 w = 0, h = 0;
  if (end - p < 3 || !EK_MEM_EQ(p, "-Y ", 3)) return ek_image_hdr_fail("only -Y H +X W images");
  p += 3;
  while (p < end && *p >= '0' && *p <= '9') {
    if (h > 32768u) return ek_image_hdr_fail("bad size");
    h = h * 10u + (u32)(*p++ - '0');
  }
  if (end - p < 4 || !EK_MEM_EQ(p, " +X ", 4)) return ek_image_hdr_fail("only -Y H +X W images");
  p += 4;
  while (p < end && *p >= '0' && *p <= '9') {
    if (w > 32768u) return ek_image_hdr_fail("bad size");
    w = w * 10u + (u32)(*p++ - '0');
  }
  while (p < end && *p != '\n') p++;
  if (p >= end) return ek_image_hdr_fail("scanline data cut short or corrupt");
  p++;
  if (w == 0 || h == 0 || w > 32768u || h > 32768u || (u64)w * h > EK_IMAGE_MAX_PIXELS) return ek_image_hdr_fail("bad size");
  // What the header claims, against the fewest bytes its rows can take, before anything is allocated for it: runs of
  // 127 pixels in each of 4 channels, or flat.
  u64 row_least = EK_MIN(4u + 8u * (((u64)w + 126u) / 127u), (u64)w * 4u);
  if ((u64)(end - p) < row_least * h) return ek_image_hdr_fail("scanline data cut short or corrupt");
  ek_temp_t undo = ek_temp_begin(arena);
  f32 *rgb = EK_PUSH_ARRAY(arena, f32, (u64)w * h * 3u);
  ek_temp_t row_temp = ek_temp_begin(arena);
  u8 *row = EK_PUSH_ARRAY(arena, u8, (u64)w * 4u);
  for (u32 y = 0; y < h; y++) {
    if (w >= 8u && w < 32768u && end - p >= 4 && p[0] == 2 && p[1] == 2 && (p[2] & 0x80u) == 0) {
      if ((((u32)p[2] << 8) | p[3]) != w) goto bad;
      p += 4;
      for (u32 c = 0; c < 4; c++) { // the channels one after another
        u32 x = 0;
        while (x < w) {
          if (p >= end) goto bad;
          u32 count = *p++;
          if (count > 128u) {
            count -= 128u;
            if (p >= end || x + count > w) goto bad;
            for (u32 i = 0; i < count; i++) row[(x + i) * 4u + c] = *p;
            p++;
          } else {
            if (count == 0 || x + count > w || (u64)(end - p) < count) goto bad;
            for (u32 i = 0; i < count; i++) row[(x + i) * 4u + c] = p[i];
            p += count;
          }
          x += count;
        }
      }
    } else { // flat
      if ((u64)(end - p) < (u64)w * 4u) goto bad;
      EK_MEM_COPY(row, p, (u64)w * 4u);
      p += (u64)w * 4u;
    }
    for (u32 x = 0; x < w; x++) {
      const u8 *px = row + x * 4u;
      f32 *o = rgb + ((u64)y * w + x) * 3u;
      o[0] = ek_image_rgbe(px[0], px[3]);
      o[1] = ek_image_rgbe(px[1], px[3]);
      o[2] = ek_image_rgbe(px[2], px[3]);
    }
  }
  ek_temp_end(row_temp);
  *out = (ek_image_hdr_t){ .rgb = rgb, .width = w, .height = h };
  return EK_OK;
bad:
  ek_temp_end(undo);
  return ek_image_hdr_fail("scanline data cut short or corrupt");
}

// What stb's writers call with each piece: appended to the scratch, which nothing else pushes to meanwhile but stb
// itself, so pieces are gathered in chunks.
typedef struct {
  u8 *data;
  u64 len, cap;
} ek_image_out_t;

static void ek_image_write(void *context, void *data, int size) {
  ek_image_out_t *o = context;
  if (size <= 0) return;
  if (o->len + (u64)size > o->cap) {
    o->cap = EK_MAX(o->cap * 2u, o->len + (u64)size);
    u8 *grown = ek_arena_push_no_zero(ek_image_arena, o->cap, 16);
    EK_MEM_COPY(grown, o->data, o->len);
    o->data = grown;
  }
  EK_MEM_COPY(o->data + o->len, data, (u64)size);
  o->len += (u64)size;
}

sp_mem_slice_t ek_image_encode(ek_arena_t *arena, ek_arena_t *scratch, ek_image_t image, const ek_image_encode_t *how) {
  EK_ASSERT(arena != scratch);
  if (!ek_image_valid(image) || image.width > 0xFFFFu || image.height > 0xFFFFu) return (sp_mem_slice_t){0};
  ek_image_format_t format = how ? how->format : EK_IMAGE_PNG;
  u64 count = (u64)image.width * image.height;
  bool opaque = true;
  for (u64 i = 0; i < count && opaque; i++) opaque = image.rgba[i * 4u + 3u] == 255;

  ek_temp_t temp = ek_temp_begin(scratch);
  const u8 *pixels = image.rgba;
  int channels = 4, w = (int)image.width, h = (int)image.height;
  if (format == EK_IMAGE_QOI) {
    ek_temp_end(temp);
    // An opaque image's ops are the same with or without its alpha: only the header says 3 channels.
    sp_mem_slice_t own = ek_qoi_encode(arena, image.rgba, &(ek_qoi_desc_t){ image.width, image.height, 4, EK_QOI_SRGB });
    if (own.len && opaque) own.data[12] = 3;
    return own;
  }
  if (format == EK_IMAGE_GIF) {
    sp_mem_slice_t own = ek_image_encode_gif(arena, scratch, &(ek_image_frame_t){ .image = image }, 1, &(ek_gif_desc_t){ .dither = EK_DITHER_DIFFUSE });
    ek_temp_end(temp);
    return own;
  }
  if (opaque || format != EK_IMAGE_PNG) { // a quarter smaller, and the usual case for screenshots
    u8 *rgb = ek_arena_push_no_zero(scratch, count * 3u, 16);
    for (u64 i = 0; i < count; i++) {
      rgb[i * 3u + 0] = image.rgba[i * 4u + 0];
      rgb[i * 3u + 1] = image.rgba[i * 4u + 1];
      rgb[i * 3u + 2] = image.rgba[i * 4u + 2];
    }
    pixels = rgb;
    channels = 3;
  }
  ek_image_arena = scratch;
  ek_image_out_t file = {0};
  switch (format) {
    case EK_IMAGE_JPEG: stbi_write_jpg_to_func(ek_image_write, &file, w, h, 3, pixels, how->quality ? (int)EK_MIN(how->quality, 100u) : 90); break;
    case EK_IMAGE_BMP: stbi_write_bmp_to_func(ek_image_write, &file, w, h, 3, pixels); break;
    case EK_IMAGE_PNG:
    case EK_IMAGE_QOI:
    case EK_IMAGE_GIF:
    case EK_IMAGE_FORMATS:
    default: {
      int len = 0;
      file.data = stbi_write_png_to_mem(pixels, (ptrdiff_t)w * channels, w, h, channels, &len);
      file.len = file.data && len > 0 ? (u64)len : 0u;
      break;
    }
  }
  ek_image_arena = NULL;
  sp_mem_slice_t out = {0};
  if (file.len) {
    out.data = ek_arena_push_no_zero(arena, file.len, 16);
    out.len = file.len;
    EK_MEM_COPY(out.data, file.data, file.len);
  }
  ek_temp_end(temp);
  return out;
}
