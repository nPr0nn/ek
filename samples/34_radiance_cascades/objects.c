// Sample 34's objects on the CPU (included by main.c): their signed distances (picking, as rc_shared.bento has
// them), where a ray crosses them (the photon tracer), and what the GPU reads.

static ek_vec2_t v2(f32 x, f32 y) { return (ek_vec2_t){ x, y }; }
static ek_vec2_t v2_add(ek_vec2_t a, ek_vec2_t b) { return v2(a.x + b.x, a.y + b.y); }
static ek_vec2_t v2_sub(ek_vec2_t a, ek_vec2_t b) { return v2(a.x - b.x, a.y - b.y); }
static ek_vec2_t v2_scale(ek_vec2_t a, f32 k) { return v2(a.x * k, a.y * k); }
static f32 v2_dot(ek_vec2_t a, ek_vec2_t b) { return a.x * b.x + a.y * b.y; }
static f32 v2_len(ek_vec2_t a) { return ek_sqrtf(a.x * a.x + a.y * a.y); }

// The object's frame: p relative to its centre, turned back by its angle.
static ek_vec2_t obj_to_local(const obj_t *o, ek_vec2_t p) {
  f32 c = o->cs, s = o->sn;
  f32 dx = p.x - o->x, dy = p.y - o->y;
  return v2(dx * c + dy * s, dy * c - dx * s);
}

static ek_vec2_t obj_dir_to_local(const obj_t *o, ek_vec2_t d) {
  f32 c = o->cs, s = o->sn;
  return v2(d.x * c + d.y * s, d.y * c - d.x * s);
}

static ek_vec2_t obj_dir_to_world(const obj_t *o, ek_vec2_t d) {
  f32 c = o->cs, s = o->sn;
  return v2(d.x * c - d.y * s, d.x * s + d.y * c);
}

static ek_vec2_t obj_to_world(const obj_t *o, ek_vec2_t q) {
  return v2_add(v2(o->x, o->y), obj_dir_to_world(o, q));
}

// A triangle's corners (one pointing up at angle 0), local.
static void obj_triangle(const obj_t *o, ek_vec2_t v[3]) {
  f32 r = o->size[0];
  v[0] = v2(0.0f, -r);
  v[1] = v2(0.866025404f * r, 0.5f * r);
  v[2] = v2(-0.866025404f * r, 0.5f * r);
}

// A lens's radius of curvature (both faces).
static f32 lens_radius(const obj_t *o) {
  f32 t = EK_MAX(o->size[0], 0.5f), a = o->size[1];
  return (t * t + a * a) / (2.0f * t);
}

static f32 sd_segment_sq(ek_vec2_t p, ek_vec2_t a, ek_vec2_t b) {
  ek_vec2_t pa = v2_sub(p, a), ba = v2_sub(b, a);
  f32 h = ek_clampf(v2_dot(pa, ba) / EK_MAX(v2_dot(ba, ba), 1e-12f), 0.0f, 1.0f);
  ek_vec2_t d = v2_sub(pa, v2_scale(ba, h));
  return v2_dot(d, d);
}

static f32 obj_sdf(const obj_t *o, ek_vec2_t p) {
  ek_vec2_t q = obj_to_local(o, p);
  switch (o->shape) {
  case SHAPE_CIRCLE: return v2_len(q) - o->size[0];
  case SHAPE_BOX: {
    f32 r = EK_MIN(o->size[2], EK_MIN(o->size[0], o->size[1]));
    f32 ex = ek_absf(q.x) - (o->size[0] - r), ey = ek_absf(q.y) - (o->size[1] - r);
    return v2_len(v2(EK_MAX(ex, 0.0f), EK_MAX(ey, 0.0f))) + EK_MIN(EK_MAX(ex, ey), 0.0f) - r;
  }
  case SHAPE_CAPSULE: return v2_len(v2(q.x - ek_clampf(q.x, -o->size[0], o->size[0]), q.y)) - o->size[1];
  case SHAPE_TRIANGLE: {
    ek_vec2_t v[3];
    obj_triangle(o, v);
    f32 d = 1e30f;
    bool inside = true;
    for (u32 k = 0; k < 3; k++) {
      ek_vec2_t a = v[k], b = v[(k + 1) % 3];
      d = EK_MIN(d, sd_segment_sq(q, a, b));
      // The corners go clockwise on screen (y down): inside is to the right of each edge.
      if ((b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x) < 0.0f) inside = false;
    }
    return inside ? -ek_sqrtf(d) : ek_sqrtf(d);
  }
  case SHAPE_LENS: {
    f32 t = EK_MAX(o->size[0], 0.5f), big = lens_radius(o);
    f32 d1 = v2_len(v2(q.x - (t - big), q.y)) - big, d2 = v2_len(v2(q.x - (big - t), q.y)) - big;
    return EK_MAX(d1, d2);
  }
  default: { // SHAPE_ARC
    ek_vec2_t m = v2(q.x, ek_absf(q.y));
    f32 c = ek_cosf(o->size[2]), s = ek_sinf(o->size[2]);
    if (s * m.x > c * m.y) return ek_absf(v2_len(m) - o->size[0]) - o->size[1];
    return v2_len(v2(m.x - c * o->size[0], m.y - s * o->size[0])) - o->size[1];
  }
  }
}

