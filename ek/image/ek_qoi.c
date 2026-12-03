// QOI (ek_qoi.h), from the specification at qoiformat.org: the reference
// encoder's bytes (qoi.h, 2021; the unit tests keep a hash of its output), and
// its pixels for every file it decodes whole.
//
// A pixel is one u32 in memory order (R | G << 8 | B << 16 | A << 24): a run is
// one compare, a pixel one 4-byte load or store, the index hash one multiply,
// and the small differences byte-wise adds within the word.

#define EK_QOI_OP_DIFF 0x40u
#define EK_QOI_OP_LUMA 0x80u
#define EK_QOI_OP_RUN  0xC0u
#define EK_QOI_OP_RGB  0xFEu
#define EK_QOI_OP_RGBA 0xFFu

// (r * 3 + g * 5 + b * 7 + a * 11) % 64. The bytes go to 16-bit lanes of a
// u64 (r, b, g, a at bits 0, 16, 32, 48); one multiply sums the four products
// into the top byte, and every other product lands below it without a carry.
static inline u32 ek_qoi_hash(u32 px) {
  u64 v = px;
  v = (v & 0xFF00FF00u) << 24 | (v & 0x00FF00FFu);
  return (u32)((v * (3ull << 56 | 7ull << 40 | 5ull << 24 | 11ull << 8)) >> 56) & 63u;
}

// Adds two pixels byte by byte, each byte wrapping on its own.
static inline u32 ek_qoi_add(u32 a, u32 b) {
  return ((a & 0x7F7F7F7Fu) + (b & 0x7F7F7F7Fu)) ^ ((a ^ b) & 0x80808080u);
}

static inline u32 ek_qoi_load_be32(const u8 *p) {
  u32 v;
  EK_MEM_COPY(&v, p, 4);
  return EK_BSWAP32(v);
}

static inline void ek_qoi_store_be32(u8 *p, u32 v) {
  v = EK_BSWAP32(v);
  EK_MEM_COPY(p, &v, 4);
}

static const u8 ek_qoi_end[EK_QOI_END_SIZE] = { 0, 0, 0, 0, 0, 0, 0, 1 };

static bool ek_qoi_desc_ok(const ek_qoi_desc_t *desc) {
  return desc->width && desc->height && (desc->channels == 3 || desc->channels == 4) &&
         (desc->colorspace == EK_QOI_SRGB || desc->colorspace == EK_QOI_LINEAR) &&
         (u64)desc->width * desc->height <= EK_QOI_MAX_PIXELS;
}

bool ek_qoi_is(sp_mem_slice_t file) {
  return file.len >= 4 && EK_MEM_EQ(file.data, "qoif", 4);
}

ek_err_t ek_qoi_info(sp_mem_slice_t file, ek_qoi_desc_t *desc) {
  *desc = (ek_qoi_desc_t){ 0 };
  if (file.len < EK_QOI_HEADER_SIZE + EK_QOI_END_SIZE || !ek_qoi_is(file)) return EK_ERR_INVALID_DATA;
  ek_qoi_desc_t d = {
    .width = ek_qoi_load_be32(file.data + 4),
    .height = ek_qoi_load_be32(file.data + 8),
    .channels = file.data[12],
    .colorspace = (ek_qoi_colorspace_t)file.data[13],
  };
  if (!d.width || !d.height || (d.channels != 3 && d.channels != 4) || file.data[13] > 1) return EK_ERR_INVALID_DATA;
  u64 pixels = (u64)d.width * d.height;
  if (pixels > EK_QOI_MAX_PIXELS) return EK_ERR_UNSUPPORTED;
  // An op makes 62 pixels at the most: a header that claims more than the file's ops could make is not believed.
  if (pixels > (file.len - EK_QOI_HEADER_SIZE - EK_QOI_END_SIZE) * 62u) return EK_ERR_INVALID_DATA;
  *desc = d;
  return EK_OK;
}

u64 ek_qoi_encode_max_bytes(const ek_qoi_desc_t *desc) {
  if (!ek_qoi_desc_ok(desc)) return 0;
  return EK_QOI_HEADER_SIZE + EK_QOI_END_SIZE + (u64)desc->width * desc->height * (desc->channels + 1u);
}

