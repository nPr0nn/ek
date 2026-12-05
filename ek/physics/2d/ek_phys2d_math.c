// 2D geometry, Quickhull, mass properties, AABBs, containment, ray casts, shape helpers.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// ---------------------------------------------------------------------------
// Internal 2D vector helpers

static inline ek_vec2_t ek_phys2d_vec2_neg(ek_vec2_t v) {
  return (ek_vec2_t){ -v.x, -v.y };
}

static inline ek_vec2_t ek_phys2d_vec2_min(ek_vec2_t a, ek_vec2_t b) {
  return (ek_vec2_t){ a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y };
}

static inline ek_vec2_t ek_phys2d_vec2_max(ek_vec2_t a, ek_vec2_t b) {
  return (ek_vec2_t){ a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y };
}

static inline ek_vec2_t ek_phys2d_len_and_norm(f32 *out_len, ek_vec2_t v) {
  f32 len_sq = v.x * v.x + v.y * v.y;
  if (len_sq > 1000.0f * FLT_MIN) {
    f32 len = ek_sqrtf(len_sq);
    *out_len = len;
    f32 inv = 1.0f / len;
    return (ek_vec2_t){ inv * v.x, inv * v.y };
  }
  *out_len = 0.0f;
  return (ek_vec2_t){ 0.0f, 0.0f };
}

static inline ek_vec2_t ek_phys2d_aabb_center(ek_phys2d_aabb_t a) {
  return (ek_vec2_t){ 0.5f * (a.lower.x + a.upper.x), 0.5f * (a.lower.y + a.upper.y) };
}

static inline ek_phys2d_rot_t ek_phys2d_rot_or_identity(ek_phys2d_rot_t q) {
  if (q.c == 0.0f && q.s == 0.0f) return EK_PHYS2D_ROT_IDENTITY;
  return q;
}

// ---------------------------------------------------------------------------
// 2D Quickhull (3..8 vertices, strict CCW winding)

static ek_phys2d_hull_t ek_phys2d_recurse_hull(ek_vec2_t p1, ek_vec2_t p2, const ek_vec2_t *ps, u32 count, f32 linear_slop) {
  ek_phys2d_hull_t hull = { 0 };
  if (count == 0u) return hull;

  ek_vec2_t e = ek_phys2d_normalize(ek_vec2_sub(p2, p1));
  ek_vec2_t right_pts[EK_PHYS2D_MAX_POLY_VERTS];
  u32 right_count = 0u;

  u32 best_idx = 0u;
  f32 best_dist = ek_phys2d_cross(ek_vec2_sub(ps[0], p1), e);
  if (best_dist > 0.0f) right_pts[right_count++] = ps[0];

  for (u32 i = 1u; i < count; i++) {
    f32 d = ek_phys2d_cross(ek_vec2_sub(ps[i], p1), e);
    if (d > best_dist) {
      best_idx = i;
      best_dist = d;
    }
    if (d > 0.0f) {
      right_pts[right_count++] = ps[i];
    }
  }

  if (best_dist < 2.0f * linear_slop) return hull;

  ek_vec2_t best_pt = ps[best_idx];
  ek_phys2d_hull_t h1 = ek_phys2d_recurse_hull(p1, best_pt, right_pts, right_count, linear_slop);
  ek_phys2d_hull_t h2 = ek_phys2d_recurse_hull(best_pt, p2, right_pts, right_count, linear_slop);

  for (u32 i = 0u; i < h1.count; i++) hull.points[hull.count++] = h1.points[i];
  hull.points[hull.count++] = best_pt;
  for (u32 i = 0u; i < h2.count; i++) hull.points[hull.count++] = h2.points[i];
  EK_ASSERT(hull.count < EK_PHYS2D_MAX_POLY_VERTS);
  return hull;
}

