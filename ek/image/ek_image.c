// Images in memory (ek_image.h): making, pixels, shape, colour.

// --- rows across lanes ---

typedef void ek_image_rows_fn_t(void *ctx, u32 y0, u32 y1);
typedef struct {
  ek_image_rows_fn_t *fn;
  void *ctx;
  u32 rows, strip;
} ek_image_rows_t;

#define EK_IMAGE_STRIP 16u       // rows a lane takes at a time
#define EK_IMAGE_WIDE  65536u    // pixel-steps from which waking lanes pays (a few hundred microseconds of work)

static void ek_image_rows_task(void *ctx, u64 i) {
  ek_image_rows_t *r = ctx;
  u32 y = (u32)i * r->strip;
  r->fn(r->ctx, y, EK_MIN(y + r->strip, r->rows));
}

// fn over every row; cost: pixels it touches, times how many steps each takes.
static void ek_image_rows(ek_image_rows_fn_t *fn, void *ctx, u32 rows, u64 cost) {
  ek_image_rows_t r = { fn, ctx, rows, EK_IMAGE_STRIP };
  if (cost >= EK_IMAGE_WIDE && rows > 1u && ek_lane_can_assist()) {
    if (rows < EK_IMAGE_STRIP * 4u) r.strip = EK_MAX(rows / 16u, 1u);
    ek_lane_assist(ek_image_rows_task, &r, (rows + r.strip - 1u) / r.strip);
  } else {
    fn(ctx, 0, rows);
  }
}

// --- linear light, premultiplied ---

static inline void ek_image_px_load(const u8 *p, f32 *o) {
  f32 a = (f32)p[3] * (1.0f / 255.0f);
  o[0] = ek_srgb_linear[p[0]] * a;
  o[1] = ek_srgb_linear[p[1]] * a;
  o[2] = ek_srgb_linear[p[2]] * a;
  o[3] = a;
}

static inline void ek_image_px_store(u8 *p, const f32 *c) {
  f32 a = c[3];
  if (!(a > 0.5f / 255.0f)) {
    p[0] = p[1] = p[2] = p[3] = 0;
    return;
  }
  f32 k = 1.0f / a;
  p[0] = ek_srgb_from_linear(c[0] * k);
  p[1] = ek_srgb_from_linear(c[1] * k);
  p[2] = ek_srgb_from_linear(c[2] * k);
  p[3] = a >= 1.0f ? 255u : (u8)(a * 255.0f + 0.5f);
}

static ek_image_t ek_image_alloc(ek_arena_t *arena, u32 width, u32 height, bool zero) {
  if (!width || !height || width > EK_IMAGE_MAX_SIDE || height > EK_IMAGE_MAX_SIDE) return (ek_image_t){0};
  u64 bytes = (u64)width * height * 4u;
  u8 *rgba = ek_arena_try_push(arena, bytes, 16, zero);
  if (!rgba) {
    EK_LOG(EK_LOG_ERROR, "image", "{}x{} doesn't fit in its arena", sp_fmt_uint(width), sp_fmt_uint(height));
    return (ek_image_t){0};
  }
  return (ek_image_t){ rgba, width, height };
}

static inline u8 *ek_image_px(ek_image_t i, u32 x, u32 y) { return i.rgba + ((u64)y * i.width + x) * 4u; }

static inline void ek_image_put(u8 *p, ek_color_t c) { EK_MEM_COPY(p, &c, 4); }
static inline ek_color_t ek_image_get(const u8 *p) { return (ek_color_t){ p[0], p[1], p[2], p[3] }; }

