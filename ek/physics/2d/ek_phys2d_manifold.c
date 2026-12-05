// 2D Pairwise Contact Manifolds (all 12 shape pairs):
// Circle, Capsule, Segment, Polygon (origin-shifted SAT + SSE2 4-face fast path + clip +
// speculative vertex-vertex fallback), and ChainSegment (ghost-vertex Gauss map skip/admit/snap).
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

static ek_phys2d_manifold_t ek_phys2d_local_to_world_manifold(const ek_phys2d_local_manifold_t *lm, ek_phys2d_transform_t xfa, ek_phys2d_transform_t xfb) {
  ek_phys2d_manifold_t m = { 0 };
  if (lm->point_count == 0u) return m;
  m.normal = ek_phys2d_rot_vec(xfa.q, lm->normal);
  m.point_count = lm->point_count;
  for (u32 i = 0u; i < lm->point_count; i++) {
    ek_vec2_t wp = ek_phys2d_xform_point(xfa, lm->points[i].point);
    m.points[i].point = wp;
    m.points[i].anchor_a = ek_vec2_sub(wp, xfa.p);
    m.points[i].anchor_b = ek_vec2_sub(wp, xfb.p);
    m.points[i].separation = lm->points[i].separation;
    m.points[i].id = lm->points[i].id;
  }
  return m;
}

static ek_phys2d_polygon_t ek_phys2d_make_capsule_poly(ek_vec2_t p1, ek_vec2_t p2, f32 radius) {
  ek_phys2d_polygon_t p = { 0 };
  p.vertices[0] = p1;
  p.vertices[1] = p2;
  p.centroid = ek_phys2d_lerp(p1, p2, 0.5f);
  ek_vec2_t d = ek_vec2_sub(p2, p1);
  ek_vec2_t axis = ek_phys2d_normalize(d);
  ek_vec2_t n = ek_phys2d_right_perp(axis);
  p.normals[0] = n;
  p.normals[1] = (ek_vec2_t){ -n.x, -n.y };
  p.count = 2u;
  p.radius = radius;
  return p;
}

// ---------------------------------------------------------------------------
// 1. Circle - Circle

static ek_phys2d_local_manifold_t ek_phys2d_collide_circles_local(const ek_phys2d_circle_t *a, const ek_phys2d_circle_t *b,
                                                          ek_phys2d_transform_t xf, f32 spec_dist) {
  ek_phys2d_local_manifold_t m = { 0 };
  ek_vec2_t pa = a->center;
  ek_vec2_t pb = ek_phys2d_xform_point(xf, b->center);

  f32 dist = 0.0f;
  ek_vec2_t normal = ek_phys2d_len_and_norm(&dist, ek_vec2_sub(pb, pa));
  f32 sep = dist - a->radius - b->radius;
  if (sep > spec_dist) return m;

  ek_vec2_t ca = ek_phys2d_mul_add(pa, a->radius, normal);
  ek_vec2_t cb = ek_phys2d_mul_sub(pb, b->radius, normal);
  m.normal = normal;
  m.points[0].point = ek_phys2d_lerp(ca, cb, 0.5f);
  m.points[0].separation = sep;
  m.points[0].id = 0u;
  m.point_count = 1u;
  return m;
}

// ---------------------------------------------------------------------------
// 2. Capsule - Circle

static ek_phys2d_local_manifold_t ek_phys2d_collide_capsule_circle_local(const ek_phys2d_capsule_t *a, const ek_phys2d_circle_t *b,
                                                                 ek_phys2d_transform_t xf, f32 spec_dist) {
  ek_phys2d_local_manifold_t m = { 0 };
  ek_vec2_t pb = ek_phys2d_xform_point(xf, b->center);
  ek_vec2_t p1 = a->center1, p2 = a->center2;
  ek_vec2_t e = ek_vec2_sub(p2, p1);

  ek_vec2_t pa;
  f32 s1 = ek_vec2_dot(ek_vec2_sub(pb, p1), e);
  f32 s2 = ek_vec2_dot(ek_vec2_sub(p2, pb), e);
  if (s1 < 0.0f) {
    pa = p1;
  } else if (s2 < 0.0f) {
    pa = p2;
  } else {
    f32 ee = ek_vec2_dot(e, e);
    pa = ee > 0.0f ? ek_phys2d_mul_add(p1, s1 / ee, e) : p1;
  }

  f32 dist = 0.0f;
  ek_vec2_t normal = ek_phys2d_len_and_norm(&dist, ek_vec2_sub(pb, pa));
  f32 sep = dist - a->radius - b->radius;
  if (sep > spec_dist) return m;

  ek_vec2_t ca = ek_phys2d_mul_add(pa, a->radius, normal);
  ek_vec2_t cb = ek_phys2d_mul_sub(pb, b->radius, normal);
  m.normal = normal;
  m.points[0].point = ek_phys2d_lerp(ca, cb, 0.5f);
  m.points[0].separation = sep;
  m.points[0].id = 0u;
  m.point_count = 1u;
  return m;
}

// ---------------------------------------------------------------------------
// 3. Polygon - Circle

