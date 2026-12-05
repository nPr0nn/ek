// Joints / Revolute: a pole on a revolute joint with a switchable limit, motor and spring (to a target angle), a
// ball to knock it, and a flap held up by a motor and a limit.

typedef struct {
  ek_phys2d_body_h ball;
  ek_phys2d_joint_h joint1, joint2;
  f32 motor_speed, motor_torque;
  f32 hertz, damping_ratio, target_degrees;
  bool enable_spring, enable_motor, enable_limit;
} revolute_t;

static void revolute_create(demo_ctx_t *c) {
  revolute_t *s = DEMO_STATE(revolute_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 15.5f };
  c->camera_zoom = 25.0f * 0.7f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t ground_box = ek_phys2d_poly_box(40.0f, 1.0f);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &ground_box);

  s->enable_spring = false;
  s->enable_limit = false;
  s->enable_motor = false;
  s->hertz = 2.0f;
  s->damping_ratio = 0.5f;
  s->target_degrees = 45.0f;
  s->motor_speed = 1.0f;
  s->motor_torque = 1000.0f;

  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -10.0f, 20.0f } });
    ek_phys2d_capsule_t capsule = { { 0.0f, -1.0f }, { 0.0f, 6.0f }, 0.5f };
    ek_phys2d_shape_create_capsule(w, body, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &capsule);
    ek_vec2_t pivot = { -10.0f, 20.5f };
    s->joint1 = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { ek_phys2d_body_local_point(w, ground, pivot), ek_phys2d_rot_make(0.5f * EK_PI) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) } },
      .target_angle = EK_PI * s->target_degrees / 180.0f,
      .enable_spring = s->enable_spring,
      .hertz = s->hertz,
      .damping_ratio = s->damping_ratio,
      .motor_speed = s->motor_speed,
      .max_motor_torque = s->motor_torque,
      .enable_motor = s->enable_motor,
      .lower_angle = -0.5f * EK_PI,
      .upper_angle = 0.05f * EK_PI,
      .enable_limit = s->enable_limit,
    });
    ek_phys2d_joint_set_constraint_tuning(w, s->joint1, 60.0f, 20.0f);
  }

  {
    s->ball = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 5.0f, 30.0f } });
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 2.0f };
    ek_phys2d_shape_create_circle(w, s->ball, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &circle);
  }

  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 20.0f, 10.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(10.0f, 0.5f, (ek_vec2_t){ -10.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &box);
    ek_vec2_t pivot = { 19.0f, 10.0f };
    s->joint2 = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) } },
      .lower_angle = -0.25f * EK_PI,
      .upper_angle = 0.0f * EK_PI,
      .enable_limit = true,
      .enable_motor = true,
      .motor_speed = 0.0f,
      .max_motor_torque = s->motor_torque,
    });
  }
}

enum { REVOLUTE_LIMIT, REVOLUTE_MOTOR, REVOLUTE_TORQUE, REVOLUTE_SPEED, REVOLUTE_SPRING, REVOLUTE_HERTZ,
       REVOLUTE_DAMPING, REVOLUTE_DEGREES };

static bool revolute_visible(const demo_ctx_t *c, u32 param) {
  const revolute_t *s = (const revolute_t *)c->state;
  if (param == REVOLUTE_TORQUE || param == REVOLUTE_SPEED) return s->enable_motor;
  if (param >= REVOLUTE_HERTZ) return s->enable_spring;
  return true;
}

static void revolute_changed(demo_ctx_t *c, u32 param) {
  revolute_t *s = DEMO_STATE(revolute_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_joint_h j = s->joint1;
  switch (param) {
    case REVOLUTE_LIMIT: ek_phys2d_revolute_enable_limit(w, j, s->enable_limit); break;
    case REVOLUTE_MOTOR: ek_phys2d_revolute_enable_motor(w, j, s->enable_motor); break;
    case REVOLUTE_TORQUE: ek_phys2d_revolute_set_max_motor_torque(w, j, s->motor_torque); break;
    case REVOLUTE_SPEED: ek_phys2d_revolute_set_target_motor_speed(w, j, s->motor_speed); break;
    case REVOLUTE_SPRING: ek_phys2d_revolute_enable_spring(w, j, s->enable_spring); break;
    case REVOLUTE_HERTZ: ek_phys2d_revolute_set_spring_hertz(w, j, s->hertz); break;
    case REVOLUTE_DAMPING: ek_phys2d_revolute_set_spring_damping_ratio(w, j, s->damping_ratio); break;
    default: ek_phys2d_revolute_set_target_angle(w, j, EK_PI * s->target_degrees / 180.0f); break;
  }
  ek_phys2d_joint_wake_bodies(w, j);
}

static void revolute_step(demo_ctx_t *c) {
  revolute_t *s = DEMO_STATE(revolute_t, c);
  demo_world_step(c);
  f32 angle1 = ek_phys2d_revolute_get_current_angle(c->world, s->joint1);
  demo_text(c, "Angle (Deg) 1 = {:>2}", sp_fmt_str(demo_f(c, angle1, 1)));
  demo_text(c, "Motor Torque 1 = {:>4}", sp_fmt_str(demo_f(c, ek_phys2d_revolute_get_current_motor_torque(c->world, s->joint1), 1)));
  demo_text(c, "Motor Torque 2 = {:>4}", sp_fmt_str(demo_f(c, ek_phys2d_revolute_get_current_motor_torque(c->world, s->joint2), 1)));
}

static const demo_param_t REVOLUTE_PARAMS[] = {
  DEMO_PARAM_BOOL(revolute_t, enable_limit, "Limit"),
  DEMO_PARAM_BOOL(revolute_t, enable_motor, "Motor"),
  DEMO_PARAM_F32(revolute_t, motor_torque, "Max Torque", 0.0f, 5000.0f),
  DEMO_PARAM_F32(revolute_t, motor_speed, "Speed", -20.0f, 20.0f),
  DEMO_PARAM_BOOL(revolute_t, enable_spring, "Spring"),
  DEMO_PARAM_F32(revolute_t, hertz, "Hertz", 0.0f, 30.0f),
  DEMO_PARAM_F32(revolute_t, damping_ratio, "Damping", 0.0f, 2.0f),
  DEMO_PARAM_F32(revolute_t, target_degrees, "Degrees", -180.0f, 180.0f),
};

static const demo_def_t DEMO_REVOLUTE = {
  .category = "Joints",
  .name = "Revolute",
  .help = "A pole on a revolute joint: switch its limit, motor and spring to a target angle.",
  .state_size = sizeof(revolute_t),
  .params = DEMO_PARAMS(REVOLUTE_PARAMS),
  .create = revolute_create,
  .step = revolute_step,
  .changed = revolute_changed,
  .visible = revolute_visible,
};
