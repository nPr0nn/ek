// Sample 34: 2D lighting with radiance cascades, two ways, in eleven scenes.
//
//   Colours        red, green and blue lamps circling pillars: coloured shadows where one lamp is blocked
//   Rooms          a floor plan: a warm lamp, a cool one, a spotlight, coloured walls lighting each other (bounce)
//   Stained glass  a lamp behind panes and discs of coloured glass: shadows in colour, darker where panes overlap
//   Prism          a white laser split into a rainbow by a turning prism; a lamp through a second prism and a block
//   Caustics       a ring mirror's cardioid round a lamp, a lens focusing a wide beam, a glass ball's focus
//   Skyline        sky light and a setting sun over a city: soft shadows from the sky, street lamps
//   Fog            lamps behind slats in a misty hall: shafts of light; a coloured glow of gas
//   Smoke          billows rising off embers and past a lamp
//   Pinhole        seven lamps through a hole in a wall: their image upside down on the far one
//   Splitters      a white beam taken apart by two dichroic mirrors; a beam caught between half mirrors
//   Beads          a lamp in a ring of glass balls; a beam zigzagging down a bar of glass
//
// The light is radiance cascades (rc.bento, compute): probes at every few pixels see light from near by along few
// directions, probes further apart see further along more, and each level takes the light beyond its reach from the
// one above. The second solver (hrc.bento, the one used unless you pick the other) marches nothing: it joins short
// segments into long ones and hands the light back down, so walls and fog cost nothing extra. It only knows light that
// shines evenly all round, so spotlights and the sky stay with the cascades, at half the resolution, and the two are
// added. Light bent by glass or turned by mirrors can't travel either way: a photon tracer on the lanes adds it
// (tracer.c). rc_view.bento draws the world from the result.
//
// The panel's profiler shows the GPU's time a stage; --bench and --check measure the solvers (probe.c).
//
//   left drag   move a light, wall, prism... (on empty floor: the tool: draw a wall, add a lamp)
//   wheel       turn what is under the mouse    Shift+wheel  resize it    right click  delete it
//   V W L       tools: move, wall, lamp         Tab / Shift+Tab  the next / last scene
//   1 to 5      views: lit, fluence, one cascade level ([ and ] pick it), distance field, caustics
//   I  the cascades' probes and intervals at the mouse   B  bounce   C  caustics   P  probe spacing
//   G  the solver: holographic with cascades, or cascades alone
//   F  the bilinear fix (each upper probe gets a ray of its own: no rings round small lights)
//   Space  animation   R  reset   H  the panel   Del  delete the selected   Esc  quit
//
// Draws through ek.h only (ek_compute_*, ek_shader_set_buffers, ek_lane_assist).
#include "ek.h"

// Formats into a char array and ends it with a zero (sp_fmt_buf doesn't): for ek_draw_text.
#define RC_FMT(buf, ...)                                                   \
  do {                                                                     \
    sp_str_r rc_fmt_ = sp_fmt_buf((buf), sizeof(buf) - 1, __VA_ARGS__);    \
    (buf)[rc_fmt_.err ? 0 : rc_fmt_.value.len] = '\0';                     \
  } while (0)

#define RC_W 960u
#define RC_H 540u
#define RC_N (RC_W * RC_H)
#define RC_MAX_OBJS 256u
#define RC_MAX_LEVELS 8u
#define RC_DIAGONAL 1102.0f

typedef enum { SHAPE_CIRCLE, SHAPE_BOX, SHAPE_CAPSULE, SHAPE_TRIANGLE, SHAPE_LENS, SHAPE_ARC } shape_kind_t;
typedef enum { MAT_LIGHT, MAT_WALL, MAT_GLASS, MAT_MIRROR, MAT_FILTER, MAT_LASER, MAT_FOG, MAT_SPLITTER, MAT_COUNT } material_t;
enum { VIEW_LIT, VIEW_FLUENCE, VIEW_CASCADE, VIEW_DISTANCE, VIEW_CAUSTICS, VIEW_COUNT };
enum { TOOL_MOVE, TOOL_WALL, TOOL_LAMP, TOOL_COUNT };
enum { SCENE_COLOURS, SCENE_ROOMS, SCENE_GLASS, SCENE_PRISM, SCENE_CAUSTICS, SCENE_SKYLINE, SCENE_FOG, SCENE_SMOKE,
       SCENE_PINHOLE, SCENE_SPLITTERS, SCENE_BEADS, SCENE_COUNT,
       SCENE_FURNACE = SCENE_COUNT, SCENE_ALL }; // the furnace: --check's
enum { SOLVER_MIXED, SOLVER_CASCADES, SOLVER_COUNT };
// What the GPU's time is kept by (ek_compute_zone_ms).
enum { Z_PICTURE, Z_SCENE, Z_EMIT, Z_CASCADES, Z_CELLS, Z_JOIN, Z_ARRIVE, Z_GATHER, Z_COUNT };

typedef struct {
  u8 shape, material;
  bool off;      // lights and lasers switched off
  bool fixed;    // the room's own walls: not picked
  f32 x, y, angle; // world px; radians, clockwise on screen (y is down)
  f32 size[3];   // per shape: see rc_shared.bento (an arc's half angle in radians)
  ek_color_t color; // a light's or laser's colour, a wall's albedo, glass's tint, a filter's colour
  f32 power;     // lights: radiance; lasers: fluence in the beam; fog: its own glow
  f32 cone;      // lights: half angle in degrees (180: all round)
  f32 ior, dispersion; // glass: index at 589 nm, Cauchy's B (um^2)
  f32 density;   // filters: how deeply they colour; fog: absorption per px
  f32 soft, smoke; // fog: its edge (px), how broken up it is (0 to 1; moving)
  f32 beam;      // lasers: the beam's width (px)
  // Animation (game time): turning, swinging about an angle, circling a point.
  f32 spin;
  f32 swing[3];  // centre angle, amplitude (radians), rate (radians/s)
  f32 orbit[5];  // centre x, y, radius (0: none), rate, phase
  f32 cs, sn;    // cos and sin of angle (obj_sync)
} obj_t;

// An object as the GPU reads it (rc_shared.bento).
typedef struct {
  f32 a[4], b[4], c[4], d[4];
} obj_gpu_t;

// Must match rc_shared.bento's Params.
typedef struct {
  u32 size[4];
  u32 level[4];
  u32 upper[4];
  u32 sec[4];
  f32 geo[4];
  u32 base[4];
  f32 look[4];
  f32 sky[4];
  f32 sky2[4];
  f32 sun[4];
  u32 lsec[4];
  u32 ext[4];
} rc_params_t;

_Static_assert(sizeof(rc_params_t) == 12u * 16u, "rc params: rows of 16 bytes");

// Must match rc_view.bento's params.
typedef struct {
  f32 w, h, view, exposure;
  f32 spacing, base_w, base_h, fluence_sec;
  f32 debug_spacing, debug_w, debug_h, debug_sec;
  f32 caustic_sec, caustic_w, caustic_h, emit_sec;
  f32 objects, hovered, selected, time;
  f32 floor, px, pad0, pad1;
} view_params_t;