static ek_phys2d_local_manifold_t ek_phys2d_collide_poly_circle_local(const ek_phys2d_polygon_t *a, const ek_phys2d_circle_t *b,
                                                              ek_phys2d_transform_t xf, f32 spec_dist) {
  ek_phys2d_local_manifold_t m = { 0 };
  ek_vec2_t center = ek_phys2d_xform_point(xf, b->center);
  f32 ra = a->radius, rb = b->radius;
  f32 radius = ra + rb;

  u32 normal_idx = 0u;
  f32 sep = -FLT_MAX;
  for (u32 i = 0u; i < a->count; i++) {
    f32 s = ek_vec2_dot(a->normals[i], ek_vec2_sub(center, a->vertices[i]));
    if (s > sep) {
      sep = s;
      normal_idx = i;
    }
  }
  if (sep > radius + spec_dist) return m;

  u32 i1 = normal_idx;
  u32 i2 = i1 + 1u < a->count ? i1 + 1u : 0u;
  ek_vec2_t v1 = a->vertices[i1], v2 = a->vertices[i2];

  f32 u1 = ek_vec2_dot(ek_vec2_sub(center, v1), ek_vec2_sub(v2, v1));
  f32 u2 = ek_vec2_dot(ek_vec2_sub(center, v2), ek_vec2_sub(v1, v2));

  if (u1 < 0.0f && sep > FLT_EPSILON) {
    ek_vec2_t normal = ek_phys2d_normalize(ek_vec2_sub(center, v1));
    sep = ek_vec2_dot(ek_vec2_sub(center, v1), normal);
    if (sep > radius + spec_dist) return m;
    ek_vec2_t ca = ek_phys2d_mul_add(v1, ra, normal);
    ek_vec2_t cb = ek_phys2d_mul_sub(center, rb, normal);
    m.normal = normal;
    m.points[0].point = ek_phys2d_lerp(ca, cb, 0.5f);
    m.points[0].separation = ek_vec2_dot(ek_vec2_sub(cb, ca), normal);
    m.points[0].id = 0u;
    m.point_count = 1u;
  } else if (u2 < 0.0f && sep > FLT_EPSILON) {
    ek_vec2_t normal = ek_phys2d_normalize(ek_vec2_sub(center, v2));
    sep = ek_vec2_dot(ek_vec2_sub(center, v2), normal);
    if (sep > radius + spec_dist) return m;
    ek_vec2_t ca = ek_phys2d_mul_add(v2, ra, normal);
    ek_vec2_t cb = ek_phys2d_mul_sub(center, rb, normal);
    m.normal = normal;
    m.points[0].point = ek_phys2d_lerp(ca, cb, 0.5f);
    m.points[0].separation = ek_vec2_dot(ek_vec2_sub(cb, ca), normal);
    m.points[0].id = 0u;
    m.point_count = 1u;
  } else {
    ek_vec2_t normal = a->normals[normal_idx];
    m.normal = normal;
    ek_vec2_t ca = ek_phys2d_mul_add(center, ra - ek_vec2_dot(ek_vec2_sub(center, v1), normal), normal);
    ek_vec2_t cb = ek_phys2d_mul_sub(center, rb, normal);
    m.points[0].point = ek_phys2d_lerp(ca, cb, 0.5f);
    m.points[0].separation = sep - radius;
    m.points[0].id = 0u;
    m.point_count = 1u;
  }
  return m;
}

// ---------------------------------------------------------------------------
// 4. Capsule - Capsule

