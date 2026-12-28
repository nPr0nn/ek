// Filters (ek_image.h): blur, sharpen, convolve, distances and what comes of
// them (fields, outlines, bleeding), normal maps, selections, differences.

// --- blur ---

#define EK_BLUR_SIGMA 12.0f // wider blurs work on a smaller copy: past here nothing that fine is left

typedef struct {
  ek_image_t image;
  f32 *mid;       // premultiplied linear, after the first pass
  const f32 *k;
  s32 r;
} ek_blur_ctx_t;

static void ek_blur_x(void *ctx, u32 y0, u32 y1) {
  const ek_blur_ctx_t *c = ctx;
  s32 w = (s32)c->image.width;
  ek_temp_t t = ek_scratch_begin(NULL);
  f32 *line = EK_PUSH_ARRAY_NO_ZERO(t.arena, f32, (u64)(w + 2 * c->r) * 4u);
  for (u32 y = y0; y < y1; y++) {
    for (s32 x = -c->r; x < w + c->r; x++) ek_image_px_load(ek_image_px(c->image, (u32)EK_CLAMP(x, 0, w - 1), y), line + (x + c->r) * 4);
    f32 *o = c->mid + (u64)y * (u32)w * 4u;
    for (s32 x = 0; x < w; x++, o += 4) {
      const f32 *s = line + x * 4;
      f32 a[4] = { 0, 0, 0, 0 };
      for (s32 i = 0; i <= 2 * c->r; i++, s += 4) for (u32 q = 0; q < 4u; q++) a[q] += s[q] * c->k[i];
      EK_MEM_COPY(o, a, sizeof(a));
    }
  }
  ek_temp_end(t);
}

static void ek_blur_y(void *ctx, u32 y0, u32 y1) {
  const ek_blur_ctx_t *c = ctx;
  u32 n = c->image.width * 4u;
  ek_temp_t t = ek_scratch_begin(NULL);
  f32 *sum = EK_PUSH_ARRAY_NO_ZERO(t.arena, f32, n);
  for (u32 y = y0; y < y1; y++) {
    EK_MEM_ZERO(sum, n * sizeof(f32));
    for (s32 i = -c->r; i <= c->r; i++) {
      const f32 *s = c->mid + (u64)(u32)EK_CLAMP((s32)y + i, 0, (s32)c->image.height - 1) * n;
      f32 k = c->k[i + c->r];
      for (u32 x = 0; x < n; x++) sum[x] += s[x] * k;
    }
    for (u32 x = 0; x < c->image.width; x++) ek_image_px_store(ek_image_px(c->image, x, y), sum + x * 4u);
  }
  ek_temp_end(t);
}

void ek_image_blur(ek_arena_t *scratch, ek_image_t image, f32 sigma) {
  if (!ek_image_valid(image) || !(sigma > 0.05f)) return;
  sigma = EK_MIN(sigma, 1000.0f);
  ek_temp_t t = ek_temp_begin(scratch);
  if (sigma > EK_BLUR_SIGMA && image.width > 1u && image.height > 1u) {
    f32 by = 2.0f;
    while (sigma / by > EK_BLUR_SIGMA) by *= 2.0f;
    u32 w = EK_MAX((u32)ek_ceilf((f32)image.width / by), 1u), h = EK_MAX((u32)ek_ceilf((f32)image.height / by), 1u);
    ek_image_t little = ek_image_resize(scratch, image, w, h, EK_RESIZE_AREA);
    ek_image_blur(scratch, little, sigma / by);
    ek_image_t back = ek_image_resize(scratch, little, image.width, image.height, EK_RESIZE_MITCHELL);
    if (back.rgba) EK_MEM_COPY(image.rgba, back.rgba, (u64)image.width * image.height * 4u); // else no memory: as it was
    ek_temp_end(t);
    return;
  }
  s32 r = (s32)ek_ceilf(sigma * 3.0f);
  f32 *k = EK_PUSH_ARRAY(scratch, f32, 2u * (u32)r + 1u), sum = 0.0f;
  for (s32 i = -r; i <= r; i++) sum += k[i + r] = ek_exp2f(-0.72134752f * (f32)(i * i) / (sigma * sigma));
  for (s32 i = 0; i <= 2 * r; i++) k[i] /= sum;
  ek_blur_ctx_t c = { image, EK_PUSH_ARRAY_NO_ZERO(scratch, f32, (u64)image.width * image.height * 4u), k, r };
  u64 cost = (u64)image.width * image.height * (u64)(r + 1);
  ek_image_rows(ek_blur_x, &c, image.height, cost);
  ek_image_rows(ek_blur_y, &c, image.height, cost);
  ek_temp_end(t);
}

