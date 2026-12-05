// Box2D's shared benchmark scenes (shared/benchmarks.c), the ones its samples show: each builds a world the
// Benchmark demos run. Box2D keeps their data in globals; here it is the demo's state. Sizes follow Box2D's debug
// build in ek's dev builds (EK_DEV) and its release build otherwise, as its NDEBUG does. Box2D's tree cast and tile
// world benchmarks have no sample and are left out.

#ifdef EK_DEV
#define BENCHMARK_DEBUG 1
#else
#define BENCHMARK_DEBUG 0
#endif

static void bench_joint_grid(ek_phys2d_world_t *w) {
  ek_phys2d_world_enable_sleep(w, false);
  s32 n = BENCHMARK_DEBUG ? 20 : 100;
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_phys2d_body_h *bodies = EK_PUSH_ARRAY(t.arena, ek_phys2d_body_h, (u64)(n * n));
  s32 index = 0;
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .filter = { .category_bits = 2u, .mask_bits = 0xFFFFFFFDull } }; // ~2u: 32 bits
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.4f };
  ek_phys2d_revolute_joint_desc_t jd = { .base = { .draw_scale = 0.4f } };
  ek_phys2d_body_desc_t bd = { 0 };
  for (s32 k = 0; k < n; ++k) {
    for (s32 i = 0; i < n; ++i) {
      f32 fk = (f32)k, fi = (f32)i;
      bd.type = k >= n / 2 - 3 && k <= n / 2 + 3 && i == 0 ? EK_PHYS_STATIC : EK_PHYS_DYNAMIC;
      bd.position = (ek_vec2_t){ fk, -fi };
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
      ek_phys2d_shape_create_circle(w, body, &sd, &circle);
      if (i > 0) {
        jd.base.body_a = bodies[index - 1];
        jd.base.body_b = body;
        jd.base.local_frame_a.p = (ek_vec2_t){ 0.0f, -0.5f };
        jd.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.5f };
        ek_phys2d_joint_create_revolute(w, &jd);
      }
      if (k > 0) {
        jd.base.body_a = bodies[index - n];
        jd.base.body_b = body;
        jd.base.local_frame_a.p = (ek_vec2_t){ 0.5f, 0.0f };
        jd.base.local_frame_b.p = (ek_vec2_t){ -0.5f, 0.0f };
        ek_phys2d_joint_create_revolute(w, &jd);
      }
      bodies[index++] = body;
    }
  }
  ek_temp_end(t);
}

static void bench_large_pyramid(ek_phys2d_world_t *w) {
  ek_phys2d_world_enable_sleep(w, false);
  s32 base_count = BENCHMARK_DEBUG ? 20 : 100;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(100.0f, 1.0f);
    ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
  }
  ek_phys2d_shape_desc_t sd = { .density = 1.0f };
  const f32 a = 0.5f;
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(a);
  f32 shift = 1.0f * a;
  for (s32 i = 0; i < base_count; ++i) {
    f32 y = (2.0f * (f32)i + 1.0f) * shift;
    for (s32 j = i; j < base_count; ++j) {
      f32 x = ((f32)i + 1.0f) * shift + 2.0f * (f32)(j - i) * shift - a * (f32)base_count;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, &sd, &box);
    }
  }
}

static void bench_small_pyramid(ek_phys2d_world_t *w, s32 base_count, f32 extent, f32 center_x, f32 base_y) {
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(extent);
  for (s32 i = 0; i < base_count; ++i) {
    f32 y = (2.0f * (f32)i + 1.0f) * extent + base_y;
    for (s32 j = i; j < base_count; ++j) {
      f32 x = ((f32)i + 1.0f) * extent + 2.0f * (f32)(j - i) * extent + center_x - 0.5f;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    }
  }
}

