// Morphs between shapes and outlines that draw themselves in (ek_vector.h):
// manim's Transform and Write on ek_shape_t. Pure. Unity fragment after
// ek_shape.c.
//
// A morph pairs the contours of two shapes, nearest first (by centroid, then
// size). A contour left over pairs with a zero-area loop on the stretch of
// the other shape's nearest outline closest to it (forward along it and back,
// cut the same both ways so the halves cancel): it peels off that edge, or
// folds back into it, instead of growing from a point (manimgl's align_points). The second of a pair is turned to
// the first's winding and starts at its curve boundary nearest the first's
// start; then both are cut at both one's curve boundaries (by the share of
// their length: a third of the way along one is a third along the other), so
// they have the same pieces in the same places. The cuts are exact (de
// Casteljau): corners stay corners, and the ends are the shapes themselves.

#define EK_MORPH_MAX_CONTOURS 512u

typedef struct {
  ek_vec2_t centroid;
  f32 area;      // signed (shoelace on the flattened contour)
  ek_vec2_t lo, hi; // bounds
  bool closed;
} ek_morph_stat_t;

// Contour c of s, flattened (closed ones repeat their first point at the end).
static u32 ek_morph_polyline(const ek_shape_t *s, u32 c, f32 tol, ek_arena_t *arena, ek_vec2_t **out, bool *closed) {
  u32 first, count;
  ek_shape_contour(s, c, &first, &count, closed);
  u32 n = ek_shape_flatten(s, c, tol, NULL, 0);
  ek_vec2_t *p = EK_PUSH_ARRAY(arena, ek_vec2_t, n + 1u);
  n = ek_shape_flatten(s, c, tol, p, n);
  if (*closed && n) p[n++] = p[0];
  *out = p;
  return n;
}

static ek_morph_stat_t ek_morph_stats(const ek_vec2_t *p, u32 n, bool closed) {
  ek_morph_stat_t st = { .closed = closed };
  f32 a2 = 0.0f, cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
  for (u32 i = 0; i + 1u < n; i++) {
    f32 cr = p[i].x * p[i + 1u].y - p[i + 1u].x * p[i].y;
    a2 += cr;
    cx += (p[i].x + p[i + 1u].x) * cr;
    cy += (p[i].y + p[i + 1u].y) * cr;
  }
  st.lo = st.hi = n ? p[0] : (ek_vec2_t){0};
  for (u32 i = 0; i < n; i++) {
    sx += p[i].x, sy += p[i].y;
    st.lo.x = EK_MIN(st.lo.x, p[i].x), st.lo.y = EK_MIN(st.lo.y, p[i].y);
    st.hi.x = EK_MAX(st.hi.x, p[i].x), st.hi.y = EK_MAX(st.hi.y, p[i].y);
  }
  st.area = a2 * 0.5f;
  if (ek_absf(a2) > 1e-9f) st.centroid = (ek_vec2_t){ cx / (3.0f * a2), cy / (3.0f * a2) };
  else if (n) st.centroid = (ek_vec2_t){ sx / (f32)n, sy / (f32)n };
  return st;
}

static ek_vec2_t ek_curve_at(ek_curve_t c, f32 u) {
  if (c.line) return ek_lerp2(c.p0, c.p2, u);
  ek_vec2_t a = ek_lerp2(c.p0, c.p1, u), b = ek_lerp2(c.p1, c.p2, u);
  return ek_lerp2(a, b, u);
}

#define EK_CURVE_STEPS 16u

// A curve's length, and where along it (0..1) a share of that length is: a 16-step polyline.
static f32 ek_curve_steps(ek_curve_t c, f32 lens[EK_CURVE_STEPS]) {
  f32 total = 0.0f;
  ek_vec2_t prev = c.p0;
  for (u32 i = 1; i <= EK_CURVE_STEPS; i++) {
    ek_vec2_t q = ek_curve_at(c, (f32)i / (f32)EK_CURVE_STEPS);
    total += ek_vec2_length((ek_vec2_t){ q.x - prev.x, q.y - prev.y });
    lens[i - 1u] = total;
    prev = q;
  }
  return total;
}