typedef struct {
  ek_image_t image, soft;
  f32 amount;
} ek_sharpen_ctx_t;

static void ek_sharpen_rows(void *ctx, u32 y0, u32 y1) {
  const ek_sharpen_ctx_t *c = ctx;
  for (u32 y = y0; y < y1; y++) {
    for (u32 x = 0; x < c->image.width; x++) {
      u8 *p = ek_image_px(c->image, x, y);
      f32 a[4], b[4];
      ek_image_px_load(p, a);
      ek_image_px_load(ek_image_px(c->soft, x, y), b);
      for (u32 q = 0; q < 3u; q++) a[q] += (a[q] - b[q]) * c->amount;
      ek_image_px_store(p, a);
    }
  }
}

void ek_image_sharpen(ek_arena_t *scratch, ek_image_t image, f32 sigma, f32 amount) {
  if (!ek_image_valid(image) || amount == 0.0f) return;
  ek_temp_t t = ek_temp_begin(scratch);
  ek_sharpen_ctx_t c = { image, ek_image_copy(scratch, image, (ek_image_rect_t){0}, (ek_color_t){0}), amount };
  ek_image_blur(scratch, c.soft, sigma);
  ek_image_rows(ek_sharpen_rows, &c, image.height, (u64)image.width * image.height * 2u);
  ek_temp_end(t);
}

typedef struct {
  ek_image_t out, in;
  const f32 *k;
  s32 w, h;
  f32 scale, bias;
} ek_convolve_ctx_t;

static void ek_convolve_rows(void *ctx, u32 y0, u32 y1) {
  const ek_convolve_ctx_t *c = ctx;
  for (u32 y = y0; y < y1; y++) {
    for (u32 x = 0; x < c->out.width; x++) {
      f32 sum[4] = { 0, 0, 0, 0 };
      for (s32 j = 0; j < c->h; j++) {
        for (s32 i = 0; i < c->w; i++) {
          f32 k = c->k[j * c->w + i], v[4];
          if (k == 0.0f) continue;
          ek_image_px_load(ek_image_px(c->in, (u32)EK_CLAMP((s32)x + i - c->w / 2, 0, (s32)c->in.width - 1),
                                       (u32)EK_CLAMP((s32)y + j - c->h / 2, 0, (s32)c->in.height - 1)), v);
          for (u32 q = 0; q < 3u; q++) sum[q] += v[q] * k;
        }
      }
      u8 *p = ek_image_px(c->out, x, y);
      sum[3] = (f32)p[3] * (1.0f / 255.0f); // its alpha stays
      for (u32 q = 0; q < 3u; q++) sum[q] = sum[q] * c->scale + c->bias * sum[3];
      ek_image_px_store(p, sum);
    }
  }
}