// How far the object reaches from its centre.
static f32 obj_bound(const obj_t *o) {
  switch (o->shape) {
  case SHAPE_CIRCLE: return o->size[0];
  case SHAPE_BOX: return ek_sqrtf(o->size[0] * o->size[0] + o->size[1] * o->size[1]);
  case SHAPE_CAPSULE: return o->size[0] + o->size[1];
  case SHAPE_TRIANGLE: return o->size[0];
  case SHAPE_LENS: return ek_sqrtf(o->size[0] * o->size[0] + o->size[1] * o->size[1]);
  default: return o->size[0] + o->size[1];
  }
}

// ---------------------------------------------------------------------------
// Rays

// Where a ray (local) crosses a circle: t0 <= t1; false if it misses.
static bool ray_circle(ek_vec2_t o, ek_vec2_t d, ek_vec2_t c, f32 r, f32 *t0, f32 *t1) {
  ek_vec2_t oc = v2_sub(o, c);
  f32 b = v2_dot(oc, d), cc = v2_dot(oc, oc) - r * r;
  f32 disc = b * b - cc;
  if (disc < 0.0f) return false;
  f32 sq = ek_sqrtf(disc);
  *t0 = -b - sq;
  *t1 = -b + sq;
  return true;
}

// A ray's span through an object: it enters at t_in and leaves at t_out, with the surface's outward normals there
// (world). Thin objects (arcs) are a curve: t_in == t_out, the normal facing the ray.
typedef struct {
  f32 t_in, t_out;
  ek_vec2_t n_in, n_out;
  bool thin;
} span_t;

static bool span_polygon(const ek_vec2_t *v, u32 count, ek_vec2_t o, ek_vec2_t d, span_t *sp) {
  f32 t_in = -1e30f, t_out = 1e30f;
  ek_vec2_t n_in = v2(0, 0), n_out = v2(0, 0);
  for (u32 k = 0; k < count; k++) {
    ek_vec2_t a = v[k], b = v[(k + 1) % count];
    ek_vec2_t e = v2_sub(b, a);
    ek_vec2_t n = v2(e.y, -e.x);
    f32 len = v2_len(n);
    if (len < 1e-12f) continue;
    n = v2_scale(n, 1.0f / len);
    if (v2_dot(n, a) < 0.0f) n = v2_scale(n, -1.0f); // the polygon is about the origin: outward points away from it
    f32 denom = v2_dot(n, d), num = v2_dot(n, v2_sub(a, o));
    if (ek_absf(denom) < 1e-12f) {
      if (num < 0.0f) return false;
      continue;
    }
    f32 t = num / denom;
    if (denom < 0.0f) {
      if (t > t_in) t_in = t, n_in = n;
    } else {
      if (t < t_out) t_out = t, n_out = n;
    }
  }
  if (t_in > t_out) return false;
  *sp = (span_t){ t_in, t_out, n_in, n_out, false };
  return true;
}

