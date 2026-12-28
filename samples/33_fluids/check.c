// Sample 33's stability check: --check runs the solvers through conditions the panel and the mouse can make (one
// substep, one pressure cycle, heavy gravity, a flood, a flick of the push tool, rock built into the water, bodies
// dropped in) and measures what has to hold whatever the settings:
//   - every number finite
//   - the grid's volume kept (but for what was poured), particles never lost nor inside rock
//   - no energy from nowhere: without the mouse or the pipe, the water's kinetic and potential energy only falls
//   - no cell squeezed far past full, and still water stays still
// One line a run, then "done" or "FAILED". --only NAME runs those whose name holds NAME. For EK_HEADLESS=1.
// tests/automation/run.sh greps for "check: done". Included by main.c after its types.

// Release builds leave EK_LOG_INFO out: these lines are the program's output.
#define FL_SAY(bad, ...) ek_log_write((bad) ? EK_LOG_ERROR : EK_LOG_INFO, "check", __VA_ARGS__)

enum { INPUT_NONE, INPUT_POUR, INPUT_PUSH, INPUT_BUILD, INPUT_DIG, INPUT_DROP, INPUT_PIPE };

typedef struct {
  const char *name;
  u32 scene, method;
  u32 input;    // what the mouse does over the first input_frames
  u32 frames, input_frames;
  f32 dt;       // 0: 1/60
  f32 gravity;  // these four: 0 keeps the sample's
  s32 substeps, passes;
  f32 omega, volume_fix, wet;
  f32 sound, near_sound, viscosity;
  s32 particles;
  bool still;   // starts at rest: has to stay so
} check_run_t;

#define G_ METHOD_GRID
#define S_ METHOD_SPH

