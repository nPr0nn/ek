// Sample 33: fluids on compute shaders, in scenes drawn in big pixels.
//
//   Cave    water in a small cave, simulated two ways: a grid that water moves
//           through (Eulerian: fluid_grid.bento, a MAC grid with a volume-of-
//           fluid surface) or particles that carry it (SPH: fluid_sph.bento,
//           near-density pressure, each bin gathering its particles from those round it)
//   Harbor  the grid's water with bodies in it (ek_phys2d): crates, barrels
//           and planks float, stone balls sink, a boat; the water pushes them
//           (pressure on their faces, read back) and they push it (the water
//           in the cells they cover goes round them: fluid_bodies.bento).
//           Bodies can be dropped in the cave's grid water too.
//   Smoke   gas (fluid_gas.bento on the grid's faces and pressure solve):
//           vents breathing smoke that rises, swirls and leaves by the roof
//   Fire    fuel burning into heat and soot: braziers, a torch, flames, embers
//   Wind    a wind tunnel: dye past a cylinder shedding vortices, a wing
//
// Every scene writes one view field that fluid_view.bento draws: the look
// (one small palette, dithered), or one of the fluid's properties: density,
// velocity, pressure, vorticity, the particles / cells, or temperature.
//
//   Tab / Shift+Tab  the next / last scene     M  grid / particles (the cave)
//   left drag   the tool: pour, push, build rock, dig rock, grab a body, drop one (bodies: grid water)
//   right drag  push          wheel  brush size
//   Q W E D G T  pour, push, build, dig, grab, drop
//   1 to 6   the look, density, velocity, pressure, vorticity, particles (cells) or temperature
//   A  arrows   F  the pipe (or the wind) on / off   R  reset   Space  pause   .  one frame
//   C  colliders   H  the panel   Esc  quit
//
// Draws through ek.h only (ek_compute_*, ek_shader_set_buffers, ek_buffer_read, ek_phys2d_*).
#include "ek.h"

// Formats into a char array and ends it with a zero (sp_fmt_buf doesn't): for ek_draw_text.
#define FL_FMT(buf, ...)                                                   \
  do {                                                                     \
    sp_str_r fl_fmt_ = sp_fmt_buf((buf), sizeof(buf) - 1, __VA_ARGS__);    \
    (buf)[fl_fmt_.err ? 0 : fl_fmt_.value.len] = '\0';                     \
  } while (0)

#define FL_W 320u
#define FL_H 180u // at most 256: grid_advect scans a column in one workgroup
#define FL_N (FL_W * FL_H)
_Static_assert(((FL_W + 15u) / 16u) * ((FL_H + 15u) / 16u) <= 256u, "grid_coarse solves the tiles in one workgroup of 256");
_Static_assert(FL_H <= 256u, "grid_advect's hydrostatic scan takes a column in one workgroup of 256");
#define FL_NU ((FL_W + 1u) * FL_H)
#define FL_NV (FL_W * (FL_H + 1u))
#define FL_SEC(n) (((n) + 63u) & ~63u)
#define FL_PARTICLES 32768u   // at most
#define FL_BINS FL_N          // bins at most (bins are never smaller than a cell)
#define FL_STATIC_AT (FL_N + 4u * FL_BINS + 256u) // the static kinds' first word in the cells buffer: after the bins (starts and ends, now and a substep ago) and their blocks' counts
#define FL_BLOCKS_AT (FL_N + 4u * FL_BINS)
#define FL_TILES_AT (FL_STATIC_AT + 2u * FL_N) // the tiles with water (fluid_shared.bento's TILE_*)
#define FL_TILE_WORDS 2560u
#define FL_LIST_STEPS 8u // moves the lists of tiles last
#define FL_MOVES 2u      // moves of the grid's water a solve
#define FL_PREV_AT (FL_STATIC_AT + FL_N)  // last frame's kinds'
#define FL_READ_EVERY 6u      // frames between readbacks of the view field (for the panel's numbers: 1.8 MB each)
#define FL_MAX_BODIES 48u
#define FL_MAX_SHAPES 64u
#define FL_SHAPES_AT (2u * FL_N)                    // the shapes' first f32x4 in the field buffer
#define FL_FORCES_AT (FL_SHAPES_AT + 4u * FL_MAX_SHAPES) // their forces'
#define FL_FIELD_VEC4 (FL_FORCES_AT + FL_MAX_SHAPES)
#define FL_SPH_SOUND 0.4f     // how much of a kernel sound may cross in a substep (demo_substep_rate)
#define FL_FORCE_READS 4u
#define FL_FORCE_DELAY 2u     // frames from body_forces to the physics step that uses them

enum { CELL_AIR = 0, CELL_ROCK = 1, CELL_BRICK = 2, CELL_PIPE = 3, CELL_VENT = 4, CELL_BURNER = 5, CELL_SKY = 6 };
enum { METHOD_GRID = 0, METHOD_SPH = 1 };
enum { SUBSTANCE_WATER = 0, SUBSTANCE_GAS = 1 };
enum { STYLE_WATER = 0, STYLE_SMOKE = 1, STYLE_FIRE = 2, STYLE_WIND = 3 };
enum { SCENE_CAVE, SCENE_HARBOR, SCENE_SMOKE, SCENE_FIRE, SCENE_WIND, SCENE_COUNT };
enum { VIEW_LOOK, VIEW_DENSITY, VIEW_VELOCITY, VIEW_PRESSURE, VIEW_VORTICITY, VIEW_SIXTH, VIEW_COUNT };
enum { TOOL_POUR, TOOL_PUSH, TOOL_BUILD, TOOL_DIG, TOOL_GRAB, TOOL_DROP, TOOL_COUNT };
enum { MAT_CRATE, MAT_BARREL, MAT_STONE, MAT_PLANK, MAT_HULL, MAT_COUNT };

// Must match fluid_shared.bento's Params.
typedef struct {
  u32 size[4];
  f32 step[4];
  f32 mouse[4];
  f32 mouse_v[4];
  u32 sec[4];
  u32 sec2[4];
  f32 grid[4];
  u32 parts[4];
  f32 sph[4];
  f32 sph2[4];
  u32 psec[4];
  u32 spawn[4];
  f32 spawn_r[4];
  f32 spawn_v[4];
  u32 sec3[4];
  f32 gas[4];
  f32 gas2[4];
  f32 gas3[4];
  u32 gsec[4];
  u32 gsec2[4];
  u32 body[4];
  f32 body2[4];
  u32 sec4[4];
  u32 tiles[4];
} fluid_params_t;

_Static_assert(sizeof(fluid_params_t) == 24u * 16u, "fluid params: rows of 16 bytes");

// Must match fluid_view.bento's params.
typedef struct {
  f32 w, h, time, view;
  f32 arrows, method, speed_scale, pressure_scale;
  f32 glow, bands, dot_radius, vorticity_scale;
  f32 palette, density_lo, density_hi, refraction;
  f32 substance, style, temp_scale, shapes_at;
} view_params_t;

// A shape as the GPU reads it (fluid_shared.bento): cells, y down.
typedef struct {
  f32 centre[4]; // x, y, cos, sin
  f32 size[4];   // half width, half height, radius (> 0: a circle), material
  f32 body[4];   // centre of mass x, y, velocity x, y
  f32 spin[4];   // spin (rad/s), the body's index
} shape_gpu_t;

typedef struct {
  ek_phys2d_body_h id;
  u32 material;
  f32 push[3]; // the water's last push: force x, y, torque (cells' units, y down)
  f32 wet;     // faces in water
} body_t;

typedef struct {
  u32 body, part; // the body, and which of its material's parts
} shape_t;

typedef struct {
  u32 material;
  f32 x, y, angle;
} body_start_t;

typedef struct {
  ek_readback_t rb;
  u32 frame, shapes;
} force_read_t;

// What the profiler tells apart (bench.c).
typedef enum {
  Z_REST, Z_LISTS, Z_CLASSIFY, Z_ADVECT, Z_RHS, Z_TILES, Z_COARSE, Z_PROJECT, Z_MOVE, Z_BODIES, Z_GAS, Z_GAS_ADVECT, Z_PREDICT, Z_BINS, Z_DENSITY,
  Z_FORCES, Z_VIEW, Z_COUNT
} zone_t;
_Static_assert(Z_COUNT <= 32, "zones");
typedef enum { G_CLASSIFY, G_ADVECT, G_PRESSURE, G_RESTRICT, G_COARSE, G_RHS, G_SCALE, G_PROJECT, G_MOVE, G_VIEW, G_BLOCKS, G_LISTS, G_REST, G_COUNT } grid_program_t;
static const char *const grid_entries[G_COUNT] = {
  "grid_classify", "grid_advect", "grid_pressure", "grid_restrict", "grid_coarse", "grid_rhs", "grid_scale", "grid_project", "grid_move", "grid_view",
  "grid_blocks", "grid_lists", "grid_rest",
};

static const u32 grid_zones[G_COUNT] = { Z_CLASSIFY, Z_ADVECT, Z_TILES, Z_COARSE, Z_COARSE, Z_RHS, Z_RHS, Z_PROJECT, Z_MOVE, Z_VIEW, Z_LISTS, Z_LISTS, Z_LISTS };

typedef enum { B_CELLS_LIVE, B_SWAP, B_DISPLACE, B_FORCES, B_COUNT } body_program_t;
static const u32 body_zones[B_COUNT] = { Z_BODIES, Z_BODIES, Z_BODIES, Z_BODIES };
static const char *const body_entries[B_COUNT] = { "cells_live", "body_swap", "grid_displace", "body_forces" };

typedef enum { S_SPAWN, S_PREDICT, S_TALLY, S_BLOCKS, S_BINS, S_DENSITY, S_FORCES, S_VIEW, S_COUNT } sph_program_t;
static const char *const sph_entries[S_COUNT] = {
  "sph_spawn", "sph_predict", "sph_count", "sph_blocks", "sph_bins", "sph_density", "sph_forces", "sph_view",
};

static const u32 sph_zones[S_COUNT] = { Z_PREDICT, Z_PREDICT, Z_BINS, Z_BINS, Z_BINS, Z_DENSITY, Z_FORCES, Z_VIEW };

typedef enum { A_SOURCE, A_CURL, A_FORCES, A_ADVECT, A_VIEW, A_COUNT } gas_program_t;
static const char *const gas_entries[A_COUNT] = { "gas_source", "gas_curl", "gas_forces", "gas_advect", "gas_view" };