static ek_phys2d_local_manifold_t ek_phys2d_collide_capsules_local(const ek_phys2d_capsule_t *a, const ek_phys2d_capsule_t *b,
                                                           ek_phys2d_transform_t xf, f32 spec_dist, f32 linear_slop) {
  ek_vec2_t origin = a->center1;
  ek_phys2d_transform_t xfs = { ek_vec2_sub(xf.p, origin), xf.q };

  ek_vec2_t p1 = { 0.0f, 0.0f };
  ek_vec2_t q1 = ek_vec2_sub(a->center2, origin);
  ek_vec2_t p2 = ek_phys2d_xform_point(xfs, b->center1);
  ek_vec2_t q2 = ek_phys2d_xform_point(xfs, b->center2);

  ek_vec2_t d1 = ek_vec2_sub(q1, p1);
  ek_vec2_t d2 = ek_vec2_sub(q2, p2);
  f32 dd1 = ek_vec2_dot(d1, d1);
  f32 dd2 = ek_vec2_dot(d2, d2);
  const f32 eps_sq = FLT_EPSILON * FLT_EPSILON;

  if (dd1 <= eps_sq) {
    ek_phys2d_circle_t ca = { a->center1, a->radius };
    ek_phys2d_local_manifold_t m = ek_phys2d_collide_capsule_circle_local(b, &ca, ek_phys2d_xform_inv_mul(xf, EK_PHYS2D_TRANSFORM_IDENTITY), spec_dist);
    if (m.point_count > 0u) {
      m.normal = ek_phys2d_rot_vec(xf.q, (ek_vec2_t){ -m.normal.x, -m.normal.y });
      m.points[0].point = ek_phys2d_xform_point(xf, m.points[0].point);
    }
    return m;
  }
  if (dd2 <= eps_sq) {
    ek_phys2d_circle_t cb = { b->center1, b->radius };
    return ek_phys2d_collide_capsule_circle_local(a, &cb, xf, spec_dist);
  }

  ek_vec2_t r = ek_vec2_sub(p1, p2);
  f32 rd1 = ek_vec2_dot(r, d1);
  f32 rd2 = ek_vec2_dot(r, d2);
  f32 d12 = ek_vec2_dot(d1, d2);
  f32 denom = dd1 * dd2 - d12 * d12;

  f32 f1 = 0.0f;
  if (denom != 0.0f) f1 = ek_phys_clampf((d12 * rd2 - rd1 * dd2) / denom, 0.0f, 1.0f);
  f32 f2 = (d12 * f1 + rd2) / dd2;
  if (f2 < 0.0f) {
    f2 = 0.0f;
    f1 = ek_phys_clampf(-rd1 / dd1, 0.0f, 1.0f);
  } else if (f2 > 1.0f) {
    f2 = 1.0f;
    f1 = ek_phys_clampf((d12 - rd1) / dd1, 0.0f, 1.0f);
  }

  ek_vec2_t closest1 = ek_phys2d_mul_add(p1, f1, d1);
  ek_vec2_t closest2 = ek_phys2d_mul_add(p2, f2, d2);
  f32 dist_sq = ek_phys2d_dist_sq(closest1, closest2);

  ek_phys2d_local_manifold_t m = { 0 };
  f32 ra = a->radius, rb = b->radius;
  f32 radius = ra + rb;
  f32 max_dist = radius + spec_dist;
  if (dist_sq > max_dist * max_dist) return m;

  f32 dist = ek_sqrtf(dist_sq);
  f32 len1 = 0.0f, len2 = 0.0f;
  ek_vec2_t u1 = ek_phys2d_len_and_norm(&len1, d1);
  ek_vec2_t u2 = ek_phys2d_len_and_norm(&len2, d2);

  f32 fp2 = ek_vec2_dot(ek_vec2_sub(p2, p1), u1);
  f32 fq2 = ek_vec2_dot(ek_vec2_sub(q2, p1), u1);
  bool outside_a = (fp2 <= 0.0f && fq2 <= 0.0f) || (fp2 >= len1 && fq2 >= len1);

  f32 fp1 = ek_vec2_dot(ek_vec2_sub(p1, p2), u2);
  f32 fq1 = ek_vec2_dot(ek_vec2_sub(q1, p2), u2);
  bool outside_b = (fp1 <= 0.0f && fq1 <= 0.0f) || (fp1 >= len2 && fq1 >= len2);

  if (!outside_a && !outside_b) {
    ek_vec2_t normal_a = ek_phys2d_left_perp(u1);
    f32 ss1 = ek_vec2_dot(ek_vec2_sub(p2, p1), normal_a);
    f32 ss2 = ek_vec2_dot(ek_vec2_sub(q2, p1), normal_a);
    f32 s1p = ss1 < ss2 ? ss1 : ss2;
    f32 s1n = -ss1 < -ss2 ? -ss1 : -ss2;
    f32 sep_a;
    if (s1p > s1n) {
      sep_a = s1p;
    } else {
      sep_a = s1n;
      normal_a = (ek_vec2_t){ -normal_a.x, -normal_a.y };
    }

    ek_vec2_t normal_b = ek_phys2d_left_perp(u2);
    f32 tt1 = ek_vec2_dot(ek_vec2_sub(p1, p2), normal_b);
    f32 tt2 = ek_vec2_dot(ek_vec2_sub(q1, p2), normal_b);
    f32 t1p = tt1 < tt2 ? tt1 : tt2;
    f32 t1n = -tt1 < -tt2 ? -tt1 : -tt2;
    f32 sep_b;
    if (t1p > t1n) {
      sep_b = t1p;
    } else {
      sep_b = t1n;
      normal_b = (ek_vec2_t){ -normal_b.x, -normal_b.y };
    }

    if (sep_a + 0.1f * linear_slop >= sep_b) {
      m.normal = normal_a;
      ek_vec2_t cp = p2, cq = q2;
      if (fp2 < 0.0f && fq2 > 0.0f) cp = ek_phys2d_lerp(p2, q2, -fp2 / (fq2 - fp2));
      else if (fq2 < 0.0f && fp2 > 0.0f) cq = ek_phys2d_lerp(q2, p2, -fq2 / (fp2 - fq2));
      if (fp2 > len1 && fq2 < len1) cp = ek_phys2d_lerp(p2, q2, (fp2 - len1) / (fp2 - fq2));
      else if (fq2 > len1 && fp2 < len1) cq = ek_phys2d_lerp(q2, p2, (fq2 - len1) / (fq2 - fp2));

      f32 sp = ek_vec2_dot(ek_vec2_sub(cp, p1), normal_a);
      f32 sq = ek_vec2_dot(ek_vec2_sub(cq, p1), normal_a);
      if (sp <= dist + linear_slop || sq <= dist + linear_slop) {
        m.points[0].point = ek_phys2d_mul_add(cp, 0.5f * (ra - rb - sp), normal_a);
        m.points[0].separation = sp - radius;
        m.points[0].id = EK_PHYS2D_MAKE_ID(0, 0);
        m.points[1].point = ek_phys2d_mul_add(cq, 0.5f * (ra - rb - sq), normal_a);
        m.points[1].separation = sq - radius;
        m.points[1].id = EK_PHYS2D_MAKE_ID(0, 1);
        m.point_count = 2u;
      }
    } else {
      m.normal = (ek_vec2_t){ -normal_b.x, -normal_b.y };
      ek_vec2_t cp = p1, cq = q1;
      if (fp1 < 0.0f && fq1 > 0.0f) cp = ek_phys2d_lerp(p1, q1, -fp1 / (fq1 - fp1));
      else if (fq1 < 0.0f && fp1 > 0.0f) cq = ek_phys2d_lerp(q1, p1, -fq1 / (fp1 - fq1));
      if (fp1 > len2 && fq1 < len2) cp = ek_phys2d_lerp(p1, q1, (fp1 - len2) / (fp1 - fq1));
      else if (fq1 > len2 && fp1 < len2) cq = ek_phys2d_lerp(q1, p1, (fq1 - len2) / (fq1 - fp1));

      f32 sp = ek_vec2_dot(ek_vec2_sub(cp, p2), normal_b);
      f32 sq = ek_vec2_dot(ek_vec2_sub(cq, p2), normal_b);
      if (sp <= dist + linear_slop || sq <= dist + linear_slop) {
        m.points[0].point = ek_phys2d_mul_add(cp, 0.5f * (rb - ra - sp), normal_b);
        m.points[0].separation = sp - radius;
        m.points[0].id = EK_PHYS2D_MAKE_ID(0, 0);
        m.points[1].point = ek_phys2d_mul_add(cq, 0.5f * (rb - ra - sq), normal_b);
        m.points[1].separation = sq - radius;
        m.points[1].id = EK_PHYS2D_MAKE_ID(1, 0);
        m.point_count = 2u;
      }
    }
  }

  if (m.point_count == 0u) {
    ek_vec2_t normal = ek_vec2_sub(closest2, closest1);
    if (ek_vec2_dot(normal, normal) > eps_sq) normal = ek_phys2d_normalize(normal);
    else normal = ek_phys2d_left_perp(u1);
    ek_vec2_t c1 = ek_phys2d_mul_add(closest1, ra, normal);
    ek_vec2_t c2 = ek_phys2d_mul_sub(closest2, rb, normal);
    u32 i1 = f1 == 0.0f ? 0u : 1u;
    u32 i2 = f2 == 0.0f ? 0u : 1u;
    m.normal = normal;
    m.points[0].point = ek_phys2d_lerp(c1, c2, 0.5f);
    m.points[0].separation = dist - radius;
    m.points[0].id = EK_PHYS2D_MAKE_ID(i1, i2);
    m.point_count = 1u;
  }

  for (u32 i = 0u; i < m.point_count; i++) {
    m.points[i].point = ek_vec2_add(m.points[i].point, origin);
  }
  return m;
}

// ---------------------------------------------------------------------------
// 5. Polygon - Polygon (Origin-shifted SAT + SSE2 4-face fast path + clip + vertex fallback)