static const check_run_t check_runs[] = {
  { "grid still", SCENE_HARBOR, G_, INPUT_NONE, .frames = 420, .input_frames = 0, .still = true },
  { "grid still, 1 substep", SCENE_HARBOR, G_, INPUT_NONE, .frames = 420, .input_frames = 0, .substeps = 1, .still = true },
  { "grid still, gravity 800", SCENE_HARBOR, G_, INPUT_NONE, .frames = 420, .input_frames = 0, .gravity = 800.0f, .still = true },
  { "grid still, 30 fps 1 substep 800", SCENE_HARBOR, G_, INPUT_NONE, .frames = 300, .input_frames = 0, .dt = 1.0f / 30.0f, .gravity = 800.0f, .substeps = 1, .still = true },
  { "grid dam", SCENE_CAVE, G_, INPUT_NONE, .frames = 900, .input_frames = 0 },
  { "grid dam, 1 substep", SCENE_CAVE, G_, INPUT_NONE, .frames = 600, .input_frames = 0, .substeps = 1 },
  { "grid dam, gravity 800", SCENE_CAVE, G_, INPUT_NONE, .frames = 600, .input_frames = 0, .gravity = 800.0f },
  { "grid dam, 30 fps 1 substep 800", SCENE_CAVE, G_, INPUT_NONE, .frames = 400, .input_frames = 0, .dt = 1.0f / 30.0f, .gravity = 800.0f, .substeps = 1 },
  { "grid dam, 16 substeps", SCENE_CAVE, G_, INPUT_NONE, .frames = 400, .input_frames = 0, .substeps = 16 },
  { "grid dam, omega 1.95", SCENE_CAVE, G_, INPUT_NONE, .frames = 500, .input_frames = 0, .omega = 1.95f },
  { "grid dam, omega 1", SCENE_CAVE, G_, INPUT_NONE, .frames = 500, .input_frames = 0, .omega = 1.0f },
  { "grid dam, volume fix 1", SCENE_CAVE, G_, INPUT_NONE, .frames = 500, .input_frames = 0, .volume_fix = 1.0f },
  { "grid dam, wet 0.02", SCENE_CAVE, G_, INPUT_NONE, .frames = 500, .input_frames = 0, .wet = 0.02f },
  { "grid dam, wet 0.9", SCENE_CAVE, G_, INPUT_NONE, .frames = 500, .input_frames = 0, .wet = 0.9f },
  { "grid pipe", SCENE_HARBOR, G_, INPUT_PIPE, .frames = 700, .input_frames = 450 },
  { "grid flood", SCENE_CAVE, G_, INPUT_POUR, .frames = 900, .input_frames = 500 },
  { "grid push", SCENE_HARBOR, G_, INPUT_PUSH, .frames = 600, .input_frames = 240 },
  { "grid push, 1 substep", SCENE_HARBOR, G_, INPUT_PUSH, .frames = 600, .input_frames = 240, .substeps = 1 },
  { "grid build", SCENE_HARBOR, G_, INPUT_BUILD, .frames = 600, .input_frames = 200 },
  { "grid dig", SCENE_HARBOR, G_, INPUT_DIG, .frames = 600, .input_frames = 200 },
  { "bodies", SCENE_HARBOR, G_, INPUT_DROP, .frames = 900, .input_frames = 300 },
  { "bodies, 2 substeps 800", SCENE_HARBOR, G_, INPUT_DROP, .frames = 600, .input_frames = 300, .gravity = 800.0f, .substeps = 2 },
  { "sph dam", SCENE_CAVE, S_, INPUT_NONE, .frames = 700, .input_frames = 0 },
  { "sph dam, 1 substep", SCENE_CAVE, S_, INPUT_NONE, .frames = 500, .input_frames = 0, .substeps = 1 },
  { "sph dam, 30 fps 1 substep 800", SCENE_CAVE, S_, INPUT_NONE, .frames = 300, .input_frames = 0, .dt = 1.0f / 30.0f, .gravity = 800.0f, .substeps = 1 },
  { "sph dam, stiff", SCENE_CAVE, S_, INPUT_NONE, .frames = 500, .input_frames = 0, .sound = 600.0f, .near_sound = 400.0f },
  { "sph dam, viscosity 40", SCENE_CAVE, S_, INPUT_NONE, .frames = 500, .input_frames = 0, .viscosity = 40.0f, .substeps = 2 },
  { "sph dam, 32768", SCENE_CAVE, S_, INPUT_NONE, .frames = 400, .input_frames = 0, .particles = 32768 },
  { "sph dam, 1024 stiff", SCENE_CAVE, S_, INPUT_NONE, .frames = 400, .input_frames = 0, .particles = 1024, .sound = 600.0f, .near_sound = 400.0f },
  { "sph flood", SCENE_CAVE, S_, INPUT_POUR, .frames = 700, .input_frames = 500 },
  { "sph push", SCENE_CAVE, S_, INPUT_PUSH, .frames = 600, .input_frames = 240 },
  { "sph build", SCENE_CAVE, S_, INPUT_BUILD, .frames = 500, .input_frames = 200 },
  { "smoke", SCENE_SMOKE, G_, INPUT_PUSH, .frames = 500, .input_frames = 240 },
  { "smoke, 1 substep", SCENE_SMOKE, G_, INPUT_PUSH, .frames = 500, .input_frames = 240, .substeps = 1, .omega = 1.95f },
  { "fire", SCENE_FIRE, G_, INPUT_POUR, .frames = 500, .input_frames = 240 },
  { "wind", SCENE_WIND, G_, INPUT_NONE, .frames = 500, .input_frames = 0 },
  { "wind, 1 substep", SCENE_WIND, G_, INPUT_NONE, .frames = 500, .input_frames = 0, .substeps = 1, .omega = 1.95f },
};

#undef G_
#undef S_

#define CHECK_READS 2u // one every 3 frames, back within 2: never short, so every run samples the same frames. The GPU layer has 8 in all.

typedef struct {
  ek_readback_t rb;
  u32 at; // the run's frame
  bool particles;
  u32 alive;
  // The bodies as they were when it was asked for: what comes back is that frame's water.
  f64 body_energy;
  u32 body_lost;
} check_read_t;

