#ifndef EK_MATH_H
#define EK_MATH_H

#include "base/ek_base.h"

// Scalar math. sqrt is one instruction everywhere (sqrtss, f32.sqrt). sin and
// cos are our own: on wasm the builtins become calls into JS Math, a boundary
// crossing per call, and ours inline on every platform and give the same bits
// everywhere (useful for lockstep later). pow stays a builtin (libm natively,
// a JS import on wasm): keep it out of hot loops. The 3D section (vec3, mat4,
// quaternions, bounds, rays) is at the end.
static inline f32 ek_sqrtf(f32 x) { return __builtin_sqrtf(x); }
static inline f32 ek_absf(f32 x) { return __builtin_fabsf(x); }
static inline f32 ek_floorf(f32 x) { return __builtin_floorf(x); } // a wasm instruction, as are trunc and abs
static inline f32 ek_fmodf(f32 x, f32 y) { return x - __builtin_truncf(x / y) * y; } // C fmodf: the sign of x
static inline f32 ek_powf(f32 x, f32 y) { return __builtin_powf(x, y); }
static inline f32 ek_ceilf(f32 x) { return __builtin_ceilf(x); }   // a wasm instruction
static inline f64 ek_sqrt(f64 x) { return __builtin_sqrt(x); }     // f64.sqrt
static inline f64 ek_abs(f64 x) { return __builtin_fabs(x); }
static inline f64 ek_floor(f64 x) { return __builtin_floor(x); }

// asin on [-0.5, 0.5] (Cephes asinf), within ~2 ulp.
static inline f32 ek_asin_poly(f32 x) {
  f32 z = x * x;
  return x + x * z * ((((4.2163199048e-2f * z + 2.4181311049e-2f) * z + 4.5470025998e-2f) * z + 7.4953002686e-2f) * z +
                      1.6666752422e-1f);
}

// acos(x) for x in [-1, 1] (clamped), ours for the same reason as sin and cos.
static inline f32 ek_acosf(f32 x) {
  x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
  if (x > 0.5f) return 2.0f * ek_asin_poly(__builtin_sqrtf(0.5f * (1.0f - x)));
  if (x < -0.5f) return 3.14159265358979323846f - 2.0f * ek_asin_poly(__builtin_sqrtf(0.5f * (1.0f + x)));
  return 1.57079632679489661923f - ek_asin_poly(x);
}

// 2^x, ours (pow and exp are JS imports on wasm): the integer part into the
// exponent, the fraction by its series (relative error under 1e-5). Easing
// and fades; 0 below 2^-126.
static inline f32 ek_exp2f(f32 x) {
  if (x < -126.0f) return 0.0f;
  if (x > 127.0f) x = 127.0f;
  f32 fl = __builtin_floorf(x), f = x - fl;
  f32 p = 1.0f + f * (0.693147181f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f +
          f * (0.00133335581f + f * 0.000154035304f)))));
  u32 bits = (u32)((s32)fl + 127) << 23;
  f32 scale;
  __builtin_memcpy(&scale, &bits, 4);
  return p * scale;
}

// log2(x), ours for the same reason: the exponent, and the mantissa about 1
// by the series of atanh (error under 2e-7). -127 for 0 and below.
static inline f32 ek_log2f(f32 x) {
  if (!(x > 1.17549435e-38f)) return -127.0f;
  u32 bits;
  __builtin_memcpy(&bits, &x, 4);
  s32 e = (s32)(bits >> 23) - 127;
  bits = (bits & 0x7FFFFFu) | 0x3F800000u;
  f32 m;
  __builtin_memcpy(&m, &bits, 4);
  if (m > 1.41421356f) {
    m *= 0.5f;
    e++;
  }
  f32 s = (m - 1.0f) / (m + 1.0f), z = s * s;
  return (f32)e + s * (2.885390082f + z * (0.9617966939f + z * (0.5770780164f + z * (0.4121985831f + z * 0.3205989f))));
}

// asin(x) for x in [-1, 1] (clamped).
static inline f32 ek_asinf(f32 x) {
  x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
  f32 a = x < 0.0f ? -x : x;
  f32 r = a <= 0.5f ? ek_asin_poly(a) : 1.57079632679489661923f - 2.0f * ek_asin_poly(__builtin_sqrtf(0.5f * (1.0f - a)));
  return x < 0.0f ? -r : r;
}

// atan (Cephes atanf: the argument folded below tan(pi/8), then a
// polynomial), within ~2 ulp.
static inline f32 ek_atanf(f32 x) {
  f32 a = x < 0.0f ? -x : x, base = 0.0f;
  if (a > 2.414213562373095f) {
    base = 1.57079632679489661923f;
    a = -1.0f / a;
  } else if (a > 0.4142135623730950f) {
    base = 0.78539816339744830962f;
    a = (a - 1.0f) / (a + 1.0f);
  }
  f32 z = a * a;
  f32 r = base + ((((8.05374449538e-2f * z - 1.38776856032e-1f) * z + 1.99777106478e-1f) * z - 3.33329491539e-1f) * z * a + a);
  return x < 0.0f ? -r : r;
}

// The angle of (x, y) from +x, in (-pi, pi]; 0 at the origin.
static inline f32 ek_atan2f(f32 y, f32 x) {
  if (x == 0.0f) return y > 0.0f ? 1.57079632679489661923f : y < 0.0f ? -1.57079632679489661923f : 0.0f;
  f32 a = ek_atanf(y / x);
  if (x < 0.0f) a += y < 0.0f ? -3.14159265358979323846f : 3.14159265358979323846f;
  return a;
}

// The real cube root (negative for negative x): a bit-level guess, then
// Newton steps.
static inline f32 ek_cbrtf(f32 x) {
  if (x == 0.0f) return 0.0f;
  f32 a = x < 0.0f ? -x : x;
  u32 bits;
  __builtin_memcpy(&bits, &a, 4);
  bits = bits / 3u + 709921077u; // exponent / 3, roughly
  f32 y;
  __builtin_memcpy(&y, &bits, 4);
  for (u32 i = 0; i < 3; i++) y = y - (y * y * y - a) / (3.0f * y * y);
  return x < 0.0f ? -y : y;
}

// x = k * pi/2 + r with |r| <= pi/4; quadrant = k & 3. Cody-Waite with pi/2 in
// three parts (Cephes): the first has 9 significant bits, so k * part stays
// exact for |k| < 2^15. Within ~1e-7 of libm for |x| up to ~1e4.
static inline f32 ek_trig_reduce(f32 x, s32 *quadrant) {
  f32 kf = (f32)(s32)(x * 0.63661977236758134f + (x >= 0.0f ? 0.5f : -0.5f));
  *quadrant = (s32)kf & 3;
  return ((x - kf * 1.5703125f) - kf * 4.837512969970703125e-4f) - kf * 7.54978995489188216e-8f;
}

// Minimax polynomials on [-pi/4, pi/4] (Cephes sinf/cosf).
static inline f32 ek_sin_poly(f32 r) {
  f32 r2 = r * r;
  return r + r * r2 * (-1.6666654611e-1f + r2 * (8.3321608736e-3f + r2 * -1.9515295891e-4f));
}

static inline f32 ek_cos_poly(f32 r) {
  f32 r2 = r * r;
  return 1.0f - 0.5f * r2 + r2 * r2 * (4.166664568298827e-2f + r2 * (-1.388731625493765e-3f + r2 * 2.443315711809948e-5f));
}

static inline f32 ek_sinf(f32 x) {
  s32 q;
  f32 r = ek_trig_reduce(x, &q);
  f32 v = (q & 1) ? ek_cos_poly(r) : ek_sin_poly(r);
  return (q & 2) ? -v : v;
}

static inline f32 ek_cosf(f32 x) {
  s32 q;
  f32 r = ek_trig_reduce(x, &q);
  f32 v = (q & 1) ? ek_sin_poly(r) : ek_cos_poly(r);
  return ((q + 1) & 2) ? -v : v;
}

// Both, from one reduction: the same values as ek_sinf and ek_cosf.
static inline void ek_sincosf(f32 x, f32 *sine, f32 *cosine) {
  s32 q;
  f32 r = ek_trig_reduce(x, &q);
  f32 s = ek_sin_poly(r), c = ek_cos_poly(r);
  f32 sv = (q & 1) ? c : s, cv = (q & 1) ? s : c;
  *sine = (q & 2) ? -sv : sv;
  *cosine = ((q + 1) & 2) ? -cv : cv;
}

// tan from one reduction: odd quadrants are -cot(r).
static inline f32 ek_tanf(f32 x) {
  s32 q;
  f32 r = ek_trig_reduce(x, &q);
  f32 s = ek_sin_poly(r), c = ek_cos_poly(r);
  return (q & 1) ? -c / s : s / c;
}

#define EK_PI 3.14159265358979323846f

typedef struct {
  f32 x, y;
} ek_vec2_t;

// Axis-aligned, from its top-left corner.
typedef struct {
  f32 x, y, width, height;
} ek_rect_t;

