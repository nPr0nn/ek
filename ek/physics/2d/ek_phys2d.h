#ifndef EK_PHYS2D_H
#define EK_PHYS2D_H

// Pure L2 2D rigid-body physics engine (ek/physics/2d/).
// Zero OS/GPU dependencies, builds with EK_CORE_ONLY / EK_BASE_ONLY.
// Arenas only, generational handles, zero mutable globals, deterministic across lanes & ISAs.
// A port of Box2D (MIT, Copyright (c) 2022 Erin Catto: LICENSE-box2d.txt in this folder).

#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_math.h"
#include "physics/ek_physics.h"

#include <float.h>

#define EK_PHYS2D_MAX_POLY_VERTS 8u
#define EK_PHYS2D_MAX_MANIFOLD_POINTS 2u
#define EK_PHYS2D_BODY_NAME_LEN 16u

// ---------------------------------------------------------------------------
// Generational handles (0 is null; 20-bit index + 12-bit generation via ek_pool_t)

typedef struct { u32 v; } ek_phys2d_body_h;
typedef struct { u32 v; } ek_phys2d_shape_h;
typedef struct { u32 v; } ek_phys2d_chain_h;
typedef struct { u32 v; } ek_phys2d_joint_h;
typedef struct { u32 v; } ek_phys2d_contact_h;

#define EK_PHYS2D_NULL_BODY    ((ek_phys2d_body_h){ 0u })
#define EK_PHYS2D_NULL_SHAPE   ((ek_phys2d_shape_h){ 0u })
#define EK_PHYS2D_NULL_CHAIN   ((ek_phys2d_chain_h){ 0u })
#define EK_PHYS2D_NULL_JOINT   ((ek_phys2d_joint_h){ 0u })
#define EK_PHYS2D_NULL_CONTACT ((ek_phys2d_contact_h){ 0u })

static inline bool ek_phys2d_body_is_null(ek_phys2d_body_h h)       { return h.v == 0u; }
static inline bool ek_phys2d_shape_is_null(ek_phys2d_shape_h h)     { return h.v == 0u; }
static inline bool ek_phys2d_chain_is_null(ek_phys2d_chain_h h)     { return h.v == 0u; }
static inline bool ek_phys2d_joint_is_null(ek_phys2d_joint_h h)     { return h.v == 0u; }
static inline bool ek_phys2d_contact_is_null(ek_phys2d_contact_h h) { return h.v == 0u; }

// ---------------------------------------------------------------------------
// 2D rigid math primitives

typedef struct {
  f32 c, s; // cos(angle), sin(angle)
} ek_phys2d_rot_t;

#define EK_PHYS2D_ROT_IDENTITY ((ek_phys2d_rot_t){ 1.0f, 0.0f })

typedef struct {
  ek_vec2_t p;
  ek_phys2d_rot_t q;
} ek_phys2d_transform_t;

#define EK_PHYS2D_TRANSFORM_IDENTITY ((ek_phys2d_transform_t){ { 0.0f, 0.0f }, { 1.0f, 0.0f } })

typedef struct {
  ek_vec2_t cx, cy; // columns
} ek_phys2d_mat2_t;

typedef struct {
  ek_vec2_t lower;
  ek_vec2_t upper;
} ek_phys2d_aabb_t;

typedef struct {
  ek_vec2_t local_center;
  ek_vec2_t c1, c2;
  ek_phys2d_rot_t q1, q2;
} ek_phys2d_sweep_t;

typedef struct {
  f32 mass;
  ek_vec2_t center; // centroid relative to shape/body origin
  f32 inertia;      // rotational inertia about body origin (for shape mass) or COM (for body mass)
} ek_phys2d_mass_data_t;

// Inline 2D rotation & transform ops
// An angle in [-pi, pi]. Large angles lose precision: unwind them regularly. (Box2D's b2UnwindAngle: rounds through
// doubles, no libm.)
static inline f32 ek_phys2d_unwind_angle(f32 radians) {
  f32 x = radians < -1.0e6f ? -1.0e6f : (radians > 1.0e6f ? 1.0e6f : radians);
  f64 two_pi = (f64)(2.0f * EK_PI);
  f64 round_to_nearest = 6755399441055744.0;
  f64 a = (f64)x;
  f64 k = (a / two_pi + round_to_nearest) - round_to_nearest;
  return (f32)(a - k * two_pi);
}

// Cosine and sine of an angle, the same bits on every platform and compiler (Box2D's b2ComputeCosSin: rational
// approximations, normalized; about 1e-3 from the true values).
static inline ek_phys2d_rot_t ek_phys2d_cos_sin(f32 radians) {
  f32 x = ek_phys2d_unwind_angle(radians);
  f32 pi2 = EK_PI * EK_PI;
  f32 c;
  if (x < -0.5f * EK_PI) {
    f32 y = x + EK_PI, y2 = y * y;
    c = -(pi2 - 4.0f * y2) / (pi2 + y2);
  } else if (x > 0.5f * EK_PI) {
    f32 y = x - EK_PI, y2 = y * y;
    c = -(pi2 - 4.0f * y2) / (pi2 + y2);
  } else {
    f32 y2 = x * x;
    c = (pi2 - 4.0f * y2) / (pi2 + y2);
  }
  f32 sn;
  if (x < 0.0f) {
    f32 y = x + EK_PI;
    sn = -16.0f * y * (EK_PI - y) / (5.0f * pi2 - 4.0f * y * (EK_PI - y));
  } else {
    sn = 16.0f * x * (EK_PI - x) / (5.0f * pi2 - 4.0f * x * (EK_PI - x));
  }
  f32 mag = ek_sqrtf(sn * sn + c * c);
  f32 inv = mag > 0.0f ? 1.0f / mag : 0.0f;
  return (ek_phys2d_rot_t){ c * inv, sn * inv };
}

// A rotation from an angle (Box2D's b2MakeRot, through ek_phys2d_cos_sin: deterministic, not libm's cos and sin).
static inline ek_phys2d_rot_t ek_phys2d_rot_make(f32 radians) { return ek_phys2d_cos_sin(radians); }

static inline ek_phys2d_rot_t ek_phys2d_rot_normalize(ek_phys2d_rot_t q) {
  f32 mag = ek_sqrtf(q.s * q.s + q.c * q.c);
  f32 inv = mag > 0.0f ? 1.0f / mag : 0.0f;
  return (ek_phys2d_rot_t){ q.c * inv, q.s * inv };
}

// A rotation as given when it is unit length (Box2D's b2IsNormalized tolerance), else normalized; zero is the identity.
static inline ek_phys2d_rot_t ek_phys2d_rot_sanitize(ek_phys2d_rot_t q) {
  f32 qq = q.c * q.c + q.s * q.s;
  if (qq == 0.0f) return EK_PHYS2D_ROT_IDENTITY;
  f32 d = 1.0f - qq;
  if ((d < 0.0f ? -d : d) < 100.0f * FLT_EPSILON) return q;
  return ek_phys2d_rot_normalize(q);
}

// Box2D's b2Atan2: a minimax polynomial, the same on every platform (joint angles, target transforms).
static inline f32 ek_phys2d_atan2(f32 y, f32 x) {
  if (x == 0.0f && y == 0.0f) return 0.0f;
  f32 ax = x < 0.0f ? -x : x, ay = y < 0.0f ? -y : y;
  f32 mx = ay > ax ? ay : ax, mn = ay < ax ? ay : ax;
  f32 a = mn / mx;
  f32 s = a * a, c = s * a, q = s * s;
  f32 r = 0.024840285f * q + 0.18681418f;
  f32 t = -0.094097948f * q - 0.33213072f;
  r = r * s + t;
  r = r * c + a;
  if (ay > ax) r = 1.57079637f - r;
  if (x < 0) r = 3.14159274f - r;
  if (y < 0) r = -r;
  return r;
}

static inline f32 ek_phys2d_rot_angle(ek_phys2d_rot_t q) {
  return ek_phys2d_atan2(q.s, q.c);
}

static inline ek_phys2d_rot_t ek_phys2d_rot_mul(ek_phys2d_rot_t q, ek_phys2d_rot_t r) {
  return (ek_phys2d_rot_t){ q.c * r.c - q.s * r.s, q.s * r.c + q.c * r.s };
}

static inline ek_phys2d_rot_t ek_phys2d_rot_inv_mul(ek_phys2d_rot_t q, ek_phys2d_rot_t r) {
  return (ek_phys2d_rot_t){ q.c * r.c + q.s * r.s, q.c * r.s - q.s * r.c };
}

static inline f32 ek_phys2d_rot_rel_angle(ek_phys2d_rot_t a, ek_phys2d_rot_t b) {
  f32 s = a.c * b.s - a.s * b.c;
  f32 c = a.c * b.c + a.s * b.s;
  return ek_phys2d_atan2(s, c);
}

static inline ek_phys2d_rot_t ek_phys2d_rot_integrate(ek_phys2d_rot_t q, f32 delta_angle) {
  ek_phys2d_rot_t r = { q.c - delta_angle * q.s, q.s + delta_angle * q.c };
  f32 mag = ek_sqrtf(r.s * r.s + r.c * r.c);
  f32 inv = mag > 0.0f ? 1.0f / mag : 0.0f;
  return (ek_phys2d_rot_t){ r.c * inv, r.s * inv };
}

static inline ek_phys2d_rot_t ek_phys2d_rot_nlerp(ek_phys2d_rot_t q1, ek_phys2d_rot_t q2, f32 t) {
  f32 omt = 1.0f - t;
  ek_phys2d_rot_t q = { omt * q1.c + t * q2.c, omt * q1.s + t * q2.s };
  return ek_phys2d_rot_normalize(q);
}

