// Benchmark: Box2D's benchmark samples, most over shared_benchmarks.c's scenes. Sizes are Box2D's debug ones in dev
// builds (EK_DEV) and its release ones otherwise: run `./build run -release 29_physics_2d` to time them. Times
// come from the world's clock (ek_phys2d_world_clock_ns: 0 where the window doesn't time the world).

static inline f32 bench_ms_since(const demo_ctx_t *c, u64 start) { return (f32)((f64)(ek_phys2d_world_clock_ns(c->world) - start) * 1.0e-6); }

// ---------------------------------------------------------------------------
// Barrel: a tile bin filled with circles, capsules, a mix, two-triangle compounds or ragdolls

enum { BARREL_CIRCLE, BARREL_CAPSULE, BARREL_MIX, BARREL_COMPOUND, BARREL_HUMAN };
#define BARREL_MAX_COLUMNS 26
#define BARREL_MAX_ROWS 150

typedef struct {
  ek_phys2d_body_h bodies[BARREL_MAX_ROWS * BARREL_MAX_COLUMNS];
  human_t humans[BARREL_MAX_ROWS * BARREL_MAX_COLUMNS];
  s32 column_count, row_count, shape_type;
} barrel_t;

static void barrel_scene(demo_ctx_t *c, barrel_t *s) {
  ek_phys2d_world_t *w = c->world;
  c->seed = 42u;
  for (u32 i = 0u; i < BARREL_MAX_ROWS * BARREL_MAX_COLUMNS; ++i) {
    if (s->bodies[i].v != 0u) {
      ek_phys2d_body_destroy(w, s->bodies[i]);
      s->bodies[i] = (ek_phys2d_body_h){ 0 };
    }
    if (s->humans[i].is_spawned) human_destroy(&s->humans[i], w);
  }
  s->column_count = BENCHMARK_DEBUG ? 10 : BARREL_MAX_COLUMNS;
  s->row_count = BENCHMARK_DEBUG ? 40 : BARREL_MAX_ROWS;
  if (s->shape_type == BARREL_COMPOUND) {
    if (!BENCHMARK_DEBUG) s->column_count = 20;
  } else if (s->shape_type == BARREL_HUMAN) {
    if (BENCHMARK_DEBUG) {
      s->row_count = 5;
      s->column_count = 10;
    } else {
      s->row_count = 30;
    }
  }
  const f32 rad = 0.5f;
  f32 shift = 1.15f;
  f32 centerx = shift * (f32)s->column_count / 2.0f;
  f32 centery = shift / 2.0f;
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  if (s->shape_type == BARREL_MIX) bd.angular_damping = 0.3f; // Box2D: until rolling resistance
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material = { .friction = 0.5f } };
  ek_phys2d_capsule_t capsule = { { 0.0f, -0.25f }, { 0.0f, 0.25f }, rad };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, rad };
  ek_phys2d_polygon_t left, right;
  bench_compound_halves(&left, &right);
  f32 side = -0.1f, extray = 0.5f;
  if (s->shape_type == BARREL_COMPOUND) {
    extray = 0.25f;
    side = 0.25f;
    shift = 2.0f;
    centerx = shift * (f32)s->column_count / 2.0f - 1.0f;
  } else if (s->shape_type == BARREL_HUMAN) {
    extray = 0.5f;
    side = 0.55f;
    shift = 2.5f;
    centerx = shift * (f32)s->column_count / 2.0f;
  }
  s32 index = 0;
  f32 y_start = s->shape_type == BARREL_HUMAN ? 2.0f : 100.0f;
  for (s32 i = 0; i < s->column_count; ++i) {
    f32 x = (f32)i * shift - centerx;
    for (s32 j = 0; j < s->row_count; ++j) {
      f32 y = (f32)j * (shift + extray) + centery + y_start;
      bd.position = (ek_vec2_t){ x + side, y };
      side = -side;
      if (s->shape_type == BARREL_CIRCLE) {
        s->bodies[index] = ek_phys2d_body_create(w, &bd);
        circle.radius = demo_random_float_range(c, 0.25f, 0.75f);
        sd.material.rolling_resistance = 0.2f;
        ek_phys2d_shape_create_circle(w, s->bodies[index], &sd, &circle);
      } else if (s->shape_type == BARREL_CAPSULE) {
        s->bodies[index] = ek_phys2d_body_create(w, &bd);
        capsule.radius = demo_random_float_range(c, 0.25f, 0.5f);
        f32 length = demo_random_float_range(c, 0.25f, 1.0f);
        capsule.center1 = (ek_vec2_t){ 0.0f, -0.5f * length };
        capsule.center2 = (ek_vec2_t){ 0.0f, 0.5f * length };
        sd.material.rolling_resistance = 0.2f;
        ek_phys2d_shape_create_capsule(w, s->bodies[index], &sd, &capsule);
      } else if (s->shape_type == BARREL_MIX) {
        s->bodies[index] = ek_phys2d_body_create(w, &bd);
        s32 mod = index % 3;
        if (mod == 0) {
          circle.radius = demo_random_float_range(c, 0.25f, 0.75f);
          ek_phys2d_shape_create_circle(w, s->bodies[index], &sd, &circle);
        } else if (mod == 1) {
          capsule.radius = demo_random_float_range(c, 0.25f, 0.5f);
          f32 length = demo_random_float_range(c, 0.25f, 1.0f);
          capsule.center1 = (ek_vec2_t){ 0.0f, -0.5f * length };
          capsule.center2 = (ek_vec2_t){ 0.0f, 0.5f * length };
          ek_phys2d_shape_create_capsule(w, s->bodies[index], &sd, &capsule);
        } else {
          f32 width = demo_random_float_range(c, 0.1f, 0.5f);
          f32 height = demo_random_float_range(c, 0.5f, 0.75f);
          ek_phys2d_polygon_t box = ek_phys2d_poly_box(width, height);
          f32 value = demo_random_float_range(c, -1.0f, 1.0f);
          box.radius = 0.25f * EK_MAX(0.0f, value);
          ek_phys2d_shape_create_polygon(w, s->bodies[index], &sd, &box);
        }
      } else if (s->shape_type == BARREL_COMPOUND) {
        s->bodies[index] = ek_phys2d_body_create(w, &bd);
        ek_phys2d_shape_create_polygon(w, s->bodies[index], &sd, &left);
        ek_phys2d_shape_create_polygon(w, s->bodies[index], &sd, &right);
      } else {
        human_create(&s->humans[index], w, bd.position, 3.5f, 0.05f, 5.0f, 0.5f, index + 1, NULL, false);
      }
      index += 1;
    }
  }
}

static void barrel_create(demo_ctx_t *c) {
  barrel_t *s = DEMO_STATE(barrel_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 8.0f, 53.0f };
  c->camera_zoom = 25.0f * 2.35f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    bench_tile_bin(w, ground, -40.0f, 81, 100);
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -800.0f, -80.0f }, { 800.0f, -80.0f } });
  }
  s->shape_type = BARREL_COMPOUND;
  barrel_scene(c, s);
}

static void barrel_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  barrel_scene(c, DEMO_STATE(barrel_t, c));
}

static const c8 *const BARREL_SHAPES[] = { "Circle", "Capsule", "Mix", "Compound", "Human" };
static const demo_param_t BARREL_PARAMS[] = {
  DEMO_PARAM_CHOICE(barrel_t, shape_type, "Shape", BARREL_SHAPES),
  DEMO_PARAM_BUTTON("Reset Scene"),
};