static const u32 gas_zones[A_COUNT] = { Z_GAS, Z_GAS, Z_GAS, Z_GAS_ADVECT, Z_VIEW };

typedef struct demo demo_t;
struct check;
typedef struct {
  const char *name;
  void (*build)(demo_t *s);
} scene_def_t;

// A compute program and what the profiler counts it as (bench.c's zone_t).
typedef struct {
  ek_compute_t id;
  u32 zone;
} prog_t;

struct demo {
  prog_t grid[G_COUNT], sph[S_COUNT], gas[A_COUNT], body[B_COUNT];
  f32 zone_ms[32]; // the panel's, smoothed
  struct bench *bench; // --bench (bench.c); else NULL
  bool trace;       // FL_TRACE: log the readouts
  struct check *check; // --check (check.c); else NULL
  ek_shader_t look; // fluid_view
  ek_texture_t white;
  ek_texture_t art; // the picture, a pixel a cell
  // GPU state.
  ek_buffer_t grid_buf;  // f32 sections
  ek_buffer_t cells_buf; // u32: live kinds, the bins, static kinds, last frame's kinds, the tiles with water
  ek_buffer_t field_buf; // f32x4: two a cell, the shapes, their forces
  ek_buffer_t parts_buf; // f32x4: a, b, aux
  ek_buffer_t keys_buf;  // u32: the bin each particle goes to, and the one it is in
  ek_buffer_t ahead_buf; // f32x2: where each is a step ahead, in the bins' order
  ek_buffer_t args_buf;  // u32: the workgroups of the dispatches over each list of tiles (grid_lists)
  u32 sec_u[2], sec_v[2], sec_f[2], sec_p, sec_d, sec_h[2], sec_smoke[2], sec_temp[2], sec_fuel[2], sec_curl, sec_class, sec_coarse;
  u32 grid_words;
  u32 cu, cv, cf, ch, cs; // which of each pair is current
  // The scene.
  u32 scene, substance, style;
  u8 kinds[FL_N];
  u32 kinds32[FL_N];
  bool cells_dirty;
  f32 water[4][4]; // where water starts: x0, y0, x1, y1
  u32 water_count;
  body_start_t start[FL_MAX_BODIES];
  u32 start_count;
  f32 pipe_rect[4], pipe_vel[2]; // the pipe's mouth (centre, half size) and its water's (or the wind's) velocity
  // Particles.
  u32 alive, binned; // those past binned are new: in no bin yet
  u32 cb;            // which of the two sets of bins is current
  f32 spacing, h, rest, near_rest, view_rest;
  f32 pipe_travel, pour_wait;
  u32 seed;
  bool reset;
  // Bodies.
  ek_arena_t *world_arena;
  ek_phys2d_world_t *world;
  ek_phys2d_body_h rock_body;
  body_t bodies[FL_MAX_BODIES];
  shape_t shapes[FL_MAX_SHAPES];
  shape_gpu_t shapes_gpu[FL_MAX_SHAPES];
  u32 body_count, shape_count, drop_next;
  s32 grab;
  ek_vec2_t grab_local;
  force_read_t force_reads[FL_FORCE_READS];
  // Settings.
  u32 method, view, tool;
  bool arrows, pipe, palette, paused, panel, step_once, colliders;
  f32 brush;
  s32 substeps_grid, substeps_sph, substeps_gas, passes, passes_gas, dam_particles;
  f32 gravity, omega, volume_fix, wet, sound, near_sound, viscosity, bounce, drag;
  f32 buoyancy, smoke_weight, confine, cooling, burn, heat, ignite, soot, thin, emit, temp_scale, vent_speed;
  bool pour_fuel;
  bool grid_only; // the scene's water is the grid's (bodies ride only it)
  f32 glow, bands, refraction, speed_scale, pressure_scale, vorticity_scale;
  // Input.
  ek_vec2_t mouse_cell, mouse_vel;
  bool mouse_in;
  f32 time;
  // Readback of the view field: totals and the cell under the mouse.
  ek_readback_t read;
  u64 read_frame;
  u32 probe_cell;
  bool have_stats;
  f32 volume, max_speed, energy, mean_density, max_temp;
  f32 probe[8];
  u32 frame, sim_frame;
};

#include "scenes.c"
#include "bodies.c"

static struct check *check_create(ek_t *e); // check.c
static struct bench *bench_create(ek_t *e); // bench.c
static void profiler_panel(ek_t *e, ek_ui_t *ui, demo_t *s);

// ---------------------------------------------------------------------------
// Starting states

static bool demo_in_water(demo_t *s, f32 x, f32 y) {
  if (x < 0.0f || y < 0.0f || x >= (f32)FL_W || y >= (f32)FL_H) return false;
  if (s->kinds[(u32)y * FL_W + (u32)x] != CELL_AIR) return false;
  bool in = false;
  for (u32 k = 0; k < s->water_count; k++) {
    const f32 *r = s->water[k];
    in = in || (x >= r[0] && x < r[2] && y >= r[1] && y < r[3]);
  }
  ek_vec2_t local;
  return in && !(s->world && bodies_pick(s, (ek_vec2_t){ x, y }, &local) >= 0); // no water inside a body
}

// The grid: every section zero, still water where the scene has it.
static void demo_reset_grid(ek_t *e, demo_t *s) {
  ek_temp_t scratch = ek_scratch_begin(NULL);
  f32 *g = EK_PUSH_ARRAY(scratch.arena, f32, s->grid_words);
  for (u32 y = 0; y < FL_H; y++) {
    for (u32 x = 0; x < FL_W; x++) {
      if (demo_in_water(s, (f32)x + 0.5f, (f32)y + 0.5f)) g[s->sec_f[0] + y * FL_W + x] = 1.0f;
    }
  }
  ek_buffer_update(e, s->grid_buf, 0, g, (u64)s->grid_words * 4u);
  ek_temp_end(scratch);
  s->cu = s->cv = s->cf = s->ch = s->cs = 0;
}

// SPH's kernels, as fluid_shared.bento has them.
static f32 demo_k_density(f32 r, f32 h) {
  f32 x = EK_MAX(h - r, 0.0f);
  return x * x * (6.0f / (EK_PI * h * h * h * h));
}

static f32 demo_k_near(f32 r, f32 h) {
  f32 x = EK_MAX(h - r, 0.0f);
  return x * x * x * (10.0f / (EK_PI * h * h * h * h * h));
}

static f32 demo_k_smooth(f32 r, f32 h) {
  f32 x = EK_MAX(h * h - r * r, 0.0f);
  return x * x * x * (4.0f / (EK_PI * h * h * h * h * h * h * h * h));
}

static fluid_params_t demo_params(demo_t *s, f32 dt);

// Particles: the water on a square lattice, spaced so it holds about dam_particles; the rest density and the view's
// kernel sum measured on that lattice, so the water starts at rest.
static void demo_reset_sph(ek_t *e, demo_t *s) {
  f32 area = 0.0f;
  for (u32 y = 0; y < FL_H; y++) {
    for (u32 x = 0; x < FL_W; x++) area += demo_in_water(s, (f32)x + 0.5f, (f32)y + 0.5f) ? 1.0f : 0.0f;
  }
  s->spacing = ek_sqrtf(EK_MAX(area, 1.0f) / (f32)EK_CLAMP(s->dam_particles, 1024, (s32)FL_PARTICLES));
  s->h = 2.8f * s->spacing;
  s->rest = 0.0f;
  s->near_rest = 0.0f;
  s->view_rest = 0.0f;
  s32 reach = (s32)(s->h / s->spacing) + 1;
  for (s32 j = -reach; j <= reach; j++) {
    for (s32 i = -reach; i <= reach; i++) {
      f32 r = ek_sqrtf((f32)(i * i + j * j)) * s->spacing;
      s->rest += demo_k_density(r, s->h);
      s->near_rest += demo_k_near(r, s->h);
      s->view_rest += demo_k_smooth(r, s->h);
    }
  }
  ek_temp_t scratch = ek_scratch_begin(NULL);
  f32 *parts = EK_PUSH_ARRAY(scratch.arena, f32, (u64)FL_PARTICLES * 4u);
  u32 n = 0;
  for (f32 y = (f32)FL_H - s->spacing * 0.5f; y > 0.0f && n < FL_PARTICLES; y -= s->spacing) {
    for (f32 x = s->spacing * 0.5f; x < (f32)FL_W && n < FL_PARTICLES; x += s->spacing) {
      if (!demo_in_water(s, x, y)) continue;
      // A little jitter: a perfect lattice stays one under gravity.
      f32 jx = ((f32)(ek_hash_rand(1u, n) % 1000u) / 1000.0f - 0.5f) * 0.05f * s->spacing;
      f32 jy = ((f32)(ek_hash_rand(2u, n) % 1000u) / 1000.0f - 0.5f) * 0.05f * s->spacing;
      parts[n * 4u + 0u] = x + jx;
      parts[n * 4u + 1u] = y + jy;
      n++;
    }
  }
  s->alive = s->binned = n;
  s->cb = 0;
  if (n) {
    // In their bins' order, as the substeps keep them.
    fluid_params_t p = demo_params(s, 0.0f);
    u32 *bins = EK_PUSH_ARRAY(scratch.arena, u32, 2u * FL_BINS), *key = EK_PUSH_ARRAY(scratch.arena, u32, n);
    f32 *sorted = EK_PUSH_ARRAY(scratch.arena, f32, (u64)n * 4u);
    u32 *starts = bins, *ends = bins + FL_BINS, at = 0;
    for (u32 k = 0; k < n; k++) {
      u32 x = EK_MIN((u32)(parts[k * 4u] / s->h), p.parts[2] - 1u), y = EK_MIN((u32)(parts[k * 4u + 1u] / s->h), p.parts[3] - 1u);
      key[k] = y * p.parts[2] + x;
      ends[key[k]]++;
    }
    for (u32 b = 0; b < p.parts[2] * p.parts[3]; b++) starts[b] = at, at += ends[b], ends[b] = starts[b];
    for (u32 k = 0; k < n; k++) EK_MEM_COPY(&sorted[(u64)ends[key[k]]++ * 4u], &parts[(u64)k * 4u], 16u);
    ek_buffer_update(e, s->parts_buf, 0, sorted, (u64)n * 16u);
    for (u32 b = 0; b < p.parts[2] * p.parts[3]; b++) {
      for (u32 k = starts[b]; k < ends[b]; k++) key[k] = b % p.parts[2] | (b / p.parts[2]) << 16;
    }
    ek_buffer_update(e, s->keys_buf, (u64)FL_PARTICLES * 4u, key, (u64)n * 4u); // the bins they are in
    ek_buffer_update(e, s->cells_buf, (u64)FL_N * 4u, bins, (u64)FL_BINS * 8u);
  }
  ek_temp_end(scratch);
  s->pipe_travel = 0.0f;
}

