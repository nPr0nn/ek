// Resizing (ek_image.h): each axis filtered on its own, in linear light with
// premultiplied alpha. A strip of rows of the result filters only the source
// rows it needs, so memory is a few rows a lane whatever the sizes.

typedef struct {
  u32 *first, *count;
  f32 *weights; // span each
  u32 span;
} ek_resize_axis_t;

static f32 ek_resize_kernel(ek_resize_filter_t f, f32 x) {
  x = ek_absf(x);
  switch (f) {
    case EK_RESIZE_LANCZOS:
      if (x < 1e-5f) return 1.0f;
      if (x >= 3.0f) return 0.0f;
      return 3.0f * ek_sinf(EK_PI * x) * ek_sinf(EK_PI * x / 3.0f) / (EK_PI * EK_PI * x * x);
    case EK_RESIZE_MITCHELL:
      if (x < 1.0f) return (7.0f * x * x * x - 12.0f * x * x + 16.0f / 3.0f) / 6.0f;
      if (x < 2.0f) return (-7.0f / 3.0f * x * x * x + 12.0f * x * x - 20.0f * x + 32.0f / 3.0f) / 6.0f;
      return 0.0f;
    case EK_RESIZE_BILINEAR:
    case EK_RESIZE_AREA:
    case EK_RESIZE_NEAREST:
    case EK_RESIZE_FILTERS:
    default: return x < 1.0f ? 1.0f - x : 0.0f;
  }
}

static ek_resize_axis_t ek_resize_axis(ek_arena_t *arena, u32 from, u32 to, ek_resize_filter_t filter) {
  f32 scale = (f32)from / (f32)to, wide = EK_MAX(scale, 1.0f);
  f32 reach = (filter == EK_RESIZE_LANCZOS ? 3.0f : filter == EK_RESIZE_MITCHELL ? 2.0f : 1.0f) * wide;
  ek_resize_axis_t a = { .span = EK_MIN((u32)(reach * 2.0f) + 3u, from) };
  a.first = EK_PUSH_ARRAY(arena, u32, to);
  a.count = EK_PUSH_ARRAY(arena, u32, to);
  a.weights = EK_PUSH_ARRAY(arena, f32, (u64)to * a.span);
  for (u32 i = 0; i < to; i++) {
    f32 *w = a.weights + (u64)i * a.span;
    if (filter == EK_RESIZE_NEAREST) {
      a.first[i] = EK_MIN((u32)(((u64)i * 2u + 1u) * from / ((u64)to * 2u)), from - 1u);
      a.count[i] = 1;
      w[0] = 1.0f;
      continue;
    }
    f32 x0 = (f32)i * scale, x1 = (f32)(i + 1u) * scale, middle = ((f32)i + 0.5f) * scale;
    s32 lo, hi;
    if (filter == EK_RESIZE_AREA) lo = (s32)ek_floorf(x0), hi = (s32)ek_ceilf(x1);
    else lo = (s32)ek_floorf(middle - reach), hi = (s32)ek_ceilf(middle + reach);
    u32 first = (u32)EK_CLAMP(lo, 0, (s32)from - 1);
    f32 sum = 0.0f;
    u32 n = 0;
    for (s32 k = lo; k < hi; k++) { // beyond the edges: the edge pixel again
      f32 v = filter == EK_RESIZE_AREA ? EK_MAX(EK_MIN(x1, (f32)(k + 1)) - EK_MAX(x0, (f32)k), 0.0f)
                                       : ek_resize_kernel(filter, ((f32)k + 0.5f - middle) / wide);
      if (v == 0.0f) continue;
      u32 at = (u32)EK_CLAMP(k, 0, (s32)from - 1) - first;
      if (at >= a.span) continue;
      w[at] += v;
      sum += v;
      n = EK_MAX(n, at + 1u);
    }
    a.first[i] = first;
    a.count[i] = EK_MAX(n, 1u);
    if (sum == 0.0f) w[0] = sum = 1.0f;
    for (u32 k = 0; k < a.count[i]; k++) w[k] /= sum;
  }
  return a;
}

