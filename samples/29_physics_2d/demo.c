// demo.c: what every demo builds on. A demo is one of Box2D's samples, ported (MIT, Erin Catto: LICENSE-box2d.txt):
// it builds a world, acts before and after each step, answers keys and the mouse, and lists its settings. Demos use
// only the physics API and this file, so a program can run them without a window: tests drive them step by step.
//
// Box2D's sample framework, in C: demo_ctx_t is its SampleContext and Sample together (settings, world, mouse drag,
// step count), demo_world_step its Sample::Step, demo_mouse_down/up/move its mouse handlers, demo_random_* its
// random numbers (the same XorShift32 and seed), and demo_draw_* its draw calls (kept in a list the window draws).
#include "ek.h"
#include "demo_colors.h"

// Keys use GLFW's numbers, as Box2D's samples do: letters and digits are their ASCII capitals.
enum {
  DEMO_KEY_SPACE = 32,
  DEMO_KEY_RIGHT = 262,
  DEMO_KEY_LEFT = 263,
  DEMO_KEY_DOWN = 264,
  DEMO_KEY_UP = 265,
  DEMO_KEY_LEFT_SHIFT = 340,
  DEMO_KEY_LEFT_CONTROL = 341,
  DEMO_KEY_RIGHT_SHIFT = 344,
  DEMO_KEY_RIGHT_CONTROL = 345,
  DEMO_KEY_MAX_DOWN = 16,
};
enum { DEMO_MOUSE_LEFT = 0, DEMO_MOUSE_RIGHT = 1 };
enum { DEMO_MOD_SHIFT = 1, DEMO_MOD_CONTROL = 2 };

#define DEMO_RAND_LIMIT 32767
#define DEMO_RAND_SEED 12345u
#define DEMO_LINEAR_SLOP 0.005f // Box2D's B2_LINEAR_SLOP: hulls are made with it
#define DEMO_DRAW_CAPACITY 8192u
#define DEMO_TEXT_CAPACITY 16384u
#define DEMO_WORLD_ARENA_RESERVE (2ull * 1024ull * 1024ull * 1024ull)

typedef struct demo_ctx_t demo_ctx_t;

// Settings a demo shows (Box2D's DrawControls), read and written in the demo's state.
typedef enum {
  DEMO_PARAM_F32,
  DEMO_PARAM_S32,
  DEMO_PARAM_BOOL,
  DEMO_PARAM_CHOICE, // an s32 index into choices
  DEMO_PARAM_BUTTON, // no value: changed() runs on a click
} demo_param_kind_t;

typedef struct {
  const c8 *label;
  demo_param_kind_t kind;
  u32 offset; // of the value in the demo's state
  f32 min, max;
  const c8 *const *choices;
  u32 choice_count;
} demo_param_t;

#define DEMO_PARAM_F32(T, field, label, lo, hi) { label, DEMO_PARAM_F32, (u32)offsetof(T, field), lo, hi, NULL, 0 }
#define DEMO_PARAM_S32(T, field, label, lo, hi) { label, DEMO_PARAM_S32, (u32)offsetof(T, field), lo, hi, NULL, 0 }
#define DEMO_PARAM_BOOL(T, field, label) { label, DEMO_PARAM_BOOL, (u32)offsetof(T, field), 0, 1, NULL, 0 }
#define DEMO_PARAM_CHOICE(T, field, label, names) \
  { label, DEMO_PARAM_CHOICE, (u32)offsetof(T, field), 0, 0, names, (u32)(sizeof(names) / sizeof(names[0])) }
#define DEMO_PARAM_BUTTON(label) { label, DEMO_PARAM_BUTTON, 0, 0, 0, NULL, 0 }
#define DEMO_PARAMS(list) list, (u32)(sizeof(list) / sizeof(list[0]))

typedef struct {
  const c8 *category;
  const c8 *name;
  const c8 *help;
  const c8 *keys; // the keys it answers (tests press each)
  u32 state_size;
  ek_phys2d_world_desc_t world;                       // zero: the defaults (Box2D's b2DefaultWorldDef)
  void (*create)(demo_ctx_t *c);                  // the constructor
  void (*destroy)(demo_ctx_t *c);                 // the destructor, for what a demo keeps outside its state
  void (*step)(demo_ctx_t *c);                    // replaces demo_world_step, which it calls (Box2D's Step override)
  void (*key)(demo_ctx_t *c, s32 key);            // Keyboard
  bool (*mouse_down)(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods); // true: handled (else the drag)
  bool (*mouse_up)(demo_ctx_t *c, ek_vec2_t p, s32 button);
  void (*mouse_move)(demo_ctx_t *c, ek_vec2_t p);
  void (*changed)(demo_ctx_t *c, u32 param);      // a setting changed, or a button was clicked
  bool (*visible)(const demo_ctx_t *c, u32 param); // NULL: all; else the controls Box2D shows in this state
  const demo_param_t *params;
  u32 param_count;
} demo_def_t;

