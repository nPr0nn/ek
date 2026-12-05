// Joints / Prismatic: a box slides along a diagonal axis, with a switchable limit, motor and spring (to a target
// translation).

typedef struct {
  ek_phys2d_joint_h joint;
  f32 motor_speed, motor_force;
  f32 hertz, damping_ratio, translation;
  bool enable_spring, enable_motor, enable_limit;
} prismatic_t;

static void prismatic_create(demo_ctx_t *c) {
  prismatic_t *s = DEMO_STATE(prismatic_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });

  s->enable_spring = false;
  s->enable_limit = true;
  s->enable_motor = false;
  s->motor_speed = 2.0f;
  s->motor_force = 25.0f;
  s->hertz = 1.0f;
  s->damping_ratio = 0.5f;
  s->translation = 0.0f;

  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 10.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 2.0f);
  ek_phys2d_shape_create_polygon(w, body, NULL, &box);

  ek_vec2_t pivot = { 0.0f, 9.0f };
  ek_vec2_t axis = ek_phys2d_normalize((ek_vec2_t){ 1.0f, 1.0f });
  ek_phys2d_rot_t q = { axis.x, axis.y };
  s->joint = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
    .base = { .body_a = ground, .body_b = body,
              .local_frame_a = { ek_phys2d_body_local_point(w, ground, pivot), q },
              .local_frame_b = { ek_phys2d_body_local_point(w, body, pivot), q },
              .draw_scale = 2.0f },
    .motor_speed = s->motor_speed,
    .max_motor_force = s->motor_force,
    .enable_motor = s->enable_motor,
    .lower_translation = -10.0f,
    .upper_translation = 10.0f,
    .enable_limit = s->enable_limit,
    .enable_spring = s->enable_spring,
    .hertz = s->hertz,
    .damping_ratio = s->damping_ratio,
  });
}

enum { PRISMATIC_LIMIT, PRISMATIC_MOTOR, PRISMATIC_FORCE, PRISMATIC_SPEED, PRISMATIC_SPRING, PRISMATIC_HERTZ,
       PRISMATIC_DAMPING, PRISMATIC_TRANSLATION };

static bool prismatic_visible(const demo_ctx_t *c, u32 param) {
  const prismatic_t *s = (const prismatic_t *)c->state;
  if (param == PRISMATIC_FORCE || param == PRISMATIC_SPEED) return s->enable_motor;
  if (param >= PRISMATIC_HERTZ) return s->enable_spring;
  return true;
}

static void prismatic_changed(demo_ctx_t *c, u32 param) {
  prismatic_t *s = DEMO_STATE(prismatic_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_joint_h j = s->joint;
  switch (param) {
    case PRISMATIC_LIMIT: ek_phys2d_prismatic_enable_limit(w, j, s->enable_limit); break;
    case PRISMATIC_MOTOR: ek_phys2d_prismatic_enable_motor(w, j, s->enable_motor); break;
    case PRISMATIC_FORCE: ek_phys2d_prismatic_set_max_motor_force(w, j, s->motor_force); break;
    case PRISMATIC_SPEED: ek_phys2d_prismatic_set_target_motor_speed(w, j, s->motor_speed); break;
    case PRISMATIC_SPRING: ek_phys2d_prismatic_enable_spring(w, j, s->enable_spring); break;
    case PRISMATIC_HERTZ: ek_phys2d_prismatic_set_spring_hertz(w, j, s->hertz); break;
    case PRISMATIC_DAMPING: ek_phys2d_prismatic_set_spring_damping_ratio(w, j, s->damping_ratio); break;
    default: ek_phys2d_prismatic_set_target_translation(w, j, s->translation); break;
  }
  ek_phys2d_joint_wake_bodies(w, j);
}

static void prismatic_step(demo_ctx_t *c) {
  prismatic_t *s = DEMO_STATE(prismatic_t, c);
  demo_world_step(c);
  demo_text(c, "Motor Force = {:>4}", sp_fmt_str(demo_f(c, ek_phys2d_prismatic_get_current_motor_force(c->world, s->joint), 1)));
  demo_text(c, "Translation = {:>4}", sp_fmt_str(demo_f(c, ek_phys2d_prismatic_get_current_translation(c->world, s->joint), 1)));
  demo_text(c, "Speed = {:>4}", sp_fmt_str(demo_f(c, ek_phys2d_prismatic_get_current_speed(c->world, s->joint), 8)));
}

static const demo_param_t PRISMATIC_PARAMS[] = {
  DEMO_PARAM_BOOL(prismatic_t, enable_limit, "Limit"),
  DEMO_PARAM_BOOL(prismatic_t, enable_motor, "Motor"),
  DEMO_PARAM_F32(prismatic_t, motor_force, "Max Force", 0.0f, 200.0f),
  DEMO_PARAM_F32(prismatic_t, motor_speed, "Speed", -40.0f, 40.0f),
  DEMO_PARAM_BOOL(prismatic_t, enable_spring, "Spring"),
  DEMO_PARAM_F32(prismatic_t, hertz, "Hertz", 0.0f, 10.0f),
  DEMO_PARAM_F32(prismatic_t, damping_ratio, "Damping", 0.0f, 2.0f),
  DEMO_PARAM_F32(prismatic_t, translation, "Translation", -15.0f, 15.0f),
};

static const demo_def_t DEMO_PRISMATIC = {
  .category = "Joints",
  .name = "Prismatic",
  .help = "A box slides along an axis: switch its limit, motor and spring to a target translation.",
  .state_size = sizeof(prismatic_t),
  .params = DEMO_PARAMS(PRISMATIC_PARAMS),
  .create = prismatic_create,
  .step = prismatic_step,
  .changed = prismatic_changed,
  .visible = prismatic_visible,
};
