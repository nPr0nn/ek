// Determinism: Falling Hinges (Box2D's cross-platform determinism test: once every body sleeps, the sleep step and a
// hash of the transforms; continuous collision, joint limits through atan2, rotations through sin and cos) and
// Rollback (the same run with a snapshot every 20 steps; rolling back to one and simulating again must reach the same
// step and hash). ek's snapshots copy the world's arena (ek_arena_snapshot), so Rollback's world is made small.

#define FALLING_HINGES_COLUMNS 4
#define FALLING_HINGES_ROWS 20
#define FALLING_HINGES_COUNT (FALLING_HINGES_COLUMNS * FALLING_HINGES_ROWS)

typedef struct {
  ek_phys2d_body_h bodies[FALLING_HINGES_COUNT];
  s32 step_count, sleep_step;
  u32 hash;
} falling_hinges_data_t;

static void falling_hinges_build(demo_ctx_t *c, falling_hinges_data_t *d) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t ground_box = ek_phys2d_poly_box(40.0f, 1.0f);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &ground_box);
  const f32 h = 0.25f;
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(h);
  ek_phys2d_revolute_joint_desc_t jd = {
    .base = {
      .local_frame_a = { .p = { -h, h } },
      .local_frame_b = { .p = { -h, -h } },
      .constraint_hertz = 60.0f,
      .draw_scale = 0.5f,
    },
    .enable_limit = true,
    .lower_angle = -0.1f * EK_PI,
    .upper_angle = 0.2f * EK_PI,
    .enable_spring = true,
    .hertz = 1.0f,
    .damping_ratio = 1.0f,
    .enable_motor = true,
    .max_motor_torque = 0.25f,
  };
  u32 index = 0u;
  const f32 offset = 0.4f * h, dx = 10.0f * h;
  f32 x_base = -0.5f * dx * ((f32)FALLING_HINGES_COLUMNS - 1.0f);
  for (s32 j = 0; j < FALLING_HINGES_COLUMNS; ++j) {
    f32 x = x_base + (f32)j * dx;
    ek_phys2d_body_h prev = EK_PHYS2D_NULL_BODY;
    for (s32 i = 0; i < FALLING_HINGES_ROWS; ++i) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC,
        .position = { x + offset * (f32)i, h + 2.0f * h * (f32)i },
        .rotation = ek_phys2d_rot_make((i & 1) == 0 ? -0.1f : 0.1f), // the deterministic cosine and sine
      });
      if ((i & 1) == 0) {
        prev = body;
      } else {
        jd.base.body_a = prev;
        jd.base.body_b = body;
        ek_phys2d_joint_h joint = ek_phys2d_joint_create_revolute(w, &jd);
        // Box2D's joint keeps a damping ratio of 0; ek's description reads 0 as the default
        ek_phys2d_joint_set_constraint_tuning(w, joint, 60.0f, 0.0f);
        prev = EK_PHYS2D_NULL_BODY;
      }
      ek_phys2d_shape_create_polygon(w, body, NULL, &box);
      d->bodies[index++] = body;
    }
  }
  d->step_count = 0;
  d->sleep_step = -1;
  d->hash = 0u;
}

// Box2D's b2Hash (djb2 over bytes).
static u32 falling_hinges_hash(u32 hash, const u8 *data, u32 count) {
  for (u32 i = 0u; i < count; ++i) hash = (hash << 5) + hash + data[i];
  return hash;
}

// True once every body sleeps (the hash is taken then).
static bool falling_hinges_update(demo_ctx_t *c, falling_hinges_data_t *d) {
  if (d->hash == 0u && ek_phys2d_world_body_events(c->world).move_count == 0u) {
    EK_ASSERT(ek_phys2d_world_get_awake_body_count(c->world) == 0u);
    d->hash = 5381u;
    for (u32 i = 0u; i < FALLING_HINGES_COUNT; ++i) {
      ek_phys2d_transform_t xf = ek_phys2d_body_get_transform(c->world, d->bodies[i]);
      d->hash = falling_hinges_hash(d->hash, (const u8 *)&xf, (u32)sizeof(xf));
    }
    d->sleep_step = d->step_count;
  }
  d->step_count += 1;
  return d->hash != 0u;
}