// Box2D v2.4's barrel benchmark, to compare: 26 columns of 130 boxes
static void barrel24_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 8.0f, 53.0f };
  c->camera_zoom = 25.0f * 2.35f;
  const f32 ground_size = 25.0f;
  {
    ek_phys2d_body_desc_t bd = { 0 };
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &bd);
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(ground_size, 1.2f);
    ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
    bd.rotation = ek_phys2d_rot_make(0.5f * EK_PI);
    bd.position = (ek_vec2_t){ ground_size, 2.0f * ground_size };
    ground = ek_phys2d_body_create(w, &bd);
    box = ek_phys2d_poly_box(2.0f * ground_size, 1.2f);
    ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
    bd.position = (ek_vec2_t){ -ground_size, 2.0f * ground_size };
    ground = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
  }
  const s32 num = 26;
  const f32 rad = 0.5f;
  f32 shift = rad * 2.0f;
  f32 centerx = shift * (f32)num / 2.0f;
  f32 centery = shift / 2.0f;
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material = { .friction = 0.5f } };
  ek_phys2d_polygon_t cuboid = ek_phys2d_poly_square(0.5f);
  s32 numj = 5 * num; // Box2D's 5 is for MSVC debug builds (_DEBUG)
  for (s32 i = 0; i < num; ++i) {
    f32 x = (f32)i * shift - centerx;
    for (s32 j = 0; j < numj; ++j) {
      f32 y = (f32)j * shift + centery + 2.0f;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, &sd, &cuboid);
    }
  }
}

// ---------------------------------------------------------------------------
// The shared scenes as they are

static void compounds_create(demo_ctx_t *c) {
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 50.0f };
    c->camera_zoom = 25.0f * 2.2f;
    c->enable_sleep = false;
  }
  bench_compounds(c->world);
}

static void tumbler_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 1.5f, 10.0f };
  c->camera_zoom = 15.0f;
  bench_tumbler(c->world);
}

static void washer_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 1.5f, 10.0f };
  c->camera_zoom = 20.0f;
  bench_washer(c->world);
}

static void washer_step(demo_ctx_t *c) {
  demo_world_step(c);
  demo_text(c, "hits = {}", sp_fmt_uint(ek_phys2d_world_contact_events(c->world).hit_count));
}

static void large_pyramid_create(demo_ctx_t *c) {
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 50.0f };
    c->camera_zoom = 25.0f * 2.2f;
    c->enable_sleep = false;
  }
  bench_large_pyramid(c->world);
}

// Box2D's m_stepWhilePaused = false: a paused frame doesn't step the world at all
static void large_pyramid_step(demo_ctx_t *c) {
  if (c->time_step > 0.0f) demo_world_step(c);
}

static void many_pyramids_create(demo_ctx_t *c) {
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 23.0f, 72.5f };
    c->camera_zoom = 165.0f;
    c->enable_sleep = false;
  }
  bench_many_pyramids(c->world);
}

static void joint_grid_create(demo_ctx_t *c) {
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 60.0f, -57.0f };
    c->camera_zoom = 25.0f * 2.5f;
    c->enable_sleep = false;
  }
  bench_joint_grid(c->world);
}

static void smash_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 60.0f, 6.0f };
  c->camera_zoom = 25.0f * 1.6f;
  bench_smash(c->world);
}

static void spinner_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 32.0f };
  c->camera_zoom = 42.0f;
  bench_spinner(c->world);
}

static void sleep_bench_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 20.0f };
  c->camera_zoom = 25.0f * 6.0f;
  bench_sleep(c->world, DEMO_STATE(sleep_data_t, c));
}

static void sleep_bench_step(demo_ctx_t *c) {
  if (c->time_step > 0.0f) bench_sleep_step(c->world, DEMO_STATE(sleep_data_t, c));
  demo_world_step(c);
}

static void rain_create(demo_ctx_t *c) {
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 110.0f };
    c->camera_zoom = 125.0f;
    c->enable_sleep = true;
  }
  bench_rain(c->world, DEMO_STATE(rain_data_t, c));
}

static void rain_step(demo_ctx_t *c) {
  if (c->time_step > 0.0f) bench_rain_step(c->world, DEMO_STATE(rain_data_t, c), c->step_count);
  demo_world_step(c);
}

typedef struct {
  ek_phys2d_body_h pusher;
} junkyard_t;

static void junkyard_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 8.0f, 25.0f };
  c->camera_zoom = 60.0f;
  DEMO_STATE(junkyard_t, c)->pusher = bench_junkyard(c->world);
}

static void junkyard_step(demo_ctx_t *c) {
  if (c->time_step > 0.0f) bench_junkyard_step(c->world, DEMO_STATE(junkyard_t, c)->pusher, c->step_count);
  demo_world_step(c);
}

// ---------------------------------------------------------------------------
// Many Tumblers: a grid of kinematic tumblers, each filled with capsules over time

#define MANY_TUMBLERS_MAX 32
#define MANY_TUMBLERS_BODIES_EACH (BENCHMARK_DEBUG ? 8 : 50)

typedef struct {
  ek_phys2d_body_h tumblers[MANY_TUMBLERS_MAX * MANY_TUMBLERS_MAX];
  ek_vec2_t positions[MANY_TUMBLERS_MAX * MANY_TUMBLERS_MAX];
  ek_phys2d_body_h bodies[MANY_TUMBLERS_MAX * MANY_TUMBLERS_MAX * 50];
  s32 row_count, column_count, tumbler_count, body_count, body_index;
  f32 angular_speed;
} many_tumblers_t;

