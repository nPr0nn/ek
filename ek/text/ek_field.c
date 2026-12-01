// Distance fields of glyphs (ek_text_field): SDF (one channel, the true
// signed distance) and MTSDF (multi-channel pseudo-distances in RGB, the
// true distance in alpha), made from the outline at runtime.
//
// The multi-channel method is Viktor Chlumsky's ("Shape Decomposition for
// Multi-channel Distance Fields", 2015; msdfgen): colour the edges so the
// two edges meeting at a corner share exactly one channel, give each channel
// the signed pseudo-distance (distance to the edge extended along its end
// tangents) of the nearest edge of its colour, and the median of the three
// reconstructs sharp corners that a single channel rounds off. Then texels
// whose neighbours would interpolate into a false edge ("clashes") fall
// back to the median.
//
// Inside and outside come from the exact rasterizer (nonzero winding: fonts
// built of overlapping contours are fine), not from contour orientation
// alone: wherever the channels' median disagrees with it, the texel takes
// the true distance in every channel.
//
// Values: 0.5 on the outline, 1/range per pixel of distance (positive
// inside), clamped to [0, 1]; range is the field's span in field pixels.

typedef struct {
  ek_vec2_t p0, p1, p2; // field pixels, y down
  bool line;
  u32 color;            // channels: 1 red, 2 green, 4 blue
} ek_field_edge_t;

enum { EK_FIELD_RED = 1u, EK_FIELD_GREEN = 2u, EK_FIELD_BLUE = 4u, EK_FIELD_WHITE = 7u };

static ek_vec2_t ek_v2(f32 x, f32 y) { return (ek_vec2_t){ x, y }; }
static ek_vec2_t ek_v2_sub(ek_vec2_t a, ek_vec2_t b) { return ek_v2(a.x - b.x, a.y - b.y); }
static f32 ek_v2_dot(ek_vec2_t a, ek_vec2_t b) { return a.x * b.x + a.y * b.y; }
static f32 ek_v2_cross(ek_vec2_t a, ek_vec2_t b) { return a.x * b.y - a.y * b.x; }
static f32 ek_v2_len(ek_vec2_t a) { return ek_sqrtf(a.x * a.x + a.y * a.y); }
static ek_vec2_t ek_v2_norm(ek_vec2_t a) {
  f32 l = ek_v2_len(a);
  return l > 0.0f ? ek_v2(a.x / l, a.y / l) : ek_v2(0.0f, 0.0f);
}

static ek_vec2_t ek_field_point(const ek_field_edge_t *e, f32 t) {
  f32 u = 1.0f - t;
  return ek_v2(u * u * e->p0.x + 2.0f * u * t * e->p1.x + t * t * e->p2.x,
               u * u * e->p0.y + 2.0f * u * t * e->p1.y + t * t * e->p2.y);
}

// The direction at t (never zero: a degenerate end falls back to the chord).
static ek_vec2_t ek_field_dir(const ek_field_edge_t *e, f32 t) {
  ek_vec2_t d = ek_v2(2.0f * ((1.0f - t) * (e->p1.x - e->p0.x) + t * (e->p2.x - e->p1.x)),
                      2.0f * ((1.0f - t) * (e->p1.y - e->p0.y) + t * (e->p2.y - e->p1.y)));
  if (d.x == 0.0f && d.y == 0.0f) d = ek_v2_sub(e->p2, e->p0);
  return d;
}

typedef struct {
  f32 dist;  // signed by the edge's side (orientation), true distance
  f32 ortho; // |cos| between the direction and the offset: ties go to the more orthogonal
  f32 t;
} ek_field_hit_t;