// sRGB, straight (not premultiplied) alpha, like CSS.
typedef struct {
  u8 r, g, b, a;
} ek_color_t;

#define EK_COLOR(r, g, b, a) ((ek_color_t){ (r), (g), (b), (a) })
#define EK_BLANK     EK_COLOR(0, 0, 0, 0)
#define EK_BLACK     EK_COLOR(0, 0, 0, 255)
#define EK_WHITE     EK_COLOR(255, 255, 255, 255)
#define EK_GRAY      EK_COLOR(130, 130, 130, 255)
#define EK_DARKGRAY  EK_COLOR(80, 80, 80, 255)
#define EK_LIGHTGRAY EK_COLOR(200, 200, 200, 255)
#define EK_RED       EK_COLOR(230, 41, 55, 255)
#define EK_ORANGE    EK_COLOR(255, 161, 0, 255)
#define EK_YELLOW    EK_COLOR(253, 249, 0, 255)
#define EK_GREEN     EK_COLOR(0, 228, 48, 255)
#define EK_SKYBLUE   EK_COLOR(102, 191, 255, 255)
#define EK_BLUE      EK_COLOR(0, 121, 241, 255)
#define EK_PURPLE    EK_COLOR(200, 122, 255, 255)
#define EK_MAGENTA   EK_COLOR(255, 0, 255, 255)

// A 2D camera: the world point target appears at offset
// on screen, turned by rotation degrees (clockwise on a y-down screen) and
// scaled by zoom (0 counts as 1).
typedef struct {
  ek_vec2_t offset; // screen pixels
  ek_vec2_t target; // world units
  f32 rotation;     // degrees
  f32 zoom;
} ek_camera2d_t;

// screen = m * world: x' = m[0] x + m[1] y + m[2], y' = m[3] x + m[4] y + m[5].
static inline void ek_camera2d_matrix(const ek_camera2d_t *cam, f32 m[6]) {
  f32 zoom = cam->zoom != 0.0f ? cam->zoom : 1.0f;
  f32 a = cam->rotation * (EK_PI / 180.0f);
  f32 c = ek_cosf(a) * zoom, s = ek_sinf(a) * zoom;
  m[0] = c;
  m[1] = -s;
  m[2] = cam->offset.x - (c * cam->target.x - s * cam->target.y);
  m[3] = s;
  m[4] = c;
  m[5] = cam->offset.y - (s * cam->target.x + c * cam->target.y);
}

static inline ek_vec2_t ek_camera2d_to_screen(const ek_camera2d_t *cam, ek_vec2_t world) {
  f32 m[6];
  ek_camera2d_matrix(cam, m);
  return (ek_vec2_t){ m[0] * world.x + m[1] * world.y + m[2], m[3] * world.x + m[4] * world.y + m[5] };
}

// A camera that shows the world from (0, 0) to size whole on a screen of screen pixels: as large as fits, centred.
// Scenes laid out for one window size fit any other (and any content scale) with it.
static inline ek_camera2d_t ek_camera2d_fit(ek_vec2_t size, ek_vec2_t screen) {
  f32 zoom = size.x > 0.0f && size.y > 0.0f ? EK_MIN(screen.x / size.x, screen.y / size.y) : 1.0f;
  return (ek_camera2d_t){ .offset = { screen.x * 0.5f, screen.y * 0.5f }, .target = { size.x * 0.5f, size.y * 0.5f },
                          .zoom = zoom > 0.0f ? zoom : 1.0f };
}

static inline ek_vec2_t ek_camera2d_to_world(const ek_camera2d_t *cam, ek_vec2_t screen) {
  f32 zoom = cam->zoom != 0.0f ? cam->zoom : 1.0f;
  f32 a = cam->rotation * (EK_PI / 180.0f);
  f32 c = ek_cosf(a), s = ek_sinf(a);
  f32 x = (screen.x - cam->offset.x) / zoom, y = (screen.y - cam->offset.y) / zoom;
  return (ek_vec2_t){ c * x + s * y + cam->target.x, -s * x + c * y + cam->target.y };
}

// The world a camera shows on a screen of screen pixels: the box round it when the camera is turned. For drawing only
// what is seen (ek_draw_tilemap).
static inline ek_rect_t ek_camera2d_bounds(const ek_camera2d_t *cam, ek_vec2_t screen) {
  ek_vec2_t lo = { 0, 0 }, hi = { 0, 0 };
  for (u32 i = 0; i < 4; i++) {
    ek_vec2_t p = ek_camera2d_to_world(cam, (ek_vec2_t){ i & 1u ? screen.x : 0.0f, i & 2u ? screen.y : 0.0f });
    lo = i ? (ek_vec2_t){ EK_MIN(lo.x, p.x), EK_MIN(lo.y, p.y) } : p;
    hi = i ? (ek_vec2_t){ EK_MAX(hi.x, p.x), EK_MAX(hi.y, p.y) } : p;
  }
  return (ek_rect_t){ lo.x, lo.y, hi.x - lo.x, hi.y - lo.y };
}

// Splines: a segment's point at t in 0..1.
typedef enum {
  EK_SPLINE_LINEAR = 0,       // through every point
  EK_SPLINE_BASIS,            // B-spline: near the points, not through them; 4 points a segment, sliding by 1
  EK_SPLINE_CATMULL_ROM,      // through the points; 4 a segment (the outer two steer), sliding by 1
  EK_SPLINE_BEZIER_QUADRATIC, // point, control, point, control, point...: 3 points, then 2 more a segment
  EK_SPLINE_BEZIER_CUBIC,     // point, control, control, point...: 4 points, then 3 more a segment
} ek_spline_t;

static inline ek_vec2_t ek_lerp2(ek_vec2_t a, ek_vec2_t b, f32 t) {
  return (ek_vec2_t){ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t };
}

static inline ek_vec2_t ek_bezier_quadratic(ek_vec2_t p0, ek_vec2_t c, ek_vec2_t p1, f32 t) {
  f32 u = 1.0f - t;
  return (ek_vec2_t){ u * u * p0.x + 2.0f * u * t * c.x + t * t * p1.x, u * u * p0.y + 2.0f * u * t * c.y + t * t * p1.y };
}

static inline ek_vec2_t ek_bezier_cubic(ek_vec2_t p0, ek_vec2_t c0, ek_vec2_t c1, ek_vec2_t p1, f32 t) {
  f32 u = 1.0f - t, a = u * u * u, b = 3.0f * u * u * t, c = 3.0f * u * t * t, d = t * t * t;
  return (ek_vec2_t){ a * p0.x + b * c0.x + c * c1.x + d * p1.x, a * p0.y + b * c0.y + c * c1.y + d * p1.y };
}

// The segment from p1 to p2.
static inline ek_vec2_t ek_catmull_rom(ek_vec2_t p0, ek_vec2_t p1, ek_vec2_t p2, ek_vec2_t p3, f32 t) {
  f32 t2 = t * t, t3 = t2 * t;
  f32 a = -0.5f * t3 + t2 - 0.5f * t, b = 1.5f * t3 - 2.5f * t2 + 1.0f, c = -1.5f * t3 + 2.0f * t2 + 0.5f * t,
      d = 0.5f * t3 - 0.5f * t2;
  return (ek_vec2_t){ a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y };
}

// The uniform cubic B-spline segment between p1 and p2 (it doesn't touch them).
static inline ek_vec2_t ek_bspline(ek_vec2_t p0, ek_vec2_t p1, ek_vec2_t p2, ek_vec2_t p3, f32 t) {
  f32 t2 = t * t, t3 = t2 * t, u = 1.0f - t;
  f32 a = u * u * u / 6.0f, b = (3.0f * t3 - 6.0f * t2 + 4.0f) / 6.0f, c = (-3.0f * t3 + 3.0f * t2 + 3.0f * t + 1.0f) / 6.0f,
      d = t3 / 6.0f;
  return (ek_vec2_t){ a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y };
}

// Segment i of a spline over points: i from 0 to ek_spline_segments(kind, count) - 1.
static inline u32 ek_spline_segments(ek_spline_t kind, u32 count) {
  switch (kind) {
    case EK_SPLINE_LINEAR: return count >= 2 ? count - 1u : 0u;
    case EK_SPLINE_BASIS:
    case EK_SPLINE_CATMULL_ROM: return count >= 4 ? count - 3u : 0u;
    case EK_SPLINE_BEZIER_QUADRATIC: return count >= 3 ? (count - 1u) / 2u : 0u;
    case EK_SPLINE_BEZIER_CUBIC: return count >= 4 ? (count - 1u) / 3u : 0u;
  }
  return 0;
}