static ek_phys2d_local_manifold_t ek_phys2d_clip_polygons(const ek_phys2d_polygon_t *poly_a, const ek_phys2d_polygon_t *poly_b,
                                                  u32 edge_a, u32 edge_b, bool flip) {
  ek_phys2d_local_manifold_t m = { 0 };
  const ek_phys2d_polygon_t *p1, *p2;
  u32 i11, i12, i21, i22;
  if (flip) {
    p1 = poly_b; p2 = poly_a;
    i11 = edge_b; i12 = edge_b + 1u < poly_b->count ? edge_b + 1u : 0u;
    i21 = edge_a; i22 = edge_a + 1u < poly_a->count ? edge_a + 1u : 0u;
  } else {
    p1 = poly_a; p2 = poly_b;
    i11 = edge_a; i12 = edge_a + 1u < poly_a->count ? edge_a + 1u : 0u;
    i21 = edge_b; i22 = edge_b + 1u < poly_b->count ? edge_b + 1u : 0u;
  }

  ek_vec2_t normal = p1->normals[i11];
  ek_vec2_t v11 = p1->vertices[i11], v12 = p1->vertices[i12];
  ek_vec2_t v21 = p2->vertices[i21], v22 = p2->vertices[i22];
  ek_vec2_t tangent = ek_phys2d_cross_sv(1.0f, normal);

  f32 lower1 = 0.0f;
  f32 upper1 = ek_vec2_dot(ek_vec2_sub(v12, v11), tangent);
  f32 upper2 = ek_vec2_dot(ek_vec2_sub(v21, v11), tangent);
  f32 lower2 = ek_vec2_dot(ek_vec2_sub(v22, v11), tangent);
  if (upper2 < lower1 || upper1 < lower2) return m;

  ek_vec2_t v_lo = (lower2 < lower1 && upper2 - lower2 > FLT_EPSILON)
                     ? ek_phys2d_lerp(v22, v21, (lower1 - lower2) / (upper2 - lower2))
                     : v22;
  ek_vec2_t v_hi = (upper2 > upper1 && upper2 - lower2 > FLT_EPSILON)
                     ? ek_phys2d_lerp(v22, v21, (upper1 - lower2) / (upper2 - lower2))
                     : v21;

  f32 sep_lo = ek_vec2_dot(ek_vec2_sub(v_lo, v11), normal);
  f32 sep_hi = ek_vec2_dot(ek_vec2_sub(v_hi, v11), normal);
  f32 r1 = p1->radius, r2 = p2->radius;
  f32 radius = r1 + r2;

  v_lo = ek_phys2d_mul_add(v_lo, 0.5f * (r1 - r2 - sep_lo), normal);
  v_hi = ek_phys2d_mul_add(v_hi, 0.5f * (r1 - r2 - sep_hi), normal);

  if (!flip) {
    m.normal = normal;
    m.points[0].point = v_lo;
    m.points[0].separation = sep_lo - radius;
    m.points[0].id = EK_PHYS2D_MAKE_ID(i11, i22);
    m.points[1].point = v_hi;
    m.points[1].separation = sep_hi - radius;
    m.points[1].id = EK_PHYS2D_MAKE_ID(i12, i21);
  } else {
    m.normal = (ek_vec2_t){ -normal.x, -normal.y };
    m.points[0].point = v_hi;
    m.points[0].separation = sep_hi - radius;
    m.points[0].id = EK_PHYS2D_MAKE_ID(i21, i12);
    m.points[1].point = v_lo;
    m.points[1].separation = sep_lo - radius;
    m.points[1].id = EK_PHYS2D_MAKE_ID(i22, i11);
  }
  m.point_count = 2u;
  return m;
}

static f32 ek_phys2d_find_max_sep(u32 *edge_idx, const ek_phys2d_polygon_t *p1, const ek_phys2d_polygon_t *p2) {
  u32 count1 = p1->count;
  u32 count2 = p2->count;
  const ek_vec2_t *n1s = p1->normals;
  const ek_vec2_t *v1s = p1->vertices;
  const ek_vec2_t *v2s = p2->vertices;

#if defined(EK_PHYS_SIMD_SSE2)
  if (count1 <= 4u) {
    __m128 na = _mm_loadu_ps(&n1s[0].x);
    __m128 nb = _mm_loadu_ps(&n1s[2].x);
    __m128 va = _mm_loadu_ps(&v1s[0].x);
    __m128 vb = _mm_loadu_ps(&v1s[2].x);

    __m128 nx = _mm_shuffle_ps(na, nb, _MM_SHUFFLE(2, 0, 2, 0));
    __m128 ny = _mm_shuffle_ps(na, nb, _MM_SHUFFLE(3, 1, 3, 1));
    __m128 px = _mm_shuffle_ps(va, vb, _MM_SHUFFLE(2, 0, 2, 0));
    __m128 py = _mm_shuffle_ps(va, vb, _MM_SHUFFLE(3, 1, 3, 1));

    __m128 s = _mm_set1_ps(FLT_MAX);
    for (u32 j = 0u; j < count2; j++) {
      __m128 qx = _mm_set1_ps(v2s[j].x);
      __m128 qy = _mm_set1_ps(v2s[j].y);
      __m128 sj = _mm_add_ps(_mm_mul_ps(nx, _mm_sub_ps(qx, px)), _mm_mul_ps(ny, _mm_sub_ps(qy, py)));
      s = _mm_min_ps(s, sj);
    }

    __m128 valid = _mm_castsi128_ps(_mm_cmplt_epi32(_mm_setr_epi32(0, 1, 2, 3), _mm_set1_epi32((s32)count1)));
    s = _mm_or_ps(_mm_and_ps(valid, s), _mm_andnot_ps(valid, _mm_set1_ps(-FLT_MAX)));

    __m128 mx = _mm_max_ps(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(1, 0, 3, 2)));
    mx = _mm_max_ps(mx, _mm_shuffle_ps(mx, mx, _MM_SHUFFLE(2, 3, 0, 1)));
    s32 bits = _mm_movemask_ps(_mm_cmpeq_ps(s, mx));
    u32 idx = 0u;
    while ((bits & 1) == 0 && idx < 3u) {
      bits >>= 1;
      idx++;
    }
    *edge_idx = idx;
    return _mm_cvtss_f32(mx);
  }
#endif

  u32 best_idx = 0u;
  f32 max_sep = -FLT_MAX;
  for (u32 i = 0u; i < count1; i++) {
    ek_vec2_t n = n1s[i], v1 = v1s[i];
    f32 si = FLT_MAX;
    for (u32 j = 0u; j < count2; j++) {
      f32 sij = ek_vec2_dot(n, ek_vec2_sub(v2s[j], v1));
      if (sij < si) si = sij;
    }
    if (si > max_sep) {
      max_sep = si;
      best_idx = i;
    }
  }
  *edge_idx = best_idx;
  return max_sep;
}

