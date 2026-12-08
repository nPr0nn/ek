// Shapes / Wind: a hanging chain of shapes on springy revolute joints, pushed by wind with drag and lift.
enum { WIND_MAX_COUNT = 60 };
enum { WIND_CIRCLE = 0, WIND_CAPSULE, WIND_BOX };

typedef struct {
  s32 shape_type;
  ek_vec2_t wind;
  f32 drag;
  f32 lift;
  ek_vec2_t noise;
  ek_phys2d_body_h ground;
  ek_phys2d_body_h bodies[WIND_MAX_COUNT];
  s32 count;
} wind_t;

static void wind_scene(demo_ctx_t *c) {
  wind_t *s = DEMO_STATE(wind_t, c);
  ek_phys2d_world_t *w = c->world;
  for (s32 i = 0; i < WIND_MAX_COUNT; ++i) {
    if (!ek_phys2d_body_is_null(s->bodies[i])) {
      ek_phys2d_body_destroy(w, s->bodies[i]);
      s->bodies[i] = (ek_phys2d_body_h){ 0 };
    }
  }
  f32 radius = 0.1f;
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, radius };
  ek_phys2d_capsule_t capsule = { { 0.0f, -radius }, { 0.0f, radius }, 0.25f * radius };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.25f * radius, 1.25f * radius);
  ek_phys2d_revolute_joint_desc_t jd = {
    .base = { .body_a = s->ground, .local_frame_a.p = { 0.0f, 2.0f + radius }, .draw_scale = 0.1f },
    .hertz = 0.1f,
    .damping_ratio = 0.0f,
    .enable_spring = true,
  };
  ek_phys2d_shape_desc_t sd = { .density = 20.0f };
  for (s32 i = 0; i < s->count; ++i) {
    s->bodies[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 2.0f - 2.0f * radius * (f32)i },
                                                              .gravity_scale = 0.5f, .disable_sleep = true });
    if (s->shape_type == WIND_CIRCLE) ek_phys2d_shape_create_circle(w, s->bodies[i], &sd, &circle);
    else if (s->shape_type == WIND_CAPSULE) ek_phys2d_shape_create_capsule(w, s->bodies[i], &sd, &capsule);
    else ek_phys2d_shape_create_polygon(w, s->bodies[i], &sd, &box);
    jd.base.body_b = s->bodies[i];
    jd.base.local_frame_b.p = (ek_vec2_t){ 0.0f, radius };
    ek_phys2d_joint_create_revolute(w, &jd);
    jd.base.body_a = s->bodies[i];
    jd.base.local_frame_a.p = (ek_vec2_t){ 0.0f, -radius };
  }
}

static void wind_create(demo_ctx_t *c) {
  wind_t *s = DEMO_STATE(wind_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 1.0f };
  c->camera_zoom = 2.0f;
  s->ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  EK_MEM_ZERO(s->bodies, sizeof(s->bodies));
  s->shape_type = WIND_CAPSULE;
  s->wind = (ek_vec2_t){ 6.0f, 0.0f };
  s->drag = 1.0f;
  s->lift = 0.75f;
  s->count = 10;
  s->noise = (ek_vec2_t){ 0.0f, 0.0f };
  wind_scene(c);
}

static void wind_changed(demo_ctx_t *c, u32 param) {
  if (param == 0u || param == 4u) wind_scene(c); // shape and count remake the chain; the others are read each step
}

static void wind_step(demo_ctx_t *c) {
  wind_t *s = DEMO_STATE(wind_t, c);
  ek_phys2d_world_t *w = c->world;
  if (c->time_step > 0.0f) {
    // length and unit vector, zero for tiny vectors
    f32 len_sq = s->wind.x * s->wind.x + s->wind.y * s->wind.y, speed = 0.0f;
    ek_vec2_t direction = { 0.0f, 0.0f };
    if (len_sq > 1000.0f * 1.17549435e-38f) {
      speed = ek_sqrtf(len_sq);
      f32 inv = 1.0f / speed;
      direction = (ek_vec2_t){ inv * s->wind.x, inv * s->wind.y };
    }
    ek_vec2_t d = ek_vec2_add(direction, s->noise);
    ek_vec2_t wind = { speed * d.x, speed * d.y };
    for (s32 i = 0; i < s->count; ++i) {
      ek_phys2d_shape_h shapes[1];
      u32 n = ek_phys2d_body_get_shapes(w, s->bodies[i], shapes, 1u);
      for (u32 j = 0u; j < n; ++j) ek_phys2d_shape_apply_wind(w, shapes[j], wind, s->drag, s->lift, true);
    }
    ek_vec2_t r = demo_random_vec2(c, -0.3f, 0.3f);
    s->noise = ek_phys2d_lerp(s->noise, r, 0.05f);
    demo_draw_segment(c, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ 0.2f * wind.x, 0.2f * wind.y }, 0xFF00FF);
  }
  demo_world_step(c);
}

static const c8 *const WIND_SHAPES[] = { "Circle", "Capsule", "Box" };
static const demo_param_t WIND_PARAMS[] = {
  DEMO_PARAM_CHOICE(wind_t, shape_type, "Shape", WIND_SHAPES),
  DEMO_PARAM_F32(wind_t, wind.x, "Wind", -20.0f, 20.0f),
  DEMO_PARAM_F32(wind_t, drag, "Drag", 0.0f, 1.0f),
  DEMO_PARAM_F32(wind_t, lift, "Lift", 0.0f, 4.0f),
  DEMO_PARAM_S32(wind_t, count, "Count", 1, WIND_MAX_COUNT),
};

static const demo_def_t DEMO_WIND = {
  .category = "Shapes",
  .name = "Wind",
  .help = "Wind pushes the chain: drag along it, lift across it.",
  .state_size = sizeof(wind_t),
  .create = wind_create,
  .step = wind_step,
  .changed = wind_changed,
  .params = DEMO_PARAMS(WIND_PARAMS),
};
