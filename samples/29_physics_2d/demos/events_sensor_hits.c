// Events / Sensor Hits: a fast ball fired through thin static, kinematic and dynamic sensors; continuous collision
// lets bullets still register a sensor hit (B or the button launches, the checkbox makes it a bullet or not).

#define SENSOR_HITS_TRANSFORMS 20

typedef struct {
  ek_phys2d_shape_h static_sensor, kinematic_sensor, dynamic_sensor;
  ek_phys2d_body_h kinematic_body, dynamic_body;
  ek_phys2d_joint_h joint;
  ek_phys2d_body_h body;
  ek_phys2d_shape_h shape;
  s32 transform_count;
  ek_phys2d_transform_t transforms[SENSOR_HITS_TRANSFORMS];
  bool is_bullet;
  s32 begin_count, end_count;
} sensor_hits_t;

static void sensor_hits_launch(demo_ctx_t *c, sensor_hits_t *s) {
  if (s->body.v != 0u) ek_phys2d_body_destroy(c->world, s->body);
  s->transform_count = 0;
  s->begin_count = 0;
  s->end_count = 0;
  f32 speed = demo_random_float_range(c, 200.0f, 300.0f);
  s->body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { -26.7f, 6.0f }, .linear_velocity = { speed, 0.0f }, .is_bullet = s->is_bullet });
  s->shape = ek_phys2d_shape_create_circle(c->world, s->body, &(ek_phys2d_shape_desc_t){
    .enable_sensor_events = true, .material = { .friction = 0.8f, .rolling_resistance = 0.01f } }, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.25f });
}

static void sensor_hits_create(demo_ctx_t *c) {
  sensor_hits_t *s = DEMO_STATE(sensor_hits_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 7.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "ground" });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { 10.0f, 0.0f }, { 10.0f, 10.0f } });

  ek_phys2d_shape_desc_t sensor = { .is_sensor = true, .enable_sensor_events = true };
  ek_phys2d_segment_t segment = { { 0.0f, 0.0f }, { 0.0f, 10.0f } };
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "static sensor", .position = { -4.0f, 1.0f } });
  s->static_sensor = ek_phys2d_shape_create_segment(w, body, &sensor, &segment);

  s->kinematic_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .name = "kinematic sensor", .type = EK_PHYS_KINEMATIC, .position = { 0.0f, 1.0f }, .linear_velocity = { 0.5f, 0.0f } });
  s->kinematic_sensor = ek_phys2d_shape_create_segment(w, s->kinematic_body, &sensor, &segment);

  ek_vec2_t position = { 4.0f, 1.0f };
  s->dynamic_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "dynamic sensor", .type = EK_PHYS_DYNAMIC, .position = position });
  s->dynamic_sensor = ek_phys2d_shape_create_capsule(w, s->dynamic_body, &sensor, &(ek_phys2d_capsule_t){ { 0.0f, 1.0f }, { 0.0f, 9.0f }, 0.1f });
  ek_vec2_t pivot = { position.x + 0.0f, position.y + 6.0f };
  ek_phys2d_rot_t axis = { 1.0f, 0.0f };
  s->joint = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
    .base = { .body_a = ground, .body_b = s->dynamic_body,
              .local_frame_a = { ek_phys2d_body_local_point(w, ground, pivot), axis },
              .local_frame_b = { ek_phys2d_body_local_point(w, s->dynamic_body, pivot), axis } },
    .enable_motor = true, .max_motor_force = 1000.0f, .motor_speed = 0.5f });

  s->begin_count = s->end_count = 0;
  s->body = EK_PHYS2D_NULL_BODY;
  s->shape = EK_PHYS2D_NULL_SHAPE;
  s->transform_count = 0;
  s->is_bullet = true;
  sensor_hits_launch(c, s);
}

static void sensor_hits_changed(demo_ctx_t *c, u32 param) {
  if (param == 1u) sensor_hits_launch(c, DEMO_STATE(sensor_hits_t, c));
}

static void sensor_hits_collect(demo_ctx_t *c, sensor_hits_t *s, ek_phys2d_shape_h sensor) {
  ek_phys2d_shape_h visitors[5];
  u32 count = ek_phys2d_shape_get_sensor_data(c->world, sensor, visitors, 5u);
  for (u32 i = 0u; i < count && s->transform_count < SENSOR_HITS_TRANSFORMS; ++i) {
    s->transforms[s->transform_count++] = ek_phys2d_body_get_transform(c->world, ek_phys2d_shape_get_body(c->world, sensor));
  }
}

static void sensor_hits_step(demo_ctx_t *c) {
  sensor_hits_t *s = DEMO_STATE(sensor_hits_t, c);
  ek_phys2d_world_t *w = c->world;
  // Box2D polls B while drawing its controls, before the step: it launches every frame the key is down
  if (demo_key_down(c, 'B')) sensor_hits_launch(c, s);

  ek_vec2_t p = ek_phys2d_body_get_position(w, s->kinematic_body);
  if (p.x > 1.0f) ek_phys2d_body_set_linear_velocity(w, s->kinematic_body, (ek_vec2_t){ -0.5f, 0.0f });
  else if (p.x < -1.0f) ek_phys2d_body_set_linear_velocity(w, s->kinematic_body, (ek_vec2_t){ 0.5f, 0.0f });
  f32 x = ek_phys2d_prismatic_get_current_translation(w, s->joint);
  if (x > 1.0f) ek_phys2d_prismatic_set_target_motor_speed(w, s->joint, -0.5f);
  else if (x < -1.0f) ek_phys2d_prismatic_set_target_motor_speed(w, s->joint, 0.5f);
  demo_world_step(c);

  for (s32 i = 0; i < s->transform_count; ++i) demo_draw_transform(c, s->transforms[i]);
  ek_phys2d_sensor_events_t ev = ek_phys2d_world_sensor_events(w);
  s->begin_count += (s32)ev.begin_count;
  s->end_count += (s32)ev.end_count;
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    if (ek_phys2d_shape_valid(w, ev.begin_events[i].sensor_shape)) sensor_hits_collect(c, s, ev.begin_events[i].sensor_shape);
  }
  demo_text(c, "begin touch count = {}", sp_fmt_int(s->begin_count));
  demo_text(c, "end touch count = {}", sp_fmt_int(s->end_count));
}

static const demo_param_t SENSOR_HITS_PARAMS[] = {
  DEMO_PARAM_BOOL(sensor_hits_t, is_bullet, "Bullet"),
  DEMO_PARAM_BUTTON("Launch"),
};

static const demo_def_t DEMO_SENSOR_HITS = {
  .category = "Events",
  .name = "Sensor Hits",
  .help = "B or Launch fires a fast ball through thin sensors; bullets register the hits.",
  .keys = "B",
  .state_size = sizeof(sensor_hits_t),
  .params = DEMO_PARAMS(SENSOR_HITS_PARAMS),
  .create = sensor_hits_create,
  .step = sensor_hits_step,
  .changed = sensor_hits_changed,
};