static inline ek_vec2_t ek_phys2d_rot_vec(ek_phys2d_rot_t q, ek_vec2_t v) {
  return (ek_vec2_t){ q.c * v.x - q.s * v.y, q.s * v.x + q.c * v.y };
}

static inline ek_vec2_t ek_phys2d_inv_rot_vec(ek_phys2d_rot_t q, ek_vec2_t v) {
  return (ek_vec2_t){ q.c * v.x + q.s * v.y, -q.s * v.x + q.c * v.y };
}

static inline ek_vec2_t ek_phys2d_xform_point(ek_phys2d_transform_t xf, ek_vec2_t p) {
  return (ek_vec2_t){
    (xf.q.c * p.x - xf.q.s * p.y) + xf.p.x,
    (xf.q.s * p.x + xf.q.c * p.y) + xf.p.y,
  };
}

static inline ek_vec2_t ek_phys2d_inv_xform_point(ek_phys2d_transform_t xf, ek_vec2_t p) {
  f32 vx = p.x - xf.p.x;
  f32 vy = p.y - xf.p.y;
  return (ek_vec2_t){ xf.q.c * vx + xf.q.s * vy, -xf.q.s * vx + xf.q.c * vy };
}

static inline ek_phys2d_transform_t ek_phys2d_xform_mul(ek_phys2d_transform_t a, ek_phys2d_transform_t b) {
  ek_phys2d_transform_t c;
  c.q = ek_phys2d_rot_mul(a.q, b.q);
  c.p = ek_vec2_add(ek_phys2d_rot_vec(a.q, b.p), a.p);
  return c;
}

static inline ek_phys2d_transform_t ek_phys2d_xform_inv_mul(ek_phys2d_transform_t a, ek_phys2d_transform_t b) {
  ek_phys2d_transform_t c;
  c.q = ek_phys2d_rot_inv_mul(a.q, b.q);
  c.p = ek_phys2d_inv_rot_vec(a.q, ek_vec2_sub(b.p, a.p));
  return c;
}

static inline f32 ek_phys2d_cross(ek_vec2_t a, ek_vec2_t b) { return a.x * b.y - a.y * b.x; }
static inline ek_vec2_t ek_phys2d_cross_vs(ek_vec2_t v, f32 s) { return (ek_vec2_t){ s * v.y, -s * v.x }; }
static inline ek_vec2_t ek_phys2d_cross_sv(f32 s, ek_vec2_t v) { return (ek_vec2_t){ -s * v.y, s * v.x }; }
static inline ek_vec2_t ek_phys2d_left_perp(ek_vec2_t v) { return (ek_vec2_t){ -v.y, v.x }; }
static inline ek_vec2_t ek_phys2d_right_perp(ek_vec2_t v) { return (ek_vec2_t){ v.y, -v.x }; }
// Box2D's rounding: (1 - t) a + t b, and normalization that returns zero below 1000 FLT_MIN squared length.
static inline ek_vec2_t ek_phys2d_lerp(ek_vec2_t a, ek_vec2_t b, f32 t) {
  return (ek_vec2_t){ (1.0f - t) * a.x + t * b.x, (1.0f - t) * a.y + t * b.y };
}
static inline ek_vec2_t ek_phys2d_normalize(ek_vec2_t a) {
  f32 len_sq = a.x * a.x + a.y * a.y;
  if (len_sq > 1000.0f * FLT_MIN) {
    f32 s = 1.0f / ek_sqrtf(len_sq);
    return (ek_vec2_t){ s * a.x, s * a.y };
  }
  return (ek_vec2_t){ 0.0f, 0.0f };
}
// The length (out) and the unit vector; zero for tiny vectors (Box2D's b2GetLengthAndNormalize).
static inline ek_vec2_t ek_phys2d_get_length_and_normalize(f32 *length, ek_vec2_t a) {
  f32 len_sq = a.x * a.x + a.y * a.y;
  if (len_sq > 1000.0f * FLT_MIN) {
    *length = ek_sqrtf(len_sq);
    f32 s = 1.0f / *length;
    return (ek_vec2_t){ s * a.x, s * a.y };
  }
  *length = 0.0f;
  return (ek_vec2_t){ 0.0f, 0.0f };
}
static inline ek_vec2_t ek_phys2d_mul_add(ek_vec2_t a, f32 s, ek_vec2_t b) { return (ek_vec2_t){ a.x + s * b.x, a.y + s * b.y }; }
static inline ek_vec2_t ek_phys2d_mul_sub(ek_vec2_t a, f32 s, ek_vec2_t b) { return (ek_vec2_t){ a.x - s * b.x, a.y - s * b.y }; }
static inline f32 ek_phys2d_dist_sq(ek_vec2_t a, ek_vec2_t b) { f32 dx = b.x - a.x, dy = b.y - a.y; return dx * dx + dy * dy; }
static inline f32 ek_phys2d_len_sq(ek_vec2_t v) { return v.x * v.x + v.y * v.y; }

static inline ek_vec2_t ek_phys2d_mat2_mul(ek_phys2d_mat2_t a, ek_vec2_t v) {
  return (ek_vec2_t){ a.cx.x * v.x + a.cy.x * v.y, a.cx.y * v.x + a.cy.y * v.y };
}

static inline ek_vec2_t ek_phys2d_mat2_solve(ek_phys2d_mat2_t a, ek_vec2_t b) {
  f32 a11 = a.cx.x, a12 = a.cy.x, a21 = a.cx.y, a22 = a.cy.y;
  f32 det = a11 * a22 - a12 * a21;
  if (det != 0.0f) det = 1.0f / det;
  return (ek_vec2_t){ det * (a22 * b.x - a12 * b.y), det * (a11 * b.y - a21 * b.x) };
}

static inline ek_phys2d_mat2_t ek_phys2d_mat2_inv(ek_phys2d_mat2_t a) {
  f32 a11 = a.cx.x, a12 = a.cy.x, a21 = a.cx.y, a22 = a.cy.y;
  f32 det = a11 * a22 - a12 * a21;
  if (det != 0.0f) det = 1.0f / det;
  return (ek_phys2d_mat2_t){ { det * a22, -det * a21 }, { -det * a12, det * a11 } };
}

static inline bool ek_phys2d_aabb_overlaps(ek_phys2d_aabb_t a, ek_phys2d_aabb_t b) {
  return a.lower.x <= b.upper.x && a.lower.y <= b.upper.y && b.lower.x <= a.upper.x && b.lower.y <= a.upper.y;
}

static inline bool ek_phys2d_aabb_contains(ek_phys2d_aabb_t a, ek_phys2d_aabb_t b) {
  return a.lower.x <= b.lower.x && a.lower.y <= b.lower.y && b.upper.x <= a.upper.x && b.upper.y <= a.upper.y;
}

static inline ek_phys2d_aabb_t ek_phys2d_aabb_union(ek_phys2d_aabb_t a, ek_phys2d_aabb_t b) {
  return (ek_phys2d_aabb_t){
    .lower = { a.lower.x < b.lower.x ? a.lower.x : b.lower.x, a.lower.y < b.lower.y ? a.lower.y : b.lower.y },
    .upper = { a.upper.x > b.upper.x ? a.upper.x : b.upper.x, a.upper.y > b.upper.y ? a.upper.y : b.upper.y },
  };
}

static inline f32 ek_phys2d_aabb_perimeter(ek_phys2d_aabb_t a) {
  return 2.0f * ((a.upper.x - a.lower.x) + (a.upper.y - a.lower.y));
}

static inline ek_phys2d_rot_t ek_phys2d_rot_between(ek_vec2_t v1, ek_vec2_t v2) {
  return ek_phys2d_rot_normalize((ek_phys2d_rot_t){ ek_vec2_dot(v1, v2), ek_phys2d_cross(v1, v2) });
}

static inline bool ek_phys2d_is_valid_float(f32 a) {
  u32 bits;
  EK_MEM_COPY(&bits, &a, sizeof(bits));
  return (bits & 0x7f800000u) != 0x7f800000u; // neither NaN nor Inf
}
static inline bool ek_phys2d_is_valid_vec2(ek_vec2_t v) { return ek_phys2d_is_valid_float(v.x) && ek_phys2d_is_valid_float(v.y); }
static inline bool ek_phys2d_is_valid_rot(ek_phys2d_rot_t q) {
  if (!ek_phys2d_is_valid_float(q.s) || !ek_phys2d_is_valid_float(q.c)) return false;
  f32 qq = q.s * q.s + q.c * q.c;
  return 1.0f - 0.0006f < qq && qq < 1.0f + 0.0006f;
}
static inline bool ek_phys2d_is_valid_transform(ek_phys2d_transform_t t) { return ek_phys2d_is_valid_vec2(t.p) && ek_phys2d_is_valid_rot(t.q); }
static inline bool ek_phys2d_is_valid_aabb(ek_phys2d_aabb_t a) {
  return ek_phys2d_is_valid_vec2(a.lower) && ek_phys2d_is_valid_vec2(a.upper) && a.upper.x >= a.lower.x && a.upper.y >= a.lower.y;
}

// ---------------------------------------------------------------------------
// Shapes & Geometry

typedef enum {
  EK_PHYS2D_SHAPE_CIRCLE = 0,
  EK_PHYS2D_SHAPE_CAPSULE,
  EK_PHYS2D_SHAPE_SEGMENT,
  EK_PHYS2D_SHAPE_POLYGON,
  EK_PHYS2D_SHAPE_CHAIN_SEGMENT,
  EK_PHYS2D_SHAPE_TYPE_COUNT,
} ek_phys2d_shape_type_t;

typedef struct {
  ek_vec2_t center;
  f32 radius;
} ek_phys2d_circle_t;

typedef struct {
  ek_vec2_t center1;
  ek_vec2_t center2;
  f32 radius;
} ek_phys2d_capsule_t;