typedef struct {
  u32 w, h, rays;
  f32 spacing, start, end;
} level_t;

typedef enum { P_SCENE, P_EMIT, P_CASCADE, P_AVERAGE, P_RESOLVE, P_HRC_CELLS, P_HRC_JOIN, P_HRC_ARRIVE, P_HRC_GATHER,
               P_COUNT } program_t;
static const char *const program_entries[P_COUNT] = {
  "rc_scene", "rc_emit", "rc_cascade", "rc_average", "rc_resolve", "hrc_cells", "hrc_join", "hrc_arrive", "hrc_gather",
};

static const u32 spacing_values[3] = { 1u, 2u, 4u };
static const char *const scene_names[SCENE_ALL] = { "Colours", "Rooms", "Glass", "Prism", "Caustics", "Skyline", "Fog", "Smoke",
                                                    "Pinhole", "Splitters", "Beads", "Furnace" };
static const char *const solver_names[SOLVER_COUNT] = { "Holographic + cascades", "Cascades" };

typedef struct demo demo_t;
#include "objects.c"
#include "tracer.c"

// The light buffer: the fluence, one cascade level's light (a view), the caustics, the cascades' part of the light.
#define RC_DIRECTIONAL_SEC (2u * RC_N + TR_CELLS)
#define RC_LIGHT_CELLS (RC_DIRECTIONAL_SEC + RC_N / 4u)

#include "hrc.c"
typedef struct probe probe_t;

struct demo {
  ek_compute_t programs[P_COUNT];
  ek_shader_t look;
  ek_texture_t white;
  ek_buffer_t prims_buf, scene_buf, casc_buf, light_buf;
  ek_buffer_t hrc_buf;  // hrc.bento's segments: made when first needed, for the finest spacing so far
  u32 hrc_size; // u32x2s
  hrc_layout_t hrc;
  u32 casc_section; // f32x4s a level of rays may take
  // The world.
  u32 scene;
  obj_t objs[RC_MAX_OBJS];
  u32 count;
  obj_gpu_t gpu[RC_MAX_OBJS], gpu_last[RC_MAX_OBJS];
  u32 gpu_last_count;
  bool scene_dirty;
  bool sky;
  f32 zenith[3], horizon[3], ground, sun_color[3], sun_power, sun_angle, sun_radius; // sun: degrees
  f32 sun_swing[2];  // amplitude (degrees), rate (radians/s): the sun's angle sways with the animation
  f32 floor_style;
  // Settings.
  u32 view, tool, spacing_choice, debug_level;
  bool spacing_picked;  // the person chose a spacing: no more stepping it from the GPU's time
  u32 slow_frames;      // frames in a row the GPU ran past 10 ms
  u32 solver;
  u32 live_solver, live_px; // this frame's (settled before drawing starts: buffers are made there)
  bool lit; // the light was computed this frame (the GPU skips frames when it is behind)
  f32 exposure, bounce, interval;
  bool caustics, animate, overlay, panel, bilinear_fix;
  s32 photons;
  // Interaction.
  s32 hovered, selected;
  bool dragging, drawing;
  ek_vec2_t grab, last_point, mouse;
  bool mouse_in;
  u32 lamp_next;
  ek_color_t wall_color;
  f32 time, sun_time;
  // The caustics.
  tracer_t tracer;
  f32 spectrum[TR_SPECTRUM][3];
  bool caustics_live; // the light buffer's caustics are not all zero
  u32 still;          // frames since the world last changed
  u32 trace_frame;
  // Levels this frame.
  level_t levels[RC_MAX_LEVELS];
  u32 level_count;
  u32 frame;
  f32 zone_ms[Z_COUNT]; // the profiler's, smoothed
  probe_t *probe;       // --bench, --check
};

// ---------------------------------------------------------------------------
// Levels

static u32 rc_levels(f32 spacing, f32 interval, level_t *out) {
  u32 n = 0;
  f32 a0 = spacing * interval, p4 = 1.0f;
  for (u32 i = 0; i < RC_MAX_LEVELS; i++) {
    f32 sp = spacing * (f32)(1u << i);
    level_t l = {
      .w = (u32)ek_ceilf((f32)RC_W / sp), .h = (u32)ek_ceilf((f32)RC_H / sp), .rays = 4u << (2u * i),
      .spacing = sp, .start = a0 * (p4 - 1.0f) / 3.0f, .end = a0 * (p4 * 4.0f - 1.0f) / 3.0f,
    };
    out[n++] = l;
    p4 *= 4.0f;
    if (l.end >= RC_DIAGONAL) break;
  }
  return n;
}

// The most f32x4s any level takes, over every spacing and interval the panel allows.
static u32 rc_max_section(void) {
  u32 most = 0;
  level_t l[RC_MAX_LEVELS];
  for (u32 s = 0; s < 3; s++) {
    u32 n = rc_levels((f32)spacing_values[s], 0.5f, l);
    for (u32 i = 0; i < n; i++) most = EK_MAX(most, l[i].w * l[i].h * l[i].rays);
  }
  return most;
}

// ---------------------------------------------------------------------------
// Objects

// The objects' cos and sin, after anything turned them.
static void obj_sync(demo_t *s) {
  for (u32 k = 0; k < s->count; k++) s->objs[k].cs = ek_cosf(s->objs[k].angle), s->objs[k].sn = ek_sinf(s->objs[k].angle);
}

static obj_t *obj_add(demo_t *s, u8 shape, u8 material, f32 x, f32 y, f32 angle_deg, f32 s0, f32 s1, f32 s2,
                      ek_color_t color) {
  if (s->count >= RC_MAX_OBJS) return NULL;
  obj_t *o = &s->objs[s->count++];
  *o = (obj_t){
    .shape = shape, .material = material, .x = x, .y = y, .angle = angle_deg * (EK_PI / 180.0f),
    .size = { s0, s1, s2 }, .color = color, .power = 1.0f, .cone = 180.0f, .ior = 1.5f, .density = 1.0f, .beam = 6.0f,
  };
  o->cs = ek_cosf(o->angle), o->sn = ek_sinf(o->angle);
  return o;
}

static void obj_delete(demo_t *s, s32 k) {
  if (k < 0 || (u32)k >= s->count) return;
  for (u32 i = (u32)k; i + 1u < s->count; i++) s->objs[i] = s->objs[i + 1u];
  s->count--;
  if (s->selected == k) s->selected = -1;
  else if (s->selected > k) s->selected--;
  s->hovered = -1;
}

// The object under p (world): the nearest within a few pixels, the smallest distance winning.
static s32 obj_pick(demo_t *s, ek_vec2_t p, f32 reach) {
  s32 best = -1;
  f32 best_d = reach;
  for (u32 k = 0; k < s->count; k++) {
    if (s->objs[k].fixed || s->objs[k].material == MAT_FOG) continue;
    f32 d = obj_sdf(&s->objs[k], p);
    if (d < best_d) best_d = d, best = (s32)k;
  }
  // Fog last: things stand in it.
  for (u32 k = 0; k < s->count && best < 0; k++) {
    if (!s->objs[k].fixed && s->objs[k].material == MAT_FOG && obj_sdf(&s->objs[k], p) < 0.0f) best = (s32)k;
  }
  return best;
}