static void many_tumblers_tumbler(demo_ctx_t *c, many_tumblers_t *s, ek_vec2_t position, s32 index) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_KINEMATIC, .position = position, .angular_velocity = (EK_PI / 180.0f) * s->angular_speed });
  s->tumblers[index] = body;
  ek_phys2d_shape_desc_t sd = { .density = 50.0f };
  ek_phys2d_polygon_t polygon = ek_phys2d_poly_offset_box(0.25f, 2.0f, (ek_vec2_t){ 2.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
  polygon = ek_phys2d_poly_offset_box(0.25f, 2.0f, (ek_vec2_t){ -2.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
  polygon = ek_phys2d_poly_offset_box(2.0f, 0.25f, (ek_vec2_t){ 0.0f, 2.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
  polygon = ek_phys2d_poly_offset_box(2.0f, 0.25f, (ek_vec2_t){ 0.0f, -2.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
}

static void many_tumblers_scene(demo_ctx_t *c, many_tumblers_t *s) {
  ek_phys2d_world_t *w = c->world;
  for (s32 i = 0; i < s->body_count; ++i) {
    if (s->bodies[i].v != 0u) ek_phys2d_body_destroy(w, s->bodies[i]);
  }
  for (s32 i = 0; i < s->tumbler_count; ++i) ek_phys2d_body_destroy(w, s->tumblers[i]);
  s->tumbler_count = s->row_count * s->column_count;
  s32 index = 0;
  f32 x = -4.0f * (f32)s->row_count;
  for (s32 i = 0; i < s->row_count; ++i) {
    f32 y = -4.0f * (f32)s->column_count;
    for (s32 j = 0; j < s->column_count; ++j) {
      s->positions[index] = (ek_vec2_t){ x, y };
      many_tumblers_tumbler(c, s, s->positions[index], index);
      ++index;
      y += 8.0f;
    }
    x += 8.0f;
  }
  s->body_count = MANY_TUMBLERS_BODIES_EACH * s->tumbler_count;
  EK_MEM_ZERO(s->bodies, sizeof s->bodies);
  s->body_index = 0;
}

static void many_tumblers_create(demo_ctx_t *c) {
  many_tumblers_t *s = DEMO_STATE(many_tumblers_t, c);
  c->camera_center = (ek_vec2_t){ 1.0f, -5.5f };
  c->camera_zoom = 25.0f * 3.4f;
  ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 }); // Box2D's ground, unused
  s->row_count = BENCHMARK_DEBUG ? 2 : 19;
  s->column_count = BENCHMARK_DEBUG ? 2 : 19;
  s->angular_speed = 25.0f;
  many_tumblers_scene(c, s);
}

enum { MANY_TUMBLERS_P_ROWS, MANY_TUMBLERS_P_COLUMNS, MANY_TUMBLERS_P_SPEED };

static void many_tumblers_changed(demo_ctx_t *c, u32 param) {
  many_tumblers_t *s = DEMO_STATE(many_tumblers_t, c);
  if (param != MANY_TUMBLERS_P_SPEED) {
    many_tumblers_scene(c, s);
    return;
  }
  for (s32 i = 0; i < s->tumbler_count; ++i) {
    ek_phys2d_body_set_angular_velocity(c->world, s->tumblers[i], (EK_PI / 180.0f) * s->angular_speed);
    ek_phys2d_body_set_awake(c->world, s->tumblers[i], true);
  }
}

static void many_tumblers_step(demo_ctx_t *c) {
  many_tumblers_t *s = DEMO_STATE(many_tumblers_t, c);
  demo_world_step(c);
  if (s->body_index < s->body_count && (c->step_count & 0x7u) == 0u) {
    ek_phys2d_capsule_t capsule = { { -0.1f, 0.0f }, { 0.1f, 0.0f }, 0.075f };
    for (s32 i = 0; i < s->tumbler_count; ++i) {
      EK_ASSERT(s->body_index < s->body_count);
      s->bodies[s->body_index] = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = s->positions[i] });
      ek_phys2d_shape_create_capsule(c->world, s->bodies[s->body_index], NULL, &capsule);
      s->body_index += 1;
    }
  }
}

static const demo_param_t MANY_TUMBLERS_PARAMS[] = {
  DEMO_PARAM_S32(many_tumblers_t, row_count, "Row Count", 1, MANY_TUMBLERS_MAX),
  DEMO_PARAM_S32(many_tumblers_t, column_count, "Column Count", 1, MANY_TUMBLERS_MAX),
  DEMO_PARAM_F32(many_tumblers_t, angular_speed, "Speed", 0.0f, 100.0f),
};

// ---------------------------------------------------------------------------
// CreateDestroy: a pyramid made and removed, a step each time, several times a frame

#define CREATE_DESTROY_MAX_BASE 100
#define CREATE_DESTROY_MAX_BODIES (CREATE_DESTROY_MAX_BASE * (CREATE_DESTROY_MAX_BASE + 1) / 2)

typedef struct {
  ek_phys2d_body_h bodies[CREATE_DESTROY_MAX_BODIES];
  f32 create_time, destroy_time;
  s32 body_count, base_count, iterations;
} create_destroy_t;

static void create_destroy_create(demo_ctx_t *c) {
  create_destroy_t *s = DEMO_STATE(create_destroy_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 50.0f };
  c->camera_zoom = 25.0f * 2.2f;
  const f32 ground_size = 100.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(ground_size, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  s->base_count = BENCHMARK_DEBUG ? 40 : 100;
  s->iterations = BENCHMARK_DEBUG ? 1 : 10;
}

static void create_destroy_scene(demo_ctx_t *c, create_destroy_t *s) {
  ek_phys2d_world_t *w = c->world;
  u64 ticks = ek_phys2d_world_clock_ns(w);
  for (u32 i = 0u; i < CREATE_DESTROY_MAX_BODIES; ++i) {
    if (s->bodies[i].v == 0u) continue;
    ek_phys2d_body_destroy(w, s->bodies[i]);
    s->bodies[i] = (ek_phys2d_body_h){ 0 };
  }
  s->destroy_time += bench_ms_since(c, ticks);
  ticks = ek_phys2d_world_clock_ns(w);
  s32 count = s->base_count;
  const f32 rad = 0.5f;
  f32 shift = rad * 2.0f;
  f32 centerx = shift * (f32)count / 2.0f;
  f32 centery = shift / 2.0f + 1.0f;
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material = { .friction = 0.5f } };
  const f32 h = 0.5f;
  ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(h, h, 0.0f);
  s32 index = 0;
  for (s32 i = 0; i < count; ++i) {
    f32 y = (f32)i * shift + centery;
    for (s32 j = i; j < count; ++j) {
      f32 x = 0.5f * (f32)i * shift + (f32)(j - i) * shift - centerx;
      EK_ASSERT(index < CREATE_DESTROY_MAX_BODIES);
      s->bodies[index] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, s->bodies[index], &sd, &box);
      index += 1;
    }
  }
  s->create_time += bench_ms_since(c, ticks);
  s->body_count = index;
  ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
}

static void create_destroy_step(demo_ctx_t *c) {
  create_destroy_t *s = DEMO_STATE(create_destroy_t, c);
  s->create_time = 0.0f;
  s->destroy_time = 0.0f;
  for (s32 i = 0; i < s->iterations; ++i) create_destroy_scene(c, s);
  demo_text(c, "total: create = {} ms, destroy = {} ms", sp_fmt_str(demo_g(c, s->create_time)), sp_fmt_str(demo_g(c, s->destroy_time)));
  f32 create_per_body = 1000.0f * s->create_time / (f32)s->iterations / (f32)s->body_count;
  f32 destroy_per_body = 1000.0f * s->destroy_time / (f32)s->iterations / (f32)s->body_count;
  demo_text(c, "body: create = {} us, destroy = {} us", sp_fmt_str(demo_g(c, create_per_body)), sp_fmt_str(demo_g(c, destroy_per_body)));
  demo_world_step(c);
}

// ---------------------------------------------------------------------------
// Large Compounds (static triangles of tiles, falling bodies of hundreds of tiles each) and Kinematic (one
// spinning body of thousands of tiles): mass is computed once, after all the shapes

static void large_compounds_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 18.0f, 115.0f };
  c->camera_zoom = 25.0f * 5.5f;
  const f32 grid = 1.0f;
  s32 height = BENCHMARK_DEBUG ? 100 : 200, width = height;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    for (s32 side = 0; side < 2; ++side) {
      for (s32 i = 0; i < height; ++i) {
        f32 y = grid * (f32)i;
        for (s32 j = i; j < width; ++j) {
          f32 x = (side == 0 ? grid : -grid) * (f32)j;
          ek_phys2d_polygon_t square = ek_phys2d_poly_offset_box(0.5f * grid, 0.5f * grid, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
          ek_phys2d_shape_create_polygon(w, ground, NULL, &square);
        }
      }
    }
  }
  s32 span = BENCHMARK_DEBUG ? 5 : 20;
  const s32 count = 5;
  ek_phys2d_shape_desc_t sd = { .defer_body_mass = true }; // no n-squared mass updates
  for (s32 m = 0; m < count; ++m) {
    f32 ybody = (100.0f + (f32)(m * span)) * grid;
    for (s32 n = 0; n < count; ++n) {
      f32 xbody = -0.5f * grid * (f32)count * (f32)span + (f32)(n * span) * grid;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { xbody, ybody } });
      for (s32 i = 0; i < span; ++i) {
        f32 y = (f32)i * grid;
        for (s32 j = 0; j < span; ++j) {
          f32 x = (f32)j * grid;
          ek_phys2d_polygon_t square = ek_phys2d_poly_offset_box(0.5f * grid, 0.5f * grid, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
          ek_phys2d_shape_create_polygon(w, body, &sd, &square);
        }
      }
      ek_phys2d_body_update_mass(w, body);
    }
  }
}