// The scene as it starts: bodies, then water (or gas) round them.
static void demo_reset(ek_t *e, demo_t *s) {
  bodies_reset(e, s);
  bodies_colliders(s);
  for (u32 k = 0; k < s->start_count; k++) bodies_add(s, s->start[k].material, s->start[k].x, s->start[k].y, s->start[k].angle);
  if (!s->world && s->tool >= TOOL_GRAB) s->tool = TOOL_POUR;
  demo_reset_grid(e, s);
  if (s->method == METHOD_SPH) demo_reset_sph(e, s); // changing the method starts the scene again
  s->have_stats = false;
}

static void demo_load_scene(demo_t *s, u32 scene) {
  s->scene = scene % SCENE_COUNT;
  scene_defaults(s);
  demo_scenes[s->scene].build(s);
  if (s->substance == SUBSTANCE_GAS || s->grid_only) s->method = METHOD_GRID;
  s->cells_dirty = true;
  s->reset = true;
}

// ---------------------------------------------------------------------------
// Running the solvers

static fluid_params_t demo_params(demo_t *s, f32 dt) {
  u32 bins_w = (u32)ek_ceilf((f32)FL_W / EK_MAX(s->h, 1.0f)), bins_h = (u32)ek_ceilf((f32)FL_H / EK_MAX(s->h, 1.0f));
  u32 pressure = s->substance == SUBSTANCE_GAS ? 2u : 0u;
  fluid_params_t p = {
    .size = { FL_W, FL_H, FL_N, s->frame },
    .step = { dt, s->substance == SUBSTANCE_GAS ? 0.0f : s->gravity, s->time, 0.0f },
    .sec = { s->sec_u[s->cu], s->sec_v[s->cv], s->sec_f[s->cf], s->sec_p },
    .sec2 = { s->sec_u[s->cu ^ 1u], s->sec_v[s->cv ^ 1u], s->sec_f[s->cf ^ 1u], s->sec_d },
    .grid = { s->omega, s->volume_fix, 0.0f, s->wet },
    .parts = { s->alive, 0u, bins_w, bins_h },
    .sph = { s->h, s->rest, s->sound, s->near_sound },
    .sph2 = { s->viscosity, dt, s->bounce, s->view_rest }, // forces from where a step ahead takes it
    .psec = { 0u, FL_PARTICLES, 2u * FL_PARTICLES, FL_N + s->cb * 2u * FL_BINS },
    .spawn = { 0u, 0u, 0u, FL_BINS },
    .spawn_r = { s->pipe_rect[0], s->pipe_rect[1], s->pipe_rect[2], s->pipe_rect[3] },
    .spawn_v = { s->pipe_vel[0], s->pipe_vel[1], 6.0f, 0.0f },
    .sec3 = { s->sec_h[s->ch], s->sec_h[s->ch ^ 1u], FL_STATIC_AT, FL_PREV_AT },
    .gas = { s->buoyancy, s->smoke_weight, s->confine, s->cooling },
    .gas2 = { s->burn, s->heat, s->ignite, s->soot },
    .gas3 = { s->thin, s->emit, s->pour_fuel ? 1.0f : 0.0f, s->vent_speed },
    .gsec = { s->sec_smoke[s->cs], s->sec_temp[s->cs], s->sec_fuel[s->cs], s->sec_curl },
    .gsec2 = { s->sec_smoke[s->cs ^ 1u], s->sec_temp[s->cs ^ 1u], s->sec_fuel[s->cs ^ 1u] },
    .body = { s->shape_count, FL_SHAPES_AT, FL_FORCES_AT, pressure },
    .body2 = { s->drag, s->near_rest },
    .sec4 = { s->sec_class, s->sec_coarse, FL_TILES_AT },
  };
  return p;
}

static void demo_dispatch(ek_t *e, prog_t program, const fluid_params_t *p, u32 threads, ek_buffer_t b0,
                          ek_buffer_t b1, ek_buffer_t b2, ek_buffer_t b3) {
  ek_compute_dispatch(e, program.id, &(ek_compute_dispatch_t){
    .zone = program.zone,
    .groups = { (threads + 255u) / 256u, 1u, 1u },
    .params = p,
    .params_size = sizeof(*p),
    .buffers = { b0, b1, b2, b3 },
  });
}

// The grid's programs all take the same three buffers.
static void demo_grid(ek_t *e, demo_t *s, prog_t program, const fluid_params_t *p, u32 threads) {
  demo_dispatch(e, program, p, threads, s->grid_buf, s->cells_buf, s->field_buf, (ek_buffer_t){0});
}

// The mouse's part of the params: where it is, what it does, how fast it moves.
static void demo_mouse_params(demo_t *s, fluid_params_t *p, f32 tool) {
  p->mouse[0] = s->mouse_cell.x;
  p->mouse[1] = s->mouse_cell.y;
  p->mouse[2] = s->brush;
  p->mouse[3] = tool;
  p->mouse_v[0] = s->mouse_vel.x;
  p->mouse_v[1] = s->mouse_vel.y;
  p->mouse_v[2] = 0.6f;
  p->mouse_v[3] = s->pipe ? 1.0f : 0.0f;
}

// A tiled program over the grid: 16 x 16 cells a workgroup.
static bool demo_grid_tiles(ek_t *e, demo_t *s, prog_t program, const fluid_params_t *p, u32 gx, u32 gy) {
  return ek_compute_dispatch(e, program.id, &(ek_compute_dispatch_t){
    .zone = program.zone,
    .groups = { gx, gy, 1u },
    .params = p,
    .params_size = sizeof(*p),
    .buffers = { s->grid_buf, s->cells_buf, s->field_buf },
  });
}

// The same over a list of the tiles with water: 0 all of them, 1 to 4 a chessboard colour of them (3, 4: shifted), 5
// all and a workgroup for each column of the grid before them (water only). grid_lists counts them.
static void demo_grid_list(ek_t *e, demo_t *s, prog_t program, const fluid_params_t *p, u32 list) {
  ek_compute_dispatch(e, program.id, &(ek_compute_dispatch_t){
    .zone = program.zone,
    .params = p,
    .params_size = sizeof(*p),
    .buffers = { s->grid_buf, s->cells_buf, s->field_buf },
    .indirect = s->args_buf,
    .indirect_at = list * 4u,
  });
}

// Finds the tiles with water: good for FL_LIST_STEPS substeps (a flux takes water a cell at most, and the lists reach 8
// cells round it).
static void demo_grid_lists(ek_t *e, demo_t *s, const fluid_params_t *p) {
  demo_grid(e, s, s->grid[G_BLOCKS], p, ((FL_W + 7u) / 8u) * ((FL_H + 7u) / 8u));
  demo_dispatch(e, s->grid[G_LISTS], p, 5u * 256u, s->grid_buf, s->cells_buf, (ek_buffer_t){0}, s->args_buf);
  demo_grid(e, s, s->grid[G_REST], p, FL_N);
}

// One pass of tiled red-black SOR: each 16 x 16 tile 16 half-sweeps, one chessboard colour of tiles then the other. The
// tiles start shift cells before the corner (0, or 8 to put the borders elsewhere). before: what is done to the pressure
// first (fluid_grid.bento's PRE_SCALE 1, PRE_COARSE 2).
static void demo_pressure_pass(ek_t *e, demo_t *s, fluid_params_t *p, u32 shift, u32 before) {
  p->tiles[1] = shift;
  for (u32 colour = 0; colour < 2; colour++) {
    p->tiles[0] = 1u + (shift ? 2u : 0u) + colour;
    p->tiles[2] = before | (colour ? 0u : 4u); // the first colour's borders too: PRE_BORDER
    demo_grid_list(e, s, s->grid[G_PRESSURE], p, p->tiles[0]);
  }
}

// The pressure solve. What it starts from: as much of last substep's pressure as lowers the energy. Then cycles: a pass,
// the residual summed per tile and solved on the coarse grid of tiles, a pass with the tiles shifted; one last pass.
static void demo_pressure(ek_t *e, demo_t *s, fluid_params_t *p, s32 cycles) {
  demo_grid_list(e, s, s->grid[G_RHS], p, 0);
  demo_grid_tiles(e, s, s->grid[G_SCALE], p, 1u, 1u);
  for (s32 k = 0; k < EK_CLAMP(cycles, 1, 8); k++) {
    demo_pressure_pass(e, s, p, 0u, k ? 0u : 1u);
    demo_grid_list(e, s, s->grid[G_RESTRICT], p, 0);
    demo_grid_tiles(e, s, s->grid[G_COARSE], p, 1u, 1u);
    demo_pressure_pass(e, s, p, 8u, 2u);
  }
  demo_pressure_pass(e, s, p, 0u, 0u);
}

// Faces were advected into the out sections: they are current now.
static void demo_swap_faces(demo_t *s, fluid_params_t *p) {
  s->cu ^= 1u;
  s->cv ^= 1u;
  p->sec[0] = s->sec_u[s->cu];
  p->sec[1] = s->sec_v[s->cv];
  p->sec2[0] = s->sec_u[s->cu ^ 1u];
  p->sec2[1] = s->sec_v[s->cv ^ 1u];
}

static void demo_swap_fill(demo_t *s, fluid_params_t *p) {
  s->cf ^= 1u;
  p->sec[2] = s->sec_f[s->cf];
  p->sec2[2] = s->sec_f[s->cf ^ 1u];
}