// What a demo draws, for the window to draw (colours are 0xRRGGBB, as Box2D's b2HexColor).
typedef enum {
  DEMO_DRAW_SEGMENT,
  DEMO_DRAW_POINT,        // p[0], radius = size in pixels
  DEMO_DRAW_CIRCLE,       // p[0], radius
  DEMO_DRAW_SOLID_CIRCLE, // p[0], radius, p[1] = a point on the rim (the rotation)
  DEMO_DRAW_POLYGON,      // p[0..count), radius rounds it
  DEMO_DRAW_SOLID_POLYGON,
  DEMO_DRAW_CAPSULE,      // p[0], p[1], radius
  DEMO_DRAW_TRANSFORM,    // p[0] origin, p[1] x axis end, p[2] y axis end
  DEMO_DRAW_STRING,       // text at p[0] in the world
  DEMO_DRAW_TEXT_LINE,    // a line of text in the corner (Box2D's DrawScreenTextLine)
} demo_draw_kind_t;

typedef struct {
  u8 kind;
  u8 count;
  u32 color;
  f32 radius;
  ek_vec2_t p[8];
  u32 text_offset, text_len;
} demo_draw_cmd_t;

struct demo_ctx_t {
  const demo_def_t *def;
  ek_arena_t *arena;       // the demo's state and draw lists; cleared by a rebuild
  ek_arena_t *world_arena; // the world alone: cleared when the world is made again (a demo may remake it)
  ek_phys2d_world_t *world;
  u32 world_count;         // worlds made so far: the window times each new one
  void *state;
  u32 seed; // Box2D's g_randomSeed, reset for every demo
  u32 step_count;
  f32 time_step; // this frame's: 0 when paused

  // Box2D's SampleContext settings
  f32 hertz;
  s32 sub_steps;
  s32 restitution_iterations;
  f32 recycle_distance;
  bool pause;
  bool enable_sleep;
  bool enable_warm_starting;
  bool enable_continuous;
  bool enable_dynamic_continuous; // fast bodies also sweep against dynamic ones (not in Box2D: off by default)
  bool enable_restitution_propagation;
  bool restart; // a demo asks for its world again (the settings and its state stay)

  // The camera a demo asks for: the centre, and the half-height of the view in metres (Box2D's zoom)
  ek_vec2_t camera_center;
  f32 camera_zoom;

  // Box2D's mouse drag
  ek_phys2d_body_h mouse_body;
  ek_phys2d_joint_h mouse_joint;
  ek_vec2_t mouse_point;
  f32 mouse_force_scale;

  s32 keys_down[DEMO_KEY_MAX_DOWN];
  u32 keys_down_count;

  demo_draw_cmd_t *draw;
  u32 draw_count;
  c8 *text;
  u32 text_len;

  c8 number_text[16][40]; // demo_g's results, reused in turn
  u32 number_next;
};

#define DEMO_STATE(T, c) ((T *)(c)->state)

// ---------------------------------------------------------------------------
// Random numbers: Box2D's samples' XorShift32, one stream per demo

static inline s32 demo_random_int(demo_ctx_t *c) {
  u32 x = c->seed;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  c->seed = x;
  return (s32)(x % (DEMO_RAND_LIMIT + 1u));
}
static inline s32 demo_random_int_range(demo_ctx_t *c, s32 lo, s32 hi) { return lo + demo_random_int(c) % (hi - lo + 1); }
// [-1, 1]
static inline f32 demo_random_float(demo_ctx_t *c) {
  f32 r = (f32)(demo_random_int(c) & DEMO_RAND_LIMIT);
  r /= DEMO_RAND_LIMIT;
  return 2.0f * r - 1.0f;
}
static inline f32 demo_random_float_range(demo_ctx_t *c, f32 lo, f32 hi) {
  f32 r = (f32)(demo_random_int(c) & DEMO_RAND_LIMIT);
  r /= DEMO_RAND_LIMIT;
  return (hi - lo) * r + lo;
}
static inline ek_vec2_t demo_random_vec2(demo_ctx_t *c, f32 lo, f32 hi) {
  ek_vec2_t v;
  v.x = demo_random_float_range(c, lo, hi);
  v.y = demo_random_float_range(c, lo, hi);
  return v;
}
static inline ek_phys2d_rot_t demo_random_rot(demo_ctx_t *c) { return ek_phys2d_rot_make(demo_random_float_range(c, -EK_PI, EK_PI)); }