static const ek_color_t lamp_colors[6] = {
  { 255, 150, 70, 255 }, { 90, 170, 255, 255 }, { 255, 70, 110, 255 },
  { 110, 255, 140, 255 }, { 200, 120, 255, 255 }, { 255, 240, 220, 255 },
};

#include "scenes.c"

static void demo_load_scene(demo_t *s, u32 scene) {
  s->scene = scene % SCENE_ALL;
  s->count = 0;
  s->selected = s->hovered = -1;
  s->dragging = s->drawing = false;
  s->sky = false;
  s->floor_style = 0.0f;
  s->exposure = 1.6f;
  s->bounce = 0.6f;
  s->sun_swing[0] = s->sun_swing[1] = 0.0f;
  s->time = s->sun_time = 0.0f;
  s->wall_color = EK_COLOR(150, 150, 160, 255);
  scene_builders[s->scene](s);
  s->scene_dirty = true;
  s->still = 0;
}

#include "probe.c"

// ---------------------------------------------------------------------------

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .width = 1280, .height = 720, .title = "ek 34 radiance cascades", .resizable = true })) {
    return NULL;
  }
  demo_t *s = EK_PUSH(ek_arena(e), demo_t);
  *s = (demo_t){
    .view = VIEW_LIT, .tool = TOOL_MOVE, .spacing_choice = 0, .debug_level = 2, .interval = 1.0f,
    .caustics = true, .animate = true, .panel = true, .bilinear_fix = true, .photons = 16384, .hovered = -1, .selected = -1,
  };
  s->casc_section = rc_max_section();
  u32 tr_cells = TR_CELLS;
  s->prims_buf = ek_buffer_create(e, NULL, (u64)RC_MAX_OBJS * sizeof(obj_gpu_t));
  s->scene_buf = ek_buffer_create(e, NULL, (u64)RC_N * 2u * 16u);
  s->casc_buf = ek_buffer_create(e, NULL, (u64)s->casc_section * 2u * 16u);
  s->light_buf = ek_buffer_create(e, NULL, (u64)RC_LIGHT_CELLS * 16u);
  for (u32 k = 0; k < P_COUNT; k++) s->programs[k] = ek_compute_load(e, k < P_HRC_CELLS ? "rc" : "hrc", program_entries[k]);
  s->look = ek_shader_load(e, "rc_view");
  ek_shader_set_buffers(e, s->look, (ek_buffer_t[4]){ s->prims_buf, s->scene_buf, s->light_buf });
  s->white = ek_texture_create(e, 1, 1, (const u8[4]){ 255, 255, 255, 255 });
  tr_spectrum_init(s->spectrum);
  s->tracer.spectrum = (const f32(*)[3])s->spectrum;
  s->tracer.grids = EK_PUSH_ARRAY(ek_arena(e), f32, (u64)TR_CHUNKS * tr_cells * 3u);
  s->tracer.touched = EK_PUSH_ARRAY(ek_arena(e), u8, (u64)TR_CHUNKS * TR_TILES);
  s->tracer.history = EK_PUSH_ARRAY(ek_arena(e), f32, (u64)tr_cells * 3u);
  s->tracer.upload = EK_PUSH_ARRAY(ek_arena(e), f32, (u64)tr_cells * 4u);
  demo_load_scene(s, SCENE_COLOURS);
  s->probe = probe_create(e);
  return s;
}

static bool demo_ready(demo_t *s) {
  for (u32 k = 0; k < P_COUNT; k++) {
    if (!s->programs[k].v) return false;
  }
  return s->look.v && s->prims_buf.v && s->scene_buf.v && s->casc_buf.v && s->light_buf.v;
}

// ---------------------------------------------------------------------------
// The GPU's part

static rc_params_t demo_params(demo_t *s) {
  u32 dbg = EK_MIN(s->debug_level, s->level_count - 1u);
  f32 sun = s->sun_angle + s->sun_swing[0] * ek_sinf(s->sun_time * s->sun_swing[1]);
  rc_params_t p = {
    .size = { RC_W, RC_H, s->count, s->frame },
    .sec = { 0, 0, RC_N, 0 },
    .base = { (RC_W + s->live_px - 1u) / s->live_px, (RC_H + s->live_px - 1u) / s->live_px, s->live_px,
              (u32)s->levels[dbg].spacing },
    .look = { s->bounce, s->sky ? 1.0f : 0.0f, s->bilinear_fix ? 1.0f : 0.0f, s->time },
    .sky = { s->zenith[0], s->zenith[1], s->zenith[2], s->sun_radius * (EK_PI / 180.0f) },
    .sky2 = { s->horizon[0], s->horizon[1], s->horizon[2], s->ground },
    .sun = { s->sun_color[0] * s->sun_power, s->sun_color[1] * s->sun_power, s->sun_color[2] * s->sun_power,
             sun * (EK_PI / 180.0f) },
    .lsec = { RC_N, 2u * RC_N, TR_W, TR_H },
  };
  return p;
}

static bool demo_dispatch(ek_t *e, demo_t *s, program_t program, u32 zone, const rc_params_t *p, u32 threads) {
  return ek_compute_dispatch(e, s->programs[program], &(ek_compute_dispatch_t){
    .groups = { (threads + 255u) / 256u, 1u, 1u },
    .params = p,
    .params_size = sizeof(*p),
    .buffers = { s->prims_buf, s->scene_buf, s->casc_buf, s->light_buf },
    .zone = zone,
  });
}

// Every level, top down, then level 0's fluence.
static void demo_cascades(ek_t *e, demo_t *s, const rc_params_t *p) {
  u32 dbg = EK_MIN(s->debug_level, s->level_count - 1u);
  for (s32 i = (s32)s->level_count - 1; i >= 0; i--) {
    const level_t *l = &s->levels[i];
    bool top = (u32)i + 1u == s->level_count;
    const level_t *u = top ? l : &s->levels[i + 1];
    rc_params_t q = *p;
    q.level[0] = l->w, q.level[1] = l->h, q.level[2] = l->rays, q.level[3] = (u32)i;
    q.upper[0] = u->w, q.upper[1] = u->h, q.upper[2] = u->rays, q.upper[3] = top ? 0u : 1u;
    q.sec[0] = ((u32)i & 1u) * s->casc_section;
    q.sec[1] = (((u32)i + 1u) & 1u) * s->casc_section;
    q.geo[0] = l->spacing, q.geo[1] = l->start, q.geo[2] = l->end, q.geo[3] = 2.0f * EK_PI / (f32)l->rays;
    demo_dispatch(e, s, P_CASCADE, Z_CASCADES, &q, l->w * l->h * l->rays);
    if (s->view == VIEW_CASCADE && (u32)i == dbg) demo_dispatch(e, s, P_AVERAGE, Z_CASCADES, &q, l->w * l->h);
  }
  rc_params_t r = *p;
  r.sec[0] = 0; // level 0's rays
  demo_dispatch(e, s, P_RESOLVE, Z_CASCADES, &r, s->levels[0].w * s->levels[0].h);
}