void ek_image_convolve(ek_arena_t *scratch, ek_image_t image, const f32 *kernel, u32 width, u32 height, f32 scale, f32 bias) {
  if (!ek_image_valid(image) || !width || !height) return;
  ek_temp_t t = ek_temp_begin(scratch);
  f32 sum = 0.0f;
  for (u32 i = 0; i < width * height; i++) sum += kernel[i];
  if (scale == 0.0f) scale = ek_absf(sum) > 1e-6f ? 1.0f / sum : 1.0f;
  ek_convolve_ctx_t c = { image, ek_image_copy(scratch, image, (ek_image_rect_t){0}, (ek_color_t){0}), kernel, (s32)width, (s32)height, scale, bias };
  ek_image_rows(ek_convolve_rows, &c, image.height, (u64)image.width * image.height * width * height);
  ek_temp_end(t);
}

// --- distances ---

// Each pixel learns which source is nearest from its neighbours, in two sweeps (8SSED): from[i] is a pixel's index, its
// own where it is a source, -1 where none is known yet. offset (may be NULL) is added to a source's distance.
static f32 ek_nearest_cost(s32 source, s32 x, s32 y, s32 w, const f32 *offset) {
  f32 dx = (f32)(source % w - x), dy = (f32)(source / w - y);
  return ek_sqrtf(dx * dx + dy * dy) + (offset ? offset[source] : 0.0f);
}

static void ek_nearest_sweep(s32 *from, const f32 *offset, s32 w, s32 h) {
  for (u32 sweep = 0; sweep < 2u; sweep++) {
    s32 dir = sweep ? -1 : 1;
    for (s32 row = 0; row < h; row++) {
      s32 y = sweep ? h - 1 - row : row;
      for (u32 pass = 0; pass < 2u; pass++) {
        s32 way = pass ? -dir : dir;
        for (s32 col = 0; col < w; col++) {
          s32 x = way > 0 ? col : w - 1 - col, i = y * w + x;
          f32 best = from[i] < 0 ? 1e20f : ek_nearest_cost(from[i], x, y, w, offset);
          const s32 near_by[4][2] = { { -way, 0 }, { 0, -dir }, { -way, -dir }, { way, -dir } };
          for (u32 k = 0; k < 4u; k++) {
            s32 nx = x + near_by[k][0], ny = y + near_by[k][1];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
            s32 o = from[ny * w + nx];
            if (o < 0 || o == from[i]) continue;
            f32 d = ek_nearest_cost(o, x, y, w, offset);
            if (d < best) best = d, from[i] = o;
          }
        }
      }
    }
  }
}

// Pixels to the alpha's edge, negative inside. A pixel's alpha says how far past its middle the edge is (all of it: half
// a pixel), so soft edges are measured between pixels.
static f32 *ek_image_distance(ek_arena_t *arena, ek_image_t image) {
  u64 n = (u64)image.width * image.height;
  f32 *out = EK_PUSH_ARRAY_NO_ZERO(arena, f32, n);
  ek_temp_t t = ek_temp_begin(arena);
  f32 *offset = EK_PUSH_ARRAY_NO_ZERO(arena, f32, n);
  s32 *from = EK_PUSH_ARRAY_NO_ZERO(arena, s32, n);
  s32 w = (s32)image.width, h = (s32)image.height;
  for (u32 side = 0; side < 2u; side++) { // outside, inside
    for (u64 i = 0; i < n; i++) {
      u8 a = image.rgba[i * 4u + 3u];
      offset[i] = (f32)a * (1.0f / 255.0f) - 0.5f;
      if (!side) offset[i] = -offset[i];
      from[i] = (side ? a < 255u : a > 0u) ? (s32)i : -1;
    }
    ek_nearest_sweep(from, offset, w, h);
    for (s32 i = 0; i < w * h; i++) {
      u8 a = image.rgba[(u64)i * 4u + 3u];
      if (a == (side ? 255u : 0u)) {
        f32 d = from[i] < 0 ? 1e6f : EK_MAX(ek_nearest_cost(from[i], i % w, i / w, w, offset), 0.0f);
        out[i] = side ? -d : d;
      } else if (a > 0u && a < 255u) {
        out[i] = 0.5f - (f32)a * (1.0f / 255.0f);
      }
    }
  }
  ek_temp_end(t);
  return out;
}

