// 2D Distance, Segment Distance (Ericson §5.1.9), GJK with warm-start simplex,
// conservative-advancement linear shape cast (with can_encroach), and rotational swept TOI.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

static inline ek_phys2d_transform_t ek_phys2d_sweep_transform(const ek_phys2d_sweep_t *sweep, f32 t) {
  ek_phys2d_transform_t xf;
  f32 omt = 1.0f - t;
  xf.p = (ek_vec2_t){ omt * sweep->c1.x + t * sweep->c2.x, omt * sweep->c1.y + t * sweep->c2.y };
  ek_phys2d_rot_t q = { omt * sweep->q1.c + t * sweep->q2.c, omt * sweep->q1.s + t * sweep->q2.s };
  xf.q = ek_phys2d_rot_normalize(q);
  xf.p = ek_vec2_sub(xf.p, ek_phys2d_rot_vec(xf.q, sweep->local_center));
  return xf;
}

ek_phys2d_shape_proxy_t ek_phys2d_make_proxy(const ek_vec2_t *points, u32 count, f32 radius) {
  ek_phys2d_shape_proxy_t proxy = { 0 };
  if (count > EK_PHYS2D_MAX_POLY_VERTS) count = EK_PHYS2D_MAX_POLY_VERTS;
  for (u32 i = 0u; i < count; i++) proxy.points[i] = points[i];
  proxy.count = count;
  proxy.radius = radius;
  return proxy;
}

ek_phys2d_shape_proxy_t ek_phys2d_make_offset_proxy(const ek_vec2_t *points, u32 count, f32 radius, ek_vec2_t pos, ek_phys2d_rot_t rot) {
  ek_phys2d_shape_proxy_t proxy = { 0 };
  if (count > EK_PHYS2D_MAX_POLY_VERTS) count = EK_PHYS2D_MAX_POLY_VERTS;
  ek_phys2d_transform_t xf = { pos, (rot.c == 0.0f && rot.s == 0.0f) ? EK_PHYS2D_ROT_IDENTITY : rot };
  for (u32 i = 0u; i < count; i++) proxy.points[i] = ek_phys2d_xform_point(xf, points[i]);
  proxy.count = count;
  proxy.radius = radius;
  return proxy;
}

ek_phys2d_transform_t ek_phys2d_get_sweep_transform(const ek_phys2d_sweep_t *sweep, f32 t) {
  return ek_phys2d_sweep_transform(sweep, t);
}

ek_phys2d_segment_dist_t ek_phys2d_segment_distance(ek_vec2_t p1, ek_vec2_t q1, ek_vec2_t p2, ek_vec2_t q2) {
  ek_phys2d_segment_dist_t res = { 0 };
  ek_vec2_t d1 = ek_vec2_sub(q1, p1);
  ek_vec2_t d2 = ek_vec2_sub(q2, p2);
  ek_vec2_t r  = ek_vec2_sub(p1, p2);
  f32 dd1 = ek_vec2_dot(d1, d1);
  f32 dd2 = ek_vec2_dot(d2, d2);
  f32 rd1 = ek_vec2_dot(r, d1);
  f32 rd2 = ek_vec2_dot(r, d2);
  const f32 eps_sq = FLT_EPSILON * FLT_EPSILON;

  if (dd1 < eps_sq || dd2 < eps_sq) {
    if (dd1 >= eps_sq) {
      res.fraction1 = ek_phys_clampf(-rd1 / dd1, 0.0f, 1.0f);
      res.fraction2 = 0.0f;
    } else if (dd2 >= eps_sq) {
      res.fraction1 = 0.0f;
      res.fraction2 = ek_phys_clampf(rd2 / dd2, 0.0f, 1.0f);
    }
  } else {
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
    res.fraction1 = f1;
    res.fraction2 = f2;
  }

  res.closest1 = ek_phys2d_mul_add(p1, res.fraction1, d1);
  res.closest2 = ek_phys2d_mul_add(p2, res.fraction2, d2);
  res.distance_sq = ek_phys2d_dist_sq(res.closest1, res.closest2);
  return res;
}

// ---------------------------------------------------------------------------
// 2D GJK Distance

static inline ek_vec2_t ek_phys2d_weight2(f32 a1, ek_vec2_t w1, f32 a2, ek_vec2_t w2) {
  return (ek_vec2_t){ a1 * w1.x + a2 * w2.x, a1 * w1.y + a2 * w2.y };
}