// Box2D's RandomPolygon: a hull of 3 to 8 random points, rounded half the time.
static inline ek_phys2d_polygon_t demo_random_polygon(demo_ctx_t *c, f32 extent) {
  ek_vec2_t points[8];
  s32 count = 3 + demo_random_int(c) % 6;
  for (s32 i = 0; i < count; i++) points[i] = demo_random_vec2(c, -extent, extent);
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, (u32)count, DEMO_LINEAR_SLOP);
  if (hull.count > 0u) return ek_phys2d_poly_from_hull(&hull, 0.0f);
  return ek_phys2d_poly_square(extent);
}

// ---------------------------------------------------------------------------
// Drawing

static demo_draw_cmd_t *demo_draw_push(demo_ctx_t *c, demo_draw_kind_t kind, u32 color) {
  if (c->draw == NULL || c->draw_count >= DEMO_DRAW_CAPACITY) return NULL;
  demo_draw_cmd_t *d = &c->draw[c->draw_count++];
  *d = (demo_draw_cmd_t){ .kind = (u8)kind, .color = color };
  return d;
}
static inline void demo_draw_segment(demo_ctx_t *c, ek_vec2_t a, ek_vec2_t b, u32 color) {
  demo_draw_cmd_t *d = demo_draw_push(c, DEMO_DRAW_SEGMENT, color);
  if (d) { d->p[0] = a; d->p[1] = b; d->count = 2; }
}
static inline void demo_draw_point(demo_ctx_t *c, ek_vec2_t p, f32 size, u32 color) {
  demo_draw_cmd_t *d = demo_draw_push(c, DEMO_DRAW_POINT, color);
  if (d) { d->p[0] = p; d->radius = size; d->count = 1; }
}
static inline void demo_draw_circle(demo_ctx_t *c, ek_vec2_t center, f32 radius, u32 color) {
  demo_draw_cmd_t *d = demo_draw_push(c, DEMO_DRAW_CIRCLE, color);
  if (d) { d->p[0] = center; d->radius = radius; d->count = 1; }
}
static inline void demo_draw_solid_circle(demo_ctx_t *c, ek_phys2d_transform_t xf, f32 radius, u32 color) {
  demo_draw_cmd_t *d = demo_draw_push(c, DEMO_DRAW_SOLID_CIRCLE, color);
  if (d) { d->p[0] = xf.p; d->p[1] = ek_phys2d_xform_point(xf, (ek_vec2_t){ radius, 0.0f }); d->radius = radius; d->count = 2; }
}
static inline void demo_draw_polygon_pro(demo_ctx_t *c, demo_draw_kind_t kind, ek_phys2d_transform_t xf, const ek_vec2_t *v, u32 count,
                                  f32 radius, u32 color) {
  demo_draw_cmd_t *d = demo_draw_push(c, kind, color);
  if (!d) return;
  d->count = (u8)EK_MIN(count, 8u);
  for (u32 i = 0u; i < d->count; i++) d->p[i] = ek_phys2d_xform_point(xf, v[i]);
  d->radius = radius;
}
static inline void demo_draw_polygon(demo_ctx_t *c, const ek_vec2_t *v, u32 count, u32 color) {
  demo_draw_polygon_pro(c, DEMO_DRAW_POLYGON, EK_PHYS2D_TRANSFORM_IDENTITY, v, count, 0.0f, color);
}
static inline void demo_draw_solid_polygon(demo_ctx_t *c, ek_phys2d_transform_t xf, const ek_vec2_t *v, u32 count, f32 radius, u32 color) {
  demo_draw_polygon_pro(c, DEMO_DRAW_SOLID_POLYGON, xf, v, count, radius, color);
}
static inline void demo_draw_capsule(demo_ctx_t *c, ek_vec2_t p1, ek_vec2_t p2, f32 radius, u32 color) {
  demo_draw_cmd_t *d = demo_draw_push(c, DEMO_DRAW_CAPSULE, color);
  if (d) { d->p[0] = p1; d->p[1] = p2; d->radius = radius; d->count = 2; }
}
static inline void demo_draw_transform(demo_ctx_t *c, ek_phys2d_transform_t xf) {
  demo_draw_cmd_t *d = demo_draw_push(c, DEMO_DRAW_TRANSFORM, 0);
  if (!d) return;
  d->p[0] = xf.p;
  d->p[1] = ek_phys2d_xform_point(xf, (ek_vec2_t){ 0.2f, 0.0f });
  d->p[2] = ek_phys2d_xform_point(xf, (ek_vec2_t){ 0.0f, 0.2f });
  d->count = 3;
}
static inline void demo_draw_bounds(demo_ctx_t *c, ek_phys2d_aabb_t box, u32 color) {
  ek_vec2_t v[4] = { box.lower, { box.upper.x, box.lower.y }, box.upper, { box.lower.x, box.upper.y } };
  demo_draw_polygon(c, v, 4u, color);
}
static inline void demo_draw_text_v(demo_ctx_t *c, demo_draw_kind_t kind, ek_vec2_t p, u32 color, const c8 *fmt, va_list args) {
  if (c->text == NULL) return;
  demo_draw_cmd_t *d = demo_draw_push(c, kind, color);
  if (!d) return;
  u32 room = DEMO_TEXT_CAPACITY - c->text_len;
  sp_str_r s = sp_fmt_buf_v(c->text + c->text_len, room, sp_cstr_as_str(fmt), args);
  d->p[0] = p;
  d->count = 1;
  d->text_offset = c->text_len;
  d->text_len = s.err ? 0u : (u32)s.value.len;
  c->text_len += d->text_len;
}
// Numbers as C's printf writes them, for text that matches Box2D's samples. a >= 0 scaled by 10^shift (a float's
// value times a power of ten up to 10^12 is exact in a double), rounded to an integer with halves to even.
static inline u64 demo_round_scaled(f64 a, s32 shift) {
  static const f64 POW10[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16,
                               1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
  s32 k = shift < 0 ? -shift : shift;
  f64 t = shift >= 0 ? a * POW10[k > 22 ? 22 : k] : a / POW10[k > 22 ? 22 : k];
  if (t >= 1.8e19) return ~0ull;
  u64 n = (u64)t;
  f64 frac = t - (f64)n;
  if (frac > 0.5 || (frac == 0.5 && (n & 1u))) n++;
  return n;
}
// n's digits with a point before the last `decimals` (at least one digit before it).
static inline u32 demo_write_scaled(c8 *out, u64 n, s32 decimals) {
  c8 tmp[32];
  u32 k = 0u;
  do { tmp[k++] = (c8)('0' + n % 10u); n /= 10u; } while ((n != 0u || k < (u32)decimals + 1u) && k < 31u);
  u32 len = 0u;
  while (k > 0u) {
    out[len++] = tmp[--k];
    if (k == (u32)decimals && decimals > 0) out[len++] = '.';
  }
  return len;
}
static inline c8 *demo_number_buffer(demo_ctx_t *c) { return c->number_text[c->number_next++ % 16u]; }

// C's "%.<decimals>f" (decimals up to 12).
static inline sp_str_t demo_f(demo_ctx_t *c, f32 number, s32 decimals) {
  f64 value = (f64)number;
  c8 *out = demo_number_buffer(c);
  u32 len = 0u;
  s32 d = decimals < 0 ? 0 : decimals > 12 ? 12 : decimals;
  f64 a = value < 0.0 ? -value : value;
  if (value < 0.0 || (value == 0.0 && 1.0 / value < 0.0)) out[len++] = '-';
  if (a != a || a >= 1e15) return sp_str_lit("nan");
  len += demo_write_scaled(out + len, demo_round_scaled(a, d), d);
  return (sp_str_t){ out, len };
}

// C's "%.<precision>g" (precision 0 is C's default, 6): fixed or exponent notation by the exponent, trailing zeros
// dropped. The text lives in the context until 16 more numbers are made.
static inline sp_str_t demo_g_pro(demo_ctx_t *c, f32 number, s32 precision) {
  f64 value = (f64)number;
  static const f64 POW10[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16 };
  c8 *out = demo_number_buffer(c);
  u32 len = 0u;
  s32 p = precision <= 0 ? 6 : precision > 12 ? 12 : precision;
  f64 a = value < 0.0 ? -value : value;
  if (value < 0.0 || (value == 0.0 && 1.0 / value < 0.0)) out[len++] = '-';
  if (a != a || a > 1e300) {
    const c8 *word = a != a ? "nan" : "inf";
    for (u32 i = 0u; i < 3u; i++) out[len++] = word[i];
    return (sp_str_t){ out, len };
  }
  if (a == 0.0) { out[len++] = '0'; return (sp_str_t){ out, len }; }
  s32 x = 0; // the decimal exponent
  if (a >= 1.0) {
    while (x < 15 && a >= POW10[x + 1]) x++;
  } else {
    while (x > -16 && a * POW10[-x] < 1.0) x--;
  }
  // p significant digits; a carry (9.99 -> 10.0) moves the exponent
  u64 n = demo_round_scaled(a, p - 1 - x);
  if (n >= (u64)POW10[p]) { x++; n = demo_round_scaled(a, p - 1 - x); }
  bool fixed = x >= -4 && x < p;
  c8 digits[40];
  u32 dl = demo_write_scaled(digits, n, fixed ? (p - 1 - x) : (p - 1));
  if ((fixed && p - 1 - x > 0) || (!fixed && p > 1)) { // trailing zeros (and a bare point) go
    while (dl > 0u && digits[dl - 1u] == '0') dl--;
    if (dl > 0u && digits[dl - 1u] == '.') dl--;
  }
  for (u32 i = 0u; i < dl; i++) out[len++] = digits[i];
  if (!fixed) {
    s32 e = x < 0 ? -x : x;
    out[len++] = 'e';
    out[len++] = x < 0 ? '-' : '+';
    if (e >= 100) out[len++] = (c8)('0' + e / 100);
    out[len++] = (c8)('0' + (e / 10) % 10);
    out[len++] = (c8)('0' + e % 10);
  }
  return (sp_str_t){ out, len };
}
static inline sp_str_t demo_g(demo_ctx_t *c, f32 value) { return demo_g_pro(c, value, 0); }

// Text in the world (Box2D's DrawString); the format is sp_fmt's ("{}" with sp_fmt_* arguments).
static inline void demo_draw_string(demo_ctx_t *c, ek_vec2_t p, u32 color, const c8 *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  demo_draw_text_v(c, DEMO_DRAW_STRING, p, color, fmt, args);
  va_end(args);
}
// A line of text in the corner (Box2D's DrawScreenTextLine).
static inline void demo_text(demo_ctx_t *c, const c8 *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  demo_draw_text_v(c, DEMO_DRAW_TEXT_LINE, (ek_vec2_t){ 0.0f, 0.0f }, 0xFFFFFFu, fmt, args);
  va_end(args);
}

// ---------------------------------------------------------------------------
// Keys

static inline bool demo_key_down(const demo_ctx_t *c, s32 key) {
  for (u32 i = 0u; i < c->keys_down_count; i++) {
    if (c->keys_down[i] == key) return true;
  }
  return false;
}
static inline void demo_set_key(demo_ctx_t *c, s32 key, bool down) {
  for (u32 i = 0u; i < c->keys_down_count; i++) {
    if (c->keys_down[i] != key) continue;
    if (!down) c->keys_down[i] = c->keys_down[--c->keys_down_count];
    return;
  }
  if (down && c->keys_down_count < DEMO_KEY_MAX_DOWN) c->keys_down[c->keys_down_count++] = key;
}

// ---------------------------------------------------------------------------
// The world and its step

// Box2D's Sample::CreateWorld: the default world with the sample settings; demos that need another (gravity, a
// custom world) call it again with their own description.
// Box2D's Sample::CreateWorld: the old world (if any) goes, and its handles with it.
static inline void demo_create_world(demo_ctx_t *c, const ek_phys2d_world_desc_t *desc) {
  ek_phys2d_world_desc_t wd = desc ? *desc : c->def->world;
  wd.disable_sleep = wd.disable_sleep || !c->enable_sleep;
  if (!c->world_arena) c->world_arena = ek_arena_create(DEMO_WORLD_ARENA_RESERVE);
  c->world = NULL;
  if (!c->world_arena) return;
  ek_arena_clear(c->world_arena);
  c->world = ek_phys2d_world_create(c->world_arena, &wd);
  c->world_count += 1u;
  if (c->world) ek_phys2d_world_set_recycle_distance(c->world, c->recycle_distance);
  c->mouse_body = (ek_phys2d_body_h){ 0 };
  c->mouse_joint = (ek_phys2d_joint_h){ 0 };
}

// Box2D's Sample::Step: the mouse body follows the mouse, the settings apply, the world steps.
static inline void demo_world_step(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  if (c->mouse_joint.v != 0u && !ek_phys2d_joint_valid(w, c->mouse_joint)) {
    // The world or the grabbed body was destroyed.
    c->mouse_joint = (ek_phys2d_joint_h){ 0 };
    if (c->mouse_body.v != 0u) {
      ek_phys2d_body_destroy(w, c->mouse_body);
      c->mouse_body = (ek_phys2d_body_h){ 0 };
    }
  }
  if (c->mouse_body.v != 0u && c->time_step > 0.0f) {
    ek_phys2d_body_set_target_transform(w, c->mouse_body, (ek_phys2d_transform_t){ c->mouse_point, EK_PHYS2D_ROT_IDENTITY }, c->time_step, true);
  }
  ek_phys2d_world_enable_sleep(w, c->enable_sleep);
  ek_phys2d_world_enable_warm_starting(w, c->enable_warm_starting);
  ek_phys2d_world_enable_continuous(w, c->enable_continuous);
  ek_phys2d_world_enable_dynamic_continuous(w, c->enable_dynamic_continuous);
  ek_phys2d_world_set_restitution_iterations(w, (u32)c->restitution_iterations);
  ek_phys2d_world_enable_restitution_propagation(w, c->enable_restitution_propagation);
  ek_phys2d_world_step(w, c->time_step, (u32)c->sub_steps);
  if (c->time_step > 0.0f) c->step_count += 1u;
}

// One frame of the demo: its step (or the plain world step). time_step is 1/hertz, or 0 when paused.
static inline void demo_frame(demo_ctx_t *c, f32 time_step) {
  c->time_step = time_step;
  c->draw_count = 0u;
  c->text_len = 0u;
  if (c->def->step) c->def->step(c);
  else demo_world_step(c);
}

// ---------------------------------------------------------------------------
// The mouse: Box2D's Sample::MouseDown, a tiny box around the point finds a dynamic body; a kinematic body that
// never sleeps follows the mouse, and a motor joint pulls the grabbed point to it (spring 100 m g, angular friction).

typedef struct {
  ek_phys2d_world_t *world;
  ek_vec2_t point;
  ek_phys2d_body_h body;
} demo_pick_t;

static inline bool demo_pick_cb(ek_phys2d_shape_h shape, void *vctx) {
  demo_pick_t *q = (demo_pick_t *)vctx;
  ek_phys2d_body_h b = ek_phys2d_shape_get_body(q->world, shape);
  if (ek_phys2d_body_get_type(q->world, b) != EK_PHYS_DYNAMIC) return true;
  if (ek_phys2d_shape_test_point(q->world, shape, q->point)) {
    q->body = b;
    return false;
  }
  return true;
}

static inline void demo_mouse_down_default(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  ek_phys2d_world_t *w = c->world;
  if (c->mouse_joint.v != 0u || button != DEMO_MOUSE_LEFT) return;
  c->mouse_point = p;
  demo_pick_t q = { .world = w, .point = p };
  ek_phys2d_aabb_t box = { { p.x - 0.001f, p.y - 0.001f }, { p.x + 0.001f, p.y + 0.001f } };
  ek_phys2d_world_overlap_aabb(w, box, ek_phys_query_filter_default(), demo_pick_cb, &q);
  if (q.body.v == 0u) return;

  c->mouse_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .position = p, .disable_sleep = true });
  ek_phys2d_mass_data_t md = ek_phys2d_body_get_mass_data(w, q.body);
  f32 mg = md.mass * ek_vec2_length(ek_phys2d_world_get_gravity(w));
  ek_phys2d_motor_joint_desc_t mj = {
    .base = { .body_a = c->mouse_body, .body_b = q.body, .local_frame_b = { .p = ek_phys2d_body_local_point(w, q.body, p), .q = EK_PHYS2D_ROT_IDENTITY } },
    .linear_hertz = 7.5f,
    .linear_damping_ratio = 1.0f,
    .max_spring_force = c->mouse_force_scale * mg,
  };
  if (md.mass > 0.0f) {
    f32 lever = ek_sqrtf(md.inertia / md.mass);
    mj.max_velocity_torque = 0.25f * lever * mg;
  }
  c->mouse_joint = ek_phys2d_joint_create_motor(w, &mj);
}