typedef struct {
  ek_vec2_t point1;
  ek_vec2_t point2;
} ek_phys2d_segment_t;

typedef struct {
  ek_vec2_t vertices[EK_PHYS2D_MAX_POLY_VERTS];
  ek_vec2_t normals[EK_PHYS2D_MAX_POLY_VERTS];
  ek_vec2_t centroid;
  f32 radius;
  u32 count;
} ek_phys2d_polygon_t;

typedef struct {
  ek_vec2_t ghost1;
  ek_phys2d_segment_t segment;
  ek_vec2_t ghost2;
  s32 chain_id;
} ek_phys2d_chain_segment_t;

typedef struct {
  ek_vec2_t points[EK_PHYS2D_MAX_POLY_VERTS];
  u32 count;
} ek_phys2d_hull_t;

typedef struct {
  ek_vec2_t points[EK_PHYS2D_MAX_POLY_VERTS];
  u32 count;
  f32 radius;
} ek_phys2d_shape_proxy_t;

// Hull & polygon builders
ek_phys2d_hull_t    ek_phys2d_hull_compute(const ek_vec2_t *points, u32 count, f32 linear_slop);
bool            ek_phys2d_hull_validate(const ek_phys2d_hull_t *hull, f32 linear_slop);
ek_phys2d_polygon_t ek_phys2d_poly_from_hull(const ek_phys2d_hull_t *hull, f32 radius);
ek_phys2d_polygon_t ek_phys2d_poly_offset(const ek_phys2d_hull_t *hull, f32 radius, ek_vec2_t position, ek_phys2d_rot_t rotation);
ek_phys2d_polygon_t ek_phys2d_poly_box(f32 half_w, f32 half_h);
ek_phys2d_polygon_t ek_phys2d_poly_rounded_box(f32 half_w, f32 half_h, f32 radius);
ek_phys2d_polygon_t ek_phys2d_poly_offset_box(f32 half_w, f32 half_h, ek_vec2_t center, ek_phys2d_rot_t rotation);
ek_phys2d_polygon_t ek_phys2d_poly_offset_rounded_box(f32 half_w, f32 half_h, ek_vec2_t center, ek_phys2d_rot_t rotation, f32 radius);
ek_phys2d_polygon_t ek_phys2d_poly_square(f32 half_w);
ek_phys2d_polygon_t ek_phys2d_poly_transform(ek_phys2d_transform_t xf, const ek_phys2d_polygon_t *poly);

// Mass, AABB, containment & local raycasts
ek_phys2d_mass_data_t ek_phys2d_circle_mass(const ek_phys2d_circle_t *shape, f32 density);
ek_phys2d_mass_data_t ek_phys2d_capsule_mass(const ek_phys2d_capsule_t *shape, f32 density);
ek_phys2d_mass_data_t ek_phys2d_poly_mass(const ek_phys2d_polygon_t *shape, f32 density);
ek_phys2d_aabb_t      ek_phys2d_circle_aabb(const ek_phys2d_circle_t *shape, ek_phys2d_transform_t xf);
ek_phys2d_aabb_t      ek_phys2d_capsule_aabb(const ek_phys2d_capsule_t *shape, ek_phys2d_transform_t xf);
ek_phys2d_aabb_t      ek_phys2d_poly_aabb(const ek_phys2d_polygon_t *shape, ek_phys2d_transform_t xf);
ek_phys2d_aabb_t      ek_phys2d_segment_aabb(const ek_phys2d_segment_t *shape, ek_phys2d_transform_t xf);
bool              ek_phys2d_point_in_circle(ek_vec2_t point, const ek_phys2d_circle_t *shape);
bool              ek_phys2d_point_in_capsule(ek_vec2_t point, const ek_phys2d_capsule_t *shape);
bool              ek_phys2d_point_in_poly(ek_vec2_t point, const ek_phys2d_polygon_t *shape);

// ---------------------------------------------------------------------------
// Distance, GJK, Ray/Shape Cast, TOI & Manifolds

typedef struct {
  ek_vec2_t origin;
  ek_vec2_t translation;
  f32 max_fraction;
} ek_phys2d_ray_input_t;

typedef struct {
  ek_phys2d_shape_proxy_t proxy;
  ek_vec2_t translation;
  f32 max_fraction;
  bool can_encroach;
} ek_phys2d_shape_cast_input_t;

typedef struct {
  ek_vec2_t normal;
  ek_vec2_t point;
  f32 fraction;
  u32 iterations;
  bool hit;
} ek_phys2d_cast_output_t;

typedef struct {
  u16 count;
  u8 index_a[3];
  u8 index_b[3];
} ek_phys2d_simplex_cache_t;

typedef struct {
  ek_vec2_t wa; // support point in proxy_a
  ek_vec2_t wb; // support point in proxy_b (in frame A)
  ek_vec2_t w;  // wa - wb
  f32 a;        // barycentric weight
  u32 index_a;
  u32 index_b;
} ek_phys2d_simplex_vert_t;

typedef struct {
  ek_phys2d_simplex_vert_t v[3];
  u32 count;
} ek_phys2d_simplex_t;

typedef struct {
  ek_phys2d_shape_proxy_t proxy_a;
  ek_phys2d_shape_proxy_t proxy_b;
  ek_phys2d_transform_t xf_a;
  ek_phys2d_transform_t xf_b;
  bool use_radii;
} ek_phys2d_distance_input_t;

typedef struct {
  ek_vec2_t point_a;
  ek_vec2_t point_b;
  ek_vec2_t normal;
  f32 distance;
  u32 iterations;
  u32 simplex_count;
} ek_phys2d_distance_output_t;

typedef struct {
  ek_vec2_t closest1;
  ek_vec2_t closest2;
  f32 fraction1;
  f32 fraction2;
  f32 distance_sq;
} ek_phys2d_segment_dist_t;

typedef struct {
  ek_phys2d_shape_proxy_t proxy_a;
  ek_phys2d_shape_proxy_t proxy_b;
  ek_phys2d_transform_t transform; // relative transform of B in frame A (zeroed q -> identity)
  ek_vec2_t translation_b;
  f32 max_fraction;
  bool can_encroach;
} ek_phys2d_shape_cast_pair_input_t;

typedef struct {
  ek_phys2d_shape_proxy_t proxy_a;
  ek_phys2d_shape_proxy_t proxy_b;
  ek_phys2d_sweep_t sweep_a;
  ek_phys2d_sweep_t sweep_b;
  f32 max_fraction;
} ek_phys2d_toi_input_t;

typedef enum {
  EK_PHYS2D_TOI_UNKNOWN = 0,
  EK_PHYS2D_TOI_FAILED,
  EK_PHYS2D_TOI_OVERLAPPED,
  EK_PHYS2D_TOI_HIT,
  EK_PHYS2D_TOI_SEPARATED,
} ek_phys2d_toi_state_t;

typedef struct {
  ek_phys2d_toi_state_t state;
  ek_vec2_t point;
  ek_vec2_t normal;
  f32 fraction;
} ek_phys2d_toi_output_t;

typedef struct {
  ek_vec2_t point;          // initial world contact point when manifold was computed
  ek_vec2_t anchor_a;       // relative to body A center of mass
  ek_vec2_t anchor_b;       // relative to body B center of mass
  f32 separation;           // < 0 means overlapping
  f32 normal_impulse;
  f32 tangent_impulse;
  f32 total_normal_impulse;
  f32 normal_velocity;
  f32 base_separation;      // separation when the manifold was last computed (contact recycling)
  u16 id;                   // feature ID for warm-starting
  bool persisted;
} ek_phys2d_manifold_point_t;

typedef struct {
  ek_vec2_t normal;         // unit normal pointing from shape A to shape B
  f32 rolling_impulse;
  ek_phys2d_manifold_point_t points[EK_PHYS2D_MAX_MANIFOLD_POINTS];
  u32 point_count;
} ek_phys2d_manifold_t;

ek_phys2d_shape_proxy_t     ek_phys2d_make_proxy(const ek_vec2_t *points, u32 count, f32 radius);
ek_phys2d_shape_proxy_t     ek_phys2d_make_offset_proxy(const ek_vec2_t *points, u32 count, f32 radius, ek_vec2_t pos, ek_phys2d_rot_t rot);
ek_phys2d_segment_dist_t    ek_phys2d_segment_distance(ek_vec2_t p1, ek_vec2_t q1, ek_vec2_t p2, ek_vec2_t q2);
ek_phys2d_distance_output_t ek_phys2d_shape_distance(const ek_phys2d_distance_input_t *input, ek_phys2d_simplex_cache_t *cache);
ek_phys2d_distance_output_t ek_phys2d_shape_distance_pro(const ek_phys2d_distance_input_t *input, ek_phys2d_simplex_cache_t *cache, ek_phys2d_simplex_t *simplexes, u32 simplex_capacity);
ek_phys2d_cast_output_t     ek_phys2d_shape_cast(const ek_phys2d_shape_cast_pair_input_t *input, f32 linear_slop);
ek_phys2d_transform_t       ek_phys2d_get_sweep_transform(const ek_phys2d_sweep_t *sweep, f32 time);
ek_phys2d_toi_output_t      ek_phys2d_time_of_impact(const ek_phys2d_toi_input_t *input, f32 linear_slop);

bool                    ek_phys2d_is_valid_ray(const ek_phys2d_ray_input_t *input);
ek_phys2d_cast_output_t     ek_phys2d_ray_cast_circle(const ek_phys2d_ray_input_t *input, const ek_phys2d_circle_t *shape);
ek_phys2d_cast_output_t     ek_phys2d_ray_cast_capsule(const ek_phys2d_ray_input_t *input, const ek_phys2d_capsule_t *shape);
ek_phys2d_cast_output_t     ek_phys2d_ray_cast_segment(const ek_phys2d_ray_input_t *input, const ek_phys2d_segment_t *shape, bool one_sided);
ek_phys2d_cast_output_t     ek_phys2d_ray_cast_poly(const ek_phys2d_ray_input_t *input, const ek_phys2d_polygon_t *shape, f32 linear_slop);

