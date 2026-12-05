// Events / Sensor Funnel: ragdolls or donuts tumble down a funnel past spinning paddles; a sensor at the bottom
// destroys whatever reaches it, and new ones keep coming.

#define FUNNEL_COUNT 32

typedef struct {
  human_t humans[FUNNEL_COUNT];
  donut_t donuts[FUNNEL_COUNT];
  bool is_spawned[FUNNEL_COUNT];
  s32 choice; // 0 donut, 1 human (the radio buttons)
  s32 type;   // the kind on screen
  f32 wait;
  f32 side;
} sensor_funnel_t;

static const c8 *const FUNNEL_TYPES[] = { "donut", "human" };

static void sensor_funnel_create_element(demo_ctx_t *c, sensor_funnel_t *s) {
  s32 index = -1;
  for (s32 i = 0; i < FUNNEL_COUNT; ++i) {
    if (!s->is_spawned[i]) { index = i; break; }
  }
  if (index == -1) return;
  ek_vec2_t center = { s->side, 29.5f };
  if (s->type == 0) {
    donut_t *d = &s->donuts[index];
    donut_create(d, c->world, center, 1.0f, 0, true, d);
  } else {
    human_t *h = &s->humans[index];
    human_create(h, c->world, center, 2.0f, 0.05f, 6.0f, 0.5f, index + 1, h, true);
    human_enable_sensor_events(h, c->world, true);
  }
  s->is_spawned[index] = true;
  s->side = -s->side;
}

static void sensor_funnel_destroy_element(demo_ctx_t *c, sensor_funnel_t *s, s32 index) {
  if (s->type == 0) donut_destroy(&s->donuts[index], c->world);
  else human_destroy(&s->humans[index], c->world);
  s->is_spawned[index] = false;
}

static void sensor_funnel_clear(demo_ctx_t *c, sensor_funnel_t *s) {
  for (s32 i = 0; i < FUNNEL_COUNT; ++i) {
    if (s->is_spawned[i]) sensor_funnel_destroy_element(c, s, i);
  }
}

static void sensor_funnel_create(demo_ctx_t *c) {
  sensor_funnel_t *s = DEMO_STATE(sensor_funnel_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 1.333f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  static const ek_vec2_t points[] = {
    { -16.8672504f, 31.088623f },  { 16.8672485f, 31.088623f },     { 16.8672485f, 17.1978741f },
    { 8.26824951f, 11.906374f },   { 16.8672485f, 11.906374f },     { 16.8672485f, -0.661376953f },
    { 8.26824951f, -5.953125f },   { 16.8672485f, -5.953125f },     { 16.8672485f, -13.229126f },
    { 3.63799858f, -23.151123f },  { 3.63799858f, -31.088623f },    { -3.63800049f, -31.088623f },
    { -3.63800049f, -23.151123f }, { -16.8672504f, -13.229126f },   { -16.8672504f, -5.953125f },
    { -8.26825142f, -5.953125f },  { -16.8672504f, -0.661376953f }, { -16.8672504f, 11.906374f },
    { -8.26825142f, 11.906374f },  { -16.8672504f, 17.1978741f },
  };
  ek_phys_material_t material = { .friction = 0.2f };
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){
    .points = points, .count = (u32)EK_ARRAY_COUNT(points), .is_loop = true, .materials = &material, .material_count = 1u });

  // Three paddles turned by motors, alternating direction
  f32 sign = 1.0f, y = 14.0f;
  for (u32 i = 0u; i < 3u; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, y } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(6.0f, 0.5f);
    ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .material = { .friction = 0.1f, .restitution = 1.0f }, .density = 1.0f }, &box);
    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body, .local_frame_a.p = { 0.0f, y } },
      .max_motor_torque = 200.0f,
      .motor_speed = 2.0f * sign,
      .enable_motor = true,
    });
    y -= 14.0f;
    sign = -sign;
  }

  // The sensor at the bottom
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(4.0f, 1.0f, (ek_vec2_t){ 0.0f, -30.5f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, &(ek_phys2d_shape_desc_t){ .is_sensor = true, .enable_sensor_events = true }, &box);

  s->wait = 0.5f;
  s->side = -15.0f;
  s->type = 1;
  s->choice = 1;
  for (u32 i = 0u; i < FUNNEL_COUNT; ++i) s->is_spawned[i] = false;
  EK_MEM_ZERO(s->humans, sizeof(s->humans));
  sensor_funnel_create_element(c, s);
}

static void sensor_funnel_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  sensor_funnel_t *s = DEMO_STATE(sensor_funnel_t, c);
  sensor_funnel_clear(c, s);
  s->type = s->choice;
}

static void sensor_funnel_step(demo_ctx_t *c) {
  sensor_funnel_t *s = DEMO_STATE(sensor_funnel_t, c);
  demo_world_step(c);

  bool deferred[FUNNEL_COUNT] = { 0 };
  ek_phys2d_sensor_events_t ev = ek_phys2d_world_sensor_events(c->world);
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    ek_phys2d_body_h body = ek_phys2d_shape_get_body(c->world, ev.begin_events[i].visitor_shape);
    void *user = ek_phys2d_body_get_user_data(c->world, body);
    if (!user) continue;
    s32 index = s->type == 0 ? (s32)((donut_t *)user - s->donuts) : (s32)((human_t *)user - s->humans);
    EK_ASSERT(0 <= index && index < FUNNEL_COUNT);
    deferred[index] = true;
  }
  for (s32 i = 0; i < FUNNEL_COUNT; ++i) {
    if (deferred[i]) sensor_funnel_destroy_element(c, s, i);
  }

  if (c->hertz > 0.0f && !c->pause) {
    s->wait -= 1.0f / c->hertz;
    if (s->wait < 0.0f) {
      sensor_funnel_create_element(c, s);
      s->wait += 0.5f;
    }
  }
}

static const demo_param_t SENSOR_FUNNEL_PARAMS[] = {
  DEMO_PARAM_CHOICE(sensor_funnel_t, choice, "Element", FUNNEL_TYPES),
};

static const demo_def_t DEMO_SENSOR_FUNNEL = {
  .category = "Events",
  .name = "Sensor Funnel",
  .help = "Ragdolls or donuts fall past motorised paddles; the sensor at the bottom removes them.",
  .state_size = sizeof(sensor_funnel_t),
  .params = DEMO_PARAMS(SENSOR_FUNNEL_PARAMS),
  .create = sensor_funnel_create,
  .step = sensor_funnel_step,
  .changed = sensor_funnel_changed,
};
