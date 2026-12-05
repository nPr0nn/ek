// Joints / Top Down Friction: a box of shapes without gravity, each tied to the ground by a motor joint with no
// target: its capped velocity force and torque act as friction against the floor seen from above.

static void top_down_friction_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
  c->camera_zoom = 12.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { -10.0f, 20.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { 10.0f, 0.0f }, { 10.0f, 20.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 20.0f }, { 10.0f, 20.0f } });

  ek_phys2d_motor_joint_desc_t jd = {
    .base = { .body_a = ground, .collide_connected = true },
    .max_velocity_force = 10.0f,
    .max_velocity_torque = 10.0f,
  };
  ek_phys2d_capsule_t capsule = { { -0.25f, 0.0f }, { 0.25f, 0.0f }, 0.25f };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.35f };
  ek_phys2d_polygon_t square = ek_phys2d_poly_square(0.35f);
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .zero_gravity_scale = true };
  ek_phys2d_shape_desc_t sd = { .material = { .restitution = 0.8f } };

  s32 n = 10;
  f32 x = -5.0f, y = 15.0f;
  for (s32 i = 0; i < n; ++i) {
    for (s32 j = 0; j < n; ++j) {
      bd.position = (ek_vec2_t){ x, y };
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
      s32 remainder = (n * i + j) % 4;
      if (remainder == 0) {
        ek_phys2d_shape_create_capsule(w, body, &sd, &capsule);
      } else if (remainder == 1) {
        ek_phys2d_shape_create_circle(w, body, &sd, &circle);
      } else if (remainder == 2) {
        ek_phys2d_shape_create_polygon(w, body, &sd, &square);
      } else {
        ek_phys2d_polygon_t poly = demo_random_polygon(c, 0.75f);
        poly.radius = 0.1f;
        ek_phys2d_shape_create_polygon(w, body, &sd, &poly);
      }
      jd.base.body_b = body;
      ek_phys2d_joint_create_motor(w, &jd);
      x += 1.0f;
    }
    x = -5.0f;
    y -= 1.0f;
  }
}

static void top_down_friction_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  ek_phys2d_explosion_t e = {
    .position = { 0.0f, 10.0f },
    .radius = 10.0f,
    .falloff = 5.0f,
    .impulse_per_length = 10.0f,
  };
  ek_phys2d_world_explode(c->world, &e);
  demo_draw_circle(c, e.position, 10.0f, 0xFFFFFF);
}

static const demo_param_t TOP_DOWN_FRICTION_PARAMS[] = {
  DEMO_PARAM_BUTTON("Explode"),
};

static const demo_def_t DEMO_TOP_DOWN_FRICTION = {
  .category = "Joints",
  .name = "Top Down Friction",
  .help = "Motor joints with no target act as friction for shapes on a floor seen from above.",
  .params = DEMO_PARAMS(TOP_DOWN_FRICTION_PARAMS),
  .create = top_down_friction_create,
  .changed = top_down_friction_changed,
};