static void bench_many_pyramids(ek_phys2d_world_t *w) {
  ek_phys2d_world_enable_sleep(w, false);
  const s32 base_count = 10;
  const f32 extent = 0.5f;
  s32 row_count = BENCHMARK_DEBUG ? 5 : 20;
  s32 column_count = BENCHMARK_DEBUG ? 5 : 20;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  f32 ground_delta_y = 2.0f * extent * ((f32)base_count + 1.0f);
  f32 ground_width = 2.0f * extent * (f32)column_count * ((f32)base_count + 1.0f);
  f32 ground_y = 0.0f;
  for (s32 i = 0; i < row_count; ++i) {
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -0.5f * ground_width, ground_y }, { 0.5f * ground_width, ground_y } });
    ground_y += ground_delta_y;
  }
  f32 base_width = 2.0f * extent * (f32)base_count;
  f32 base_y = 0.0f;
  for (s32 i = 0; i < row_count; ++i) {
    for (s32 j = 0; j < column_count; ++j) {
      f32 center_x = -0.5f * ground_width + (f32)j * (base_width + 2.0f * extent) + 2.0f * extent;
      bench_small_pyramid(w, base_count, extent, center_x, base_y);
    }
    base_y += ground_delta_y;
  }
}

// ---------------------------------------------------------------------------
// Rain: rows of ragdoll groups fall on tile floors; each column is remade in turn once all have fallen

#if BENCHMARK_DEBUG
enum { RAIN_ROW_COUNT = 3, RAIN_COLUMN_COUNT = 10, RAIN_GROUP_SIZE = 2 };
#else
enum { RAIN_ROW_COUNT = 5, RAIN_COLUMN_COUNT = 40, RAIN_GROUP_SIZE = 5 };
#endif

typedef struct {
  human_t humans[RAIN_GROUP_SIZE];
} rain_group_t;

typedef struct {
  rain_group_t groups[RAIN_ROW_COUNT * RAIN_COLUMN_COUNT];
  f32 grid_size;
  s32 grid_count, column_count, column_index;
} rain_data_t;

static void bench_rain(ek_phys2d_world_t *w, rain_data_t *d) {
  *d = (rain_data_t){ .grid_size = 0.5f, .grid_count = BENCHMARK_DEBUG ? 200 : 500 };
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  f32 y = 0.0f;
  f32 width = d->grid_size, height = d->grid_size;
  for (s32 i = 0; i < RAIN_ROW_COUNT; ++i) {
    f32 x = -0.5f * (f32)d->grid_count * d->grid_size;
    for (s32 j = 0; j <= d->grid_count; ++j) {
      ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.5f * width, 0.5f * height, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
      ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
      x += d->grid_size;
    }
    y += 45.0f;
  }
}

static void bench_rain_group(ek_phys2d_world_t *w, rain_data_t *d, s32 row_index, s32 column_index) {
  EK_ASSERT(row_index < RAIN_ROW_COUNT && column_index < RAIN_COLUMN_COUNT);
  s32 group_index = row_index * RAIN_COLUMN_COUNT + column_index;
  f32 span = (f32)d->grid_count * d->grid_size;
  f32 group_distance = 1.0f * span / (f32)RAIN_COLUMN_COUNT;
  ek_vec2_t position = { -0.5f * span + group_distance * ((f32)column_index + 0.5f), 40.0f + 45.0f * (f32)row_index };
  for (s32 i = 0; i < RAIN_GROUP_SIZE; ++i) {
    human_create(&d->groups[group_index].humans[i], w, position, 1.0f, 0.05f, 5.0f, 0.5f, i + 1, NULL, false);
    position.x += 0.5f;
  }
}

static void bench_rain_step(ek_phys2d_world_t *w, rain_data_t *d, u32 step_count) {
  u32 delay = BENCHMARK_DEBUG ? 0x1Fu : 0x7u;
  if ((step_count & delay) != 0u) return;
  if (d->column_count < RAIN_COLUMN_COUNT) {
    for (s32 i = 0; i < RAIN_ROW_COUNT; ++i) bench_rain_group(w, d, i, d->column_count);
    d->column_count += 1;
  } else {
    for (s32 i = 0; i < RAIN_ROW_COUNT; ++i) {
      rain_group_t *group = &d->groups[i * RAIN_COLUMN_COUNT + d->column_index];
      for (s32 k = 0; k < RAIN_GROUP_SIZE; ++k) human_destroy(&group->humans[k], w);
      bench_rain_group(w, d, i, d->column_index);
    }
    d->column_index = (d->column_index + 1) % RAIN_COLUMN_COUNT;
  }
}