static inline ek_vec2_t ek_spline_point(ek_spline_t kind, const ek_vec2_t *points, u32 segment, f32 t) {
  const ek_vec2_t *p = points;
  switch (kind) {
    case EK_SPLINE_LINEAR: return ek_lerp2(p[segment], p[segment + 1u], t);
    case EK_SPLINE_BASIS: return ek_bspline(p[segment], p[segment + 1u], p[segment + 2u], p[segment + 3u], t);
    case EK_SPLINE_CATMULL_ROM: return ek_catmull_rom(p[segment], p[segment + 1u], p[segment + 2u], p[segment + 3u], t);
    case EK_SPLINE_BEZIER_QUADRATIC:
      return ek_bezier_quadratic(p[segment * 2u], p[segment * 2u + 1u], p[segment * 2u + 2u], t);
    case EK_SPLINE_BEZIER_CUBIC:
      return ek_bezier_cubic(p[segment * 3u], p[segment * 3u + 1u], p[segment * 3u + 2u], p[segment * 3u + 3u], t);
  }
  return p[0];
}

// ---------------------------------------------------------------------------
// Curves: the one form text, Slug and vector shapes share. A quadratic
// Bézier p0 -> p2 with control p1, or a line (p1 its midpoint).
typedef struct {
  ek_vec2_t p0, p1, p2; // p1 is the control point; for a line it is the midpoint
  bool line;
} ek_curve_t;

// A cubic as quadratics within tolerance: one quadratic (control at
// (3(c1 + c2) - p0 - p3) / 4) is within sqrt(3)/36 * |p3 - 3 c2 + 3 c1 - p0|
// of it; halve until that is under the tolerance (at most 2^6 pieces, so out
// needs 64). Returns the count, in order.
static inline u32 ek_cubic_quads(ek_vec2_t p0, ek_vec2_t c1, ek_vec2_t c2, ek_vec2_t p3, f32 tolerance, ek_curve_t out[64]) {
  typedef struct { ek_vec2_t p0, c1, c2, p3; u32 depth; } ek_cubic_piece_t;
  ek_cubic_piece_t stack[8];
  u32 top = 0, n = 0;
  stack[top++] = (ek_cubic_piece_t){ p0, c1, c2, p3, 0 };
  while (top) {
    ek_cubic_piece_t c = stack[--top];
    f32 ex = c.p3.x - 3.0f * c.c2.x + 3.0f * c.c1.x - c.p0.x;
    f32 ey = c.p3.y - 3.0f * c.c2.y + 3.0f * c.c1.y - c.p0.y;
    f32 err = 0.0481125224f * ek_sqrtf(ex * ex + ey * ey); // sqrt(3) / 36
    if (err <= tolerance || c.depth >= 6) {
      ek_vec2_t q = { (3.0f * (c.c1.x + c.c2.x) - c.p0.x - c.p3.x) * 0.25f,
                      (3.0f * (c.c1.y + c.c2.y) - c.p0.y - c.p3.y) * 0.25f };
      out[n++] = (ek_curve_t){ c.p0, q, c.p3, false };
      continue;
    }
    // de Casteljau at 1/2; the second half goes on the stack first so the
    // first comes out first and the curves stay in order.
    ek_vec2_t ab = ek_lerp2(c.p0, c.c1, 0.5f), bc = ek_lerp2(c.c1, c.c2, 0.5f), cd = ek_lerp2(c.c2, c.p3, 0.5f);
    ek_vec2_t abc = ek_lerp2(ab, bc, 0.5f), bcd = ek_lerp2(bc, cd, 0.5f), mid = ek_lerp2(abc, bcd, 0.5f);
    stack[top++] = (ek_cubic_piece_t){ mid, bcd, cd, c.p3, c.depth + 1u };
    stack[top++] = (ek_cubic_piece_t){ c.p0, ab, abc, mid, c.depth + 1u };
  }
  return n;
}

// Affine transforms, the camera's convention: x' = m[0] x + m[1] y + m[2],
// y' = m[3] x + m[4] y + m[5].
typedef struct {
  f32 m[6];
} ek_affine_t;

#define EK_AFFINE_IDENTITY ((ek_affine_t){ { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f } })

static inline ek_vec2_t ek_affine_apply(const ek_affine_t *a, ek_vec2_t p) {
  return (ek_vec2_t){ a->m[0] * p.x + a->m[1] * p.y + a->m[2], a->m[3] * p.x + a->m[4] * p.y + a->m[5] };
}

// a then b: (b * a)(p) = b(a(p)).
static inline ek_affine_t ek_affine_then(const ek_affine_t *a, const ek_affine_t *b) {
  const f32 *x = a->m, *y = b->m;
  return (ek_affine_t){ { y[0] * x[0] + y[1] * x[3], y[0] * x[1] + y[1] * x[4], y[0] * x[2] + y[1] * x[5] + y[2],
                          y[3] * x[0] + y[4] * x[3], y[3] * x[1] + y[4] * x[4], y[3] * x[2] + y[4] * x[5] + y[5] } };
}

static inline f32 ek_affine_det(const ek_affine_t *a) {
  return a->m[0] * a->m[4] - a->m[1] * a->m[3];
}

// The inverse; the identity when a has none.
static inline ek_affine_t ek_affine_invert(const ek_affine_t *a) {
  f32 det = ek_affine_det(a);
  if (det == 0.0f) return EK_AFFINE_IDENTITY;
  f32 i = 1.0f / det;
  const f32 *m = a->m;
  return (ek_affine_t){ { m[4] * i, -m[1] * i, (m[1] * m[5] - m[4] * m[2]) * i,
                          -m[3] * i, m[0] * i, (m[3] * m[2] - m[0] * m[5]) * i } };
}

// How much it scales lengths, on average (sqrt |det|): stroke widths under a transform.
static inline f32 ek_affine_scale(const ek_affine_t *a) {
  return ek_sqrtf(ek_absf(ek_affine_det(a)));
}

// Moved by (x, y), turned degrees clockwise (y down) and scaled by (sx, sy),
// in that order from the right: scale, then rotation, then translation.
static inline ek_affine_t ek_affine_make(f32 x, f32 y, f32 degrees, f32 sx, f32 sy) {
  f32 a = degrees * (EK_PI / 180.0f), c = degrees != 0.0f ? ek_cosf(a) : 1.0f, s = degrees != 0.0f ? ek_sinf(a) : 0.0f;
  return (ek_affine_t){ { c * sx, -s * sy, x, s * sx, c * sy, y } };
}


// ---------------------------------------------------------------------------
// 3D. Conventions (glTF's):
// - right-handed, +Y up, cameras look down -Z;
// - ek_mat4_t is column-major, m[column][row], and transforms column vectors
//   (v' = M v), so M = A * B applies B first; the memory layout Slang takes
//   as-is (mul(M, v) in shaders);
// - clip space is y-up with reverse-Z depth: the near plane maps to 1, far
//   (or infinity) to 0; clear depth to 0 and test GREATER;
// - angles are radians (ek_radians converts);
// - everything is passed and returned by value: the functions inline.

