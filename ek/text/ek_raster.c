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
    ek_raster_quad(acc, w, h, ax, ay, bx, by, cx, cy);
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