static inline ek_vec2_t ek_phys2d_weight3(f32 a1, ek_vec2_t w1, f32 a2, ek_vec2_t w2, f32 a3, ek_vec2_t w3) {
  return (ek_vec2_t){ a1 * w1.x + a2 * w2.x + a3 * w3.x, a1 * w1.y + a2 * w2.y + a3 * w3.y };
}

static inline u32 ek_phys2d_find_support(const ek_phys2d_shape_proxy_t *proxy, ek_vec2_t dir) {
  u32 best = 0u;
  f32 best_val = ek_vec2_dot(proxy->points[0], dir);
  for (u32 i = 1u; i < proxy->count; i++) {
    f32 val = ek_vec2_dot(proxy->points[i], dir);
    if (val > best_val) {
      best = i;
      best_val = val;
    }
  }
  return best;
}

static void ek_phys2d_witness_points(const ek_phys2d_simplex_t *s, ek_vec2_t *a, ek_vec2_t *b) {
  switch (s->count) {
    case 1u:
      *a = s->v[0].wa;
      *b = s->v[0].wb;
      break;
    case 2u:
      *a = ek_phys2d_weight2(s->v[0].a, s->v[0].wa, s->v[1].a, s->v[1].wa);
      *b = ek_phys2d_weight2(s->v[0].a, s->v[0].wb, s->v[1].a, s->v[1].wb);
      break;
    case 3u:
      *a = ek_phys2d_weight3(s->v[0].a, s->v[0].wa, s->v[1].a, s->v[1].wa, s->v[2].a, s->v[2].wa);
      *b = *a;
      break;
    default:
      *a = (ek_vec2_t){ 0.0f, 0.0f };
      *b = (ek_vec2_t){ 0.0f, 0.0f };
      EK_ASSERT(false);
      break;
  }
}

static ek_vec2_t ek_phys2d_solve_simplex2(ek_phys2d_simplex_t *s) {
  ek_vec2_t w1 = s->v[0].w, w2 = s->v[1].w;
  ek_vec2_t e12 = ek_vec2_sub(w2, w1);

  f32 d12_2 = -ek_vec2_dot(w1, e12);
  if (d12_2 <= 0.0f) {
    s->v[0].a = 1.0f;
    s->count = 1u;
    return (ek_vec2_t){ -w1.x, -w1.y };
  }

  f32 d12_1 = ek_vec2_dot(w2, e12);
  if (d12_1 <= 0.0f) {
    s->v[1].a = 1.0f;
    s->count = 1u;
    s->v[0] = s->v[1];
    return (ek_vec2_t){ -w2.x, -w2.y };
  }

  f32 inv_d12 = 1.0f / (d12_1 + d12_2);
  s->v[0].a = d12_1 * inv_d12;
  s->v[1].a = d12_2 * inv_d12;
  s->count = 2u;
  return ek_phys2d_cross_sv(ek_phys2d_cross(ek_vec2_add(w1, w2), e12), e12);
}