static inline f32 ek_radians(f32 degrees) { return degrees * (EK_PI / 180.0f); }
static inline f32 ek_degrees(f32 radians) { return radians * (180.0f / EK_PI); }
static inline f32 ek_lerpf(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
static inline f32 ek_clampf(f32 x, f32 lo, f32 hi) { return x < lo ? lo : x > hi ? hi : x; }

// vec2 arithmetic (the type is above).
static inline ek_vec2_t ek_vec2_add(ek_vec2_t a, ek_vec2_t b) { return (ek_vec2_t){ a.x + b.x, a.y + b.y }; }
static inline ek_vec2_t ek_vec2_sub(ek_vec2_t a, ek_vec2_t b) { return (ek_vec2_t){ a.x - b.x, a.y - b.y }; }
static inline ek_vec2_t ek_vec2_scale(ek_vec2_t a, f32 s) { return (ek_vec2_t){ a.x * s, a.y * s }; }
static inline f32 ek_vec2_dot(ek_vec2_t a, ek_vec2_t b) { return a.x * b.x + a.y * b.y; }
static inline f32 ek_vec2_length(ek_vec2_t a) { return ek_sqrtf(a.x * a.x + a.y * a.y); }
// Unit length; the zero vector stays zero.
static inline ek_vec2_t ek_vec2_normalize(ek_vec2_t a) {
  f32 l = ek_vec2_length(a);
  return l > 0.0f ? ek_vec2_scale(a, 1.0f / l) : a;
}

typedef struct {
  f32 x, y, z;
} ek_vec3_t;

typedef struct {
  f32 x, y, z, w;
} ek_vec4_t;

static inline ek_vec3_t ek_vec3_add(ek_vec3_t a, ek_vec3_t b) { return (ek_vec3_t){ a.x + b.x, a.y + b.y, a.z + b.z }; }
static inline ek_vec3_t ek_vec3_sub(ek_vec3_t a, ek_vec3_t b) { return (ek_vec3_t){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static inline ek_vec3_t ek_vec3_mul(ek_vec3_t a, ek_vec3_t b) { return (ek_vec3_t){ a.x * b.x, a.y * b.y, a.z * b.z }; }
static inline ek_vec3_t ek_vec3_scale(ek_vec3_t a, f32 s) { return (ek_vec3_t){ a.x * s, a.y * s, a.z * s }; }
static inline ek_vec3_t ek_vec3_negate(ek_vec3_t a) { return (ek_vec3_t){ -a.x, -a.y, -a.z }; }
// a + b * s
static inline ek_vec3_t ek_vec3_mad(ek_vec3_t a, ek_vec3_t b, f32 s) {
  return (ek_vec3_t){ a.x + b.x * s, a.y + b.y * s, a.z + b.z * s };
}
static inline f32 ek_vec3_dot(ek_vec3_t a, ek_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline ek_vec3_t ek_vec3_cross(ek_vec3_t a, ek_vec3_t b) {
  return (ek_vec3_t){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
static inline f32 ek_vec3_length_sq(ek_vec3_t a) { return ek_vec3_dot(a, a); }
static inline f32 ek_vec3_length(ek_vec3_t a) { return ek_sqrtf(ek_vec3_dot(a, a)); }
static inline f32 ek_vec3_distance(ek_vec3_t a, ek_vec3_t b) { return ek_vec3_length(ek_vec3_sub(a, b)); }
// Unit length; the zero vector stays zero.
static inline ek_vec3_t ek_vec3_normalize(ek_vec3_t a) {
  f32 l = ek_vec3_length(a);
  return l > 0.0f ? ek_vec3_scale(a, 1.0f / l) : a;
}
static inline ek_vec3_t ek_vec3_lerp(ek_vec3_t a, ek_vec3_t b, f32 t) {
  return (ek_vec3_t){ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
}
static inline ek_vec3_t ek_vec3_min(ek_vec3_t a, ek_vec3_t b) {
  return (ek_vec3_t){ EK_MIN(a.x, b.x), EK_MIN(a.y, b.y), EK_MIN(a.z, b.z) };
}
static inline ek_vec3_t ek_vec3_max(ek_vec3_t a, ek_vec3_t b) {
  return (ek_vec3_t){ EK_MAX(a.x, b.x), EK_MAX(a.y, b.y), EK_MAX(a.z, b.z) };
}
static inline ek_vec3_t ek_vec3_abs(ek_vec3_t a) { return (ek_vec3_t){ ek_absf(a.x), ek_absf(a.y), ek_absf(a.z) }; }
// d with its component along the unit normal n mirrored.
static inline ek_vec3_t ek_vec3_reflect(ek_vec3_t d, ek_vec3_t n) {
  return ek_vec3_mad(d, n, -2.0f * ek_vec3_dot(d, n));
}
// Some unit vector perpendicular to the unit vector n (Duff et al. 2017, branchless basis).
static inline ek_vec3_t ek_vec3_perpendicular(ek_vec3_t n) {
  f32 sign = n.z >= 0.0f ? 1.0f : -1.0f;
  f32 a = -1.0f / (sign + n.z), b = n.x * n.y * a;
  return (ek_vec3_t){ 1.0f + sign * n.x * n.x * a, sign * b, -sign * n.x };
}

static inline ek_vec4_t ek_vec4_add(ek_vec4_t a, ek_vec4_t b) { return (ek_vec4_t){ a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w }; }
static inline ek_vec4_t ek_vec4_sub(ek_vec4_t a, ek_vec4_t b) { return (ek_vec4_t){ a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w }; }
static inline ek_vec4_t ek_vec4_scale(ek_vec4_t a, f32 s) { return (ek_vec4_t){ a.x * s, a.y * s, a.z * s, a.w * s }; }
static inline f32 ek_vec4_dot(ek_vec4_t a, ek_vec4_t b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
static inline ek_vec4_t ek_vec4_lerp(ek_vec4_t a, ek_vec4_t b, f32 t) {
  return (ek_vec4_t){ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t };
}
static inline ek_vec3_t ek_vec4_xyz(ek_vec4_t a) { return (ek_vec3_t){ a.x, a.y, a.z }; }
static inline ek_vec4_t ek_vec4_from_vec3(ek_vec3_t a, f32 w) { return (ek_vec4_t){ a.x, a.y, a.z, w }; }

// ---------------------------------------------------------------------------
// Matrices: column-major, m[column][row].

typedef struct {
  f32 m[3][3];
} ek_mat3_t;

typedef struct {
  f32 m[4][4];
} ek_mat4_t;

#define EK_MAT3_IDENTITY ((ek_mat3_t){ { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } })
#define EK_MAT4_IDENTITY ((ek_mat4_t){ { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } } })

static inline ek_mat3_t ek_mat3_mul(ek_mat3_t a, ek_mat3_t b) {
  ek_mat3_t r;
  for (u32 c = 0; c < 3; c++) {
    for (u32 row = 0; row < 3; row++) {
      r.m[c][row] = a.m[0][row] * b.m[c][0] + a.m[1][row] * b.m[c][1] + a.m[2][row] * b.m[c][2];
    }
  }
  return r;
}

static inline ek_vec3_t ek_mat3_mul_vec3(ek_mat3_t a, ek_vec3_t v) {
  return (ek_vec3_t){ a.m[0][0] * v.x + a.m[1][0] * v.y + a.m[2][0] * v.z,
                      a.m[0][1] * v.x + a.m[1][1] * v.y + a.m[2][1] * v.z,
                      a.m[0][2] * v.x + a.m[1][2] * v.y + a.m[2][2] * v.z };
}

static inline ek_mat3_t ek_mat3_transpose(ek_mat3_t a) {
  ek_mat3_t r;
  for (u32 c = 0; c < 3; c++) {
    for (u32 row = 0; row < 3; row++) r.m[c][row] = a.m[row][c];
  }
  return r;
}

static inline f32 ek_mat3_determinant(ek_mat3_t a) {
  f32(*m)[3] = a.m;
  return m[0][0] * (m[1][1] * m[2][2] - m[2][1] * m[1][2]) - m[1][0] * (m[0][1] * m[2][2] - m[2][1] * m[0][2]) +
         m[2][0] * (m[0][1] * m[1][2] - m[1][1] * m[0][2]);
}

// The inverse; the identity when a has none.
static inline ek_mat3_t ek_mat3_invert(ek_mat3_t a) {
  f32 det = ek_mat3_determinant(a);
  if (det == 0.0f) return EK_MAT3_IDENTITY;
  f32 i = 1.0f / det;
  f32(*m)[3] = a.m;
  ek_mat3_t r;
  r.m[0][0] = (m[1][1] * m[2][2] - m[2][1] * m[1][2]) * i;
  r.m[0][1] = (m[2][1] * m[0][2] - m[0][1] * m[2][2]) * i;
  r.m[0][2] = (m[0][1] * m[1][2] - m[1][1] * m[0][2]) * i;
  r.m[1][0] = (m[2][0] * m[1][2] - m[1][0] * m[2][2]) * i;
  r.m[1][1] = (m[0][0] * m[2][2] - m[2][0] * m[0][2]) * i;
  r.m[1][2] = (m[1][0] * m[0][2] - m[0][0] * m[1][2]) * i;
  r.m[2][0] = (m[1][0] * m[2][1] - m[2][0] * m[1][1]) * i;
  r.m[2][1] = (m[2][0] * m[0][1] - m[0][0] * m[2][1]) * i;
  r.m[2][2] = (m[0][0] * m[1][1] - m[1][0] * m[0][1]) * i;
  return r;
}

static inline ek_mat3_t ek_mat3_from_mat4(ek_mat4_t a) {
  ek_mat3_t r;
  for (u32 c = 0; c < 3; c++) {
    for (u32 row = 0; row < 3; row++) r.m[c][row] = a.m[c][row];
  }
  return r;
}

static inline ek_mat4_t ek_mat4_from_mat3(ek_mat3_t a) {
  ek_mat4_t r = EK_MAT4_IDENTITY;
  for (u32 c = 0; c < 3; c++) {
    for (u32 row = 0; row < 3; row++) r.m[c][row] = a.m[c][row];
  }
  return r;
}

// What transforms normals under model matrix a: the inverse transpose of its
// 3x3 part (a rotation's is itself; non-uniform scale needs it).
static inline ek_mat3_t ek_mat3_normal(ek_mat4_t a) {
  return ek_mat3_transpose(ek_mat3_invert(ek_mat3_from_mat4(a)));
}

static inline ek_mat4_t ek_mat4_mul(ek_mat4_t a, ek_mat4_t b) {
  ek_mat4_t r;
  for (u32 c = 0; c < 4; c++) {
    for (u32 row = 0; row < 4; row++) {
      r.m[c][row] = a.m[0][row] * b.m[c][0] + a.m[1][row] * b.m[c][1] + a.m[2][row] * b.m[c][2] + a.m[3][row] * b.m[c][3];
    }
  }
  return r;
}

static inline ek_vec4_t ek_mat4_mul_vec4(ek_mat4_t a, ek_vec4_t v) {
  return (ek_vec4_t){ a.m[0][0] * v.x + a.m[1][0] * v.y + a.m[2][0] * v.z + a.m[3][0] * v.w,
                      a.m[0][1] * v.x + a.m[1][1] * v.y + a.m[2][1] * v.z + a.m[3][1] * v.w,
                      a.m[0][2] * v.x + a.m[1][2] * v.y + a.m[2][2] * v.z + a.m[3][2] * v.w,
                      a.m[0][3] * v.x + a.m[1][3] * v.y + a.m[2][3] * v.z + a.m[3][3] * v.w };
}

// A point (w = 1) through an affine matrix: no divide.
static inline ek_vec3_t ek_mat4_transform_point(ek_mat4_t a, ek_vec3_t p) {
  return (ek_vec3_t){ a.m[0][0] * p.x + a.m[1][0] * p.y + a.m[2][0] * p.z + a.m[3][0],
                      a.m[0][1] * p.x + a.m[1][1] * p.y + a.m[2][1] * p.z + a.m[3][1],
                      a.m[0][2] * p.x + a.m[1][2] * p.y + a.m[2][2] * p.z + a.m[3][2] };
}

// A direction (w = 0): no translation.
static inline ek_vec3_t ek_mat4_transform_dir(ek_mat4_t a, ek_vec3_t d) {
  return (ek_vec3_t){ a.m[0][0] * d.x + a.m[1][0] * d.y + a.m[2][0] * d.z,
                      a.m[0][1] * d.x + a.m[1][1] * d.y + a.m[2][1] * d.z,
                      a.m[0][2] * d.x + a.m[1][2] * d.y + a.m[2][2] * d.z };
}

// A point through a projective matrix, divided by w (0 when w is 0).
static inline ek_vec3_t ek_mat4_project_point(ek_mat4_t a, ek_vec3_t p) {
  ek_vec4_t r = ek_mat4_mul_vec4(a, (ek_vec4_t){ p.x, p.y, p.z, 1.0f });
  f32 i = r.w != 0.0f ? 1.0f / r.w : 0.0f;
  return (ek_vec3_t){ r.x * i, r.y * i, r.z * i };
}

static inline ek_mat4_t ek_mat4_transpose(ek_mat4_t a) {
  ek_mat4_t r;
  for (u32 c = 0; c < 4; c++) {
    for (u32 row = 0; row < 4; row++) r.m[c][row] = a.m[row][c];
  }
  return r;
}

// 2x2 sub-determinants shared by the determinant and the inverse.
typedef struct {
  f32 s0, s1, s2, s3, s4, s5, c0, c1, c2, c3, c4, c5;
} ek_mat4_minors_t;

static inline ek_mat4_minors_t ek_mat4_minors(const ek_mat4_t *a) {
  const f32(*m)[4] = a->m;
  return (ek_mat4_minors_t){
    m[0][0] * m[1][1] - m[1][0] * m[0][1], m[0][0] * m[1][2] - m[1][0] * m[0][2], m[0][0] * m[1][3] - m[1][0] * m[0][3],
    m[0][1] * m[1][2] - m[1][1] * m[0][2], m[0][1] * m[1][3] - m[1][1] * m[0][3], m[0][2] * m[1][3] - m[1][2] * m[0][3],
    m[2][0] * m[3][1] - m[3][0] * m[2][1], m[2][0] * m[3][2] - m[3][0] * m[2][2], m[2][0] * m[3][3] - m[3][0] * m[2][3],
    m[2][1] * m[3][2] - m[3][1] * m[2][2], m[2][1] * m[3][3] - m[3][1] * m[2][3], m[2][2] * m[3][3] - m[3][2] * m[2][3],
  };
}

static inline f32 ek_mat4_determinant(ek_mat4_t a) {
  ek_mat4_minors_t k = ek_mat4_minors(&a);
  return k.s0 * k.c5 - k.s1 * k.c4 + k.s2 * k.c3 + k.s3 * k.c2 - k.s4 * k.c1 + k.s5 * k.c0;
}

// The inverse of any invertible matrix (Laplace expansion by 2x2 minors); the
// identity when a has none. ek_mat4_invert_affine is cheaper for transforms.
static inline ek_mat4_t ek_mat4_invert(ek_mat4_t a) {
  ek_mat4_minors_t k = ek_mat4_minors(&a);
  f32 det = k.s0 * k.c5 - k.s1 * k.c4 + k.s2 * k.c3 + k.s3 * k.c2 - k.s4 * k.c1 + k.s5 * k.c0;
  if (det == 0.0f) return EK_MAT4_IDENTITY;
  f32 i = 1.0f / det;
  f32(*m)[4] = a.m;
  ek_mat4_t r;
  r.m[0][0] = (m[1][1] * k.c5 - m[1][2] * k.c4 + m[1][3] * k.c3) * i;
  r.m[0][1] = (-m[0][1] * k.c5 + m[0][2] * k.c4 - m[0][3] * k.c3) * i;
  r.m[0][2] = (m[3][1] * k.s5 - m[3][2] * k.s4 + m[3][3] * k.s3) * i;
  r.m[0][3] = (-m[2][1] * k.s5 + m[2][2] * k.s4 - m[2][3] * k.s3) * i;
  r.m[1][0] = (-m[1][0] * k.c5 + m[1][2] * k.c2 - m[1][3] * k.c1) * i;
  r.m[1][1] = (m[0][0] * k.c5 - m[0][2] * k.c2 + m[0][3] * k.c1) * i;
  r.m[1][2] = (-m[3][0] * k.s5 + m[3][2] * k.s2 - m[3][3] * k.s1) * i;
  r.m[1][3] = (m[2][0] * k.s5 - m[2][2] * k.s2 + m[2][3] * k.s1) * i;
  r.m[2][0] = (m[1][0] * k.c4 - m[1][1] * k.c2 + m[1][3] * k.c0) * i;
  r.m[2][1] = (-m[0][0] * k.c4 + m[0][1] * k.c2 - m[0][3] * k.c0) * i;
  r.m[2][2] = (m[3][0] * k.s4 - m[3][1] * k.s2 + m[3][3] * k.s0) * i;
  r.m[2][3] = (-m[2][0] * k.s4 + m[2][1] * k.s2 - m[2][3] * k.s0) * i;
  r.m[3][0] = (-m[1][0] * k.c3 + m[1][1] * k.c1 - m[1][2] * k.c0) * i;
  r.m[3][1] = (m[0][0] * k.c3 - m[0][1] * k.c1 + m[0][2] * k.c0) * i;
  r.m[3][2] = (-m[3][0] * k.s3 + m[3][1] * k.s1 - m[3][2] * k.s0) * i;
  r.m[3][3] = (m[2][0] * k.s3 - m[2][1] * k.s1 + m[2][2] * k.s0) * i;
  return r;
}

// The inverse of an affine matrix (last row 0 0 0 1): the 3x3 part inverted,
// the translation moved back through it. The identity when it has none.
static inline ek_mat4_t ek_mat4_invert_affine(ek_mat4_t a) {
  ek_mat3_t l = ek_mat3_from_mat4(a);
  if (ek_mat3_determinant(l) == 0.0f) return EK_MAT4_IDENTITY;
  ek_mat4_t r = ek_mat4_from_mat3(ek_mat3_invert(l));
  ek_vec3_t t = ek_mat4_transform_dir(r, (ek_vec3_t){ a.m[3][0], a.m[3][1], a.m[3][2] });
  r.m[3][0] = -t.x;
  r.m[3][1] = -t.y;
  r.m[3][2] = -t.z;
  return r;
}

static inline ek_mat4_t ek_mat4_translate(ek_vec3_t t) {
  ek_mat4_t r = EK_MAT4_IDENTITY;
  r.m[3][0] = t.x;
  r.m[3][1] = t.y;
  r.m[3][2] = t.z;
  return r;
}

static inline ek_mat4_t ek_mat4_scale(ek_vec3_t s) {
  ek_mat4_t r = EK_MAT4_IDENTITY;
  r.m[0][0] = s.x;
  r.m[1][1] = s.y;
  r.m[2][2] = s.z;
  return r;
}

// radians counter-clockwise about axis (any length but 0), looking down the axis
// towards the origin (the right-hand rule).
static inline ek_mat4_t ek_mat4_rotate(ek_vec3_t axis, f32 radians) {
  ek_vec3_t n = ek_vec3_normalize(axis);
  f32 c = ek_cosf(radians), s = ek_sinf(radians), t = 1.0f - c;
  ek_mat4_t r = EK_MAT4_IDENTITY;
  r.m[0][0] = t * n.x * n.x + c;
  r.m[0][1] = t * n.x * n.y + s * n.z;
  r.m[0][2] = t * n.x * n.z - s * n.y;
  r.m[1][0] = t * n.x * n.y - s * n.z;
  r.m[1][1] = t * n.y * n.y + c;
  r.m[1][2] = t * n.y * n.z + s * n.x;
  r.m[2][0] = t * n.x * n.z + s * n.y;
  r.m[2][1] = t * n.y * n.z - s * n.x;
  r.m[2][2] = t * n.z * n.z + c;
  return r;
}

// The view matrix of a camera at eye looking at target: world to view space
// (camera at the origin looking down -Z, +Y up). up need not be perpendicular
// to the view direction, but not parallel to it either.
static inline ek_mat4_t ek_mat4_look_at(ek_vec3_t eye, ek_vec3_t target, ek_vec3_t up) {
  ek_vec3_t f = ek_vec3_normalize(ek_vec3_sub(target, eye));
  ek_vec3_t s = ek_vec3_normalize(ek_vec3_cross(f, up));
  ek_vec3_t u = ek_vec3_cross(s, f);
  ek_mat4_t r = EK_MAT4_IDENTITY;
  r.m[0][0] = s.x;
  r.m[1][0] = s.y;
  r.m[2][0] = s.z;
  r.m[0][1] = u.x;
  r.m[1][1] = u.y;
  r.m[2][1] = u.z;
  r.m[0][2] = -f.x;
  r.m[1][2] = -f.y;
  r.m[2][2] = -f.z;
  r.m[3][0] = -ek_vec3_dot(s, eye);
  r.m[3][1] = -ek_vec3_dot(u, eye);
  r.m[3][2] = ek_vec3_dot(f, eye);
  return r;
}

// Perspective projection, reverse-Z: view-space z = -near maps to depth 1, z =
// -far to 0. fov_y is the full vertical angle; aspect is width / height.
static inline ek_mat4_t ek_mat4_perspective(f32 fov_y, f32 aspect, f32 near_z, f32 far_z) {
  f32 f = 1.0f / ek_tanf(0.5f * fov_y);
  ek_mat4_t r = { 0 };
  r.m[0][0] = f / aspect;
  r.m[1][1] = f;
  r.m[2][2] = near_z / (far_z - near_z);
  r.m[2][3] = -1.0f;
  r.m[3][2] = near_z * far_z / (far_z - near_z);
  return r;
}

// The same with the far plane at infinity: depth near / -z, the most precise
// reverse-Z there is. Frustums from it have an always-passing far plane.
static inline ek_mat4_t ek_mat4_perspective_infinite(f32 fov_y, f32 aspect, f32 near_z) {
  f32 f = 1.0f / ek_tanf(0.5f * fov_y);
  ek_mat4_t r = { 0 };
  r.m[0][0] = f / aspect;
  r.m[1][1] = f;
  r.m[2][3] = -1.0f;
  r.m[3][2] = near_z;
  return r;
}

// Orthographic projection of the view-space box [left, right] x [bottom, top]
// x [-far, -near], reverse-Z (near maps to 1).
static inline ek_mat4_t ek_mat4_ortho(f32 left, f32 right, f32 bottom, f32 top, f32 near_z, f32 far_z) {
  ek_mat4_t r = EK_MAT4_IDENTITY;
  r.m[0][0] = 2.0f / (right - left);
  r.m[1][1] = 2.0f / (top - bottom);
  r.m[2][2] = 1.0f / (far_z - near_z);
  r.m[3][0] = -(right + left) / (right - left);
  r.m[3][1] = -(top + bottom) / (top - bottom);
  r.m[3][2] = far_z / (far_z - near_z);
  return r;
}

// ---------------------------------------------------------------------------
// Quaternions: x, y, z the vector part, w the scalar; unit quaternions are
// rotations. q * p rotates by p, then by q.

typedef struct {
  f32 x, y, z, w;
} ek_quat_t;

#define EK_QUAT_IDENTITY ((ek_quat_t){ 0.0f, 0.0f, 0.0f, 1.0f })

static inline f32 ek_quat_dot(ek_quat_t a, ek_quat_t b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

// Unit length; the zero quaternion becomes the identity.
static inline ek_quat_t ek_quat_normalize(ek_quat_t q) {
  f32 l = ek_sqrtf(ek_quat_dot(q, q));
  if (l == 0.0f) return EK_QUAT_IDENTITY;
  f32 i = 1.0f / l;
  return (ek_quat_t){ q.x * i, q.y * i, q.z * i, q.w * i };
}

// The inverse of a unit quaternion.
static inline ek_quat_t ek_quat_conjugate(ek_quat_t q) { return (ek_quat_t){ -q.x, -q.y, -q.z, q.w }; }

static inline ek_quat_t ek_quat_mul(ek_quat_t a, ek_quat_t b) {
  return (ek_quat_t){ a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                      a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                      a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                      a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}

// radians counter-clockwise about axis (any length but 0), the right-hand rule.
static inline ek_quat_t ek_quat_from_axis_angle(ek_vec3_t axis, f32 radians) {
  ek_vec3_t n = ek_vec3_normalize(axis);
  f32 s = ek_sinf(0.5f * radians);
  return (ek_quat_t){ n.x * s, n.y * s, n.z * s, ek_cosf(0.5f * radians) };
}

// The axis (unit; +X for no rotation) and angle (0 to 2 pi) of a unit quaternion.
static inline void ek_quat_to_axis_angle(ek_quat_t q, ek_vec3_t *axis, f32 *radians) {
  if (q.w < 0.0f) q = (ek_quat_t){ -q.x, -q.y, -q.z, -q.w };
  f32 s = ek_sqrtf(q.x * q.x + q.y * q.y + q.z * q.z);
  *radians = 2.0f * ek_atan2f(s, q.w);
  *axis = s > 0.0f ? (ek_vec3_t){ q.x / s, q.y / s, q.z / s } : (ek_vec3_t){ 1.0f, 0.0f, 0.0f };
}

static inline ek_vec3_t ek_quat_rotate(ek_quat_t q, ek_vec3_t v) {
  // v + 2w (u x v) + 2 u x (u x v), u the vector part.
  ek_vec3_t u = { q.x, q.y, q.z };
  ek_vec3_t t = ek_vec3_scale(ek_vec3_cross(u, v), 2.0f);
  return ek_vec3_add(ek_vec3_mad(v, t, q.w), ek_vec3_cross(u, t));
}

// Euler angles (x pitch, y yaw, z roll), applied roll first, then pitch, then
// yaw: q = yaw * pitch * roll. Cameras and characters: yaw turns about world
// up, pitch about the turned right axis.
static inline ek_quat_t ek_quat_from_euler(ek_vec3_t radians) {
  ek_quat_t qx = { ek_sinf(0.5f * radians.x), 0.0f, 0.0f, ek_cosf(0.5f * radians.x) };
  ek_quat_t qy = { 0.0f, ek_sinf(0.5f * radians.y), 0.0f, ek_cosf(0.5f * radians.y) };
  ek_quat_t qz = { 0.0f, 0.0f, ek_sinf(0.5f * radians.z), ek_cosf(0.5f * radians.z) };
  return ek_quat_mul(qy, ek_quat_mul(qx, qz));
}

static inline ek_mat3_t ek_quat_to_mat3(ek_quat_t q) {
  f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
  f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z, wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
  return (ek_mat3_t){ { { 1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy) },
                        { 2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx) },
                        { 2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy) } } };
}

static inline ek_mat4_t ek_quat_to_mat4(ek_quat_t q) { return ek_mat4_from_mat3(ek_quat_to_mat3(q)); }

// The rotation of an orthonormal matrix (Shepperd's method: the largest of the
// four candidates for a stable divide).
static inline ek_quat_t ek_quat_from_mat3(ek_mat3_t a) {
  f32(*m)[3] = a.m; // m[col][row]: R(row, col) = m[col][row]
  f32 trace = m[0][0] + m[1][1] + m[2][2];
  ek_quat_t q;
  if (trace > 0.0f) {
    f32 s = 2.0f * ek_sqrtf(trace + 1.0f);
    q = (ek_quat_t){ (m[1][2] - m[2][1]) / s, (m[2][0] - m[0][2]) / s, (m[0][1] - m[1][0]) / s, 0.25f * s };
  } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
    f32 s = 2.0f * ek_sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]);
    q = (ek_quat_t){ 0.25f * s, (m[1][0] + m[0][1]) / s, (m[2][0] + m[0][2]) / s, (m[1][2] - m[2][1]) / s };
  } else if (m[1][1] > m[2][2]) {
    f32 s = 2.0f * ek_sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]);
    q = (ek_quat_t){ (m[1][0] + m[0][1]) / s, 0.25f * s, (m[2][1] + m[1][2]) / s, (m[2][0] - m[0][2]) / s };
  } else {
    f32 s = 2.0f * ek_sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]);
    q = (ek_quat_t){ (m[2][0] + m[0][2]) / s, (m[2][1] + m[1][2]) / s, 0.25f * s, (m[0][1] - m[1][0]) / s };
  }
  return ek_quat_normalize(q);
}

