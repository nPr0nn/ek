// Joints / Motor Joint: a plank follows a moving kinematic target through a springy motor joint with capped force
// and torque; a small box is held to the ground by a second one.

typedef struct {
  ek_phys2d_body_h target, body;
  ek_phys2d_joint_h joint;
  ek_phys2d_transform_t transform;
  f32 time, speed;
  f32 max_force, max_torque;
} motor_joint_t;

static void motor_joint_create(demo_ctx_t *c) {
  motor_joint_t *s = DEMO_STATE(motor_joint_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 7.0f };
  c->camera_zoom = 25.0f * 0.4f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  s->transform = (ek_phys2d_transform_t){ { 0.0f, 8.0f }, EK_PHYS2D_ROT_IDENTITY };
  s->target = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .position = s->transform.p });

  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = s->transform.p });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(2.0f, 0.5f);
  ek_phys2d_shape_create_polygon(w, s->body, NULL, &box);
  s->max_force = 5000.0f;
  s->max_torque = 500.0f;
  s->joint = ek_phys2d_joint_create_motor(w, &(ek_phys2d_motor_joint_desc_t){
    .base = { .body_a = s->target, .body_b = s->body },
    .linear_hertz = 4.0f, .linear_damping_ratio = 0.7f,
    .angular_hertz = 4.0f, .angular_damping_ratio = 0.7f,
    .max_spring_force = s->max_force, .max_spring_torque = s->max_torque,
  });

  ek_vec2_t position = { -2.0f, 2.0f };
  ek_phys2d_body_h small_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = position });
  ek_phys2d_polygon_t square = ek_phys2d_poly_square(0.5f);
  ek_phys2d_shape_create_polygon(w, small_body, NULL, &square);
  ek_phys2d_joint_create_motor(w, &(ek_phys2d_motor_joint_desc_t){
    .base = { .body_a = ground, .body_b = small_body,
              .local_frame_a = { .p = ek_vec2_add(position, (ek_vec2_t){ 0.25f, 0.25f }) },
              .local_frame_b = { .p = { 0.25f, 0.25f } } },
    .linear_hertz = 7.5f, .linear_damping_ratio = 0.7f,
    .angular_hertz = 7.5f, .angular_damping_ratio = 0.7f,
    .max_spring_force = 500.0f, .max_spring_torque = 10.0f,
  });

  s->speed = 1.0f;
  s->time = 0.0f;
}

enum { MOTOR_SPEED, MOTOR_MAX_FORCE, MOTOR_MAX_TORQUE, MOTOR_IMPULSE };

static void motor_joint_changed(demo_ctx_t *c, u32 param) {
  motor_joint_t *s = DEMO_STATE(motor_joint_t, c);
  if (param == MOTOR_MAX_FORCE) ek_phys2d_motor_set_max_spring_force(c->world, s->joint, s->max_force);
  if (param == MOTOR_MAX_TORQUE) ek_phys2d_motor_set_max_spring_torque(c->world, s->joint, s->max_torque);
  if (param == MOTOR_IMPULSE) ek_phys2d_body_apply_linear_impulse_to_center(c->world, s->body, (ek_vec2_t){ 100.0f, 0.0f }, true);
}

static void motor_joint_step(demo_ctx_t *c) {
  motor_joint_t *s = DEMO_STATE(motor_joint_t, c);
  f32 time_step = c->time_step;
  if (time_step > 0.0f) {
    s->time += s->speed * time_step;
    ek_vec2_t linear_offset = { 6.0f * ek_sinf(2.0f * s->time), 8.0f + 4.0f * ek_sinf(1.0f * s->time) };
    f32 angular_offset = 2.0f * s->time;
    s->transform = (ek_phys2d_transform_t){ linear_offset, ek_phys2d_rot_make(angular_offset) };
    ek_phys2d_body_set_target_transform(c->world, s->target, s->transform, time_step, true);
  }
  demo_draw_transform(c, s->transform);
  demo_world_step(c);
  ek_vec2_t force = ek_phys2d_joint_get_constraint_force(c->world, s->joint);
  f32 torque = ek_phys2d_joint_get_constraint_torque(c->world, s->joint);
  demo_text(c, "force = {{{:>3}, {:>3}}}, torque = {:>3}", sp_fmt_str(demo_f(c, force.x, 0)), sp_fmt_str(demo_f(c, force.y, 0)), sp_fmt_str(demo_f(c, torque, 0)));
}

static const demo_param_t MOTOR_JOINT_PARAMS[] = {
  DEMO_PARAM_F32(motor_joint_t, speed, "Speed", -5.0f, 5.0f),
  DEMO_PARAM_F32(motor_joint_t, max_force, "Max Force", 0.0f, 10000.0f),
  DEMO_PARAM_F32(motor_joint_t, max_torque, "Max Torque", 0.0f, 10000.0f),
  DEMO_PARAM_BUTTON("Apply Impulse"),
};

static const demo_def_t DEMO_MOTOR_JOINT = {
  .category = "Joints",
  .name = "Motor Joint",
  .help = "A plank follows a moving target through a springy motor joint with capped force and torque.",
  .state_size = sizeof(motor_joint_t),
  .params = DEMO_PARAMS(MOTOR_JOINT_PARAMS),
  .create = motor_joint_create,
  .step = motor_joint_step,
  .changed = motor_joint_changed,
};