ek_phys2d_hull_t ek_phys2d_hull_compute(const ek_vec2_t *points, u32 count, f32 linear_slop) {
  ek_phys2d_hull_t hull = { 0 };
  if (linear_slop <= 0.0f) linear_slop = EK_PHYS2D_SLOP(1.0f);
  if (!points || count < 3u || count > EK_PHYS2D_MAX_POLY_VERTS) return hull;

  ek_phys2d_aabb_t aabb = { { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
  ek_vec2_t ps[EK_PHYS2D_MAX_POLY_VERTS];
  u32 n = 0u;
  f32 tol_sq = 0.25f * linear_slop * linear_slop;

  for (u32 i = 0u; i < count; i++) {
    ek_vec2_t vi = points[i];
    aabb.lower = ek_phys2d_vec2_min(aabb.lower, vi);
    aabb.upper = ek_phys2d_vec2_max(aabb.upper, vi);

    bool unique = true;
    for (u32 j = 0u; j < n; j++) {
      if (ek_phys2d_dist_sq(vi, ps[j]) < tol_sq) {
        unique = false;
        break;
      }
    }
    if (unique) ps[n++] = vi;
  }

  if (n < 3u) return hull;

  ek_vec2_t c = ek_phys2d_aabb_center(aabb);
  u32 f1 = 0u;
  f32 dsq1 = ek_phys2d_dist_sq(c, ps[0]);
  for (u32 i = 1u; i < n; i++) {
    f32 dsq = ek_phys2d_dist_sq(c, ps[i]);
    if (dsq > dsq1) { f1 = i; dsq1 = dsq; }
  }
  ek_vec2_t p1 = ps[f1];
  ps[f1] = ps[--n];

  u32 f2 = 0u;
  f32 dsq2 = ek_phys2d_dist_sq(p1, ps[0]);
  for (u32 i = 1u; i < n; i++) {
    f32 dsq = ek_phys2d_dist_sq(p1, ps[i]);
    if (dsq > dsq2) { f2 = i; dsq2 = dsq; }
  }
  ek_vec2_t p2 = ps[f2];
  ps[f2] = ps[--n];

  ek_vec2_t right_pts[EK_PHYS2D_MAX_POLY_VERTS];
  ek_vec2_t left_pts[EK_PHYS2D_MAX_POLY_VERTS];
  u32 right_count = 0u, left_count = 0u;
  ek_vec2_t e = ek_phys2d_normalize(ek_vec2_sub(p2, p1));

  for (u32 i = 0u; i < n; i++) {
    f32 d = ek_phys2d_cross(ek_vec2_sub(ps[i], p1), e);
    if (d >= 2.0f * linear_slop) {
      right_pts[right_count++] = ps[i];
    } else if (d <= -2.0f * linear_slop) {
      left_pts[left_count++] = ps[i];
    }
  }

  ek_phys2d_hull_t h1 = ek_phys2d_recurse_hull(p1, p2, right_pts, right_count, linear_slop);
  ek_phys2d_hull_t h2 = ek_phys2d_recurse_hull(p2, p1, left_pts, left_count, linear_slop);
  if (h1.count == 0u && h2.count == 0u) return hull;

  hull.points[hull.count++] = p1;
  for (u32 i = 0u; i < h1.count; i++) hull.points[hull.count++] = h1.points[i];
  hull.points[hull.count++] = p2;
  for (u32 i = 0u; i < h2.count; i++) hull.points[hull.count++] = h2.points[i];
  EK_ASSERT(hull.count <= EK_PHYS2D_MAX_POLY_VERTS);

  // Merge collinear midpoints.
  bool searching = true;
  while (searching && hull.count > 2u) {
    searching = false;
    for (u32 i = 0u; i < hull.count; i++) {
      u32 i1 = i;
      u32 i2 = (i + 1u) % hull.count;
      u32 i3 = (i + 2u) % hull.count;
      ek_vec2_t r = ek_phys2d_normalize(ek_vec2_sub(hull.points[i3], hull.points[i1]));
      f32 d = ek_phys2d_cross(ek_vec2_sub(hull.points[i2], hull.points[i1]), r);
      if (d <= 2.0f * linear_slop) {
        for (u32 j = i2; j + 1u < hull.count; j++) hull.points[j] = hull.points[j + 1u];
        hull.count--;
        searching = true;
        break;
      }
    }
  }

  if (hull.count < 3u) hull.count = 0u;
  return hull;
}

bool ek_phys2d_hull_validate(const ek_phys2d_hull_t *hull, f32 linear_slop) {
  if (!hull || hull->count < 3u || hull->count > EK_PHYS2D_MAX_POLY_VERTS) return false;
  if (linear_slop <= 0.0f) linear_slop = EK_PHYS2D_SLOP(1.0f);

  for (u32 i = 0u; i < hull->count; i++) {
    u32 i1 = i;
    u32 i2 = i + 1u < hull->count ? i + 1u : 0u;
    ek_vec2_t p = hull->points[i1];
    ek_vec2_t e = ek_phys2d_normalize(ek_vec2_sub(hull->points[i2], p));
    for (u32 j = 0u; j < hull->count; j++) {
      if (j == i1 || j == i2) continue;
      if (ek_phys2d_cross(ek_vec2_sub(hull->points[j], p), e) >= 0.0f) return false;
    }
  }

  for (u32 i = 0u; i < hull->count; i++) {
    u32 i1 = i;
    u32 i2 = (i + 1u) % hull->count;
    u32 i3 = (i + 2u) % hull->count;
    ek_vec2_t e = ek_phys2d_normalize(ek_vec2_sub(hull->points[i3], hull->points[i1]));
    if (ek_phys2d_cross(ek_vec2_sub(hull->points[i2], hull->points[i1]), e) <= linear_slop) return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Polygon builders

static ek_vec2_t ek_phys2d_poly_centroid(const ek_vec2_t *vertices, u32 count) {
  ek_vec2_t center = { 0.0f, 0.0f };
  f32 area = 0.0f;
  ek_vec2_t origin = vertices[0];
  const f32 inv3 = 1.0f / 3.0f;

  for (u32 i = 1u; i + 1u < count; i++) {
    ek_vec2_t e1 = ek_vec2_sub(vertices[i], origin);
    ek_vec2_t e2 = ek_vec2_sub(vertices[i + 1u], origin);
    f32 a = 0.5f * ek_phys2d_cross(e1, e2);
    center = ek_phys2d_mul_add(center, a * inv3, ek_vec2_add(e1, e2));
    area += a;
  }
  EK_ASSERT(area > FLT_EPSILON);
  f32 inv_area = 1.0f / area;
  return (ek_vec2_t){ origin.x + center.x * inv_area, origin.y + center.y * inv_area };
}

ek_phys2d_polygon_t ek_phys2d_poly_from_hull(const ek_phys2d_hull_t *hull, f32 radius) {
  if (!hull || hull->count < 3u) return ek_phys2d_poly_square(0.5f);
  ek_phys2d_polygon_t p = { 0 };
  p.count = hull->count;
  p.radius = radius;
  for (u32 i = 0u; i < p.count; i++) p.vertices[i] = hull->points[i];
  for (u32 i = 0u; i < p.count; i++) {
    u32 i2 = i + 1u < p.count ? i + 1u : 0u;
    ek_vec2_t edge = ek_vec2_sub(p.vertices[i2], p.vertices[i]);
    EK_ASSERT(ek_phys2d_len_sq(edge) > FLT_EPSILON * FLT_EPSILON);
    p.normals[i] = ek_phys2d_normalize(ek_phys2d_cross_vs(edge, 1.0f));
  }
  p.centroid = ek_phys2d_poly_centroid(p.vertices, p.count);
  return p;
}

ek_phys2d_polygon_t ek_phys2d_poly_offset(const ek_phys2d_hull_t *hull, f32 radius, ek_vec2_t position, ek_phys2d_rot_t rotation) {
  if (!hull || hull->count < 3u) return ek_phys2d_poly_square(0.5f);
  ek_phys2d_transform_t xf = { position, ek_phys2d_rot_or_identity(rotation) };
  ek_phys2d_polygon_t p = { 0 };
  p.count = hull->count;
  p.radius = radius;
  for (u32 i = 0u; i < p.count; i++) p.vertices[i] = ek_phys2d_xform_point(xf, hull->points[i]);
  for (u32 i = 0u; i < p.count; i++) {
    u32 i2 = i + 1u < p.count ? i + 1u : 0u;
    ek_vec2_t edge = ek_vec2_sub(p.vertices[i2], p.vertices[i]);
    EK_ASSERT(ek_phys2d_len_sq(edge) > FLT_EPSILON * FLT_EPSILON);
    p.normals[i] = ek_phys2d_normalize(ek_phys2d_cross_vs(edge, 1.0f));
  }
  p.centroid = ek_phys2d_poly_centroid(p.vertices, p.count);
  return p;
}

ek_phys2d_polygon_t ek_phys2d_poly_box(f32 half_w, f32 half_h) {
  EK_ASSERT(ek_phys_f32_valid(half_w) && half_w > 0.0f);
  EK_ASSERT(ek_phys_f32_valid(half_h) && half_h > 0.0f);
  ek_phys2d_polygon_t p = { 0 };
  p.count = 4u;
  p.vertices[0] = (ek_vec2_t){ -half_w, -half_h };
  p.vertices[1] = (ek_vec2_t){  half_w, -half_h };
  p.vertices[2] = (ek_vec2_t){  half_w,  half_h };
  p.vertices[3] = (ek_vec2_t){ -half_w,  half_h };
  p.normals[0]  = (ek_vec2_t){  0.0f, -1.0f };
  p.normals[1]  = (ek_vec2_t){  1.0f,  0.0f };
  p.normals[2]  = (ek_vec2_t){  0.0f,  1.0f };
  p.normals[3]  = (ek_vec2_t){ -1.0f,  0.0f };
  return p;
}

ek_phys2d_polygon_t ek_phys2d_poly_rounded_box(f32 half_w, f32 half_h, f32 radius) {
  EK_ASSERT(ek_phys_f32_valid(radius) && radius >= 0.0f);
  ek_phys2d_polygon_t p = ek_phys2d_poly_box(half_w, half_h);
  p.radius = radius;
  return p;
}

ek_phys2d_polygon_t ek_phys2d_poly_offset_box(f32 half_w, f32 half_h, ek_vec2_t center, ek_phys2d_rot_t rotation) {
  return ek_phys2d_poly_offset_rounded_box(half_w, half_h, center, rotation, 0.0f);
}

ek_phys2d_polygon_t ek_phys2d_poly_offset_rounded_box(f32 half_w, f32 half_h, ek_vec2_t center, ek_phys2d_rot_t rotation, f32 radius) {
  EK_ASSERT(ek_phys_f32_valid(radius) && radius >= 0.0f);
  ek_phys2d_transform_t xf = { center, ek_phys2d_rot_or_identity(rotation) };
  ek_phys2d_polygon_t p = { 0 };
  p.count = 4u;
  p.radius = radius;
  p.vertices[0] = ek_phys2d_xform_point(xf, (ek_vec2_t){ -half_w, -half_h });
  p.vertices[1] = ek_phys2d_xform_point(xf, (ek_vec2_t){  half_w, -half_h });
  p.vertices[2] = ek_phys2d_xform_point(xf, (ek_vec2_t){  half_w,  half_h });
  p.vertices[3] = ek_phys2d_xform_point(xf, (ek_vec2_t){ -half_w,  half_h });
  p.normals[0]  = ek_phys2d_rot_vec(xf.q, (ek_vec2_t){  0.0f, -1.0f });
  p.normals[1]  = ek_phys2d_rot_vec(xf.q, (ek_vec2_t){  1.0f,  0.0f });
  p.normals[2]  = ek_phys2d_rot_vec(xf.q, (ek_vec2_t){  0.0f,  1.0f });
  p.normals[3]  = ek_phys2d_rot_vec(xf.q, (ek_vec2_t){ -1.0f,  0.0f });
  p.centroid = xf.p;
  return p;
}

ek_phys2d_polygon_t ek_phys2d_poly_square(f32 half_w) {
  return ek_phys2d_poly_box(half_w, half_w);
}

ek_phys2d_polygon_t ek_phys2d_poly_transform(ek_phys2d_transform_t xf, const ek_phys2d_polygon_t *poly) {
  ek_phys2d_polygon_t p = *poly;
  for (u32 i = 0u; i < p.count; i++) {
    p.vertices[i] = ek_phys2d_xform_point(xf, p.vertices[i]);
    p.normals[i] = ek_phys2d_rot_vec(xf.q, p.normals[i]);
  }
  p.centroid = ek_phys2d_xform_point(xf, p.centroid);
  return p;
}

// ---------------------------------------------------------------------------
// Mass properties (inertia about center of mass)

ek_phys2d_mass_data_t ek_phys2d_circle_mass(const ek_phys2d_circle_t *shape, f32 density) {
  f32 rr = shape->radius * shape->radius;
  f32 m = density * EK_PI * rr;
  return (ek_phys2d_mass_data_t){
    .mass = m,
    .center = shape->center,
    .inertia = m * 0.5f * rr,
  };
}

ek_phys2d_mass_data_t ek_phys2d_capsule_mass(const ek_phys2d_capsule_t *shape, f32 density) {
  f32 r = shape->radius;
  f32 rr = r * r;
  ek_vec2_t p1 = shape->center1, p2 = shape->center2;
  f32 len = ek_vec2_length(ek_vec2_sub(p2, p1));
  f32 ll = len * len;
  f32 circle_mass = density * (EK_PI * r * r);
  f32 box_mass = density * (2.0f * r * len);
  f32 lc = 4.0f * r / (3.0f * EK_PI);
  f32 h = 0.5f * len;
  f32 circle_inertia = circle_mass * (0.5f * rr + h * h + 2.0f * h * lc);
  f32 box_inertia = box_mass * (4.0f * rr + ll) / 12.0f;
  return (ek_phys2d_mass_data_t){
    .mass = circle_mass + box_mass,
    .center = { 0.5f * (p1.x + p2.x), 0.5f * (p1.y + p2.y) },
    .inertia = circle_inertia + box_inertia,
  };
}

ek_phys2d_mass_data_t ek_phys2d_poly_mass(const ek_phys2d_polygon_t *shape, f32 density) {
  EK_ASSERT(shape->count > 0u);
  if (shape->count == 1u) {
    ek_phys2d_circle_t c = { shape->vertices[0], shape->radius };
    return ek_phys2d_circle_mass(&c, density);
  }
  if (shape->count == 2u) {
    ek_phys2d_capsule_t cap = { shape->vertices[0], shape->vertices[1], shape->radius };
    return ek_phys2d_capsule_mass(&cap, density);
  }

  ek_vec2_t verts[EK_PHYS2D_MAX_POLY_VERTS];
  u32 count = shape->count;
  f32 radius = shape->radius;
  if (radius > 0.0f) {
    const f32 sqrt2 = 1.412f;
    for (u32 i = 0u; i < count; i++) {
      u32 j = i == 0u ? count - 1u : i - 1u;
      ek_vec2_t mid = ek_phys2d_normalize(ek_vec2_add(shape->normals[j], shape->normals[i]));
      verts[i] = ek_phys2d_mul_add(shape->vertices[i], sqrt2 * radius, mid);
    }
  } else {
    for (u32 i = 0u; i < count; i++) verts[i] = shape->vertices[i];
  }

  ek_vec2_t center = { 0.0f, 0.0f };
  f32 area = 0.0f;
  f32 rot_inertia = 0.0f;
  ek_vec2_t ref = verts[0];
  const f32 inv3 = 1.0f / 3.0f;

  for (u32 i = 1u; i + 1u < count; i++) {
    ek_vec2_t e1 = ek_vec2_sub(verts[i], ref);
    ek_vec2_t e2 = ek_vec2_sub(verts[i + 1u], ref);
    f32 d = ek_phys2d_cross(e1, e2);
    f32 tri_area = 0.5f * d;
    area += tri_area;
    center = ek_phys2d_mul_add(center, tri_area * inv3, ek_vec2_add(e1, e2));
    f32 intx2 = e1.x * e1.x + e2.x * e1.x + e2.x * e2.x;
    f32 inty2 = e1.y * e1.y + e2.y * e1.y + e2.y * e2.y;
    rot_inertia += (0.25f * inv3 * d) * (intx2 + inty2);
  }

  EK_ASSERT(area > FLT_EPSILON);
  f32 inv_area = 1.0f / area;
  center.x *= inv_area;
  center.y *= inv_area;

  f32 mass = density * area;
  f32 inertia = density * rot_inertia - mass * ek_vec2_dot(center, center);
  if (inertia < 0.0f) inertia = 0.0f;
  return (ek_phys2d_mass_data_t){
    .mass = mass,
    .center = ek_vec2_add(ref, center),
    .inertia = inertia,
  };
}

// ---------------------------------------------------------------------------
// AABBs

ek_phys2d_aabb_t ek_phys2d_circle_aabb(const ek_phys2d_circle_t *shape, ek_phys2d_transform_t xf) {
  ek_vec2_t p = ek_phys2d_xform_point(xf, shape->center);
  f32 r = shape->radius;
  return (ek_phys2d_aabb_t){ { p.x - r, p.y - r }, { p.x + r, p.y + r } };
}

ek_phys2d_aabb_t ek_phys2d_capsule_aabb(const ek_phys2d_capsule_t *shape, ek_phys2d_transform_t xf) {
  ek_vec2_t v1 = ek_phys2d_xform_point(xf, shape->center1);
  ek_vec2_t v2 = ek_phys2d_xform_point(xf, shape->center2);
  f32 r = shape->radius;
  ek_vec2_t lo = ek_phys2d_vec2_min(v1, v2);
  ek_vec2_t hi = ek_phys2d_vec2_max(v1, v2);
  return (ek_phys2d_aabb_t){ { lo.x - r, lo.y - r }, { hi.x + r, hi.y + r } };
}

ek_phys2d_aabb_t ek_phys2d_poly_aabb(const ek_phys2d_polygon_t *shape, ek_phys2d_transform_t xf) {
  EK_ASSERT(shape->count > 0u);
  ek_vec2_t v = ek_phys2d_xform_point(xf, shape->vertices[0]);
  ek_vec2_t lo = v, hi = v;
  for (u32 i = 1u; i < shape->count; i++) {
    v = ek_phys2d_xform_point(xf, shape->vertices[i]);
    lo = ek_phys2d_vec2_min(lo, v);
    hi = ek_phys2d_vec2_max(hi, v);
  }
  f32 r = shape->radius;
  return (ek_phys2d_aabb_t){ { lo.x - r, lo.y - r }, { hi.x + r, hi.y + r } };
}

ek_phys2d_aabb_t ek_phys2d_segment_aabb(const ek_phys2d_segment_t *shape, ek_phys2d_transform_t xf) {
  ek_vec2_t v1 = ek_phys2d_xform_point(xf, shape->point1);
  ek_vec2_t v2 = ek_phys2d_xform_point(xf, shape->point2);
  return (ek_phys2d_aabb_t){ ek_phys2d_vec2_min(v1, v2), ek_phys2d_vec2_max(v1, v2) };
}

// Box2D's fat bounds: built in double and narrowed to float once, so the inflation rounds a single time.
static ek_phys2d_aabb_t ek_phys2d_aabb_narrow(f32 lx, f32 ly, f32 ux, f32 uy, double r) {
  return (ek_phys2d_aabb_t){ { (f32)((double)lx - r), (f32)((double)ly - r) }, { (f32)((double)ux + r), (f32)((double)uy + r) } };
}

ek_phys2d_aabb_t ek_phys2d_shape_compute_fat_aabb(const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 extra) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE: {
      ek_vec2_t c = ek_phys2d_xform_point(xf, s->circle.center);
      return ek_phys2d_aabb_narrow(c.x, c.y, c.x, c.y, (double)s->circle.radius + (double)extra);
    }
    case EK_PHYS2D_SHAPE_CAPSULE: {
      ek_vec2_t v1 = ek_phys2d_xform_point(xf, s->capsule.center1), v2 = ek_phys2d_xform_point(xf, s->capsule.center2);
      ek_vec2_t lo = ek_phys2d_vec2_min(v1, v2), hi = ek_phys2d_vec2_max(v1, v2);
      return ek_phys2d_aabb_narrow(lo.x, lo.y, hi.x, hi.y, (double)s->capsule.radius + (double)extra);
    }
    case EK_PHYS2D_SHAPE_POLYGON: {
      const ek_phys2d_polygon_t *p = &s->polygon;
      ek_vec2_t v = ek_phys2d_xform_point(xf, p->vertices[0]);
      ek_vec2_t lo = v, hi = v;
      for (u32 i = 1u; i < p->count; i++) {
        v = ek_phys2d_xform_point(xf, p->vertices[i]);
        lo = ek_phys2d_vec2_min(lo, v);
        hi = ek_phys2d_vec2_max(hi, v);
      }
      return ek_phys2d_aabb_narrow(lo.x, lo.y, hi.x, hi.y, (double)p->radius + (double)extra);
    }
    case EK_PHYS2D_SHAPE_SEGMENT:
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
      const ek_phys2d_segment_t *seg = s->type == EK_PHYS2D_SHAPE_SEGMENT ? &s->segment : &s->chain_segment.segment;
      ek_vec2_t v1 = ek_phys2d_xform_point(xf, seg->point1), v2 = ek_phys2d_xform_point(xf, seg->point2);
      ek_vec2_t lo = ek_phys2d_vec2_min(v1, v2), hi = ek_phys2d_vec2_max(v1, v2);
      return ek_phys2d_aabb_narrow(lo.x, lo.y, hi.x, hi.y, (double)extra);
    }
    default: return (ek_phys2d_aabb_t){ { 0.0f, 0.0f }, { 0.0f, 0.0f } };
  }
}

// Box2D's b2ComputeShapeMargin: the broadphase margin grows with the shape's size, up to max_margin.
f32 ek_phys2d_shape_compute_margin(const ek_phys2d_shape_t *s, f32 max_margin) {
  f32 margin = 0.0f;
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CAPSULE:
      margin = 0.5f * ek_sqrtf(ek_phys2d_dist_sq(s->capsule.center2, s->capsule.center1)) + s->capsule.radius;
      break;
    case EK_PHYS2D_SHAPE_CIRCLE: margin = s->circle.radius; break;
    case EK_PHYS2D_SHAPE_POLYGON: {
      f32 max_sq = 0.0f;
      for (u32 i = 0u; i < s->polygon.count; i++) max_sq = ek_phys_maxf(max_sq, ek_phys2d_dist_sq(s->polygon.vertices[i], s->polygon.centroid));
      margin = ek_sqrtf(max_sq);
    } break;
    case EK_PHYS2D_SHAPE_SEGMENT: margin = 0.5f * ek_sqrtf(ek_phys2d_dist_sq(s->segment.point1, s->segment.point2)); break;
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT:
      margin = 0.5f * ek_sqrtf(ek_phys2d_dist_sq(s->chain_segment.segment.point1, s->chain_segment.segment.point2));
      break;
    default: return max_margin;
  }
  return ek_phys_minf(max_margin, EK_PHYS2D_AABB_MARGIN_FRACTION * margin);
}