// ---------------------------------------------------------------------------

#define SPINNER_POINT_COUNT 360

// A motorised bar stirring a crowd of small shapes in a ring: returns the spinner's joint
static ek_phys2d_joint_h bench_spinner(ek_phys2d_world_t *w) {
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  {
    ek_vec2_t points[SPINNER_POINT_COUNT];
    ek_phys2d_rot_t q = ek_phys2d_rot_make(-2.0f * EK_PI / (f32)SPINNER_POINT_COUNT);
    ek_vec2_t p = { 40.0f, 0.0f };
    for (u32 i = 0u; i < SPINNER_POINT_COUNT; ++i) {
      points[i] = (ek_vec2_t){ p.x, p.y + 32.0f };
      p = ek_phys2d_rot_vec(q, p);
    }
    ek_phys_material_t material = { .friction = 0.1f };
    ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){
      .points = points, .count = SPINNER_POINT_COUNT, .is_loop = true, .materials = &material, .material_count = 1u });
  }
  ek_phys2d_joint_h spinner_joint;
  {
    ek_vec2_t position = { 0.0f, 12.0f };
    ek_phys2d_body_h spinner = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = position, .disable_sleep = true });
    ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(0.4f, 20.0f, 0.2f);
    ek_phys2d_shape_create_polygon(w, spinner, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &box);
    spinner_joint = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = spinner, .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, position) } },
      .enable_motor = true, .motor_speed = 5.0f, .max_motor_torque = FLT_MAX });
  }
  ek_phys2d_capsule_t capsule = { { -0.25f, 0.0f }, { 0.25f, 0.0f }, 0.25f };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.35f };
  ek_phys2d_polygon_t square = ek_phys2d_poly_square(0.35f);
  ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.1f, .restitution = 0.1f }, .density = 0.25f };
  s32 body_count = BENCHMARK_DEBUG ? 499 : 2 * 3038;
  f32 x = -23.0f, y = 2.0f;
  for (s32 i = 0; i < body_count; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
    s32 remainder = i % 3;
    if (remainder == 0) ek_phys2d_shape_create_capsule(w, body, &sd, &capsule);
    else if (remainder == 1) ek_phys2d_shape_create_circle(w, body, &sd, &circle);
    else ek_phys2d_shape_create_polygon(w, body, &sd, &square);
    x += 0.5f;
    if (x >= 23.0f) {
      x = -23.0f;
      y += 0.5f;
    }
  }
  return spinner_joint;
}

// A heavy box flies into a sleeping wall of small ones, no gravity
static void bench_smash(ek_phys2d_world_t *w) {
  ek_phys2d_world_set_gravity(w, (ek_vec2_t){ 0.0f, 0.0f });
  {
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(4.0f, 4.0f);
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { -20.0f, 0.0f }, .linear_velocity = { 40.0f, 0.0f } });
    ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .density = 8.0f }, &box);
  }
  const f32 d = 0.4f;
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f * d);
  s32 columns = BENCHMARK_DEBUG ? 20 : 120;
  s32 rows = BENCHMARK_DEBUG ? 10 : 80;
  for (s32 i = 0; i < columns; ++i) {
    for (s32 j = 0; j < rows; ++j) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC, .start_asleep = true, .position = { (f32)i * d + 30.0f, ((f32)j - (f32)rows / 2.0f) * d } });
      ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    }
  }
}