static ek_phys2d_local_manifold_t ek_phys2d_collide_polys_local(const ek_phys2d_polygon_t *a, const ek_phys2d_polygon_t *b,
                                                        ek_phys2d_transform_t xf, f32 spec_dist, f32 linear_slop) {
  ek_vec2_t origin = a->vertices[0];
  ek_phys2d_transform_t xfs = { ek_vec2_sub(xf.p, origin), xf.q };

  ek_phys2d_polygon_t la = { 0 };
  la.count = a->count;
  la.radius = a->radius;
  la.vertices[0] = (ek_vec2_t){ 0.0f, 0.0f };
  la.normals[0] = a->normals[0];
  for (u32 i = 1u; i < la.count; i++) {
    la.vertices[i] = ek_vec2_sub(a->vertices[i], origin);
    la.normals[i] = a->normals[i];
  }

  ek_phys2d_polygon_t lb = { 0 };
  lb.count = b->count;
  lb.radius = b->radius;
  for (u32 i = 0u; i < lb.count; i++) {
    lb.vertices[i] = ek_phys2d_xform_point(xfs, b->vertices[i]);
    lb.normals[i] = ek_phys2d_rot_vec(xfs.q, b->normals[i]);
  }

  f32 radius = la.radius + lb.radius;
  u32 edge_a = 0u, edge_b = 0u;
  f32 sep_a = ek_phys2d_find_max_sep(&edge_a, &la, &lb);
  if (sep_a > spec_dist + radius) return (ek_phys2d_local_manifold_t){ 0 };

  f32 sep_b = ek_phys2d_find_max_sep(&edge_b, &lb, &la);
  if (sep_b > spec_dist + radius) return (ek_phys2d_local_manifold_t){ 0 };

  bool flip;
  if (sep_a >= sep_b) {
    flip = false;
    ek_vec2_t dir = la.normals[edge_a];
    edge_b = 0u;
    f32 min_dot = FLT_MAX;
    for (u32 i = 0u; i < lb.count; i++) {
      f32 d = ek_vec2_dot(dir, lb.normals[i]);
      if (d < min_dot) { min_dot = d; edge_b = i; }
    }
  } else {
    flip = true;
    ek_vec2_t dir = lb.normals[edge_b];
    edge_a = 0u;
    f32 min_dot = FLT_MAX;
    for (u32 i = 0u; i < la.count; i++) {
      f32 d = ek_vec2_dot(dir, la.normals[i]);
      if (d < min_dot) { min_dot = d; edge_a = i; }
    }
  }

  ek_phys2d_local_manifold_t m = { 0 };
  if (sep_a > 0.1f * linear_slop || sep_b > 0.1f * linear_slop) {
    u32 i11 = edge_a, i12 = edge_a + 1u < la.count ? edge_a + 1u : 0u;
    u32 i21 = edge_b, i22 = edge_b + 1u < lb.count ? edge_b + 1u : 0u;
    ek_vec2_t v11 = la.vertices[i11], v12 = la.vertices[i12];
    ek_vec2_t v21 = lb.vertices[i21], v22 = lb.vertices[i22];

    ek_phys2d_segment_dist_t res = ek_phys2d_segment_distance(v11, v12, v21, v22);
    f32 dist = ek_sqrtf(res.distance_sq);
    f32 sep = dist - radius;
    if (sep > spec_dist) return m;

    m = ek_phys2d_clip_polygons(&la, &lb, edge_a, edge_b, flip);
    f32 min_sep = FLT_MAX;
    for (u32 i = 0u; i < m.point_count; i++) {
      if (m.points[i].separation < min_sep) min_sep = m.points[i].separation;
    }

    if (sep + 0.1f * linear_slop < min_sep && dist > 0.0f) {
      bool v1_end = (res.fraction1 == 0.0f || res.fraction1 == 1.0f);
      bool v2_end = (res.fraction2 == 0.0f || res.fraction2 == 1.0f);
      if (v1_end && v2_end) {
        u32 ia = res.fraction1 == 0.0f ? i11 : i12;
        u32 ib = res.fraction2 == 0.0f ? i21 : i22;
        ek_vec2_t va = res.fraction1 == 0.0f ? v11 : v12;
        ek_vec2_t vb = res.fraction2 == 0.0f ? v21 : v22;
        f32 inv_d = 1.0f / dist;
        ek_vec2_t normal = { (vb.x - va.x) * inv_d, (vb.y - va.y) * inv_d };
        ek_vec2_t c1 = ek_phys2d_mul_add(va, la.radius, normal);
        ek_vec2_t c2 = ek_phys2d_mul_sub(vb, lb.radius, normal);
        m.normal = normal;
        m.points[0].point = ek_phys2d_lerp(c1, c2, 0.5f);
        m.points[0].separation = sep;
        m.points[0].id = EK_PHYS2D_MAKE_ID(ia, ib);
        m.point_count = 1u;
      }
    }
  } else {
    m = ek_phys2d_clip_polygons(&la, &lb, edge_a, edge_b, flip);
  }

  for (u32 i = 0u; i < m.point_count; i++) {
    m.points[i].point = ek_vec2_add(m.points[i].point, origin);
  }
  return m;
}

// ---------------------------------------------------------------------------
// 6. ChainSegment - Circle & ChainSegment - Polygon (Gauss-map ghost-collision filter)

static ek_phys2d_local_manifold_t ek_phys2d_collide_chain_circle_local(const ek_phys2d_chain_segment_t *a, const ek_phys2d_circle_t *b,
                                                               ek_phys2d_transform_t xf, f32 spec_dist) {
  ek_phys2d_local_manifold_t m = { 0 };
  ek_vec2_t pb = ek_phys2d_xform_point(xf, b->center);
  ek_vec2_t p1 = a->segment.point1, p2 = a->segment.point2;
  ek_vec2_t e = ek_vec2_sub(p2, p1);

  if (ek_vec2_dot(ek_phys2d_right_perp(e), ek_vec2_sub(pb, p1)) < 0.0f) return m;

  f32 u = ek_vec2_dot(e, ek_vec2_sub(p2, pb));
  f32 v = ek_vec2_dot(e, ek_vec2_sub(pb, p1));
  ek_vec2_t pa;
  if (v <= 0.0f) {
    ek_vec2_t prev_edge = ek_vec2_sub(p1, a->ghost1);
    if (ek_vec2_dot(prev_edge, ek_vec2_sub(pb, p1)) <= 0.0f) return m;
    pa = p1;
  } else if (u <= 0.0f) {
    ek_vec2_t next_edge = ek_vec2_sub(a->ghost2, p2);
    if (ek_vec2_dot(next_edge, ek_vec2_sub(pb, p2)) > 0.0f) return m;
    pa = p2;
  } else {
    f32 ee = ek_vec2_dot(e, e);
    pa = (ek_vec2_t){ u * p1.x + v * p2.x, u * p1.y + v * p2.y };
    pa = ee > 0.0f ? ek_vec2_scale(pa, 1.0f / ee) : p1;
  }

  f32 dist = 0.0f;
  ek_vec2_t normal = ek_phys2d_len_and_norm(&dist, ek_vec2_sub(pb, pa));
  f32 sep = dist - b->radius;
  if (sep > spec_dist) return m;

  ek_vec2_t cb = ek_phys2d_mul_sub(pb, b->radius, normal);
  m.normal = normal;
  m.points[0].point = ek_phys2d_lerp(pa, cb, 0.5f);
  m.points[0].separation = sep;
  m.points[0].id = 0u;
  m.point_count = 1u;
  return m;
}