// One solve of the velocities over dt, and the water moved by them in moves steps. A move may take water one cell only
// (its fluxes stay inside one), the solve has no such limit: so it is made once for FL_MOVES moves.
static void demo_grid_step(ek_t *e, demo_t *s, f32 dt, f32 tool, u32 moves, bool lists) {
  fluid_params_t p = demo_params(s, dt);
  p.step[3] = 0.9f * (f32)moves / dt; // a face moves water at most 0.9 cells a move
  demo_mouse_params(s, &p, tool);
  if (lists) demo_grid_lists(e, s, &p);
  demo_grid_list(e, s, s->grid[G_CLASSIFY], &p, 0);
  // Velocities, and in the same dispatch the hydrostatic pressure into the other section (it reads the last
  // step's beside solids): workgroups of 16 columns, then the faces.
  p.sec3[0] = s->sec_h[s->ch ^ 1u];
  p.sec3[1] = s->sec_h[s->ch];
  demo_grid_list(e, s, s->grid[G_ADVECT], &p, 5);
  demo_swap_faces(s, &p);
  s->ch ^= 1u;
  p.sec3[0] = s->sec_h[s->ch];
  p.sec3[1] = s->sec_h[s->ch ^ 1u];
  demo_pressure(e, s, &p, s->passes);
  demo_grid_list(e, s, s->grid[G_PROJECT], &p, 0);
  p.step[0] = dt / (f32)moves;
  for (u32 k = 0; k < moves; k++) {
    demo_grid_list(e, s, s->grid[G_MOVE], &p, 0);
    demo_swap_fill(s, &p);
  }
}

static void demo_gas_step(ek_t *e, demo_t *s, f32 dt, f32 tool, bool lists) {
  u32 faces = FL_NU + FL_NV;
  fluid_params_t p = demo_params(s, dt);
  p.step[3] = 3.0f / dt; // gas has no fluxes to keep in a cell: semi-Lagrangian steps go further
  demo_mouse_params(s, &p, tool);
  if (lists) demo_grid_lists(e, s, &p); // every tile
  demo_grid(e, s, s->gas[A_SOURCE], &p, FL_N);
  demo_grid_list(e, s, s->grid[G_CLASSIFY], &p, 0);
  demo_grid(e, s, s->gas[A_CURL], &p, FL_N);
  demo_grid(e, s, s->gas[A_FORCES], &p, faces);
  demo_grid_list(e, s, s->grid[G_ADVECT], &p, 0); // no hydrostatic columns in gas
  demo_swap_faces(s, &p);
  demo_pressure(e, s, &p, s->passes_gas);
  demo_grid_list(e, s, s->grid[G_PROJECT], &p, 0);
  demo_grid(e, s, s->gas[A_ADVECT], &p, FL_N);
  s->cs ^= 1u;
}

// New particles: rows of them a rest spacing apart across a rect (centre x, y, half width, half height), filled from
// its bottom; count is rounded down to whole rows.
static void demo_spawn(ek_t *e, demo_t *s, f32 dt, u32 count, const f32 rect[4], ek_vec2_t vel) {
  u32 cols = EK_MAX((u32)(2.0f * rect[2] / s->spacing), 1u);
  count = EK_MIN(count / cols * cols, (FL_PARTICLES - s->alive) / cols * cols);
  if (!count) return;
  fluid_params_t p = demo_params(s, dt);
  p.spawn[0] = s->alive;
  p.spawn[1] = count;
  p.spawn[2] = ++s->seed * 2654435761u;
  for (u32 k = 0; k < 4; k++) p.spawn_r[k] = rect[k];
  p.spawn_v[0] = vel.x;
  p.spawn_v[1] = vel.y;
  p.spawn_v[2] = s->spacing;
  demo_dispatch(e, s->sph[S_SPAWN], &p, count, s->parts_buf, s->keys_buf, s->cells_buf, (ek_buffer_t){0});
  s->alive += count;
}

static void demo_sph_step(ek_t *e, demo_t *s, f32 dt, f32 tool) {
  ek_buffer_t a = s->parts_buf, b = s->keys_buf, c = s->cells_buf, g = s->ahead_buf;
  fluid_params_t p = demo_params(s, dt);
  p.step[3] = 0.5f * s->h / dt; // half a kernel radius a substep at most
  // Past the most substeps a frame may take, the water gives a little more instead.
  f32 sound = ek_sqrtf(s->sound * s->sound + 2.0f * s->near_sound * s->near_sound);
  f32 soften = EK_MIN(FL_SPH_SOUND * s->h / (EK_MAX(sound, 1.0f) * dt), 1.0f);
  p.sph[2] *= soften, p.sph[3] *= soften;
  p.sph2[0] = EK_MIN(p.sph2[0], 0.5f / dt); // towards the neighbours' mean velocity, never past it
  demo_mouse_params(s, &p, tool);
  if (!s->alive) return;
  // From last substep's bins into the other set.
  p.tiles[0] = p.psec[3];
  p.tiles[1] = FL_BLOCKS_AT;
  p.tiles[2] = s->binned;
  p.tiles[3] = 3u * FL_PARTICLES;
  s->cb ^= 1u;
  p.psec[3] = FL_N + s->cb * 2u * FL_BINS;
  u32 bins = p.parts[2] * p.parts[3];
  demo_dispatch(e, s->sph[S_PREDICT], &p, s->alive, a, b, c, g);
  demo_dispatch(e, s->sph[S_TALLY], &p, bins, a, b, c, g);
  demo_dispatch(e, s->sph[S_BLOCKS], &p, 256u, a, b, c, g);
  demo_dispatch(e, s->sph[S_BINS], &p, bins, a, b, c, g);
  demo_dispatch(e, s->sph[S_DENSITY], &p, s->alive, a, b, c, g);
  demo_dispatch(e, s->sph[S_FORCES], &p, s->alive, a, b, c, g);
  s->binned = s->alive;
}

// Substeps a second the water needs, whatever the panel says.
// The grid's fluxes take water one cell a substep: short enough for what falls the cave's whole height, or leaves the
// pipe. The particles' steps are explicit: shorter than sound takes to cross part of a kernel, or pressure overshoots
// and feeds itself (Ek/Fluid.lean, explicit_stable), and nothing may cross half a kernel. Finer particles have smaller
// kernels, so they need more steps.
static f32 demo_substep_rate(const demo_t *s) {
  if (s->substance == SUBSTANCE_GAS) return 0.0f;
  f32 fall = 2.0f * s->gravity * (f32)FL_H;
  if (s->method == METHOD_GRID) return ek_sqrtf(fall + s->pipe_vel[1] * s->pipe_vel[1]) / (0.9f * (f32)FL_MOVES);
  f32 sound = ek_sqrtf(s->sound * s->sound + 2.0f * s->near_sound * s->near_sound);
  return EK_MAX(sound / FL_SPH_SOUND, ek_sqrtf(fall) / 0.5f) / s->h;
}

// A frame's substeps: the panel's, or more where the water needs them.
static s32 demo_substeps(const demo_t *s, f32 frame_dt) {
  s32 panel = s->substance == SUBSTANCE_GAS ? s->substeps_gas : (s->method == METHOD_GRID ? s->substeps_grid : s->substeps_sph);
  return EK_CLAMP(EK_MAX(panel, (s32)ek_ceilf(demo_substep_rate(s) * frame_dt)), 1, s->method == METHOD_GRID ? 32 : 24);
}

// The time a frame simulates. Below 60 fps the water slows down rather than take more substeps than a 60 fps frame:
// they would make the next frame slower still.
static f32 demo_frame_time(const demo_t *s, f32 dt) {
  f32 rate = demo_substep_rate(s);
  s32 panel = s->method == METHOD_GRID ? s->substeps_grid : s->substeps_sph;
  return rate > 0.0f ? EK_MIN(dt, EK_MAX(1.0f / 60.0f, (f32)panel / rate)) : dt;
}

static void demo_simulate(ek_t *e, demo_t *s, f32 frame_dt, f32 tool) {
  if (s->substance == SUBSTANCE_GAS) {
    s32 n = demo_substeps(s, frame_dt);
    for (s32 k = 0; k < n; k++) demo_gas_step(e, s, frame_dt / (f32)n, tool, k == 0);
    return;
  }
  if (s->method == METHOD_GRID) {
    s32 n = demo_substeps(s, frame_dt);
    for (s32 k = 0; k < n; k++) demo_grid_step(e, s, frame_dt / (f32)n, tool, FL_MOVES, (u32)k % (FL_LIST_STEPS / FL_MOVES) == 0);
    return;
  }
  // Particles: the pipe makes a row each time the last one has moved a spacing away; the pour tool a block of rows
  // a few times a second, moving fast enough to clear the next.
  const f32 pour_speed = 60.0f;
  f32 pipe_speed = s->pipe_vel[1];
  if (s->pipe && pipe_speed > 0.0f) {
    s->pipe_travel += pipe_speed * frame_dt;
    u32 rows = (u32)(s->pipe_travel / s->spacing);
    if (rows) {
      f32 half = 0.5f * (f32)rows * s->spacing;
      const f32 mouth[4] = { s->pipe_rect[0], s->pipe_rect[1] - 2.0f + half, s->pipe_rect[2], half };
      demo_spawn(e, s, frame_dt, rows * EK_MAX((u32)(2.0f * s->pipe_rect[2] / s->spacing), 1u), mouth, (ek_vec2_t){ 0.0f, pipe_speed });
      s->pipe_travel -= (f32)rows * s->spacing;
    }
  }
  s->pour_wait -= frame_dt;
  if (tool == 1.0f && s->pour_wait <= 0.0f) {
    f32 half = EK_MAX(s->brush * 0.7f, 2.0f), tall = 0.5f * pour_speed / 15.0f;
    const f32 block[4] = { s->mouse_cell.x, s->mouse_cell.y, half, tall };
    u32 cols = EK_MAX((u32)(2.0f * half / s->spacing), 1u), rows = EK_MAX((u32)(2.0f * tall / s->spacing), 1u);
    demo_spawn(e, s, frame_dt, cols * rows, block,
               (ek_vec2_t){ s->mouse_vel.x * 0.5f, s->mouse_vel.y * 0.5f + pour_speed });
    s->pour_wait = 1.0f / 15.0f;
  }
  s32 n = demo_substeps(s, frame_dt);
  for (s32 k = 0; k < n; k++) demo_sph_step(e, s, frame_dt / (f32)n, tool);
}

// ---------------------------------------------------------------------------
// The readback: totals, and the cell under the mouse