static void kinematic_bench_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 150.0f;
  const f32 grid = 1.0f;
  s32 span = BENCHMARK_DEBUG ? 20 : 100;
  ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = 1u, .mask_bits = 2u }, .defer_body_mass = true };
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .angular_velocity = 1.0f });
  for (s32 i = -span; i < span; ++i) {
    f32 y = (f32)i * grid;
    for (s32 j = -span; j < span; ++j) {
      f32 x = (f32)j * grid;
      ek_phys2d_polygon_t square = ek_phys2d_poly_offset_box(0.5f * grid, 0.5f * grid, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
      ek_phys2d_shape_create_polygon(w, body, &sd, &square);
    }
  }
  ek_phys2d_body_update_mass(w, body);
}

// ---------------------------------------------------------------------------
// Cast: rays, circle casts or box overlaps through a sparse grid of static boxes (one category in three hit)

enum { CAST_RAY, CAST_CIRCLE, CAST_OVERLAP };
#define CAST_SAMPLES (BENCHMARK_DEBUG ? 100 : 10000)

typedef struct {
  ek_vec2_t origins[CAST_SAMPLES], translations[CAST_SAMPLES];
  s32 query_type, row_count, column_count, draw_index;
  f32 min_time, build_time, radius, fill, ratio, grid;
  bool top_down;
} cast_bench_t;

static void cast_bench_scene(demo_ctx_t *c, cast_bench_t *s) {
  c->seed = 1234u;
  demo_create_world(c, NULL); // Box2D makes a new world: the default one
  ek_phys2d_world_t *w = c->world;
  if (!w) return;
  u64 ticks = ek_phys2d_world_clock_ns(w);
  ek_phys2d_body_desc_t bd = { 0 };
  ek_phys2d_shape_desc_t sd = { 0 };
  f32 y = 0.0f;
  for (s32 i = 0; i < s->row_count; ++i) {
    f32 x = 0.0f;
    for (s32 j = 0; j < s->column_count; ++j) {
      f32 fill_test = demo_random_float_range(c, 0.0f, 1.0f);
      if (fill_test <= s->fill) {
        bd.position = (ek_vec2_t){ x, y };
        ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
        f32 ratio = demo_random_float_range(c, 1.0f, s->ratio);
        f32 half_width = demo_random_float_range(c, 0.05f, 0.25f);
        ek_phys2d_polygon_t box = demo_random_float(c) > 0.0f ? ek_phys2d_poly_box(ratio * half_width, half_width)
                                                                : ek_phys2d_poly_box(half_width, ratio * half_width);
        s32 category = demo_random_int_range(c, 0, 2);
        sd.filter = (ek_phys_filter_t){ .category_bits = 1ull << category, .mask_bits = ~0ull };
        u32 color = category == 0 ? DEMO_COLOR_BOX2D_BLUE : category == 1 ? DEMO_COLOR_BOX2D_YELLOW : DEMO_COLOR_BOX2D_GREEN;
        sd.material.custom_color = ek_color_hex((color << 8) | 0xFFu);
        ek_phys2d_shape_create_polygon(w, body, &sd, &box);
      }
      x += s->grid;
    }
    y += s->grid;
  }
  if (s->top_down) ek_phys2d_world_rebuild_static_tree(w);
  s->build_time = bench_ms_since(c, ticks);
  s->min_time = 1e6f;
}

static void cast_bench_create(demo_ctx_t *c) {
  cast_bench_t *s = DEMO_STATE(cast_bench_t, c);
  c->camera_center = (ek_vec2_t){ 500.0f, 500.0f };
  c->camera_zoom = 25.0f * 21.0f;
  s->query_type = CAST_CIRCLE;
  s->ratio = 5.0f;
  s->grid = 1.0f;
  s->fill = 0.1f;
  s->row_count = BENCHMARK_DEBUG ? 100 : 1000;
  s->column_count = BENCHMARK_DEBUG ? 100 : 1000;
  s->min_time = 1e6f;
  s->radius = 0.1f;
  c->seed = 1234u;
  f32 extent = (f32)s->row_count * s->grid;
  // Rays made once: no random numbers in the timing
  for (s32 i = 0; i < CAST_SAMPLES; ++i) {
    ek_vec2_t ray_start = demo_random_vec2(c, 0.0f, extent);
    ek_vec2_t ray_end = demo_random_vec2(c, 0.0f, extent);
    s->origins[i] = ray_start;
    s->translations[i] = ek_vec2_sub(ray_end, ray_start);
  }
  cast_bench_scene(c, s);
}

enum { CAST_P_QUERY, CAST_P_ROWS, CAST_P_COLUMNS, CAST_P_FILL, CAST_P_GRID, CAST_P_RATIO, CAST_P_TOP_DOWN, CAST_P_DRAW_NEXT };

static void cast_bench_changed(demo_ctx_t *c, u32 param) {
  cast_bench_t *s = DEMO_STATE(cast_bench_t, c);
  if (param == CAST_P_DRAW_NEXT) {
    s->draw_index = (s->draw_index + 1) % CAST_SAMPLES;
    return;
  }
  if (param == CAST_P_QUERY) s->radius = s->query_type == CAST_OVERLAP ? 5.0f : 0.1f;
  cast_bench_scene(c, s);
}

typedef struct {
  ek_vec2_t point;
  f32 fraction;
  bool hit;
} cast_bench_result_t;

static f32 cast_bench_cb(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  (void)shape;
  (void)normal;
  cast_bench_result_t *r = ctx;
  r->point = point;
  r->fraction = fraction;
  r->hit = true;
  return fraction;
}

typedef struct {
  ek_vec2_t points[32];
  s32 count;
  const ek_phys2d_world_t *world;
} cast_bench_overlap_t;

static bool cast_bench_overlap_cb(ek_phys2d_shape_h shape, void *ctx) {
  cast_bench_overlap_t *r = ctx;
  if (r->count < 32) {
    ek_phys2d_aabb_t box = ek_phys2d_shape_get_aabb(r->world, shape);
    r->points[r->count] = (ek_vec2_t){ 0.5f * (box.lower.x + box.upper.x), 0.5f * (box.lower.y + box.upper.y) };
    r->count += 1;
  }
  return true;
}