static ek_phys2d_local_manifold_t ek_phys2d_clip_segments(ek_vec2_t a1, ek_vec2_t a2, ek_vec2_t b1, ek_vec2_t b2,
                                                  ek_vec2_t normal, f32 ra, f32 rb, u16 id1, u16 id2) {
  ek_phys2d_local_manifold_t m = { 0 };
  ek_vec2_t tangent = ek_phys2d_left_perp(normal);

  f32 lower1 = 0.0f;
  f32 upper1 = ek_vec2_dot(ek_vec2_sub(a2, a1), tangent);
  f32 upper2 = ek_vec2_dot(ek_vec2_sub(b1, a1), tangent);
  f32 lower2 = ek_vec2_dot(ek_vec2_sub(b2, a1), tangent);
  if (upper2 < lower1 || upper1 < lower2) return m;

  ek_vec2_t v_lo = (lower2 < lower1 && upper2 - lower2 > FLT_EPSILON)
                     ? ek_phys2d_lerp(b2, b1, (lower1 - lower2) / (upper2 - lower2))
                     : b2;
  ek_vec2_t v_hi = (upper2 > upper1 && upper2 - lower2 > FLT_EPSILON)
                     ? ek_phys2d_lerp(b2, b1, (upper1 - lower2) / (upper2 - lower2))
                     : b1;

  f32 sep_lo = ek_vec2_dot(ek_vec2_sub(v_lo, a1), normal);
  f32 sep_hi = ek_vec2_dot(ek_vec2_sub(v_hi, a1), normal);
  v_lo = ek_phys2d_mul_add(v_lo, 0.5f * (ra - rb - sep_lo), normal);
  v_hi = ek_phys2d_mul_add(v_hi, 0.5f * (ra - rb - sep_hi), normal);

  f32 radius = ra + rb;
  m.normal = normal;
  m.points[0].point = v_lo;
  m.points[0].separation = sep_lo - radius;
  m.points[0].id = id1;
  m.points[1].point = v_hi;
  m.points[1].separation = sep_hi - radius;
  m.points[1].id = id2;
  m.point_count = 2u;
  return m;
}

typedef enum { EK_PHYS2D_NORMAL_SKIP = 0, EK_PHYS2D_NORMAL_ADMIT, EK_PHYS2D_NORMAL_SNAP } ek_phys2d_normal_type_t;

typedef struct {
  ek_vec2_t edge1, normal0, normal2;
  bool convex1, convex2;
} ek_phys2d_chain_params_t;

static ek_phys2d_normal_type_t ek_phys2d_classify_normal(ek_phys2d_chain_params_t p, ek_vec2_t normal) {
  const f32 sin_tol = 0.01f;
  if (ek_vec2_dot(normal, p.edge1) <= 0.0f) {
    if (p.convex1) return ek_phys2d_cross(normal, p.normal0) > sin_tol ? EK_PHYS2D_NORMAL_SKIP : EK_PHYS2D_NORMAL_ADMIT;
    return EK_PHYS2D_NORMAL_SNAP;
  }
  if (p.convex2) return ek_phys2d_cross(p.normal2, normal) > sin_tol ? EK_PHYS2D_NORMAL_SKIP : EK_PHYS2D_NORMAL_ADMIT;
  return EK_PHYS2D_NORMAL_SNAP;
}