ek_phys2d_cast_output_t     ek_phys2d_cast_shape_circle(const ek_phys2d_shape_cast_input_t *input, const ek_phys2d_circle_t *shape, f32 linear_slop);
ek_phys2d_cast_output_t     ek_phys2d_cast_shape_capsule(const ek_phys2d_shape_cast_input_t *input, const ek_phys2d_capsule_t *shape, f32 linear_slop);
ek_phys2d_cast_output_t     ek_phys2d_cast_shape_segment(const ek_phys2d_shape_cast_input_t *input, const ek_phys2d_segment_t *shape, f32 linear_slop);
ek_phys2d_cast_output_t     ek_phys2d_cast_shape_poly(const ek_phys2d_shape_cast_input_t *input, const ek_phys2d_polygon_t *shape, f32 linear_slop);

// Pairwise manifold functions (speculative_dist = 4 * linear_slop typically)
ek_phys2d_manifold_t ek_phys2d_collide_circles(const ek_phys2d_circle_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist);
ek_phys2d_manifold_t ek_phys2d_collide_capsule_circle(const ek_phys2d_capsule_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist);
ek_phys2d_manifold_t ek_phys2d_collide_segment_circle(const ek_phys2d_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist);
ek_phys2d_manifold_t ek_phys2d_collide_poly_circle(const ek_phys2d_polygon_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist);
ek_phys2d_manifold_t ek_phys2d_collide_capsules(const ek_phys2d_capsule_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop);
ek_phys2d_manifold_t ek_phys2d_collide_segment_capsule(const ek_phys2d_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop);
ek_phys2d_manifold_t ek_phys2d_collide_poly_capsule(const ek_phys2d_polygon_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop);
ek_phys2d_manifold_t ek_phys2d_collide_polys(const ek_phys2d_polygon_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_polygon_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop);
ek_phys2d_manifold_t ek_phys2d_collide_segment_poly(const ek_phys2d_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_polygon_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist, f32 linear_slop);
ek_phys2d_manifold_t ek_phys2d_collide_chain_circle(const ek_phys2d_chain_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_circle_t *b, ek_phys2d_transform_t xf_b, f32 spec_dist);
ek_phys2d_manifold_t ek_phys2d_collide_chain_capsule(const ek_phys2d_chain_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_capsule_t *b, ek_phys2d_transform_t xf_b, ek_phys2d_simplex_cache_t *cache, f32 spec_dist, f32 linear_slop);
ek_phys2d_manifold_t ek_phys2d_collide_chain_poly(const ek_phys2d_chain_segment_t *a, ek_phys2d_transform_t xf_a, const ek_phys2d_polygon_t *b, ek_phys2d_transform_t xf_b, ek_phys2d_simplex_cache_t *cache, f32 spec_dist, f32 linear_slop);

// Watertight polygon-to-chain loop builder (allocates output into caller arena)
typedef enum {
  EK_PHYS2D_CHAIN_OK = 0,
  EK_PHYS2D_CHAIN_OVERLAP,
  EK_PHYS2D_CHAIN_CORNER_TOUCH,
  EK_PHYS2D_CHAIN_EMPTY,
} ek_phys2d_chain_status_t;

typedef struct {
  ek_vec2_t *points;
  u32 count;
  bool is_loop;
} ek_phys2d_chain_loop_t;

typedef struct {
  ek_phys2d_chain_loop_t *chains;
  u32 chain_count;
  ek_phys2d_chain_status_t status;
} ek_phys2d_chain_build_result_t;

ek_phys2d_chain_build_result_t ek_phys2d_compute_chains(ek_arena_t *arena, const ek_phys2d_polygon_t *polygons, u32 count, f32 weld_tolerance, f32 linear_slop);

// ---------------------------------------------------------------------------
// Character Mover Pure Helpers

typedef struct {
  ek_vec2_t normal;
  f32 offset;
} ek_phys2d_plane_t;

typedef struct {
  ek_phys2d_plane_t plane;
  f32 push_limit;
  f32 push;
  bool clip_velocity;
} ek_phys2d_collision_plane_t;

typedef struct {
  ek_vec2_t translation;
  u32 iteration_count;
} ek_phys2d_plane_solver_result_t;

typedef struct {
  ek_phys2d_plane_t plane;
  ek_vec2_t point;
  bool hit;
} ek_phys2d_plane_result_t;

ek_phys2d_plane_solver_result_t ek_phys2d_solve_planes(ek_vec2_t target_delta, ek_phys2d_collision_plane_t *planes, u32 count, f32 linear_slop);
ek_vec2_t                   ek_phys2d_clip_vector(ek_vec2_t vector, const ek_phys2d_collision_plane_t *planes, u32 count);

// ---------------------------------------------------------------------------
// Standalone Dynamic Tree (SAH 32B sibling-pair BVH)

typedef struct ek_phys2d_tree ek_phys2d_tree_t;

typedef struct {
  u32 node_visits;
  u32 leaf_visits;
} ek_phys2d_tree_stats_t;

typedef struct {
  ek_phys2d_aabb_t box;
  ek_vec2_t translation;
  f32 max_fraction;
} ek_phys2d_box_cast_input_t;

typedef bool ek_phys2d_tree_query_cb_t(s32 proxy_id, u64 user_data, void *ctx);
typedef f32  ek_phys2d_tree_ray_cb_t(const ek_phys2d_ray_input_t *input, s32 proxy_id, u64 user_data, void *ctx);
typedef f32  ek_phys2d_tree_shape_cb_t(const ek_phys2d_shape_cast_input_t *input, s32 proxy_id, u64 user_data, void *ctx);
typedef f32  ek_phys2d_tree_box_cb_t(const ek_phys2d_box_cast_input_t *input, s32 proxy_id, u64 user_data, void *ctx);

ek_phys2d_tree_t      *ek_phys2d_tree_create(ek_arena_t *arena, u32 max_proxies);
s32                ek_phys2d_tree_create_proxy(ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, u64 category_bits, u64 user_data);
void               ek_phys2d_tree_destroy_proxy(ek_phys2d_tree_t *tree, s32 proxy_id);
void               ek_phys2d_tree_move_proxy(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb);
void               ek_phys2d_tree_enlarge_proxy(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb);
void               ek_phys2d_tree_set_category_bits(ek_phys2d_tree_t *tree, s32 proxy_id, u64 category_bits);
u64                ek_phys2d_tree_get_category_bits(const ek_phys2d_tree_t *tree, s32 proxy_id);
ek_phys2d_aabb_t       ek_phys2d_tree_get_aabb(const ek_phys2d_tree_t *tree, s32 proxy_id);
ek_phys2d_aabb_t       ek_phys2d_tree_get_root_bounds(const ek_phys2d_tree_t *tree);
u64                ek_phys2d_tree_get_byte_count(const ek_phys2d_tree_t *tree);
u64                ek_phys2d_tree_get_user_data(const ek_phys2d_tree_t *tree, s32 proxy_id);
u32                ek_phys2d_tree_get_height(const ek_phys2d_tree_t *tree);
u32                ek_phys2d_tree_get_proxy_count(const ek_phys2d_tree_t *tree);
f32                ek_phys2d_tree_get_area_ratio(const ek_phys2d_tree_t *tree);
u32                ek_phys2d_tree_rebuild(ek_phys2d_tree_t *tree, bool full_build);
void               ek_phys2d_tree_refit(ek_phys2d_tree_t *tree);
void               ek_phys2d_tree_validate(const ek_phys2d_tree_t *tree);
ek_phys2d_tree_stats_t ek_phys2d_tree_query(const ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, u64 mask_bits, ek_phys2d_tree_query_cb_t *cb, void *ctx);
ek_phys2d_tree_stats_t ek_phys2d_tree_ray_cast(const ek_phys2d_tree_t *tree, const ek_phys2d_ray_input_t *input, u64 mask_bits, ek_phys2d_tree_ray_cb_t *cb, void *ctx);
ek_phys2d_tree_stats_t ek_phys2d_tree_shape_cast(const ek_phys2d_tree_t *tree, const ek_phys2d_shape_cast_input_t *input, u64 mask_bits, ek_phys2d_tree_shape_cb_t *cb, void *ctx);
ek_phys2d_tree_stats_t ek_phys2d_tree_box_cast(const ek_phys2d_tree_t *tree, const ek_phys2d_box_cast_input_t *input, u64 mask_bits, ek_phys2d_tree_box_cb_t *cb, void *ctx);

// ---------------------------------------------------------------------------
// World, Bodies, Shapes, Chains, Joints, Events, Callbacks, Debug Draw

typedef struct ek_phys2d_world ek_phys2d_world_t;

// Callbacks
typedef bool ek_phys2d_custom_filter_fn_t(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, void *ctx);
// Pre-solve sees the new manifold (world-frame anchors from each body's origin, the normal from A to B) of a touching
// contact on a shape with pre-solve events; false drops the contact for this step. Runs on any lane: keep it pure.
typedef bool ek_phys2d_pre_solve_fn_t(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, const ek_phys2d_manifold_t *manifold, void *ctx);
typedef bool ek_phys2d_pre_continuous_fn_t(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx);
typedef bool ek_phys2d_overlap_cb_t(ek_phys2d_shape_h shape, void *ctx);
typedef f32  ek_phys2d_cast_cb_t(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx);
typedef bool ek_phys2d_plane_cb_t(ek_phys2d_shape_h shape, const ek_phys2d_plane_result_t *plane, void *ctx);