static void cast_bench_step(demo_ctx_t *c) {
  cast_bench_t *s = DEMO_STATE(cast_bench_t, c);
  demo_world_step(c);
  ek_phys2d_world_t *w = c->world;
  ek_phys_query_filter_t filter = ek_phys_query_filter_default();
  filter.mask_bits = 1u;
  s32 hit_count = 0;
  u32 node_visits = 0u, leaf_visits = 0u;
  f32 ms = 0.0f;
  ek_vec2_t p1 = s->origins[s->draw_index];
  ek_vec2_t p2 = ek_vec2_add(s->origins[s->draw_index], s->translations[s->draw_index]);
  if (s->query_type == CAST_RAY) {
    u64 ticks = ek_phys2d_world_clock_ns(w);
    ek_phys2d_ray_result_t draw_result = { 0 };
    for (s32 i = 0; i < CAST_SAMPLES; ++i) {
      ek_phys2d_ray_result_t result = ek_phys2d_world_cast_ray_closest(w, s->origins[i], s->translations[i], filter);
      if (i == s->draw_index) draw_result = result;
      node_visits += result.node_visits;
      leaf_visits += result.leaf_visits;
      hit_count += result.hit ? 1 : 0;
    }
    ms = bench_ms_since(c, ticks);
    s->min_time = EK_MIN(s->min_time, ms);
    demo_draw_segment(c, p1, p2, DEMO_COLOR_WHITE);
    demo_draw_point(c, p1, 5.0f, DEMO_COLOR_GREEN);
    demo_draw_point(c, p2, 5.0f, DEMO_COLOR_RED);
    if (draw_result.hit) demo_draw_point(c, draw_result.point, 5.0f, DEMO_COLOR_WHITE);
  } else if (s->query_type == CAST_CIRCLE) {
    u64 ticks = ek_phys2d_world_clock_ns(w);
    cast_bench_result_t draw_result = { 0 };
    ek_vec2_t zero = { 0.0f, 0.0f };
    ek_phys2d_shape_proxy_t proxy = ek_phys2d_make_proxy(&zero, 1u, s->radius);
    for (s32 i = 0; i < CAST_SAMPLES; ++i) {
      cast_bench_result_t result = { 0 }; // Box2D's sample leaves this uninitialized
      ek_phys2d_tree_stats_t stats = ek_phys2d_world_cast_shape(w, s->origins[i], &proxy, s->translations[i], filter, cast_bench_cb, &result);
      if (i == s->draw_index) draw_result = result;
      node_visits += stats.node_visits;
      leaf_visits += stats.leaf_visits;
      hit_count += result.hit ? 1 : 0;
    }
    ms = bench_ms_since(c, ticks);
    s->min_time = EK_MIN(s->min_time, ms);
    demo_draw_segment(c, p1, p2, DEMO_COLOR_WHITE);
    demo_draw_point(c, p1, 5.0f, DEMO_COLOR_GREEN);
    demo_draw_point(c, p2, 5.0f, DEMO_COLOR_RED);
    if (draw_result.hit) {
      ek_vec2_t t = ek_vec2_add(s->origins[s->draw_index], ek_vec2_scale(s->translations[s->draw_index], draw_result.fraction));
      demo_draw_circle(c, t, s->radius, DEMO_COLOR_WHITE);
      demo_draw_point(c, draw_result.point, 5.0f, DEMO_COLOR_WHITE);
    }
  } else {
    u64 ticks = ek_phys2d_world_clock_ns(w);
    cast_bench_overlap_t draw_result = { 0 };
    ek_vec2_t extent = { s->radius, s->radius };
    cast_bench_overlap_t result = { .world = w };
    for (s32 i = 0; i < CAST_SAMPLES; ++i) {
      ek_vec2_t o = s->origins[i];
      ek_phys2d_aabb_t box = { { o.x + -extent.x, o.y + -extent.y }, { o.x + extent.x, o.y + extent.y } }; // Box2D's box about the origin
      result.count = 0;
      ek_phys2d_tree_stats_t stats = ek_phys2d_world_overlap_aabb(w, box, filter, cast_bench_overlap_cb, &result);
      if (i == s->draw_index) draw_result = result;
      node_visits += stats.node_visits;
      leaf_visits += stats.leaf_visits;
      hit_count += result.count;
    }
    ms = bench_ms_since(c, ticks);
    s->min_time = EK_MIN(s->min_time, ms);
    ek_phys2d_aabb_t box = { { p1.x - extent.x, p1.y - extent.y }, { p1.x + extent.x, p1.y + extent.y } };
    demo_draw_bounds(c, box, DEMO_COLOR_WHITE);
    for (s32 i = 0; i < draw_result.count; ++i) demo_draw_point(c, draw_result.points[i], 5.0f, DEMO_COLOR_HOT_PINK);
  }
  demo_text(c, "build time ms = {}", sp_fmt_str(demo_g(c, s->build_time)));
  demo_text(c, "hit count = {}, node visits = {}, leaf visits = {}", sp_fmt_int(hit_count), sp_fmt_uint(node_visits), sp_fmt_uint(leaf_visits));
  demo_text(c, "total ms = {}", sp_fmt_str(demo_f(c, ms, 3)));
  demo_text(c, "min total ms = {}", sp_fmt_str(demo_f(c, s->min_time, 3)));
  f32 ave_ray_cost = 1000.0f * s->min_time / (f32)CAST_SAMPLES;
  demo_text(c, "average us = {}", sp_fmt_str(demo_f(c, ave_ray_cost, 2)));
}

static const c8 *const CAST_QUERY_TYPES[] = { "Ray", "Circle", "Overlap" };
static const demo_param_t CAST_PARAMS[] = {
  DEMO_PARAM_CHOICE(cast_bench_t, query_type, "Query", CAST_QUERY_TYPES),
  DEMO_PARAM_S32(cast_bench_t, row_count, "rows", 0, 1000),
  DEMO_PARAM_S32(cast_bench_t, column_count, "columns", 0, 1000),
  DEMO_PARAM_F32(cast_bench_t, fill, "fill", 0.0f, 1.0f),
  DEMO_PARAM_F32(cast_bench_t, grid, "grid", 0.5f, 2.0f),
  DEMO_PARAM_F32(cast_bench_t, ratio, "ratio", 1.0f, 10.0f),
  DEMO_PARAM_BOOL(cast_bench_t, top_down, "top down"),
  DEMO_PARAM_BUTTON("Draw Next"),
};

// ---------------------------------------------------------------------------
// Shape Distance: GJK between many pairs of rounded octagons

#define SHAPE_DISTANCE_COUNT (BENCHMARK_DEBUG ? 100 : 10000)

typedef struct {
  ek_phys2d_transform_t xf_a[SHAPE_DISTANCE_COUNT], xf_b[SHAPE_DISTANCE_COUNT];
  ek_phys2d_distance_output_t outputs[SHAPE_DISTANCE_COUNT];
  ek_phys2d_polygon_t polygon_a, polygon_b;
  f32 min_ms;
  s32 draw_index;
} shape_distance_bench_t;

static ek_phys2d_polygon_t shape_distance_octagon(f32 radius) {
  ek_vec2_t points[8] = { { 0.5f, 0.0f } };
  ek_phys2d_rot_t q = ek_phys2d_rot_make(2.0f * EK_PI / 8.0f);
  for (u32 i = 1u; i < 8u; ++i) points[i] = ek_phys2d_rot_vec(q, points[i - 1u]);
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 8u, DEMO_LINEAR_SLOP);
  return ek_phys2d_poly_from_hull(&hull, radius);
}