ek_phys2d_aabb_t ek_phys2d_shape_compute_aabb(const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:        return ek_phys2d_circle_aabb(&s->circle, xf);
    case EK_PHYS2D_SHAPE_CAPSULE:       return ek_phys2d_capsule_aabb(&s->capsule, xf);
    case EK_PHYS2D_SHAPE_POLYGON:       return ek_phys2d_poly_aabb(&s->polygon, xf);
    case EK_PHYS2D_SHAPE_SEGMENT:       return ek_phys2d_segment_aabb(&s->segment, xf);
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: return ek_phys2d_segment_aabb(&s->chain_segment.segment, xf);
    default:                        return (ek_phys2d_aabb_t){ { 0.0f, 0.0f }, { 0.0f, 0.0f } };
  }
}

ek_phys2d_mass_data_t ek_phys2d_shape_compute_mass(const ek_phys2d_shape_t *s) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:  return ek_phys2d_circle_mass(&s->circle, s->density);
    case EK_PHYS2D_SHAPE_CAPSULE: return ek_phys2d_capsule_mass(&s->capsule, s->density);
    case EK_PHYS2D_SHAPE_POLYGON: return ek_phys2d_poly_mass(&s->polygon, s->density);
    default:                  return (ek_phys2d_mass_data_t){ 0 };
  }
}