static void demo_read(ek_t *e, demo_t *s) {
  if (!s->read.v) return;
  ek_request_status_t st = ek_readback_status(e, s->read);
  if (st == EK_REQUEST_PENDING) return;
  if (st == EK_REQUEST_DONE) {
    ek_temp_t scratch = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = {0};
    if (ek_readback_take_bytes(e, s->read, scratch.arena, &bytes) && bytes.len >= (u64)FL_N * 32u) {
      const f32 *f = (const f32 *)(void *)bytes.data;
      f64 volume = 0.0, energy = 0.0, density = 0.0, wet = 0.0;
      f32 top = 0.0f, hot = 0.0f;
      bool gas = s->substance == SUBSTANCE_GAS;
      for (u32 c = 0; c < FL_N; c++) {
        const f32 *v = f + (u64)c * 8u;
        volume += (f64)v[0];
        f32 speed2 = v[1] * v[1] + v[2] * v[2];
        if (gas || v[0] >= 0.5f) {
          top = EK_MAX(top, speed2);
          density += (f64)v[5];
          wet += 1.0;
        }
        if (gas) hot = EK_MAX(hot, v[4]);
        energy += 0.5 * (f64)(gas ? 1.0f : EK_MIN(v[0], 1.0f)) * (f64)speed2;
      }
      s->volume = (f32)volume;
      s->energy = (f32)energy;
      s->max_speed = ek_sqrtf(top);
      s->mean_density = wet > 0.0 ? (f32)(density / wet) : 0.0f;
      s->max_temp = hot;
      EK_MEM_COPY(s->probe, f + (u64)EK_MIN(s->probe_cell, FL_N - 1u) * 8u, sizeof(s->probe));
      s->have_stats = true;
      // FL_TRACE: the readouts in the log (a stability check reads them: still water must go quiet).
      if (s->trace) {
        EK_LOG(EK_LOG_INFO, "fluids", "trace frame {} volume {} energy {} top {}", sp_fmt_uint(s->read_frame),
               sp_fmt_float((f64)s->volume), sp_fmt_float((f64)s->energy), sp_fmt_float((f64)s->max_speed));
      }
    }
    ek_temp_end(scratch);
  } else {
    ek_readback_free(e, s->read);
  }
  s->read = (ek_readback_t){0};
}

// ---------------------------------------------------------------------------
// Colours for the legend (fluid_view.bento's, in sRGB)

static ek_color_t demo_rgb(f32 r, f32 g, f32 b) {
  return EK_COLOR((u8)(ek_clampf(r, 0.0f, 1.0f) * 255.0f + 0.5f), (u8)(ek_clampf(g, 0.0f, 1.0f) * 255.0f + 0.5f),
                  (u8)(ek_clampf(b, 0.0f, 1.0f) * 255.0f + 0.5f), 255);
}

static ek_color_t demo_inferno(f32 t) {
  static const f32 c[7][3] = {
    { 0.00021894f, 0.00165100f, -0.01948090f }, { 0.10651342f, 0.56395644f, 3.93271239f },
    { 11.60249308f, -3.97285397f, -15.94239411f }, { -41.70399613f, 17.43639888f, 44.35414520f },
    { 77.16293570f, -33.40235894f, -81.80730926f }, { -71.31942824f, 32.62606426f, 73.20951986f },
    { 25.13112622f, -12.24266895f, -23.07032500f },
  };
  f32 x = ek_clampf(t, 0.0f, 1.0f), out[3];
  for (u32 k = 0; k < 3; k++) {
    f32 v = c[6][k];
    for (s32 i = 5; i >= 0; i--) v = c[i][k] + x * v;
    out[k] = v;
  }
  return demo_rgb(out[0], out[1], out[2]);
}

static ek_color_t demo_diverging(f32 t) {
  f32 s = ek_sqrtf(EK_MIN(ek_absf(t), 1.0f));
  ek_color_t mid = EK_COLOR(0x10, 0x14, 0x1F, 255);
  return ek_color_mix(mid, t < 0.0f ? EK_COLOR(0x2F, 0xC4, 0xFF, 255) : EK_COLOR(0xFF, 0x9A, 0x2E, 255), s);
}

static ek_color_t demo_hue(f32 h) {
  f32 k[3] = { 0.0f, 2.0f / 3.0f, 1.0f / 3.0f }, o[3];
  for (u32 i = 0; i < 3; i++) {
    f32 x = h + k[i];
    x -= ek_floorf(x);
    o[i] = ek_clampf(ek_absf(x * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
  }
  return demo_rgb(o[0], o[1], o[2]);
}

static f32 demo_density_hi(demo_t *s) {
  return s->substance == SUBSTANCE_GAS ? 1.5f : (s->method == METHOD_SPH ? 1.5f : 1.2f);
}

// The view's colour scale, bottom left: what its colours mean.
static void demo_legend(ek_t *e, demo_t *s, ek_vec2_t at) {
  if (s->view == VIEW_LOOK) return;
  const u32 steps = 64;
  const f32 width = 220.0f, height = 12.0f;
  bool gas = s->substance == SUBSTANCE_GAS;
  ek_draw_rect(e, (ek_rect_t){ at.x - 8.0f, at.y - 26.0f, width + 16.0f, height + 50.0f }, EK_COLOR(0, 0, 0, 170));
  const char *title = "";
  c8 lo[32] = "", hi[32] = "";
  for (u32 i = 0; i < steps; i++) {
    f32 t = ((f32)i + 0.5f) / (f32)steps;
    ek_color_t c = EK_WHITE;
    switch (s->view) {
    case VIEW_DENSITY: c = demo_inferno(t); break;
    case VIEW_VELOCITY: c = ek_color_mix(EK_COLOR(0x0A, 0x0E, 0x1A, 255), EK_WHITE, ek_sqrtf(t)); break;
    case VIEW_PRESSURE:
    case VIEW_VORTICITY: c = demo_diverging(t * 2.0f - 1.0f); break;
    default:
      c = gas ? demo_inferno(t) : (s->method == METHOD_SPH ? demo_inferno(0.25f + 0.75f * t) : demo_inferno(0.15f + 0.8f * t));
      break;
    }
    ek_draw_rect(e, (ek_rect_t){ at.x + width * (f32)i / (f32)steps, at.y, width / (f32)steps + 0.5f, height }, c);
  }
  switch (s->view) {
  case VIEW_DENSITY:
    title = gas ? (s->style == STYLE_WIND ? "dye" : "smoke") : (s->method == METHOD_SPH ? "density / rest density" : "fill (water a cell holds)");
    FL_FMT(lo, "0");
    FL_FMT(hi, "{:.1}", sp_fmt_float((f64)demo_density_hi(s)));
    break;
  case VIEW_VELOCITY:
    title = "speed (cells/s); hue: direction";
    FL_FMT(lo, "0");
    FL_FMT(hi, "{:.0}", sp_fmt_float((f64)s->speed_scale));
    break;
  case VIEW_PRESSURE:
    title = "pressure";
    FL_FMT(lo, "-{:.0}", sp_fmt_float((f64)s->pressure_scale));
    FL_FMT(hi, "+{:.0}", sp_fmt_float((f64)s->pressure_scale));
    break;
  case VIEW_VORTICITY:
    title = "vorticity (1/s): cyan clockwise";
    FL_FMT(lo, "-{:.0}", sp_fmt_float((f64)s->vorticity_scale));
    FL_FMT(hi, "+{:.0}", sp_fmt_float((f64)s->vorticity_scale));
    break;
  default:
    if (gas) {
      title = "temperature (above the room's)";
      FL_FMT(lo, "0");
      FL_FMT(hi, "{:.1}", sp_fmt_float((f64)(s->temp_scale * 1.5f)));
    } else {
      title = s->method == METHOD_SPH ? "particles, by speed" : "cells, by fill";
      FL_FMT(lo, "0");
      FL_FMT(hi, s->method == METHOD_SPH ? "{:.0}" : "1", sp_fmt_float((f64)s->speed_scale));
    }
    break;
  }
  ek_draw_text(e, title, (ek_vec2_t){ at.x, at.y - 20.0f }, 14, EK_COLOR(220, 230, 240, 255));
  ek_draw_text(e, lo, (ek_vec2_t){ at.x, at.y + height + 4.0f }, 13, EK_COLOR(180, 190, 205, 255));
  ek_draw_text(e, hi, (ek_vec2_t){ at.x + width - 30.0f, at.y + height + 4.0f }, 13, EK_COLOR(180, 190, 205, 255));
  if (s->view == VIEW_VELOCITY) { // the direction wheel
    ek_vec2_t c = { at.x + width + 40.0f, at.y + 6.0f };
    for (u32 i = 0; i < 24; i++) {
      f32 a0 = (f32)i * 15.0f, a1 = a0 + 15.5f;
      // fluid_view.bento: hue = atan2(vy, vx) / 2pi + 0.5, y down.
      ek_draw_ring(e, c, 10.0f, 22.0f, a0, a1, demo_hue((a0 + 7.5f) / 360.0f + 0.5f));
    }
  }
}

// ---------------------------------------------------------------------------

static const char *const tool_names[TOOL_COUNT] = { "Pour", "Push", "Build", "Dig", "Grab", "Drop" };

static const char *demo_view_name(demo_t *s, u32 view) {
  static const char *const water[VIEW_COUNT] = { "Water", "Density", "Velocity", "Pressure", "Vorticity", "Particles" };
  static const char *const gas[VIEW_COUNT] = { "Look", "Density", "Velocity", "Pressure", "Vorticity", "Temperature" };
  if (s->substance == SUBSTANCE_GAS) {
    if (view == VIEW_LOOK) return s->style == STYLE_FIRE ? "Fire" : (s->style == STYLE_WIND ? "Wind" : "Smoke");
    return gas[view];
  }
  if (view == VIEW_SIXTH && s->method == METHOD_GRID) return "Cells";
  return water[view];
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .width = 1280, .height = 720, .title = "ek 33 fluids", .resizable = true })) {
    return NULL;
  }
  demo_t *s = EK_PUSH(ek_arena(e), demo_t);
  *s = (demo_t){
    .method = METHOD_GRID, .view = VIEW_LOOK, .tool = TOOL_POUR,
    .palette = true, .panel = true, .grab = -1,
    .brush = 7.0f, .substeps_grid = 3, .substeps_sph = 6, .substeps_gas = 2, .passes = 1, .passes_gas = 1,
    .omega = 1.7f, .volume_fix = 0.3f, .wet = 0.5f, .sound = 300.0f, .near_sound = 60.0f,
    .viscosity = 6.0f, .bounce = 0.3f, .drag = 4.0f, .glow = 1.0f, .bands = 1.0f, .refraction = 1.0f,
    .speed_scale = 160.0f, .pressure_scale = 30000.0f, .vorticity_scale = 40.0f,
  };
  s->trace = ek_env(e, "FL_TRACE").len > 0;
  // The grid's sections, each from a 64-word boundary.
  u32 at = 0;
  for (u32 k = 0; k < 2; k++) s->sec_u[k] = at, at += FL_SEC(FL_NU);
  for (u32 k = 0; k < 2; k++) s->sec_v[k] = at, at += FL_SEC(FL_NV);
  for (u32 k = 0; k < 2; k++) s->sec_f[k] = at, at += FL_SEC(FL_N);
  s->sec_p = at, at += FL_SEC(FL_N);
  s->sec_d = at, at += FL_SEC(FL_N);
  for (u32 k = 0; k < 2; k++) s->sec_h[k] = at, at += FL_SEC(2u * FL_N); // and how deep each cell is
  for (u32 k = 0; k < 2; k++) s->sec_smoke[k] = at, at += FL_SEC(FL_N);
  for (u32 k = 0; k < 2; k++) s->sec_temp[k] = at, at += FL_SEC(FL_N);
  for (u32 k = 0; k < 2; k++) s->sec_fuel[k] = at, at += FL_SEC(FL_N);
  s->sec_curl = at, at += FL_SEC(FL_N);
  s->sec_class = at, at += FL_SEC(FL_N);
  s->sec_coarse = at, at += FL_SEC(5u * 256u + 1u);
  s->grid_words = at;
  s->grid_buf = ek_buffer_create(e, NULL, (u64)at * 4u);
  s->cells_buf = ek_buffer_create(e, NULL, ((u64)FL_TILES_AT + FL_TILE_WORDS) * 4u);
  s->args_buf = ek_buffer_create(e, NULL, 24u * 4u);
  s->field_buf = ek_buffer_create(e, NULL, (u64)FL_FIELD_VEC4 * 16u);
  s->parts_buf = ek_buffer_create(e, NULL, (u64)FL_PARTICLES * 4u * 16u);
  s->keys_buf = ek_buffer_create(e, NULL, (u64)FL_PARTICLES * 8u);
  s->ahead_buf = ek_buffer_create(e, NULL, (u64)FL_PARTICLES * 8u);
  for (u32 k = 0; k < G_COUNT; k++) s->grid[k] = (prog_t){ ek_compute_load(e, "fluid_grid", grid_entries[k]), grid_zones[k] };
  for (u32 k = 0; k < B_COUNT; k++) s->body[k] = (prog_t){ ek_compute_load(e, "fluid_bodies", body_entries[k]), body_zones[k] };
  for (u32 k = 0; k < S_COUNT; k++) s->sph[k] = (prog_t){ ek_compute_load(e, "fluid_sph", sph_entries[k]), sph_zones[k] };
  for (u32 k = 0; k < A_COUNT; k++) s->gas[k] = (prog_t){ ek_compute_load(e, "fluid_gas", gas_entries[k]), gas_zones[k] };
  s->look = ek_shader_load(e, "fluid_view");
  ek_shader_set_buffers(e, s->look, (ek_buffer_t[4]){ s->field_buf, s->cells_buf });
  s->art = ek_render_target_create(e, FL_W, FL_H);
  ek_texture_set_filter(e, s->art, EK_FILTER_NEAREST);
  s->white = ek_texture_create(e, 1, 1, (const u8[4]){ 255, 255, 255, 255 });
  demo_load_scene(s, SCENE_CAVE);
  s->check = check_create(e);
  s->bench = bench_create(e);
  return s;
}