// World descriptor (all-zero valid; sensible defaults fill in any zero field).
typedef struct {
  ek_vec2_t gravity;                 // default: (0, -10) unless zero_gravity is true
  bool zero_gravity;                 // set true to explicitly request (0, 0) gravity
  f32 length_units_per_meter;        // default: 1.0
  f32 restitution_threshold;         // default: 1.0 * L
  u32 restitution_iterations;        // default: 2 (0 disables restitution pass, max 63)
  bool disable_restitution;          // set true to force 0 restitution iterations
  bool enable_restitution_propagation;
  f32 hit_event_threshold;           // default: 1.0 * L
  f32 contact_hertz;                 // default: 30.0
  f32 contact_damping_ratio;         // default: 10.0
  f32 contact_speed;                 // default: 3.0 * L
  f32 max_linear_speed;              // default: 400.0 * L
  bool disable_sleep;                // default false (sleep enabled)
  bool disable_continuous;           // default false (CCD enabled)
  // Fast dynamic bodies also sweep against dynamic and kinematic bodies (and each other), as bullets do and more:
  // costs a sweep per fast body against the dynamic tree. Off: Box2D's rule (fast bodies sweep against static ones).
  bool dynamic_continuous;
  bool disable_warm_starting;        // default false (warm-starting enabled)
  // Pool capacity budgets (0 = sensible defaults).
  u32 max_bodies;                    // default: 16384
  u32 max_shapes;                    // default: 32768
  u32 max_contacts;                  // default: 65536
  u32 max_joints;                    // default: 16384
  u32 max_islands;                   // default: 8192
  u32 max_chains;                    // default: 1024
  u32 max_sensors;                   // default: 1024
  u32 max_workers;                   // 0 = ek_lane_count(); fewer than the lanes: steps on one lane
  u64 (*clock_ns)(void);             // optional monotonic ns clock for ek_phys2d_world_profile (NULL = 0 ms)
  void *user_data;
} ek_phys2d_world_desc_t;

// Body descriptor (all-zero valid: static body at origin, identity rotation, sleep enabled).
typedef struct {
  ek_phys_body_type_t type;
  ek_vec2_t position;
  ek_phys2d_rot_t rotation;             // zeroed -> identity (1, 0)
  ek_vec2_t linear_velocity;
  f32 angular_velocity;
  f32 linear_damping;
  f32 angular_damping;
  f32 gravity_scale;                // 0 with !zero_gravity_scale -> 1.0
  bool zero_gravity_scale;
  f32 sleep_threshold;              // 0 -> 0.05 * L
  f32 safety_factor;                // 0 -> 0.5
  bool fixed_rotation;
  bool is_bullet;
  bool allow_fast_rotation;
  bool start_asleep;
  bool start_disabled;
  bool disable_sleep;
  bool disable_contact_recycling;
  const char *name;
  void *user_data;
} ek_phys2d_body_desc_t;

// Shape descriptor (all-zero valid: density=1, friction=0.6, default filter, updates body mass).
typedef struct {
  ek_phys_material_t material;      // zeroed friction/restitution -> friction=0.6 unless zero_friction
  bool zero_friction;
  f32 density;                      // 0 -> 1.0 unless zero_density
  bool zero_density;
  ek_phys_filter_t filter;          // zeroed category & mask -> default bits (the group index is kept)
  bool is_sensor;
  bool enable_sensor_events;
  bool enable_contact_events;
  bool enable_hit_events;
  bool enable_pre_solve_events;
  bool enable_custom_filtering;
  bool defer_body_mass;             // default false (updates body mass on create)
  bool skip_contact_creation;       // default false (invokes pair creation on static create)
  void *user_data;
} ek_phys2d_shape_desc_t;

// Chain descriptor
typedef struct {
  const ek_vec2_t *points;          // loop: >= 3 pts; open: >= 2 pts with has_ghosts, or >= 4 pts (first & last are ghosts)
  u32 count;
  ek_vec2_t ghost1;                 // leading ghost for open chain when has_ghosts is true
  ek_vec2_t ghost2;                 // trailing ghost for open chain when has_ghosts is true
  const ek_phys_material_t *materials; // optional; 1 shared material or `segment_count` materials
  u32 material_count;
  ek_phys_filter_t filter;
  bool is_loop;
  bool has_ghosts;
  bool enable_sensor_events;
  void *user_data;
} ek_phys2d_chain_desc_t;

// Explosions
typedef struct {
  u64 mask_bits;                    // shapes whose category is in it; 0 -> all
  ek_vec2_t position;
  f32 radius;
  f32 falloff;
  f32 impulse_per_length;
} ek_phys2d_explosion_t;

// ---------------------------------------------------------------------------
// All 10 Joint Types & Descriptors

typedef enum {
  EK_PHYS2D_JOINT_DISTANCE = 0,
  EK_PHYS2D_JOINT_FILTER,
  EK_PHYS2D_JOINT_MOTOR,
  EK_PHYS2D_JOINT_MOVER,
  EK_PHYS2D_JOINT_POGO,
  EK_PHYS2D_JOINT_PRISMATIC,
  EK_PHYS2D_JOINT_REVOLUTE,
  EK_PHYS2D_JOINT_WELD,
  EK_PHYS2D_JOINT_WHEEL,
  EK_PHYS2D_JOINT_MOTION_LOCK,
} ek_phys2d_joint_type_t;

typedef struct {
  ek_phys2d_body_h body_a;
  ek_phys2d_body_h body_b;
  ek_phys2d_transform_t local_frame_a;  // zeroed q -> identity
  ek_phys2d_transform_t local_frame_b;  // zeroed q -> identity
  f32 force_threshold;              // 0 -> FLT_MAX
  f32 torque_threshold;             // 0 -> FLT_MAX
  f32 constraint_hertz;             // 0 -> 60.0
  f32 constraint_damping_ratio;     // 0 -> 2.0
  f32 draw_scale;                   // 0 -> 1.0 * L
  bool collide_connected;
  void *user_data;
} ek_phys2d_joint_base_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  f32 length;                       // 0 -> 1.0 (or auto if <= 0)
  bool enable_spring;
  f32 lower_spring_force;           // 0 -> -FLT_MAX when !use_spring_force_clamps
  f32 upper_spring_force;           // 0 -> +FLT_MAX when !use_spring_force_clamps
  bool use_spring_force_clamps;
  f32 hertz;
  f32 damping_ratio;
  bool enable_limit;
  f32 min_length;
  f32 max_length;                   // 0 -> huge
  bool enable_motor;
  f32 max_motor_force;
  f32 motor_speed;
} ek_phys2d_distance_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
} ek_phys2d_filter_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  ek_vec2_t linear_velocity;
  f32 max_velocity_force;
  f32 angular_velocity;
  f32 max_velocity_torque;
  f32 linear_hertz;
  f32 linear_damping_ratio;
  f32 max_spring_force;
  f32 angular_hertz;
  f32 angular_damping_ratio;
  f32 max_spring_torque;
} ek_phys2d_motor_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  ek_vec2_t linear_velocity;
  ek_vec2_t max_velocity_force;
} ek_phys2d_mover_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  ek_vec2_t normal;                 // zeroed -> (0, 1)
  f32 rest_length;
  f32 hertz;
  f32 damping_ratio;
  f32 max_tension_force;
  f32 max_compression_force;
  f32 impulse;
  f32 velocity;
} ek_phys2d_pogo_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  bool enable_spring;
  f32 hertz;
  f32 damping_ratio;
  f32 target_translation;
  bool enable_limit;
  f32 lower_translation;
  f32 upper_translation;
  bool enable_motor;
  f32 max_motor_force;
  f32 motor_speed;
} ek_phys2d_prismatic_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  f32 target_angle;
  bool enable_spring;
  f32 hertz;
  f32 damping_ratio;
  bool enable_limit;
  f32 lower_angle;
  f32 upper_angle;
  bool enable_motor;
  f32 max_motor_torque;
  f32 motor_speed;
} ek_phys2d_revolute_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  f32 linear_hertz;
  f32 linear_damping_ratio;
  f32 angular_hertz;
  f32 angular_damping_ratio;
} ek_phys2d_weld_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  bool disable_spring;              // default false (spring enabled at 1 Hz, 0.7 zeta)
  f32 hertz;                        // 0 -> 1.0
  f32 damping_ratio;                // 0 -> 0.7
  bool enable_limit;
  f32 lower_translation;
  f32 upper_translation;
  bool enable_motor;
  f32 max_motor_torque;
  f32 motor_speed;
} ek_phys2d_wheel_joint_desc_t;

typedef struct {
  ek_phys2d_joint_base_t base;
  bool lock_linear_x;
  bool lock_linear_y;
} ek_phys2d_motion_lock_joint_desc_t;

// ---------------------------------------------------------------------------
// Events

typedef struct {
  ek_phys2d_transform_t transform;
  ek_phys2d_body_h body;
  void *user_data;
  bool fell_asleep;
} ek_phys2d_body_move_event_t;

typedef struct {
  const ek_phys2d_body_move_event_t *move_events;
  u32 move_count;
} ek_phys2d_body_events_t;

typedef struct {
  ek_phys2d_shape_h shape_a;
  ek_phys2d_shape_h shape_b;
  ek_phys2d_contact_h contact;
  ek_phys2d_manifold_t manifold;
} ek_phys2d_contact_begin_event_t;

typedef struct {
  ek_phys2d_shape_h shape_a;
  ek_phys2d_shape_h shape_b;
  ek_phys2d_contact_h contact;
} ek_phys2d_contact_end_event_t;