// ek_quat_from_euler's angles back: x in [-pi/2, pi/2]. At x = +-pi/2 (gimbal
// lock) roll is 0 and yaw takes the whole turn.
static inline ek_vec3_t ek_quat_to_euler(ek_quat_t q) {
  ek_mat3_t r = ek_quat_to_mat3(q);
  f32(*m)[3] = r.m; // R(row, col) = m[col][row]
  f32 sx = -m[2][1];       // -R(1, 2) = sin(pitch)
  if (sx >= 0.99999f || sx <= -0.99999f) {
    return (ek_vec3_t){ sx > 0.0f ? 0.5f * EK_PI : -0.5f * EK_PI, ek_atan2f(-m[0][2], m[0][0]), 0.0f };
  }
  return (ek_vec3_t){ ek_asinf(sx), ek_atan2f(m[2][0], m[2][2]), ek_atan2f(m[0][1], m[1][1]) };
}

// Linear blend, renormalised, along the shorter arc: cheap and good for small
// steps (animation blending); not constant speed.
static inline ek_quat_t ek_quat_nlerp(ek_quat_t a, ek_quat_t b, f32 t) {
  f32 s = ek_quat_dot(a, b) < 0.0f ? -1.0f : 1.0f;
  return ek_quat_normalize((ek_quat_t){ a.x + (s * b.x - a.x) * t, a.y + (s * b.y - a.y) * t,
                                        a.z + (s * b.z - a.z) * t, a.w + (s * b.w - a.w) * t });
}