ek_image_t ek_image_field(ek_arena_t *arena, ek_image_t image, f32 range) {
  if (!ek_image_valid(image)) return (ek_image_t){0};
  s32 pad = (s32)ek_ceilf(EK_CLAMP(range, 1.0f, 512.0f));
  ek_image_t out = ek_image_copy(arena, image, (ek_image_rect_t){ -pad, -pad, (s32)image.width + 2 * pad, (s32)image.height + 2 * pad }, (ek_color_t){0});
  if (!out.rgba) return out;
  ek_temp_t t = ek_temp_begin(arena);
  f32 *d = ek_image_distance(arena, out);
  for (u64 i = 0; i < (u64)out.width * out.height; i++) {
    u8 *p = out.rgba + i * 4u;
    p[0] = p[1] = p[2] = 255;
    p[3] = (u8)(EK_CLAMP(0.5f - d[i] / (2.0f * (f32)pad), 0.0f, 1.0f) * 255.0f + 0.5f);
  }
  ek_temp_end(t);
  return out;
}

ek_image_t ek_image_outline(ek_arena_t *arena, ek_image_t image, const ek_image_outline_t *o) {
  if (!ek_image_valid(image)) return (ek_image_t){0};
  f32 width = EK_CLAMP(o->width, 0.0f, 512.0f), soft = EK_CLAMP(o->softness, 0.0f, 512.0f);
  s32 pad = (s32)ek_ceilf(width + soft) + 1;
  ek_image_t out = ek_image_copy(arena, image, (ek_image_rect_t){ -pad, -pad, (s32)image.width + 2 * pad, (s32)image.height + 2 * pad }, (ek_color_t){0});
  if (!out.rgba) return out;
  ek_temp_t t = ek_temp_begin(arena);
  f32 *d = ek_image_distance(arena, out), edge = EK_MAX(soft, 1.0f);
  u8 bytes[4];
  f32 ink[4], px[4], sum[4];
  ek_image_put(bytes, o->color);
  ek_image_px_load(bytes, ink);
  for (u64 i = 0; i < (u64)out.width * out.height; i++) {
    u8 *p = out.rgba + i * 4u;
    f32 k = EK_CLAMP((width + edge * 0.5f - d[i]) / edge, 0.0f, 1.0f); // all of it inside; the picture goes over it
    if (soft > 0.0f) k = k * k * (3.0f - 2.0f * k);
    ek_image_px_load(p, px);
    for (u32 q = 0; q < 4u; q++) sum[q] = o->only ? ink[q] * k * (1.0f - px[3]) : px[q] + ink[q] * k * (1.0f - px[3]);
    ek_image_px_store(p, sum);
  }
  ek_temp_end(t);
  return out;
}

void ek_image_bleed(ek_arena_t *scratch, ek_image_t image) {
  if (!ek_image_valid(image)) return;
  s32 n = (s32)(image.width * image.height);
  ek_temp_t t = ek_temp_begin(scratch);
  s32 *from = EK_PUSH_ARRAY_NO_ZERO(scratch, s32, (u64)image.width * image.height);
  for (s32 i = 0; i < n; i++) from[i] = image.rgba[(u64)i * 4u + 3u] ? i : -1;
  ek_nearest_sweep(from, NULL, (s32)image.width, (s32)image.height);
  for (s32 i = 0; i < n; i++) {
    u8 *p = image.rgba + (u64)i * 4u;
    if (p[3] == 0 && from[i] >= 0) EK_MEM_COPY(p, image.rgba + (u64)from[i] * 4u, 3);
  }
  ek_temp_end(t);
}

// --- normal maps ---

