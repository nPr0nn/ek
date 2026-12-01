// Filling outlines (ek_image.h): exact area coverage (base/ek_raster.h), then
// the paint, blended row by row across lanes.

typedef struct {
  ek_image_t target;
  ek_image_rect_t area;
  const f32 *cover;
  u64 stride;
  ek_image_paint_t paint;
  f32 ink[4];
  ek_image_gradient_ctx_t *gradient;
} ek_fill_ctx_t;

static void ek_fill_rows(void *ctx, u32 y0, u32 y1) {
  const ek_fill_ctx_t *c = ctx;
  for (u32 row = y0; row < y1; row++) {
    const f32 *acc = c->cover + row * c->stride;
    u32 y = (u32)c->area.y + row;
    f32 sum = 0.0f;
    for (s32 i = 0; i < c->area.width; i++) {
      sum += acc[i];
      f32 k = ek_absf(sum);
      if (c->paint.even_odd) {
        k -= 2.0f * ek_floorf(k * 0.5f);
        if (k > 1.0f) k = 2.0f - k;
      }
      k = EK_MIN(k, 1.0f);
      if (k < 1.0f / 512.0f) continue;
      u32 x = (u32)(c->area.x + i);
      if (c->paint.mask.rgba) k *= (f32)ek_image_px(c->paint.mask, x, y)[3] * (1.0f / 255.0f);
      const f32 *ink = c->ink;
      f32 px[4];
      if (c->gradient) {
        u8 bytes[4];
        ek_image_put(bytes, ek_image_gradient_at(c->gradient, (f32)x + 0.5f, (f32)y + 0.5f));
        ek_image_px_load(bytes, px);
        ink = px;
      } else if (c->paint.pattern.rgba) {
        ek_image_px_load(ek_image_px(c->paint.pattern, x % c->paint.pattern.width, y % c->paint.pattern.height), px);
        for (u32 q = 0; q < 4u; q++) px[q] *= c->ink[q];
        ink = px;
      }
      ek_image_blend(ek_image_px(c->target, x, y), ink, c->paint.blend, k);
    }
  }
}

static f32 ek_fill_coord(f32 v) { return v == v ? EK_CLAMP(v, -1e6f, 1e6f) : 0.0f; }

void ek_image_fill_curves(ek_arena_t *scratch, ek_image_t target, const ek_curve_t *curves, u32 count, const ek_image_paint_t *paint) {
  if (!ek_image_valid(target) || !count) return;
  f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  for (u32 i = 0; i < count; i++) {
    const ek_vec2_t p[3] = { curves[i].p0, curves[i].line ? curves[i].p0 : curves[i].p1, curves[i].p2 };
    for (u32 k = 0; k < 3u; k++) {
      x0 = EK_MIN(x0, ek_fill_coord(p[k].x));
      x1 = EK_MAX(x1, ek_fill_coord(p[k].x));
      y0 = EK_MIN(y0, ek_fill_coord(p[k].y));
      y1 = EK_MAX(y1, ek_fill_coord(p[k].y));
    }
  }
  s32 ax = (s32)ek_floorf(x0), ay = (s32)ek_floorf(y0);
  ek_image_rect_t area = ek_image_rect_clip((ek_image_rect_t){ ax, ay, (s32)ek_ceilf(x1) - ax, (s32)ek_ceilf(y1) - ay }, ek_image_whole(target));
  if (paint->clip.width || paint->clip.height) area = ek_image_rect_clip(area, paint->clip);
  if (!area.width) return;
  ek_temp_t t = ek_temp_begin(scratch);
  u64 stride = (u64)area.width + 2u;
  f32 *acc = EK_PUSH_ARRAY(scratch, f32, stride * (u64)area.height + 1u), ox = (f32)area.x, oy = (f32)area.y;
  for (u32 i = 0; i < count; i++) {
    const ek_curve_t *c = &curves[i];
    ek_vec2_t a = { ek_fill_coord(c->p0.x) - ox, ek_fill_coord(c->p0.y) - oy }, b = { ek_fill_coord(c->p2.x) - ox, ek_fill_coord(c->p2.y) - oy };
    if (c->line) ek_raster_line(acc, area.width, area.height, a.x, a.y, b.x, b.y);
    else ek_raster_quad(acc, area.width, area.height, a.x, a.y, ek_fill_coord(c->p1.x) - ox, ek_fill_coord(c->p1.y) - oy, b.x, b.y);
  }
  ek_fill_ctx_t c = { .target = target, .area = area, .cover = acc, .stride = stride, .paint = *paint };
  if (paint->mask.width != target.width || paint->mask.height != target.height) c.paint.mask = (ek_image_t){0};
  if (!ek_image_valid(paint->pattern)) c.paint.pattern = (ek_image_t){0};
  u8 bytes[4];
  ek_image_put(bytes, ek_color_to_hex(paint->color) ? paint->color : EK_WHITE);
  ek_image_px_load(bytes, c.ink);
  if (paint->gradient) {
    c.gradient = EK_PUSH(scratch, ek_image_gradient_ctx_t);
    ek_image_gradient_setup(c.gradient, paint->gradient, (f32)target.width, (f32)target.height);
  }
  ek_image_rows(ek_fill_rows, &c, (u32)area.height, (u64)area.width * (u32)area.height);
  ek_temp_end(t);
}

// A stroke is its pieces, all wound the same way: a box a segment, a disc a corner (and an end). Where they overlap
// the windings add and the coverage stops at 1.
void ek_image_stroke(ek_arena_t *scratch, ek_image_t target, const ek_vec2_t *points, u32 count, f32 width, bool closed, const ek_image_paint_t *paint) {
  if (!ek_image_valid(target) || !count || !(width > 0.0f)) return;
  ek_temp_t t = ek_temp_begin(scratch);
  f32 r = width * 0.5f;
  u32 sides = EK_CLAMP((u32)ek_ceilf(ek_sqrtf(r) * 9.0f), 8u, 128u), n = 0;
  ek_curve_t *curves = EK_PUSH_ARRAY(scratch, ek_curve_t, (u64)count * (sides + 4u));
  for (u32 i = 0; i < count; i++) {
    ek_vec2_t a = points[i], b = points[(i + 1u) % count];
    for (u32 k = 0; k < sides; k++) {
      f32 u = 2.0f * EK_PI * (f32)k / (f32)sides, v = 2.0f * EK_PI * (f32)((k + 1u) % sides) / (f32)sides;
      curves[n++] = (ek_curve_t){ .p0 = { a.x + r * ek_cosf(u), a.y + r * ek_sinf(u) }, .p2 = { a.x + r * ek_cosf(v), a.y + r * ek_sinf(v) }, .line = true };
    }
    f32 dx = b.x - a.x, dy = b.y - a.y, d = ek_sqrtf(dx * dx + dy * dy);
    if ((i + 1u == count && !closed) || !(d > 0.0f)) continue;
    dx *= r / d;
    dy *= r / d;
    const ek_vec2_t box[4] = { { a.x + dy, a.y - dx }, { b.x + dy, b.y - dx }, { b.x - dy, b.y + dx }, { a.x - dy, a.y + dx } };
    for (u32 k = 0; k < 4u; k++) curves[n++] = (ek_curve_t){ .p0 = box[k], .p2 = box[(k + 1u) % 4u], .line = true };
  }
  ek_image_paint_t p = *paint;
  p.even_odd = false;
  ek_image_fill_curves(scratch, target, curves, n, &p);
  ek_temp_end(t);
}