// A contour as a path: its curves, with a closing line when it is closed and
// open at the end, each curve's length and the running total.
typedef struct {
  ek_curve_t *c;
  f32 *at;   // the share of the length where curve i starts; at[n] = 1
  u32 n;
  bool closed;
} ek_morph_path_t;

static void ek_morph_path_measure(ek_morph_path_t *p) {
  f32 lens[EK_CURVE_STEPS], total = 0.0f;
  for (u32 i = 0; i < p->n; i++) {
    p->at[i] = total;
    total += ek_curve_steps(p->c[i], lens);
  }
  for (u32 i = 0; i < p->n; i++) p->at[i] = total > 0.0f ? p->at[i] / total : (f32)i / (f32)p->n;
  p->at[p->n] = 1.0f;
}

static ek_morph_path_t ek_morph_path(const ek_shape_t *s, u32 c, ek_arena_t *arena) {
  u32 first, count;
  bool closed;
  ek_shape_contour(s, c, &first, &count, &closed);
  ek_morph_path_t p = { .closed = closed };
  p.c = EK_PUSH_ARRAY(arena, ek_curve_t, count + 2u);
  p.at = EK_PUSH_ARRAY(arena, f32, count + 3u);
  for (u32 k = 0; k < count; k++) p.c[p.n++] = s->curves[first + k];
  if (closed && p.n && (p.c[p.n - 1u].p2.x != p.c[0].p0.x || p.c[p.n - 1u].p2.y != p.c[0].p0.y)) {
    p.c[p.n] = (ek_curve_t){ p.c[p.n - 1u].p2, ek_lerp2(p.c[p.n - 1u].p2, p.c[0].p0, 0.5f), p.c[0].p0, true };
    p.n++;
  }
  ek_morph_path_measure(&p);
  return p;
}

// The other way round: curves in reverse order, each from its end.
static void ek_morph_path_reverse(ek_morph_path_t *p) {
  for (u32 i = 0, j = p->n ? p->n - 1u : 0u; i < j; i++, j--) {
    ek_curve_t t = p->c[i];
    p->c[i] = p->c[j];
    p->c[j] = t;
  }
  for (u32 i = 0; i < p->n; i++) {
    ek_vec2_t t = p->c[i].p0;
    p->c[i].p0 = p->c[i].p2;
    p->c[i].p2 = t;
  }
  ek_morph_path_measure(p);
}

// Where along the path the share f is (f in 0..1).
static ek_vec2_t ek_morph_path_point(const ek_morph_path_t *p, f32 f) {
  if (!p->n) return (ek_vec2_t){0};
  u32 i = 0;
  while (i + 1u < p->n && p->at[i + 1u] <= f) i++;
  f32 span = p->at[i + 1u] - p->at[i];
  return ek_curve_at(p->c[i], span > 0.0f ? ek_clampf((f - p->at[i]) / span, 0.0f, 1.0f) : 0.0f);
}

// A closed path started at its curve boundary that best matches the other's
// start: least squares over 16 shares of the length.
static void ek_morph_path_align(const ek_morph_path_t *a, ek_morph_path_t *b, ek_arena_t *arena) {
  if (b->n < 2) return;
  ek_vec2_t pa[16];
  for (u32 k = 0; k < 16; k++) pa[k] = ek_morph_path_point(a, (f32)k / 16.0f);
  u32 best = 0;
  f32 best_cost = 3.4e38f;
  for (u32 j = 0; j < b->n; j++) {
    f32 cost = 0.0f;
    for (u32 k = 0; k < 16 && cost < best_cost; k++) {
      f32 f = (f32)k / 16.0f + b->at[j];
      ek_vec2_t q = ek_morph_path_point(b, f >= 1.0f ? f - 1.0f : f);
      cost += (q.x - pa[k].x) * (q.x - pa[k].x) + (q.y - pa[k].y) * (q.y - pa[k].y);
    }
    if (cost < best_cost) best_cost = cost, best = j;
  }
  if (!best) return;
  ek_curve_t *c = EK_PUSH_ARRAY_NO_ZERO(arena, ek_curve_t, b->n);
  for (u32 k = 0; k < b->n; k++) c[k] = b->c[(k + best) % b->n];
  EK_MEM_COPY(b->c, c, sizeof(ek_curve_t) * b->n);
  ek_morph_path_measure(b);
}