static void shape_distance_bench_create(demo_ctx_t *c) {
  shape_distance_bench_t *s = DEMO_STATE(shape_distance_bench_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 3.0f;
  s->polygon_a = shape_distance_octagon(0.0f);
  s->polygon_b = shape_distance_octagon(0.1f);
  c->seed = 42u;
  for (s32 i = 0; i < SHAPE_DISTANCE_COUNT; ++i) {
    s->xf_a[i].p = demo_random_vec2(c, -0.1f, 0.1f);
    s->xf_a[i].q = demo_random_rot(c);
    s->xf_b[i].p = demo_random_vec2(c, 0.25f, 2.0f);
    s->xf_b[i].q = demo_random_rot(c);
  }
  s->draw_index = 0;
  s->min_ms = FLT_MAX;
}

static void shape_distance_bench_step(demo_ctx_t *c) {
  shape_distance_bench_t *s = DEMO_STATE(shape_distance_bench_t, c);
  if (c->time_step > 0.0f) {
    ek_phys2d_distance_input_t input = {
      .proxy_a = ek_phys2d_make_proxy(s->polygon_a.vertices, s->polygon_a.count, s->polygon_a.radius),
      .proxy_b = ek_phys2d_make_proxy(s->polygon_b.vertices, s->polygon_b.count, s->polygon_b.radius),
      .xf_a = EK_PHYS2D_TRANSFORM_IDENTITY, .use_radii = true,
    };
    u32 total_iterations = 0u;
    u64 start = ek_phys2d_world_clock_ns(c->world);
    for (s32 i = 0; i < SHAPE_DISTANCE_COUNT; ++i) {
      ek_phys2d_simplex_cache_t cache = { 0 };
      input.xf_b = ek_phys2d_xform_inv_mul(s->xf_a[i], s->xf_b[i]); // in frame A, as Box2D's
      s->outputs[i] = ek_phys2d_shape_distance(&input, &cache);
      total_iterations += s->outputs[i].iterations;
    }
    f32 ms = bench_ms_since(c, start);
    s->min_ms = EK_MIN(s->min_ms, ms);
    demo_text(c, "count = {}", sp_fmt_int(SHAPE_DISTANCE_COUNT));
    demo_text(c, "min ms = {}, ave us = {}", sp_fmt_str(demo_g(c, s->min_ms)), sp_fmt_str(demo_g(c, 1000.0f * s->min_ms / (f32)SHAPE_DISTANCE_COUNT)));
    demo_text(c, "average iterations = {}", sp_fmt_str(demo_g(c, (f32)total_iterations / (f32)SHAPE_DISTANCE_COUNT)));
  }
  ek_phys2d_transform_t xf_a = s->xf_a[s->draw_index], xf_b = s->xf_b[s->draw_index];
  ek_phys2d_distance_output_t output = s->outputs[s->draw_index];
  // Frame A results, to the world for drawing
  ek_vec2_t world_a = ek_phys2d_xform_point(xf_a, output.point_a);
  ek_vec2_t world_b = ek_phys2d_xform_point(xf_a, output.point_b);
  ek_vec2_t world_normal = ek_phys2d_rot_vec(xf_a.q, output.normal);
  demo_draw_solid_polygon(c, xf_a, s->polygon_a.vertices, s->polygon_a.count, s->polygon_a.radius, DEMO_COLOR_BOX2D_GREEN);
  demo_draw_solid_polygon(c, xf_b, s->polygon_b.vertices, s->polygon_b.count, s->polygon_b.radius, DEMO_COLOR_BOX2D_BLUE);
  demo_draw_segment(c, world_a, world_b, DEMO_COLOR_DIM_GRAY);
  demo_draw_point(c, world_a, 10.0f, DEMO_COLOR_WHITE);
  demo_draw_point(c, world_b, 10.0f, DEMO_COLOR_WHITE);
  demo_draw_segment(c, world_a, ek_vec2_add(world_a, ek_vec2_scale(world_normal, 0.5f)), DEMO_COLOR_YELLOW);
  demo_text(c, "distance = {}", sp_fmt_str(demo_g(c, output.distance)));
  demo_world_step(c);
}

static const demo_param_t SHAPE_DISTANCE_BENCH_PARAMS[] = {
  DEMO_PARAM_S32(shape_distance_bench_t, draw_index, "draw index", 0, SHAPE_DISTANCE_COUNT - 1),
};

// ---------------------------------------------------------------------------
// Sensor: rows of balls fall through a grid of sensors; the floor's sensors remove them, a custom filter hides one
// row's sensors (fuchsia) from them, and the others colour the balls while they overlap

#define SENSOR_COLUMNS 40
#define SENSOR_ROWS 40

typedef struct {
  s32 row;
  bool active;
} sensor_user_data_t;

typedef struct {
  sensor_user_data_t passive[SENSOR_ROWS], active;
  s32 max_begin_count, max_end_count, filter_row;
  u32 last_step_count;
} sensor_bench_t;

typedef struct {
  const sensor_bench_t *demo;
  const ek_phys2d_world_t *world;
} sensor_bench_filter_t;

static bool sensor_bench_filter(ek_phys2d_shape_h a, ek_phys2d_shape_h b, void *ctx) {
  const sensor_bench_filter_t *f = ctx;
  const sensor_user_data_t *data = NULL;
  if (ek_phys2d_shape_is_sensor(f->world, a)) data = ek_phys2d_shape_get_user_data(f->world, a);
  else if (ek_phys2d_shape_is_sensor(f->world, b)) data = ek_phys2d_shape_get_user_data(f->world, b);
  if (data) return data->active || data->row != f->demo->filter_row;
  return true;
}

static void sensor_bench_create(demo_ctx_t *c) {
  sensor_bench_t *s = DEMO_STATE(sensor_bench_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 105.0f };
  c->camera_zoom = 125.0f;
  sensor_bench_filter_t *filter = EK_PUSH(c->arena, sensor_bench_filter_t);
  *filter = (sensor_bench_filter_t){ s, w };
  ek_phys2d_world_set_custom_filter(w, sensor_bench_filter, filter);
  s->active = (sensor_user_data_t){ .row = 0, .active = true };
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  {
    const f32 grid_size = 3.0f;
    ek_phys2d_shape_desc_t sd = { .is_sensor = true, .enable_sensor_events = true, .user_data = &s->active };
    f32 y = 0.0f, x = -40.0f * grid_size;
    for (s32 i = 0; i < 81; ++i) {
      ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.45f * grid_size, 0.45f * grid_size, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
      ek_phys2d_shape_create_polygon(w, ground, &sd, &box);
      x += grid_size;
    }
  }
  c->seed = 42u;
  const f32 shift = 5.0f;
  f32 x_center = 0.5f * shift * (f32)SENSOR_COLUMNS;
  ek_phys2d_shape_desc_t sd = { .is_sensor = true, .enable_sensor_events = true };
  const f32 y_start = 10.0f;
  s->filter_row = SENSOR_ROWS >> 1;
  for (s32 j = 0; j < SENSOR_ROWS; ++j) {
    s->passive[j] = (sensor_user_data_t){ .row = j, .active = false };
    sd.user_data = &s->passive[j];
    sd.enable_custom_filtering = j == s->filter_row;
    sd.material.custom_color = j == s->filter_row ? ek_color_hex(((u32)DEMO_COLOR_FUCHSIA << 8) | 0xFFu) : (ek_color_t){ 0 };
    f32 y = (f32)j * shift + y_start;
    for (s32 i = 0; i < SENSOR_COLUMNS; ++i) {
      f32 x = (f32)i * shift - x_center;
      ek_phys2d_polygon_t box = ek_phys2d_poly_offset_rounded_box(0.5f, 0.5f, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY, 0.1f);
      ek_phys2d_shape_create_polygon(w, ground, &sd, &box);
    }
  }
  s->max_begin_count = s->max_end_count = 0;
  s->last_step_count = 0u;
}

static void sensor_bench_row(demo_ctx_t *c, f32 y) {
  const f32 shift = 5.0f;
  f32 x_center = 0.5f * shift * (f32)SENSOR_COLUMNS;
  ek_phys2d_shape_desc_t sd = { .enable_sensor_events = true };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  for (s32 i = 0; i < SENSOR_COLUMNS; ++i) {
    // Staggered so the events don't bunch into one step
    f32 y_offset = demo_random_float_range(c, -1.0f, 1.0f);
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .gravity_scale = 0.0f, .zero_gravity_scale = true, .linear_velocity = { 0.0f, -5.0f },
      .position = { shift * (f32)i - x_center, y + y_offset } });
    ek_phys2d_shape_create_circle(c->world, body, &sd, &circle);
  }
}

