// Continuous / Wave Drop and Rough Wave Drop (shared_wave_drop.c): a grid of 1024 small bodies dropped on a wave
// chain until they sleep. Auto Generate repeats with new seeds, 20 steps a frame, and stops on a tunnel or a pile that
// stays awake. Box2D seeds a generation from its clock; ek from the run number, so runs repeat (Seed replays one).

typedef struct {
  wave_drop_settings_t settings;
  wave_drop_depth_t depth;
  ek_phys2d_body_h ground;
  ek_phys2d_body_h bodies[WAVE_DROP_BODY_COUNT];
  u32 seed;
  s32 run_count, step_count;
  bool failure, auto_generate;
  s32 replay_seed; // non-zero: the seed of every generation
} wave_drop_t;

static void wave_drop_ground(demo_ctx_t *c, wave_drop_t *s) {
  if (s->ground.v != 0u) ek_phys2d_body_destroy(c->world, s->ground);
  s->ground = wave_drop_create_ground(c->world, s->settings);
}

static void wave_drop_generate(demo_ctx_t *c, wave_drop_t *s) {
  for (u32 i = 0u; i < WAVE_DROP_BODY_COUNT; ++i) {
    if (s->bodies[i].v == 0u) continue;
    ek_phys2d_body_destroy(c->world, s->bodies[i]);
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
  }
  s->seed = s->replay_seed != 0 ? (u32)s->replay_seed : wave_drop_seed(DEMO_RAND_SEED, s->run_count);
  s->run_count += 1;
  s->step_count = 0;
  s->failure = false;
  wave_drop_create_bodies(c->world, s->settings, s->seed, -1, s->bodies);
  wave_drop_depth_reset(&s->depth, s->settings);
}

static void wave_drop_create_pro(demo_ctx_t *c, bool rough) {
  wave_drop_t *s = DEMO_STATE(wave_drop_t, c);
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
    c->camera_zoom = rough ? 12.0f : 22.0f;
  }
  s->settings = wave_drop_default_settings();
  s->settings.rough = rough;
  s->settings.amplitude = wave_drop_default_amplitude(rough);
  s->ground = EK_PHYS2D_NULL_BODY;
  wave_drop_ground(c, s);
  for (u32 i = 0u; i < WAVE_DROP_BODY_COUNT; ++i) s->bodies[i] = EK_PHYS2D_NULL_BODY;
  s->run_count = 0;
  s->failure = false;
  s->auto_generate = false;
  wave_drop_generate(c, s);
}
static void wave_drop_create(demo_ctx_t *c) { wave_drop_create_pro(c, false); }
static void rough_wave_drop_create(demo_ctx_t *c) { wave_drop_create_pro(c, true); }

enum { WAVE_DROP_P_TYPE, WAVE_DROP_P_ROUGH, WAVE_DROP_P_AMPLITUDE, WAVE_DROP_P_ROUGH_AMPLITUDE, WAVE_DROP_P_COLLIDE, WAVE_DROP_P_SEED,
       WAVE_DROP_P_GENERATE, WAVE_DROP_P_AUTO, WAVE_DROP_P_STOP_AUTO };

static void wave_drop_changed(demo_ctx_t *c, u32 param) {
  wave_drop_t *s = DEMO_STATE(wave_drop_t, c);
  switch (param) {
  case WAVE_DROP_P_ROUGH:
    s->settings.amplitude = wave_drop_default_amplitude(s->settings.rough);
    wave_drop_ground(c, s);
    wave_drop_generate(c, s);
    break;
  case WAVE_DROP_P_AMPLITUDE:
  case WAVE_DROP_P_ROUGH_AMPLITUDE:
    wave_drop_ground(c, s);
    wave_drop_generate(c, s);
    break;
  case WAVE_DROP_P_SEED: break;
  case WAVE_DROP_P_AUTO:
  case WAVE_DROP_P_STOP_AUTO:
    s->auto_generate = !s->auto_generate;
    s->step_count = 0;
    break;
  default: wave_drop_generate(c, s); break; // type, collide, generate
  }
}

static bool wave_drop_visible(const demo_ctx_t *c, u32 param) {
  const wave_drop_t *s = (const wave_drop_t *)c->state;
  if (param == WAVE_DROP_P_AMPLITUDE) return !s->settings.rough; // one slider, its range 1 or 0.05
  if (param == WAVE_DROP_P_ROUGH_AMPLITUDE) return s->settings.rough;
  if (param == WAVE_DROP_P_AUTO) return !s->auto_generate; // one button, named by its state
  if (param == WAVE_DROP_P_STOP_AUTO) return s->auto_generate;
  return true;
}