static void hrc_dispatch(ek_t *e, demo_t *s, program_t program, u32 zone, const hrc_params_t *p, u32 threads) {
  ek_compute_dispatch(e, s->programs[program], &(ek_compute_dispatch_t){
    .groups = { (threads + 255u) / 256u, 1u, 1u },
    .params = p,
    .params_size = sizeof(*p),
    .buffers = { s->prims_buf, s->scene_buf, s->hrc_buf, s->light_buf },
    .zone = zone,
  });
}

// The fluence of everything that shines evenly, plus the caustics and (directional) what the cascades left.
static void hrc_run(ek_t *e, demo_t *s, bool directional) {
  const hrc_layout_t *l = &s->hrc;
  hrc_params_t p = {
    .grid = { l->w, l->h, l->px, RC_W },
    .light = { 0, 2u * RC_N, RC_DIRECTIONAL_SEC, RC_N },
    .extra = { TR_W, TR_H, s->levels[0].w, s->levels[0].h },
    .look = { directional ? s->levels[0].spacing : 0.0f, 0.0f, 0.0f, 0.0f },
  };
  hrc_dispatch(e, s, P_HRC_CELLS, Z_CELLS, &p, l->w * l->h);
  for (u32 a = 0; a < 2; a++) {
    const hrc_axis_t *x = &l->axis[a];
    for (u32 k = 1; k < x->levels; k++) {
      hrc_params_t q = p;
      q.seg[0] = 1u << k, q.seg[1] = x->blocks[k], q.seg[2] = x->rows, q.seg[3] = a;
      q.mem[0] = x->kept[k - 1u], q.mem[1] = x->kept[k], q.mem[2] = l->scratch[(k - 1u) & 1u], q.mem[3] = l->scratch[k & 1u];
      q.arr[2] = k + 1u == x->levels ? 1u : 0u;
      hrc_dispatch(e, s, P_HRC_JOIN, Z_JOIN, &q, x->count[k]);
    }
    for (u32 k = x->levels; k-- > 0;) {
      hrc_params_t q = p;
      q.seg[0] = 1u << k, q.seg[1] = x->blocks[k], q.seg[2] = x->rows, q.seg[3] = a;
      q.mem[0] = x->kept[k];
      q.arr[0] = l->scratch[(k + 1u) & 1u], q.arr[1] = l->scratch[k & 1u], q.arr[2] = k + 1u == x->levels ? 1u : 0u;
      hrc_dispatch(e, s, P_HRC_ARRIVE, Z_ARRIVE, &q, x->count[k]);
    }
    hrc_params_t q = p;
    q.seg[0] = 1u, q.seg[1] = x->blocks[0], q.seg[2] = x->rows, q.seg[3] = a;
    q.arr[1] = l->scratch[0];
    hrc_dispatch(e, s, P_HRC_GATHER, Z_GATHER, &q, l->w * l->h);
  }
}

// Light the holographic solver can't carry: it leaves its source differently in different directions.
static bool demo_directional(const demo_t *s) {
  if (s->sky) return true;
  for (u32 k = 0; k < s->count; k++) {
    const obj_t *o = &s->objs[k];
    if (o->material == MAT_LIGHT && o->cone < 179.5f && !o->off && o->power > 0.0f) return true;
  }
  return false;
}

static void demo_light(ek_t *e, demo_t *s) {
  rc_params_t p = demo_params(s);
  if (s->scene_dirty) s->scene_dirty = !demo_dispatch(e, s, P_SCENE, Z_SCENE, &p, RC_N);
  s->lit = demo_dispatch(e, s, P_EMIT, Z_EMIT, &p, RC_N);
  if (!s->lit) return;
  if (s->live_solver == SOLVER_MIXED) {
    bool directional = demo_directional(s);
    if (directional) {
      // The cascades for that light alone, into a section of their own.
      p.ext[0] = 1u;
      p.base[0] = s->levels[0].w, p.base[1] = s->levels[0].h, p.base[2] = (u32)s->levels[0].spacing;
      p.sec[3] = RC_DIRECTIONAL_SEC;
      demo_cascades(e, s, &p);
    }
    hrc_run(e, s, directional);
  } else {
    demo_cascades(e, s, &p);
  }
}

// The caustics: traced on the lanes, averaged over frames (more while nothing moves), uploaded.
static void demo_caustics(ek_t *e, demo_t *s, bool changed) {
  s->still = changed ? 0u : EK_MIN(s->still + 1u, 1000u);
  bool traced = false;
  if (s->caustics) {
    // While things move, about the last few frames; once still, a growing average (up to 48 frames).
    f32 blend = changed ? 0.35f : EK_MIN(1.0f / (f32)(EK_MIN(s->still, 47u) + 1u), 0.35f);
    traced = tr_run(&s->tracer, s->objs, s->count, (u32)s->photons, ++s->trace_frame, blend);
  }
  if (traced) {
    ek_buffer_update(e, s->light_buf, (u64)RC_N * 2u * 16u, s->tracer.upload, (u64)TR_CELLS * 16u);
    s->caustics_live = true;
  } else if (s->caustics_live) {
    EK_MEM_ZERO(s->tracer.upload, (u64)TR_CELLS * 16u);
    EK_MEM_ZERO(s->tracer.history, (u64)TR_CELLS * 12u);
    ek_buffer_update(e, s->light_buf, (u64)RC_N * 2u * 16u, s->tracer.upload, (u64)TR_CELLS * 16u);
    s->caustics_live = false;
  }
}

// ---------------------------------------------------------------------------
// Animation and input

static void demo_animate(demo_t *s, f32 dt) {
  if (!s->animate) return;
  s->time += dt;
  s->sun_time += dt;
  for (u32 k = 0; k < s->count; k++) {
    obj_t *o = &s->objs[k];
    if ((s32)k == s->selected && s->dragging) continue;
    o->angle += o->spin * dt;
    if (o->swing[1] != 0.0f) o->angle = o->swing[0] + o->swing[1] * ek_sinf(s->time * o->swing[2]);
    if (o->orbit[2] > 0.0f) {
      f32 a = o->orbit[4] + s->time * o->orbit[3];
      o->x = o->orbit[0] + o->orbit[2] * ek_cosf(a);
      o->y = o->orbit[1] + o->orbit[2] * ek_sinf(a);
    }
  }
}

// A thing the hand moves stops moving by itself.
static void obj_still(obj_t *o) {
  o->spin = 0.0f;
  o->swing[1] = 0.0f;
  o->orbit[2] = 0.0f;
}