// The local parameter where curve c reaches the share u of its length.
static f32 ek_morph_local(ek_curve_t c, f32 share) {
  f32 lens[EK_CURVE_STEPS];
  f32 total = ek_curve_steps(c, lens), want = share * total;
  for (u32 i = 0; i < EK_CURVE_STEPS; i++) {
    if (lens[i] >= want) {
      f32 before = i ? lens[i - 1u] : 0.0f;
      f32 f = lens[i] > before ? (want - before) / (lens[i] - before) : 0.0f;
      return ((f32)i + f) / (f32)EK_CURVE_STEPS;
    }
  }
  return 1.0f;
}

#define EK_MORPH_EPS 1e-5f // shares this close are one cut (a boundary of both paths)

// The path cut at every share in cuts (sorted, deduplicated): its pieces as
// on-curve, control, on-curve... (2 * pieces + 1 points). A cut at one of the
// path's own curve boundaries cuts nothing, so two paths cut at the union of
// their boundaries come out with the same number of pieces.
static u32 ek_morph_path_cut(const ek_morph_path_t *p, const f32 *cuts, u32 count, ek_vec2_t *out) {
  if (!p->n) return 0;
  u32 o = 0, k = 0;
  out[o++] = p->c[0].p0;
  for (u32 i = 0; i < p->n; i++) {
    ek_curve_t c = p->c[i];
    f32 lo = p->at[i], hi = p->at[i + 1u], done = 0.0f; // done: the share of c already written
    while (k < count && cuts[k] < hi - EK_MORPH_EPS) {
      if (cuts[k] <= lo + EK_MORPH_EPS) {
        k++;
        continue;
      }
      f32 share = (cuts[k] - lo) / (hi - lo);
      f32 u = ek_morph_local(c, (share - done) / (1.0f - done)); // what's left of c is the last piece
      ek_vec2_t mid = ek_curve_at(c, u);
      out[o++] = c.line ? ek_lerp2(c.p0, mid, 0.5f) : ek_lerp2(c.p0, c.p1, u);
      out[o++] = mid;
      c = (ek_curve_t){ mid, c.line ? ek_lerp2(mid, c.p2, 0.5f) : ek_lerp2(c.p1, c.p2, u), c.p2, c.line };
      done = share;
      k++;
    }
    while (k < count && cuts[k] < hi + EK_MORPH_EPS) k++; // the boundary itself
    out[o++] = c.line ? ek_lerp2(c.p0, c.p2, 0.5f) : c.p1;
    out[o++] = c.p2;
  }
  return o / 2u;
}

// Both paths' interior curve boundaries, and samples even shares: sorted, close ones merged.
static u32 ek_morph_cuts(const ek_morph_path_t *a, const ek_morph_path_t *b, u32 samples, f32 *out) {
  u32 n = 0;
  for (u32 i = 1; a && i < a->n; i++) out[n++] = a->at[i];
  for (u32 i = 1; b && i < b->n; i++) out[n++] = b->at[i];
  for (u32 i = 1; i < samples; i++) out[n++] = (f32)i / (f32)samples;
  for (u32 i = 1; i < n; i++) { // insertion sort: a few dozen values
    f32 v = out[i];
    u32 j = i;
    while (j > 0 && out[j - 1u] > v) out[j] = out[j - 1u], j--;
    out[j] = v;
  }
  u32 m = 0;
  for (u32 i = 0; i < n; i++) {
    if (out[i] <= EK_MORPH_EPS || out[i] >= 1.0f - EK_MORPH_EPS) continue;
    if (m && out[i] - out[m - 1u] < EK_MORPH_EPS) continue;
    out[m++] = out[i];
  }
  return m;
}

static f32 ek_morph_path_length(const ek_morph_path_t *p) {
  f32 lens[EK_CURVE_STEPS], total = 0.0f;
  for (u32 i = 0; i < p->n; i++) total += ek_curve_steps(p->c[i], lens);
  return total;
}