static ek_image_rect_t ek_image_rect_clip(ek_image_rect_t r, ek_image_rect_t to) {
  s64 x0 = EK_MAX((s64)r.x, (s64)to.x), y0 = EK_MAX((s64)r.y, (s64)to.y);
  s64 x1 = EK_MIN((s64)r.x + r.width, (s64)to.x + to.width), y1 = EK_MIN((s64)r.y + r.height, (s64)to.y + to.height);
  if (r.width <= 0 || r.height <= 0 || x1 <= x0 || y1 <= y0) return (ek_image_rect_t){0};
  return (ek_image_rect_t){ (s32)x0, (s32)y0, (s32)(x1 - x0), (s32)(y1 - y0) };
}
static ek_image_rect_t ek_image_whole(ek_image_t i) { return (ek_image_rect_t){ 0, 0, (s32)i.width, (s32)i.height }; }

// --- making ---

static void ek_image_fill_row(u8 *row, u32 count, ek_color_t color) {
  for (u32 x = 0; x < count; x++) ek_image_put(row + x * 4u, color);
}

ek_image_t ek_image_make(ek_arena_t *arena, u32 width, u32 height, ek_color_t color) {
  ek_image_t i = ek_image_alloc(arena, width, height, true);
  if (!i.rgba || ek_color_to_hex(color) == 0) return i;
  ek_image_fill_row(i.rgba, width, color);
  for (u32 y = 1; y < height; y++) EK_MEM_COPY(ek_image_px(i, 0, y), i.rgba, (u64)width * 4u);
  return i;
}

ek_image_t ek_image_checker(ek_arena_t *arena, u32 width, u32 height, u32 cell, ek_color_t a, ek_color_t b) {
  ek_image_t i = ek_image_alloc(arena, width, height, false);
  if (!cell) cell = 1;
  for (u32 y = 0; y < i.height; y++) {
    for (u32 x = 0; x < width; x++) ek_image_put(ek_image_px(i, x, y), ((x / cell) ^ (y / cell)) & 1u ? b : a);
  }
  return i;
}

#define EK_IMAGE_RAMP 1024u
typedef struct {
  ek_image_t out;
  ek_color_t ramp[EK_IMAGE_RAMP + 1u];
  ek_image_gradient_kind_t kind;
  ek_vec2_t from, d;
  f32 length2;
} ek_image_gradient_ctx_t;

static ek_color_t ek_image_gradient_at(const ek_image_gradient_ctx_t *g, f32 x, f32 y) {
  f32 dx = x - g->from.x, dy = y - g->from.y, t;
  f32 along = dx * g->d.x + dy * g->d.y, across = dy * g->d.x - dx * g->d.y;
  switch (g->kind) {
    case EK_IMAGE_RADIAL: t = ek_sqrtf((dx * dx + dy * dy) / g->length2); break;
    case EK_IMAGE_SQUARE: t = EK_MAX(ek_absf(along), ek_absf(across)) / g->length2; break;
    case EK_IMAGE_CONIC: t = ek_atan2f(across, along) / (2.0f * EK_PI); t -= ek_floorf(t); break;
    case EK_IMAGE_LINEAR:
    default: t = along / g->length2; break;
  }
  return g->ramp[(u32)(EK_CLAMP(t, 0.0f, 1.0f) * (f32)EK_IMAGE_RAMP + 0.5f)];
}

static void ek_image_gradient_rows(void *ctx, u32 y0, u32 y1) {
  const ek_image_gradient_ctx_t *g = ctx;
  for (u32 y = y0; y < y1; y++) {
    u8 *p = ek_image_px(g->out, 0, y);
    for (u32 x = 0; x < g->out.width; x++, p += 4) {
      ek_image_put(p, ek_image_gradient_at(g, (f32)x + 0.5f, (f32)y + 0.5f));
    }
  }
}