static void demo_input(ek_t *e, demo_t *s, ek_ui_t *ui, ek_rect_t place, f32 scale) {
  ek_vec2_t m = ek_mouse_pos(e);
  ek_vec2_t w = { (m.x - place.x) / scale, (m.y - place.y) / scale };
  bool over = !ek_ui_wants_mouse(ui);
  s->mouse = w;
  s->mouse_in = over && w.x >= 0.0f && w.y >= 0.0f && w.x < (f32)RC_W && w.y < (f32)RC_H;
  if (!s->dragging) s->hovered = s->mouse_in ? obj_pick(s, w, 6.0f / EK_MIN(scale, 1.0f)) : -1;

  if (s->mouse_in && ek_mouse_pressed(e, EK_MOUSE_LEFT)) {
    if (s->hovered >= 0 && s->tool != TOOL_WALL) {
      s->selected = s->hovered;
      s->dragging = true;
      obj_t *o = &s->objs[s->selected];
      s->grab = v2(o->x - w.x, o->y - w.y);
    } else if (s->tool == TOOL_WALL) {
      s->drawing = true;
      s->last_point = w;
      s->selected = -1;
    } else if (s->tool == TOOL_LAMP) {
      obj_t *o = obj_add(s, SHAPE_CIRCLE, MAT_LIGHT, w.x, w.y, 0.0f, 10.0f, 0, 0, lamp_colors[s->lamp_next++ % 6u]);
      if (o) {
        o->power = 6.0f;
        s->selected = (s32)s->count - 1;
        s->dragging = true;
        s->grab = v2(0, 0);
      }
    } else {
      s->selected = -1;
    }
  }
  if (s->dragging && s->selected >= 0) {
    obj_t *o = &s->objs[s->selected];
    obj_still(o);
    o->x = ek_clampf(w.x + s->grab.x, 0.0f, (f32)RC_W);
    o->y = ek_clampf(w.y + s->grab.y, 0.0f, (f32)RC_H);
  }
  if (s->drawing) {
    // A freehand wall: a capsule every few pixels the mouse goes.
    ek_vec2_t d = v2_sub(w, s->last_point);
    f32 len = v2_len(d);
    if (len >= 12.0f) {
      ek_vec2_t mid = v2_scale(v2_add(w, s->last_point), 0.5f);
      obj_add(s, SHAPE_CAPSULE, MAT_WALL, mid.x, mid.y, ek_atan2f(d.y, d.x) * (180.0f / EK_PI), len * 0.5f, 5.0f, 0.0f,
              s->wall_color);
      s->last_point = w;
    }
  }
  if (!ek_mouse_down(e, EK_MOUSE_LEFT)) s->dragging = s->drawing = false;
  if (s->mouse_in && ek_mouse_pressed(e, EK_MOUSE_RIGHT) && s->hovered >= 0) obj_delete(s, s->hovered);

  // The wheel turns (or with Shift resizes) what is under the mouse, else the selected.
  s32 target = s->hovered >= 0 ? s->hovered : s->selected;
  f32 wheel = s->mouse_in ? ek_mouse_wheel(e).y : 0.0f;
  if (wheel != 0.0f && target >= 0) {
    obj_t *o = &s->objs[target];
    obj_still(o);
    if (ek_mods(e) & EK_MOD_SHIFT) {
      f32 k = ek_powf(1.1f, wheel);
      o->size[0] = ek_clampf(o->size[0] * k, 2.0f, 400.0f);
      if (o->shape != SHAPE_ARC) o->size[1] = ek_clampf(o->size[1] * k, 1.0f, 400.0f);
      if (o->shape == SHAPE_BOX) o->size[2] *= k;
    } else {
      o->angle += wheel * (7.5f * EK_PI / 180.0f);
    }
  }
}

// ---------------------------------------------------------------------------
// Drawing on top: the cascades at the mouse

static ek_color_t level_color(u32 i) { return ek_color_hsv(30.0f + 55.0f * (f32)i, 0.75f, 1.0f, 1.0f); }

static void demo_overlay(ek_t *e, demo_t *s, ek_rect_t place, f32 scale) {
  if (!s->overlay || !s->mouse_in) return;
  for (u32 i = 0; i < s->level_count; i++) {
    const level_t *l = &s->levels[i];
    ek_vec2_t c = { (ek_floorf(s->mouse.x / l->spacing) + 0.5f) * l->spacing,
                    (ek_floorf(s->mouse.y / l->spacing) + 0.5f) * l->spacing };
    ek_vec2_t sc = { place.x + c.x * scale, place.y + c.y * scale };
    ek_color_t col = ek_color_fade(level_color(i), 0.75f);
    u32 shown = EK_MIN(l->rays, 32u);
    for (u32 r = 0; r < shown; r++) {
      f32 a = ((f32)(r * (l->rays / shown)) + 0.5f * (f32)(l->rays / shown)) * 2.0f * EK_PI / (f32)l->rays;
      ek_vec2_t d = { ek_cosf(a), ek_sinf(a) };
      ek_vec2_t from = { sc.x + d.x * l->start * scale, sc.y + d.y * l->start * scale };
      ek_vec2_t to = { sc.x + d.x * l->end * scale, sc.y + d.y * l->end * scale };
      ek_draw_line(e, from, to, 1.2f, col);
    }
    ek_draw_circle(e, sc, 3.0f, level_color(i));
  }
}

// ---------------------------------------------------------------------------
// The panel

static const char *const view_names[VIEW_COUNT] = { "Lit", "Fluence", "Cascade", "Distance", "Caustics" };
static const char *const tool_names[TOOL_COUNT] = { "Move", "Wall", "Lamp" };
static const char *const material_names[MAT_COUNT] = { "Lamp", "Wall", "Glass", "Mirror", "Filter", "Laser", "Fog", "Splitter" };

static void demo_add_menu(demo_t *s, ek_ui_t *ui) {
  f32 x = 480.0f, y = 270.0f;
  obj_t *o = NULL;
  if (ek_ui_button(ui, sp_str_lit("Lamp")).clicked) {
    o = obj_add(s, SHAPE_CIRCLE, MAT_LIGHT, x, y, 0, 10, 0, 0, lamp_colors[s->lamp_next++ % 6u]);
    if (o) o->power = 6.0f;
  }
  if (ek_ui_button(ui, sp_str_lit("Spotlight")).clicked) {
    o = obj_add(s, SHAPE_CIRCLE, MAT_LIGHT, x, y, 90, 9, 0, 0, EK_COLOR(255, 235, 200, 255));
    if (o) o->power = 10.0f, o->cone = 25.0f;
  }
  if (ek_ui_button(ui, sp_str_lit("Laser")).clicked) {
    o = obj_add(s, SHAPE_BOX, MAT_LASER, x, y, 0, 22, 8, 3, EK_COLOR(255, 255, 255, 255));
    if (o) o->power = 2.5f;
  }
  if (ek_ui_button(ui, sp_str_lit("Pillar")).clicked) o = obj_add(s, SHAPE_CIRCLE, MAT_WALL, x, y, 0, 24, 0, 0, s->wall_color);
  if (ek_ui_button(ui, sp_str_lit("Block")).clicked) o = obj_add(s, SHAPE_BOX, MAT_WALL, x, y, 0, 40, 14, 3, s->wall_color);
  if (ek_ui_button(ui, sp_str_lit("Prism")).clicked) {
    o = obj_add(s, SHAPE_TRIANGLE, MAT_GLASS, x, y, 0, 60, 0, 0, EK_COLOR(240, 248, 255, 255));
    if (o) o->dispersion = 0.03f;
  }
  if (ek_ui_button(ui, sp_str_lit("Lens")).clicked) o = obj_add(s, SHAPE_LENS, MAT_GLASS, x, y, 0, 16, 70, 0, EK_COLOR(240, 248, 255, 255));
  if (ek_ui_button(ui, sp_str_lit("Ball")).clicked) o = obj_add(s, SHAPE_CIRCLE, MAT_GLASS, x, y, 0, 40, 0, 0, EK_COLOR(240, 248, 255, 255));
  if (ek_ui_button(ui, sp_str_lit("Mirror")).clicked) o = obj_add(s, SHAPE_BOX, MAT_MIRROR, x, y, 90, 50, 2.5f, 0, EK_COLOR(235, 235, 240, 255));
  if (ek_ui_button(ui, sp_str_lit("Curved mirror")).clicked) {
    o = obj_add(s, SHAPE_ARC, MAT_MIRROR, x, y, 180, 90, 2.5f, 0.6f, EK_COLOR(235, 235, 240, 255));
  }
  if (ek_ui_button(ui, sp_str_lit("Filter")).clicked) o = obj_add(s, SHAPE_BOX, MAT_FILTER, x, y, 0, 36, 6, 1, lamp_colors[s->lamp_next++ % 6u]);
  if (ek_ui_button(ui, sp_str_lit("Fog")).clicked) {
    o = obj_add(s, SHAPE_CIRCLE, MAT_FOG, x, y, 0, 110, 0, 0, EK_COLOR(235, 240, 245, 255));
    if (o) o->density = 0.02f, o->power = 0.0f, o->soft = 40.0f;
  }
  if (ek_ui_button(ui, sp_str_lit("Splitter")).clicked) o = obj_add(s, SHAPE_BOX, MAT_SPLITTER, x, y, 45, 40, 2.0f, 0, EK_COLOR(188, 188, 188, 255));
  if (o) s->selected = (s32)(o - s->objs);
}