// A motorised box tumbling a grid of small boxes
static void bench_tumbler(ek_phys2d_world_t *w) {
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 10.0f } });
    ek_phys2d_shape_desc_t sd = { .density = 50.0f };
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_offset_box(0.5f, 10.0f, (ek_vec2_t){ 10.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
    polygon = ek_phys2d_poly_offset_box(0.5f, 10.0f, (ek_vec2_t){ -10.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
    polygon = ek_phys2d_poly_offset_box(10.0f, 0.5f, (ek_vec2_t){ 0.0f, 10.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
    polygon = ek_phys2d_poly_offset_box(10.0f, 0.5f, (ek_vec2_t){ 0.0f, -10.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body, .local_frame_a = { .p = { 0.0f, 10.0f } }, .local_frame_b = { .p = { 0.0f, 0.0f } } },
      .motor_speed = (EK_PI / 180.0f) * 25.0f, .max_motor_torque = 1e8f, .enable_motor = true });
  }
  s32 grid_count = BENCHMARK_DEBUG ? 20 : 45;
  ek_phys2d_polygon_t polygon = ek_phys2d_poly_box(0.125f, 0.125f);
  f32 y = -0.2f * (f32)grid_count + 10.0f;
  for (s32 i = 0; i < grid_count; ++i) {
    f32 x = -0.2f * (f32)grid_count;
    for (s32 j = 0; j < grid_count; ++j) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, NULL, &polygon);
      x += 0.4f;
    }
    y += 0.4f;
  }
}

// A kinematic drum with paddles churning small boxes, hit events on: pairs change constantly
static void bench_washer(ek_phys2d_world_t *w) {
  ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 }); // Box2D's ground, unused while the drum is kinematic
  {
    const f32 motor_speed = 25.0f;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_KINEMATIC, .position = { 0.0f, 10.0f }, .angular_velocity = (EK_PI / 180.0f) * motor_speed, .linear_velocity = { 0.001f, -0.002f } });
    const f32 r0 = 14.0f, r1 = 16.0f, r2 = 18.0f;
    f32 angle = EK_PI / 18.0f;
    ek_phys2d_rot_t q = { ek_cosf(angle), ek_sinf(angle) };
    ek_phys2d_rot_t qo = { ek_cosf(0.1f * angle), ek_sinf(0.1f * angle) };
    ek_vec2_t u1 = { 1.0f, 0.0f };
    for (s32 i = 0; i < 36; ++i) {
      ek_vec2_t u2 = i == 35 ? (ek_vec2_t){ 1.0f, 0.0f } : ek_phys2d_rot_vec(q, u1);
      {
        ek_vec2_t a1 = ek_phys2d_inv_rot_vec(qo, u1);
        ek_vec2_t a2 = ek_phys2d_rot_vec(qo, u2);
        ek_vec2_t points[4] = { ek_vec2_scale(a1, r1), ek_vec2_scale(a1, r2), ek_vec2_scale(a2, r1), ek_vec2_scale(a2, r2) };
        ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 4u, DEMO_LINEAR_SLOP);
        ek_phys2d_polygon_t polygon = ek_phys2d_poly_from_hull(&hull, 0.0f);
        ek_phys2d_shape_create_polygon(w, body, NULL, &polygon);
      }
      if (i % 9 == 0) {
        ek_vec2_t points[4] = { ek_vec2_scale(u1, r0), ek_vec2_scale(u1, r1), ek_vec2_scale(u2, r0), ek_vec2_scale(u2, r1) };
        ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 4u, DEMO_LINEAR_SLOP);
        ek_phys2d_polygon_t polygon = ek_phys2d_poly_from_hull(&hull, 0.0f);
        ek_phys2d_shape_create_polygon(w, body, NULL, &polygon);
      }
      u1 = u2;
    }
  }
  s32 grid_count = BENCHMARK_DEBUG ? 20 : 90;
  const f32 a = 0.1f;
  ek_phys2d_polygon_t polygon = ek_phys2d_poly_square(a);
  ek_phys2d_shape_desc_t sd = { .enable_hit_events = true };
  f32 y = -1.1f * a * (f32)grid_count + 10.0f;
  for (s32 i = 0; i < grid_count; ++i) {
    f32 x = -1.1f * a * (f32)grid_count;
    for (s32 j = 0; j < grid_count; ++j) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, &sd, &polygon);
      x += 2.1f * a;
    }
    y += 2.1f * a;
  }
}

// The tile floor and walls of Barrel, Compounds and Junkyard: count tiles across from x_start, wall_count up each side
static void bench_tile_bin(ek_phys2d_world_t *w, ek_phys2d_body_h ground, f32 x_start, s32 count, s32 wall_count) {
  const f32 grid_size = 1.0f;
  f32 y = 0.0f, x = x_start * grid_size;
  for (s32 i = 0; i < count; ++i) {
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.55f * grid_size, 0.5f * grid_size, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
    x += grid_size;
  }
  for (s32 side = 0; side < 2; ++side) {
    y = grid_size;
    x = (side == 0 ? x_start : -x_start) * grid_size;
    for (s32 i = 0; i < wall_count; ++i) {
      ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.5f * grid_size, 0.55f * grid_size, (ek_vec2_t){ x, y }, EK_PHYS2D_ROT_IDENTITY);
      ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
      y += grid_size;
    }
  }
}