typedef struct check {
  sp_str_t only;
  u32 run, frame;
  u32 drops; // bodies dropped in: a frame the GPU doesn't take comes again, its body doesn't
  bool started, failed;
  u32 failures;
  check_read_t reads[CHECK_READS];
  // Of this run.
  bool broken;            // a number that isn't finite
  u32 samples, lost;      // readbacks; the most particles in rock or gone
  f64 first_volume, last_volume, volume_drift;
  f64 hidden, end_hidden; // water past 1 in its cell, the most at once and in the last readback (a share of all of it)
  f64 low, rise;          // the least energy so far; the most it rose above that (cells of height, over all the water)
  f32 top_fill, top_speed, end_speed, still_speed, top_pressure; // worst; the last quarter's rms speed
  f64 end_sum;
  u32 end_count;
  ek_rng_t rng;
} check_t;

static check_t *check_create(ek_t *e) {
  bool on = false;
  sp_str_t only = {0};
  for (u32 i = 0; i < ek_arg_count(e); i++) {
    on |= sp_str_equal(ek_arg(e, i), sp_str_lit("--check"));
    if (sp_str_equal(ek_arg(e, i), sp_str_lit("--only")) && i + 1u < ek_arg_count(e)) only = ek_arg(e, i + 1u);
  }
  if (!on) return NULL;
  check_t *c = EK_PUSH(ek_arena(e), check_t);
  c->only = only;
  return c;
}

static bool check_wanted(const check_t *c, const check_run_t *r) {
  return !c->only.len || sp_str_contains(sp_cstr_as_str(r->name), c->only);
}

static void check_start(demo_t *s, const check_run_t *r) {
  check_t *c = s->check;
  s->omega = 1.7f, s->volume_fix = 0.3f, s->wet = 0.5f, s->sound = 300.0f, s->near_sound = 60.0f, s->viscosity = 6.0f;
  s->substeps_grid = 3, s->substeps_sph = 6, s->substeps_gas = 2, s->passes = s->passes_gas = 1;
  s->method = r->method;
  demo_load_scene(s, r->scene);
  if (r->gravity > 0.0f) s->gravity = r->gravity;
  if (r->substeps) s->substeps_grid = s->substeps_sph = s->substeps_gas = r->substeps;
  if (r->passes) s->passes = s->passes_gas = r->passes;
  if (r->omega > 0.0f) s->omega = r->omega;
  if (r->volume_fix > 0.0f) s->volume_fix = r->volume_fix;
  if (r->wet > 0.0f) s->wet = r->wet;
  if (r->sound > 0.0f) s->sound = r->sound;
  if (r->near_sound > 0.0f) s->near_sound = r->near_sound;
  if (r->viscosity > 0.0f) s->viscosity = r->viscosity;
  if (r->particles) s->dam_particles = r->particles;
  if (s->substance == SUBSTANCE_WATER) s->pipe = false;
  if (r->input != INPUT_DROP) s->start_count = 0; // the bodies' own runs have them
  s->brush = 12.0f;
  s->panel = false;
  *c = (check_t){ .only = c->only, .run = c->run, .started = true, .failed = c->failed, .failures = c->failures, .low = 1e30,
                  .rng = ek_rng_seed(7u, 1u) };
}