static void demo_object_panel(demo_t *s, ek_ui_t *ui) {
  if (s->selected < 0) {
    ek_ui_label(ui, sp_str_lit("Click something to edit it."));
    return;
  }
  obj_t *o = &s->objs[s->selected];
  ek_ui_labelf(ui, "{} #{}", sp_fmt_cstr(material_names[o->material]), sp_fmt_int(s->selected));
  EK_UI_FORM(ui, "object") {
    if (o->material == MAT_LIGHT || o->material == MAT_LASER) {
      bool on = !o->off;
      EK_UI_FORM_ROW(ui, "On") ek_ui_checkbox(ui, sp_str_lit("##on"), &on);
      o->off = !on;
    }
    EK_UI_FORM_ROW(ui, "Colour") ek_ui_color(ui, sp_str_lit("##colour"), &o->color);
    f32 deg = o->angle * (180.0f / EK_PI);
    deg -= 360.0f * ek_floorf(deg / 360.0f);
    if (ek_ui_slider(ui, sp_str_lit("Angle"), &deg, 0.0f, 360.0f).changed) o->angle = deg * (EK_PI / 180.0f), obj_still(o);
    switch (o->shape) {
    case SHAPE_CIRCLE: ek_ui_slider(ui, sp_str_lit("Radius"), &o->size[0], 2.0f, 200.0f); break;
    case SHAPE_BOX:
      ek_ui_slider(ui, sp_str_lit("Half width"), &o->size[0], 2.0f, 400.0f);
      ek_ui_slider(ui, sp_str_lit("Half height"), &o->size[1], 1.0f, 300.0f);
      ek_ui_slider(ui, sp_str_lit("Corner"), &o->size[2], 0.0f, 40.0f);
      break;
    case SHAPE_CAPSULE:
      ek_ui_slider(ui, sp_str_lit("Half length"), &o->size[0], 0.0f, 400.0f);
      ek_ui_slider(ui, sp_str_lit("Radius"), &o->size[1], 1.0f, 60.0f);
      break;
    case SHAPE_TRIANGLE: ek_ui_slider(ui, sp_str_lit("Radius"), &o->size[0], 5.0f, 250.0f); break;
    case SHAPE_LENS:
      ek_ui_slider(ui, sp_str_lit("Half thickness"), &o->size[0], 1.0f, 80.0f);
      ek_ui_slider(ui, sp_str_lit("Half aperture"), &o->size[1], 5.0f, 200.0f);
      break;
    default: {
      ek_ui_slider(ui, sp_str_lit("Radius"), &o->size[0], 10.0f, 300.0f);
      ek_ui_slider(ui, sp_str_lit("Half thickness"), &o->size[1], 1.0f, 20.0f);
      f32 half = o->size[2] * (180.0f / EK_PI);
      if (ek_ui_slider(ui, sp_str_lit("Half angle"), &half, 5.0f, 179.0f).changed) o->size[2] = half * (EK_PI / 180.0f);
      break;
    }
    }
    switch (o->material) {
    case MAT_LIGHT:
      ek_ui_slider(ui, sp_str_lit("Radiance"), &o->power, 0.0f, 30.0f);
      ek_ui_slider(ui, sp_str_lit("Cone (half, degrees)"), &o->cone, 5.0f, 180.0f);
      break;
    case MAT_LASER:
      ek_ui_slider(ui, sp_str_lit("Power"), &o->power, 0.0f, 10.0f);
      if (ek_ui_slider(ui, sp_str_lit("Beam width"), &o->beam, 1.0f, 200.0f).changed) {
        o->size[1] = EK_MAX(8.0f, o->beam * 0.5f + 3.0f);
      }
      break;
    case MAT_GLASS:
      ek_ui_slider(ui, sp_str_lit("Refractive index"), &o->ior, 1.0f, 2.5f);
      ek_ui_slider(ui, sp_str_lit("Dispersion"), &o->dispersion, 0.0f, 0.1f);
      break;
    case MAT_FOG:
      ek_ui_slider(ui, sp_str_lit("Absorption a px"), &o->density, 0.0f, 0.3f);
      ek_ui_slider(ui, sp_str_lit("Glow"), &o->power, 0.0f, 5.0f);
      ek_ui_slider(ui, sp_str_lit("Soft edge"), &o->soft, 0.5f, 200.0f);
      ek_ui_slider(ui, sp_str_lit("Smoke"), &o->smoke, 0.0f, 1.0f);
      break;
    case MAT_FILTER: ek_ui_slider(ui, sp_str_lit("Density"), &o->density, 0.0f, 4.0f); break;
    default: break;
    }
  }
  if (ek_ui_button(ui, sp_str_lit("Delete (Del)")).clicked) obj_delete(s, s->selected);
}