// Pixel i of `channels` bytes as a u32 (alpha 255 for RGB).
static inline u32 ek_qoi_pixel(const u8 *pixels, u64 i, u32 channels) {
  u32 px;
  if (channels == 4) {
    EK_MEM_COPY(&px, pixels + i * 4u, 4);
  } else {
    const u8 *p = pixels + i * 3u;
    px = (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | 0xFF000000u;
  }
  return px;
}

// Where the pixels from i on that equal px end. A function of its own, out of
// the main loop: inlined there, the scan slowed a photo's encoding (few runs)
// by 15% on wasm.
static u64 ek_qoi_run_end(const u8 *pixels, u64 i, u64 n, u32 channels, u32 px) {
  if (channels == 4) {
    while (i < n && ek_qoi_pixel(pixels, i, 4) == px) i++;
  } else {
    while (i < n && ek_qoi_pixel(pixels, i, 3) == px) i++;
  }
  return i;
}

// The ops for n pixels of `channels` bytes (a constant at each call, so each
// gets its own loop); returns where they end.
static inline u64 ek_qoi_encode_ops(const u8 *pixels, u64 n, u32 channels, u8 *out, u64 at) {
  u32 index[64] = { 0 }, prev = 0xFF000000u;
  for (u64 i = 0; i < n; i++) {
    u32 px = ek_qoi_pixel(pixels, i, channels);
    if (px == prev) {
      // A run is measured in one scan, then written as the reference writes it
      // pixel by pixel: runs of 62 while they last, then the rest.
      u64 j = ek_qoi_run_end(pixels, i + 1u, n, channels, prev), len = j - i;
      for (; len >= 62u; len -= 62u) out[at++] = (u8)(EK_QOI_OP_RUN | 61u);
      if (len) out[at++] = (u8)(EK_QOI_OP_RUN | (len - 1u));
      i = j - 1u;
      continue;
    }
    u32 slot = ek_qoi_hash(px);
    if (index[slot] == px) {
      out[at++] = (u8)slot;
    } else {
      index[slot] = px;
      if ((px ^ prev) >> 24 == 0) { // same alpha
        s32 dr = (s8)(u8)(px - prev), dg = (s8)(u8)((px >> 8) - (prev >> 8)), db = (s8)(u8)((px >> 16) - (prev >> 16));
        s32 rg = dr - dg, bg = db - dg;
        if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
          out[at++] = (u8)(EK_QOI_OP_DIFF | (u32)(dr + 2) << 4 | (u32)(dg + 2) << 2 | (u32)(db + 2));
        } else if (dg >= -32 && dg <= 31 && rg >= -8 && rg <= 7 && bg >= -8 && bg <= 7) {
          out[at++] = (u8)(EK_QOI_OP_LUMA | (u32)(dg + 32));
          out[at++] = (u8)((u32)(rg + 8) << 4 | (u32)(bg + 8));
        } else {
          out[at++] = EK_QOI_OP_RGB;
          EK_MEM_COPY(out + at, &px, 3);
          at += 3;
        }
      } else {
        out[at++] = EK_QOI_OP_RGBA;
        EK_MEM_COPY(out + at, &px, 4);
        at += 4;
      }
    }
    prev = px;
  }
  return at;
}

u64 ek_qoi_encode_into(const u8 *pixels, const ek_qoi_desc_t *desc, u8 *out, u64 out_cap) {
  u64 max = ek_qoi_encode_max_bytes(desc);
  if (!max || out_cap < max) return 0; // the worst case fits: no checks in the loop
  EK_MEM_COPY(out, "qoif", 4);
  ek_qoi_store_be32(out + 4, desc->width);
  ek_qoi_store_be32(out + 8, desc->height);
  out[12] = (u8)desc->channels;
  out[13] = (u8)desc->colorspace;
  u64 n = (u64)desc->width * desc->height;
  u64 at = desc->channels == 4 ? ek_qoi_encode_ops(pixels, n, 4, out, EK_QOI_HEADER_SIZE)
                               : ek_qoi_encode_ops(pixels, n, 3, out, EK_QOI_HEADER_SIZE);
  EK_MEM_COPY(out + at, ek_qoi_end, EK_QOI_END_SIZE);
  return at + EK_QOI_END_SIZE;
}