static bool obj_span(const obj_t *o, ek_vec2_t org, ek_vec2_t dir, span_t *out) {
  ek_vec2_t lo = obj_to_local(o, org), ld = obj_dir_to_local(o, dir);
  span_t sp = { 0 };
  bool hit = false;
  switch (o->shape) {
  case SHAPE_CIRCLE: {
    f32 t0, t1;
    if (!ray_circle(lo, ld, v2(0, 0), o->size[0], &t0, &t1)) return false;
    ek_vec2_t a = v2_add(lo, v2_scale(ld, t0)), b = v2_add(lo, v2_scale(ld, t1));
    f32 inv = 1.0f / EK_MAX(o->size[0], 1e-6f);
    sp = (span_t){ t0, t1, v2_scale(a, inv), v2_scale(b, inv), false };
    hit = true;
    break;
  }
  case SHAPE_BOX:
  case SHAPE_CAPSULE: { // a capsule as its box (only walls are capsules: they absorb either way)
    f32 hw = o->shape == SHAPE_BOX ? o->size[0] : o->size[0] + o->size[1];
    f32 hh = o->shape == SHAPE_BOX ? o->size[1] : o->size[1];
    ek_vec2_t v[4] = { v2(-hw, -hh), v2(hw, -hh), v2(hw, hh), v2(-hw, hh) };
    hit = span_polygon(v, 4, lo, ld, &sp);
    break;
  }
  case SHAPE_TRIANGLE: {
    ek_vec2_t v[3];
    obj_triangle(o, v);
    hit = span_polygon(v, 3, lo, ld, &sp);
    break;
  }
  case SHAPE_LENS: {
    f32 t = EK_MAX(o->size[0], 0.5f), big = lens_radius(o);
    ek_vec2_t c1 = v2(t - big, 0.0f), c2 = v2(big - t, 0.0f);
    f32 a0, a1, b0, b1;
    if (!ray_circle(lo, ld, c1, big, &a0, &a1) || !ray_circle(lo, ld, c2, big, &b0, &b1)) return false;
    f32 t_in = EK_MAX(a0, b0), t_out = EK_MIN(a1, b1);
    if (t_in > t_out) return false;
    ek_vec2_t c_in = a0 > b0 ? c1 : c2, c_out = a1 < b1 ? c1 : c2;
    ek_vec2_t pin = v2_add(lo, v2_scale(ld, t_in)), pout = v2_add(lo, v2_scale(ld, t_out));
    sp = (span_t){ t_in, t_out, v2_scale(v2_sub(pin, c_in), 1.0f / big), v2_scale(v2_sub(pout, c_out), 1.0f / big), false };
    hit = true;
    break;
  }
  default: { // SHAPE_ARC: the curve along its middle
    f32 t0, t1;
    if (!ray_circle(lo, ld, v2(0, 0), o->size[0], &t0, &t1)) return false;
    f32 ts[2] = { t0, t1 };
    for (u32 k = 0; k < 2 && !hit; k++) {
      if (ts[k] <= 1e-3f) continue;
      ek_vec2_t p = v2_add(lo, v2_scale(ld, ts[k]));
      if (ek_absf(ek_atan2f(p.y, p.x)) > o->size[2]) continue;
      ek_vec2_t n = v2_scale(p, 1.0f / EK_MAX(o->size[0], 1e-6f));
      if (v2_dot(n, ld) > 0.0f) n = v2_scale(n, -1.0f);
      sp = (span_t){ ts[k], ts[k], n, n, true };
      hit = true;
    }
    break;
  }
  }
  if (!hit) return false;
  sp.n_in = obj_dir_to_world(o, sp.n_in);
  sp.n_out = obj_dir_to_world(o, sp.n_out);
  *out = sp;
  return true;
}

// ---------------------------------------------------------------------------
// What the GPU reads

static f32 lin(u8 c) { return ek_srgb_to_linear(c); }

static obj_gpu_t obj_pack(const obj_t *o) {
  obj_gpu_t g = { 0 };
  g.a[0] = o->x, g.a[1] = o->y, g.a[2] = o->cs, g.a[3] = o->sn;
  g.b[0] = o->size[0], g.b[1] = o->size[1], g.b[2] = o->size[2], g.b[3] = (f32)o->shape;
  f32 c[3] = { lin(o->color.r), lin(o->color.g), lin(o->color.b) };
  switch (o->material) {
  case MAT_LIGHT: {
    f32 k = o->off ? 0.0f : o->power;
    for (u32 i = 0; i < 3; i++) g.c[i] = c[i] * k;
    g.d[0] = o->cone >= 179.5f ? -2.0f : ek_cosf(o->cone * (EK_PI / 180.0f));
    g.d[1] = 0.04f;
    break;
  }
  case MAT_FOG:
    for (u32 i = 0; i < 3; i++) g.c[i] = c[i];
    g.d[0] = o->density, g.d[1] = o->power, g.d[2] = o->soft, g.d[3] = o->smoke;
    break;
  case MAT_FILTER:
    // Absorption per pixel: the colour is what 16 px of it lets through at density 1.
    for (u32 i = 0; i < 3; i++) g.c[i] = -(ek_log2f(EK_MAX(c[i], 0.01f)) * 0.69314718f) / 16.0f * o->density;
    break;
  case MAT_GLASS:
    for (u32 i = 0; i < 3; i++) g.c[i] = c[i];
    g.d[0] = o->ior, g.d[1] = o->dispersion;
    break;
  default:
    for (u32 i = 0; i < 3; i++) g.c[i] = c[i];
    break;
  }
  g.c[3] = (f32)o->material;
  return g;
}