static void ek_image_gradient_setup(ek_image_gradient_ctx_t *c, const ek_image_gradient_t *g, f32 w, f32 h) {
  c->kind = g->kind;
  c->from = g->from;
  for (u32 i = 0; i <= EK_IMAGE_RAMP; i++) {
    f32 t = (f32)i / (f32)EK_IMAGE_RAMP * (f32)(EK_MAX(g->count, 1u) - 1u);
    u32 k = EK_MIN((u32)t, g->count > 1u ? g->count - 2u : 0u);
    c->ramp[i] = !g->count ? (ek_color_t){0} : g->count == 1u ? g->colors[0] : ek_color_mix(g->colors[k], g->colors[k + 1u], t - (f32)k);
  }
  ek_vec2_t to = g->to;
  if (g->from.x == 0.0f && g->from.y == 0.0f && to.x == 0.0f && to.y == 0.0f) {
    if (g->kind == EK_IMAGE_LINEAR) to = (ek_vec2_t){ 0, h };
    else c->from = (ek_vec2_t){ w * 0.5f, h * 0.5f }, to = (ek_vec2_t){ w * 0.5f + EK_MAX(w, h) * 0.5f, h * 0.5f };
  }
  c->d = (ek_vec2_t){ to.x - c->from.x, to.y - c->from.y };
  c->length2 = EK_MAX(c->d.x * c->d.x + c->d.y * c->d.y, 1e-6f);
}

ek_image_t ek_image_gradient(ek_arena_t *arena, u32 width, u32 height, const ek_image_gradient_t *g) {
  ek_image_t out = ek_image_alloc(arena, width, height, false);
  if (!out.rgba) return out;
  ek_image_gradient_ctx_t c = { .out = out };
  ek_image_gradient_setup(&c, g, (f32)width, (f32)height);
  ek_image_rows(ek_image_gradient_rows, &c, height, (u64)width * height);
  return out;
}

typedef struct {
  ek_image_t out;
  ek_noise_pattern_t pattern;
  f32 step;
  ek_color_t ramp[257];
} ek_image_noise_ctx_t;

static void ek_image_noise_rows(void *ctx, u32 y0, u32 y1) {
  const ek_image_noise_ctx_t *n = ctx;
  for (u32 y = y0; y < y1; y++) {
    u8 *p = ek_image_px(n->out, 0, y);
    for (u32 x = 0; x < n->out.width; x++, p += 4) {
      f32 v = ek_noise_2d(&n->pattern, ((f32)x + 0.5f) * n->step, ((f32)y + 0.5f) * n->step);
      ek_image_put(p, n->ramp[(u32)(EK_CLAMP(v * 0.5f + 0.5f, 0.0f, 1.0f) * 256.0f + 0.5f)]);
    }
  }
}

ek_image_t ek_image_noise(ek_arena_t *arena, u32 width, u32 height, const ek_noise_pattern_t *pattern, f32 scale, ek_color_t low,
                          ek_color_t high) {
  ek_image_t out = ek_image_alloc(arena, width, height, false);
  if (!out.rgba) return out;
  ek_image_noise_ctx_t c = { .out = out, .pattern = *pattern, .step = 1.0f / (scale > 0.0f ? scale : 1.0f) };
  for (u32 i = 0; i <= 256u; i++) c.ramp[i] = ek_color_mix(low, high, (f32)i / 256.0f);
  ek_image_rows(ek_image_noise_rows, &c, height, (u64)width * height * 4u * EK_MAX(pattern->octaves, 1u));
  return out;
}

// --- pixels ---

static bool ek_image_inside(ek_image_t i, s32 x, s32 y) {
  return i.rgba && x >= 0 && y >= 0 && (u32)x < i.width && (u32)y < i.height;
}

ek_color_t ek_image_at(ek_image_t i, s32 x, s32 y) {
  return ek_image_inside(i, x, y) ? ek_image_get(ek_image_px(i, (u32)x, (u32)y)) : (ek_color_t){0};
}

void ek_image_set(ek_image_t i, s32 x, s32 y, ek_color_t color) {
  if (ek_image_inside(i, x, y)) ek_image_put(ek_image_px(i, (u32)x, (u32)y), color);
}