static ek_vec2_t ek_phys2d_solve_simplex3(ek_phys2d_simplex_t *s) {
  ek_vec2_t w1 = s->v[0].w, w2 = s->v[1].w, w3 = s->v[2].w;

  ek_vec2_t e12 = ek_vec2_sub(w2, w1);
  f32 d12_1 = ek_vec2_dot(w2, e12);
  f32 d12_2 = -ek_vec2_dot(w1, e12);

  ek_vec2_t e13 = ek_vec2_sub(w3, w1);
  f32 d13_1 = ek_vec2_dot(w3, e13);
  f32 d13_2 = -ek_vec2_dot(w1, e13);

  ek_vec2_t e23 = ek_vec2_sub(w3, w2);
  f32 d23_1 = ek_vec2_dot(w3, e23);
  f32 d23_2 = -ek_vec2_dot(w2, e23);

  f32 n123 = ek_phys2d_cross(e12, e13);
  f32 d123_1 = n123 * ek_phys2d_cross(w2, w3);
  f32 d123_2 = n123 * ek_phys2d_cross(w3, w1);
  f32 d123_3 = n123 * ek_phys2d_cross(w1, w2);

  if (d12_2 <= 0.0f && d13_2 <= 0.0f) {
    s->v[0].a = 1.0f;
    s->count = 1u;
    return (ek_vec2_t){ -w1.x, -w1.y };
  }
  if (d12_1 > 0.0f && d12_2 > 0.0f && d123_3 <= 0.0f) {
    f32 inv = 1.0f / (d12_1 + d12_2);
    s->v[0].a = d12_1 * inv;
    s->v[1].a = d12_2 * inv;
    s->count = 2u;
    return ek_phys2d_cross_sv(ek_phys2d_cross(ek_vec2_add(w1, w2), e12), e12);
  }
  if (d13_1 > 0.0f && d13_2 > 0.0f && d123_2 <= 0.0f) {
    f32 inv = 1.0f / (d13_1 + d13_2);
    s->v[0].a = d13_1 * inv;
    s->v[2].a = d13_2 * inv;
    s->count = 2u;
    s->v[1] = s->v[2];
    return ek_phys2d_cross_sv(ek_phys2d_cross(ek_vec2_add(w1, w3), e13), e13);
  }
  if (d12_1 <= 0.0f && d23_2 <= 0.0f) {
    s->v[1].a = 1.0f;
    s->count = 1u;
    s->v[0] = s->v[1];
    return (ek_vec2_t){ -w2.x, -w2.y };
  }
  if (d13_1 <= 0.0f && d23_1 <= 0.0f) {
    s->v[2].a = 1.0f;
    s->count = 1u;
    s->v[0] = s->v[2];
    return (ek_vec2_t){ -w3.x, -w3.y };
  }
  if (d23_1 > 0.0f && d23_2 > 0.0f && d123_1 <= 0.0f) {
    f32 inv = 1.0f / (d23_1 + d23_2);
    s->v[1].a = d23_1 * inv;
    s->v[2].a = d23_2 * inv;
    s->count = 2u;
    s->v[0] = s->v[2];
    return ek_phys2d_cross_sv(ek_phys2d_cross(ek_vec2_add(w2, w3), e23), e23);
  }

  f32 inv = 1.0f / (d123_1 + d123_2 + d123_3);
  s->v[0].a = d123_1 * inv;
  s->v[1].a = d123_2 * inv;
  s->v[2].a = d123_3 * inv;
  s->count = 3u;
  return (ek_vec2_t){ 0.0f, 0.0f };
}