// Spherical blend at constant angular speed along the shorter arc.
static inline ek_quat_t ek_quat_slerp(ek_quat_t a, ek_quat_t b, f32 t) {
  f32 d = ek_quat_dot(a, b);
  if (d < 0.0f) {
    d = -d;
    b = (ek_quat_t){ -b.x, -b.y, -b.z, -b.w };
  }
  if (d > 0.9995f) return ek_quat_nlerp(a, b, t); // nearly equal: sin(theta) would vanish
  f32 theta = ek_acosf(d), s = 1.0f / ek_sinf(theta);
  f32 wa = ek_sinf((1.0f - t) * theta) * s, wb = ek_sinf(t * theta) * s;
  return (ek_quat_t){ wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w };
}

// The shortest rotation taking direction from onto direction to (any lengths but 0).
static inline ek_quat_t ek_quat_from_to(ek_vec3_t from, ek_vec3_t to) {
  ek_vec3_t a = ek_vec3_normalize(from), b = ek_vec3_normalize(to);
  f32 d = ek_vec3_dot(a, b);
  if (d < -0.999999f) { // opposite: half a turn about any perpendicular axis
    ek_vec3_t p = ek_vec3_perpendicular(a);
    return (ek_quat_t){ p.x, p.y, p.z, 0.0f };
  }
  ek_vec3_t c = ek_vec3_cross(a, b);
  return ek_quat_normalize((ek_quat_t){ c.x, c.y, c.z, 1.0f + d });
}