static void demo_panel(ek_t *e, ek_ui_t *ui, demo_t *s) {
  ek_stats_t st = ek_stats(e);
  ek_ui_labelf(ui, "{:.0} fps   GPU {:.2} ms   frame (CPU) {:.2} ms", sp_fmt_float((f64)ek_fps(e)),
               sp_fmt_float((f64)st.gpu_ms), sp_fmt_float((f64)st.game_ms));
  u32 scene = s->scene;
  ek_ui_dropdown(ui, sp_str_lit("Scene (Tab)"), scene_names, SCENE_COUNT, &scene);
  if (scene != s->scene) demo_load_scene(s, scene);
  ek_ui_segmented(ui, sp_str_lit("view"), view_names, VIEW_COUNT, &s->view);
  ek_ui_segmented(ui, sp_str_lit("tool"), tool_names, TOOL_COUNT, &s->tool);
  u64 rays = 0;
  for (u32 i = 0; i < s->level_count; i++) rays += (u64)s->levels[i].w * s->levels[i].h * s->levels[i].rays;
  ek_ui_labelf(ui, "{} levels, {}k rays a frame, {} objects", sp_fmt_uint(s->level_count), sp_fmt_uint(rays / 1000u),
               sp_fmt_uint(s->count));
  if (s->caustics && s->tracer.pair_count) {
    ek_ui_labelf(ui, "caustics: {}k photons from {} lamp-target pairs", sp_fmt_uint(s->tracer.photons / 1000u),
                 sp_fmt_uint(s->tracer.pair_count));
  }
  if (ek_ui_collapsing(ui, sp_str_lit("GPU time a stage"), true)) profiler_panel(ui, s);
  EK_UI_FORM(ui, "light") {
    EK_UI_FORM_ROW(ui, "Solver (G)") ek_ui_segmented(ui, sp_str_lit("solver"), solver_names, SOLVER_COUNT, &s->solver);
    ek_ui_slider(ui, sp_str_lit("Exposure"), &s->exposure, 0.1f, 8.0f);
    ek_ui_slider(ui, sp_str_lit("Bounce"), &s->bounce, 0.0f, 1.0f);
    static const char *const spacings[3] = { "1 px", "2 px", "4 px" };
    u32 was = s->spacing_choice;
    EK_UI_FORM_ROW(ui, "Probe spacing") ek_ui_segmented(ui, sp_str_lit("spacing"), spacings, 3, &s->spacing_choice);
    if (s->spacing_choice != was) s->spacing_picked = true;
    ek_ui_slider(ui, sp_str_lit("First interval (x spacing)"), &s->interval, 0.5f, 2.0f);
    EK_UI_FORM_ROW(ui, "Bilinear fix (F)") ek_ui_checkbox(ui, sp_str_lit("##fix"), &s->bilinear_fix);
    if (s->view == VIEW_CASCADE) {
      s32 level = (s32)s->debug_level;
      ek_ui_drag_s32(ui, sp_str_lit("Cascade level"), &level, 0.05f, 0, (s32)s->level_count - 1);
      s->debug_level = (u32)level;
    }
    EK_UI_FORM_ROW(ui, "Caustics") ek_ui_checkbox(ui, sp_str_lit("##caustics"), &s->caustics);
    ek_ui_drag_s32(ui, sp_str_lit("Photons a frame"), &s->photons, 200.0f, 1024, 524288);
    EK_UI_FORM_ROW(ui, "Animation") ek_ui_checkbox(ui, sp_str_lit("##animate"), &s->animate);
    EK_UI_FORM_ROW(ui, "Probes at the mouse") ek_ui_checkbox(ui, sp_str_lit("##overlay"), &s->overlay);
    if (s->sky) {
      ek_ui_slider(ui, sp_str_lit("Sun angle"), &s->sun_angle, -180.0f, 0.0f);
      ek_ui_slider(ui, sp_str_lit("Sun"), &s->sun_power, 0.0f, 400.0f);
    }
  }
  if (ek_ui_collapsing(ui, sp_str_lit("Selected"), true)) demo_object_panel(s, ui);
  if (ek_ui_collapsing(ui, sp_str_lit("Add"), false)) demo_add_menu(s, ui);
  if (ek_ui_button(ui, sp_str_lit("Reset the scene (R)")).clicked) demo_load_scene(s, s->scene);
}

// The world's rect in the window: as large as fits, centred.
static ek_rect_t demo_place(ek_t *e) {
  f32 cw = (f32)ek_canvas_width(e), ch = (f32)ek_canvas_height(e);
  f32 scale = EK_MIN(cw / (f32)RC_W, ch / (f32)RC_H);
  f32 w = (f32)RC_W * scale, h = (f32)RC_H * scale;
  return (ek_rect_t){ ek_floorf((cw - w) * 0.5f), ek_floorf((ch - h) * 0.5f), w, h };
}

// This frame's solver and spacing, and the memory they need (made before drawing starts).
static void demo_settle(ek_t *e, demo_t *s) {
  s->live_px = spacing_values[s->spacing_choice];
  s->live_solver = s->view == VIEW_CASCADE ? SOLVER_CASCADES : s->solver; // a level to look at: all the light in them
  if (s->live_solver != SOLVER_MIXED) return;
  if (s->hrc.px != s->live_px) s->hrc = hrc_layout(s->live_px);
  if (s->hrc.size <= s->hrc_size) return;
  ek_buffer_unload(e, s->hrc_buf);
  s->hrc_buf = ek_buffer_create(e, NULL, (u64)s->hrc.size * 8u);
  s->hrc_size = s->hrc_buf.v ? s->hrc.size : 0u;
  EK_LOG(EK_LOG_INFO, "rc", "holographic solver at {} px: {} MB", sp_fmt_uint(s->live_px), sp_fmt_uint(s->hrc.size / 131072u));
  if (!s->hrc_buf.v) s->solver = s->live_solver = SOLVER_CASCADES;
}