void ek_phys2d_shape_compute_extent(const ek_phys2d_shape_t *s, ek_vec2_t local_center, f32 *min_ext, f32 *max_ext) {
  f32 min_e = 0.0f, max_e = 0.0f;
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE: {
      f32 r = s->circle.radius;
      min_e = r;
      max_e = ek_vec2_length(ek_vec2_sub(s->circle.center, local_center)) + r;
    } break;
    case EK_PHYS2D_SHAPE_CAPSULE: {
      f32 r = s->capsule.radius;
      min_e = r;
      f32 d1 = ek_vec2_length(ek_vec2_sub(s->capsule.center1, local_center));
      f32 d2 = ek_vec2_length(ek_vec2_sub(s->capsule.center2, local_center));
      max_e = ek_phys_maxf(d1, d2) + r;
    } break;
    case EK_PHYS2D_SHAPE_POLYGON: {
      const ek_phys2d_polygon_t *p = &s->polygon;
      f32 min_d = FLT_MAX;
      f32 max_d_sq = 0.0f;
      for (u32 i = 0u; i < p->count; i++) {
        f32 d = ek_vec2_dot(p->normals[i], ek_vec2_sub(p->vertices[i], p->centroid));
        if (d < min_d) min_d = d;
        f32 dsq = ek_phys2d_dist_sq(p->vertices[i], local_center);
        if (dsq > max_d_sq) max_d_sq = dsq;
      }
      min_e = min_d + p->radius;
      max_e = ek_sqrtf(max_d_sq) + p->radius;
    } break;
    case EK_PHYS2D_SHAPE_SEGMENT:
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
      const ek_phys2d_segment_t *seg = s->type == EK_PHYS2D_SHAPE_SEGMENT ? &s->segment : &s->chain_segment.segment;
      f32 d1 = ek_vec2_length(ek_vec2_sub(seg->point1, local_center));
      f32 d2 = ek_vec2_length(ek_vec2_sub(seg->point2, local_center));
      min_e = 0.0f;
      max_e = ek_phys_maxf(d1, d2);
    } break;
    default: break;
  }
  *min_ext = min_e;
  *max_ext = max_e;
}