// The rotation that points -Z along forward with +Y as close to up as it can
// (an object or camera facing forward; the inverse of a view's rotation).
static inline ek_quat_t ek_quat_look_rotation(ek_vec3_t forward, ek_vec3_t up) {
  ek_vec3_t f = ek_vec3_normalize(forward);
  ek_vec3_t r = ek_vec3_normalize(ek_vec3_cross(f, up));
  if (ek_vec3_length_sq(r) == 0.0f) r = ek_vec3_perpendicular(f); // up parallel to forward
  ek_vec3_t u = ek_vec3_cross(r, f);
  return ek_quat_from_mat3((ek_mat3_t){ { { r.x, r.y, r.z }, { u.x, u.y, u.z }, { -f.x, -f.y, -f.z } } });
}

// ---------------------------------------------------------------------------
// Transforms: translation, rotation, scale, applied scale first (glTF nodes,
// the ECS). A zeroed transform is valid but collapses everything to a point:
// start from EK_TRANSFORM_IDENTITY.

typedef struct {
  ek_vec3_t translation;
  ek_quat_t rotation; // unit; the zero quaternion counts as the identity
  ek_vec3_t scale;
} ek_transform_t;

#define EK_TRANSFORM_IDENTITY ((ek_transform_t){ { 0, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1 } })

static inline ek_mat4_t ek_transform_to_mat4(ek_transform_t t) {
  ek_mat3_t r = ek_quat_to_mat3(ek_quat_normalize(t.rotation));
  f32 s[3] = { t.scale.x, t.scale.y, t.scale.z };
  ek_mat4_t m = EK_MAT4_IDENTITY;
  for (u32 c = 0; c < 3; c++) {
    for (u32 row = 0; row < 3; row++) m.m[c][row] = r.m[c][row] * s[c];
  }
  m.m[3][0] = t.translation.x;
  m.m[3][1] = t.translation.y;
  m.m[3][2] = t.translation.z;
  return m;
}

// An affine matrix without shear back into a transform. A negative
// determinant (a mirror) flips the x scale.
static inline ek_transform_t ek_transform_from_mat4(ek_mat4_t m) {
  ek_vec3_t c0 = { m.m[0][0], m.m[0][1], m.m[0][2] }, c1 = { m.m[1][0], m.m[1][1], m.m[1][2] },
            c2 = { m.m[2][0], m.m[2][1], m.m[2][2] };
  ek_vec3_t s = { ek_vec3_length(c0), ek_vec3_length(c1), ek_vec3_length(c2) };
  if (ek_mat3_determinant(ek_mat3_from_mat4(m)) < 0.0f) s.x = -s.x;
  ek_mat3_t r = { { { 0 } } };
  ek_vec3_t cols[3] = { c0, c1, c2 };
  f32 sc[3] = { s.x, s.y, s.z };
  for (u32 c = 0; c < 3; c++) {
    f32 i = sc[c] != 0.0f ? 1.0f / sc[c] : 0.0f;
    r.m[c][0] = cols[c].x * i;
    r.m[c][1] = cols[c].y * i;
    r.m[c][2] = cols[c].z * i;
  }
  return (ek_transform_t){ { m.m[3][0], m.m[3][1], m.m[3][2] }, ek_quat_from_mat3(r), s };
}

// a then b: the transform of a child (a) under its parent (b), when neither
// has non-uniform scale under rotation (that makes shear: use matrices).
static inline ek_transform_t ek_transform_then(ek_transform_t a, ek_transform_t b) {
  return (ek_transform_t){ ek_vec3_add(b.translation, ek_quat_rotate(b.rotation, ek_vec3_mul(b.scale, a.translation))),
                           ek_quat_normalize(ek_quat_mul(b.rotation, a.rotation)), ek_vec3_mul(b.scale, a.scale) };
}

// ---------------------------------------------------------------------------
// Bounds, planes, frustums, rays.

typedef struct {
  ek_vec3_t min, max;
} ek_aabb_t;

static inline ek_vec3_t ek_aabb_center(ek_aabb_t b) { return ek_vec3_scale(ek_vec3_add(b.min, b.max), 0.5f); }
static inline ek_vec3_t ek_aabb_extents(ek_aabb_t b) { return ek_vec3_scale(ek_vec3_sub(b.max, b.min), 0.5f); }
static inline ek_aabb_t ek_aabb_union(ek_aabb_t a, ek_aabb_t b) {
  return (ek_aabb_t){ ek_vec3_min(a.min, b.min), ek_vec3_max(a.max, b.max) };
}
static inline bool ek_aabb_contains(ek_aabb_t b, ek_vec3_t p) {
  return p.x >= b.min.x && p.y >= b.min.y && p.z >= b.min.z && p.x <= b.max.x && p.y <= b.max.y && p.z <= b.max.z;
}
static inline bool ek_aabb_overlaps(ek_aabb_t a, ek_aabb_t b) {
  return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y && a.min.z <= b.max.z &&
         a.max.z >= b.min.z;
}

// The box around b after an affine transform (Arvo: the centre moves, the
// extents go through |M|).
static inline ek_aabb_t ek_aabb_transform(ek_aabb_t b, ek_mat4_t m) {
  ek_vec3_t c = ek_mat4_transform_point(m, ek_aabb_center(b)), e = ek_aabb_extents(b);
  ek_vec3_t r = { ek_absf(m.m[0][0]) * e.x + ek_absf(m.m[1][0]) * e.y + ek_absf(m.m[2][0]) * e.z,
                  ek_absf(m.m[0][1]) * e.x + ek_absf(m.m[1][1]) * e.y + ek_absf(m.m[2][1]) * e.z,
                  ek_absf(m.m[0][2]) * e.x + ek_absf(m.m[1][2]) * e.y + ek_absf(m.m[2][2]) * e.z };
  return (ek_aabb_t){ ek_vec3_sub(c, r), ek_vec3_add(c, r) };
}

// The points p with dot(normal, p) + d = 0; positive distances are in front.
typedef struct {
  ek_vec3_t normal;
  f32 d;
} ek_plane_t;

static inline ek_plane_t ek_plane_from_point(ek_vec3_t normal, ek_vec3_t point) {
  ek_vec3_t n = ek_vec3_normalize(normal);
  return (ek_plane_t){ n, -ek_vec3_dot(n, point) };
}

static inline f32 ek_plane_distance(ek_plane_t p, ek_vec3_t point) { return ek_vec3_dot(p.normal, point) + p.d; }

// Six planes facing inwards: left, right, bottom, top, near, far.
typedef struct {
  ek_plane_t planes[6];
} ek_frustum_t;