static ek_phys2d_local_manifold_t ek_phys2d_collide_chain_poly_local(const ek_phys2d_chain_segment_t *a, const ek_phys2d_polygon_t *b,
                                                             ek_phys2d_transform_t xf, ek_phys2d_simplex_cache_t *cache,
                                                             f32 spec_dist, f32 linear_slop) {
  ek_phys2d_local_manifold_t m = { 0 };
  ek_vec2_t centroid_b = ek_phys2d_xform_point(xf, b->centroid);
  f32 rb = b->radius;

  ek_vec2_t p1 = a->segment.point1, p2 = a->segment.point2;
  ek_vec2_t edge1 = ek_phys2d_normalize(ek_vec2_sub(p2, p1));

  const f32 convex_tol = 0.01f;
  ek_vec2_t edge0 = ek_phys2d_normalize(ek_vec2_sub(p1, a->ghost1));
  ek_vec2_t edge2 = ek_phys2d_normalize(ek_vec2_sub(a->ghost2, p2));

  ek_phys2d_chain_params_t sp = {
    .edge1 = edge1,
    .normal0 = ek_phys2d_right_perp(edge0),
    .normal2 = ek_phys2d_right_perp(edge2),
    .convex1 = ek_phys2d_cross(edge0, edge1) >= convex_tol,
    .convex2 = ek_phys2d_cross(edge1, edge2) >= convex_tol,
  };

  ek_vec2_t normal1 = ek_phys2d_right_perp(edge1);
  bool behind1 = ek_vec2_dot(normal1, ek_vec2_sub(centroid_b, p1)) < 0.0f;
  bool behind0 = !sp.convex1 || ek_vec2_dot(sp.normal0, ek_vec2_sub(centroid_b, p1)) < 0.0f;
  bool behind2 = !sp.convex2 || ek_vec2_dot(sp.normal2, ek_vec2_sub(centroid_b, p2)) < 0.0f;
  if (behind1 && behind0 && behind2) return m;

  u32 count = b->count;
  ek_vec2_t verts[EK_PHYS2D_MAX_POLY_VERTS];
  ek_vec2_t norms[EK_PHYS2D_MAX_POLY_VERTS];
  for (u32 i = 0u; i < count; i++) {
    verts[i] = ek_phys2d_xform_point(xf, b->vertices[i]);
    norms[i] = ek_phys2d_rot_vec(xf.q, b->normals[i]);
  }

  ek_vec2_t seg_pts[2] = { p1, p2 };
  ek_phys2d_shape_proxy_t pa = ek_phys2d_make_proxy(seg_pts, 2u, 0.0f);
  ek_phys2d_shape_proxy_t pb = ek_phys2d_make_proxy(verts, count, 0.0f);
  ek_phys2d_simplex_cache_t local_cache = { 0 };
  if (!cache) cache = &local_cache;
  ek_phys2d_distance_output_t dist = ek_phys2d_distance_local(&pa, &pb, EK_PHYS2D_TRANSFORM_IDENTITY, false, cache);
  if (dist.distance > rb + spec_dist) return m;

  ek_vec2_t n0 = sp.convex1 ? sp.normal0 : normal1;
  ek_vec2_t n2 = sp.convex2 ? sp.normal2 : normal1;
  s32 inc_idx = -1, inc_norm = -1;

  if (!behind1 && dist.distance > 0.1f * linear_slop) {
    if (cache->count == 1u) {
      ek_vec2_t normal = ek_phys2d_normalize(ek_vec2_sub(dist.point_b, dist.point_a));
      ek_phys2d_normal_type_t nt = ek_phys2d_classify_normal(sp, normal);
      if (nt == EK_PHYS2D_NORMAL_SKIP) return m;
      if (nt == EK_PHYS2D_NORMAL_ADMIT) {
        f32 face_sep = ek_vec2_dot(normal1, ek_vec2_sub(dist.point_b, p1));
        if (face_sep > dist.distance - 0.1f * linear_slop) {
          u32 i2 = cache->index_b[0];
          u32 i1 = i2 > 0u ? i2 - 1u : count - 1u;
          u32 ib1 = ek_vec2_dot(normal1, norms[i1]) < ek_vec2_dot(normal1, norms[i2]) ? i1 : i2;
          u32 ib2 = ib1 + 1u < count ? ib1 + 1u : 0u;
          ek_phys2d_local_manifold_t fm = ek_phys2d_clip_segments(p1, p2, verts[ib1], verts[ib2], normal1, 0.0f, rb,
                                                          EK_PHYS2D_MAKE_ID(0, ib2), EK_PHYS2D_MAKE_ID(1, ib1));
          if (fm.point_count == 2u) return fm;
        }
        m.normal = normal;
        m.points[0].point = dist.point_a;
        m.points[0].separation = dist.distance - rb;
        m.points[0].id = EK_PHYS2D_MAKE_ID(cache->index_a[0], cache->index_b[0]);
        m.point_count = 1u;
        return m;
      }
      inc_idx = (s32)cache->index_b[0];
    } else {
      u32 ia1 = cache->index_a[0], ia2 = cache->index_a[1];
      u32 ib1 = cache->index_b[0], ib2 = cache->index_b[1];
      if (ia1 == ia2) {
        ek_vec2_t nb = ek_vec2_sub(dist.point_a, dist.point_b);
        u32 ib = ek_vec2_dot(nb, norms[ib1]) > ek_vec2_dot(nb, norms[ib2]) ? ib1 : ib2;
        nb = norms[ib];
        ek_phys2d_normal_type_t nt = ek_phys2d_classify_normal(sp, (ek_vec2_t){ -nb.x, -nb.y });
        if (nt == EK_PHYS2D_NORMAL_SKIP) return m;
        if (nt == EK_PHYS2D_NORMAL_ADMIT) {
          ib1 = ib;
          ib2 = ib + 1u < count ? ib + 1u : 0u;
          ek_vec2_t b1 = verts[ib1], b2 = verts[ib2];
          f32 d1 = ek_vec2_dot(nb, ek_vec2_sub(p1, b1));
          f32 d2 = ek_vec2_dot(nb, ek_vec2_sub(p2, b1));
          if (d1 < d2) {
            if (ek_vec2_dot(n0, nb) < ek_vec2_dot(normal1, nb)) return m;
          } else {
            if (ek_vec2_dot(n2, nb) < ek_vec2_dot(normal1, nb)) return m;
          }
          m = ek_phys2d_clip_segments(b1, b2, p1, p2, nb, rb, 0.0f, EK_PHYS2D_MAKE_ID(ib1, 1), EK_PHYS2D_MAKE_ID(ib2, 0));
          if (m.point_count == 2u) m.normal = (ek_vec2_t){ -nb.x, -nb.y };
          return m;
        }
        inc_norm = (s32)ib;
      } else {
        f32 d1 = ek_vec2_dot(normal1, ek_vec2_sub(verts[ib1], p1));
        f32 d2 = ek_vec2_dot(normal1, ek_vec2_sub(verts[ib2], p2));
        inc_idx = d1 < d2 ? (s32)ib1 : (s32)ib2;
      }
    }
  } else {
    f32 edge_sep = FLT_MAX;
    for (u32 i = 0u; i < count; i++) {
      f32 s = ek_vec2_dot(normal1, ek_vec2_sub(verts[i], p1));
      if (s < edge_sep) { edge_sep = s; inc_idx = (s32)i; }
    }
    if (sp.convex1) {
      f32 s0 = FLT_MAX;
      for (u32 i = 0u; i < count; i++) {
        f32 s = ek_vec2_dot(sp.normal0, ek_vec2_sub(verts[i], p1));
        if (s < s0) s0 = s;
      }
      if (s0 > edge_sep) { edge_sep = s0; inc_idx = -1; }
    }
    if (sp.convex2) {
      f32 s2 = FLT_MAX;
      for (u32 i = 0u; i < count; i++) {
        f32 s = ek_vec2_dot(sp.normal2, ek_vec2_sub(verts[i], p2));
        if (s < s2) s2 = s;
      }
      if (s2 > edge_sep) { edge_sep = s2; inc_idx = -1; }
    }

    f32 poly_sep = -FLT_MAX;
    s32 ref_idx = -1;
    for (u32 i = 0u; i < count; i++) {
      ek_vec2_t n = norms[i];
      if (ek_phys2d_classify_normal(sp, (ek_vec2_t){ -n.x, -n.y }) != EK_PHYS2D_NORMAL_ADMIT) continue;
      ek_vec2_t pt = verts[i];
      f32 s = ek_phys_minf(ek_vec2_dot(n, ek_vec2_sub(p2, pt)), ek_vec2_dot(n, ek_vec2_sub(p1, pt)));
      if (s > poly_sep) { poly_sep = s; ref_idx = (s32)i; }
    }

    if (poly_sep > edge_sep && ref_idx >= 0) {
      u32 ia1 = (u32)ref_idx;
      u32 ia2 = ia1 + 1u < count ? ia1 + 1u : 0u;
      ek_vec2_t a1 = verts[ia1], a2 = verts[ia2], n = norms[ia1];
      f32 d1 = ek_vec2_dot(n, ek_vec2_sub(p1, a1));
      f32 d2 = ek_vec2_dot(n, ek_vec2_sub(p2, a1));
      if (d1 < d2) {
        if (ek_vec2_dot(n0, n) < ek_vec2_dot(normal1, n)) return m;
      } else {
        if (ek_vec2_dot(n2, n) < ek_vec2_dot(normal1, n)) return m;
      }
      m = ek_phys2d_clip_segments(a1, a2, p1, p2, n, rb, 0.0f, EK_PHYS2D_MAKE_ID(ia1, 1), EK_PHYS2D_MAKE_ID(ia2, 0));
      if (m.point_count == 2u) m.normal = (ek_vec2_t){ -n.x, -n.y };
      return m;
    }

    if (inc_idx == -1) return m;
  }

  u32 ib1, ib2;
  if (inc_norm != -1) {
    ib1 = (u32)inc_norm;
    ib2 = ib1 + 1u < count ? ib1 + 1u : 0u;
  } else {
    u32 i2 = (u32)inc_idx;
    u32 i1 = i2 > 0u ? i2 - 1u : count - 1u;
    if (ek_vec2_dot(normal1, norms[i1]) < ek_vec2_dot(normal1, norms[i2])) {
      ib1 = i1; ib2 = i2;
    } else {
      ib1 = i2; ib2 = i2 + 1u < count ? i2 + 1u : 0u;
    }
  }
  return ek_phys2d_clip_segments(p1, p2, verts[ib1], verts[ib2], normal1, 0.0f, rb,
                             EK_PHYS2D_MAKE_ID(0, ib2), EK_PHYS2D_MAKE_ID(1, ib1));
}