static inline void demo_mouse_up_default(demo_ctx_t *c, s32 button) {
  if (c->mouse_joint.v == 0u || button != DEMO_MOUSE_LEFT) return;
  ek_phys2d_joint_destroy(c->world, c->mouse_joint, true);
  c->mouse_joint = (ek_phys2d_joint_h){ 0 };
  ek_phys2d_body_destroy(c->world, c->mouse_body);
  c->mouse_body = (ek_phys2d_body_h){ 0 };
}

static inline void demo_mouse_move_default(demo_ctx_t *c, ek_vec2_t p) {
  if (!ek_phys2d_joint_valid(c->world, c->mouse_joint)) c->mouse_joint = (ek_phys2d_joint_h){ 0 };
  c->mouse_point = p;
}

static inline void demo_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  if (c->def->mouse_down && c->def->mouse_down(c, p, button, mods)) return;
  demo_mouse_down_default(c, p, button);
}
static inline void demo_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  if (c->def->mouse_up && c->def->mouse_up(c, p, button)) return;
  demo_mouse_up_default(c, button);
}
static inline void demo_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  if (c->def->mouse_move) c->def->mouse_move(c, p);
  else demo_mouse_move_default(c, p);
}
static inline void demo_key(demo_ctx_t *c, s32 key) {
  if (c->def->key) c->def->key(c, key);
}