ek_image_t ek_image_normal_map(ek_arena_t *arena, ek_image_t image, f32 strength, bool tiles) {
  if (!ek_image_valid(image)) return (ek_image_t){0};
  ek_image_t out = ek_image_alloc(arena, image.width, image.height, false);
  ek_temp_t t = ek_temp_begin(arena);
  s32 w = (s32)image.width, h = (s32)image.height;
  f32 *height = EK_PUSH_ARRAY_NO_ZERO(arena, f32, (u64)image.width * image.height);
  for (s32 i = 0; i < w * h; i++) { // heights are data: bytes as they are
    const u8 *p = image.rgba + (u64)i * 4u;
    height[i] = ((f32)p[0] + (f32)p[1] + (f32)p[2]) * (1.0f / 765.0f);
  }
  for (s32 y = 0; y < h; y++) {
    for (s32 x = 0; x < w; x++) {
      f32 n[9];
      for (s32 k = 0; k < 9; k++) {
        s32 a = x + k % 3 - 1, b = y + k / 3 - 1;
        a = tiles ? (a + w) % w : EK_CLAMP(a, 0, w - 1);
        b = tiles ? (b + h) % h : EK_CLAMP(b, 0, h - 1);
        n[k] = height[b * w + a];
      }
      f32 dx = ((n[2] - n[0]) + 2.0f * (n[5] - n[3]) + (n[8] - n[6])) * strength;
      f32 dy = ((n[6] - n[0]) + 2.0f * (n[7] - n[1]) + (n[8] - n[2])) * strength, k = 127.5f / ek_sqrtf(dx * dx + dy * dy + 1.0f);
      ek_image_put(ek_image_px(out, (u32)x, (u32)y), (ek_color_t){ (u8)(127.5f - dx * k + 0.5f), (u8)(127.5f + dy * k + 0.5f), (u8)(127.5f + k + 0.5f), 255 });
    }
  }
  ek_temp_end(t);
  return out;
}

// --- selections ---

ek_image_t ek_image_select(ek_arena_t *arena, ek_image_t image, s32 x, s32 y, f32 tolerance, bool connected) {
  if (!ek_image_valid(image)) return (ek_image_t){0};
  ek_image_t mask = ek_image_alloc(arena, image.width, image.height, true);
  if (!ek_image_inside(image, x, y)) return mask;
  s32 w = (s32)image.width, h = (s32)image.height;
  ek_color_t seed = ek_image_at(image, x, y);
  ek_vec3_t lab = ek_color_to_oklab(seed);
  ek_temp_t t = ek_temp_begin(arena);
  u8 *state = EK_PUSH_ARRAY(arena, u8, (u64)image.width * image.height); // 0 not looked at, 1 like it, 2 not
  ek_color_t last = seed;
  bool last_like = true;
#define EK_SELECT_LIKE(i)                                                                                        \
  do {                                                                                                           \
    ek_color_t c_ = ek_image_get(image.rgba + (u64)(i) * 4u);                                                    \
    if (!EK_MEM_EQ(&c_, &last, 4)) {                                                                             \
      ek_vec3_t o_ = ek_color_to_oklab(c_);                                                                      \
      f32 a_ = ((f32)c_.a - (f32)seed.a) * (1.0f / 255.0f);                                                      \
      f32 d_ = (o_.x - lab.x) * (o_.x - lab.x) + (o_.y - lab.y) * (o_.y - lab.y) + (o_.z - lab.z) * (o_.z - lab.z); \
      if (!c_.a && !seed.a) d_ = 0.0f;                                                                           \
      last = c_;                                                                                                 \
      last_like = d_ + a_ * a_ <= tolerance * tolerance;                                                         \
    }                                                                                                            \
    state[i] = last_like ? 1u : 2u;                                                                              \
  } while (0)
  if (!connected) {
    for (s32 i = 0; i < w * h; i++) {
      EK_SELECT_LIKE(i);
      if (state[i] == 1u) ek_image_put(mask.rgba + (u64)i * 4u, EK_WHITE);
    }
  } else {
    // Spans: each entry is a pixel whose run is still to be filled; a pixel is pushed at most once.
    s32 *stack = EK_PUSH_ARRAY_NO_ZERO(arena, s32, (u64)image.width * image.height), top = 0;
    stack[top++] = y * w + x;
    state[y * w + x] = 1;
    while (top) {
      s32 i = stack[--top], px = i % w;
      ek_image_put(mask.rgba + (u64)i * 4u, EK_WHITE);
      const s32 to[4] = { px > 0 ? i - 1 : -1, px + 1 < w ? i + 1 : -1, i >= w ? i - w : -1, i + w < w * h ? i + w : -1 };
      for (u32 k = 0; k < 4u; k++) {
        if (to[k] < 0 || state[to[k]]) continue;
        EK_SELECT_LIKE(to[k]);
        if (state[to[k]] == 1u) stack[top++] = to[k];
      }
    }
  }
#undef EK_SELECT_LIKE
  ek_temp_end(t);
  return mask;
}