// A kinematic pusher sweeping a bin of pentagons: returns the pusher
static ek_phys2d_body_h bench_junkyard(ek_phys2d_world_t *w) {
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    bench_tile_bin(w, ground, -80.0f, 161, 50);
  }
  const s32 column_count = 200;
  s32 row_count = BENCHMARK_DEBUG ? 2 : 40;
  const f32 radius = 0.25f;
  ek_phys2d_polygon_t polygon;
  {
    // Fibonacci sphere
    const f32 phi = EK_PI * (ek_sqrtf(5.0f) - 1.0f);
    ek_vec2_t points[5];
    for (s32 i = 0; i < 5; ++i) {
      ek_phys2d_rot_t cs = ek_phys2d_cos_sin(phi * (f32)i);
      points[i] = (ek_vec2_t){ radius * cs.c, radius * cs.s };
    }
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 5u, DEMO_LINEAR_SLOP);
    polygon = ek_phys2d_poly_from_hull(&hull, 0.0f);
  }
  f32 side = -0.1f;
  const f32 y_start = 15.0f;
  for (s32 i = 0; i < column_count; ++i) {
    f32 x = 1.5f * (2.0f * (f32)i - (f32)column_count) * radius;
    for (s32 j = 0; j < row_count; ++j) {
      f32 y = 4.0f * (f32)j * radius + y_start;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x + side, y } });
      side = -side;
      ek_phys2d_shape_create_polygon(w, body, NULL, &polygon);
    }
  }
  ek_phys2d_body_h pusher = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(2.0f, 4.0f, (ek_vec2_t){ 0.0f, 4.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, pusher, NULL, &box);
  return pusher;
}

static void bench_junkyard_step(ek_phys2d_world_t *w, ek_phys2d_body_h pusher, u32 step_count) {
  const f32 time_step = 1.0f / 60.0f;
  f32 time = time_step * (f32)step_count;
  ek_phys2d_rot_t cs = ek_phys2d_cos_sin(0.2f * time);
  ek_phys2d_transform_t target = { { 60.0f * cs.s, 0.0f }, EK_PHYS2D_ROT_IDENTITY };
  ek_phys2d_body_set_target_transform(w, pusher, target, time_step, true);
}

// ---------------------------------------------------------------------------
// Sleep: pyramids fall asleep; each step one is woken by making and removing a filter joint in it (the island splitter)

#define SLEEP_PYRAMID_COUNT 10

typedef struct {
  ek_phys2d_body_h body_a[SLEEP_PYRAMID_COUNT], body_b[SLEEP_PYRAMID_COUNT];
} sleep_data_t;

static void bench_sleep_pyramid(ek_phys2d_world_t *w, s32 base_count, f32 extent, f32 center_x, ek_phys2d_body_h *body_a, ek_phys2d_body_h *body_b) {
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(extent);
  for (s32 i = 0; i < base_count; ++i) {
    f32 y = (2.0f * (f32)i + 1.0f) * extent;
    for (s32 j = i; j < base_count; ++j) {
      f32 x = ((f32)i + 1.0f) * extent + 2.0f * (f32)(j - i) * extent + center_x;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .sleep_threshold = 1.0f, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, NULL, &box);
      if (i == 0 && j == 0) *body_a = body;
      else if (i == 1 && j == 1) *body_b = body; // rests on body A: the pair always touches
    }
  }
}

static void bench_sleep(ek_phys2d_world_t *w, sleep_data_t *d) {
  *d = (sleep_data_t){ 0 };
  s32 base_count = BENCHMARK_DEBUG ? 8 : 60;
  const f32 extent = 0.5f;
  f32 base_width = 2.0f * extent * (f32)base_count;
  f32 pitch = base_width + 8.0f * extent;
  f32 span = pitch * (f32)(SLEEP_PYRAMID_COUNT - 1);
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f * span + base_width, 1.0f);
    ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
  }
  for (s32 i = 0; i < SLEEP_PYRAMID_COUNT; ++i) {
    f32 center_x = -0.5f * span + (f32)i * pitch - 0.5f * base_width;
    bench_sleep_pyramid(w, base_count, extent, center_x, &d->body_a[i], &d->body_b[i]);
  }
}