// A body handle's slot: ek handles keep it in their low 20 bits (base/ek_handle.h, below ek.h)
static inline u32 sensor_bench_body_slot(ek_phys2d_body_h h) { return h.v & 0xFFFFFu; }

static void sensor_bench_step(demo_ctx_t *c) {
  sensor_bench_t *s = DEMO_STATE(sensor_bench_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  if (c->step_count == s->last_step_count) return;
  ek_phys2d_sensor_events_t events = ek_phys2d_world_sensor_events(w);
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_phys2d_body_h *zombies = EK_PUSH_ARRAY(t.arena, ek_phys2d_body_h, (u64)events.begin_count + 1u);
  u32 zombie_count = 0u;
  for (u32 i = 0u; i < events.begin_count; ++i) {
    const ek_phys2d_sensor_touch_event_t *event = &events.begin_events[i];
    // Shapes are always valid on begin touch
    const sensor_user_data_t *data = ek_phys2d_shape_get_user_data(w, event->sensor_shape);
    if (data->active) {
      zombies[zombie_count++] = ek_phys2d_shape_get_body(w, event->visitor_shape);
    } else {
      EK_ASSERT(data->row != s->filter_row); // the custom filter works
      // Coloured while it overlaps a sensor
      ek_phys_material_t material = ek_phys2d_shape_get_material(w, event->visitor_shape);
      material.custom_color = ek_color_hex(((u32)DEMO_COLOR_LIME << 8) | 0xFFu);
      ek_phys2d_shape_set_material(w, event->visitor_shape, &material);
    }
  }
  for (u32 i = 0u; i < events.end_count; ++i) {
    const ek_phys2d_sensor_touch_event_t *event = &events.end_events[i];
    if (!ek_phys2d_shape_valid(w, event->visitor_shape)) continue;
    ek_phys_material_t material = ek_phys2d_shape_get_material(w, event->visitor_shape);
    material.custom_color = (ek_color_t){ 0 };
    ek_phys2d_shape_set_material(w, event->visitor_shape, &material);
  }
  // Box2D keeps them in a std::set: each once, in id order (slot first). A few a step: insertion sort
  for (u32 i = 1u; i < zombie_count; ++i) {
    ek_phys2d_body_h h = zombies[i];
    u32 j = i;
    for (; j > 0u && sensor_bench_body_slot(zombies[j - 1u]) > sensor_bench_body_slot(h); --j) zombies[j] = zombies[j - 1u];
    zombies[j] = h;
  }
  for (u32 i = 0u; i < zombie_count; ++i) {
    if (i > 0u && zombies[i].v == zombies[i - 1u].v) continue;
    ek_phys2d_body_destroy(w, zombies[i]);
  }
  ek_temp_end(t);
  if ((c->step_count & 0x1Fu) == 0u) sensor_bench_row(c, 10.0f + (f32)SENSOR_ROWS * 5.0f);
  s->last_step_count = c->step_count;
  s->max_begin_count = EK_MAX(s->max_begin_count, (s32)events.begin_count);
  s->max_end_count = EK_MAX(s->max_end_count, (s32)events.end_count);
  demo_text(c, "max begin touch events = {}", sp_fmt_int(s->max_begin_count));
  demo_text(c, "max end touch events = {}", sp_fmt_int(s->max_end_count));
}

// ---------------------------------------------------------------------------
// Capacity: rows of boxes rain on a pile until steps take over 20 ms 60 times in a row. The more bodies, the better.
// It stresses sleep more than any other benchmark: better results with sleep off.

typedef struct {
  ek_phys2d_polygon_t square;
  s32 reach_count;
  bool done;
} capacity_t;

static void capacity_create(demo_ctx_t *c) {
  capacity_t *s = DEMO_STATE(capacity_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 150.0f };
  c->camera_zoom = 200.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -5.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(800.0f, 5.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  s->square = ek_phys2d_poly_square(0.5f);
}

static void capacity_step(demo_ctx_t *c) {
  capacity_t *s = DEMO_STATE(capacity_t, c);
  demo_world_step(c);
  const f32 millisecond_limit = 20.0f;
  if (ek_phys2d_world_profile(c->world).step_ms > millisecond_limit) {
    s->reach_count += 1;
    if (s->reach_count > 60) s->done = true; // over the limit 60 times in a row
  } else {
    s->reach_count = 0;
  }
  const s32 count = 200;
  // ek's pools are fixed: a full world is done too
  ek_phys_counters_t counters = ek_phys2d_world_counters(c->world);
  if (counters.body_count + (u32)count > c->def->world.max_bodies) s->done = true;
  if (s->done || (c->step_count & 0x1Fu) != 0x1Fu) return;
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 200.0f } };
  f32 x = -1.0f * (f32)count;
  for (s32 i = 0; i < count; ++i) {
    bd.position.x = x;
    bd.position.y += 0.5f;
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_polygon(c->world, body, NULL, &s->square);
    x += 2.0f;
  }
}

// ---------------------------------------------------------------------------
// Queries: shared_benchmarks.c's query scene, one of its queries drawn

typedef struct {
  query_data_t data;
  s32 draw_index, hit_count;
  f32 min_time, last_time;
  u32 node_visits, leaf_visits;
} queries_bench_t;

static void queries_bench_create(demo_ctx_t *c) {
  queries_bench_t *s = DEMO_STATE(queries_bench_t, c);
  bench_queries(c->world, &s->data);
  c->camera_center = (ek_vec2_t){ 0.5f * s->data.extent, 0.5f * s->data.extent };
  c->camera_zoom = 0.55f * s->data.extent;
  s->min_time = 1e6f;
}

static void queries_bench_step(demo_ctx_t *c) {
  queries_bench_t *s = DEMO_STATE(queries_bench_t, c);
  if (c->time_step > 0.0f) {
    ek_phys2d_tree_stats_t before = s->data.stats;
    u64 ticks = ek_phys2d_world_clock_ns(c->world);
    s->hit_count = bench_queries_step(c->world, &s->data);
    s->last_time = bench_ms_since(c, ticks);
    s->min_time = EK_MIN(s->min_time, s->last_time);
    s->node_visits = s->data.stats.node_visits - before.node_visits;
    s->leaf_visits = s->data.stats.leaf_visits - before.leaf_visits;
  }
  demo_world_step(c);
  ek_vec2_t origin = s->data.origins[s->draw_index];
  ek_vec2_t end = ek_vec2_add(origin, s->data.translations[s->draw_index]);
  demo_draw_segment(c, origin, end, DEMO_COLOR_WHITE);
  demo_draw_point(c, origin, 5.0f, DEMO_COLOR_GREEN);
  demo_draw_point(c, end, 5.0f, DEMO_COLOR_RED);
  // The overlap box of the same query
  ek_phys2d_aabb_t box = { { origin.x - 5.0f, origin.y - 5.0f }, { origin.x + 5.0f, origin.y + 5.0f } };
  demo_draw_bounds(c, box, DEMO_COLOR_WHITE);
  demo_text(c, "{} queries of each kind and filter, {} hits", sp_fmt_int(QUERY_COUNT), sp_fmt_int(s->hit_count));
  demo_text(c, "node visits = {}, leaf visits = {}", sp_fmt_uint(s->node_visits), sp_fmt_uint(s->leaf_visits));
  demo_text(c, "queries ms = {}, min = {}", sp_fmt_str(demo_f(c, s->last_time, 3)), sp_fmt_str(demo_f(c, s->min_time, 3)));
}

static const demo_param_t QUERIES_PARAMS[] = {
  DEMO_PARAM_S32(queries_bench_t, draw_index, "draw", 0, QUERY_COUNT - 1),
};