// A share of a closed path wrapped into 0..1, of an open one clamped.
static f32 ek_morph_wrap(const ek_morph_path_t *p, f32 f) {
  if (!p->closed) return ek_clampf(f, 0.0f, 1.0f);
  f -= ek_floorf(f);
  return f >= 1.0f ? 0.0f : f;
}

// The host stretch a leftover contour peels from: shares fc - h .. fc + h of
// host, walked in direction dir (+1 or -1); g in 0..1 along it.
typedef struct {
  const ek_morph_path_t *host;
  f32 fc, h, dir;
} ek_morph_window_t;

static ek_vec2_t ek_morph_window_at(ek_morph_window_t w, f32 g) {
  return ek_morph_path_point(w.host, ek_morph_wrap(w.host, w.fc + w.dir * (2.0f * g - 1.0f) * w.h));
}

// There and back: share s of the leftover maps to g = 2s, then back down.
static f32 ek_morph_fold(f32 s) { return s <= 0.5f ? 2.0f * s : 2.0f * (1.0f - s); }

// A leftover contour c (its path, rotated to start where it best meets the
// window) and its partner, the zero-area loop on the host: written at out
// (c's side) and fold (the other). Returns the pieces, 0 if it can't.
static u32 ek_morph_leftover(ek_morph_path_t *c, ek_vec2_t centroid, const ek_morph_path_t *hosts,
                             const ek_morph_stat_t *host_st, f32 host_sign, u32 host_count, u32 samples, f32 *cuts,
                             ek_vec2_t *out, ek_vec2_t *fold, ek_arena_t *arena) {
  if (!host_count || !c->n) return 0;
  // The host: the outline that comes closest to the leftover's centroid, and where.
  f32 best = 3.4e38f, fc = 0.0f;
  u32 hi = 0;
  for (u32 j = 0; j < host_count; j++) {
    if (!hosts[j].n || host_st[j].area * host_sign < 0.0f) continue; // outers peel off outers
    for (u32 k = 0; k < 64u; k++) {
      f32 f = (f32)k / 64.0f;
      ek_vec2_t q = ek_morph_path_point(&hosts[j], f);
      f32 d = (q.x - centroid.x) * (q.x - centroid.x) + (q.y - centroid.y) * (q.y - centroid.y);
      if (d < best) best = d, hi = j, fc = f;
    }
  }
  if (best >= 3.4e38f) return 0;
  const ek_morph_path_t *host = &hosts[hi];
  f32 lc = ek_morph_path_length(c), lh = EK_MAX(ek_morph_path_length(host), 1e-6f);
  // The stretch is as long as half the leftover's outline (its two halves lie along it), at most the host's.
  f32 h = EK_MIN(0.5f * lc / lh, 1.0f) * 0.5f;
  if (!host->closed) fc = ek_clampf(fc, h, 1.0f - h);
  // The way along the host and the start on the leftover that keep the two closest.
  ek_morph_window_t win = { host, fc, h, 1.0f };
  f32 best_cost = 3.4e38f, best_dir = 1.0f;
  u32 best_j = 0, starts = c->closed ? c->n : 1u;
  for (u32 d = 0; d < 2; d++) {
    win.dir = d ? -1.0f : 1.0f;
    for (u32 j = 0; j < starts; j++) {
      f32 cost = 0.0f;
      for (u32 k = 0; k < 8u && cost < best_cost; k++) {
        f32 sk = (f32)k / 8.0f;
        ek_vec2_t a = ek_morph_path_point(c, ek_morph_wrap(c, sk + c->at[j]));
        ek_vec2_t b = ek_morph_window_at(win, ek_morph_fold(sk));
        cost += (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y);
      }
      if (cost < best_cost) best_cost = cost, best_dir = win.dir, best_j = j;
    }
  }
  win.dir = best_dir;
  if (best_j) {
    ek_curve_t *rot = EK_PUSH_ARRAY_NO_ZERO(arena, ek_curve_t, c->n);
    for (u32 k = 0; k < c->n; k++) rot[k] = c->c[(k + best_j) % c->n];
    EK_MEM_COPY(c->c, rot, sizeof(ek_curve_t) * c->n);
    ek_morph_path_measure(c);
  }
  // Cuts mirrored about 1/2 (and 1/2 itself): the way out and the way back are the same pieces, so they cancel.
  u32 nk = ek_morph_cuts(c, NULL, samples, cuts);
  for (u32 k = 0, n0 = nk; k < n0; k++) cuts[nk++] = 1.0f - cuts[k];
  cuts[nk++] = 0.5f;
  for (u32 i = 1; i < nk; i++) {
    f32 v = cuts[i];
    u32 j = i;
    while (j > 0 && cuts[j - 1u] > v) cuts[j] = cuts[j - 1u], j--;
    cuts[j] = v;
  }
  u32 m = 0;
  for (u32 i = 0; i < nk; i++) {
    if (cuts[i] <= EK_MORPH_EPS || cuts[i] >= 1.0f - EK_MORPH_EPS) continue;
    if (m && cuts[i] - cuts[m - 1u] < EK_MORPH_EPS) continue;
    cuts[m++] = cuts[i];
  }
  u32 n = ek_morph_path_cut(c, cuts, m, out);
  if (n != m + 1u) return 0; // every cut is a piece boundary, so this doesn't happen
  for (u32 k = 0; k <= n; k++) {
    f32 sa = k == 0 ? 0.0f : (k <= m ? cuts[k - 1u] : 1.0f);
    fold[2u * k] = ek_morph_window_at(win, ek_morph_fold(sa));
    if (k < n) {
      f32 sb = k < m ? cuts[k] : 1.0f;
      fold[2u * k + 1u] = ek_morph_window_at(win, ek_morph_fold(0.5f * (sa + sb)));
    }
  }
  return n;
}

