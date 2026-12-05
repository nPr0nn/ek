// Continuous / Restitution Threshold, Pinball, Wedge, Safety Factor.
// Restitution Threshold: a ball dropped slowly on a tilted block bounces only because the world's restitution
// threshold is lowered. Pinball: a bullet ball among flippers (A), spinners and bumpers. Wedge: a fast circle into
// an acute corner (secondary collisions). Safety Factor: a raised safety factor turns on continuous collision at
// lower speeds, so a dropped box overlaps the ground less.

typedef struct {
  ek_phys2d_body_h ball;
} restitution_threshold_t;

static void restitution_threshold_create(demo_ctx_t *c) {
  restitution_threshold_t *s = DEMO_STATE(restitution_threshold_t, c);
  c->camera_center = (ek_vec2_t){ 7.0f, 5.0f };
  c->camera_zoom = 6.0f;
  const f32 ppm = 30.0f;
  ek_phys2d_world_set_restitution_threshold(c->world, 0.1f); // with the default the ball would not bounce
  {
    ek_phys2d_body_h block = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_STATIC, .position = { 205.0f / ppm, 120.0f / ppm }, .rotation = ek_phys2d_rot_make(70.0f * 3.14f / 180.0f) });
    ek_phys2d_polygon_t shape = ek_phys2d_poly_box(50.0f / ppm, 5.0f / ppm);
    ek_phys2d_shape_create_polygon(c->world, block, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &shape);
  }
  s->ball = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 200.0f / ppm, 250.0f / ppm } });
  ek_phys2d_shape_create_circle(c->world, s->ball, &(ek_phys2d_shape_desc_t){ .zero_friction = true, .material.restitution = 1.0f },
                                &(ek_phys2d_circle_t){ .radius = 5.0f / ppm });
  ek_phys2d_body_set_linear_velocity(c->world, s->ball, (ek_vec2_t){ 0.0f, -2.9f });
  ek_phys2d_body_set_fixed_rotation(c->world, s->ball, true);
}

static void restitution_threshold_step(demo_ctx_t *c) {
  restitution_threshold_t *s = DEMO_STATE(restitution_threshold_t, c);
  ek_phys2d_contact_data_t data;
  ek_phys2d_body_get_contact_data(c->world, s->ball, &data, 1u);
  ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->ball);
  ek_vec2_t v = ek_phys2d_body_get_linear_velocity(c->world, s->ball);
  demo_text(c, "p.x = {}, v.y = {}", sp_fmt_str(demo_f(c, p.x, 9)), sp_fmt_str(demo_f(c, v.y, 9)));
  demo_world_step(c);
}

typedef struct {
  ek_phys2d_joint_h left_joint, right_joint;
  ek_phys2d_body_h ball;
} pinball_t;

static void pinball_create(demo_ctx_t *c) {
  pinball_t *s = DEMO_STATE(pinball_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 9.0f };
  c->camera_zoom = 25.0f * 0.5f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_vec2_t vs[5] = { { -8.0f, 6.0f }, { -8.0f, 20.0f }, { 8.0f, 20.0f }, { 8.0f, 6.0f }, { 0.0f, -2.0f } };
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){ .points = vs, .count = 5u, .is_loop = true });

  { // flippers
    ek_vec2_t p1 = { -2.0f, 0.0f }, p2 = { 2.0f, 0.0f };
    ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .disable_sleep = true, .position = p1 };
    ek_phys2d_body_h left = ek_phys2d_body_create(w, &bd);
    bd.position = p2;
    ek_phys2d_body_h right = ek_phys2d_body_create(w, &bd);
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.75f, 0.2f);
    ek_phys2d_shape_create_polygon(w, left, NULL, &box);
    ek_phys2d_shape_create_polygon(w, right, NULL, &box);
    ek_phys2d_revolute_joint_desc_t jd = { .base = { .body_a = ground }, .enable_motor = true, .max_motor_torque = 1000.0f, .enable_limit = true };
    jd.base.local_frame_a.p = p1;
    jd.base.body_b = left;
    jd.lower_angle = -30.0f * EK_PI / 180.0f;
    jd.upper_angle = 5.0f * EK_PI / 180.0f;
    s->left_joint = ek_phys2d_joint_create_revolute(w, &jd);
    jd.base.local_frame_a.p = p2;
    jd.base.body_b = right;
    jd.lower_angle = -5.0f * EK_PI / 180.0f;
    jd.upper_angle = 30.0f * EK_PI / 180.0f;
    s->right_joint = ek_phys2d_joint_create_revolute(w, &jd);
  }
  { // spinners
    ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { -4.0f, 17.0f } };
    ek_phys2d_polygon_t box1 = ek_phys2d_poly_box(1.5f, 0.125f), box2 = ek_phys2d_poly_box(0.125f, 1.5f);
    for (u32 i = 0u; i < 2u; ++i) {
      if (i == 1u) bd.position = (ek_vec2_t){ 4.0f, 8.0f };
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
      ek_phys2d_shape_create_polygon(w, body, NULL, &box1);
      ek_phys2d_shape_create_polygon(w, body, NULL, &box2);
      ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
        .base = { .body_a = ground, .body_b = body, .local_frame_a = { .p = bd.position } }, .enable_motor = true, .max_motor_torque = 0.1f });
    }
  }
  { // bumpers
    ek_phys2d_shape_desc_t sd = { .material.restitution = 1.5f };
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 1.0f };
    ek_phys2d_body_h b1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { -4.0f, 8.0f } });
    ek_phys2d_shape_create_circle(w, b1, &sd, &circle);
    ek_phys2d_body_h b2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 4.0f, 17.0f } });
    ek_phys2d_shape_create_circle(w, b2, &sd, &circle);
  }
  s->ball = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 1.0f, 15.0f }, .type = EK_PHYS_DYNAMIC, .is_bullet = true });
  ek_phys2d_shape_create_circle(w, s->ball, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.2f });
}