// The frustum of a view-projection matrix (Gribb and Hartmann), for our clip
// space: -w <= x, y <= w and 0 <= z <= w, near at z = w. An infinite
// projection's far plane always passes.
static inline ek_frustum_t ek_frustum_from_mat4(ek_mat4_t m) {
  ek_vec4_t row[4];
  for (u32 i = 0; i < 4; i++) row[i] = (ek_vec4_t){ m.m[0][i], m.m[1][i], m.m[2][i], m.m[3][i] };
  ek_vec4_t p[6] = { ek_vec4_add(row[3], row[0]), ek_vec4_sub(row[3], row[0]), ek_vec4_add(row[3], row[1]),
                     ek_vec4_sub(row[3], row[1]), ek_vec4_sub(row[3], row[2]), row[2] };
  ek_frustum_t f;
  for (u32 i = 0; i < 6; i++) {
    f32 l = ek_sqrtf(p[i].x * p[i].x + p[i].y * p[i].y + p[i].z * p[i].z);
    f.planes[i] = l > 0.0f ? (ek_plane_t){ { p[i].x / l, p[i].y / l, p[i].z / l }, p[i].w / l }
                           : (ek_plane_t){ { 0.0f, 0.0f, 0.0f }, 1.0f };
  }
  return f;
}

// False only when the sphere is wholly outside (conservative near corners).
static inline bool ek_frustum_sphere(const ek_frustum_t *f, ek_vec3_t center, f32 radius) {
  for (u32 i = 0; i < 6; i++) {
    if (ek_plane_distance(f->planes[i], center) < -radius) return false;
  }
  return true;
}

// False only when the box is wholly outside one plane (conservative near corners).
static inline bool ek_frustum_aabb(const ek_frustum_t *f, ek_aabb_t b) {
  ek_vec3_t c = ek_aabb_center(b), e = ek_aabb_extents(b);
  for (u32 i = 0; i < 6; i++) {
    ek_plane_t p = f->planes[i];
    f32 r = e.x * ek_absf(p.normal.x) + e.y * ek_absf(p.normal.y) + e.z * ek_absf(p.normal.z);
    if (ek_plane_distance(p, c) < -r) return false;
  }
  return true;
}

typedef struct {
  ek_vec3_t origin;
  ek_vec3_t direction; // unit for t to be a distance
} ek_ray_t;

// A ray's hit: t along the ray (point = origin + direction * t), the surface
// normal facing the ray. hit false: the rest is zero.
typedef struct {
  bool hit;
  f32 t;
  ek_vec3_t point;
  ek_vec3_t normal;
} ek_ray_hit_t;

static inline ek_vec3_t ek_ray_at(ek_ray_t r, f32 t) { return ek_vec3_mad(r.origin, r.direction, t); }

// The ray through a point of the screen: ndc x and y in -1..1 (y up) through
// the inverse of the camera's view-projection; perspective or orthographic.
static inline ek_ray_t ek_ray_from_ndc(ek_mat4_t inverse_view_projection, f32 ndc_x, f32 ndc_y) {
  ek_vec3_t near_p = ek_mat4_project_point(inverse_view_projection, (ek_vec3_t){ ndc_x, ndc_y, 1.0f });
  ek_vec3_t mid_p = ek_mat4_project_point(inverse_view_projection, (ek_vec3_t){ ndc_x, ndc_y, 0.5f });
  return (ek_ray_t){ near_p, ek_vec3_normalize(ek_vec3_sub(mid_p, near_p)) };
}

static inline ek_ray_hit_t ek_ray_plane(ek_ray_t r, ek_plane_t p) {
  f32 denom = ek_vec3_dot(p.normal, r.direction);
  if (denom == 0.0f) return (ek_ray_hit_t){ 0 };
  f32 t = -ek_plane_distance(p, r.origin) / denom;
  if (t < 0.0f) return (ek_ray_hit_t){ 0 };
  return (ek_ray_hit_t){ true, t, ek_ray_at(r, t), denom < 0.0f ? p.normal : ek_vec3_negate(p.normal) };
}

// From outside: the entry point. From inside: the exit, normal facing inwards.
static inline ek_ray_hit_t ek_ray_sphere(ek_ray_t r, ek_vec3_t center, f32 radius) {
  ek_vec3_t oc = ek_vec3_sub(r.origin, center);
  f32 a = ek_vec3_dot(r.direction, r.direction), b = ek_vec3_dot(oc, r.direction);
  f32 c = ek_vec3_dot(oc, oc) - radius * radius, disc = b * b - a * c;
  if (a == 0.0f || disc < 0.0f) return (ek_ray_hit_t){ 0 };
  f32 sq = ek_sqrtf(disc), t = (-b - sq) / a;
  bool inside = t < 0.0f;
  if (inside) t = (-b + sq) / a;
  if (t < 0.0f) return (ek_ray_hit_t){ 0 };
  ek_vec3_t p = ek_ray_at(r, t), n = ek_vec3_normalize(ek_vec3_sub(p, center));
  return (ek_ray_hit_t){ true, t, p, inside ? ek_vec3_negate(n) : n };
}

// Slabs. From inside the box: the exit.
static inline ek_ray_hit_t ek_ray_aabb(ek_ray_t r, ek_aabb_t b) {
  f32 o[3] = { r.origin.x, r.origin.y, r.origin.z }, d[3] = { r.direction.x, r.direction.y, r.direction.z };
  f32 lo[3] = { b.min.x, b.min.y, b.min.z }, hi[3] = { b.max.x, b.max.y, b.max.z };
  f32 t_in = -3.0e38f, t_out = 3.0e38f;
  s32 axis_in = -1, axis_out = -1;
  for (s32 i = 0; i < 3; i++) {
    if (d[i] == 0.0f) {
      if (o[i] < lo[i] || o[i] > hi[i]) return (ek_ray_hit_t){ 0 };
      continue;
    }
    f32 inv = 1.0f / d[i], t0 = (lo[i] - o[i]) * inv, t1 = (hi[i] - o[i]) * inv;
    if (t0 > t1) {
      f32 tmp = t0;
      t0 = t1;
      t1 = tmp;
    }
    if (t0 > t_in) {
      t_in = t0;
      axis_in = i;
    }
    if (t1 < t_out) {
      t_out = t1;
      axis_out = i;
    }
    if (t_in > t_out) return (ek_ray_hit_t){ 0 };
  }
  if (t_out < 0.0f) return (ek_ray_hit_t){ 0 };
  bool inside = t_in < 0.0f;
  f32 t = inside ? t_out : t_in;
  s32 axis = inside ? axis_out : axis_in;
  if (axis < 0) return (ek_ray_hit_t){ 0 }; // a zero direction from inside
  f32 n[3] = { 0.0f, 0.0f, 0.0f };
  n[axis] = d[axis] > 0.0f ? -1.0f : 1.0f; // against the ray
  return (ek_ray_hit_t){ true, t, ek_ray_at(r, t), { n[0], n[1], n[2] } };
}

// Möller-Trumbore, both faces; the normal faces the ray.
static inline ek_ray_hit_t ek_ray_triangle(ek_ray_t r, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c) {
  ek_vec3_t e1 = ek_vec3_sub(b, a), e2 = ek_vec3_sub(c, a);
  ek_vec3_t p = ek_vec3_cross(r.direction, e2);
  f32 det = ek_vec3_dot(e1, p);
  if (ek_absf(det) < 1e-12f) return (ek_ray_hit_t){ 0 }; // parallel
  f32 inv = 1.0f / det;
  ek_vec3_t s = ek_vec3_sub(r.origin, a);
  f32 u = ek_vec3_dot(s, p) * inv;
  if (u < 0.0f || u > 1.0f) return (ek_ray_hit_t){ 0 };
  ek_vec3_t q = ek_vec3_cross(s, e1);
  f32 v = ek_vec3_dot(r.direction, q) * inv;
  if (v < 0.0f || u + v > 1.0f) return (ek_ray_hit_t){ 0 };
  f32 t = ek_vec3_dot(e2, q) * inv;
  if (t < 0.0f) return (ek_ray_hit_t){ 0 };
  ek_vec3_t n = ek_vec3_normalize(ek_vec3_cross(e1, e2));
  return (ek_ray_hit_t){ true, t, ek_ray_at(r, t), det > 0.0f ? n : ek_vec3_negate(n) };
}

// Packed 3D mesh vertex (shaders/mesh.slang's Vertex, 32 bytes): lives in base
// so asset/ (ek_model.h) and render/ (ek_mesh.h) share it without including each other.
typedef struct {
  f32 position[3];
  u32 normal;  // octahedral, two snorm16 (x low)
  f32 uv[2];
  u32 color;   // ek_color_t bytes
  u32 tangent; // octahedral like normal, its lowest bit the bitangent's sign (1: w = -1)
} ek_mesh_vertex_t;

_Static_assert(sizeof(ek_mesh_vertex_t) == 32, "mesh vertices are 32 bytes");

#endif