// Bilinear; beyond the rect, its edges.
static void ek_image_bilinear(ek_image_t i, ek_image_rect_t r, f32 x, f32 y, f32 *out) {
  out[0] = out[1] = out[2] = out[3] = 0.0f;
  x -= 0.5f;
  y -= 0.5f;
  f32 fx = ek_floorf(x), fy = ek_floorf(y);
  if (!(fx > -65536.0f && fy > -65536.0f && fx < 65536.0f && fy < 65536.0f)) return;
  for (s32 k = 0; k < 4; k++) {
    s32 px = (s32)fx + (k & 1), py = (s32)fy + (k >> 1);
    px = EK_CLAMP(px, r.x, r.x + r.width - 1);
    py = EK_CLAMP(py, r.y, r.y + r.height - 1);
    f32 w = ((k & 1) ? x - fx : 1.0f - (x - fx)) * ((k >> 1) ? y - fy : 1.0f - (y - fy)), c[4];
    if (w <= 0.0f) continue;
    ek_image_px_load(ek_image_px(i, (u32)px, (u32)py), c);
    for (u32 n = 0; n < 4u; n++) out[n] += c[n] * w;
  }
}

ek_color_t ek_image_sample(ek_image_t i, f32 x, f32 y) {
  if (!ek_image_valid(i)) return (ek_color_t){0};
  f32 c[4];
  u8 p[4];
  ek_image_bilinear(i, ek_image_whole(i), x, y, c);
  ek_image_px_store(p, c);
  return ek_image_get(p);
}

ek_image_rect_t ek_image_bounds(ek_image_t i, u8 threshold) {
  u32 x0 = i.width, y0 = i.height, x1 = 0, y1 = 0;
  for (u32 y = 0; i.rgba && y < i.height; y++) {
    for (u32 x = 0; x < i.width; x++) {
      if (ek_image_px(i, x, y)[3] <= threshold) continue;
      x0 = EK_MIN(x0, x);
      x1 = EK_MAX(x1, x + 1u);
      y0 = EK_MIN(y0, y);
      y1 = y + 1u;
    }
  }
  return x1 > x0 ? (ek_image_rect_t){ (s32)x0, (s32)y0, (s32)(x1 - x0), (s32)(y1 - y0) } : (ek_image_rect_t){0};
}

// --- shape ---

ek_image_t ek_image_copy(ek_arena_t *arena, ek_image_t i, ek_image_rect_t rect, ek_color_t fill) {
  if (!rect.x && !rect.y && !rect.width && !rect.height) rect = ek_image_whole(i);
  if (rect.width <= 0 || rect.height <= 0) return (ek_image_t){0};
  ek_image_rect_t from = i.rgba ? ek_image_rect_clip(rect, ek_image_whole(i)) : (ek_image_rect_t){0};
  bool all = from.width == rect.width && from.height == rect.height;
  ek_image_t out = all ? ek_image_alloc(arena, (u32)rect.width, (u32)rect.height, false)
                       : ek_image_make(arena, (u32)rect.width, (u32)rect.height, fill);
  if (!out.rgba) return out;
  for (s32 y = 0; y < from.height; y++) {
    EK_MEM_COPY(ek_image_px(out, (u32)(from.x - rect.x), (u32)(from.y - rect.y + y)), ek_image_px(i, (u32)from.x, (u32)(from.y + y)),
                (u64)from.width * 4u);
  }
  return out;
}

void ek_image_flip(ek_image_t i, bool left_right, bool top_bottom) {
  if (!ek_image_valid(i)) return;
  for (u32 y = 0; left_right && y < i.height; y++) {
    for (u32 a = 0, b = i.width - 1u; a < b; a++, b--) {
      ek_color_t t = ek_image_get(ek_image_px(i, a, y));
      ek_image_put(ek_image_px(i, a, y), ek_image_get(ek_image_px(i, b, y)));
      ek_image_put(ek_image_px(i, b, y), t);
    }
  }
  for (u32 a = 0, b = i.height - 1u; top_bottom && a < b; a++, b--) {
    for (u32 x = 0; x < i.width; x++) {
      ek_color_t t = ek_image_get(ek_image_px(i, x, a));
      ek_image_put(ek_image_px(i, x, a), ek_image_get(ek_image_px(i, x, b)));
      ek_image_put(ek_image_px(i, x, b), t);
    }
  }
}