// ---------------------------------------------------------------------------
// Settings and building

// Box2D's SampleContext defaults.
// Box2D's CreateMotionLock: fixed rotation is the body's inverse inertia; locked axes are a motion lock joint to
// ground, framed at the body's centre.
typedef struct {
  bool linear_x, linear_y, fixed_rotation;
} demo_motion_lock_t;

static inline ek_phys2d_joint_h demo_create_motion_lock(demo_ctx_t *c, ek_phys2d_body_h ground, ek_phys2d_body_h body, demo_motion_lock_t flags) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_set_fixed_rotation(w, body, flags.fixed_rotation);
  if (!flags.linear_x && !flags.linear_y) return (ek_phys2d_joint_h){ 0 };
  ek_phys2d_rot_t qa = ek_phys2d_body_get_rotation(w, ground), qb = ek_phys2d_body_get_rotation(w, body);
  ek_phys2d_motion_lock_joint_desc_t jd = {
    .base = {
      .body_a = ground,
      .body_b = body,
      .local_frame_a = { ek_phys2d_body_local_point(w, ground, ek_phys2d_body_get_world_center(w, body)), { qa.c, -qa.s } },
      .local_frame_b = { ek_phys2d_body_get_local_center(w, body), { qb.c, -qb.s } },
    },
    .lock_linear_x = flags.linear_x,
    .lock_linear_y = flags.linear_y,
  };
  return ek_phys2d_joint_create_motion_lock(w, &jd);
}