static ek_phys2d_distance_output_t ek_phys2d_distance_local_pro(const ek_phys2d_shape_proxy_t *proxy_a, const ek_phys2d_shape_proxy_t *proxy_b,
                                                        ek_phys2d_transform_t xf_rel, bool use_radii, ek_phys2d_simplex_cache_t *cache,
                                                        ek_phys2d_simplex_t *simplexes, u32 simplex_capacity) {
  EK_ASSERT(proxy_a->count > 0u && proxy_b->count > 0u);
  ek_phys2d_distance_output_t out = { 0 };

  ek_phys2d_shape_proxy_t local_b;
  local_b.count = proxy_b->count;
  local_b.radius = proxy_b->radius;
  for (u32 i = 0u; i < local_b.count; i++) {
    local_b.points[i] = ek_phys2d_xform_point(xf_rel, proxy_b->points[i]);
  }

  ek_phys2d_simplex_t s = { 0 };
  if (cache && cache->count > 0u && cache->count <= 3u) {
    s.count = cache->count;
    for (u32 i = 0u; i < s.count; i++) {
      u32 ia = cache->index_a[i] < proxy_a->count ? cache->index_a[i] : 0u;
      u32 ib = cache->index_b[i] < local_b.count ? cache->index_b[i] : 0u;
      s.v[i].index_a = ia;
      s.v[i].index_b = ib;
      s.v[i].wa = proxy_a->points[ia];
      s.v[i].wb = local_b.points[ib];
      s.v[i].w = ek_vec2_sub(s.v[i].wa, s.v[i].wb);
      s.v[i].a = -1.0f;
    }
  } else {
    s.count = 1u;
    s.v[0].index_a = 0u;
    s.v[0].index_b = 0u;
    s.v[0].wa = proxy_a->points[0];
    s.v[0].wb = local_b.points[0];
    s.v[0].w = ek_vec2_sub(s.v[0].wa, s.v[0].wb);
    s.v[0].a = 1.0f;
  }

  u32 simplex_idx = 0u;
  if (simplexes && simplex_idx < simplex_capacity) {
    simplexes[simplex_idx++] = s;
  }

  ek_vec2_t non_unit_normal = { 0.0f, 0.0f };
  u32 save_a[3], save_b[3];
  const u32 max_iters = 20u;
  u32 iter = 0u;

  while (iter < max_iters) {
    u32 save_count = s.count;
    for (u32 i = 0u; i < save_count; i++) {
      save_a[i] = s.v[i].index_a;
      save_b[i] = s.v[i].index_b;
    }

    ek_vec2_t d = { 0.0f, 0.0f };
    if (s.count == 1u)      { s.v[0].a = 1.0f; d = (ek_vec2_t){ -s.v[0].w.x, -s.v[0].w.y }; }
    else if (s.count == 2u) d = ek_phys2d_solve_simplex2(&s);
    else                    d = ek_phys2d_solve_simplex3(&s);

    if (s.count == 3u) {
      if (cache) {
        cache->count = (u16)s.count;
        for (u32 i = 0u; i < s.count; i++) {
          cache->index_a[i] = (u8)s.v[i].index_a;
          cache->index_b[i] = (u8)s.v[i].index_b;
        }
      }
      ek_phys2d_witness_points(&s, &out.point_a, &out.point_b);
      out.distance = 0.0f; // overlap: no normal, iterations or simplex count (as Box2D)
      return out;
    }

    if (simplexes && simplex_idx < simplex_capacity) {
      simplexes[simplex_idx++] = s;
    }

    if (ek_vec2_dot(d, d) < 1000.0f * FLT_MIN) {
      if (cache) {
        cache->count = (u16)s.count;
        for (u32 i = 0u; i < s.count; i++) {
          cache->index_a[i] = (u8)s.v[i].index_a;
          cache->index_b[i] = (u8)s.v[i].index_b;
        }
      }
      ek_phys2d_witness_points(&s, &out.point_a, &out.point_b);
      out.distance = 0.0f; // overlap: no normal, iterations or simplex count (as Box2D)
      return out;
    }

    non_unit_normal = d;
    ek_phys2d_simplex_vert_t *vert = &s.v[s.count];
    vert->index_a = ek_phys2d_find_support(proxy_a, d);
    vert->wa = proxy_a->points[vert->index_a];
    vert->index_b = ek_phys2d_find_support(&local_b, (ek_vec2_t){ -d.x, -d.y });
    vert->wb = local_b.points[vert->index_b];
    vert->w = ek_vec2_sub(vert->wa, vert->wb);
    iter++;

    bool dup = false;
    for (u32 i = 0u; i < save_count; i++) {
      if (vert->index_a == save_a[i] && vert->index_b == save_b[i]) {
        dup = true;
        break;
      }
    }
    if (dup) break;
    s.count++;
  }

  if (simplexes && simplex_idx < simplex_capacity) {
    simplexes[simplex_idx++] = s;
  }

  ek_vec2_t normal = ek_phys2d_normalize(non_unit_normal);
  ek_vec2_t la, lb;
  ek_phys2d_witness_points(&s, &la, &lb);
  out.normal = normal;
  out.distance = ek_vec2_length(ek_vec2_sub(lb, la));
  out.point_a = la;
  out.point_b = lb;
  out.iterations = iter;
  out.simplex_count = simplex_idx; // simplexes recorded (0 without the array)

  if (cache) {
    cache->count = (u16)s.count;
    for (u32 i = 0u; i < s.count; i++) {
      cache->index_a[i] = (u8)s.v[i].index_a;
      cache->index_b[i] = (u8)s.v[i].index_b;
    }
  }

  if (use_radii) {
    f32 ra = proxy_a->radius, rb = proxy_b->radius;
    out.distance = ek_phys_maxf(0.0f, out.distance - ra - rb);
    out.point_a = ek_phys2d_mul_add(out.point_a, ra, normal);
    out.point_b = ek_phys2d_mul_sub(out.point_b, rb, normal);
  }
  return out;
}

static inline ek_phys2d_distance_output_t ek_phys2d_distance_local(const ek_phys2d_shape_proxy_t *proxy_a, const ek_phys2d_shape_proxy_t *proxy_b,
                                                           ek_phys2d_transform_t xf_rel, bool use_radii, ek_phys2d_simplex_cache_t *cache) {
  return ek_phys2d_distance_local_pro(proxy_a, proxy_b, xf_rel, use_radii, cache, NULL, 0u);
}