static bool demo_ready(demo_t *s) {
  for (u32 k = 0; k < G_COUNT; k++) {
    if (!s->grid[k].id.v) return false;
  }
  for (u32 k = 0; k < B_COUNT; k++) {
    if (!s->body[k].id.v) return false;
  }
  for (u32 k = 0; k < S_COUNT; k++) {
    if (!s->sph[k].id.v) return false;
  }
  for (u32 k = 0; k < A_COUNT; k++) {
    if (!s->gas[k].id.v) return false;
  }
  return s->look.v && s->grid_buf.v && s->cells_buf.v && s->field_buf.v && s->parts_buf.v && s->keys_buf.v && s->ahead_buf.v && s->args_buf.v;
}

static void demo_panel(ek_t *e, ek_ui_t *ui, demo_t *s) {
  ek_stats_t st = ek_stats(e);
  ek_ui_labelf(ui, "{:.0} fps   GPU {:.2} ms", sp_fmt_float((f64)ek_fps(e)), sp_fmt_float((f64)st.gpu_ms));
  const char *scenes[SCENE_COUNT];
  for (u32 k = 0; k < SCENE_COUNT; k++) scenes[k] = demo_scenes[k].name;
  u32 scene = s->scene;
  ek_ui_segmented(ui, sp_str_lit("scene"), scenes, SCENE_COUNT, &scene);
  if (scene != s->scene) demo_load_scene(s, scene);
  bool gas = s->substance == SUBSTANCE_GAS;
  if (!gas && !s->grid_only) {
    static const char *const methods[2] = { "Grid (Eulerian)", "Particles (SPH)" };
    u32 method = s->method;
    ek_ui_segmented(ui, sp_str_lit("method"), methods, 2, &method);
    if (method != s->method) s->method = method, s->reset = true;
  }
  const char *views[VIEW_COUNT];
  for (u32 k = 0; k < VIEW_COUNT; k++) views[k] = demo_view_name(s, k);
  ek_ui_segmented(ui, sp_str_lit("view"), views, VIEW_COUNT, &s->view);
  ek_ui_segmented(ui, sp_str_lit("tool"), tool_names, s->world ? TOOL_COUNT : TOOL_GRAB, &s->tool);
  if (s->have_stats) {
    if (gas) {
      ek_ui_labelf(ui, "{} {:.0}   hottest {:.2}", sp_fmt_cstr(s->style == STYLE_WIND ? "dye" : "smoke"),
                   sp_fmt_float((f64)s->volume), sp_fmt_float((f64)s->max_temp));
    } else if (s->method == METHOD_GRID) {
      ek_ui_labelf(ui, "volume {:.1} cells", sp_fmt_float((f64)s->volume));
    } else {
      ek_ui_labelf(ui, "{} particles   mean density {:.3} of rest", sp_fmt_uint(s->alive), sp_fmt_float((f64)s->mean_density));
    }
    ek_ui_labelf(ui, "max speed {:.0} cells/s   kinetic energy {:.3}M", sp_fmt_float((f64)s->max_speed),
                 sp_fmt_float((f64)s->energy * 1e-6));
    if (s->mouse_in) {
      const f32 *q = s->probe;
      ek_ui_labelf(ui, "cursor ({}, {}): {} {:.2}  v ({:.0}, {:.0})  p {:.0}", sp_fmt_uint(s->probe_cell % FL_W),
                   sp_fmt_uint(s->probe_cell / FL_W), sp_fmt_cstr(gas ? "smoke" : "fill"), sp_fmt_float((f64)q[0]),
                   sp_fmt_float((f64)q[1]), sp_fmt_float((f64)q[2]), sp_fmt_float((f64)q[3]));
      if (gas) ek_ui_labelf(ui, "   temperature {:.2}  fuel {:.2}", sp_fmt_float((f64)q[4]), sp_fmt_float((f64)q[5]));
    }
  }
  if (s->body_count) ek_ui_labelf(ui, "{} bodies", sp_fmt_uint(s->body_count));
  EK_UI_FORM(ui, "show") {
    EK_UI_FORM_ROW(ui, "Arrows") ek_ui_checkbox(ui, sp_str_lit("##arrows"), &s->arrows);
    if (s->style == STYLE_WIND) {
      EK_UI_FORM_ROW(ui, "Wind") ek_ui_checkbox(ui, sp_str_lit("##pipe"), &s->pipe);
    } else {
      EK_UI_FORM_ROW(ui, "Pipe") ek_ui_checkbox(ui, sp_str_lit("##pipe"), &s->pipe);
    }
    EK_UI_FORM_ROW(ui, "Palette") ek_ui_checkbox(ui, sp_str_lit("##palette"), &s->palette);
    EK_UI_FORM_ROW(ui, "Paused") ek_ui_checkbox(ui, sp_str_lit("##paused"), &s->paused);
    if (s->world) EK_UI_FORM_ROW(ui, "Colliders") ek_ui_checkbox(ui, sp_str_lit("##colliders"), &s->colliders);
    ek_ui_slider(ui, sp_str_lit("Glow"), &s->glow, 0.0f, 2.0f);
    if (!gas) ek_ui_slider(ui, sp_str_lit("Light bands"), &s->bands, 0.0f, 2.0f);
    ek_ui_slider(ui, gas ? sp_str_lit("Heat shimmer") : sp_str_lit("Refraction"), &s->refraction, 0.0f, 3.0f);
    ek_ui_slider(ui, sp_str_lit("Speed scale"), &s->speed_scale, 10.0f, 400.0f);
    ek_ui_slider(ui, sp_str_lit("Pressure scale"), &s->pressure_scale, 100.0f, 100000.0f);
    ek_ui_slider(ui, sp_str_lit("Vorticity scale"), &s->vorticity_scale, 1.0f, 200.0f);
    if (gas) ek_ui_slider(ui, sp_str_lit("Flame scale"), &s->temp_scale, 0.3f, 3.0f);
  }
  EK_UI_FORM(ui, "simulation") {
    ek_ui_slider(ui, sp_str_lit("Brush"), &s->brush, 2.0f, 30.0f);
    if (gas) {
      ek_ui_drag_s32(ui, sp_str_lit("Substeps"), &s->substeps_gas, 0.05f, 1, 8);
      ek_ui_drag_s32(ui, sp_str_lit("Pressure cycles"), &s->passes_gas, 0.05f, 1, 8);
      ek_ui_slider(ui, sp_str_lit("SOR omega"), &s->omega, 1.0f, 1.95f);
      if (s->style == STYLE_WIND) ek_ui_slider(ui, sp_str_lit("Wind"), &s->pipe_vel[0], 0.0f, 200.0f);
      ek_ui_slider(ui, sp_str_lit("Heat lift"), &s->buoyancy, 0.0f, 600.0f);
      ek_ui_slider(ui, sp_str_lit("Smoke weight"), &s->smoke_weight, 0.0f, 60.0f);
      ek_ui_slider(ui, sp_str_lit("Vorticity confinement"), &s->confine, 0.0f, 15.0f);
      ek_ui_slider(ui, sp_str_lit("Cooling"), &s->cooling, 0.0f, 4.0f);
      ek_ui_slider(ui, sp_str_lit("Smoke thinning"), &s->thin, 0.0f, 1.0f);
      ek_ui_slider(ui, sp_str_lit("Emitters"), &s->emit, 0.0f, 10.0f);
      if (s->style != STYLE_WIND) ek_ui_slider(ui, sp_str_lit("Vent speed"), &s->vent_speed, 0.0f, 150.0f);
      if (s->style == STYLE_FIRE) {
        ek_ui_slider(ui, sp_str_lit("Burn rate"), &s->burn, 0.0f, 20.0f);
        ek_ui_slider(ui, sp_str_lit("Heat per fuel"), &s->heat, 0.0f, 5.0f);
        ek_ui_slider(ui, sp_str_lit("Ignition"), &s->ignite, 0.0f, 1.0f);
        ek_ui_slider(ui, sp_str_lit("Soot"), &s->soot, 0.0f, 2.0f);
      }
    } else {
      ek_ui_slider(ui, sp_str_lit("Gravity"), &s->gravity, 0.0f, 800.0f);
      if (s->method == METHOD_GRID) {
        ek_ui_drag_s32(ui, sp_str_lit("Substeps"), &s->substeps_grid, 0.05f, 1, 16);
        ek_ui_drag_s32(ui, sp_str_lit("Pressure cycles"), &s->passes, 0.05f, 1, 8);
        ek_ui_slider(ui, sp_str_lit("SOR omega"), &s->omega, 1.0f, 1.95f);
        ek_ui_slider(ui, sp_str_lit("Volume correction"), &s->volume_fix, 0.0f, 1.0f);
        ek_ui_slider(ui, sp_str_lit("Water from fill"), &s->wet, 0.02f, 0.9f);
      } else {
        ek_ui_drag_s32(ui, sp_str_lit("Substeps"), &s->substeps_sph, 0.05f, 1, 16);
        ek_ui_slider(ui, sp_str_lit("Sound speed"), &s->sound, 50.0f, 600.0f);
        ek_ui_slider(ui, sp_str_lit("Near sound speed"), &s->near_sound, 0.0f, 400.0f);
        ek_ui_slider(ui, sp_str_lit("Viscosity"), &s->viscosity, 0.0f, 40.0f);
        ek_ui_slider(ui, sp_str_lit("Wall bounce"), &s->bounce, 0.0f, 1.0f);
        ek_ui_drag_s32(ui, sp_str_lit("Particles (at reset)"), &s->dam_particles, 40.0f, 1024, (s32)FL_PARTICLES);
      }
      if (s->world) ek_ui_slider(ui, sp_str_lit("Water drag on bodies"), &s->drag, 0.0f, 20.0f);
    }
    if (ek_ui_button(ui, sp_str_lit("Reset (R)")).clicked) s->reset = true;
  }
  if (ek_ui_collapsing(ui, sp_str_lit("GPU time a step"), false)) profiler_panel(e, ui, s);
}

