// Joints / Separation: five joint types under huge gravity or impulses, showing how far each joint is pulled apart
// (linear and angular separation) and how its stiffness (constraint hertz and damping) pulls it back.

#define SEPARATION_COUNT 5

typedef struct {
  ek_phys2d_body_h bodies[SEPARATION_COUNT];
  ek_phys2d_joint_h joints[SEPARATION_COUNT];
  f32 impulse;
  f32 joint_hertz, joint_damping_ratio;
  f32 gravity_y;
} separation_t;

static void separation_create(demo_ctx_t *c) {
  separation_t *s = DEMO_STATE(separation_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });

  ek_vec2_t position = { -20.0f, 10.0f };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .disable_sleep = true };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  u32 index = 0u;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    f32 length = 2.0f;
    ek_vec2_t pivot1 = { position.x, position.y + 1.0f + length };
    ek_vec2_t pivot2 = { position.x, position.y + 1.0f };
    s->joints[index] = ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot1) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot2) },
                .collide_connected = true },
      .length = length });
  }
  position.x += 10.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) },
                .collide_connected = true } });
  }
  position.x += 10.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) },
                .collide_connected = true } });
  }
  position.x += 10.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_weld(w, &(ek_phys2d_weld_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) },
                .collide_connected = true } });
  }
  position.x += 10.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) },
                .collide_connected = true },
      .hertz = 1.0f, .damping_ratio = 0.7f,
      .lower_translation = -1.0f, .upper_translation = 1.0f, .enable_limit = true,
      .enable_motor = true, .max_motor_torque = 10.0f, .motor_speed = 1.0f });
  }
  ++index;
  EK_ASSERT(index == SEPARATION_COUNT);

  s->impulse = 500.0f;
  s->joint_hertz = 60.0f;
  s->joint_damping_ratio = 2.0f;
  s->gravity_y = ek_phys2d_world_get_gravity(w).y;
}

enum { SEPARATION_GRAVITY, SEPARATION_MAGNITUDE, SEPARATION_HERTZ, SEPARATION_DAMPING, SEPARATION_IMPULSE };

static void separation_changed(demo_ctx_t *c, u32 param) {
  separation_t *s = DEMO_STATE(separation_t, c);
  ek_phys2d_world_t *w = c->world;
  if (param == SEPARATION_GRAVITY) {
    ek_vec2_t gravity = ek_phys2d_world_get_gravity(w);
    gravity.y = s->gravity_y;
    ek_phys2d_world_set_gravity(w, gravity);
  } else if (param == SEPARATION_HERTZ || param == SEPARATION_DAMPING) {
    for (u32 i = 0u; i < SEPARATION_COUNT; ++i) ek_phys2d_joint_set_constraint_tuning(w, s->joints[i], s->joint_hertz, s->joint_damping_ratio);
  } else if (param == SEPARATION_IMPULSE) {
    for (u32 i = 0u; i < SEPARATION_COUNT; ++i) {
      ek_vec2_t p = ek_phys2d_body_world_point(w, s->bodies[i], (ek_vec2_t){ 1.0f, 1.0f });
      ek_phys2d_body_apply_linear_impulse(w, s->bodies[i], (ek_vec2_t){ s->impulse, -s->impulse }, p, true);
    }
  }
}

static void separation_step(demo_ctx_t *c) {
  separation_t *s = DEMO_STATE(separation_t, c);
  ek_phys2d_world_t *w = c->world;
  for (u32 i = 0u; i < SEPARATION_COUNT; ++i) {
    f32 linear = ek_phys2d_joint_get_linear_separation(w, s->joints[i]);
    f32 angular = ek_phys2d_joint_get_angular_separation(w, s->joints[i]);
    ek_phys2d_transform_t frame = ek_phys2d_joint_get_local_frame_a(w, s->joints[i]);
    demo_draw_string(c, frame.p, 0xFFFFFF, "{} m, {} deg", sp_fmt_str(demo_f(c, linear, 2)), sp_fmt_str(demo_f(c, (180.0f * angular / EK_PI), 1)));
  }
  demo_world_step(c);
}

static const demo_param_t SEPARATION_PARAMS[] = {
  DEMO_PARAM_F32(separation_t, gravity_y, "gravity", -500.0f, 500.0f),
  DEMO_PARAM_F32(separation_t, impulse, "magnitude", 0.0f, 1000.0f),
  DEMO_PARAM_F32(separation_t, joint_hertz, "hertz", 15.0f, 120.0f),
  DEMO_PARAM_F32(separation_t, joint_damping_ratio, "damping", 0.0f, 10.0f),
  DEMO_PARAM_BUTTON("impulse"),
};

static const demo_def_t DEMO_SEPARATION = {
  .category = "Joints",
  .name = "Separation",
  .help = "How far joints are pulled apart under huge gravity or impulses, and their stiffness pulling them back.",
  .state_size = sizeof(separation_t),
  .params = DEMO_PARAMS(SEPARATION_PARAMS),
  .create = separation_create,
  .step = separation_step,
  .changed = separation_changed,
};