// The mouse for this frame (in cells): a fixed dance over the water.
static f32 check_input(demo_t *s) {
  check_t *c = s->check;
  const check_run_t *r = &check_runs[c->run];
  ek_vec2_t was = s->mouse_cell;
  f32 t = (f32)c->frame / 60.0f;
  bool on = c->frame < r->input_frames;
  s->pipe = s->substance == SUBSTANCE_GAS ? s->pipe : r->input == INPUT_PIPE && on;
  // Up and down and across the middle, several hundred cells a second: a hand shaking the mouse.
  s->mouse_cell = (ek_vec2_t){ 150.0f + 70.0f * ek_sinf(t * 5.0f), 125.0f + 30.0f * ek_sinf(t * 13.0f) };
  if (r->input == INPUT_POUR) s->mouse_cell = (ek_vec2_t){ 170.0f + 20.0f * ek_sinf(t), 50.0f };
  if (r->input == INPUT_BUILD || r->input == INPUT_DIG) s->mouse_cell = (ek_vec2_t){ 60.0f + 180.0f * t / 3.4f, 140.0f + 20.0f * ek_sinf(t * 4.0f) };
  s->mouse_vel = c->frame ? (ek_vec2_t){ (s->mouse_cell.x - was.x) * 60.0f, (s->mouse_cell.y - was.y) * 60.0f } : (ek_vec2_t){0};
  if (!on) return 0.0f;
  if (r->input == INPUT_BUILD) demo_edit(s, CELL_BRICK);
  if (r->input == INPUT_DIG) demo_edit(s, CELL_AIR);
  if (r->input == INPUT_DROP && s->world && c->frame % 20u == 10u && c->drops == c->frame / 20u) {
    c->drops++;
    bodies_add(s, (c->frame / 20u) % 4u, ek_rng_range_f32(&c->rng, 100.0f, 250.0f), 40.0f, ek_rng_range_f32(&c->rng, 0.0f, 3.0f));
  }
  return r->input == INPUT_POUR ? 1.0f : (r->input == INPUT_PUSH ? 2.0f : 0.0f);
}

static void check_energy(check_t *c, const check_run_t *r, u32 at, f64 energy, f64 mass, f64 kinetic, f32 gravity) {
  if (mass <= 0.0) return;
  f64 height = energy / mass / (f64)EK_MAX(gravity, 1.0f); // as a height: the cells all the water would have risen
  f32 rms = ek_sqrtf((f32)(2.0 * kinetic / mass));
  if (at > r->input_frames + 4u) {
    c->low = EK_MIN(c->low, height);
    c->rise = EK_MAX(c->rise, height - c->low);
  }
  c->still_speed = EK_MAX(c->still_speed, rms);
  if (at > r->frames * 3u / 4u) c->end_sum += (f64)rms, c->end_count++;
}

// The bodies' energy as cells of water (a cell is 1/625 kg): what falls in hands its own to the water. And how many are
// inside the rock.
static void check_bodies(const demo_t *s, check_read_t *q) {
  for (u32 k = 0; k < s->body_count; k++) {
    ek_phys2d_body_h id = s->bodies[k].id;
    ek_vec2_t at = demo_to_cell(ek_phys2d_body_get_world_center(s->world, id)), v = ek_phys2d_body_get_linear_velocity(s->world, id);
    if (bodies_rock(s, (s32)ek_floorf(at.x), (s32)ek_floorf(at.y))) q->body_lost++;
    f64 cells = (f64)ek_phys2d_body_get_mass(s->world, id) * 625.0;
    q->body_energy += cells * ((f64)s->gravity * ((f64)FL_H - (f64)at.y) + 0.5 * (f64)((v.x * v.x + v.y * v.y) * FL_PER_M * FL_PER_M));
  }
}