// "0x%08X"
static sp_str_t falling_hinges_hex(demo_ctx_t *c, u32 v) {
  c8 *out = demo_number_buffer(c);
  out[0] = '0';
  out[1] = 'x';
  for (u32 i = 0u; i < 8u; ++i) out[2u + i] = "0123456789ABCDEF"[(v >> (28u - 4u * i)) & 15u];
  return (sp_str_t){ out, 10u };
}

static bool falling_hinges_overlap(ek_phys2d_shape_h shape, void *ctx) {
  (void)shape;
  (void)ctx;
  return true;
}
static f32 falling_hinges_cast(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  (void)shape;
  (void)point;
  (void)normal;
  (void)fraction;
  (void)ctx;
  return 1.0f;
}

typedef struct {
  falling_hinges_data_t data;
  bool done;
} falling_hinges_t;

static void falling_hinges_create(demo_ctx_t *c) {
  falling_hinges_t *s = DEMO_STATE(falling_hinges_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 7.5f };
  c->camera_zoom = 10.0f;
  falling_hinges_build(c, &s->data);
  s->done = false;
}

static void falling_hinges_step(demo_ctx_t *c) {
  falling_hinges_t *s = DEMO_STATE(falling_hinges_t, c);
  demo_world_step(c);
  if (!c->pause && !s->done) {
    s->done = falling_hinges_update(c, &s->data);
    // Queries exercise the trees the same way on every platform
    ek_phys_query_filter_t filter = ek_phys_query_filter_default();
    ek_phys2d_world_overlap_aabb(c->world, (ek_phys2d_aabb_t){ { 5.0f, 1.0f }, { 7.0f, 2.5f } }, filter, falling_hinges_overlap, NULL);
    if (c->step_count == 30u) ek_phys2d_world_cast_ray_closest(c->world, (ek_vec2_t){ 0.0f, 12.0f }, (ek_vec2_t){ 0.0f, -14.0f }, filter);
    if (c->step_count < 5u || 100u < c->step_count) {
      ek_phys2d_world_cast_ray(c->world, (ek_vec2_t){ -10.0f, 2.0f }, (ek_vec2_t){ 20.0f, 0.0f }, filter, falling_hinges_cast, NULL);
    }
    if (s->done) {
      EK_LOG(EK_LOG_INFO, "determinism", "sleep step = {}, hash = {}", sp_fmt_int(s->data.sleep_step), sp_fmt_str(falling_hinges_hex(c, s->data.hash)));
    }
  } else {
    demo_text(c, "sleep step = {}, hash = {}", sp_fmt_int(s->data.sleep_step), sp_fmt_str(falling_hinges_hex(c, s->data.hash)));
  }
}

// ---------------------------------------------------------------------------

#define ROLLBACK_INTERVAL 20u
#define ROLLBACK_MAX_SNAPSHOTS 64u

typedef struct {
  u64 pos, len;
  u8 *bytes;
  s32 step;
} rollback_snapshot_t;

typedef enum { ROLLBACK_RUNNING, ROLLBACK_MATCH, ROLLBACK_MISMATCH } rollback_result_t;

typedef struct {
  falling_hinges_data_t data;
  rollback_snapshot_t snapshots[ROLLBACK_MAX_SNAPSHOTS];
  u32 snapshot_count;
  s32 reference_sleep_step;
  u32 reference_hash;
  s32 selected, pick; // pick: the list's choice (one past the last snapshot keeps the selection)
  s32 rollback_step;
  rollback_result_t result;
  bool done;
} rollback_t;

static void rollback_capture(demo_ctx_t *c, rollback_t *s) {
  if (s->snapshot_count >= ROLLBACK_MAX_SNAPSHOTS) return;
  rollback_snapshot_t *snap = &s->snapshots[s->snapshot_count];
  // Arenas that grow in blocks (the web's) can't be copied: no snapshot then
  if (!ek_arena_snapshot(c->world_arena, c->arena, &snap->pos, &snap->bytes, &snap->len)) return;
  snap->step = (s32)c->step_count;
  s->snapshot_count += 1u;
}

static void rollback_roll_back(demo_ctx_t *c, rollback_t *s, u32 index) {
  if (index >= s->snapshot_count) return;
  const rollback_snapshot_t *snap = &s->snapshots[index];
  if (!ek_arena_restore(c->world_arena, snap->pos, snap->bytes, snap->len)) return;
  // The mouse's body and joint are gone, or are other ones now
  c->mouse_body = (ek_phys2d_body_h){ 0 };
  c->mouse_joint = (ek_phys2d_joint_h){ 0 };
  s->data.step_count = snap->step;
  s->data.sleep_step = -1;
  s->data.hash = 0u;
  s->rollback_step = snap->step;
  s->result = ROLLBACK_RUNNING;
  s->done = false;
}