static void bench_sleep_step(ek_phys2d_world_t *w, const sleep_data_t *d) {
  for (s32 i = 0; i < SLEEP_PYRAMID_COUNT; ++i) {
    if (ek_phys2d_body_is_awake(w, d->body_a[i])) continue;
    // Making and removing a joint engages the island splitter; removing it wakes the island
    ek_phys2d_joint_h joint = ek_phys2d_joint_create_filter(w, &(ek_phys2d_filter_joint_desc_t){ .base = { .body_a = d->body_a[i], .body_b = d->body_b[i] } });
    ek_phys2d_joint_destroy(w, joint, true);
    break; // one a step
  }
}

// The two triangles Barrel and Compounds make their bodies of
static void bench_compound_halves(ek_phys2d_polygon_t *left, ek_phys2d_polygon_t *right) {
  ek_vec2_t left_points[3] = { { -1.0f, 0.0f }, { 0.5f, 1.0f }, { 0.0f, 2.0f } };
  ek_phys2d_hull_t left_hull = ek_phys2d_hull_compute(left_points, 3u, DEMO_LINEAR_SLOP);
  *left = ek_phys2d_poly_from_hull(&left_hull, 0.0f);
  ek_vec2_t right_points[3] = { { 1.0f, 0.0f }, { -0.5f, 1.0f }, { 0.0f, 2.0f } };
  ek_phys2d_hull_t right_hull = ek_phys2d_hull_compute(right_points, 3u, DEMO_LINEAR_SLOP);
  *right = ek_phys2d_poly_from_hull(&right_hull, 0.0f);
}

// Each body a compound of two triangles, in Barrel's bin
static void bench_compounds(ek_phys2d_world_t *w) {
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    bench_tile_bin(w, ground, -40.0f, 81, 100);
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -800.0f, -80.0f }, { 800.0f, -80.0f } });
  }
  s32 column_count = BENCHMARK_DEBUG ? 10 : 20;
  s32 row_count = BENCHMARK_DEBUG ? 40 : 150;
  ek_phys2d_polygon_t left, right;
  bench_compound_halves(&left, &right);
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material = { .friction = 0.5f } };
  // Barrel's numbers: centery is computed before shift changes for compounds
  const f32 shift = 2.0f, extray = 0.25f;
  f32 side = 0.25f;
  f32 centerx = shift * (f32)column_count / 2.0f - 1.0f;
  f32 centery = 1.15f / 2.0f;
  const f32 y_start = 5.0f;
  for (s32 i = 0; i < column_count; ++i) {
    f32 x = (f32)i * shift - centerx;
    for (s32 j = 0; j < row_count; ++j) {
      f32 y = (f32)j * (shift + extray) + centery + y_start;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x + side, y } });
      side = -side;
      ek_phys2d_shape_create_polygon(w, body, &sd, &left);
      ek_phys2d_shape_create_polygon(w, body, &sd, &right);
    }
  }
}

// ---------------------------------------------------------------------------
// Queries: a sparse grid of static boxes in three categories, a settling pile with a kinematic paddle and static
// sensors in it; each step the same closest rays, circle casts and box overlaps, with the default filter and with a
// mask that hits one category in three.

#define QUERY_COUNT (BENCHMARK_DEBUG ? 100 : 1000)

typedef struct {
  ek_vec2_t origins[1000];
  ek_vec2_t translations[1000];
  ek_phys2d_body_h paddle;
  ek_phys2d_tree_stats_t stats;
  f32 extent, paddle_min_x, paddle_max_x;
  u32 random_state;
} query_data_t;

// Repeatable is all this needs to be
static f32 bench_query_random(query_data_t *d, f32 lower, f32 upper) {
  d->random_state = 1664525u * d->random_state + 1013904223u;
  f32 unit = (f32)(d->random_state >> 8) * (1.0f / 16777216.0f);
  return lower + (upper - lower) * unit;
}