static void check_grid(demo_t *s, const f32 *f, const check_read_t *q) {
  u32 at = q->at;
  check_t *c = s->check;
  const check_run_t *r = &check_runs[c->run];
  bool gas = s->substance == SUBSTANCE_GAS;
  f64 volume = 0.0, kinetic = 0.0, potential = 0.0, sum = 0.0, hidden = 0.0;
  for (u32 k = 0; k < FL_N; k++) {
    const f32 *v = f + (u64)k * 8u;
    f64 m = gas ? 1.0 : (f64)v[0], speed2 = (f64)v[1] * (f64)v[1] + (f64)v[2] * (f64)v[2];
    for (u32 i = 0; i < 8u; i++) sum += (f64)v[i] * 0.0; // NaN or infinity times 0 is NaN
    volume += (f64)v[0];
    hidden += (f64)EK_MAX(v[0] - 1.0f, 0.0f);
    kinetic += 0.5 * m * speed2;
    potential += m * (f64)s->gravity * (f64)(FL_H - k / FL_W);
    c->top_fill = EK_MAX(c->top_fill, v[0]);
    if (m >= 0.5) {
      c->top_speed = EK_MAX(c->top_speed, (f32)speed2);
      c->top_pressure = EK_MAX(c->top_pressure, ek_absf(v[3]));
    }
  }
  if (!(sum == 0.0)) c->broken = true;
  if (!c->samples++) c->first_volume = volume;
  c->last_volume = volume;
  c->end_hidden = hidden / EK_MAX(volume, 1.0);
  c->hidden = EK_MAX(c->hidden, c->end_hidden);
  if (r->input != INPUT_POUR && r->input != INPUT_PIPE) c->volume_drift = EK_MAX(c->volume_drift, (f64)ek_absf((f32)(volume - c->first_volume)));
  c->lost = EK_MAX(c->lost, q->body_lost);
  potential += q->body_energy;
  check_energy(c, r, at, kinetic + (gas ? 0.0 : potential), gas ? (f64)FL_N : volume, kinetic, s->gravity);
}

static void check_particles(demo_t *s, const f32 *f, u32 at, u32 alive) {
  check_t *c = s->check;
  const check_run_t *r = &check_runs[c->run];
  f64 kinetic = 0.0, potential = 0.0, elastic = 0.0, sum = 0.0;
  u32 lost = 0;
  for (u32 k = 0; k < alive; k++) {
    const f32 *v = f + (u64)k * 4u;
    f32 speed2 = v[2] * v[2] + v[3] * v[3];
    sum += ((f64)v[0] + (f64)v[1] + (f64)speed2) * 0.0;
    kinetic += 0.5 * (f64)speed2;
    potential += (f64)s->gravity * ((f64)FL_H - (f64)v[1]);
    c->top_speed = EK_MAX(c->top_speed, speed2);
    // The energy its squeezing holds (sph_density's, in no particular order): the pressures' integrals over density,
    // c²(ln(d/d0) + d0/d - 1), a tenth of it where the water is stretched, and the same of the near density past its rest.
    const f32 *aux = f + ((u64)2u * FL_PARTICLES + k) * 4u;
    f32 d = EK_MAX(aux[0], 1e-6f) / EK_MAX(s->rest, 1e-6f);
    elastic += (f64)(s->sound * s->sound * (0.6931472f * ek_log2f(d) + 1.0f / d - 1.0f) * (d < 1.0f ? 0.1f : 1.0f));
    f32 n = EK_MAX(aux[1] / EK_MAX(s->near_rest, 1e-6f), 1.0f);
    elastic += (f64)(s->near_sound * s->near_sound * (0.6931472f * ek_log2f(n) + 1.0f / n - 1.0f));
    bool in = v[0] >= 0.0f && v[1] >= 0.0f && v[0] < (f32)FL_W && v[1] < (f32)FL_H;
    u8 kind = in ? s->kinds[(u32)v[1] * FL_W + (u32)v[0]] : (u8)CELL_ROCK;
    lost += kind != CELL_AIR && kind != CELL_SKY ? 1u : 0u;
  }
  if (!(sum == 0.0)) c->broken = true;
  c->samples++;
  if (at > r->input_frames + 4u) c->lost = EK_MAX(c->lost, lost);
  check_energy(c, r, at, kinetic + potential + elastic, (f64)alive, kinetic, s->gravity);
}

