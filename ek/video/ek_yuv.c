// Colour space conversions (ek_video.h):
//   - RGBA8 / BGRA8 (sRGB) -> I420 (BT.709, limited range: Y 16..235, Cb/Cr 16..240)
//   - I420 (BT.601, limited range — MPEG-1) -> RGBA8 (sRGB, alpha 255)
// Fixed-point 16-bit fraction math, pure C11, safe across lanes on disjoint row ranges.
// Unity fragment.

static void ek_yuv_from_rgbx(const u8 *src, u32 stride, u32 w, u32 h, u8 *y, u8 *u, u8 *v, u32 row0, u32 row1, bool bgra) {
  row1 = EK_MIN(row1, h);
  u64 step = stride ? (u64)stride : (u64)w * 4u;
  u32 cw = (w + 1u) / 2u;
  u32 ri = bgra ? 2u : 0u;
  u32 bi = bgra ? 0u : 2u;
  for (u32 r = row0; r < row1; r++) {
    const u8 *p = src + (u64)r * step;
    u8 *yo = y + (u64)r * w;
    for (u32 x = 0; x < w; x++, p += 4) {
      s32 l = 11966 * p[ri] + 40254 * p[1] + 4064 * p[bi];
      yo[x] = (u8)(16 + ((l + 32768) >> 16));
    }
    if (r & 1u) continue;
    // The chroma row: this row and the next (the last row stands for both when h is odd).
    const u8 *a = src + (u64)r * step, *b = r + 1u < h ? a + step : a;
    u8 *uo = u + (u64)(r / 2u) * cw, *vo = v + (u64)(r / 2u) * cw;
    for (u32 cx = 0; cx < cw; cx++) {
      u32 x0 = cx * 2u, x1 = x0 + 1u < w ? x0 + 1u : x0;
      s32 R = a[x0 * 4u + ri] + a[x1 * 4u + ri] + b[x0 * 4u + ri] + b[x1 * 4u + ri];
      s32 G = a[x0 * 4u + 1u] + a[x1 * 4u + 1u] + b[x0 * 4u + 1u] + b[x1 * 4u + 1u];
      s32 B = a[x0 * 4u + bi] + a[x1 * 4u + bi] + b[x0 * 4u + bi] + b[x1 * 4u + bi];
      // Sums of four: shift two more.
      s32 cb = -6596 * R - 22189 * G + 28784 * B, cr = 28784 * R - 26145 * G - 2639 * B;
      uo[cx] = (u8)EK_CLAMP(128 + ((cb + (1 << 17)) >> 18), 16, 240);
      vo[cx] = (u8)EK_CLAMP(128 + ((cr + (1 << 17)) >> 18), 16, 240);
    }
  }
}

void ek_video_rgba_to_i420(const u8 *rgba, u32 stride, u32 w, u32 h, u8 *y, u8 *u, u8 *v, u32 row0, u32 row1) {
  ek_yuv_from_rgbx(rgba, stride, w, h, y, u, v, row0, row1, false);
}

void ek_video_bgra_to_i420(const u8 *bgra, u32 stride, u32 w, u32 h, u8 *y, u8 *u, u8 *v, u32 row0, u32 row1) {
  ek_yuv_from_rgbx(bgra, stride, w, h, y, u, v, row0, row1, true);
}

// BT.601 limited-range I420 -> RGBA8 (sRGB, alpha 255), matching MPEG-1 / pl_mpeg.
void ek_video_i420_to_rgba(const u8 *y, u32 y_stride, const u8 *cb, u32 cb_stride, const u8 *cr, u32 cr_stride,
                           u32 w, u32 h, u8 *rgba, u32 row0, u32 row1) {
  row1 = EK_MIN(row1, h);
  for (u32 r = row0; r < row1; r++) {
    const u8 *yr = y + (u64)r * y_stride;
    const u8 *cbr = cb + (u64)(r >> 1) * cb_stride;
    const u8 *crr = cr + (u64)(r >> 1) * cr_stride;
    u8 *dst = rgba + (u64)r * w * 4u;
    for (u32 x = 0; x < w; x++) {
      u32 cx = x >> 1;
      s32 yv = 76309 * ((s32)yr[x] - 16);
      s32 bv = (s32)cbr[cx] - 128;
      s32 rv = (s32)crr[cx] - 128;
      s32 rr = (yv + 104597 * rv + 32768) >> 16;
      s32 gg = (yv - 25674 * bv - 53279 * rv + 32768) >> 16;
      s32 bb = (yv + 132201 * bv + 32768) >> 16;
      dst[x * 4u + 0u] = (u8)EK_CLAMP(rr, 0, 255);
      dst[x * 4u + 1u] = (u8)EK_CLAMP(gg, 0, 255);
      dst[x * 4u + 2u] = (u8)EK_CLAMP(bb, 0, 255);
      dst[x * 4u + 3u] = 255u;
    }
  }
}