ek_phys2d_distance_output_t ek_phys2d_shape_distance_pro(const ek_phys2d_distance_input_t *input, ek_phys2d_simplex_cache_t *cache,
                                                 ek_phys2d_simplex_t *simplexes, u32 simplex_capacity) {
  ek_phys2d_transform_t xfa = input->xf_a;
  ek_phys2d_transform_t xfb = input->xf_b;
  if (xfa.q.c == 0.0f && xfa.q.s == 0.0f) xfa.q = EK_PHYS2D_ROT_IDENTITY;
  if (xfb.q.c == 0.0f && xfb.q.s == 0.0f) xfb.q = EK_PHYS2D_ROT_IDENTITY;
  ek_phys2d_transform_t rel = ek_phys2d_xform_inv_mul(xfa, xfb);
  ek_phys2d_distance_output_t out = ek_phys2d_distance_local_pro(&input->proxy_a, &input->proxy_b, rel, input->use_radii, cache, simplexes, simplex_capacity);
  if (simplexes) {
    for (u32 i = 0u; i < out.simplex_count && i < simplex_capacity; i++) {
      for (u32 k = 0u; k < simplexes[i].count; k++) {
        simplexes[i].v[k].wa = ek_phys2d_xform_point(xfa, simplexes[i].v[k].wa);
        simplexes[i].v[k].wb = ek_phys2d_xform_point(xfa, simplexes[i].v[k].wb);
      }
    }
  }
  out.point_a = ek_phys2d_xform_point(xfa, out.point_a);
  out.point_b = ek_phys2d_xform_point(xfa, out.point_b);
  out.normal = ek_phys2d_rot_vec(xfa.q, out.normal);
  return out;
}

ek_phys2d_distance_output_t ek_phys2d_shape_distance(const ek_phys2d_distance_input_t *input, ek_phys2d_simplex_cache_t *cache) {
  return ek_phys2d_shape_distance_pro(input, cache, NULL, 0u);
}

// ---------------------------------------------------------------------------
// Linear Shape Cast (Conservative Advancement, frame A)