static void pinball_step(demo_ctx_t *c) {
  pinball_t *s = DEMO_STATE(pinball_t, c);
  demo_world_step(c);
  bool flip = demo_key_down(c, 'A');
  ek_phys2d_revolute_set_target_motor_speed(c->world, s->left_joint, flip ? 20.0f : -10.0f);
  ek_phys2d_revolute_set_target_motor_speed(c->world, s->right_joint, flip ? -20.0f : 10.0f);
}

static void wedge_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 5.5f };
  c->camera_zoom = 6.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -4.0f, 8.0f }, { 0.0f, 0.0f } });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { 0.0f, 0.0f }, { 0.0f, 8.0f } });
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { -0.45f, 10.75f }, .linear_velocity = { 0.0f, -200.0f } });
  ek_phys2d_shape_create_circle(c->world, body, &(ek_phys2d_shape_desc_t){ .material.friction = 0.2f }, &(ek_phys2d_circle_t){ .radius = 0.3f });
}

typedef struct {
  ek_phys2d_body_h body;
  f32 extent, height, safety_factor, overlap;
} safety_factor_t;

static void safety_factor_launch(demo_ctx_t *c, safety_factor_t *s) {
  if (s->body.v != 0u) ek_phys2d_body_destroy(c->world, s->body);
  s->body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, s->height + s->extent }, .safety_factor = s->safety_factor });
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(s->extent);
  ek_phys2d_shape_create_polygon(c->world, s->body, NULL, &box);
  s->overlap = 0.0f;
}

static void safety_factor_create(demo_ctx_t *c) {
  safety_factor_t *s = DEMO_STATE(safety_factor_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 3.0f };
  c->camera_zoom = 6.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(20.0f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  s->body = EK_PHYS2D_NULL_BODY;
  s->extent = 0.5f;
  s->height = 0.3f;
  s->safety_factor = 0.1f;
  s->overlap = 0.0f;
  safety_factor_launch(c, s);
}

static void safety_factor_changed(demo_ctx_t *c, u32 param) {
  (void)param; // Height, Safety and Drop all drop the box again
  safety_factor_launch(c, DEMO_STATE(safety_factor_t, c));
}

static void safety_factor_step(demo_ctx_t *c) {
  safety_factor_t *s = DEMO_STATE(safety_factor_t, c);
  demo_world_step(c);
  if (c->time_step > 0.0f) { // the manifold holds the separation at the step's start
    ek_phys2d_contact_data_t data;
    if (ek_phys2d_body_get_contact_data(c->world, s->body, &data, 1u) == 1u) {
      for (u32 j = 0u; j < data.manifold.point_count; ++j) {
        f32 o = -data.manifold.points[j].separation;
        s->overlap = s->overlap > o ? s->overlap : o;
      }
    }
  }
  demo_draw_segment(c, (ek_vec2_t){ -3.0f, -s->overlap }, (ek_vec2_t){ 3.0f, -s->overlap }, DEMO_COLOR_RED);
  f32 time_step = c->hertz > 0.0f ? 1.0f / c->hertz : 0.0f;
  f32 motion = time_step * ek_vec2_length(ek_phys2d_body_get_linear_velocity(c->world, s->body));
  demo_text(c, "actual movement = {} m", sp_fmt_str(demo_f(c, motion, 3)));
  demo_text(c, "fast movement = {} m", sp_fmt_str(demo_f(c, s->safety_factor * s->extent, 3)));
  demo_text(c, "overlap = {} m", sp_fmt_str(demo_f(c, s->overlap, 4)));
}

static const demo_param_t SAFETY_FACTOR_PARAMS[] = {
  DEMO_PARAM_F32(safety_factor_t, height, "Height", 0.0f, 2.0f),
  DEMO_PARAM_F32(safety_factor_t, safety_factor, "Safety", 0.0f, 1.0f),
  DEMO_PARAM_BUTTON("Drop"),
};

static const demo_def_t DEMO_RESTITUTION_THRESHOLD = {
  .category = "Continuous", .name = "Restitution Threshold", .help = "A slow ball bounces because the restitution threshold is low.",
  .state_size = sizeof(restitution_threshold_t), .create = restitution_threshold_create, .step = restitution_threshold_step,
};
static const demo_def_t DEMO_PINBALL = {
  .category = "Continuous", .name = "Pinball", .help = "A bullet ball among flippers, spinners and bumpers. Hold A to flip.",
  .keys = "A", .state_size = sizeof(pinball_t), .create = pinball_create, .step = pinball_step,
};
static const demo_def_t DEMO_WEDGE = {
  .category = "Continuous", .name = "Wedge", .help = "A fast circle into an acute corner.", .create = wedge_create,
};
static const demo_def_t DEMO_SAFETY_FACTOR = {
  .category = "Continuous", .name = "Safety Factor", .help = "A higher safety factor uses continuous collision sooner: less overlap.",
  .state_size = sizeof(safety_factor_t), .params = DEMO_PARAMS(SAFETY_FACTOR_PARAMS), .create = safety_factor_create,
  .step = safety_factor_step, .changed = safety_factor_changed,
};