void ek_game_frame(ek_t *e, void *state) {
  demo_t *s = state;
  f32 dt = EK_MIN(ek_frame_dt(e), 1.0f / 30.0f);
  ek_rect_t place = demo_place(e);
  f32 scale = place.width / (f32)RC_W;
  if (s->probe) probe_begin(e, s);
  demo_settle(e, s);

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(4, 4, 6, 255));
  ek_ui_t *ui = ek_ui(e);
  ek_ui_set_keyboard_nav(ui, false); // Tab switches scenes
  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_TAB)) demo_load_scene(s, (s->scene + ((ek_mods(e) & EK_MOD_SHIFT) ? SCENE_COUNT - 1u : 1u)) % SCENE_COUNT);
    if (ek_key_pressed(e, EK_KEY_H)) s->panel = !s->panel;
    if (ek_key_pressed(e, EK_KEY_R)) demo_load_scene(s, s->scene);
    if (ek_key_pressed(e, EK_KEY_B)) s->bounce = s->bounce > 0.0f ? 0.0f : 0.6f;
    if (ek_key_pressed(e, EK_KEY_C)) s->caustics = !s->caustics;
    if (ek_key_pressed(e, EK_KEY_I)) s->overlay = !s->overlay;
    if (ek_key_pressed(e, EK_KEY_G)) s->solver = (s->solver + 1u) % SOLVER_COUNT;
    if (ek_key_pressed(e, EK_KEY_F)) s->bilinear_fix = !s->bilinear_fix;
    if (ek_key_pressed(e, EK_KEY_P)) s->spacing_choice = (s->spacing_choice + 1u) % 3u, s->spacing_picked = true;
    if (ek_key_pressed(e, EK_KEY_SPACE)) s->animate = !s->animate;
    if (ek_key_pressed(e, EK_KEY_V)) s->tool = TOOL_MOVE;
    if (ek_key_pressed(e, EK_KEY_W)) s->tool = TOOL_WALL;
    if (ek_key_pressed(e, EK_KEY_L)) s->tool = TOOL_LAMP;
    if (ek_key_pressed(e, EK_KEY_LEFT_BRACKET) && s->debug_level > 0) s->debug_level--;
    if (ek_key_pressed(e, EK_KEY_RIGHT_BRACKET)) s->debug_level++;
    if (ek_key_pressed(e, EK_KEY_DELETE) || ek_key_pressed(e, EK_KEY_BACKSPACE)) obj_delete(s, s->selected);
    for (u32 k = 0; k < VIEW_COUNT; k++) {
      if (ek_key_pressed(e, (ek_key_t)(EK_KEY_1 + (s32)k))) s->view = k;
    }
  }
  // Probes every pixel cost a slow GPU too much (an integrated one in a browser: 11 ms): until the person picks a
  // spacing, step to the next when the GPU stays past 10 ms for 20 frames.
  f32 gpu_ms = ek_stats(e).gpu_ms;
  s->slow_frames = gpu_ms > 10.0f ? s->slow_frames + 1u : 0u;
  if (!s->spacing_picked && s->slow_frames >= 20u && s->spacing_choice < 2u) {
    s->spacing_choice++, s->slow_frames = 0;
    EK_LOG(EK_LOG_INFO, "rc", "the GPU took {:.1} ms a frame: probes every {} px", sp_fmt_float((f64)gpu_ms),
           sp_fmt_uint(spacing_values[s->spacing_choice]));
  }
  obj_sync(s);
  demo_input(e, s, ui, place, scale);
  demo_animate(s, dt);
  obj_sync(s);
  // Beside the holographic solver the cascades carry soft light only (spots, the sky): half the resolution will do.
  f32 casc_px = (f32)(s->live_solver == SOLVER_MIXED ? EK_MIN(s->live_px * 2u, 4u) : s->live_px);
  s->level_count = rc_levels(casc_px, s->interval, s->levels);
  // Smoke moves: its density again every frame.
  for (u32 k = 0; k < s->count && s->animate; k++) {
    if (s->objs[k].material == MAT_FOG && s->objs[k].smoke > 0.0f) s->scene_dirty = true;
  }
  profiler_frame(e, s);
  s->debug_level = EK_MIN(s->debug_level, s->level_count - 1u);

  bool ready = demo_ready(s);
  if (ready) {
    // The objects to the GPU when they changed (moving, editing): the distance field again, the caustics afresh.
    for (u32 k = 0; k < s->count; k++) s->gpu[k] = obj_pack(&s->objs[k]);
    bool changed = s->count != s->gpu_last_count ||
                   (s->count && __builtin_memcmp(s->gpu, s->gpu_last, s->count * sizeof(obj_gpu_t)) != 0);
    if (changed || s->scene_dirty) {
      if (s->count) ek_buffer_update(e, s->prims_buf, 0, s->gpu, (u64)s->count * sizeof(obj_gpu_t));
      EK_MEM_COPY(s->gpu_last, s->gpu, (u64)s->count * sizeof(obj_gpu_t));
      s->gpu_last_count = s->count;
      s->scene_dirty = true;
    }
    demo_caustics(e, s, changed);
    demo_light(e, s);
    s->frame++;

    u32 dbg = EK_MIN(s->debug_level, s->level_count - 1u);
    const level_t *ld = &s->levels[dbg];
    view_params_t v = {
      .w = (f32)RC_W, .h = (f32)RC_H, .view = (f32)s->view, .exposure = s->exposure,
      .spacing = (f32)s->live_px, .base_w = (f32)((RC_W + s->live_px - 1u) / s->live_px),
      .base_h = (f32)((RC_H + s->live_px - 1u) / s->live_px), .fluence_sec = 0.0f,
      .debug_spacing = ld->spacing, .debug_w = (f32)ld->w, .debug_h = (f32)ld->h, .debug_sec = (f32)RC_N,
      .caustic_sec = (f32)(2u * RC_N), .caustic_w = (f32)TR_W, .caustic_h = (f32)TR_H, .emit_sec = (f32)RC_N,
      .objects = (f32)s->count, .hovered = (f32)s->hovered, .selected = (f32)s->selected, .time = s->time,
      .floor = s->floor_style, .px = 1.0f / scale,
    };
    EK_SHADER(e, s->look, &v, sizeof(v)) {
      ek_draw_texture_rect(e, s->white, (ek_rect_t){ 0, 0, 1, 1 }, place, EK_WHITE);
    }
    demo_overlay(e, s, place, scale);
    if (s->probe) probe_end(e, s);
  }

  u32 ch = ek_canvas_height(e);
  c8 line[220];
  RC_FMT(line, "{}   view: {}   tool: {}{}", sp_fmt_cstr(scene_names[s->scene]), sp_fmt_cstr(view_names[s->view]),
         sp_fmt_cstr(tool_names[s->tool]), sp_fmt_cstr(s->animate ? "" : "   (still)"));
  if (s->view == VIEW_CASCADE) {
    const level_t *l = &s->levels[EK_MIN(s->debug_level, s->level_count - 1u)];
    RC_FMT(line, "{}   view: level {} (probes every {} px, {} rays, light from {:.0} px out)", sp_fmt_cstr(scene_names[s->scene]),
           sp_fmt_uint(EK_MIN(s->debug_level, s->level_count - 1u)), sp_fmt_uint((u32)l->spacing), sp_fmt_uint(l->rays),
           sp_fmt_float((f64)l->start));
  }
  const char *top = ready ? line : "a light program didn't load: see the log";
  ek_draw_rect(e, (ek_rect_t){ 4, 4, (f32)__builtin_strlen(top) * 7.4f + 16.0f, 26 }, EK_COLOR(0, 0, 0, 150));
  ek_draw_text(e, top, (ek_vec2_t){ 12, 10 }, 14, EK_COLOR(220, 225, 235, 255));
  ek_draw_text(e, "drag: move   wheel: turn (Shift: size)   right click: delete   V W L: tools   Tab: scene   1-5: views   "
                  "I: probes   B: bounce   C: caustics   G: solver   P: spacing   Space: animation   R: reset   H: panel",
               (ek_vec2_t){ 12, (f32)ch - 22.0f }, 13, EK_COLOR(150, 155, 170, 255));
  if (s->panel) {
    f32 width = 470.0f, right = (f32)ek_window(e).width / ek_ui_scale(ui);
    EK_UI_WINDOW(ui, "Radiance cascades", .pos = { right - width - 12.0f, 12.0f }, .width = width, .open = &s->panel) {
      demo_panel(e, ui, s);
    }
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  demo_t *s = state;
  if (!s) return;
  for (u32 k = 0; k < P_COUNT; k++) ek_compute_unload(e, s->programs[k]);
  if (s->look.v) ek_shader_unload(e, s->look);
  ek_buffer_unload(e, s->prims_buf);
  ek_buffer_unload(e, s->scene_buf);
  ek_buffer_unload(e, s->casc_buf);
  ek_buffer_unload(e, s->light_buf);
  ek_buffer_unload(e, s->hrc_buf);
  if (s->white.v) ek_texture_unload(e, s->white);
}