typedef struct {
  ek_phys2d_shape_h shape_a;
  ek_phys2d_shape_h shape_b;
  ek_phys2d_contact_h contact;
  ek_vec2_t point;
  ek_vec2_t normal;
  f32 approach_speed;
} ek_phys2d_contact_hit_event_t;

typedef struct {
  ek_phys2d_contact_h contact;
  ek_phys2d_shape_h shape_a;
  ek_phys2d_shape_h shape_b;
  ek_phys2d_manifold_t manifold;
} ek_phys2d_contact_data_t;

typedef struct {
  const ek_phys2d_contact_begin_event_t *begin_events;
  const ek_phys2d_contact_end_event_t *end_events;
  const ek_phys2d_contact_hit_event_t *hit_events;
  u32 begin_count;
  u32 end_count;
  u32 hit_count;
} ek_phys2d_contact_events_t;

typedef struct {
  ek_phys2d_shape_h sensor_shape;
  ek_phys2d_shape_h visitor_shape;
} ek_phys2d_sensor_touch_event_t;

typedef struct {
  const ek_phys2d_sensor_touch_event_t *begin_events;
  const ek_phys2d_sensor_touch_event_t *end_events;
  u32 begin_count;
  u32 end_count;
} ek_phys2d_sensor_events_t;

typedef struct {
  ek_phys2d_joint_h joint;
  void *user_data;
} ek_phys2d_joint_event_t;

typedef struct {
  const ek_phys2d_joint_event_t *events;
  u32 count;
} ek_phys2d_joint_events_t;

// Raycast closest result
typedef struct {
  ek_phys2d_shape_h shape;
  ek_vec2_t point;
  ek_vec2_t normal;
  f32 fraction;
  u32 node_visits;
  u32 leaf_visits;
  bool hit;
} ek_phys2d_ray_result_t;

// Debug Draw callback interface (pure L2, wired to ek_draw_* in L4)
typedef struct {
  void (*draw_polygon)(const ek_vec2_t *vertices, u32 count, ek_color_t color, void *ctx);
  void (*draw_solid_polygon)(ek_phys2d_transform_t xf, const ek_vec2_t *vertices, u32 count, f32 radius, ek_color_t color, void *ctx);
  void (*draw_circle)(ek_vec2_t center, f32 radius, ek_color_t color, void *ctx);
  void (*draw_solid_circle)(ek_phys2d_transform_t xf, f32 radius, ek_color_t color, void *ctx);
  void (*draw_solid_capsule)(ek_vec2_t p1, ek_vec2_t p2, f32 radius, ek_color_t color, void *ctx);
  void (*draw_line)(ek_vec2_t p1, ek_vec2_t p2, ek_color_t color, void *ctx);
  void (*draw_transform)(ek_phys2d_transform_t xf, void *ctx);
  void (*draw_point)(ek_vec2_t p, f32 size, ek_color_t color, void *ctx);
  void (*draw_string)(ek_vec2_t p, const char *text, ek_color_t color, void *ctx);
  ek_phys2d_aabb_t bounds;
  bool use_bounds;
  f32 force_scale;
  f32 joint_scale;
  u32 flags; // ek_phys_debug_flags_t bitmask
  void *ctx;
} ek_phys2d_debug_draw_t;

// ---------------------------------------------------------------------------
// World API

ek_phys2d_world_t      *ek_phys2d_world_create(ek_arena_t *arena, const ek_phys2d_world_desc_t *desc);
void                ek_phys2d_world_step(ek_phys2d_world_t *world, f32 dt, u32 sub_steps);
void                ek_phys2d_world_draw(ek_phys2d_world_t *world, const ek_phys2d_debug_draw_t *dd);
ek_phys2d_aabb_t        ek_phys2d_world_get_bounds(const ek_phys2d_world_t *world);
u64                 ek_phys2d_world_state_hash(const ek_phys2d_world_t *world);
ek_phys_profile_t   ek_phys2d_world_profile(const ek_phys2d_world_t *world);
ek_phys_counters_t  ek_phys2d_world_counters(const ek_phys2d_world_t *world);
u32                 ek_phys2d_world_get_awake_body_count(const ek_phys2d_world_t *world);
void                ek_phys2d_world_rebuild_static_tree(ek_phys2d_world_t *world);