// Nearest point on the edge: a line in closed form; a quadratic from the best
// of nine samples, polished by Newton's method on (B - p) . B' = 0.
static ek_field_hit_t ek_field_nearest(const ek_field_edge_t *e, ek_vec2_t p) {
  f32 t;
  if (e->line) {
    ek_vec2_t d = ek_v2_sub(e->p2, e->p0);
    f32 dd = ek_v2_dot(d, d);
    t = dd > 0.0f ? EK_CLAMP(ek_v2_dot(ek_v2_sub(p, e->p0), d) / dd, 0.0f, 1.0f) : 0.0f;
  } else {
    t = 0.0f;
    f32 best = 1e30f;
    for (u32 i = 0; i <= 8u; i++) {
      f32 s = (f32)i / 8.0f;
      ek_vec2_t q = ek_v2_sub(ek_field_point(e, s), p);
      f32 d2 = ek_v2_dot(q, q);
      if (d2 < best) {
        best = d2;
        t = s;
      }
    }
    ek_vec2_t dd = ek_v2(2.0f * (e->p0.x - 2.0f * e->p1.x + e->p2.x), 2.0f * (e->p0.y - 2.0f * e->p1.y + e->p2.y));
    for (u32 i = 0; i < 4u; i++) {
      ek_vec2_t q = ek_v2_sub(ek_field_point(e, t), p);
      ek_vec2_t d = ek_field_dir(e, t);
      f32 f = ek_v2_dot(q, d), df = ek_v2_dot(d, d) + ek_v2_dot(q, dd);
      if (df == 0.0f) break;
      t = EK_CLAMP(t - f / df, 0.0f, 1.0f);
    }
  }
  ek_vec2_t b = ek_field_point(e, t);
  ek_vec2_t v = ek_v2_sub(p, b);
  ek_vec2_t dir = ek_field_dir(e, t);
  f32 len = ek_v2_len(v);
  f32 side = ek_v2_cross(dir, v) >= 0.0f ? 1.0f : -1.0f;
  f32 ortho = 0.0f;
  if ((t == 0.0f || t == 1.0f) && len > 0.0f) ortho = ek_absf(ek_v2_dot(ek_v2_norm(dir), ek_v2(v.x / len, v.y / len)));
  return (ek_field_hit_t){ side * len, ortho, t };
}

// Past an end, along its tangent: the distance to the tangent line instead,
// when it is nearer (that is what keeps a channel's corner sharp).
static f32 ek_field_pseudo(const ek_field_edge_t *e, ek_vec2_t p, ek_field_hit_t h) {
  f32 d = h.dist;
  if (h.t == 0.0f || h.t == 1.0f) {
    ek_vec2_t end = h.t == 0.0f ? e->p0 : e->p2;
    ek_vec2_t dir = ek_v2_norm(ek_field_dir(e, h.t));
    ek_vec2_t q = ek_v2_sub(p, end);
    f32 along = ek_v2_dot(q, dir);
    if ((h.t == 0.0f && along < 0.0f) || (h.t == 1.0f && along > 0.0f)) {
      f32 pseudo = ek_v2_cross(dir, q);
      if (ek_absf(pseudo) <= ek_absf(d)) d = pseudo;
    }
  }
  return d;
}

// The box an edge stays in (its points' hull's), and how far p is from it: no
// farther than the edge is.
typedef struct { f32 x0, y0, x1, y1; } ek_field_box_t;

static f32 ek_field_box_dist2(const ek_field_box_t *b, ek_vec2_t p) {
  f32 dx = EK_MAX(EK_MAX(b->x0 - p.x, p.x - b->x1), 0.0f), dy = EK_MAX(EK_MAX(b->y0 - p.y, p.y - b->y1), 0.0f);
  return dx * dx + dy * dy;
}

static bool ek_field_closer(ek_field_hit_t a, ek_field_hit_t b) {
  f32 da = ek_absf(a.dist), db = ek_absf(b.dist);
  return da < db || (da == db && a.ortho < b.ortho);
}

// msdfgen's colour switch: the next two-channel colour (or the one that
// shares a channel with banned, when given).
static u32 ek_field_switch(u32 color, u32 *seed, u32 banned) {
  u32 combined = color & banned;
  if (combined == EK_FIELD_RED || combined == EK_FIELD_GREEN || combined == EK_FIELD_BLUE) return combined ^ EK_FIELD_WHITE;
  if (color == 0u || color == EK_FIELD_WHITE) {
    const u32 start[3] = { 6u, 5u, 3u }; // cyan, magenta, yellow
    u32 c = start[*seed % 3u];
    *seed /= 3u;
    return c;
  }
  u32 shifted = color << (1u + (*seed & 1u));
  *seed >>= 1;
  return (shifted | shifted >> 3) & EK_FIELD_WHITE;
}

