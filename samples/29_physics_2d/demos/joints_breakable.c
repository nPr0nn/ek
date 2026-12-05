// Joints / Breakable: six boxes on six joint types; a joint whose constraint force passes the break force is
// destroyed. Raise gravity to break them.

#define BREAKABLE_COUNT 6

typedef struct {
  ek_phys2d_joint_h joints[BREAKABLE_COUNT];
  f32 break_force;
  f32 gravity_y;
} breakable_t;

static void breakable_create(demo_ctx_t *c) {
  breakable_t *s = DEMO_STATE(breakable_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.7f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });

  for (u32 i = 0u; i < BREAKABLE_COUNT; ++i) s->joints[i] = EK_PHYS2D_NULL_JOINT;

  ek_vec2_t position = { -12.5f, 10.0f };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .disable_sleep = true };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  u32 index = 0u;

  {
    bd.position = position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    f32 length = 2.0f;
    ek_vec2_t pivot1 = { position.x, position.y + 1.0f + length };
    ek_vec2_t pivot2 = { position.x, position.y + 1.0f };
    s->joints[index] = ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot1) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot2) },
                .collide_connected = true },
      .length = length });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    s->joints[index] = ek_phys2d_joint_create_motor(w, &(ek_phys2d_motor_joint_desc_t){
      .base = { .body_a = ground, .body_b = body, .local_frame_a = { .p = position }, .collide_connected = true },
      .max_velocity_force = 1000.0f, .max_velocity_torque = 20.0f });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) },
                .collide_connected = true } });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) },
                .collide_connected = true } });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_weld(w, &(ek_phys2d_weld_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) },
                .collide_connected = true } });
  }
  position.x += 5.0f;
  ++index;

  {
    bd.position = position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    s->joints[index] = ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) },
                .collide_connected = true },
      .hertz = 1.0f, .damping_ratio = 0.7f,
      .lower_translation = -1.0f, .upper_translation = 1.0f, .enable_limit = true,
      .enable_motor = true, .max_motor_torque = 10.0f, .motor_speed = 1.0f });
  }
  ++index;
  EK_ASSERT(index == BREAKABLE_COUNT);

  s->break_force = 1000.0f;
  s->gravity_y = ek_phys2d_world_get_gravity(w).y;
}

enum { BREAKABLE_FORCE, BREAKABLE_GRAVITY };

static void breakable_changed(demo_ctx_t *c, u32 param) {
  breakable_t *s = DEMO_STATE(breakable_t, c);
  if (param != BREAKABLE_GRAVITY) return; // the break force is read every step
  ek_vec2_t gravity = ek_phys2d_world_get_gravity(c->world);
  gravity.y = s->gravity_y;
  ek_phys2d_world_set_gravity(c->world, gravity);
}

static void breakable_step(demo_ctx_t *c) {
  breakable_t *s = DEMO_STATE(breakable_t, c);
  ek_phys2d_world_t *w = c->world;
  for (u32 i = 0u; i < BREAKABLE_COUNT; ++i) {
    if (s->joints[i].v == 0u) continue;
    ek_vec2_t force = ek_phys2d_joint_get_constraint_force(w, s->joints[i]);
    if (ek_phys2d_len_sq(force) > s->break_force * s->break_force) {
      ek_phys2d_joint_destroy(w, s->joints[i], true);
      s->joints[i] = EK_PHYS2D_NULL_JOINT;
    } else {
      ek_phys2d_transform_t frame = ek_phys2d_joint_get_local_frame_a(w, s->joints[i]);
      demo_draw_string(c, frame.p, 0xFFFFFF, "({}, {})", sp_fmt_str(demo_f(c, force.x, 1)), sp_fmt_str(demo_f(c, force.y, 1)));
    }
  }
  demo_world_step(c);
}

static const demo_param_t BREAKABLE_PARAMS[] = {
  DEMO_PARAM_F32(breakable_t, break_force, "break force", 0.0f, 10000.0f),
  DEMO_PARAM_F32(breakable_t, gravity_y, "gravity", -50.0f, 50.0f),
};

static const demo_def_t DEMO_BREAKABLE = {
  .category = "Joints",
  .name = "Breakable",
  .help = "Joints break when their constraint force passes the break force; raise gravity or pull a box.",
  .state_size = sizeof(breakable_t),
  .params = DEMO_PARAMS(BREAKABLE_PARAMS),
  .create = breakable_create,
  .step = breakable_step,
  .changed = breakable_changed,
};