f32 ek_phys2d_shape_rolling_radius(const ek_phys2d_shape_t *s) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:  return s->circle.radius;
    case EK_PHYS2D_SHAPE_CAPSULE: return s->capsule.radius;
    case EK_PHYS2D_SHAPE_POLYGON: {
      const ek_phys2d_polygon_t *p = &s->polygon;
      f32 inner = FLT_MAX;
      for (u32 i = 0u; i < p->count; i++) {
        f32 d = ek_vec2_dot(p->normals[i], ek_vec2_sub(p->vertices[i], p->centroid));
        if (d < inner) inner = d;
      }
      return p->radius + 0.25f * inner;
    }
    default: return 0.0f;
  }
}

f32 ek_phys2d_shape_projected_perimeter(const ek_phys2d_shape_t *s, ek_vec2_t line) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:
      return 2.0f * s->circle.radius;
    case EK_PHYS2D_SHAPE_CAPSULE: {
      ek_vec2_t axis = ek_vec2_sub(s->capsule.center2, s->capsule.center1);
      f32 a = ek_absf(ek_vec2_dot(axis, line));
      return a + 2.0f * s->capsule.radius;
    }
    case EK_PHYS2D_SHAPE_POLYGON: {
      const ek_phys2d_polygon_t *p = &s->polygon;
      f32 lo = ek_vec2_dot(p->vertices[0], line);
      f32 hi = lo;
      for (u32 i = 1u; i < p->count; i++) {
        f32 v = ek_vec2_dot(p->vertices[i], line);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
      }
      return (hi - lo) + 2.0f * p->radius;
    }
    case EK_PHYS2D_SHAPE_SEGMENT:
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
      const ek_phys2d_segment_t *seg = s->type == EK_PHYS2D_SHAPE_SEGMENT ? &s->segment : &s->chain_segment.segment;
      return ek_absf(ek_vec2_dot(ek_vec2_sub(seg->point2, seg->point1), line));
    }
    default: return 0.0f;
  }
}

ek_phys2d_shape_proxy_t ek_phys2d_shape_make_proxy(const ek_phys2d_shape_t *s) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:
      return ek_phys2d_make_proxy(&s->circle.center, 1u, s->circle.radius);
    case EK_PHYS2D_SHAPE_CAPSULE: {
      ek_vec2_t pts[2] = { s->capsule.center1, s->capsule.center2 };
      return ek_phys2d_make_proxy(pts, 2u, s->capsule.radius);
    }
    case EK_PHYS2D_SHAPE_POLYGON:
      return ek_phys2d_make_proxy(s->polygon.vertices, s->polygon.count, s->polygon.radius);
    case EK_PHYS2D_SHAPE_SEGMENT: {
      ek_vec2_t pts[2] = { s->segment.point1, s->segment.point2 };
      return ek_phys2d_make_proxy(pts, 2u, 0.0f);
    }
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
      ek_vec2_t pts[2] = { s->chain_segment.segment.point1, s->chain_segment.segment.point2 };
      return ek_phys2d_make_proxy(pts, 2u, 0.0f);
    }
    default:
      return (ek_phys2d_shape_proxy_t){ 0 };
  }
}