// Colours one contour's edges [first, first + n): corners are where the
// direction turns by more than ~3 radians' worth (msdfgen's default).
static void ek_field_color_contour(ek_field_edge_t *edges, u32 n, u32 *seed) {
  if (!n) return;
  const f32 cross_threshold = 0.14112000806f; // sin(3)
  u32 corners[256];
  u32 corner_count = 0;
  for (u32 i = 0; i < n; i++) {
    ek_vec2_t a = ek_v2_norm(ek_field_dir(&edges[(i + n - 1u) % n], 1.0f));
    ek_vec2_t b = ek_v2_norm(ek_field_dir(&edges[i], 0.0f));
    if ((ek_v2_dot(a, b) <= 0.0f || ek_absf(ek_v2_cross(a, b)) > cross_threshold) && corner_count < 256u) {
      corners[corner_count++] = i;
    }
  }
  if (corner_count == 0) {
    for (u32 i = 0; i < n; i++) edges[i].color = EK_FIELD_WHITE;
  } else if (corner_count == 1) {
    // A teardrop: three colours around the contour, symmetric about the corner.
    u32 c0 = ek_field_switch(EK_FIELD_WHITE, seed, 0), c2 = ek_field_switch(c0, seed, 0);
    u32 colors[3] = { c0, EK_FIELD_WHITE, c2 };
    for (u32 i = 0; i < n; i++) {
      s32 third = n > 1u ? (s32)(3.0f + 2.875f * (f32)i / (f32)(n - 1u) - 1.4375f + 0.5f) - 3 : 0;
      edges[(corners[0] + i) % n].color = colors[1 + third];
    }
  } else {
    u32 spline = 0, start = corners[0];
    u32 color = ek_field_switch(EK_FIELD_WHITE, seed, 0), initial = color;
    for (u32 i = 0; i < n; i++) {
      u32 index = (start + i) % n;
      if (spline + 1u < corner_count && corners[spline + 1u] == index) {
        spline++;
        color = ek_field_switch(color, seed, spline == corner_count - 1u ? initial : 0u);
      }
      edges[index].color = color;
    }
  }
}

static f32 ek_field_median(f32 a, f32 b, f32 c) {
  return EK_MAX(EK_MIN(a, b), EK_MIN(EK_MAX(a, b), c));
}

// msdfgen's clash test between neighbouring texels a and b (channels in
// [0, 1]): true when a would interpolate into a false edge.
static bool ek_field_clash(const f32 *a, const f32 *b, f32 threshold) {
  f32 a0 = a[0], a1 = a[1], a2 = a[2], b0 = b[0], b1 = b[1], b2 = b[2], t;
  if (ek_absf(b0 - a0) < ek_absf(b1 - a1)) { t = a0; a0 = a1; a1 = t; t = b0; b0 = b1; b1 = t; }
  if (ek_absf(b1 - a1) < ek_absf(b2 - a2)) {
    t = a1; a1 = a2; a2 = t; t = b1; b1 = b2; b2 = t;
    if (ek_absf(b0 - a0) < ek_absf(b1 - a1)) { t = a0; a0 = a1; a1 = t; t = b0; b0 = b1; b1 = t; }
  }
  return ek_absf(b1 - a1) >= threshold && !(b0 == b1 && b0 == b2) && ek_absf(a2 - 0.5f) >= ek_absf(b2 - 0.5f);
}