ek_phys2d_cast_output_t ek_phys2d_shape_cast(const ek_phys2d_shape_cast_pair_input_t *input, f32 linear_slop) {
  if (linear_slop <= 0.0f) linear_slop = EK_PHYS2D_SLOP(1.0f);
  f32 total_r = input->proxy_a.radius + input->proxy_b.radius;
  f32 target = ek_phys_maxf(linear_slop, total_r - linear_slop);
  f32 tol = 0.25f * linear_slop;

  ek_phys2d_simplex_cache_t cache = { 0 };
  f32 fraction = 0.0f;
  ek_phys2d_transform_t xf = input->transform;
  if (xf.q.c == 0.0f && xf.q.s == 0.0f) xf.q = EK_PHYS2D_ROT_IDENTITY;
  ek_vec2_t p0 = xf.p;
  ek_vec2_t delta2 = input->translation_b;
  ek_phys2d_cast_output_t out = { 0 };

  for (u32 iter = 0u; iter < 20u; iter++) {
    out.iterations++;
    ek_phys2d_distance_output_t dist = ek_phys2d_distance_local(&input->proxy_a, &input->proxy_b, xf, false, &cache);

    if (dist.distance < target + tol) {
      if (iter == 0u) {
        if (input->can_encroach && dist.distance > 2.0f * linear_slop) {
          target = dist.distance - linear_slop;
        } else {
          out.hit = true;
          ek_vec2_t c1 = ek_phys2d_mul_add(dist.point_a, input->proxy_a.radius, dist.normal);
          ek_vec2_t c2 = ek_phys2d_mul_sub(dist.point_b, input->proxy_b.radius, dist.normal);
          out.point = ek_phys2d_lerp(c1, c2, 0.5f);
          return out;
        }
      } else {
        out.fraction = fraction;
        out.point = ek_phys2d_mul_add(dist.point_a, input->proxy_a.radius, dist.normal);
        out.normal = dist.normal;
        out.hit = true;
        return out;
      }
    }

    f32 denom = ek_vec2_dot(delta2, dist.normal);
    if (denom >= 0.0f) return out;

    fraction += (target - dist.distance) / denom;
    if (fraction >= input->max_fraction) return out;

    xf.p = ek_phys2d_mul_add(p0, fraction, delta2);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Rotational Swept Time of Impact (Local Separating Axis + False Position / Bisection)

typedef enum {
  EK_PHYS2D_SEP_POINTS = 0,
  EK_PHYS2D_SEP_FACE_A,
  EK_PHYS2D_SEP_FACE_B,
} ek_phys2d_sep_type_t;

typedef struct {
  const ek_phys2d_shape_proxy_t *proxy_a;
  const ek_phys2d_shape_proxy_t *proxy_b;
  ek_phys2d_sweep_t sweep_a, sweep_b;
  ek_vec2_t local_point;
  ek_vec2_t axis;
  ek_phys2d_sep_type_t type;
} ek_phys2d_sep_fn_t;

static ek_phys2d_sep_fn_t ek_phys2d_make_sep_fn(ek_phys2d_simplex_cache_t cache, const ek_phys2d_shape_proxy_t *pa, const ek_phys2d_sweep_t *sa,
                                        const ek_phys2d_shape_proxy_t *pb, const ek_phys2d_sweep_t *sb, f32 t1) {
  ek_phys2d_sep_fn_t f = { 0 };
  f.proxy_a = pa;
  f.proxy_b = pb;
  f.sweep_a = *sa;
  f.sweep_b = *sb;
  ek_phys2d_transform_t xfa = ek_phys2d_sweep_transform(sa, t1);
  ek_phys2d_transform_t xfb = ek_phys2d_sweep_transform(sb, t1);

  if (cache.count == 1u) {
    f.type = EK_PHYS2D_SEP_POINTS;
    ek_vec2_t pt_a = ek_phys2d_xform_point(xfa, pa->points[cache.index_a[0]]);
    ek_vec2_t pt_b = ek_phys2d_xform_point(xfb, pb->points[cache.index_b[0]]);
    f.axis = ek_phys2d_normalize(ek_vec2_sub(pt_b, pt_a));
    return f;
  }

  if (cache.index_a[0] == cache.index_a[1]) {
    f.type = EK_PHYS2D_SEP_FACE_B;
    ek_vec2_t lb1 = pb->points[cache.index_b[0]];
    ek_vec2_t lb2 = pb->points[cache.index_b[1]];
    f.axis = ek_phys2d_normalize(ek_phys2d_cross_vs(ek_vec2_sub(lb2, lb1), 1.0f));
    ek_vec2_t normal = ek_phys2d_rot_vec(xfb.q, f.axis);
    f.local_point = (ek_vec2_t){ 0.5f * (lb1.x + lb2.x), 0.5f * (lb1.y + lb2.y) };
    ek_vec2_t pt_b = ek_phys2d_xform_point(xfb, f.local_point);
    ek_vec2_t pt_a = ek_phys2d_xform_point(xfa, pa->points[cache.index_a[0]]);
    if (ek_vec2_dot(ek_vec2_sub(pt_a, pt_b), normal) < 0.0f) {
      f.axis = (ek_vec2_t){ -f.axis.x, -f.axis.y };
    }
    return f;
  }

  f.type = EK_PHYS2D_SEP_FACE_A;
  ek_vec2_t la1 = pa->points[cache.index_a[0]];
  ek_vec2_t la2 = pa->points[cache.index_a[1]];
  f.axis = ek_phys2d_normalize(ek_phys2d_cross_vs(ek_vec2_sub(la2, la1), 1.0f));
  ek_vec2_t normal = ek_phys2d_rot_vec(xfa.q, f.axis);
  f.local_point = (ek_vec2_t){ 0.5f * (la1.x + la2.x), 0.5f * (la1.y + la2.y) };
  ek_vec2_t pt_a = ek_phys2d_xform_point(xfa, f.local_point);
  ek_vec2_t pt_b = ek_phys2d_xform_point(xfb, pb->points[cache.index_b[0]]);
  if (ek_vec2_dot(ek_vec2_sub(pt_b, pt_a), normal) < 0.0f) {
    f.axis = (ek_vec2_t){ -f.axis.x, -f.axis.y };
  }
  return f;
}

static f32 ek_phys2d_find_min_sep(const ek_phys2d_sep_fn_t *f, s32 *idx_a, s32 *idx_b, f32 t) {
  ek_phys2d_transform_t xfa = ek_phys2d_sweep_transform(&f->sweep_a, t);
  ek_phys2d_transform_t xfb = ek_phys2d_sweep_transform(&f->sweep_b, t);
  switch (f->type) {
    case EK_PHYS2D_SEP_POINTS: {
      ek_vec2_t axis_a = ek_phys2d_inv_rot_vec(xfa.q, f->axis);
      ek_vec2_t axis_b = ek_phys2d_inv_rot_vec(xfb.q, (ek_vec2_t){ -f->axis.x, -f->axis.y });
      *idx_a = (s32)ek_phys2d_find_support(f->proxy_a, axis_a);
      *idx_b = (s32)ek_phys2d_find_support(f->proxy_b, axis_b);
      ek_vec2_t pa = ek_phys2d_xform_point(xfa, f->proxy_a->points[*idx_a]);
      ek_vec2_t pb = ek_phys2d_xform_point(xfb, f->proxy_b->points[*idx_b]);
      return ek_vec2_dot(ek_vec2_sub(pb, pa), f->axis);
    }
    case EK_PHYS2D_SEP_FACE_A: {
      ek_vec2_t n = ek_phys2d_rot_vec(xfa.q, f->axis);
      ek_vec2_t pa = ek_phys2d_xform_point(xfa, f->local_point);
      ek_vec2_t axis_b = ek_phys2d_inv_rot_vec(xfb.q, (ek_vec2_t){ -n.x, -n.y });
      *idx_a = -1;
      *idx_b = (s32)ek_phys2d_find_support(f->proxy_b, axis_b);
      ek_vec2_t pb = ek_phys2d_xform_point(xfb, f->proxy_b->points[*idx_b]);
      return ek_vec2_dot(ek_vec2_sub(pb, pa), n);
    }
    case EK_PHYS2D_SEP_FACE_B: {
      ek_vec2_t n = ek_phys2d_rot_vec(xfb.q, f->axis);
      ek_vec2_t pb = ek_phys2d_xform_point(xfb, f->local_point);
      ek_vec2_t axis_a = ek_phys2d_inv_rot_vec(xfa.q, (ek_vec2_t){ -n.x, -n.y });
      *idx_b = -1;
      *idx_a = (s32)ek_phys2d_find_support(f->proxy_a, axis_a);
      ek_vec2_t pa = ek_phys2d_xform_point(xfa, f->proxy_a->points[*idx_a]);
      return ek_vec2_dot(ek_vec2_sub(pa, pb), n);
    }
  }
  return 0.0f;
}

static f32 ek_phys2d_eval_sep(const ek_phys2d_sep_fn_t *f, s32 idx_a, s32 idx_b, f32 t) {
  ek_phys2d_transform_t xfa = ek_phys2d_sweep_transform(&f->sweep_a, t);
  ek_phys2d_transform_t xfb = ek_phys2d_sweep_transform(&f->sweep_b, t);
  switch (f->type) {
    case EK_PHYS2D_SEP_POINTS: {
      ek_vec2_t pa = ek_phys2d_xform_point(xfa, f->proxy_a->points[idx_a]);
      ek_vec2_t pb = ek_phys2d_xform_point(xfb, f->proxy_b->points[idx_b]);
      return ek_vec2_dot(ek_vec2_sub(pb, pa), f->axis);
    }
    case EK_PHYS2D_SEP_FACE_A: {
      ek_vec2_t n = ek_phys2d_rot_vec(xfa.q, f->axis);
      ek_vec2_t pa = ek_phys2d_xform_point(xfa, f->local_point);
      ek_vec2_t pb = ek_phys2d_xform_point(xfb, f->proxy_b->points[idx_b]);
      return ek_vec2_dot(ek_vec2_sub(pb, pa), n);
    }
    case EK_PHYS2D_SEP_FACE_B: {
      ek_vec2_t n = ek_phys2d_rot_vec(xfb.q, f->axis);
      ek_vec2_t pb = ek_phys2d_xform_point(xfb, f->local_point);
      ek_vec2_t pa = ek_phys2d_xform_point(xfa, f->proxy_a->points[idx_a]);
      return ek_vec2_dot(ek_vec2_sub(pa, pb), n);
    }
  }
  return 0.0f;
}

ek_phys2d_toi_output_t ek_phys2d_time_of_impact(const ek_phys2d_toi_input_t *input, f32 linear_slop) {
  if (linear_slop <= 0.0f) linear_slop = EK_PHYS2D_SLOP(1.0f);
  ek_phys2d_toi_output_t out = { 0 };
  out.state = EK_PHYS2D_TOI_UNKNOWN;
  out.fraction = input->max_fraction;

  ek_phys2d_sweep_t sa = input->sweep_a;
  ek_phys2d_sweep_t sb = input->sweep_b;
  const ek_phys2d_shape_proxy_t *pa = &input->proxy_a;
  const ek_phys2d_shape_proxy_t *pb = &input->proxy_b;
  f32 t_max = input->max_fraction;

  f32 total_r = pa->radius + pb->radius;
  f32 target = ek_phys_maxf(linear_slop, total_r);
  f32 tol = 0.25f * linear_slop;

  f32 t1 = 0.0f;
  const u32 max_iters = 20u;
  u32 dist_iters = 0u;
  ek_phys2d_simplex_cache_t cache = { 0 };

  for (;;) {
    ek_phys2d_transform_t xfa = ek_phys2d_sweep_transform(&sa, t1);
    ek_phys2d_transform_t xfb = ek_phys2d_sweep_transform(&sb, t1);
    ek_phys2d_transform_t rel = ek_phys2d_xform_inv_mul(xfa, xfb);
    ek_phys2d_distance_output_t dist = ek_phys2d_distance_local(pa, pb, rel, false, &cache);

    ek_vec2_t wn = ek_phys2d_rot_vec(xfa.q, dist.normal);
    ek_vec2_t wpa = ek_phys2d_xform_point(xfa, dist.point_a);
    ek_vec2_t wpb = ek_phys2d_xform_point(xfa, dist.point_b);
    dist_iters++;

    if (dist.distance <= 0.0f) {
      out.state = EK_PHYS2D_TOI_OVERLAPPED;
      out.fraction = 0.0f;
      break;
    }

    if (dist.distance <= target + tol) {
      out.state = EK_PHYS2D_TOI_HIT;
      ek_vec2_t c1 = ek_phys2d_mul_add(wpa, pa->radius, wn);
      ek_vec2_t c2 = ek_phys2d_mul_sub(wpb, pb->radius, wn);
      out.point = ek_phys2d_lerp(c1, c2, 0.5f);
      out.normal = wn;
      out.fraction = t1;
      break;
    }

    ek_phys2d_sep_fn_t fcn = ek_phys2d_make_sep_fn(cache, pa, &sa, pb, &sb, t1);
    bool done = false;
    f32 t2 = t_max;
    u32 push_iters = 0u;

    for (;;) {
      s32 idx_a = -1, idx_b = -1;
      f32 s2 = ek_phys2d_find_min_sep(&fcn, &idx_a, &idx_b, t2);
      if (s2 > target + tol) {
        out.state = EK_PHYS2D_TOI_SEPARATED;
        out.fraction = t_max;
        done = true;
        break;
      }
      if (s2 > target - tol) {
        t1 = t2;
        break;
      }

      f32 s1 = ek_phys2d_eval_sep(&fcn, idx_a, idx_b, t1);
      if (s1 < target - tol) {
        out.state = EK_PHYS2D_TOI_FAILED;
        out.fraction = t1;
        done = true;
        break;
      }
      if (s1 <= target + tol) {
        out.state = EK_PHYS2D_TOI_HIT;
        ek_vec2_t c1 = ek_phys2d_mul_add(wpa, pa->radius, wn);
        ek_vec2_t c2 = ek_phys2d_mul_sub(wpb, pb->radius, wn);
        out.point = ek_phys2d_lerp(c1, c2, 0.5f);
        out.normal = wn;
        out.fraction = t1;
        done = true;
        break;
      }

      u32 root_iters = 0u;
      f32 a1 = t1, a2 = t2;
      for (;;) {
        f32 t = (root_iters & 1u)
                  ? (a1 + (target - s1) * (a2 - a1) / (s2 - s1))
                  : (0.5f * (a1 + a2));
        root_iters++;
        f32 s = ek_phys2d_eval_sep(&fcn, idx_a, idx_b, t);
        if (ek_absf(s - target) < tol) {
          t2 = t;
          break;
        }
        if (s > target) { a1 = t; s1 = s; }
        else            { a2 = t; s2 = s; }
        if (root_iters == 50u) break;
      }

      push_iters++;
      if (push_iters == EK_PHYS2D_MAX_POLY_VERTS) break;
    }

    if (done) break;
    if (dist_iters == max_iters) {
      out.state = EK_PHYS2D_TOI_FAILED;
      ek_vec2_t c1 = ek_phys2d_mul_add(wpa, pa->radius, wn);
      ek_vec2_t c2 = ek_phys2d_mul_sub(wpb, pb->radius, wn);
      out.point = ek_phys2d_lerp(c1, c2, 0.5f);
      out.normal = wn;
      out.fraction = t1;
      break;
    }
  }
  return out;
}