static inline void demo_settings_default(demo_ctx_t *c) {
  c->hertz = 60.0f;
  c->sub_steps = 4;
  c->restitution_iterations = 2;
  c->recycle_distance = 0.05f;
  c->enable_sleep = true;
  c->enable_warm_starting = true;
  c->enable_continuous = true;
  c->enable_restitution_propagation = false;
  c->mouse_force_scale = 100.0f;
}

// A decimal number as C's strtof reads it (correctly rounded for the short numbers paths hold): the digits as an
// integer, one exact scale by a power of ten in f64, then f32. Returns the characters read (0: none).
static inline u32 demo_parse_f32(const c8 *p, f32 *out) {
  static const f64 POW10[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                               1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
  const c8 *s = p;
  bool negative = false;
  if (*s == '-' || *s == '+') negative = *s++ == '-';
  u64 digits = 0u;
  s32 exponent = 0, count = 0;
  for (; *s >= '0' && *s <= '9'; s++, count++) {
    if (digits < 100000000000000000ull) digits = digits * 10u + (u64)(*s - '0');
    else exponent++;
  }
  if (*s == '.') {
    for (s++; *s >= '0' && *s <= '9'; s++, count++) {
      if (digits < 100000000000000000ull) { digits = digits * 10u + (u64)(*s - '0'); exponent--; }
    }
  }
  if (count == 0) return 0u;
  if (*s == 'e' || *s == 'E') {
    const c8 *e = s + 1;
    bool eneg = false;
    if (*e == '-' || *e == '+') eneg = *e++ == '-';
    if (*e >= '0' && *e <= '9') {
      s32 ev = 0;
      for (; *e >= '0' && *e <= '9'; e++) ev = ev * 10 + (*e - '0');
      exponent += eneg ? -ev : ev;
      s = e;
    }
  }
  f64 v = (f64)digits;
  if (exponent < 0) v = exponent >= -22 ? v / POW10[-exponent] : 0.0;
  else if (exponent > 0) v = exponent <= 22 ? v * POW10[exponent] : v * 1e22;
  *out = (f32)(negative ? -v : v);
  return (u32)(s - p);
}

static inline bool demo_is_space(c8 ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v'; }

// Box2D's Sample::ParsePath: the M/L/H/V (and relative) commands of an SVG path, as chain points. y flips and the
// closing point, if it repeats the first, goes.
static inline u32 demo_parse_path(const c8 *path, ek_vec2_t offset, ek_vec2_t *points, u32 capacity, f32 scale) {
  u32 count = 0u;
  ek_vec2_t current = { 0.0f, 0.0f };
  const c8 *ptr = path;
  c8 command = *ptr;
  while (*ptr != 0) {
    if (!(*ptr >= '0' && *ptr <= '9') && *ptr != '-') {
      command = *ptr; // commands repeat implicitly
      if (command == 'M' || command == 'L' || command == 'H' || command == 'V' || command == 'm' || command == 'l' ||
          command == 'h' || command == 'v') {
        ptr += 2;
      }
      if (command == 'z') break;
    }
    f32 x = 0.0f, y = 0.0f;
    u32 n = 0u;
    switch (command) {
    case 'M': case 'L': case 'm': case 'l':
      n = demo_parse_f32(ptr, &x);
      if (n == 0u || ptr[n] != ',') return count;
      if (demo_parse_f32(ptr + n + 1, &y) == 0u) return count;
      if (command == 'M' || command == 'L') current = (ek_vec2_t){ x, y };
      else current = (ek_vec2_t){ current.x + x, current.y + y };
      break;
    case 'H': case 'h':
      if (demo_parse_f32(ptr, &x) == 0u) return count;
      current.x = command == 'H' ? x : current.x + x;
      break;
    case 'V': case 'v':
      if (demo_parse_f32(ptr, &y) == 0u) return count;
      current.y = command == 'V' ? y : current.y + y;
      break;
    default: return count;
    }
    points[count++] = (ek_vec2_t){ scale * (current.x + offset.x), -scale * (current.y + offset.y) };
    if (count == capacity) break;
    while (*ptr != 0 && !demo_is_space(*ptr)) ptr++;
    while (demo_is_space(*ptr)) ptr++;
  }
  if (count > 2u && ek_vec2_length(ek_vec2_sub(points[0], points[count - 1u])) <= DEMO_LINEAR_SLOP) count -= 1u;
  return count;
}

static inline void demo_shutdown(demo_ctx_t *c) {
  if (c->def && c->def->destroy && c->state) c->def->destroy(c);
  c->def = NULL;
  if (c->world_arena) ek_arena_destroy(c->world_arena);
  c->world_arena = NULL;
  c->world = NULL;
}

// Builds a demo in an arena (cleared first). keep_state: a restart keeps the demo's state (its settings), as
// Box2D's samples keep their members across m_context->restart.
static inline bool demo_build(demo_ctx_t *c, const demo_def_t *def, ek_arena_t *arena, bool keep_state) {
  void *saved = NULL;
  ek_temp_t t = ek_scratch_begin(arena);
  if (keep_state && c->def == def && c->state && def->state_size) {
    saved = ek_arena_push(t.arena, def->state_size, 16u);
    EK_MEM_COPY(saved, c->state, def->state_size);
  }
  if (c->def && c->def->destroy && c->state) c->def->destroy(c);
  ek_arena_clear(arena);
  c->def = def;
  c->arena = arena;
  c->seed = DEMO_RAND_SEED;
  c->step_count = 0u;
  c->restart = false;
  c->camera_center = (ek_vec2_t){ 0.0f, 20.0f };
  c->camera_zoom = 20.0f;
  c->keys_down_count = 0u;
  c->draw = EK_PUSH_ARRAY(arena, demo_draw_cmd_t, DEMO_DRAW_CAPACITY);
  c->text = EK_PUSH_ARRAY(arena, c8, DEMO_TEXT_CAPACITY);
  c->draw_count = 0u;
  c->text_len = 0u;
  c->state = def->state_size ? ek_arena_push(arena, def->state_size, 16u) : NULL;
  if (saved) EK_MEM_COPY(c->state, saved, def->state_size);
  ek_temp_end(t);
  demo_create_world(c, NULL);
  if (!c->world) return false;
  if (def->create) def->create(c);
  return true;
}