// The cave's rect in the window: the largest whole scale that fits, centred.
static ek_rect_t demo_place(ek_t *e) {
  f32 cw = (f32)ek_canvas_width(e), ch = (f32)ek_canvas_height(e);
  f32 scale = EK_MAX(ek_floorf(EK_MIN(cw / (f32)FL_W, ch / (f32)FL_H)), 1.0f);
  if (cw < (f32)FL_W || ch < (f32)FL_H) scale = EK_MIN(cw / (f32)FL_W, ch / (f32)FL_H);
  f32 w = (f32)FL_W * scale, h = (f32)FL_H * scale;
  return (ek_rect_t){ ek_floorf((cw - w) * 0.5f), ek_floorf((ch - h) * 0.5f), w, h };
}

// Building and digging change the map on the CPU; the GPU (and the colliders) get it before the frame's dispatches.
static void demo_edit(demo_t *s, u8 kind) {
  f32 r = s->brush * 0.6f;
  for (s32 y = (s32)(s->mouse_cell.y - r) - 1; y <= (s32)(s->mouse_cell.y + r) + 1; y++) {
    for (s32 x = (s32)(s->mouse_cell.x - r) - 1; x <= (s32)(s->mouse_cell.x + r) + 1; x++) {
      if (x < 1 || y < 1 || x >= (s32)FL_W - 1 || y >= (s32)FL_H - 1) continue; // the edges stay
      f32 dx = (f32)x + 0.5f - s->mouse_cell.x, dy = (f32)y + 0.5f - s->mouse_cell.y;
      if (dx * dx + dy * dy > r * r) continue;
      ek_vec2_t local;
      if (kind != CELL_AIR && s->world && bodies_pick(s, (ek_vec2_t){ (f32)x + 0.5f, (f32)y + 0.5f }, &local) >= 0) continue; // not into a body
      u8 *k = &s->kinds[(u32)y * FL_W + (u32)x];
      if (*k == CELL_PIPE || *k == CELL_VENT || *k == CELL_BURNER || *k == CELL_SKY || *k == kind) continue;
      *k = kind;
      s->cells_dirty = true;
    }
  }
}

// The fluid's push on each body, drawn in the data views: an arrow from its centre (the hydrostatic part is most of
// it: buoyancy).
static void demo_force_arrows(ek_t *e, demo_t *s, ek_rect_t place, f32 scale) {
  for (u32 k = 0; k < s->body_count; k++) {
    body_t *b = &s->bodies[k];
    if (b->wet <= 0.0f) continue;
    ek_vec2_t c = demo_to_cell(ek_phys2d_body_get_world_center(s->world, b->id));
    ek_vec2_t from = { place.x + c.x * scale, place.y + c.y * scale };
    f32 k_len = 0.0004f; // cells of arrow per unit of force, up to 40 cells
    f32 len = ek_sqrtf(b->push[0] * b->push[0] + b->push[1] * b->push[1]) * k_len;
    f32 cut = len > 40.0f ? 40.0f / len : 1.0f;
    ek_vec2_t to = { from.x + b->push[0] * k_len * cut * scale, from.y + b->push[1] * k_len * cut * scale };
    ek_draw_arrow(e, from, to, 3.0f, EK_COLOR(255, 236, 120, 230));
  }
}

#include "check.c"
#include "bench.c"