// ---------------------------------------------------------------------------
// Public pairwise manifold wrappers (all 12 combinations)

ek_phys2d_manifold_t ek_phys2d_collide_circles(const ek_phys2d_circle_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_circles_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_capsule_circle(const ek_phys2d_capsule_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_capsule_circle_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_segment_circle(const ek_phys2d_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist) {
  ek_phys2d_capsule_t cap = { a->point1, a->point2, 0.0f };
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_capsule_circle_local(&cap, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_poly_circle(const ek_phys2d_polygon_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_poly_circle_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_capsules(const ek_phys2d_capsule_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_capsules_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_segment_capsule(const ek_phys2d_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_capsule_t cap = { a->point1, a->point2, 0.0f };
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_capsules_local(&cap, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_poly_capsule(const ek_phys2d_polygon_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_polygon_t pb = ek_phys2d_make_capsule_poly(b->center1, b->center2, b->radius);
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_polys_local(a, &pb, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_polys(const ek_phys2d_polygon_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_polygon_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_polys_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_segment_poly(const ek_phys2d_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_polygon_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_polygon_t pa = ek_phys2d_make_capsule_poly(a->point1, a->point2, 0.0f);
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_polys_local(&pa, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_chain_circle(const ek_phys2d_chain_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_chain_circle_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), spec_dist);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_chain_capsule(const ek_phys2d_chain_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, ek_phys2d_simplex_cache_t *cache, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_polygon_t pb = ek_phys2d_make_capsule_poly(b->center1, b->center2, b->radius);
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_chain_poly_local(a, &pb, ek_phys2d_xform_inv_mul(xf_a, xf_b), cache, spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_manifold_t ek_phys2d_collide_chain_poly(const ek_phys2d_chain_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_polygon_t *b, ek_phys2d_transform_t xf_b, ek_phys2d_simplex_cache_t *cache, f32 spec_dist, f32 linear_slop) {
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_chain_poly_local(a, b, ek_phys2d_xform_inv_mul(xf_a, xf_b), cache, spec_dist, linear_slop);
  return ek_phys2d_local_to_world_manifold(&lm, xf_a, xf_b);
}

ek_phys2d_local_manifold_t ek_phys2d_collide_shapes_local(const ek_phys2d_shape_t *sa, const ek_phys2d_shape_t *sb,
                                                  ek_phys2d_transform_t xf, ek_phys2d_simplex_cache_t *cache,
                                                  f32 spec_dist, f32 linear_slop) {
  EK_ASSERT(ek_phys2d_contact_is_primary(sa->type, sb->type));
  switch (sa->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:
      return ek_phys2d_collide_circles_local(&sa->circle, &sb->circle, xf, spec_dist);
    case EK_PHYS2D_SHAPE_CAPSULE:
      if (sb->type == EK_PHYS2D_SHAPE_CIRCLE) return ek_phys2d_collide_capsule_circle_local(&sa->capsule, &sb->circle, xf, spec_dist);
      return ek_phys2d_collide_capsules_local(&sa->capsule, &sb->capsule, xf, spec_dist, linear_slop);
    case EK_PHYS2D_SHAPE_SEGMENT: {
      ek_phys2d_capsule_t cap = { sa->segment.point1, sa->segment.point2, 0.0f };
      if (sb->type == EK_PHYS2D_SHAPE_CIRCLE) return ek_phys2d_collide_capsule_circle_local(&cap, &sb->circle, xf, spec_dist);
      if (sb->type == EK_PHYS2D_SHAPE_CAPSULE) return ek_phys2d_collide_capsules_local(&cap, &sb->capsule, xf, spec_dist, linear_slop);
      ek_phys2d_polygon_t pa = ek_phys2d_make_capsule_poly(sa->segment.point1, sa->segment.point2, 0.0f);
      return ek_phys2d_collide_polys_local(&pa, &sb->polygon, xf, spec_dist, linear_slop);
    }
    case EK_PHYS2D_SHAPE_POLYGON:
      if (sb->type == EK_PHYS2D_SHAPE_CIRCLE) return ek_phys2d_collide_poly_circle_local(&sa->polygon, &sb->circle, xf, spec_dist);
      if (sb->type == EK_PHYS2D_SHAPE_CAPSULE) {
        ek_phys2d_polygon_t pb = ek_phys2d_make_capsule_poly(sb->capsule.center1, sb->capsule.center2, sb->capsule.radius);
        return ek_phys2d_collide_polys_local(&sa->polygon, &pb, xf, spec_dist, linear_slop);
      }
      return ek_phys2d_collide_polys_local(&sa->polygon, &sb->polygon, xf, spec_dist, linear_slop);
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT:
      if (sb->type == EK_PHYS2D_SHAPE_CIRCLE) return ek_phys2d_collide_chain_circle_local(&sa->chain_segment, &sb->circle, xf, spec_dist);
      if (sb->type == EK_PHYS2D_SHAPE_CAPSULE) {
        ek_phys2d_polygon_t pb = ek_phys2d_make_capsule_poly(sb->capsule.center1, sb->capsule.center2, sb->capsule.radius);
        return ek_phys2d_collide_chain_poly_local(&sa->chain_segment, &pb, xf, cache, spec_dist, linear_slop);
      }
      return ek_phys2d_collide_chain_poly_local(&sa->chain_segment, &sb->polygon, xf, cache, spec_dist, linear_slop);
    default: break;
  }
  return (ek_phys2d_local_manifold_t){ 0 };
}
