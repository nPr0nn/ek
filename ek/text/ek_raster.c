// The coverage rasterizer (ek_text_raster): exact area coverage of the
// glyph's outline in each pixel, nonzero winding.
//
// Signed area accumulation (as in font-rs and stb_truetype's second
// rasterizer): every line segment adds, to the pixels its rows cross, the
// signed area it sweeps to their right; a running sum along each row then
// gives every pixel its winding-weighted coverage, clamped to [0, 1].
// Overlapping contours (fonts made of overlapping parts) sum past 1 and clamp:
// nonzero fill. Quadratics are flattened finely enough that the chords stay
// within 1/128 pixel of the curve: coarser chords cut corners off curved
// edges (1/16 pixel moves a pixel's coverage by up to 4%).

#define EK_RASTER_MAX_SIDE 2048 // pixels: larger glyphs are Slug's (the atlas stops far below this)

static void ek_raster_line(f32 *acc, s32 w, s32 h, f32 x0, f32 y0, f32 x1, f32 y1) {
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

bool ek_text_raster(const ek_glyph_outline_t *o, f32 size, f32 shift_x, f32 shift_y, ek_arena_t *arena,
                    ek_glyph_bitmap_t *out) {
  *out = (ek_glyph_bitmap_t){0};
  if (!o->curve_count) return true;
  // The bitmap: whole pixels around the scaled bounds (y flips: up in ems, down here).
  f32 left = o->bounds.x * size + shift_x, right = (o->bounds.x + o->bounds.width) * size + shift_x;
  f32 top = -(o->bounds.y + o->bounds.height) * size + shift_y, bottom = -o->bounds.y * size + shift_y;
  s32 x0 = (s32)ek_floorf(left), y0 = (s32)ek_floorf(top);
  s32 w = (s32)ek_ceilf(right) - x0, h = (s32)ek_ceilf(bottom) - y0;
  if (w <= 0 || h <= 0) return true;
  if (w > EK_RASTER_MAX_SIDE || h > EK_RASTER_MAX_SIDE) return false;
  ek_temp_t temp = ek_scratch_begin(arena);
  u64 stride = (u64)w + 2u;
  f32 *acc = EK_PUSH_ARRAY(temp.arena, f32, stride * (u64)h + 1u);
  f32 ox = shift_x - (f32)x0, oy = shift_y - (f32)y0;
  for (u32 i = 0; i < o->curve_count; i++) {
    const ek_curve_t *c = &o->curves[i];
    f32 ax = c->p0.x * size + ox, ay = -c->p0.y * size + oy;
    f32 cx = c->p2.x * size + ox, cy = -c->p2.y * size + oy;
    if (c->line) {
      ek_raster_line(acc, w, h, ax, ay, cx, cy);
      continue;
    }
    f32 bx = c->p1.x * size + ox, by = -c->p1.y * size + oy;
    // A quadratic's chords over n equal steps are within |p0 - 2 p1 + p2| / (4 n^2)
    // of it: n = ceil(sqrt(32 dev)) keeps that under 1/128 pixel.
    f32 ddx = ax - 2.0f * bx + cx, ddy = ay - 2.0f * by + cy;
    f32 dev = ek_sqrtf(ddx * ddx + ddy * ddy);
    u32 n = dev < 1.0f / 32.0f ? 1u : (u32)ek_ceilf(ek_sqrtf(32.0f * dev));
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
  u8 *px = ek_arena_push(arena, (u64)w * (u64)h, 16);
  for (s32 y = 0; y < h; y++) {
    const f32 *row = acc + (u64)y * stride;
    u8 *dst = px + (u64)y * (u64)w;
    f32 sum = 0.0f;
    for (s32 x = 0; x < w; x++) {
      sum += row[x];
      f32 a = ek_absf(sum);
      dst[x] = (u8)(EK_MIN(a, 1.0f) * 255.0f + 0.5f);
    }
  }
  ek_temp_end(temp);
  *out = (ek_glyph_bitmap_t){ .pixels = px, .width = w, .height = h, .x = x0, .y = y0, .channels = 1 };
  return true;
}