static void wave_drop_step(demo_ctx_t *c) {
  wave_drop_t *s = DEMO_STATE(wave_drop_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  if (c->time_step > 0.0f) {
    s->step_count += 1;
    wave_drop_depth_update(w, &s->depth);
  }

  { // the grid indices of the body under the mouse
    f32 best_distance = 0.25f;
    s32 best_index = -1;
    for (s32 i = 0; i < WAVE_DROP_BODY_COUNT; ++i) {
      if (s->bodies[i].v == 0u) continue;
      ek_vec2_t p = ek_phys2d_body_get_position(w, s->bodies[i]);
      f32 distance = ek_vec2_length(ek_vec2_sub(p, c->mouse_point));
      if (distance < best_distance) {
        best_distance = distance;
        best_index = i;
      }
    }
    if (best_index >= 0) {
      demo_text(c, "indices: ({}, {})", sp_fmt_int(best_index / WAVE_DROP_GRID_COUNT), sp_fmt_int(best_index % WAVE_DROP_GRID_COUNT));
    }
  }
  demo_text(c, "run {} seed {}", sp_fmt_int(s->run_count), sp_fmt_uint(s->seed));
  if (s->depth.max_index >= 0) {
    s32 index = s->depth.max_index;
    demo_text(c, "deepest: ({}, {}) {} slop at step {}", sp_fmt_int(index / WAVE_DROP_GRID_COUNT), sp_fmt_int(index % WAVE_DROP_GRID_COUNT),
              sp_fmt_str(demo_f(c, s->depth.max_depth / DEMO_LINEAR_SLOP, 1)), sp_fmt_int(s->depth.max_step));
  }
  if (s->failure) demo_text(c, "FAILED, see the log");

  f32 tunnel_height = wave_drop_tunnel_height();
  for (s32 i = 0; i < WAVE_DROP_BODY_COUNT && !s->failure; ++i) {
    if (s->bodies[i].v == 0u) continue;
    ek_vec2_t center = ek_phys2d_body_get_world_center(w, s->bodies[i]);
    if (center.y < tunnel_height) {
      EK_LOG(EK_LOG_WARN, "wave_drop", "tunnel: seed {} body ({}, {}) at ({}, {})", sp_fmt_uint(s->seed), sp_fmt_int(i / WAVE_DROP_GRID_COUNT),
             sp_fmt_int(i % WAVE_DROP_GRID_COUNT), sp_fmt_float(center.x), sp_fmt_float(center.y));
      c->pause = true;
      s->failure = true;
      s->auto_generate = false;
    }
  }

  if (s->auto_generate) {
    if (ek_phys2d_world_body_events(w).move_count == 0u) wave_drop_generate(c, s);
    if (c->time_step > 0.0f) { // many steps
      const s32 n = 20;
      for (s32 i = 0; i < n; ++i) {
        ek_phys2d_world_step(w, c->time_step, (u32)c->sub_steps);
        wave_drop_depth_update(w, &s->depth);
      }
      s->step_count += n;
    }
    if (s->step_count > wave_drop_step_limit(s->settings.shape)) {
      EK_LOG(EK_LOG_WARN, "wave_drop", "awake: seed {}", sp_fmt_uint(s->seed));
      c->pause = true;
      s->failure = true;
      s->auto_generate = false;
    }
  }
}

static const demo_param_t WAVE_DROP_PARAMS[] = {
  DEMO_PARAM_CHOICE(wave_drop_t, settings.shape, "Type", WAVE_DROP_SHAPE_NAMES),
  DEMO_PARAM_BOOL(wave_drop_t, settings.rough, "Rough"),
  DEMO_PARAM_F32(wave_drop_t, settings.amplitude, "Amplitude", 0.0f, 1.0f),
  DEMO_PARAM_F32(wave_drop_t, settings.amplitude, "Amplitude", 0.0f, 0.05f),
  DEMO_PARAM_BOOL(wave_drop_t, settings.collide, "Collide"),
  DEMO_PARAM_S32(wave_drop_t, replay_seed, "Seed", 0.0f, 100000.0f),
  DEMO_PARAM_BUTTON("Generate"),
  DEMO_PARAM_BUTTON("Auto Generate"),
  DEMO_PARAM_BUTTON("Stop Auto Generate"),
};

static const demo_def_t DEMO_WAVE_DROP = {
  .category = "Continuous", .name = "Wave Drop",
  .help = "1024 small bodies dropped on a wave chain until they sleep; Auto Generate repeats and stops on a tunnel.",
  .state_size = sizeof(wave_drop_t), .params = DEMO_PARAMS(WAVE_DROP_PARAMS), .create = wave_drop_create,
  .step = wave_drop_step, .changed = wave_drop_changed, .visible = wave_drop_visible,
};
static const demo_def_t DEMO_ROUGH_WAVE_DROP = {
  .category = "Continuous", .name = "Rough Wave Drop",
  .help = "Wave Drop on bumps smaller than the bodies: each touches many chain segments with different normals.",
  .state_size = sizeof(wave_drop_t), .params = DEMO_PARAMS(WAVE_DROP_PARAMS), .create = rough_wave_drop_create,
  .step = wave_drop_step, .changed = wave_drop_changed, .visible = wave_drop_visible,
};