ek_image_t ek_image_turn(ek_arena_t *arena, ek_image_t i, s32 quarters) {
  u32 q = (u32)quarters & 3u;
  if (!ek_image_valid(i)) return (ek_image_t){0};
  ek_image_t out = ek_image_alloc(arena, q & 1u ? i.height : i.width, q & 1u ? i.width : i.height, false);
  for (u32 y = 0; y < out.height; y++) {
    for (u32 x = 0; x < out.width; x++) {
      u32 sx = q == 0 ? x : q == 1u ? y : q == 2u ? i.width - 1u - x : i.width - 1u - y;
      u32 sy = q == 0 ? y : q == 1u ? i.height - 1u - x : q == 2u ? i.height - 1u - y : x;
      ek_image_put(ek_image_px(out, x, y), ek_image_get(ek_image_px(i, sx, sy)));
    }
  }
  return out;
}

// --- colour ---

typedef struct {
  ek_image_t image;
  ek_image_adjust_t a;
  f32 gain[3], slope, chroma, cos, sin, black, range, power;
  bool lab;
} ek_image_adjust_ctx_t;

static void ek_image_adjust_rows(void *ctx, u32 y0, u32 y1) {
  const ek_image_adjust_ctx_t *c = ctx;
  for (u32 y = y0; y < y1; y++) {
    u8 *p = ek_image_px(c->image, 0, y);
    for (u32 x = 0; x < c->image.width; x++, p += 4) {
      ek_vec3_t v = { ek_srgb_linear[p[0]] * c->gain[0], ek_srgb_linear[p[1]] * c->gain[1], ek_srgb_linear[p[2]] * c->gain[2] };
      if (c->lab) {
        ek_vec3_t o = ek_oklab_from_linear(v);
        f32 l = (o.x - c->black) * c->range;
        if (c->power != 1.0f) l = l > 0.0f ? ek_exp2f(ek_log2f(l) * c->power) : 0.0f;
        l = (l - 0.5f) * c->slope + 0.5f;
        v = ek_oklab_to_linear((ek_vec3_t){ EK_MAX(l, 0.0f), (o.y * c->cos - o.z * c->sin) * c->chroma, (o.y * c->sin + o.z * c->cos) * c->chroma });
      }
      p[0] = ek_srgb_from_linear(v.x);
      p[1] = ek_srgb_from_linear(v.y);
      p[2] = ek_srgb_from_linear(v.z);
      if (c->a.invert) p[0] = (u8)(255u - p[0]), p[1] = (u8)(255u - p[1]), p[2] = (u8)(255u - p[2]);
      if (c->a.tint.a != 255u && ek_color_to_hex(c->a.tint)) p[3] = (u8)(((u32)p[3] * c->a.tint.a + 127u) / 255u);
    }
  }
}