static void bench_queries(ek_phys2d_world_t *w, query_data_t *d) {
  d->random_state = 1234u;
  f32 extent = BENCHMARK_DEBUG ? 100.0f : 500.0f;
  s32 cell_count = BENCHMARK_DEBUG ? 100 : 500;
  const f32 fill = 0.1f;
  // The pile keeps this part of the grid clear
  f32 pile_x = 0.4f * extent, pile_y = 0.3f * extent;
  ek_phys2d_aabb_t clear = { { pile_x - 10.0f, pile_y - 10.0f }, { pile_x + 50.0f, pile_y + 60.0f } };
  ek_phys2d_body_desc_t bd = { 0 };
  ek_phys2d_shape_desc_t sd = { 0 };
  for (s32 i = 0; i < cell_count; ++i) {
    f32 y = (f32)i;
    for (s32 j = 0; j < cell_count; ++j) {
      f32 x = (f32)j;
      f32 fill_test = bench_query_random(d, 0.0f, 1.0f);
      f32 ratio = bench_query_random(d, 1.0f, 5.0f);
      f32 half_width = bench_query_random(d, 0.05f, 0.25f);
      f32 orientation = bench_query_random(d, 0.0f, 1.0f);
      s32 category = (s32)bench_query_random(d, 0.0f, 2.999f);
      if (fill_test > fill) continue;
      if (clear.lower.x <= x && x <= clear.upper.x && clear.lower.y <= y && y <= clear.upper.y) continue;
      bd.position = (ek_vec2_t){ x, y };
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
      ek_phys2d_polygon_t box = orientation > 0.5f ? ek_phys2d_poly_box(ratio * half_width, half_width) : ek_phys2d_poly_box(half_width, ratio * half_width);
      sd.filter = (ek_phys_filter_t){ .category_bits = 1ull << category, .mask_bits = ~0ull };
      ek_phys2d_shape_create_polygon(w, body, &sd, &box);
    }
  }
  sd.filter = (ek_phys_filter_t){ .category_bits = 1u, .mask_bits = ~0ull };
  {
    // The pile's ground
    bd.position = (ek_vec2_t){ 0.0f, 0.0f };
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_segment(w, ground, &sd, &(ek_phys2d_segment_t){ { pile_x - 10.0f, pile_y }, { pile_x + 50.0f, pile_y } });
  }
  {
    // Static sensors in the pile. Box2D leaves their events off; ek turns a sensor's on when it is made, and these
    // touching ones would see each other
    ek_phys2d_polygon_t sensor_box = ek_phys2d_poly_square(2.0f);
    for (s32 i = 0; i < 8; ++i) {
      bd.position = (ek_vec2_t){ pile_x + 4.0f * (f32)i, pile_y + 2.0f };
      ek_phys2d_body_h sensor = ek_phys2d_body_create(w, &bd);
      ek_phys2d_shape_h shape = ek_phys2d_shape_create_polygon(w, sensor, &(ek_phys2d_shape_desc_t){ .is_sensor = true }, &sensor_box);
      ek_phys2d_shape_enable_sensor_events(w, shape, false);
    }
  }
  {
    // The pile, dropped just above the ground so it settles quickly
    s32 column_count = BENCHMARK_DEBUG ? 20 : 40;
    s32 row_count = BENCHMARK_DEBUG ? 25 : 50;
    const f32 spacing = 0.55f;
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.25f);
    bd.type = EK_PHYS_DYNAMIC;
    for (s32 i = 0; i < row_count; ++i) {
      for (s32 j = 0; j < column_count; ++j) {
        bd.position = (ek_vec2_t){ pile_x + spacing * (f32)j, pile_y + 1.0f + spacing * (f32)i };
        ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
        ek_phys2d_shape_create_polygon(w, body, &sd, &box);
      }
    }
  }
  {
    // A kinematic paddle sweeping through the bottom of the pile
    bd.type = EK_PHYS_KINEMATIC;
    bd.position = (ek_vec2_t){ pile_x - 5.0f, pile_y + 1.2f };
    bd.linear_velocity = (ek_vec2_t){ 5.0f, 0.0f };
    d->paddle = ek_phys2d_body_create(w, &bd);
    ek_phys2d_polygon_t paddle = ek_phys2d_poly_box(1.0f, 1.0f);
    ek_phys2d_shape_create_polygon(w, d->paddle, &sd, &paddle);
    d->paddle_min_x = pile_x - 5.0f;
    d->paddle_max_x = pile_x + 30.0f;
  }
  // Rays and casts cross the whole world; overlaps are centred on the origins
  for (s32 i = 0; i < QUERY_COUNT; ++i) {
    f32 x1 = bench_query_random(d, 0.0f, extent);
    f32 y1 = bench_query_random(d, 0.0f, extent);
    f32 x2 = bench_query_random(d, 0.0f, extent);
    f32 y2 = bench_query_random(d, 0.0f, extent);
    d->origins[i] = (ek_vec2_t){ x1, y1 };
    d->translations[i] = (ek_vec2_t){ x2 - x1, y2 - y1 };
  }
  d->stats = (ek_phys2d_tree_stats_t){ 0 };
  d->extent = extent;
}