typedef struct {
  ek_image_t from, to;
  ek_resize_axis_t x, y;
} ek_resize_ctx_t;

static void ek_resize_rows(void *ctx, u32 y0, u32 y1) {
  const ek_resize_ctx_t *c = ctx;
  if (y1 - y0 > EK_IMAGE_STRIP) { // on one lane: strips too
    for (u32 y = y0; y < y1; y += EK_IMAGE_STRIP) ek_resize_rows(ctx, y, EK_MIN(y + EK_IMAGE_STRIP, y1));
    return;
  }
  ek_temp_t t = ek_scratch_begin(NULL);
  u32 lo = c->from.height, hi = 0, w = c->to.width;
  for (u32 y = y0; y < y1; y++) {
    lo = EK_MIN(lo, c->y.first[y]);
    hi = EK_MAX(hi, c->y.first[y] + c->y.count[y]);
  }
  f32 *line = EK_PUSH_ARRAY_NO_ZERO(t.arena, f32, (u64)c->from.width * 4u);
  f32 *rows = EK_PUSH_ARRAY_NO_ZERO(t.arena, f32, (u64)(hi - lo) * w * 4u), *sum = EK_PUSH_ARRAY_NO_ZERO(t.arena, f32, (u64)w * 4u);
  for (u32 y = lo; y < hi; y++) {
    const u8 *p = ek_image_px(c->from, 0, y);
    for (u32 x = 0; x < c->from.width; x++) ek_image_px_load(p + x * 4u, line + x * 4u);
    f32 *o = rows + (u64)(y - lo) * w * 4u;
    for (u32 x = 0; x < w; x++, o += 4) {
      const f32 *s = line + c->x.first[x] * 4u, *k = c->x.weights + (u64)x * c->x.span;
      f32 r = 0, g = 0, b = 0, a = 0;
      for (u32 i = 0; i < c->x.count[x]; i++, s += 4) r += s[0] * k[i], g += s[1] * k[i], b += s[2] * k[i], a += s[3] * k[i];
      o[0] = r, o[1] = g, o[2] = b, o[3] = a;
    }
  }
  for (u32 y = y0; y < y1; y++) {
    EK_MEM_ZERO(sum, (u64)w * 4u * sizeof(f32));
    const f32 *k = c->y.weights + (u64)y * c->y.span;
    for (u32 i = 0; i < c->y.count[y]; i++) {
      const f32 *s = rows + (u64)(c->y.first[y] + i - lo) * w * 4u;
      f32 m = k[i];
      for (u32 x = 0; x < w * 4u; x++) sum[x] += s[x] * m;
    }
    u8 *p = ek_image_px(c->to, 0, y);
    for (u32 x = 0; x < w; x++) ek_image_px_store(p + x * 4u, sum + x * 4u);
  }
  ek_temp_end(t);
}

ek_image_t ek_image_resize(ek_arena_t *arena, ek_image_t image, u32 width, u32 height, ek_resize_filter_t filter) {
  if (!ek_image_valid(image)) return (ek_image_t){0};
  if (width == image.width && height == image.height) return ek_image_copy(arena, image, (ek_image_rect_t){0}, (ek_color_t){0});
  ek_image_t out = ek_image_alloc(arena, width, height, false);
  if (!out.rgba) return out;
  ek_temp_t t = ek_temp_begin(arena);
  if (filter == EK_RESIZE_NEAREST) { // exact copies
    ek_resize_axis_t x = ek_resize_axis(arena, image.width, width, filter), y = ek_resize_axis(arena, image.height, height, filter);
    for (u32 j = 0; j < height; j++) {
      for (u32 i = 0; i < width; i++) EK_MEM_COPY(ek_image_px(out, i, j), ek_image_px(image, x.first[i], y.first[j]), 4);
    }
  } else {
    ek_resize_ctx_t c = { image, out, ek_resize_axis(arena, image.width, width, filter), ek_resize_axis(arena, image.height, height, filter) };
    ek_image_rows(ek_resize_rows, &c, height, ((u64)image.width * image.height + (u64)width * height) * 4u);
  }
  ek_temp_end(t);
  return out;
}