void ek_image_adjust(ek_image_t image, const ek_image_adjust_t *a) {
  if (!ek_image_valid(image)) return;
  ek_image_adjust_ctx_t c = { .image = image, .a = *a };
  f32 light = ek_exp2f(a->exposure), warm = EK_CLAMP(a->temperature, -1.0f, 1.0f), contrast = EK_CLAMP(a->contrast, -1.0f, 1.0f);
  ek_vec4_t tint = ek_color_to_hex(a->tint) ? ek_color_to_linear(a->tint) : (ek_vec4_t){ 1, 1, 1, 1 };
  c.gain[0] = light * tint.x * ek_exp2f(warm * 0.5f);
  c.gain[1] = light * tint.y * ek_exp2f(warm * 0.05f);
  c.gain[2] = light * tint.z * ek_exp2f(warm * -0.7f);
  c.slope = contrast < 0.0f ? 1.0f + contrast : 1.0f + contrast * 2.0f;
  c.chroma = 1.0f + EK_CLAMP(a->saturation, -1.0f, 1.0f);
  c.cos = ek_cosf(a->hue * (EK_PI / 180.0f));
  c.sin = ek_sinf(a->hue * (EK_PI / 180.0f));
  c.black = a->black;
  c.range = 1.0f / EK_MAX((a->white > 0.0f ? a->white : 1.0f) - a->black, 1e-3f);
  c.power = a->gamma > 0.0f ? 1.0f / a->gamma : 1.0f;
  c.lab = c.slope != 1.0f || c.chroma != 1.0f || a->hue != 0.0f || c.black != 0.0f || c.range != 1.0f || c.power != 1.0f;
  ek_image_rows(ek_image_adjust_rows, &c, image.height, (u64)image.width * image.height * (c.lab ? 8u : 1u));
}

typedef struct {
  ek_image_t image;
  ek_vec3_t from;
  ek_color_t to;
  f32 tolerance;
} ek_image_replace_ctx_t;

static void ek_image_replace_rows(void *ctx, u32 y0, u32 y1) {
  const ek_image_replace_ctx_t *c = ctx;
  for (u32 y = y0; y < y1; y++) {
    u8 *p = ek_image_px(c->image, 0, y);
    ek_color_t last = {0}, result = {0};
    for (u32 x = 0; x < c->image.width; x++, p += 4) {
      ek_color_t in = ek_image_get(p);
      if (!in.a) continue;
      if (x && EK_MEM_EQ(&in, &last, 4)) { // runs of one colour are the usual case
        ek_image_put(p, result);
        continue;
      }
      ek_vec3_t o = ek_color_to_oklab(in);
      f32 a = o.x - c->from.x, b = o.y - c->from.y, d = o.z - c->from.z, off = ek_sqrtf(a * a + b * b + d * d);
      f32 k = c->tolerance > 0.0f ? (c->tolerance - off) / (c->tolerance * 0.5f) : off < 1e-4f ? 1.0f : 0.0f;
      ek_color_t to = c->to;
      to.a = (u8)(((u32)to.a * in.a + 127u) / 255u);
      last = in;
      result = k <= 0.0f ? in : ek_color_mix(in, to, k);
      ek_image_put(p, result);
    }
  }
}

void ek_image_replace(ek_image_t image, ek_color_t from, ek_color_t to, f32 tolerance) {
  if (!ek_image_valid(image)) return;
  ek_image_replace_ctx_t c = { image, ek_color_to_oklab(from), to, tolerance };
  ek_image_rows(ek_image_replace_rows, &c, image.height, (u64)image.width * image.height * 6u);
}

void ek_image_channel(ek_image_t to, ek_channel_t into, ek_image_t from, ek_channel_t which, bool invert) {
  if (!ek_image_valid(to) || into > EK_CHANNEL_ALPHA) return;
  bool constant = which == EK_CHANNEL_ONE || which == EK_CHANNEL_ZERO;
  u32 w = constant ? to.width : EK_MIN(to.width, from.width), h = constant ? to.height : EK_MIN(to.height, from.height);
  if (!constant && !from.rgba) return;
  for (u32 y = 0; y < h; y++) {
    for (u32 x = 0; x < w; x++) {
      const u8 *p = constant ? NULL : ek_image_px(from, x, y);
      u8 v = which == EK_CHANNEL_ONE ? 255u : which == EK_CHANNEL_ZERO ? 0u
             : which == EK_CHANNEL_LUMA ? ek_srgb_from_linear(ek_color_luminance(ek_image_get(p))) : p[which];
      ek_image_px(to, x, y)[into] = invert ? (u8)(255u - v) : v;
    }
  }
}