bool ek_text_field(const ek_glyph_outline_t *o, f32 size, f32 range, bool multi, ek_arena_t *arena,
                   ek_glyph_bitmap_t *out) {
  *out = (ek_glyph_bitmap_t){0};
  if (!o->curve_count) return true;
  f32 pad = ek_ceilf(range * 0.5f);
  f32 left = o->bounds.x * size - pad, right = (o->bounds.x + o->bounds.width) * size + pad;
  f32 top = -(o->bounds.y + o->bounds.height) * size - pad, bottom = -o->bounds.y * size + pad;
  s32 x0 = (s32)ek_floorf(left), y0 = (s32)ek_floorf(top);
  s32 w = (s32)ek_ceilf(right) - x0, h = (s32)ek_ceilf(bottom) - y0;
  if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return false;
  ek_temp_t temp = ek_scratch_begin(arena);
  // Inside or out, per texel centre: the exact coverage at the same grid.
  ek_glyph_bitmap_t cov;
  ek_text_raster(o, size, -(f32)x0, -(f32)y0, temp.arena, &cov);
  // Edges in field pixels, coloured per contour.
  u32 n = o->curve_count;
  ek_field_edge_t *edges = EK_PUSH_ARRAY(temp.arena, ek_field_edge_t, n);
  for (u32 i = 0; i < n; i++) {
    const ek_curve_t *c = &o->curves[i];
    edges[i] = (ek_field_edge_t){
      .p0 = ek_v2(c->p0.x * size - (f32)x0, -c->p0.y * size - (f32)y0),
      .p1 = ek_v2(c->p1.x * size - (f32)x0, -c->p1.y * size - (f32)y0),
      .p2 = ek_v2(c->p2.x * size - (f32)x0, -c->p2.y * size - (f32)y0),
      .line = c->line,
      .color = EK_FIELD_WHITE,
    };
  }
  if (multi) {
    u32 seed = 0;
    for (u32 c = 0, begin = 0; c < o->contour_count; begin = o->contour_ends[c++]) {
      ek_field_color_contour(edges + begin, o->contour_ends[c] - begin, &seed);
    }
  }
  // Which side the edges' orientation calls inside: the glyph's winding
  // (y down here). Most texels agree with coverage either way round; count.
  u32 channels = multi ? 4u : 1u;
  f32 *field = EK_PUSH_ARRAY(temp.arena, f32, (u64)w * (u64)h * 4u);
  s64 agree = 0;
  ek_field_box_t *boxes = EK_PUSH_ARRAY(temp.arena, ek_field_box_t, n);
  for (u32 i = 0; i < n; i++) {
    const ek_field_edge_t *e = &edges[i];
    boxes[i] = (ek_field_box_t){ EK_MIN(e->p0.x, EK_MIN(e->p1.x, e->p2.x)), EK_MIN(e->p0.y, EK_MIN(e->p1.y, e->p2.y)),
                                 EK_MAX(e->p0.x, EK_MAX(e->p1.x, e->p2.x)), EK_MAX(e->p0.y, EK_MAX(e->p1.y, e->p2.y)) };
  }
  // How far a channel's nearest edge (3: any edge) is expected to be from this
  // texel at most: a step of one pixel changes it by one. Edges in boxes
  // farther than that, or than what was found, are skipped, which is nearly
  // all of them; the rest keep their order, so ties go as if none were. The
  // nearest point on a curve is approximate and may jump: a texel whose
  // nearest turns out beyond the expected is done again with every edge.
  f32 reach[4], row_reach[4] = { 1e15f, 1e15f, 1e15f, 1e15f };
  const f32 slack = 1.01f;
  for (s32 y = 0; y < h; y++) {
    EK_MEM_COPY(reach, row_reach, sizeof(reach));
    for (s32 x = 0; x < w; x++) {
      ek_vec2_t p = ek_v2((f32)x + 0.5f, (f32)y + 0.5f);
      const ek_field_hit_t none = { 1e30f, 1.0f, 0.0f };
      ek_field_hit_t best_all = none, best[3] = { none, none, none };
      u32 best_edge[3] = { 0, 0, 0 };
      f32 expected[4];
      EK_MEM_COPY(expected, reach, sizeof(reach));
      for (u32 pass = 0; pass < 2u; pass++) {
        for (u32 i = 0; i < n; i++) {
          f32 limit = reach[3];
          for (u32 ch = 0; ch < 3u && multi; ch++) {
            if (edges[i].color & (1u << ch)) limit = EK_MAX(limit, reach[ch]);
          }
          if (ek_field_box_dist2(&boxes[i], p) > limit * limit) continue;
          ek_field_hit_t hit = ek_field_nearest(&edges[i], p);
          f32 found = ek_absf(hit.dist) + 0.01f;
          reach[3] = EK_MIN(reach[3], found);
          if (ek_field_closer(hit, best_all)) best_all = hit;
          for (u32 ch = 0; ch < 3u && multi; ch++) {
            if (!(edges[i].color & (1u << ch))) continue;
            reach[ch] = EK_MIN(reach[ch], found);
            if (ek_field_closer(hit, best[ch])) {
              best[ch] = hit;
              best_edge[ch] = i;
            }
          }
        }
        bool surprised = ek_absf(best_all.dist) > expected[3];
        for (u32 ch = 0; ch < 3u && multi; ch++) surprised = surprised || ek_absf(best[ch].dist) > expected[ch];
        if (!surprised) break;
        best_all = best[0] = best[1] = best[2] = none;
        for (u32 k = 0; k < 4u; k++) reach[k] = expected[k] = 1e15f; // every edge
      }
      for (u32 k = 0; k < 4u; k++) {
        if (x == 0) row_reach[k] = reach[k] + slack;
        reach[k] += slack;
      }
      // The raster's box is its own: field texel (x, y) is its (x - cov.x, y - cov.y).
      s32 cx = x - cov.x, cy = y - cov.y;
      bool inside = cov.pixels && cx >= 0 && cy >= 0 && cx < cov.width && cy < cov.height &&
                    cov.pixels[(u64)cy * (u64)cov.width + (u64)cx] >= 128u;
      f32 true_dist = inside ? ek_absf(best_all.dist) : -ek_absf(best_all.dist);
      f32 *texel = field + ((u64)y * (u64)w + (u64)x) * 4u;
      texel[3] = true_dist;
      if (multi) {
        for (u32 ch = 0; ch < 3u; ch++) texel[ch] = ek_field_pseudo(&edges[best_edge[ch]], p, best[ch]);
        // Orientation votes: do the edges' signs match inside/outside here?
        if (ek_absf(best_all.dist) > 1.0f) agree += (best_all.dist > 0.0f) == inside ? 1 : -1;
      }
    }
  }
  if (multi) {
    f32 flip = agree >= 0 ? 1.0f : -1.0f; // contours wound the other way round
    f32 threshold = 1.001f / range;
    u8 *clash = EK_PUSH_ARRAY(temp.arena, u8, (u64)w * (u64)h);
    for (u64 i = 0; i < (u64)w * (u64)h; i++) {
      f32 *t = field + i * 4u;
      for (u32 ch = 0; ch < 3u; ch++) t[ch] = EK_CLAMP(0.5f + flip * t[ch] / range, 0.0f, 1.0f);
      t[3] = EK_CLAMP(0.5f + t[3] / range, 0.0f, 1.0f);
      // The median must agree with coverage; where it doesn't, take the true distance.
      f32 med = ek_field_median(t[0], t[1], t[2]);
      if ((med >= 0.5f) != (t[3] >= 0.5f)) t[0] = t[1] = t[2] = t[3];
    }
    for (s32 y = 0; y < h; y++) {
      for (s32 x = 0; x < w; x++) {
        const f32 *a = field + ((u64)y * (u64)w + (u64)x) * 4u;
        bool c = (x > 0 && ek_field_clash(a, a - 4, threshold)) || (x < w - 1 && ek_field_clash(a, a + 4, threshold)) ||
                 (y > 0 && ek_field_clash(a, a - (u64)w * 4u, threshold)) ||
                 (y < h - 1 && ek_field_clash(a, a + (u64)w * 4u, threshold));
        clash[(u64)y * (u64)w + (u64)x] = c;
      }
    }
    for (u64 i = 0; i < (u64)w * (u64)h; i++) {
      if (!clash[i]) continue;
      f32 *t = field + i * 4u;
      t[0] = t[1] = t[2] = ek_field_median(t[0], t[1], t[2]);
    }
  } else {
    for (u64 i = 0; i < (u64)w * (u64)h; i++) field[i * 4u + 3u] = EK_CLAMP(0.5f + field[i * 4u + 3u] / range, 0.0f, 1.0f);
  }
  u8 *px = ek_arena_push(arena, (u64)w * (u64)h * channels, 16);
  for (u64 i = 0; i < (u64)w * (u64)h; i++) {
    const f32 *t = field + i * 4u;
    if (multi) {
      for (u32 ch = 0; ch < 4u; ch++) px[i * 4u + ch] = (u8)(t[ch] * 255.0f + 0.5f);
    } else {
      px[i] = (u8)(t[3] * 255.0f + 0.5f);
    }
  }
  ek_temp_end(temp);
  *out = (ek_glyph_bitmap_t){ .pixels = px, .width = w, .height = h, .x = x0, .y = y0, .channels = (u8)channels };
  return true;
}