static void check_finish(demo_t *s) {
  check_t *c = s->check;
  const check_run_t *r = &check_runs[c->run];
  f32 end = c->end_count ? (f32)(c->end_sum / (f64)c->end_count) : 0.0f;
  bool gas = s->substance == SUBSTANCE_GAS, sph = s->method == METHOD_SPH && !gas;
  f64 drift = c->volume_drift / EK_MAX(c->first_volume, 1.0);
  const char *why = "";
  if (c->samples < 20u) why = "  <- no readbacks";
  else if (c->broken) why = "  <- not finite";
  else if (!gas && !sph && drift > 2e-4) why = "  <- volume lost or made";
  else if (c->lost) why = "  <- particles or bodies in rock";
  // With bodies a little comes back: their forces are two frames old, and water they cover is moved, not pushed.
  else if (!gas && c->rise > (s->body_count ? 2.0 : 1.0)) why = "  <- energy from nowhere";
  else if (!gas && !sph && c->hidden > 0.02) why = "  <- cells overfilled";
  else if (r->still && c->still_speed > 3.0f) why = "  <- still water moves";
  bool bad = why[0] != 0;
  c->failed |= bad;
  c->failures += bad ? 1u : 0u;
  FL_SAY(bad, "{}: volume drift {:.5}, energy rise {:.2} cells, fullest {:.2} (hidden {:.4} end {:.4}), fastest {:.0}, pressure {:.0}, rms speed most {:.1} end {:.1}, lost {}{}",
         sp_fmt_cstr(r->name), sp_fmt_float(drift), sp_fmt_float(c->rise), sp_fmt_float((f64)c->top_fill),
         sp_fmt_float(c->hidden), sp_fmt_float(c->end_hidden),
         sp_fmt_float((f64)ek_sqrtf(c->top_speed)), sp_fmt_float((f64)c->top_pressure), sp_fmt_float((f64)c->still_speed),
         sp_fmt_float((f64)end), sp_fmt_uint(c->lost), sp_fmt_cstr(why));
}

// Before the frame's simulation: the run's settings on its first frame. False once every run is over.
static bool check_begin(ek_t *e, demo_t *s) {
  check_t *c = s->check;
  const u32 count = sizeof(check_runs) / sizeof(check_runs[0]);
  while (c->run < count && !check_wanted(c, &check_runs[c->run])) c->run++;
  if (c->run >= count) {
    FL_SAY(c->failed, "{} ({} runs went wrong)", sp_fmt_cstr(c->failed ? "FAILED" : "done"), sp_fmt_uint(c->failures));
    ek_quit(e);
    return false;
  }
  if (!c->started) check_start(s, &check_runs[c->run]);
  return true;
}

// After the frame's simulation: what came back, and the next thing to read.
static void check_end(ek_t *e, demo_t *s) {
  check_t *c = s->check;
  const check_run_t *r = &check_runs[c->run];
  bool waiting = false;
  for (u32 k = 0; k < CHECK_READS; k++) {
    check_read_t *q = &c->reads[k];
    if (!q->rb.v) continue;
    ek_request_status_t status = ek_readback_status(e, q->rb);
    if (status == EK_REQUEST_PENDING) {
      waiting = true;
      continue;
    }
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = {0};
    if (ek_readback_take_bytes(e, q->rb, t.arena, &bytes)) {
      if (q->particles) check_particles(s, (const f32 *)(const void *)bytes.data, q->at, q->alive);
      else check_grid(s, (const f32 *)(const void *)bytes.data, q);
    }
    ek_temp_end(t);
    *q = (check_read_t){0};
  }
  c->frame++;
  if (c->frame >= r->frames) {
    if (waiting) return;
    check_finish(s);
    c->run++;
    c->started = false;
    return;
  }
  if (c->frame < 3u || c->frame % 3u) return;
  for (u32 k = 0; k < CHECK_READS; k++) {
    check_read_t *q = &c->reads[k];
    if (q->rb.v) continue;
    q->particles = s->method == METHOD_SPH && s->substance == SUBSTANCE_WATER;
    q->alive = s->alive;
    q->at = c->frame;
    if (s->world) check_bodies(s, q);
    q->rb = q->particles ? ek_buffer_read(e, s->parts_buf, 0, (u64)FL_PARTICLES * 3u * 16u) : ek_buffer_read(e, s->field_buf, 0, (u64)FL_N * 32u);
    break;
  }
}