// ---------------------------------------------------------------------------
// Box2D's release sizes outgrow ek's default pools in some: the release worlds say so

#if BENCHMARK_DEBUG
#define BENCH_WORLD(...) { 0 }
#else
#define BENCH_WORLD(...) { __VA_ARGS__ }
#endif

static const demo_def_t DEMO_BENCH_BARREL = {
  .category = "Benchmark", .name = "Barrel", .help = "A bin of circles, capsules, a mix, compounds or ragdolls.",
  .state_size = sizeof(barrel_t), .params = DEMO_PARAMS(BARREL_PARAMS), .create = barrel_create, .changed = barrel_changed,
};
static const demo_def_t DEMO_BENCH_BARREL24 = {
  .category = "Benchmark", .name = "Barrel 2.4", .help = "Box2D v2.4's barrel of 3380 boxes, to compare.", .create = barrel24_create,
};
static const demo_def_t DEMO_BENCH_COMPOUNDS = {
  .category = "Benchmark", .name = "Compounds", .help = "Bodies of two triangles each, in a bin; sleep off.", .create = compounds_create,
};
static const demo_def_t DEMO_BENCH_TUMBLER = {
  .category = "Benchmark", .name = "Tumbler", .help = "A motorised box tumbling small boxes.", .create = tumbler_create,
};
static const demo_def_t DEMO_BENCH_WASHER = {
  .category = "Benchmark", .name = "Washer", .help = "A kinematic drum churning boxes with hit events on: pairs change constantly.",
  .create = washer_create, .step = washer_step,
};
static const demo_def_t DEMO_BENCH_MANY_TUMBLERS = {
  .category = "Benchmark", .name = "Many Tumblers", .help = "A grid of kinematic tumblers filling with capsules.",
  .state_size = sizeof(many_tumblers_t), .params = DEMO_PARAMS(MANY_TUMBLERS_PARAMS),
  .world = BENCH_WORLD(.max_bodies = 65536u, .max_shapes = 65536u, .max_contacts = 262144u, .max_islands = 65536u),
  .create = many_tumblers_create, .step = many_tumblers_step, .changed = many_tumblers_changed,
};
static const demo_def_t DEMO_BENCH_LARGE_PYRAMID = {
  .category = "Benchmark", .name = "Large Pyramid", .help = "A pyramid of 5050 boxes (210 in dev builds); sleep off.",
  .create = large_pyramid_create, .step = large_pyramid_step,
};
static const demo_def_t DEMO_BENCH_MANY_PYRAMIDS = {
  .category = "Benchmark", .name = "Many Pyramids", .help = "400 small pyramids on shelves (25 in dev builds); sleep off.",
  .world = BENCH_WORLD(.max_bodies = 32768u, .max_shapes = 32768u, .max_contacts = 98304u),
  .create = many_pyramids_create,
};
static const demo_def_t DEMO_BENCH_CREATE_DESTROY = {
  .category = "Benchmark", .name = "CreateDestroy", .help = "A pyramid made, stepped and removed, several times a frame.",
  .state_size = sizeof(create_destroy_t), .create = create_destroy_create, .step = create_destroy_step,
};
static const demo_def_t DEMO_BENCH_SLEEP = {
  .category = "Benchmark", .name = "Sleep", .help = "Pyramids fall asleep and are woken one a step through a joint: the island splitter.",
  .state_size = sizeof(sleep_data_t), .world = BENCH_WORLD(.max_bodies = 24576u, .max_shapes = 24576u, .max_contacts = 98304u),
  .create = sleep_bench_create, .step = sleep_bench_step,
};
static const demo_def_t DEMO_BENCH_JOINT_GRID = {
  .category = "Benchmark", .name = "Joint Grid", .help = "A hanging net of circles and revolute joints; sleep off.",
  .world = BENCH_WORLD(.max_joints = 24576u), .create = joint_grid_create,
};
static const demo_def_t DEMO_BENCH_SMASH = {
  .category = "Benchmark", .name = "Smash", .help = "A heavy box flies into a sleeping wall of small ones, no gravity.", .create = smash_create,
};
static const demo_def_t DEMO_BENCH_LARGE_COMPOUNDS = {
  .category = "Benchmark", .name = "Large Compounds", .help = "Bodies of hundreds of tiles fall on static tile slopes.",
  .world = BENCH_WORLD(.max_shapes = 65536u), .create = large_compounds_create,
};
static const demo_def_t DEMO_BENCH_KINEMATIC = {
  .category = "Benchmark", .name = "Kinematic", .help = "One spinning kinematic body of 1600 tiles (40000 in release).",
  .world = BENCH_WORLD(.max_shapes = 65536u), .create = kinematic_bench_create,
};
static const demo_def_t DEMO_BENCH_CAST = {
  .category = "Benchmark", .name = "Cast", .help = "Rays, circle casts or overlaps through a grid of static boxes; one query drawn.",
  .state_size = sizeof(cast_bench_t), .params = DEMO_PARAMS(CAST_PARAMS),
  .world = BENCH_WORLD(.max_bodies = 131072u, .max_shapes = 131072u),
  .create = cast_bench_create, .step = cast_bench_step, .changed = cast_bench_changed,
};
static const demo_def_t DEMO_BENCH_SPINNER = {
  .category = "Benchmark", .name = "Spinner", .help = "A motorised bar stirring a crowd of small shapes in a ring.", .create = spinner_create,
};
static const demo_def_t DEMO_BENCH_RAIN = {
  .category = "Benchmark", .name = "Rain", .help = "Ragdolls rain on tile floors, each column remade in turn.",
  .state_size = sizeof(rain_data_t), .create = rain_create, .step = rain_step,
};
static const demo_def_t DEMO_BENCH_SHAPE_DISTANCE = {
  .category = "Benchmark", .name = "Shape Distance", .help = "GJK between pairs of rounded octagons; one pair drawn.",
  .state_size = sizeof(shape_distance_bench_t), .params = DEMO_PARAMS(SHAPE_DISTANCE_BENCH_PARAMS),
  .create = shape_distance_bench_create, .step = shape_distance_bench_step,
};
static const demo_def_t DEMO_BENCH_SENSOR = {
  .category = "Benchmark", .name = "Sensor", .help = "Balls fall through a grid of sensors; one row is filtered out (fuchsia).",
  .state_size = sizeof(sensor_bench_t), .create = sensor_bench_create, .step = sensor_bench_step,
};
static const demo_def_t DEMO_BENCH_CAPACITY = {
  .category = "Benchmark", .name = "Capacity", .help = "Boxes rain until a step takes 20 ms: the more bodies, the better.",
  .state_size = sizeof(capacity_t), .world = { .max_bodies = 65536u, .max_shapes = 65536u, .max_contacts = 262144u, .max_islands = 65536u },
  .create = capacity_create, .step = capacity_step,
};
static const demo_def_t DEMO_BENCH_JUNKYARD = {
  .category = "Benchmark", .name = "Junkyard", .help = "A kinematic pusher sweeping a bin of pentagons.",
  .state_size = sizeof(junkyard_t), .create = junkyard_create, .step = junkyard_step,
};
static const demo_def_t DEMO_BENCH_QUERIES = {
  .category = "Benchmark", .name = "Queries", .help = "Rays, circle casts and overlaps through a grid around a settling pile.",
  .state_size = sizeof(queries_bench_t), .params = DEMO_PARAMS(QUERIES_PARAMS),
  .world = BENCH_WORLD(.max_bodies = 32768u, .max_shapes = 32768u),
  .create = queries_bench_create, .step = queries_bench_step,
};
