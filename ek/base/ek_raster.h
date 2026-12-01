#ifndef EK_RASTER_H
#define EK_RASTER_H

#include "base/ek_base.h"
#include "base/ek_math.h"

// Exact area coverage of outlines, for whatever fills them on the CPU (glyphs,
// images): each edge adds the signed area it sweeps to its right to acc, h
// rows of w + 2; a running sum along a row is then each pixel's coverage,
// weighted by winding.

static inline void ek_raster_line(f32 *acc, s32 w, s32 h, f32 x0, f32 y0, f32 x1, f32 y1) {
  if (y0 == y1) return;
  f32 dir = 1.0f;
  if (y0 > y1) {
    f32 t = x0; x0 = x1; x1 = t;
    t = y0; y0 = y1; y1 = t;
    dir = -1.0f;
  }
  f32 dxdy = (x1 - x0) / (y1 - y0);
  f32 x = x0;
  if (y0 < 0.0f) {
    x -= y0 * dxdy;
    y0 = 0.0f;
  }
  if (y1 > (f32)h) y1 = (f32)h;
  s32 row_end = (s32)ek_ceilf(y1);
  u64 stride = (u64)w + 2u;
  for (s32 y = (s32)y0; y < row_end; y++) {
    f32 top = EK_MAX((f32)y, y0), bottom = EK_MIN((f32)(y + 1), y1);
    f32 dy = bottom - top;
    if (dy <= 0.0f) continue;
    f32 xnext = x + dxdy * dy;
    f32 d = dy * dir;
    f32 xa = EK_MIN(x, xnext), xb = EK_MAX(x, xnext);
    // Columns left of the bitmap still count (their area lands in column 0).
    xa = EK_CLAMP(xa, 0.0f, (f32)w);
    xb = EK_CLAMP(xb, 0.0f, (f32)w);
    f32 *row = acc + (u64)y * stride;
    f32 xa_floor = ek_floorf(xa);
    s32 ia = (s32)xa_floor;
    s32 ib = (s32)ek_ceilf(xb);
    if (ib <= ia + 1) {
      // Within one column: the part right of the segment's mean x.
      f32 xm = 0.5f * (xa + xb) - xa_floor;
      row[ia] += d - d * xm;
      row[ia + 1] += d * xm;
    } else {
      // Across columns: a trapezoid ramp from xa to xb.
      f32 s = 1.0f / (xb - xa);
      f32 fa = xa - xa_floor;
      f32 a0 = 0.5f * s * (1.0f - fa) * (1.0f - fa);
      f32 fb = xb - (f32)ib + 1.0f;
      f32 am = 0.5f * s * fb * fb;
      row[ia] += d * a0;
      if (ib == ia + 2) {
        row[ia + 1] += d * (1.0f - a0 - am);
      } else {
        f32 a1 = s * (1.5f - fa);
        row[ia + 1] += d * (a1 - a0);
        for (s32 k = ia + 2; k < ib - 1; k++) row[k] += d * s;
        f32 a2 = a1 + (f32)(ib - ia - 3) * s;
        row[ib - 1] += d * (1.0f - a2 - am);
      }
      row[ib] += d * am;
    }
    x = xnext;
  }
}

// A quadratic's chords over n equal steps are within |p0 - 2 p1 + p2| / (4 n^2)
// of it: n = ceil(sqrt(32 dev)) keeps that under 1/128 pixel.
static inline void ek_raster_quad(f32 *acc, s32 w, s32 h, f32 ax, f32 ay, f32 bx, f32 by, f32 cx, f32 cy) {
  f32 ddx = ax - 2.0f * bx + cx, ddy = ay - 2.0f * by + cy;
  f32 dev = ek_sqrtf(ddx * ddx + ddy * ddy);
  u32 n = dev < 1.0f / 32.0f ? 1u : (u32)ek_ceilf(ek_sqrtf(32.0f * EK_MIN(dev, 1e6f)));
  n = EK_MIN(n, 256u);
  f32 px = ax, py = ay, step = 1.0f / (f32)n;
  for (u32 k = 1; k <= n; k++) {
    f32 t = (f32)k * step, u = 1.0f - t;
    f32 qx = u * u * ax + 2.0f * u * t * bx + t * t * cx;
    f32 qy = u * u * ay + 2.0f * u * t * by + t * t * cy;
    if (k == n) {
      qx = cx;
      qy = cy;
    }
    ek_raster_line(acc, w, h, px, py, qx, qy);
    px = qx;
    py = qy;
  }
}

#endif
