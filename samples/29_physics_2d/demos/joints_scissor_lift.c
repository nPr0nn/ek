// Joints / Scissor Lift: a scissor lift of capsules on stiff revolute and wheel joints, raised by a distance joint's
// motor, carrying a car.

typedef struct {
  ek_phys2d_joint_h lift_joint;
  f32 motor_force, motor_speed;
  bool enable_motor;
} scissor_lift_t;

static void scissor_lift_create(demo_ctx_t *c) {
  scissor_lift_t *s = DEMO_STATE(scissor_lift_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 9.0f };
  c->camera_zoom = 25.0f * 0.4f;
  c->sub_steps = 8;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .sleep_threshold = 0.01f };
  ek_phys2d_capsule_t capsule = { { -2.5f, 0.0f }, { 2.5f, 0.0f }, 0.15f };

  ek_phys2d_body_h base1 = ground, base2 = ground;
  ek_vec2_t base_anchor1 = { -2.5f, 0.2f };
  ek_vec2_t base_anchor2 = { 2.5f, 0.2f };
  f32 y = 0.5f;
  ek_phys2d_body_h link1 = EK_PHYS2D_NULL_BODY;
  s32 n = 3;
  f32 constraint_damping_ratio = 20.0f;
  f32 constraint_hertz = 240.0f;

  for (s32 i = 0; i < n; ++i) {
    bd.position = (ek_vec2_t){ 0.0f, y };
    bd.rotation = ek_phys2d_rot_make(0.15f);
    ek_phys2d_body_h body1 = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_capsule(w, body1, NULL, &capsule);

    bd.position = (ek_vec2_t){ 0.0f, y };
    bd.rotation = ek_phys2d_rot_make(-0.15f);
    ek_phys2d_body_h body2 = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_capsule(w, body2, NULL, &capsule);

    if (i == 1) link1 = body2;

    ek_phys2d_revolute_joint_desc_t rd = {
      .base = { .body_a = base1, .body_b = body1,
                .local_frame_a = { .p = base_anchor1 }, .local_frame_b = { .p = { -2.5f, 0.0f } },
                .collide_connected = i == 0,
                .constraint_damping_ratio = constraint_damping_ratio, .constraint_hertz = constraint_hertz },
    };
    ek_phys2d_joint_create_revolute(w, &rd);

    if (i == 0) {
      ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
        .base = { .body_a = base2, .body_b = body2,
                  .local_frame_a = { .p = base_anchor2 }, .local_frame_b = { .p = { 2.5f, 0.0f } },
                  .collide_connected = true,
                  .constraint_damping_ratio = constraint_damping_ratio, .constraint_hertz = constraint_hertz },
        .disable_spring = true });
    } else {
      rd.base.body_a = base2;
      rd.base.body_b = body2;
      rd.base.local_frame_a.p = base_anchor2;
      rd.base.local_frame_b.p = (ek_vec2_t){ 2.5f, 0.0f };
      rd.base.collide_connected = false;
      ek_phys2d_joint_create_revolute(w, &rd);
    }

    rd.base.body_a = body1;
    rd.base.body_b = body2;
    rd.base.local_frame_a.p = (ek_vec2_t){ 0.0f, 0.0f };
    rd.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
    rd.base.collide_connected = false;
    ek_phys2d_joint_create_revolute(w, &rd);

    base1 = body2;
    base2 = body1;
    base_anchor1 = (ek_vec2_t){ -2.5f, 0.0f };
    base_anchor2 = (ek_vec2_t){ 2.5f, 0.0f };
    y += 1.0f;
  }

  bd.position = (ek_vec2_t){ 0.0f, y };
  bd.rotation = EK_PHYS2D_ROT_IDENTITY;
  ek_phys2d_body_h platform = ek_phys2d_body_create(w, &bd);
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(3.0f, 0.2f);
  ek_phys2d_shape_create_polygon(w, platform, NULL, &box);

  ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = platform, .body_b = base1,
              .local_frame_a = { .p = { -2.5f, -0.4f } }, .local_frame_b = { .p = base_anchor1 },
              .collide_connected = true,
              .constraint_damping_ratio = constraint_damping_ratio, .constraint_hertz = constraint_hertz } });
  ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
    .base = { .body_a = platform, .body_b = base2,
              .local_frame_a = { .p = { 2.5f, -0.4f } }, .local_frame_b = { .p = base_anchor2 },
              .collide_connected = true,
              .constraint_damping_ratio = constraint_damping_ratio, .constraint_hertz = constraint_hertz },
    .disable_spring = true });

  s->enable_motor = false;
  s->motor_speed = 0.25f;
  s->motor_force = 2000.0f;

  s->lift_joint = ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){
    .base = { .body_a = ground, .body_b = link1,
              .local_frame_a = { .p = { -2.5f, 0.2f } }, .local_frame_b = { .p = { 0.5f, 0.0f } } },
    .enable_spring = true,
    .min_length = 0.2f,
    .max_length = 5.5f,
    .enable_limit = true,
    .enable_motor = s->enable_motor,
    .motor_speed = s->motor_speed,
    .max_motor_force = s->motor_force,
  });

  car_t car;
  car_spawn(&car, w, (ek_vec2_t){ 0.0f, y + 2.0f }, 1.0f, 3.0f, 0.7f, 0.0f, NULL);
}

enum { SCISSOR_MOTOR, SCISSOR_FORCE, SCISSOR_SPEED };

static void scissor_lift_changed(demo_ctx_t *c, u32 param) {
  scissor_lift_t *s = DEMO_STATE(scissor_lift_t, c);
  ek_phys2d_world_t *w = c->world;
  if (param == SCISSOR_MOTOR) ek_phys2d_distance_enable_motor(w, s->lift_joint, s->enable_motor);
  else if (param == SCISSOR_FORCE) ek_phys2d_distance_set_max_motor_force(w, s->lift_joint, s->motor_force);
  else ek_phys2d_distance_set_target_motor_speed(w, s->lift_joint, s->motor_speed);
  ek_phys2d_joint_wake_bodies(w, s->lift_joint);
}

static const demo_param_t SCISSOR_LIFT_PARAMS[] = {
  DEMO_PARAM_BOOL(scissor_lift_t, enable_motor, "Motor"),
  DEMO_PARAM_F32(scissor_lift_t, motor_force, "Max Force", 0.0f, 3000.0f),
  DEMO_PARAM_F32(scissor_lift_t, motor_speed, "Speed", -0.3f, 0.3f),
};

static const demo_def_t DEMO_SCISSOR_LIFT = {
  .category = "Joints",
  .name = "Scissor Lift",
  .help = "A scissor lift on stiff joints, raised by a distance joint's motor: turn the motor on.",
  .state_size = sizeof(scissor_lift_t),
  .params = DEMO_PARAMS(SCISSOR_LIFT_PARAMS),
  .create = scissor_lift_create,
  .changed = scissor_lift_changed,
};