// ---------------------------------------------------------------------------
// Point containment

bool ek_phys2d_point_in_circle(ek_vec2_t point, const ek_phys2d_circle_t *shape) {
  return ek_phys2d_dist_sq(point, shape->center) <= shape->radius * shape->radius;
}

bool ek_phys2d_point_in_capsule(ek_vec2_t point, const ek_phys2d_capsule_t *shape) {
  f32 rr = shape->radius * shape->radius;
  ek_vec2_t p1 = shape->center1, p2 = shape->center2;
  ek_vec2_t d = ek_vec2_sub(p2, p1);
  f32 dd = ek_vec2_dot(d, d);
  if (dd == 0.0f) return ek_phys2d_dist_sq(point, p1) <= rr;
  f32 t = ek_phys_clampf(ek_vec2_dot(ek_vec2_sub(point, p1), d) / dd, 0.0f, 1.0f);
  ek_vec2_t c = ek_phys2d_mul_add(p1, t, d);
  return ek_phys2d_dist_sq(point, c) <= rr;
}

bool ek_phys2d_point_in_poly(ek_vec2_t point, const ek_phys2d_polygon_t *shape) {
  ek_phys2d_distance_input_t in = { 0 };
  in.proxy_a = ek_phys2d_make_proxy(shape->vertices, shape->count, 0.0f);
  in.proxy_b = ek_phys2d_make_proxy(&point, 1u, 0.0f);
  in.xf_a = EK_PHYS2D_TRANSFORM_IDENTITY;
  in.xf_b = EK_PHYS2D_TRANSFORM_IDENTITY;
  in.use_radii = false;
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t out = ek_phys2d_shape_distance(&in, &cache);
  return out.distance <= shape->radius;
}

// ---------------------------------------------------------------------------
// Local ray casts (Ray Tracing Gems 2019 circle, Cramer capsule, slab polygon)

ek_phys2d_cast_output_t ek_phys2d_ray_cast_circle(const ek_phys2d_ray_input_t *input, const ek_phys2d_circle_t *shape) {
  ek_phys2d_cast_output_t out = { 0 };
  ek_vec2_t p = shape->center;
  ek_vec2_t s = ek_vec2_sub(input->origin, p);
  f32 r = shape->radius;
  f32 rr = r * r;

  f32 len = 0.0f;
  ek_vec2_t d = ek_phys2d_len_and_norm(&len, input->translation);
  if (len == 0.0f) {
    if (ek_phys2d_len_sq(s) < rr) {
      out.point = input->origin;
      out.hit = true;
    }
    return out;
  }

  f32 t = -ek_vec2_dot(s, d);
  ek_vec2_t c = ek_phys2d_mul_add(s, t, d);
  f32 cc = ek_vec2_dot(c, c);
  if (cc > rr) return out;

  f32 h = ek_sqrtf(rr - cc);
  f32 frac = t - h;
  if (frac < 0.0f || input->max_fraction * len < frac) {
    if (ek_phys2d_len_sq(s) < rr) {
      out.point = input->origin;
      out.hit = true;
    }
    return out;
  }

  ek_vec2_t hit_pt = ek_phys2d_mul_add(s, frac, d);
  out.fraction = frac / len;
  out.normal = ek_phys2d_normalize(hit_pt);
  out.point = ek_phys2d_mul_add(p, r, out.normal);
  out.hit = true;
  return out;
}

ek_phys2d_cast_output_t ek_phys2d_ray_cast_capsule(const ek_phys2d_ray_input_t *input, const ek_phys2d_capsule_t *shape) {
  ek_phys2d_cast_output_t out = { 0 };
  ek_vec2_t v1 = shape->center1, v2 = shape->center2;
  f32 cap_len = 0.0f;
  ek_vec2_t a = ek_phys2d_len_and_norm(&cap_len, ek_vec2_sub(v2, v1));
  if (cap_len < FLT_EPSILON) {
    ek_phys2d_circle_t circle = { v1, shape->radius };
    return ek_phys2d_ray_cast_circle(input, &circle);
  }

  ek_vec2_t q = ek_vec2_sub(input->origin, v1);
  f32 qa = ek_vec2_dot(q, a);
  ek_vec2_t qp = ek_phys2d_mul_add(q, -qa, a);
  f32 r = shape->radius;

  if (ek_vec2_dot(qp, qp) < r * r) {
    if (qa < 0.0f) {
      ek_phys2d_circle_t c = { v1, r };
      return ek_phys2d_ray_cast_circle(input, &c);
    }
    if (qa > cap_len) {
      ek_phys2d_circle_t c = { v2, r };
      return ek_phys2d_ray_cast_circle(input, &c);
    }
    out.point = input->origin;
    out.hit = true;
    return out;
  }

  ek_vec2_t n = { a.y, -a.x };
  f32 ray_len = 0.0f;
  ek_vec2_t u = ek_phys2d_len_and_norm(&ray_len, input->translation);
  f32 den = -a.x * u.y + u.x * a.y;
  if (-FLT_EPSILON < den && den < FLT_EPSILON) return out;

  ek_vec2_t b1 = ek_phys2d_mul_sub(q, r, n);
  ek_vec2_t b2 = ek_phys2d_mul_add(q, r, n);
  f32 inv_den = 1.0f / den;
  f32 s21 = (a.x * b1.y - b1.x * a.y) * inv_den;
  f32 s22 = (a.x * b2.y - b2.x * a.y) * inv_den;

  f32 s2;
  ek_vec2_t b;
  if (s21 < s22) {
    s2 = s21;
    b = b1;
  } else {
    s2 = s22;
    b = b2;
    n = ek_phys2d_vec2_neg(n);
  }

  if (s2 < 0.0f || input->max_fraction * ray_len < s2) return out;

  f32 s1 = (-b.x * u.y + u.x * b.y) * inv_den;
  if (s1 < 0.0f) {
    ek_phys2d_circle_t c = { v1, r };
    return ek_phys2d_ray_cast_circle(input, &c);
  }
  if (cap_len < s1) {
    ek_phys2d_circle_t c = { v2, r };
    return ek_phys2d_ray_cast_circle(input, &c);
  }

  out.fraction = s2 / ray_len;
  out.point = ek_phys2d_mul_add(ek_phys2d_lerp(v1, v2, s1 / cap_len), r, n);
  out.normal = n;
  out.hit = true;
  return out;
}