static void rollback_create(demo_ctx_t *c) {
  rollback_t *s = DEMO_STATE(rollback_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 7.5f };
  c->camera_zoom = 10.0f;
  falling_hinges_build(c, &s->data);
  s->reference_sleep_step = 0;
  s->reference_hash = 0u;
  s->selected = 0;
  s->pick = 0;
  s->rollback_step = -1;
  s->result = ROLLBACK_RUNNING;
  s->done = false;
  s->snapshot_count = 0u;
  rollback_capture(c, s);
}

enum { ROLLBACK_P_SNAPSHOT, ROLLBACK_P_ROLL_BACK };

static void rollback_changed(demo_ctx_t *c, u32 param) {
  rollback_t *s = DEMO_STATE(rollback_t, c);
  if (param == ROLLBACK_P_SNAPSHOT) {
    if (s->pick >= 0 && (u32)s->pick < s->snapshot_count) s->selected = s->pick;
    s->pick = s->selected;
  } else {
    rollback_roll_back(c, s, (u32)s->selected);
  }
}

// Box2D shows the list and the button once the reference run is over.
static bool rollback_visible(const demo_ctx_t *c, u32 param) {
  (void)param;
  return ((const rollback_t *)c->state)->reference_hash != 0u;
}

static void rollback_step(demo_ctx_t *c) {
  rollback_t *s = DEMO_STATE(rollback_t, c);
  demo_world_step(c);
  if (!c->pause && !s->done) {
    // Only the reference run lays down snapshots: a rollback steps through the same ones again
    if (s->reference_hash == 0u && c->step_count % ROLLBACK_INTERVAL == 0u) rollback_capture(c, s);
    s->done = falling_hinges_update(c, &s->data);
    if (s->done) {
      if (s->reference_hash == 0u) {
        s->reference_sleep_step = s->data.sleep_step;
        s->reference_hash = s->data.hash;
      }
      s->result = s->data.sleep_step == s->reference_sleep_step && s->data.hash == s->reference_hash ? ROLLBACK_MATCH : ROLLBACK_MISMATCH;
      EK_LOG(EK_LOG_INFO, "determinism", "sleep step = {}, hash = {}{}", sp_fmt_int(s->data.sleep_step), sp_fmt_str(falling_hinges_hex(c, s->data.hash)),
             sp_fmt_cstr(s->result == ROLLBACK_MATCH ? "" : " MISMATCH"));
    }
  }
  if (s->reference_hash == 0u) {
    demo_text(c, "reference run");
  } else if (s->result == ROLLBACK_RUNNING) {
    demo_text(c, "rolled back to step {}", sp_fmt_int(s->rollback_step));
  } else {
    demo_text(c, "sleep step = {}, hash = {}{}", sp_fmt_int(s->data.sleep_step), sp_fmt_str(falling_hinges_hex(c, s->data.hash)),
              sp_fmt_cstr(s->result == ROLLBACK_MATCH ? "" : " MISMATCH"));
  }
}

static const demo_param_t ROLLBACK_PARAMS[] = {
  DEMO_PARAM_S32(rollback_t, pick, "##snapshots", 0.0f, (f32)(ROLLBACK_MAX_SNAPSHOTS - 1u)),
  DEMO_PARAM_BUTTON("Roll Back"),
};

static const demo_def_t DEMO_FALLING_HINGES = {
  .category = "Determinism", .name = "Falling Hinges", .help = "Hinged boxes fall until they sleep; then the sleep step and the transforms' hash.",
  .state_size = sizeof(falling_hinges_t), .create = falling_hinges_create, .step = falling_hinges_step,
};
static const demo_def_t DEMO_ROLLBACK = {
  .category = "Determinism", .name = "Rollback",
  .help = "Falling Hinges with a snapshot every 20 steps: roll back to one, and the run must end the same.",
  .state_size = sizeof(rollback_t),
  .world = { .max_bodies = 256u, .max_shapes = 256u, .max_contacts = 2048u, .max_joints = 128u, .max_islands = 256u, .max_chains = 4u, .max_sensors = 4u },
  .params = DEMO_PARAMS(ROLLBACK_PARAMS), .create = rollback_create, .step = rollback_step, .changed = rollback_changed,
  .visible = rollback_visible,
};