static ek_shape_t ek_morph_copy(ek_arena_t *arena, const ek_shape_t *s) {
  ek_shape_t c = *s;
  c.capacity = s->curve_count;
  c.curves = EK_PUSH_ARRAY(arena, ek_curve_t, s->curve_count + 1u);
  c.ends = EK_PUSH_ARRAY(arena, u32, s->contour_count + 1u);
  if (s->curve_count) EK_MEM_COPY(c.curves, s->curves, sizeof(ek_curve_t) * s->curve_count);
  if (s->contour_count) EK_MEM_COPY(c.ends, s->ends, sizeof(u32) * s->contour_count);
  return c;
}

ek_morph_t ek_morph_make(ek_arena_t *arena, const ek_shape_t *from, const ek_shape_t *to, u32 samples) {
  ek_morph_t m = { .samples = samples ? samples : EK_MORPH_SAMPLES };
  m.ends[0] = ek_morph_copy(arena, from);
  m.ends[1] = ek_morph_copy(arena, to);
  const ek_shape_t *sh[2] = { from, to };
  u32 nc[2] = { EK_MIN(ek_shape_contours(from), EK_MORPH_MAX_CONTOURS), EK_MIN(ek_shape_contours(to), EK_MORPH_MAX_CONTOURS) };
  ek_rect_t ba = from->bounds, bb = to->bounds;
  f32 diag = ek_sqrtf(EK_MAX(ba.width * ba.width + ba.height * ba.height, bb.width * bb.width + bb.height * bb.height));
  f32 tol = EK_MAX(diag, 1e-3f) / 2000.0f;
  ek_temp_t scratch = ek_scratch_begin(arena);
  ek_morph_stat_t *st[2];
  ek_morph_path_t *path[2];
  u32 bound = 0; // the most pieces the pairs can have
  for (u32 w = 0; w < 2; w++) {
    st[w] = EK_PUSH_ARRAY(scratch.arena, ek_morph_stat_t, nc[w] + 1u);
    path[w] = EK_PUSH_ARRAY(scratch.arena, ek_morph_path_t, nc[w] + 1u);
    for (u32 c = 0; c < nc[w]; c++) {
      ek_vec2_t *poly;
      bool closed;
      u32 n = ek_morph_polyline(sh[w], c, tol, scratch.arena, &poly, &closed);
      st[w][c] = ek_morph_stats(poly, n, closed);
      path[w][c] = ek_morph_path(sh[w], c, scratch.arena);
      bound += path[w][c].n;
    }
  }
  u32 most = EK_MAX(nc[0], nc[1]) + EK_MIN(nc[0], nc[1]);
  bound = 2u * bound + most * (m.samples + 4u); // a leftover's cuts are mirrored: up to twice its pieces
  m.first = EK_PUSH_ARRAY(arena, u32, most + 1u);
  m.count = EK_PUSH_ARRAY(arena, u32, most + 1u);
  m.closed = EK_PUSH_ARRAY(arena, bool, most + 1u);
  m.points[0] = EK_PUSH_ARRAY(arena, ek_vec2_t, 2u * (u64)bound + most + 1u);
  m.points[1] = EK_PUSH_ARRAY(arena, ek_vec2_t, 2u * (u64)bound + most + 1u);
  bool *used[2] = { EK_PUSH_ARRAY(scratch.arena, bool, nc[0] + 1u), EK_PUSH_ARRAY(scratch.arena, bool, nc[1] + 1u) };
  u32 *pair_of[2] = { EK_PUSH_ARRAY(scratch.arena, u32, nc[0] + 1u), EK_PUSH_ARRAY(scratch.arena, u32, nc[1] + 1u) };
  f32 *cuts = EK_PUSH_ARRAY(scratch.arena, f32, bound + m.samples + 1u);
  u32 at = 0;
  // Pairs, cheapest first: centroid distance (over the bounds' diagonal) and size ratio.
  for (;;) {
    f32 best = 3.4e38f;
    u32 bi = 0, bj = 0;
    for (u32 i = 0; i < nc[0]; i++) {
      if (used[0][i]) continue;
      for (u32 j = 0; j < nc[1]; j++) {
        if (used[1][j]) continue;
        ek_vec2_t d = { st[0][i].centroid.x - st[1][j].centroid.x, st[0][i].centroid.y - st[1][j].centroid.y };
        f32 aa = ek_absf(st[0][i].area) + 1e-6f, ab = ek_absf(st[1][j].area) + 1e-6f;
        f32 ratio = aa > ab ? aa / ab : ab / aa;
        f32 cost = ek_vec2_length(d) / EK_MAX(diag, 1e-6f) + 0.25f * (ratio - 1.0f) / ratio;
        if (cost < best) best = cost, bi = i, bj = j;
      }
    }
    if (best >= 3.4e38f) break;
    used[0][bi] = used[1][bj] = true;
    pair_of[0][bi] = pair_of[1][bj] = m.pairs;
    ek_morph_path_t *pa = &path[0][bi], *pb = &path[1][bj];
    if ((st[0][bi].area < 0.0f) != (st[1][bj].area < 0.0f) && st[0][bi].area != 0.0f && st[1][bj].area != 0.0f) {
      ek_morph_path_reverse(pb); // the same winding: the fill doesn't turn inside out on the way
    }
    bool closed = st[0][bi].closed || st[1][bj].closed;
    if (st[0][bi].closed && st[1][bj].closed) ek_morph_path_align(pa, pb, scratch.arena);
    u32 nk = ek_morph_cuts(pa, pb, m.samples, cuts);
    u32 na = ek_morph_path_cut(pa, cuts, nk, m.points[0] + at), nb = ek_morph_path_cut(pb, cuts, nk, m.points[1] + at);
    u32 n = EK_MIN(na, nb); // equal by construction (cuts at a path's own boundaries cut nothing)
    m.first[m.pairs] = at;
    m.count[m.pairs] = n;
    m.closed[m.pairs++] = closed;
    at += 2u * n + 1u;
    m.total += n;
  }
  // The rest peel off (or fold into) the other shape's nearest outer outline.
  // Holes (wound against the side's biggest contour) open from (or close to)
  // their centroid, like a punch: folded onto an outline, half of one would
  // stick out of the shape as ink. So does anything with no outline to peel from.
  f32 sign[2] = { 0.0f, 0.0f };
  for (u32 w = 0; w < 2; w++) {
    f32 big = 0.0f;
    for (u32 c = 0; c < nc[w]; c++) {
      if (ek_absf(st[w][c].area) > big) big = ek_absf(st[w][c].area), sign[w] = st[w][c].area < 0.0f ? -1.0f : 1.0f;
    }
  }
  // Outers first, then holes: a hole goes with the contour around it (the
  // smallest of the side's outers whose bounds hold it), closing to (or
  // opening from) the centre of that one's partner, so a letter's counter
  // arrives with the letter rather than on its own.
  for (u32 pass = 0; pass < 2; pass++) {
    for (u32 w = 0; w < 2; w++) {
      for (u32 c = 0; c < nc[w]; c++) {
        if (used[w][c]) continue;
        bool hole = st[w][c].closed && st[w][c].area * sign[w] < 0.0f;
        if (hole != (pass == 1)) continue;
        // The other side's outers wind as sign[w ^ 1]; open contours (area ~0) peel off anything.
        u32 n = hole ? 0u : ek_morph_leftover(&path[w][c], st[w][c].centroid, path[w ^ 1u], st[w ^ 1u],
                                              st[w][c].closed ? sign[w ^ 1u] : 0.0f, nc[w ^ 1u], m.samples, cuts,
                                              m.points[w] + at, m.points[w ^ 1u] + at, scratch.arena);
        if (!n) {
          ek_vec2_t dest = st[w][c].centroid;
          if (hole) {
            ek_vec2_t q = st[w][c].centroid;
            f32 smallest = 3.4e38f;
            u32 around = UINT32_MAX;
            for (u32 o = 0; o < nc[w]; o++) {
              const ek_morph_stat_t *so = &st[w][o];
              if (so->area * sign[w] <= 0.0f || ek_absf(so->area) >= smallest) continue;
              if (q.x < so->lo.x || q.x > so->hi.x || q.y < so->lo.y || q.y > so->hi.y) continue;
              smallest = ek_absf(so->area), around = o;
            }
            if (around != UINT32_MAX && used[w][around]) { // its partner's on-curve points, averaged
              u32 pp = pair_of[w][around];
              const ek_vec2_t *pts = m.points[w ^ 1u] + m.first[pp];
              ek_vec2_t sum = {0};
              for (u32 k = 0; k <= m.count[pp]; k++) sum.x += pts[2u * k].x, sum.y += pts[2u * k].y;
              f32 inv = 1.0f / (f32)(m.count[pp] + 1u);
              dest = (ek_vec2_t){ sum.x * inv, sum.y * inv };
            }
          }
          u32 nk = ek_morph_cuts(&path[w][c], NULL, m.samples, cuts);
          n = ek_morph_path_cut(&path[w][c], cuts, nk, m.points[w] + at);
          for (u32 k = 0; k < 2u * n + 1u; k++) m.points[w ^ 1u][at + k] = dest;
        }
        used[w][c] = true;
        pair_of[w][c] = m.pairs;
        m.first[m.pairs] = at;
        m.count[m.pairs] = n;
        m.closed[m.pairs++] = st[w][c].closed;
        at += 2u * n + 1u;
        m.total += n;
      }
    }
  }
  ek_temp_end(scratch);
  return m;
}