ek_phys2d_cast_output_t ek_phys2d_ray_cast_segment(const ek_phys2d_ray_input_t *input, const ek_phys2d_segment_t *shape, bool one_sided) {
  ek_phys2d_cast_output_t out = { 0 };
  if (one_sided) {
    f32 offset = ek_phys2d_cross(ek_vec2_sub(input->origin, shape->point1), ek_vec2_sub(shape->point2, shape->point1));
    if (offset < 0.0f) return out;
  }

  ek_vec2_t v1 = shape->point1, v2 = shape->point2;
  f32 len = 0.0f;
  ek_vec2_t e_unit = ek_phys2d_len_and_norm(&len, ek_vec2_sub(v2, v1));
  if (len == 0.0f) return out;

  ek_vec2_t normal = ek_phys2d_right_perp(e_unit);
  f32 num = ek_vec2_dot(normal, ek_vec2_sub(v1, input->origin));
  f32 den = ek_vec2_dot(normal, input->translation);
  if (den == 0.0f) return out;

  f32 t = num / den;
  if (t < 0.0f || input->max_fraction < t) return out;

  ek_vec2_t p = ek_phys2d_mul_add(input->origin, t, input->translation);
  f32 s = ek_vec2_dot(ek_vec2_sub(p, v1), e_unit);
  if (s < 0.0f || len < s) return out;

  if (num > 0.0f) normal = ek_phys2d_vec2_neg(normal);
  out.fraction = t;
  out.point = p;
  out.normal = normal;
  out.hit = true;
  return out;
}

ek_phys2d_cast_output_t ek_phys2d_ray_cast_poly(const ek_phys2d_ray_input_t *input, const ek_phys2d_polygon_t *shape, f32 linear_slop) {
  ek_phys2d_cast_output_t out = { 0 };
  if (shape->radius == 0.0f) {
    ek_vec2_t base = shape->vertices[0];
    ek_vec2_t p1 = ek_vec2_sub(input->origin, base);
    ek_vec2_t d = input->translation;
    f32 lo = 0.0f, hi = input->max_fraction;
    s32 idx = -1;

    for (u32 i = 0u; i < shape->count; i++) {
      ek_vec2_t vert = ek_vec2_sub(shape->vertices[i], base);
      f32 num = ek_vec2_dot(shape->normals[i], ek_vec2_sub(vert, p1));
      f32 den = ek_vec2_dot(shape->normals[i], d);
      if (den == 0.0f) {
        if (num < 0.0f) return out;
      } else if (den < 0.0f && num < lo * den) {
        lo = num / den;
        idx = (s32)i;
      } else if (den > 0.0f && num < hi * den) {
        hi = num / den;
      }
      if (hi < lo) return out;
    }

    if (idx >= 0) {
      out.fraction = lo;
      out.normal = shape->normals[idx];
      out.point = ek_phys2d_mul_add(input->origin, lo, d);
      out.hit = true;
    } else {
      out.point = input->origin;
      out.hit = true;
    }
    return out;
  }

  ek_phys2d_shape_cast_pair_input_t ci = { 0 };
  ci.proxy_a = ek_phys2d_make_proxy(shape->vertices, shape->count, shape->radius);
  ci.proxy_b = ek_phys2d_make_proxy(&input->origin, 1u, 0.0f);
  ci.transform = EK_PHYS2D_TRANSFORM_IDENTITY;
  ci.translation_b = input->translation;
  ci.max_fraction = input->max_fraction;
  ci.can_encroach = false;
  return ek_phys2d_shape_cast(&ci, linear_slop);
}

bool ek_phys2d_is_valid_ray(const ek_phys2d_ray_input_t *in) {
  return in && ek_phys2d_is_valid_vec2(in->origin) && ek_phys2d_is_valid_vec2(in->translation) &&
         ek_phys2d_is_valid_float(in->max_fraction) && in->max_fraction >= 0.0f && in->max_fraction < 1e20f;
}

ek_phys2d_cast_output_t ek_phys2d_cast_shape_circle(const ek_phys2d_shape_cast_input_t *in, const ek_phys2d_circle_t *shape, f32 linear_slop) {
  if (!in || !shape || in->proxy.count == 0u) return (ek_phys2d_cast_output_t){ 0 };
  ek_phys2d_shape_cast_pair_input_t ci = {
    .proxy_a = ek_phys2d_make_proxy(&shape->center, 1u, shape->radius),
    .proxy_b = in->proxy,
    .transform = EK_PHYS2D_TRANSFORM_IDENTITY,
    .translation_b = in->translation,
    .max_fraction = in->max_fraction,
    .can_encroach = in->can_encroach,
  };
  return ek_phys2d_shape_cast(&ci, linear_slop);
}

ek_phys2d_cast_output_t ek_phys2d_cast_shape_capsule(const ek_phys2d_shape_cast_input_t *in, const ek_phys2d_capsule_t *shape, f32 linear_slop) {
  if (!in || !shape || in->proxy.count == 0u) return (ek_phys2d_cast_output_t){ 0 };
  ek_phys2d_shape_cast_pair_input_t ci = {
    .proxy_a = ek_phys2d_make_proxy(&shape->center1, 2u, shape->radius),
    .proxy_b = in->proxy,
    .transform = EK_PHYS2D_TRANSFORM_IDENTITY,
    .translation_b = in->translation,
    .max_fraction = in->max_fraction,
    .can_encroach = in->can_encroach,
  };
  return ek_phys2d_shape_cast(&ci, linear_slop);
}

ek_phys2d_cast_output_t ek_phys2d_cast_shape_segment(const ek_phys2d_shape_cast_input_t *in, const ek_phys2d_segment_t *shape, f32 linear_slop) {
  if (!in || !shape || in->proxy.count == 0u) return (ek_phys2d_cast_output_t){ 0 };
  ek_phys2d_shape_cast_pair_input_t ci = {
    .proxy_a = ek_phys2d_make_proxy(&shape->point1, 2u, 0.0f),
    .proxy_b = in->proxy,
    .transform = EK_PHYS2D_TRANSFORM_IDENTITY,
    .translation_b = in->translation,
    .max_fraction = in->max_fraction,
    .can_encroach = in->can_encroach,
  };
  return ek_phys2d_shape_cast(&ci, linear_slop);
}

ek_phys2d_cast_output_t ek_phys2d_cast_shape_poly(const ek_phys2d_shape_cast_input_t *in, const ek_phys2d_polygon_t *shape, f32 linear_slop) {
  if (!in || !shape || in->proxy.count == 0u || shape->count == 0u) return (ek_phys2d_cast_output_t){ 0 };
  ek_phys2d_shape_cast_pair_input_t ci = {
    .proxy_a = ek_phys2d_make_proxy(shape->vertices, shape->count, shape->radius),
    .proxy_b = in->proxy,
    .transform = EK_PHYS2D_TRANSFORM_IDENTITY,
    .translation_b = in->translation,
    .max_fraction = in->max_fraction,
    .can_encroach = in->can_encroach,
  };
  return ek_phys2d_shape_cast(&ci, linear_slop);
}

