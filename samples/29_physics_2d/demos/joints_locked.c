// Joints / Locked Joints: six boxes on different joints (distance, motor, prismatic, revolute, weld, wheel), each
// also held by motion locks you switch: linear x, linear y, fixed rotation. L pushes the first box.

#define LOCKED_COUNT 6

typedef struct {
  ek_phys2d_body_h lock_ground;
  ek_phys2d_body_h bodies[LOCKED_COUNT];
  ek_phys2d_joint_h locks[LOCKED_COUNT];
  bool linear_x, linear_y, fixed_rotation;
} locked_t;

static void locked_apply_locks(demo_ctx_t *c, locked_t *s) {
  demo_motion_lock_t flags = { s->linear_x, s->linear_y, s->fixed_rotation };
  for (u32 i = 0u; i < LOCKED_COUNT; ++i) {
    if (ek_phys2d_joint_valid(c->world, s->locks[i])) ek_phys2d_joint_destroy(c->world, s->locks[i], true);
    s->locks[i] = demo_create_motion_lock(c, s->lock_ground, s->bodies[i], flags);
    ek_phys2d_body_set_awake(c->world, s->bodies[i], true);
  }
}

static void locked_create(demo_ctx_t *c) {
  locked_t *s = DEMO_STATE(locked_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.7f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  s->lock_ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_body_set_name(w, s->lock_ground, "lock ground");

  s->linear_x = false;
  s->linear_y = false;
  s->fixed_rotation = true;
  for (u32 i = 0u; i < LOCKED_COUNT; ++i) {
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
    s->locks[i] = EK_PHYS2D_NULL_JOINT;
  }

  ek_vec2_t position = { -12.5f, 10.0f };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  u32 index = 0u;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    f32 length = 2.0f;
    ek_vec2_t pivot1 = { position.x, position.y + 1.0f + length };
    ek_vec2_t pivot2 = { position.x, position.y + 1.0f };
    ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot1) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot2) } },
      .length = length });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_phys2d_joint_create_motor(w, &(ek_phys2d_motor_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index], .local_frame_a = { .p = position } },
      .max_velocity_force = 200.0f, .max_velocity_torque = 200.0f });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) } } });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) } } });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    ek_phys2d_joint_create_weld(w, &(ek_phys2d_weld_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) } },
      .angular_hertz = 1.0f, .angular_damping_ratio = 0.5f,
      .linear_hertz = 1.0f, .linear_damping_ratio = 0.5f });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    s->bodies[index] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bodies[index], NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[index],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->bodies[index], pivot) } },
      .hertz = 1.0f, .damping_ratio = 0.7f,
      .lower_translation = -1.0f, .upper_translation = 1.0f, .enable_limit = true,
      .enable_motor = true, .max_motor_torque = 10.0f, .motor_speed = 1.0f });
  }
  ++index;
  EK_ASSERT(index == LOCKED_COUNT);

  locked_apply_locks(c, s);
}

static void locked_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  locked_apply_locks(c, DEMO_STATE(locked_t, c));
}

static void locked_step(demo_ctx_t *c) {
  locked_t *s = DEMO_STATE(locked_t, c);
  // Box2D reads the key while drawing the controls, before the step
  if (demo_key_down(c, 'L')) ek_phys2d_body_apply_linear_impulse_to_center(c->world, s->bodies[0], (ek_vec2_t){ 100.0f, 0.0f }, true);
  demo_world_step(c);
}

static const demo_param_t LOCKED_PARAMS[] = {
  DEMO_PARAM_BOOL(locked_t, linear_x, "Lock Linear X"),
  DEMO_PARAM_BOOL(locked_t, linear_y, "Lock Linear Y"),
  DEMO_PARAM_BOOL(locked_t, fixed_rotation, "Fixed Rotation"),
};

static const demo_def_t DEMO_LOCKED_JOINTS = {
  .category = "Joints",
  .name = "Locked Joints",
  .help = "Boxes on six joint types, also held by switchable motion locks. L pushes the first box.",
  .state_size = sizeof(locked_t),
  .params = DEMO_PARAMS(LOCKED_PARAMS),
  .keys = "L",
  .create = locked_create,
  .step = locked_step,
  .changed = locked_changed,
};