u32 ek_morph_capacity(const ek_morph_t *m) {
  return EK_MAX(EK_MAX(m->total, m->ends[0].curve_count), m->ends[1].curve_count);
}

static void ek_morph_put(ek_shape_t *out, const ek_shape_t *s) {
  ek_shape_reset(out);
  u32 n = ek_shape_contours(s);
  for (u32 c = 0; c < n; c++) {
    u32 first, count;
    bool closed;
    ek_shape_contour(s, c, &first, &count, &closed);
    for (u32 k = 0; k < count; k++) {
      ek_curve_t cv = s->curves[first + k];
      if (k == 0) ek_shape_move(out, cv.p0);
      if (cv.line) ek_shape_line(out, cv.p2);
      else ek_shape_quad(out, cv.p1, cv.p2);
    }
    if (closed) ek_shape_close(out);
  }
}

void ek_morph_shape(const ek_morph_t *m, f32 t, ek_shape_t *out) {
  if (t <= 0.0f || t >= 1.0f) { // the ends themselves
    ek_morph_put(out, &m->ends[t >= 1.0f]);
    return;
  }
  ek_shape_reset(out);
  for (u32 p = 0; p < m->pairs; p++) {
    const ek_vec2_t *a = m->points[0] + m->first[p], *b = m->points[1] + m->first[p];
    if (!m->count[p]) continue;
    // A contour shrunk to under half a unit across (growing from or shrinking to a point) is left out:
    // drawn, it is a speck, and outlined, a dot.
    f32 x0 = 3.4e38f, y0 = 3.4e38f, x1 = -3.4e38f, y1 = -3.4e38f;
    for (u32 j = 0; j <= 2u * m->count[p]; j += 2u) {
      ek_vec2_t q = ek_lerp2(a[j], b[j], t);
      x0 = EK_MIN(x0, q.x), y0 = EK_MIN(y0, q.y), x1 = EK_MAX(x1, q.x), y1 = EK_MAX(y1, q.y);
    }
    if (x1 - x0 < 0.5f && y1 - y0 < 0.5f) continue;
    ek_shape_move(out, ek_lerp2(a[0], b[0], t));
    for (u32 j = 0; j < m->count[p]; j++) {
      ek_shape_quad(out, ek_lerp2(a[2u * j + 1u], b[2u * j + 1u], t), ek_lerp2(a[2u * j + 2u], b[2u * j + 2u], t));
    }
    if (m->closed[p]) ek_shape_close(out);
  }
}