ek_phys2d_cast_output_t ek_phys2d_shape_ray_cast_local(const ek_phys2d_ray_input_t *in, const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 linear_slop) {
  ek_phys2d_ray_input_t local = {
    .origin = ek_phys2d_inv_xform_point(xf, in->origin),
    .translation = ek_phys2d_inv_rot_vec(xf.q, in->translation),
    .max_fraction = in->max_fraction,
  };
  ek_phys2d_cast_output_t out = { 0 };
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:        out = ek_phys2d_ray_cast_circle(&local, &s->circle); break;
    case EK_PHYS2D_SHAPE_CAPSULE:       out = ek_phys2d_ray_cast_capsule(&local, &s->capsule); break;
    case EK_PHYS2D_SHAPE_SEGMENT:       out = ek_phys2d_ray_cast_segment(&local, &s->segment, false); break;
    case EK_PHYS2D_SHAPE_POLYGON:       out = ek_phys2d_ray_cast_poly(&local, &s->polygon, linear_slop); break;
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: out = ek_phys2d_ray_cast_segment(&local, &s->chain_segment.segment, true); break;
    default: break;
  }
  if (out.hit) {
    out.point = ek_phys2d_xform_point(xf, out.point);
    out.normal = ek_phys2d_rot_vec(xf.q, out.normal);
  }
  return out;
}

// Box2D's b2ShapeCastShape: the cast proxy moves into the shape's frame; casts that start behind a chain segment miss.
ek_phys2d_cast_output_t ek_phys2d_shape_cast_local(const ek_phys2d_shape_cast_input_t *in, const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 linear_slop) {
  ek_phys2d_cast_output_t out = { 0 };
  if (in->proxy.count == 0u) return out;
  ek_phys2d_shape_cast_pair_input_t ci = { 0 };
  ci.proxy_b = in->proxy;
  for (u32 i = 0u; i < in->proxy.count; i++) ci.proxy_b.points[i] = ek_phys2d_inv_xform_point(xf, in->proxy.points[i]);
  ci.transform = EK_PHYS2D_TRANSFORM_IDENTITY;
  ci.translation_b = ek_phys2d_inv_rot_vec(xf.q, in->translation);
  ci.max_fraction = in->max_fraction;
  ci.can_encroach = in->can_encroach;
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:
    case EK_PHYS2D_SHAPE_CAPSULE:
    case EK_PHYS2D_SHAPE_POLYGON:
    case EK_PHYS2D_SHAPE_SEGMENT:
      ci.proxy_a = ek_phys2d_shape_make_proxy(s);
      break;
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
      ek_vec2_t centroid = ci.proxy_b.points[0];
      for (u32 i = 1u; i < ci.proxy_b.count; i++) centroid = ek_vec2_add(centroid, ci.proxy_b.points[i]);
      f32 inv = 1.0f / (f32)ci.proxy_b.count;
      centroid = (ek_vec2_t){ inv * centroid.x, inv * centroid.y };
      ek_phys2d_segment_t seg = s->chain_segment.segment;
      if (ek_phys2d_cross(ek_vec2_sub(centroid, seg.point1), ek_vec2_sub(seg.point2, seg.point1)) < 0.0f) return out;
      ci.proxy_a = ek_phys2d_shape_make_proxy(s);
      break;
    }
    default:
      return out;
  }
  out = ek_phys2d_shape_cast(&ci, linear_slop);
  out.point = ek_phys2d_xform_point(xf, out.point);
  out.normal = ek_phys2d_rot_vec(xf.q, out.normal);
  return out;
}

// Box2D's b2CollideMover, except that the point comes back in the frame of xf (Box2D leaves it in the shape's).
ek_phys2d_plane_result_t ek_phys2d_collide_mover_shape(const ek_phys2d_capsule_t *mover, const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 linear_slop) {
  (void)linear_slop;
  ek_phys2d_capsule_t m = {
    .center1 = ek_phys2d_inv_xform_point(xf, mover->center1),
    .center2 = ek_phys2d_inv_xform_point(xf, mover->center2),
    .radius = mover->radius,
  };
  ek_phys2d_distance_input_t di = { 0 };
  di.proxy_b = ek_phys2d_make_proxy(&m.center1, 2u, m.radius);
  di.xf_a = EK_PHYS2D_TRANSFORM_IDENTITY;
  di.xf_b = EK_PHYS2D_TRANSFORM_IDENTITY;
  di.use_radii = false;
  f32 total_r = m.radius;
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:
      di.proxy_a = ek_phys2d_make_proxy(&s->circle.center, 1u, 0.0f);
      total_r = m.radius + s->circle.radius;
      break;
    case EK_PHYS2D_SHAPE_CAPSULE:
      di.proxy_a = ek_phys2d_make_proxy(&s->capsule.center1, 2u, 0.0f);
      total_r = m.radius + s->capsule.radius;
      break;
    case EK_PHYS2D_SHAPE_POLYGON:
      di.proxy_a = ek_phys2d_make_proxy(s->polygon.vertices, s->polygon.count, s->polygon.radius);
      total_r = m.radius + s->polygon.radius;
      break;
    case EK_PHYS2D_SHAPE_SEGMENT:
      di.proxy_a = ek_phys2d_make_proxy(&s->segment.point1, 2u, 0.0f);
      break;
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
      ek_vec2_t centroid = ek_phys2d_lerp(m.center1, m.center2, 0.5f);
      ek_phys2d_segment_t seg = s->chain_segment.segment;
      if (ek_phys2d_cross(ek_vec2_sub(centroid, seg.point1), ek_vec2_sub(seg.point2, seg.point1)) < 0.0f) {
        return (ek_phys2d_plane_result_t){ 0 }; // behind the chain
      }
      di.proxy_a = ek_phys2d_make_proxy(&s->chain_segment.segment.point1, 2u, 0.0f);
      break;
    }
    default:
      return (ek_phys2d_plane_result_t){ 0 };
  }
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t dist = ek_phys2d_shape_distance(&di, &cache);
  if (dist.distance > total_r) return (ek_phys2d_plane_result_t){ 0 };
  return (ek_phys2d_plane_result_t){
    .plane = { .normal = ek_phys2d_rot_vec(xf.q, dist.normal), .offset = total_r - dist.distance },
    .point = ek_phys2d_xform_point(xf, dist.point_a),
    .hit = true,
  };
}
