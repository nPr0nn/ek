// Joints / Door: a heavy door on a springy revolute joint with limits; a huge impulse shows how far the joint
// stretches (its translation error) for a given stiffness.

typedef struct {
  ek_phys2d_body_h door;
  ek_phys2d_joint_h joint;
  f32 impulse, translation_error;
  f32 joint_hertz, joint_damping_ratio;
  bool enable_limit;
} door_t;

static void door_create(demo_ctx_t *c) {
  door_t *s = DEMO_STATE(door_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 4.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, 0.0f } });

  s->enable_limit = true;
  s->impulse = 50000.0f;
  s->translation_error = 0.0f;
  s->joint_hertz = 240.0f;
  s->joint_damping_ratio = 1.0f;

  s->door = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 1.5f }, .zero_gravity_scale = true });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.1f, 1.5f);
  ek_phys2d_shape_create_polygon(w, s->door, &(ek_phys2d_shape_desc_t){ .density = 1000.0f }, &box);

  s->joint = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = ground, .body_b = s->door,
              .local_frame_a = { .p = { 0.0f, 0.0f } }, .local_frame_b = { .p = { 0.0f, -1.5f } },
              .constraint_hertz = s->joint_hertz, .constraint_damping_ratio = s->joint_damping_ratio },
    .target_angle = 0.0f,
    .enable_spring = true,
    .hertz = 1.0f,
    .damping_ratio = 0.5f,
    .motor_speed = 0.0f,
    .max_motor_torque = 0.0f,
    .enable_motor = false,
    .lower_angle = -0.5f * EK_PI,
    .upper_angle = 0.5f * EK_PI,
    .enable_limit = s->enable_limit,
  });
}

enum { DOOR_IMPULSE, DOOR_MAGNITUDE, DOOR_HERTZ, DOOR_DAMPING, DOOR_LIMIT };

static void door_changed(demo_ctx_t *c, u32 param) {
  door_t *s = DEMO_STATE(door_t, c);
  ek_phys2d_world_t *w = c->world;
  if (param == DOOR_IMPULSE) {
    ek_vec2_t p = ek_phys2d_body_world_point(w, s->door, (ek_vec2_t){ 0.0f, 1.5f });
    ek_phys2d_body_apply_linear_impulse(w, s->door, (ek_vec2_t){ s->impulse, 0.0f }, p, true);
    s->translation_error = 0.0f;
  } else if (param == DOOR_HERTZ || param == DOOR_DAMPING) {
    ek_phys2d_joint_set_constraint_tuning(w, s->joint, s->joint_hertz, s->joint_damping_ratio);
  } else if (param == DOOR_LIMIT) {
    ek_phys2d_revolute_enable_limit(w, s->joint, s->enable_limit);
  }
}

static void door_step(demo_ctx_t *c) {
  door_t *s = DEMO_STATE(door_t, c);
  demo_world_step(c);
  demo_draw_point(c, ek_phys2d_body_world_point(c->world, s->door, (ek_vec2_t){ 0.0f, 1.5f }), 5.0f, 0xBDB76B);
  f32 translation_error = ek_phys2d_joint_get_linear_separation(c->world, s->joint);
  if (translation_error > s->translation_error) s->translation_error = translation_error;
  demo_text(c, "translation error = {}", sp_fmt_str(demo_g(c, s->translation_error)));
}

static const demo_param_t DOOR_PARAMS[] = {
  DEMO_PARAM_BUTTON("impulse"),
  DEMO_PARAM_F32(door_t, impulse, "magnitude", 1000.0f, 100000.0f),
  DEMO_PARAM_F32(door_t, joint_hertz, "hertz", 15.0f, 480.0f),
  DEMO_PARAM_F32(door_t, joint_damping_ratio, "damping", 0.0f, 10.0f),
  DEMO_PARAM_BOOL(door_t, enable_limit, "limit"),
};

static const demo_def_t DEMO_DOOR = {
  .category = "Joints",
  .name = "Door",
  .help = "A heavy door on a springy hinge: a huge impulse shows how far the joint stretches.",
  .state_size = sizeof(door_t),
  .params = DEMO_PARAMS(DOOR_PARAMS),
  .create = door_create,
  .step = door_step,
  .changed = door_changed,
};