static f32 bench_query_cast_closest(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  (void)shape;
  (void)point;
  (void)normal;
  *(f32 *)ctx = fraction;
  return fraction;
}

static bool bench_query_overlap_count(ek_phys2d_shape_h shape, void *ctx) {
  (void)shape;
  *(s32 *)ctx += 1;
  return true;
}

// The hit count of the step's queries
static s32 bench_queries_step(ek_phys2d_world_t *w, query_data_t *d) {
  // The paddle turns at the ends of its sweep
  ek_vec2_t paddle_position = ek_phys2d_body_get_position(w, d->paddle);
  if (paddle_position.x > d->paddle_max_x) ek_phys2d_body_set_linear_velocity(w, d->paddle, (ek_vec2_t){ -5.0f, 0.0f });
  else if (paddle_position.x < d->paddle_min_x) ek_phys2d_body_set_linear_velocity(w, d->paddle, (ek_vec2_t){ 5.0f, 0.0f });

  ek_phys_query_filter_t filters[2] = { ek_phys_query_filter_default(), ek_phys_query_filter_default() };
  filters[1].mask_bits = 1u;
  ek_vec2_t circle_center = { 0.0f, 0.0f };
  ek_phys2d_shape_proxy_t circle = ek_phys2d_make_proxy(&circle_center, 1u, 0.1f);
  s32 hit_count = 0;
  ek_phys2d_tree_stats_t stats = { 0 };
  for (u32 f = 0u; f < 2u; ++f) {
    ek_phys_query_filter_t filter = filters[f];
    for (s32 i = 0; i < QUERY_COUNT; ++i) {
      ek_phys2d_ray_result_t result = ek_phys2d_world_cast_ray_closest(w, d->origins[i], d->translations[i], filter);
      stats.node_visits += result.node_visits;
      stats.leaf_visits += result.leaf_visits;
      hit_count += result.hit ? 1 : 0;
    }
    for (s32 i = 0; i < QUERY_COUNT; ++i) {
      f32 fraction = 1.0f;
      ek_phys2d_tree_stats_t cast = ek_phys2d_world_cast_shape(w, d->origins[i], &circle, d->translations[i], filter, bench_query_cast_closest, &fraction);
      stats.node_visits += cast.node_visits;
      stats.leaf_visits += cast.leaf_visits;
      hit_count += fraction < 1.0f ? 1 : 0;
    }
    for (s32 i = 0; i < QUERY_COUNT; ++i) {
      s32 overlap_count = 0;
      ek_vec2_t o = d->origins[i];
      ek_phys2d_aabb_t box = { { o.x + -5.0f, o.y + -5.0f }, { o.x + 5.0f, o.y + 5.0f } }; // Box2D's box about the origin
      ek_phys2d_tree_stats_t overlap = ek_phys2d_world_overlap_aabb(w, box, filter, bench_query_overlap_count, &overlap_count);
      stats.node_visits += overlap.node_visits;
      stats.leaf_visits += overlap.leaf_visits;
      hit_count += overlap_count;
    }
  }
  d->stats.node_visits += stats.node_visits;
  d->stats.leaf_visits += stats.leaf_visits;
  return hit_count;
}
