// Joints / Wheel: a capsule on a wheel joint: a springy diagonal axis with limits, and a motor spinning it.

typedef struct {
  ek_phys2d_joint_h joint;
  f32 hertz, damping_ratio;
  f32 motor_speed, motor_torque;
  bool enable_spring, enable_motor, enable_limit;
} wheel_t;

static void wheel_create(demo_ctx_t *c) {
  wheel_t *s = DEMO_STATE(wheel_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
  c->camera_zoom = 25.0f * 0.15f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });

  s->enable_spring = true;
  s->enable_limit = true;
  s->enable_motor = true;
  s->motor_speed = 2.0f;
  s->motor_torque = 5.0f;
  s->hertz = 1.0f;
  s->damping_ratio = 0.7f;

  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 10.25f } });
  ek_phys2d_capsule_t capsule = { { 0.0f, -0.5f }, { 0.0f, 0.5f }, 0.5f };
  ek_phys2d_shape_create_capsule(w, body, NULL, &capsule);

  ek_vec2_t pivot = { 0.0f, 10.0f };
  ek_vec2_t axis = ek_phys2d_normalize((ek_vec2_t){ 1.0f, 1.0f });
  s->joint = ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
    .base = { .body_a = ground, .body_b = body,
              .local_frame_a = { ek_phys2d_body_local_point(w, ground, pivot), { axis.x, axis.y } },
              .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) } },
    .motor_speed = s->motor_speed,
    .max_motor_torque = s->motor_torque,
    .enable_motor = s->enable_motor,
    .lower_translation = -3.0f,
    .upper_translation = 3.0f,
    .enable_limit = s->enable_limit,
    .hertz = s->hertz,
    .damping_ratio = s->damping_ratio,
  });
}

enum { WHEEL_LIMIT, WHEEL_MOTOR, WHEEL_TORQUE, WHEEL_SPEED, WHEEL_SPRING, WHEEL_HERTZ, WHEEL_DAMPING };

static bool wheel_visible(const demo_ctx_t *c, u32 param) {
  const wheel_t *s = (const wheel_t *)c->state;
  if (param == WHEEL_TORQUE || param == WHEEL_SPEED) return s->enable_motor;
  if (param >= WHEEL_HERTZ) return s->enable_spring;
  return true;
}

// Box2D's sample doesn't wake the bodies here
static void wheel_changed(demo_ctx_t *c, u32 param) {
  wheel_t *s = DEMO_STATE(wheel_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_joint_h j = s->joint;
  switch (param) {
    case WHEEL_LIMIT: ek_phys2d_wheel_enable_limit(w, j, s->enable_limit); break;
    case WHEEL_MOTOR: ek_phys2d_wheel_enable_motor(w, j, s->enable_motor); break;
    case WHEEL_TORQUE: ek_phys2d_wheel_set_max_motor_torque(w, j, s->motor_torque); break;
    case WHEEL_SPEED: ek_phys2d_wheel_set_target_motor_speed(w, j, s->motor_speed); break;
    case WHEEL_SPRING: ek_phys2d_wheel_enable_spring(w, j, s->enable_spring); break;
    case WHEEL_HERTZ: ek_phys2d_wheel_set_spring_hertz(w, j, s->hertz); break;
    default: ek_phys2d_wheel_set_spring_damping_ratio(w, j, s->damping_ratio); break;
  }
}

static void wheel_step(demo_ctx_t *c) {
  wheel_t *s = DEMO_STATE(wheel_t, c);
  demo_world_step(c);
  demo_text(c, "Motor Torque = {:>4}", sp_fmt_str(demo_f(c, ek_phys2d_wheel_get_current_motor_torque(c->world, s->joint), 1)));
}

static const demo_param_t WHEEL_PARAMS[] = {
  DEMO_PARAM_BOOL(wheel_t, enable_limit, "Limit"),
  DEMO_PARAM_BOOL(wheel_t, enable_motor, "Motor"),
  DEMO_PARAM_F32(wheel_t, motor_torque, "Torque", 0.0f, 20.0f),
  DEMO_PARAM_F32(wheel_t, motor_speed, "Speed", -20.0f, 20.0f),
  DEMO_PARAM_BOOL(wheel_t, enable_spring, "Spring"),
  DEMO_PARAM_F32(wheel_t, hertz, "Hertz", 0.0f, 10.0f),
  DEMO_PARAM_F32(wheel_t, damping_ratio, "Damping", 0.0f, 2.0f),
};

static const demo_def_t DEMO_WHEEL = {
  .category = "Joints",
  .name = "Wheel",
  .help = "A capsule on a wheel joint: a springy axis with limits and a motor.",
  .state_size = sizeof(wheel_t),
  .params = DEMO_PARAMS(WHEEL_PARAMS),
  .create = wheel_create,
  .step = wheel_step,
  .changed = wheel_changed,
  .visible = wheel_visible,
};