sp_mem_slice_t ek_qoi_encode(ek_arena_t *arena, const u8 *pixels, const ek_qoi_desc_t *desc) {
  u64 max = ek_qoi_encode_max_bytes(desc);
  if (!max) return (sp_mem_slice_t){ 0 };
  u8 *out = ek_arena_try_push(arena, max, 16, false);
  if (!out) return (sp_mem_slice_t){ 0 };
  u64 len = ek_qoi_encode_into(pixels, desc, out, max);
  ek_arena_pop_to(arena, ek_arena_pos(arena) - (max - len)); // give back what the worst case didn't need
  return (sp_mem_slice_t){ .data = out, .len = len };
}

ek_err_t ek_qoi_decode(sp_mem_slice_t file, u32 channels, u8 *out, u64 out_cap, ek_qoi_desc_t *desc) {
  ek_err_t err = ek_qoi_info(file, desc);
  if (err != EK_OK) return err;
  if (!channels) channels = desc->channels;
  if (channels != 3 && channels != 4) return EK_ERR_INVALID_ARGUMENT;
  u64 n = (u64)desc->width * desc->height;
  if (out_cap < n * channels) return EK_ERR_INVALID_ARGUMENT;

  // Ops come before the end marker, never in it (as the reference reads them).
  const u8 *d = file.data;
  u64 at = EK_QOI_HEADER_SIZE, end = file.len - EK_QOI_END_SIZE;
  u32 index[64] = { 0 }, px = 0xFF000000u;
  bool rgba = channels == 4;
  for (u64 i = 0; i < n;) {
    if (at >= end) return EK_ERR_INVALID_DATA;
    u32 b = d[at++];
    if (b < EK_QOI_OP_DIFF) {
      px = index[b];
    } else if (b < EK_QOI_OP_LUMA) { // -2..1 each, biased by 2
      px = ek_qoi_add(ek_qoi_add(px, (b >> 4 & 3u) | (b >> 2 & 3u) << 8 | (b & 3u) << 16), 0x00FEFEFEu);
    } else if (b < EK_QOI_OP_RUN) { // green -32..31; red and blue -8..7 from it
      if (at >= end) return EK_ERR_INVALID_DATA;
      u32 b2 = d[at++], dg = (b & 63u) - 32u, base = dg - 8u;
      px = ek_qoi_add(px, ((base + (b2 >> 4)) & 0xFFu) | (dg & 0xFFu) << 8 | ((base + (b2 & 15u)) & 0xFFu) << 16);
    } else if (b < EK_QOI_OP_RGB) {
      index[ek_qoi_hash(px)] = px; // what the reference does after every op, a run included
      u64 stop = EK_MIN(i + (b & 63u) + 1u, n);
      if (rgba) {
        for (; i < stop; i++) EK_MEM_COPY(out + i * 4u, &px, 4);
      } else {
        for (; i < stop; i++) EK_MEM_COPY(out + i * 3u, &px, 3);
      }
      continue;
    } else if (b == EK_QOI_OP_RGB) {
      if (end - at < 3) return EK_ERR_INVALID_DATA;
      px = (px & 0xFF000000u) | (u32)d[at] | (u32)d[at + 1] << 8 | (u32)d[at + 2] << 16;
      at += 3;
    } else {
      if (end - at < 4) return EK_ERR_INVALID_DATA;
      EK_MEM_COPY(&px, d + at, 4);
      at += 4;
    }
    index[ek_qoi_hash(px)] = px;
    if (rgba) {
      EK_MEM_COPY(out + i * 4u, &px, 4);
    } else {
      EK_MEM_COPY(out + i * 3u, &px, 3);
    }
    i++;
  }
  // The end marker follows the last op (anything after it is not ours to judge).
  if (!EK_MEM_EQ(d + at, ek_qoi_end, EK_QOI_END_SIZE)) return EK_ERR_INVALID_DATA;
  return EK_OK;
}