// --- differences ---

ek_image_t ek_image_diff(ek_arena_t *arena, ek_image_t a, ek_image_t b, ek_image_diff_t *out) {
  ek_image_diff_t d = {0};
  u32 w = EK_MAX(a.rgba ? a.width : 0u, b.rgba ? b.width : 0u), h = EK_MAX(a.rgba ? a.height : 0u, b.rgba ? b.height : 0u);
  ek_image_t map = ek_image_alloc(arena, w, h, false);
  u64 sum = 0;
  for (u32 y = 0; y < map.height; y++) {
    for (u32 x = 0; x < map.width; x++) {
      ek_color_t p = ek_image_at(a, (s32)x, (s32)y), q = ek_image_at(b, (s32)x, (s32)y);
      u32 most = 0;
      const s32 off[4] = { (s32)p.r - q.r, (s32)p.g - q.g, (s32)p.b - q.b, (s32)p.a - q.a };
      for (u32 k = 0; k < 4u; k++) {
        u32 v = (u32)(off[k] < 0 ? -off[k] : off[k]);
        if (k < 3u && !p.a && !q.a) v = 0; // nobody sees these
        most = EK_MAX(most, v);
        sum += v;
      }
      d.pixels += most != 0;
      d.largest = EK_MAX(d.largest, most);
      // Where they agree: the picture, faint. Where not: red to yellow.
      u8 faint = (u8)(ek_srgb_from_linear(ek_color_luminance(p)) / 4u + 8u);
      ek_image_put(ek_image_px(map, x, y), most ? (ek_color_t){ 255, (u8)EK_MIN(most * 2u, 255u), 0, 255 } : (ek_color_t){ faint, faint, faint, 255 });
    }
  }
  d.mean = map.rgba ? (f32)((f64)sum / ((f64)w * (f64)h * 4.0)) : 0.0f;
  d.same_size = a.width == b.width && a.height == b.height;
  if (out) *out = d;
  return map;
}

// --- packing ---

typedef struct { u32 x, y, width; } ek_pack_step_t;