void                ek_phys2d_world_set_gravity(ek_phys2d_world_t *world, ek_vec2_t gravity);
ek_vec2_t           ek_phys2d_world_get_gravity(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_contact_tuning(ek_phys2d_world_t *world, f32 hertz, f32 damping_ratio, f32 push_speed);
void                ek_phys2d_world_get_contact_tuning(const ek_phys2d_world_t *world, f32 *hertz, f32 *damping_ratio, f32 *push_speed);
void                ek_phys2d_world_set_restitution_threshold(ek_phys2d_world_t *world, f32 value);
f32                 ek_phys2d_world_get_restitution_threshold(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_restitution_iterations(ek_phys2d_world_t *world, u32 iterations);
u32                 ek_phys2d_world_get_restitution_iterations(const ek_phys2d_world_t *world);
void                ek_phys2d_world_enable_restitution_propagation(ek_phys2d_world_t *world, bool enable);
bool                ek_phys2d_world_is_restitution_propagation_enabled(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_hit_event_threshold(ek_phys2d_world_t *world, f32 value);
f32                 ek_phys2d_world_get_hit_event_threshold(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_recycle_distance(ek_phys2d_world_t *world, f32 distance);
f32                 ek_phys2d_world_get_recycle_distance(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_max_linear_speed(ek_phys2d_world_t *world, f32 max_linear_speed);
f32                 ek_phys2d_world_get_max_linear_speed(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_clock(ek_phys2d_world_t *world, u64 (*clock_ns)(void));
u64                 ek_phys2d_world_clock_ns(const ek_phys2d_world_t *world); // the clock now (0 without one): to time your own work alike
void                ek_phys2d_world_enable_sleep(ek_phys2d_world_t *world, bool enable);
bool                ek_phys2d_world_is_sleep_enabled(const ek_phys2d_world_t *world);
void                ek_phys2d_world_enable_continuous(ek_phys2d_world_t *world, bool enable);
bool                ek_phys2d_world_is_continuous_enabled(const ek_phys2d_world_t *world);
void                ek_phys2d_world_enable_dynamic_continuous(ek_phys2d_world_t *world, bool enable);
bool                ek_phys2d_world_is_dynamic_continuous_enabled(const ek_phys2d_world_t *world);
void                ek_phys2d_world_enable_warm_starting(ek_phys2d_world_t *world, bool enable);
bool                ek_phys2d_world_is_warm_starting_enabled(const ek_phys2d_world_t *world);
void                ek_phys2d_world_set_custom_filter(ek_phys2d_world_t *world, ek_phys2d_custom_filter_fn_t *fn, void *ctx);
void                ek_phys2d_world_set_pre_solve(ek_phys2d_world_t *world, ek_phys2d_pre_solve_fn_t *fn, void *ctx);
void                ek_phys2d_world_set_pre_continuous(ek_phys2d_world_t *world, ek_phys2d_pre_continuous_fn_t *fn, void *ctx);
void                ek_phys2d_world_set_friction_mix(ek_phys2d_world_t *world, ek_phys_mix_fn_t *fn);
void                ek_phys2d_world_set_restitution_mix(ek_phys2d_world_t *world, ek_phys_mix_fn_t *fn);
void                ek_phys2d_world_set_user_data(ek_phys2d_world_t *world, void *user_data);
void               *ek_phys2d_world_get_user_data(const ek_phys2d_world_t *world);

// World events (valid until next ek_phys2d_world_step)
ek_phys2d_body_events_t    ek_phys2d_world_body_events(const ek_phys2d_world_t *world);
ek_phys2d_contact_events_t ek_phys2d_world_contact_events(const ek_phys2d_world_t *world);
ek_phys2d_sensor_events_t  ek_phys2d_world_sensor_events(const ek_phys2d_world_t *world);
ek_phys2d_joint_events_t   ek_phys2d_world_joint_events(const ek_phys2d_world_t *world);

// World spatial queries & explosions
ek_phys2d_tree_stats_t ek_phys2d_world_overlap_aabb(const ek_phys2d_world_t *world, ek_phys2d_aabb_t aabb, ek_phys_query_filter_t filter, ek_phys2d_overlap_cb_t *cb, void *ctx);
// Shape and mover queries are relative to an origin (Box2D's): the proxy or capsule is given about it, the planes found
// come back about it, and the shapes are tested about it, so a query far from the world's origin keeps its precision.
ek_phys2d_tree_stats_t ek_phys2d_world_overlap_shape(const ek_phys2d_world_t *world, ek_vec2_t origin, const ek_phys2d_shape_proxy_t *proxy, ek_phys_query_filter_t filter, ek_phys2d_overlap_cb_t *cb, void *ctx);
ek_phys2d_tree_stats_t ek_phys2d_world_cast_ray(const ek_phys2d_world_t *world, ek_vec2_t origin, ek_vec2_t translation, ek_phys_query_filter_t filter, ek_phys2d_cast_cb_t *cb, void *ctx);
ek_phys2d_ray_result_t ek_phys2d_world_cast_ray_closest(const ek_phys2d_world_t *world, ek_vec2_t origin, ek_vec2_t translation, ek_phys_query_filter_t filter);
ek_phys2d_tree_stats_t ek_phys2d_world_cast_shape(const ek_phys2d_world_t *world, ek_vec2_t origin, const ek_phys2d_shape_proxy_t *proxy, ek_vec2_t translation, ek_phys_query_filter_t filter, ek_phys2d_cast_cb_t *cb, void *ctx);
f32                ek_phys2d_world_cast_mover(const ek_phys2d_world_t *world, ek_vec2_t origin, const ek_phys2d_capsule_t *mover, ek_vec2_t translation, ek_phys_query_filter_t filter);
void               ek_phys2d_world_collide_mover(const ek_phys2d_world_t *world, ek_vec2_t origin, const ek_phys2d_capsule_t *mover, ek_phys_query_filter_t filter, ek_phys2d_plane_cb_t *cb, void *ctx);
void               ek_phys2d_world_explode(ek_phys2d_world_t *world, const ek_phys2d_explosion_t *explosion);

// ---------------------------------------------------------------------------
// Body API

ek_phys2d_body_h        ek_phys2d_body_create(ek_phys2d_world_t *world, const ek_phys2d_body_desc_t *desc);
void                ek_phys2d_body_destroy(ek_phys2d_world_t *world, ek_phys2d_body_h body);
bool                ek_phys2d_body_valid(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_phys_body_type_t ek_phys2d_body_get_type(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_type(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_phys_body_type_t type);
ek_vec2_t           ek_phys2d_body_get_position(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_phys2d_rot_t         ek_phys2d_body_get_rotation(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_phys2d_transform_t   ek_phys2d_body_get_transform(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_transform(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t position, ek_phys2d_rot_t rotation);
ek_vec2_t           ek_phys2d_body_get_world_center(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_vec2_t           ek_phys2d_body_get_local_center(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_vec2_t           ek_phys2d_body_get_linear_velocity(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_angular_velocity(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_linear_velocity(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t v);
void                ek_phys2d_body_set_angular_velocity(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 w);
void                ek_phys2d_body_set_target_transform(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_phys2d_transform_t target, f32 time_step, bool wake);
void                ek_phys2d_body_apply_force(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t force, ek_vec2_t point, bool wake);
void                ek_phys2d_body_apply_force_to_center(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t force, bool wake);
void                ek_phys2d_body_apply_torque(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 torque, bool wake);
void                ek_phys2d_body_apply_linear_impulse(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t impulse, ek_vec2_t point, bool wake);
void                ek_phys2d_body_apply_linear_impulse_to_center(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t impulse, bool wake);
void                ek_phys2d_body_apply_angular_impulse(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 impulse, bool wake);
void                ek_phys2d_body_clear_forces(ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_mass(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_inertia(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_phys2d_mass_data_t   ek_phys2d_body_get_mass_data(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_mass_data(ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_phys2d_mass_data_t mass_data);
void                ek_phys2d_body_update_mass(ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_linear_damping(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 damping);
void                ek_phys2d_body_set_angular_damping(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 damping);
void                ek_phys2d_body_set_gravity_scale(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 scale);
void                ek_phys2d_body_set_bullet(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool is_bullet);
void                ek_phys2d_body_set_fixed_rotation(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool fixed);
bool                ek_phys2d_body_is_awake(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_awake(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool awake);
void                ek_phys2d_body_enable_sleep(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool enable);
void                ek_phys2d_body_enable(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool enable);
bool                ek_phys2d_body_is_enabled(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_user_data(ek_phys2d_world_t *world, ek_phys2d_body_h body, void *user_data);
void               *ek_phys2d_body_get_user_data(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
const c8           *ek_phys2d_body_get_name(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
u32                 ek_phys2d_body_get_shape_count(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
u32                 ek_phys2d_body_get_shapes(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_phys2d_shape_h *out_shapes, u32 capacity);
ek_vec2_t           ek_phys2d_body_world_point(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t local_point);
ek_vec2_t           ek_phys2d_body_local_point(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t world_point);
ek_phys2d_aabb_t        ek_phys2d_body_compute_aabb(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
ek_vec2_t           ek_phys2d_body_get_local_point_velocity(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t local_point);
ek_vec2_t           ek_phys2d_body_get_world_point_velocity(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t world_point);
ek_vec2_t           ek_phys2d_body_local_vector(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t world_vector);
ek_vec2_t           ek_phys2d_body_world_vector(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_vec2_t local_vector);
void                ek_phys2d_body_wake_touching(ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_linear_damping(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_angular_damping(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_gravity_scale(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
bool                ek_phys2d_body_is_sleep_enabled(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_sleep_threshold(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 threshold);
f32                 ek_phys2d_body_get_sleep_threshold(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_set_safety_factor(ek_phys2d_world_t *world, ek_phys2d_body_h body, f32 factor);
f32                 ek_phys2d_body_get_safety_factor(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
bool                ek_phys2d_body_is_fixed_rotation(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
bool                ek_phys2d_body_is_bullet(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_enable_contact_recycling(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool enable);
bool                ek_phys2d_body_is_contact_recycling_enabled(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
void                ek_phys2d_body_enable_contact_events(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool enable);
void                ek_phys2d_body_enable_hit_events(ek_phys2d_world_t *world, ek_phys2d_body_h body, bool enable);
void                ek_phys2d_body_set_name(ek_phys2d_world_t *world, ek_phys2d_body_h body, const c8 *name);
u32                 ek_phys2d_body_get_joint_count(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
u32                 ek_phys2d_body_get_joints(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_phys2d_joint_h *out_joints, u32 capacity);
u32                 ek_phys2d_body_get_contact_capacity(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
u32                 ek_phys2d_body_get_contact_data(const ek_phys2d_world_t *world, ek_phys2d_body_h body, ek_phys2d_contact_data_t *out_data, u32 capacity);
f32                 ek_phys2d_body_get_min_extent(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_max_extent(const ek_phys2d_world_t *world, ek_phys2d_body_h body);
f32                 ek_phys2d_body_get_max_extent_from_origin(const ek_phys2d_world_t *world, ek_phys2d_body_h body);

// ---------------------------------------------------------------------------
// Shape & Chain API

ek_phys2d_shape_h      ek_phys2d_shape_create_circle(ek_phys2d_world_t *world, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_circle_t *circle);
ek_phys2d_shape_h      ek_phys2d_shape_create_capsule(ek_phys2d_world_t *world, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_capsule_t *capsule);
ek_phys2d_shape_h      ek_phys2d_shape_create_segment(ek_phys2d_world_t *world, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_segment_t *segment);
ek_phys2d_shape_h      ek_phys2d_shape_create_polygon(ek_phys2d_world_t *world, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_polygon_t *polygon);
ek_phys2d_shape_h      ek_phys2d_shape_create_chain_segment(ek_phys2d_world_t *world, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_chain_segment_t *chain_segment);
void               ek_phys2d_shape_set_chain_segment(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys2d_chain_segment_t *chain_segment);
ek_phys2d_chain_h      ek_phys2d_shape_get_parent_chain(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_destroy(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, bool update_body_mass);
bool               ek_phys2d_shape_valid(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_shape_type_t ek_phys2d_shape_get_type(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_body_h       ek_phys2d_shape_get_body(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
bool               ek_phys2d_shape_is_sensor(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_density(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, f32 density, bool update_body_mass);
f32                ek_phys2d_shape_get_density(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_friction(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, f32 friction);
f32                ek_phys2d_shape_get_friction(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_restitution(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, f32 restitution);
f32                ek_phys2d_shape_get_restitution(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_user_material(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, u32 user_material_id);
u32                ek_phys2d_shape_get_user_material(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_material(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys_material_t *material);
ek_phys_material_t ek_phys2d_shape_get_material(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_filter(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, ek_phys_filter_t filter);
ek_phys_filter_t   ek_phys2d_shape_get_filter(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_circle_t     ek_phys2d_shape_get_circle(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_capsule_t    ek_phys2d_shape_get_capsule(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_segment_t    ek_phys2d_shape_get_segment(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_polygon_t    ek_phys2d_shape_get_polygon(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_chain_segment_t ek_phys2d_shape_get_chain_segment(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_set_circle(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys2d_circle_t *circle);
void               ek_phys2d_shape_set_capsule(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys2d_capsule_t *capsule);
void               ek_phys2d_shape_set_segment(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys2d_segment_t *segment);
void               ek_phys2d_shape_set_polygon(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys2d_polygon_t *polygon);
void               ek_phys2d_shape_enable_sensor_events(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, bool enable);
bool               ek_phys2d_shape_are_sensor_events_enabled(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_enable_contact_events(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, bool enable);
bool               ek_phys2d_shape_are_contact_events_enabled(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_enable_hit_events(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, bool enable);
bool               ek_phys2d_shape_are_hit_events_enabled(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
void               ek_phys2d_shape_enable_pre_solve_events(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, bool enable);
bool               ek_phys2d_shape_are_pre_solve_events_enabled(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_aabb_t       ek_phys2d_shape_get_aabb(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
ek_phys2d_mass_data_t  ek_phys2d_shape_compute_mass_data(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
u32                ek_phys2d_shape_get_contact_capacity(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
u32                ek_phys2d_shape_get_contact_data(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape, ek_phys2d_contact_data_t *out_data, u32 capacity);
u32                ek_phys2d_shape_get_sensor_capacity(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);
u32                ek_phys2d_shape_get_sensor_data(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape, ek_phys2d_shape_h *out_visitors, u32 capacity);
bool               ek_phys2d_shape_test_point(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape, ek_vec2_t point);
ek_phys2d_cast_output_t ek_phys2d_shape_ray_cast(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape, const ek_phys2d_ray_input_t *input);
ek_vec2_t          ek_phys2d_shape_closest_point(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape, ek_vec2_t target);
void               ek_phys2d_shape_apply_wind(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, ek_vec2_t wind, f32 drag, f32 lift, bool wake);
void               ek_phys2d_shape_set_user_data(ek_phys2d_world_t *world, ek_phys2d_shape_h shape, void *user_data);
void              *ek_phys2d_shape_get_user_data(const ek_phys2d_world_t *world, ek_phys2d_shape_h shape);

bool               ek_phys2d_contact_valid(const ek_phys2d_world_t *world, ek_phys2d_contact_h contact);
ek_phys2d_contact_data_t ek_phys2d_contact_get_data(const ek_phys2d_world_t *world, ek_phys2d_contact_h contact);

ek_phys2d_chain_h      ek_phys2d_chain_create(ek_phys2d_world_t *world, ek_phys2d_body_h body, const ek_phys2d_chain_desc_t *desc);
void               ek_phys2d_chain_destroy(ek_phys2d_world_t *world, ek_phys2d_chain_h chain);
bool               ek_phys2d_chain_valid(const ek_phys2d_world_t *world, ek_phys2d_chain_h chain);
u32                ek_phys2d_chain_segment_count(const ek_phys2d_world_t *world, ek_phys2d_chain_h chain);
u32                ek_phys2d_chain_get_segments(const ek_phys2d_world_t *world, ek_phys2d_chain_h chain, ek_phys2d_shape_h *out_segments, u32 capacity);
void               ek_phys2d_chain_set_all_materials(ek_phys2d_world_t *world, ek_phys2d_chain_h chain, const ek_phys_material_t *material);
void               ek_phys2d_chain_set_material(ek_phys2d_world_t *world, ek_phys2d_chain_h chain, const ek_phys_material_t *material, u32 segment_index);
ek_phys_material_t ek_phys2d_chain_get_material(const ek_phys2d_world_t *world, ek_phys2d_chain_h chain, u32 segment_index);

// ---------------------------------------------------------------------------
// Joint API (All 10 Types)

ek_phys2d_joint_h      ek_phys2d_joint_create_distance(ek_phys2d_world_t *world, const ek_phys2d_distance_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_filter(ek_phys2d_world_t *world, const ek_phys2d_filter_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_motor(ek_phys2d_world_t *world, const ek_phys2d_motor_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_mover(ek_phys2d_world_t *world, const ek_phys2d_mover_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_pogo(ek_phys2d_world_t *world, const ek_phys2d_pogo_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_prismatic(ek_phys2d_world_t *world, const ek_phys2d_prismatic_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_revolute(ek_phys2d_world_t *world, const ek_phys2d_revolute_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_weld(ek_phys2d_world_t *world, const ek_phys2d_weld_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_wheel(ek_phys2d_world_t *world, const ek_phys2d_wheel_joint_desc_t *desc);
ek_phys2d_joint_h      ek_phys2d_joint_create_motion_lock(ek_phys2d_world_t *world, const ek_phys2d_motion_lock_joint_desc_t *desc);
void               ek_phys2d_joint_destroy(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool wake_attached);
bool               ek_phys2d_joint_valid(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
ek_phys2d_joint_type_t ek_phys2d_joint_get_type(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
ek_phys2d_body_h       ek_phys2d_joint_get_body_a(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
ek_phys2d_body_h       ek_phys2d_joint_get_body_b(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
ek_phys2d_transform_t  ek_phys2d_joint_get_local_frame_a(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
ek_phys2d_transform_t  ek_phys2d_joint_get_local_frame_b(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void               ek_phys2d_joint_set_local_frame_a(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, ek_phys2d_transform_t local_frame);
void               ek_phys2d_joint_set_local_frame_b(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, ek_phys2d_transform_t local_frame);
void               ek_phys2d_joint_wake_bodies(ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
ek_vec2_t          ek_phys2d_joint_get_constraint_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32                ek_phys2d_joint_get_constraint_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void              *ek_phys2d_joint_get_user_data(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void               ek_phys2d_joint_set_user_data(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, void *user_data);
// Whether the two bodies' shapes collide; turning it off destroys their contacts.
void               ek_phys2d_joint_set_collide_connected(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool collide);
bool               ek_phys2d_joint_get_collide_connected(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
// How far the joint is from satisfied: anchors apart (length units) and angle off its limits (radians).
f32                ek_phys2d_joint_get_linear_separation(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32                ek_phys2d_joint_get_angular_separation(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
// The stiffness of the joint's hard constraints (defaults from the world's joint hertz and damping ratio).
void               ek_phys2d_joint_set_constraint_tuning(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 hertz, f32 damping_ratio);
void               ek_phys2d_joint_get_constraint_tuning(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 *hertz, f32 *damping_ratio);
// Joint events fire when the constraint force or torque passes these.
void               ek_phys2d_joint_set_force_threshold(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 threshold);
f32                ek_phys2d_joint_get_force_threshold(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void               ek_phys2d_joint_set_torque_threshold(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 threshold);
f32                ek_phys2d_joint_get_torque_threshold(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Joint runtime controls: Box2D's, named after it (b2RevoluteJoint_SetTargetMotorSpeed is
// ek_phys2d_revolute_set_target_motor_speed). Setters store what they are given, as Box2D's do.
// Distance joints
void ek_phys2d_distance_set_rest_length(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 length);
f32  ek_phys2d_distance_get_rest_length(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_enable_spring(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_distance_is_spring_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_set_spring_force_range(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 lower_force, f32 upper_force);
void ek_phys2d_distance_get_spring_force_range(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 *lower_force, f32 *upper_force);
void ek_phys2d_distance_set_spring_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_distance_get_spring_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_set_spring_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_distance_get_spring_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_distance_get_spring_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_enable_limit(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_distance_is_limit_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
// Clamped to [linear slop, huge] and sorted.
void ek_phys2d_distance_set_limits(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 min_length, f32 max_length);
f32  ek_phys2d_distance_get_lower_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_distance_get_upper_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
// The distance between the anchors now (0 while the world steps).
f32  ek_phys2d_distance_get_current_length(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_enable_motor(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_distance_is_motor_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_set_target_motor_speed(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_distance_get_target_motor_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_distance_set_max_motor_force(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_distance_get_max_motor_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_distance_get_current_motor_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Motor joints
void ek_phys2d_motor_set_linear_velocity(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, ek_vec2_t value);
ek_vec2_t ek_phys2d_motor_get_linear_velocity(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_angular_velocity(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_angular_velocity(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_max_velocity_force(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_max_velocity_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_max_velocity_torque(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_max_velocity_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_linear_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_linear_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_linear_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_linear_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_angular_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_angular_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_angular_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_angular_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_max_spring_force(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_max_spring_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_motor_set_max_spring_torque(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_motor_get_max_spring_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Mover joints
void ek_phys2d_mover_set_linear_velocity(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, ek_vec2_t value);
ek_vec2_t ek_phys2d_mover_get_linear_velocity(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_mover_set_max_velocity_force(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, ek_vec2_t value);
ek_vec2_t ek_phys2d_mover_get_max_velocity_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Pogo joints
void ek_phys2d_pogo_set_rest_length(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_pogo_get_rest_length(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_pogo_set_spring_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_pogo_get_spring_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_pogo_set_spring_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_pogo_get_spring_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_pogo_get_current_length(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_pogo_get_current_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_pogo_get_impulse(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Prismatic joints
void ek_phys2d_prismatic_enable_spring(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_prismatic_is_spring_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_set_spring_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_prismatic_get_spring_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_set_spring_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_prismatic_get_spring_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_set_target_translation(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_prismatic_get_target_translation(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_enable_limit(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_prismatic_is_limit_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_set_limits(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 lower, f32 upper);
f32  ek_phys2d_prismatic_get_lower_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_prismatic_get_upper_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_enable_motor(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_prismatic_is_motor_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_set_target_motor_speed(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_prismatic_get_target_motor_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_prismatic_set_max_motor_force(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_prismatic_get_max_motor_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_prismatic_get_current_translation(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_prismatic_get_current_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_prismatic_get_current_motor_force(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Revolute joints
void ek_phys2d_revolute_enable_spring(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_revolute_is_spring_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_set_spring_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_revolute_get_spring_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_set_spring_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_revolute_get_spring_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_set_target_angle(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_revolute_get_target_angle(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_enable_limit(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_revolute_is_limit_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
// Sorted and clamped to +-0.99 pi.
void ek_phys2d_revolute_set_limits(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 lower, f32 upper);
f32  ek_phys2d_revolute_get_lower_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_revolute_get_upper_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_enable_motor(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_revolute_is_motor_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_set_target_motor_speed(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_revolute_get_target_motor_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_revolute_set_max_motor_torque(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_revolute_get_max_motor_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_revolute_get_current_angle(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_revolute_get_current_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_revolute_get_current_motor_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Weld joints
void ek_phys2d_weld_set_linear_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_weld_get_linear_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_weld_set_linear_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_weld_get_linear_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_weld_set_angular_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_weld_get_angular_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_weld_set_angular_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_weld_get_angular_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

// Motion lock joints (axis 0 is x, 1 is y)
void ek_phys2d_motion_lock_enable_linear_lock(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, u32 axis, bool enable);
bool ek_phys2d_motion_lock_is_linear_lock_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint, u32 axis);

// Wheel joints
void ek_phys2d_wheel_enable_spring(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_wheel_is_spring_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_set_spring_hertz(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_wheel_get_spring_hertz(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_set_spring_damping_ratio(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_wheel_get_spring_damping_ratio(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_enable_limit(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_wheel_is_limit_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_set_limits(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 lower, f32 upper);
f32  ek_phys2d_wheel_get_lower_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32  ek_phys2d_wheel_get_upper_limit(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_enable_motor(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, bool enable);
bool ek_phys2d_wheel_is_motor_enabled(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_set_target_motor_speed(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_wheel_get_target_motor_speed(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
void ek_phys2d_wheel_set_max_motor_torque(ek_phys2d_world_t *world, ek_phys2d_joint_h joint, f32 value);
f32 ek_phys2d_wheel_get_max_motor_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);
f32 ek_phys2d_wheel_get_current_motor_torque(const ek_phys2d_world_t *world, ek_phys2d_joint_h joint);

#endif