void ek_game_frame(ek_t *e, void *state) {
  demo_t *s = state;
  if (s->check && !check_begin(e, s)) return;
  if (s->bench && !bench_begin(e, s)) return;
  f32 dt = EK_MIN(ek_frame_dt(e), 1.0f / 30.0f);
  if (s->bench) dt = 1.0f / 60.0f;
  if (s->check) dt = check_runs[s->check->run].dt > 0.0f ? check_runs[s->check->run].dt : 1.0f / 60.0f;
  ek_rect_t place = demo_place(e);
  f32 scale = place.width / (f32)FL_W;

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(2, 3, 6, 255));
  ek_ui_t *ui = ek_ui(e);
  ek_ui_set_keyboard_nav(ui, false); // Tab switches scenes
  bool water = s->substance == SUBSTANCE_WATER;
  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_TAB)) {
      demo_load_scene(s, (s->scene + ((ek_mods(e) & EK_MOD_SHIFT) ? SCENE_COUNT - 1u : 1u)) % SCENE_COUNT);
      water = s->substance == SUBSTANCE_WATER;
    }
    if (ek_key_pressed(e, EK_KEY_H)) s->panel = !s->panel;
    if (ek_key_pressed(e, EK_KEY_M) && water && !s->grid_only) s->method ^= 1u, s->reset = true;
    if (ek_key_pressed(e, EK_KEY_A)) s->arrows = !s->arrows;
    if (ek_key_pressed(e, EK_KEY_F)) s->pipe = !s->pipe;
    if (ek_key_pressed(e, EK_KEY_C)) s->colliders = !s->colliders;
    if (ek_key_pressed(e, EK_KEY_SPACE)) s->paused = !s->paused;
    if (ek_key_pressed(e, EK_KEY_PERIOD)) s->step_once = true;
    if (ek_key_pressed(e, EK_KEY_R)) s->reset = true;
    const ek_key_t tools[TOOL_COUNT] = { EK_KEY_Q, EK_KEY_W, EK_KEY_E, EK_KEY_D, EK_KEY_G, EK_KEY_T };
    for (u32 k = 0; k < TOOL_COUNT; k++) {
      if (ek_key_pressed(e, tools[k]) && (s->world || k < TOOL_GRAB)) s->tool = k;
    }
    for (u32 k = 0; k < VIEW_COUNT; k++) {
      if (ek_key_pressed(e, (ek_key_t)(EK_KEY_1 + (s32)k))) s->view = k;
    }
  }

  // The mouse in cells, and how fast it moves (smoothed: a flick is a push, not a spike).
  ek_vec2_t m = ek_mouse_pos(e);
  ek_vec2_t cell = { (m.x - place.x) / scale, (m.y - place.y) / scale };
  ek_vec2_t vel = { (cell.x - s->mouse_cell.x) / EK_MAX(dt, 0.001f), (cell.y - s->mouse_cell.y) / EK_MAX(dt, 0.001f) };
  bool over = !ek_ui_wants_mouse(ui);
  s->mouse_vel = s->mouse_in ? (ek_vec2_t){ 0.5f * (s->mouse_vel.x + vel.x), 0.5f * (s->mouse_vel.y + vel.y) }
                             : (ek_vec2_t){ 0.0f, 0.0f };
  s->mouse_cell = cell;
  s->mouse_in = over && cell.x >= 0.0f && cell.y >= 0.0f && cell.x < (f32)FL_W && cell.y < (f32)FL_H;
  if (s->mouse_in) {
    s->probe_cell = (u32)cell.y * FL_W + (u32)cell.x;
    f32 wheel = ek_mouse_wheel(e).y;
    if (wheel != 0.0f) s->brush = ek_clampf(s->brush + wheel, 2.0f, 30.0f);
  }
  f32 tool = 0.0f; // the GPU's: 1 pour, 2 push
  bool held = ek_mouse_down(e, EK_MOUSE_LEFT);
  if (s->mouse_in && ek_mouse_down(e, EK_MOUSE_RIGHT)) {
    tool = 2.0f;
  } else if (s->mouse_in && held) {
    if (s->tool == TOOL_POUR) tool = 1.0f;
    if (s->tool == TOOL_PUSH) tool = 2.0f;
    if (s->tool == TOOL_BUILD) demo_edit(s, CELL_BRICK);
    if (s->tool == TOOL_DIG) demo_edit(s, CELL_AIR);
  }
  if (s->mouse_in && ek_mouse_pressed(e, EK_MOUSE_LEFT) && s->world) {
    if (s->tool == TOOL_GRAB) s->grab = bodies_pick(s, cell, &s->grab_local);
    if (s->tool == TOOL_DROP) {
      bodies_add(s, s->drop_next % 4u, cell.x, cell.y, (f32)(s->drop_next % 7u) * 0.3f);
      s->drop_next++;
    }
  }

  if (s->check) tool = check_input(s);
  bool ready = demo_ready(s);
  // A stalled window system gives a frame no GPU work: the dispatches do nothing, but the sections would still swap
  // and the water jump back to old ones. So a small dispatch asks first (it writes only what the solve clears anyway),
  // and a frame without the GPU leaves the simulation as it is.
  bool takes_work = false;
  if (ready) {
    fluid_params_t ask = demo_params(s, dt);
    takes_work = demo_grid_tiles(e, s, s->grid[G_SCALE], &ask, 1u, 1u);
  }
  if (takes_work) {
    if (s->cells_dirty) {
      for (u32 c = 0; c < FL_N; c++) s->kinds32[c] = s->kinds[c];
      ek_buffer_update(e, s->cells_buf, (u64)FL_STATIC_AT * 4u, s->kinds32, sizeof(s->kinds32));
      if (!s->reset) bodies_colliders(s);
      s->cells_dirty = false;
    }
    if (s->reset) {
      // Last frame's kinds are the map's: no body was anywhere.
      for (u32 c = 0; c < FL_N; c++) s->kinds32[c] = s->kinds[c];
      ek_buffer_update(e, s->cells_buf, (u64)FL_PREV_AT * 4u, s->kinds32, sizeof(s->kinds32));
      ek_buffer_update(e, s->cells_buf, 0, s->kinds32, sizeof(s->kinds32));
      demo_reset(e, s);
    }
    s->reset = false;
    bool run = !s->paused || s->step_once;
    s->step_once = false;
    f32 step_dt = s->paused ? 1.0f / 60.0f : (s->check ? dt : demo_frame_time(s, dt));
    if (run) {
      s->time += step_dt;
      s->sim_frame++;
      bodies_take_forces(e, s);
      bodies_step(s, step_dt, held, cell);
    }
    // The bodies' shapes, then this frame's cells.
    if (s->shape_count) {
      bodies_gpu(s, s->shapes_gpu);
      ek_buffer_update(e, s->field_buf, (u64)FL_SHAPES_AT * 16u, s->shapes_gpu, (u64)s->shape_count * sizeof(shape_gpu_t));
    }
    fluid_params_t p = demo_params(s, step_dt);
    demo_grid(e, s, s->body[B_CELLS_LIVE], &p, FL_N);
    if (water && s->method == METHOD_GRID && s->shape_count) {
      demo_dispatch(e, s->body[B_SWAP], &p, s->shape_count * 256u, s->grid_buf, s->cells_buf, s->field_buf, (ek_buffer_t){0});
      demo_grid(e, s, s->body[B_DISPLACE], &p, FL_N);
      s->cf ^= 1u;
    }
    if (run) demo_simulate(e, s, step_dt, tool);
    // The view field, from whichever solver runs, then the water's push on the bodies.
    p = demo_params(s, step_dt / (f32)demo_substeps(s, step_dt));
    if (s->substance == SUBSTANCE_GAS) {
      demo_grid(e, s, s->gas[A_VIEW], &p, FL_N);
    } else if (s->method == METHOD_GRID) {
      demo_grid(e, s, s->grid[G_VIEW], &p, FL_N);
    } else {
      demo_dispatch(e, s->sph[S_VIEW], &p, FL_N, s->parts_buf, s->keys_buf, s->cells_buf, s->field_buf);
    }
    if (s->shape_count && run) {
      demo_dispatch(e, s->body[B_FORCES], &p, s->shape_count * 256u, s->grid_buf, s->cells_buf, s->field_buf, (ek_buffer_t){0});
      bodies_ask_forces(e, s);
    }
    s->frame++;
    demo_read(e, s);
    if ((s->panel || s->trace) && !s->read.v && ek_frame_index(e) >= s->read_frame + FL_READ_EVERY) {
      s->read = ek_buffer_read(e, s->field_buf, 0, (u64)FL_N * 32u);
      s->read_frame = ek_frame_index(e);
    }

    if (s->check) check_end(e, s);
    if (s->bench) bench_end(e, s);

    view_params_t v = {
      .w = (f32)FL_W, .h = (f32)FL_H, .time = s->time, .view = (f32)s->view,
      .arrows = s->arrows ? 1.0f : 0.0f, .method = (f32)s->method, .speed_scale = s->speed_scale,
      .pressure_scale = s->pressure_scale, .glow = s->glow, .bands = s->bands,
      .dot_radius = water && s->method == METHOD_SPH ? EK_MAX(s->spacing * 0.45f, 0.5f) : 0.0f,
      .vorticity_scale = s->vorticity_scale, .palette = s->palette ? 1.0f : 0.0f,
      .density_lo = 0.0f, .density_hi = demo_density_hi(s), .refraction = s->refraction,
      .substance = (f32)s->substance, .style = (f32)s->style, .temp_scale = s->temp_scale, .shapes_at = (f32)FL_SHAPES_AT,
    };
    // Shaded once a cell, then scaled up; arrows are finer than the cells, so with them at the window's pixels.
    ek_rect_t cells = { 0, 0, (f32)FL_W, (f32)FL_H }, one = { 0, 0, 1, 1 };
    if (s->arrows) {
      EK_SHADER(e, s->look, &v, sizeof(v)) ek_draw_texture_rect(e, s->white, one, place, EK_WHITE);
    } else {
      EK_VIEW(e, .target = s->art) {
        EK_SHADER(e, s->look, &v, sizeof(v)) ek_draw_texture_rect(e, s->white, one, cells, EK_WHITE);
      }
      ek_draw_texture_rect(e, s->art, cells, place, EK_WHITE);
    }
    if (s->world && s->view != VIEW_LOOK) demo_force_arrows(e, s, place, scale);
    if (s->world && s->colliders) {
      ek_phys2d_debug_draw_ek(e, s->world, &(ek_phys2d_draw_config_t){
        .origin = { place.x, place.y + (f32)FL_H * scale }, .scale = FL_PER_M * scale,
      });
    }
  }

  // The brush.
  if (s->mouse_in && s->tool != TOOL_GRAB && s->tool != TOOL_DROP) {
    ek_vec2_t c = { place.x + s->mouse_cell.x * scale, place.y + s->mouse_cell.y * scale };
    f32 r = (s->tool == TOOL_BUILD || s->tool == TOOL_DIG ? s->brush * 0.6f : s->brush) * scale;
    ek_draw_ring(e, c, r - 1.0f, r, 0.0f, 360.0f, EK_COLOR(220, 240, 255, 110));
  }
  if (s->grab >= 0 && s->world) {
    body_t *b = &s->bodies[s->grab];
    ek_vec2_t a = demo_to_cell(ek_phys2d_body_world_point(s->world, b->id, s->grab_local));
    ek_draw_line(e, (ek_vec2_t){ place.x + a.x * scale, place.y + a.y * scale }, m, 2.0f, EK_COLOR(220, 240, 255, 160));
  }
  u32 ch = ek_canvas_height(e);
  demo_legend(e, s, (ek_vec2_t){ 20.0f, (f32)ch - 78.0f });
  c8 line[200];
  FL_FMT(line, "{}{}   {}   tool: {}{}", sp_fmt_cstr(demo_scenes[s->scene].name),
         sp_fmt_cstr(!water ? "" : (s->method == METHOD_GRID ? " (grid)" : " (particles)")), sp_fmt_cstr(demo_view_name(s, s->view)),
         sp_fmt_cstr(tool_names[s->tool]), sp_fmt_cstr(s->paused ? "   paused" : ""));
  ek_draw_text(e, ready ? line : "a fluid program didn't load: see the log", (ek_vec2_t){ 12, 10 }, 14,
               EK_COLOR(200, 225, 240, 255));
  FL_FMT(line, "Tab: scene   Q W E D{}: pour push build dig{}{}   1-6: views   A: arrows   F: {}   R: reset   H: panel",
         sp_fmt_cstr(s->world ? " G T" : ""), sp_fmt_cstr(s->world ? " grab drop" : ""),
         sp_fmt_cstr(water && !s->grid_only ? "   M: method" : ""), sp_fmt_cstr(s->style == STYLE_WIND ? "wind" : "pipe"));
  ek_draw_text(e, line, (ek_vec2_t){ 12, (f32)ch - 22.0f }, 13, EK_COLOR(140, 160, 180, 255));
  if (s->panel) {
    f32 width = 380.0f, right = (f32)ek_window(e).width / ek_ui_scale(ui);
    EK_UI_WINDOW(ui, "Fluids", .pos = { right - width - 12.0f, 12.0f }, .width = width, .open = &s->panel) {
      demo_panel(e, ui, s);
    }
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  demo_t *s = state;
  if (!s) return;
  if (s->read.v) ek_readback_free(e, s->read);
  for (u32 k = 0; k < FL_FORCE_READS; k++) {
    if (s->force_reads[k].rb.v) ek_readback_free(e, s->force_reads[k].rb);
  }
  for (u32 k = 0; k < G_COUNT; k++) ek_compute_unload(e, s->grid[k].id);
  for (u32 k = 0; k < B_COUNT; k++) ek_compute_unload(e, s->body[k].id);
  for (u32 k = 0; k < S_COUNT; k++) ek_compute_unload(e, s->sph[k].id);
  for (u32 k = 0; k < A_COUNT; k++) ek_compute_unload(e, s->gas[k].id);
  if (s->look.v) ek_shader_unload(e, s->look);
  ek_buffer_unload(e, s->grid_buf);
  ek_buffer_unload(e, s->cells_buf);
  ek_buffer_unload(e, s->field_buf);
  ek_buffer_unload(e, s->parts_buf);
  ek_buffer_unload(e, s->keys_buf);
  ek_buffer_unload(e, s->ahead_buf);
  ek_buffer_unload(e, s->args_buf);
  ek_texture_unload(e, s->art);
  if (s->white.v) ek_texture_unload(e, s->white);
  if (s->world_arena) ek_arena_destroy(s->world_arena);
}