// A skyline: the silhouette of what is placed, as steps. Each rect goes where its top ends lowest.
static bool ek_pack_try(ek_pack_step_t *sky, const u32 *order, const ek_image_t *images, u32 count, u32 side_w, u32 side_h, u32 pad, ek_image_rect_t *rects) {
  u32 n = 1;
  sky[0] = (ek_pack_step_t){ 0, 0, side_w };
  for (u32 k = 0; k < count; k++) {
    u32 id = order[k], w = images[id].width + pad, h = images[id].height + pad;
    rects[id] = (ek_image_rect_t){0};
    if (!ek_image_valid(images[id])) continue;
    u32 best_y = UINT32_MAX, best = 0, best_w = UINT32_MAX;
    for (u32 i = 0; i < n; i++) {
      u32 y = 0, left = w, j = i;
      if (sky[i].x + w > side_w) break;
      while (left) {
        y = EK_MAX(y, sky[j].y);
        left -= EK_MIN(left, sky[j].width);
        j++;
      }
      if (y + h <= side_h && (y + h < best_y || (y + h == best_y && sky[i].width < best_w))) best_y = y + h, best = i, best_w = sky[i].width;
    }
    if (best_y == UINT32_MAX) return false;
    u32 x = sky[best].x;
    rects[id] = (ek_image_rect_t){ (s32)x, (s32)(best_y - h), (s32)images[id].width, (s32)images[id].height };
    // Its top is a new step; those under it go, or lose their left part.
    EK_MEM_MOVE(sky + best + 1u, sky + best, (n - best) * sizeof(*sky));
    n++;
    sky[best] = (ek_pack_step_t){ x, best_y, w };
    u32 i = best + 1u;
    while (i < n && sky[i].x < x + w) {
      u32 cut = x + w - sky[i].x;
      if (cut < sky[i].width) {
        sky[i].x += cut;
        sky[i].width -= cut;
        break;
      }
      EK_MEM_MOVE(sky + i, sky + i + 1u, (n - i - 1u) * sizeof(*sky));
      n--;
    }
  }
  return true;
}

ek_image_t ek_image_pack(ek_arena_t *arena, const ek_image_t *images, u32 count, u32 padding, ek_image_rect_t *rects) {
  ek_temp_t t = ek_temp_begin(arena);
  u64 area = 0;
  u32 widest = 1, tallest = 1;
  u32 *order = EK_PUSH_ARRAY(arena, u32, EK_MAX(count, 1u)), *tmp = EK_PUSH_ARRAY(arena, u32, EK_MAX(count, 1u));
  u64 *keys = EK_PUSH_ARRAY(arena, u64, EK_MAX(count, 1u)), *tmp_keys = EK_PUSH_ARRAY(arena, u64, EK_MAX(count, 1u));
  bool any = false;
  padding = EK_MIN(padding, 64u);
  for (u32 i = 0; i < count; i++) {
    bool valid = ek_image_valid(images[i]);
    order[i] = i;
    keys[i] = valid ? (u64)(0xFFFFu - EK_MIN(images[i].height, 0xFFFFu)) << 16 | (0xFFFFu - EK_MIN(images[i].width, 0xFFFFu)) : UINT32_MAX; // tallest first
    rects[i] = (ek_image_rect_t){0};
    if (!valid) continue;
    any = true;
    area += (u64)(images[i].width + padding) * (images[i].height + padding);
    widest = EK_MAX(widest, images[i].width + padding);
    tallest = EK_MAX(tallest, images[i].height + padding);
  }
  ek_sort_u64(keys, order, tmp_keys, tmp, count, 0, 32);
  ek_pack_step_t *sky = EK_PUSH_ARRAY(arena, ek_pack_step_t, count + 2u);
  u32 w = 16, h = 16;
  while (w < widest) w *= 2u;
  while (h < tallest) h *= 2u;
  bool fits = false;
  while (any && w <= EK_IMAGE_MAX_SIDE && h <= EK_IMAGE_MAX_SIDE) { // the smallest powers of two, as square as can be
    fits = (u64)w * h >= area && ek_pack_try(sky, order, images, count, w, h, padding, rects);
    if (fits) break;
    if (w <= h) w *= 2u;
    else h *= 2u;
  }
  ek_temp_end(t);
  if (!fits) {
    for (u32 i = 0; i < count; i++) rects[i] = (ek_image_rect_t){0};
    return (ek_image_t){0};
  }
  ek_image_t sheet = ek_image_alloc(arena, w, h, true);
  for (u32 i = 0; i < count; i++) {
    for (s32 y = 0; y < rects[i].height; y++) EK_MEM_COPY(ek_image_px(sheet, (u32)rects[i].x, (u32)(rects[i].y + y)), ek_image_px(images[i], 0, (u32)y), (u64)rects[i].width * 4u);
  }
  return sheet;
}