// ---------------------------------------------------------------------------
// Partial outlines

void ek_shape_partial(const ek_shape_t *s, f32 t, f32 lag, ek_shape_t *out) {
  ek_shape_reset(out);
  u32 n = ek_shape_contours(s);
  lag = ek_clampf(lag, 0.0f, 1.0f);
  f32 span = 1.0f + lag * (f32)(n ? n - 1u : 0u);
  for (u32 c = 0; c < n; c++) {
    f32 tc = ek_clampf(t * span - (f32)c * lag, 0.0f, 1.0f); // this contour's share
    if (tc <= 0.0f) continue;
    u32 first, count;
    bool closed;
    ek_shape_contour(s, c, &first, &count, &closed);
    // Closed contours draw their closing line too.
    ek_curve_t closing = { 0 };
    bool add_close = closed && count && (s->curves[first + count - 1u].p2.x != s->curves[first].p0.x ||
                                         s->curves[first + count - 1u].p2.y != s->curves[first].p0.y);
    if (add_close) {
      closing = (ek_curve_t){ .p0 = s->curves[first + count - 1u].p2, .p2 = s->curves[first].p0, .line = true };
      closing.p1 = ek_lerp2(closing.p0, closing.p2, 0.5f);
    }
    u32 all = count + (add_close ? 1u : 0u);
    f32 total = 0.0f, lens[EK_CURVE_STEPS];
    for (u32 k = 0; k < all; k++) total += ek_curve_steps(k < count ? s->curves[first + k] : closing, lens);
    f32 want = total * tc, done = 0.0f;
    for (u32 k = 0; k < all; k++) {
      ek_curve_t cv = k < count ? s->curves[first + k] : closing;
      if (k == 0) ek_shape_move(out, cv.p0);
      f32 len = ek_curve_steps(cv, lens);
      if (done + len <= want || tc >= 1.0f) {
        if (k < count || !closed) {
          if (cv.line) ek_shape_line(out, cv.p2);
          else ek_shape_quad(out, cv.p1, cv.p2);
        }
        done += len;
        continue;
      }
      // The cut: the parameter where the curve's length reaches what's left.
      f32 left = want - done, u = 1.0f;
      for (u32 i = 0; i < EK_CURVE_STEPS; i++) {
        if (lens[i] >= left) {
          f32 before = i ? lens[i - 1u] : 0.0f;
          f32 f = lens[i] > before ? (left - before) / (lens[i] - before) : 0.0f;
          u = ((f32)i + f) / (f32)EK_CURVE_STEPS;
          break;
        }
      }
      if (cv.line) {
        ek_shape_line(out, ek_lerp2(cv.p0, cv.p2, u));
      } else { // de Casteljau: the first part of the quadratic
        ek_vec2_t c01 = ek_lerp2(cv.p0, cv.p1, u);
        ek_shape_quad(out, c01, ek_curve_at(cv, u));
      }
      break;
    }
    if (tc >= 1.0f && closed) ek_shape_close(out);
  }
}
