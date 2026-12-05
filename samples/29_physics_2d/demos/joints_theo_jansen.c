// Joints / Theo Jansen: Theo Jansen's walking linkage: six legs of distance joints driven by a motorised crank.
// A walks left, S stops, D walks right, F switches the motor.

typedef struct {
  ek_vec2_t offset;
  ek_phys2d_body_h chassis, wheel;
  ek_phys2d_joint_h motor_joint;
  f32 motor_speed;
  bool enable_motor;
} theo_jansen_t;

static void theo_jansen_leg(demo_ctx_t *c, theo_jansen_t *s, f32 sx, ek_vec2_t wheel_anchor) {
  ek_phys2d_world_t *w = c->world;
  ek_vec2_t p1 = { 5.4f * sx, -6.1f };
  ek_vec2_t p2 = { 7.2f * sx, -1.2f };
  ek_vec2_t p3 = { 4.3f * sx, -1.9f };
  ek_vec2_t p4 = { 3.1f * sx, 0.8f };
  ek_vec2_t p5 = { 6.0f * sx, 1.5f };
  ek_vec2_t p6 = { 2.5f * sx, 3.7f };

  ek_vec2_t vertices1[3] = { p1, p2, p3 };
  ek_vec2_t vertices2[3] = { { 0.0f, 0.0f }, ek_vec2_sub(p5, p4), ek_vec2_sub(p6, p4) };
  ek_phys2d_hull_t hull1 = ek_phys2d_hull_compute(vertices1, 3u, DEMO_LINEAR_SLOP);
  ek_phys2d_hull_t hull2 = ek_phys2d_hull_compute(vertices2, 3u, DEMO_LINEAR_SLOP);
  ek_phys2d_polygon_t poly1 = ek_phys2d_poly_from_hull(&hull1, 0.0f);
  ek_phys2d_polygon_t poly2 = ek_phys2d_poly_from_hull(&hull2, 0.0f);

  ek_phys2d_body_h body1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = s->offset, .angular_damping = 10.0f });
  ek_phys2d_body_h body2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = ek_vec2_add(p4, s->offset), .angular_damping = 10.0f });

  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .filter = { .group_index = -1 } };
  ek_phys2d_shape_create_polygon(w, body1, &sd, &poly1);
  ek_phys2d_shape_create_polygon(w, body2, &sd, &poly2);

  // Using a soft distance constraint can reduce some jitter. It also makes the structure seem a bit more fluid by
  // acting like a suspension system.
  {
    ek_phys2d_distance_joint_desc_t jd = { .enable_spring = true, .hertz = 10.0f, .damping_ratio = 0.5f };
    jd.base.body_a = body1;
    jd.base.body_b = body2;
    ek_vec2_t anchor_a = ek_vec2_add(p2, s->offset);
    ek_vec2_t anchor_b = ek_vec2_add(p5, s->offset);
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, body1, anchor_a);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body2, anchor_b);
    jd.length = ek_sqrtf(ek_phys2d_len_sq(ek_vec2_sub(anchor_a, anchor_b)));
    ek_phys2d_joint_create_distance(w, &jd);

    anchor_a = ek_vec2_add(p3, s->offset);
    anchor_b = ek_vec2_add(p4, s->offset);
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, body1, anchor_a);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body2, anchor_b);
    jd.length = ek_sqrtf(ek_phys2d_len_sq(ek_vec2_sub(anchor_a, anchor_b)));
    ek_phys2d_joint_create_distance(w, &jd);

    jd.base.body_b = s->wheel;
    anchor_b = ek_vec2_add(wheel_anchor, s->offset);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, s->wheel, anchor_b);
    jd.length = ek_sqrtf(ek_phys2d_len_sq(ek_vec2_sub(anchor_a, anchor_b)));
    ek_phys2d_joint_create_distance(w, &jd);

    jd.base.body_a = body2;
    anchor_a = ek_vec2_add(p6, s->offset);
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, body2, anchor_a);
    jd.length = ek_sqrtf(ek_phys2d_len_sq(ek_vec2_sub(anchor_a, anchor_b)));
    ek_phys2d_joint_create_distance(w, &jd);
  }

  ek_vec2_t leg_pivot = ek_vec2_add(p4, s->offset);
  ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = body2, .body_b = s->chassis,
              .local_frame_a = { .p = ek_phys2d_body_local_point(w, body2, leg_pivot) },
              .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->chassis, leg_pivot) } } });
}

static void theo_jansen_create(demo_ctx_t *c) {
  theo_jansen_t *s = DEMO_STATE(theo_jansen_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 6.0f };
  c->camera_zoom = 25.0f * 0.5f;

  s->offset = (ek_vec2_t){ 0.0f, 8.0f };
  s->motor_speed = 2.0f;
  s->enable_motor = true;
  ek_vec2_t pivot = { 0.0f, 0.8f };

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -50.0f, 0.0f }, { 50.0f, 0.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -50.0f, 0.0f }, { -50.0f, 10.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { 50.0f, 0.0f }, { 50.0f, 10.0f } });

  for (u32 i = 0u; i < 40u; ++i) {
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.25f };
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -40.0f + 2.0f * (f32)i, 0.5f } });
    ek_phys2d_shape_create_circle(w, body, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &circle);
  }

  {
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(2.5f, 1.0f);
    s->chassis = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = ek_vec2_add(pivot, s->offset) });
    ek_phys2d_shape_create_polygon(w, s->chassis, &(ek_phys2d_shape_desc_t){ .density = 1.0f, .filter = { .group_index = -1 } }, &box);
  }

  {
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 1.6f };
    s->wheel = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = ek_vec2_add(pivot, s->offset) });
    ek_phys2d_shape_create_circle(w, s->wheel, &(ek_phys2d_shape_desc_t){ .density = 1.0f, .filter = { .group_index = -1 } }, &circle);
  }

  {
    ek_vec2_t motor_pivot = ek_vec2_add(pivot, s->offset);
    s->motor_joint = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = s->wheel, .body_b = s->chassis,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, s->wheel, motor_pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, s->chassis, motor_pivot) } },
      .enable_motor = s->enable_motor, .motor_speed = s->motor_speed, .max_motor_torque = 400.0f });
  }

  ek_vec2_t wheel_anchor = ek_vec2_add(pivot, (ek_vec2_t){ 0.0f, -0.8f });
  theo_jansen_leg(c, s, -1.0f, wheel_anchor);
  theo_jansen_leg(c, s, 1.0f, wheel_anchor);

  ek_phys2d_body_set_transform(w, s->wheel, ek_phys2d_body_get_position(w, s->wheel), ek_phys2d_rot_make(120.0f * EK_PI / 180.0f));
  theo_jansen_leg(c, s, -1.0f, wheel_anchor);
  theo_jansen_leg(c, s, 1.0f, wheel_anchor);

  ek_phys2d_body_set_transform(w, s->wheel, ek_phys2d_body_get_position(w, s->wheel), ek_phys2d_rot_make(-120.0f * EK_PI / 180.0f));
  theo_jansen_leg(c, s, -1.0f, wheel_anchor);
  theo_jansen_leg(c, s, 1.0f, wheel_anchor);
}

enum { THEO_MOTOR, THEO_SPEED };

static void theo_jansen_changed(demo_ctx_t *c, u32 param) {
  theo_jansen_t *s = DEMO_STATE(theo_jansen_t, c);
  if (param == THEO_MOTOR) ek_phys2d_revolute_enable_motor(c->world, s->motor_joint, s->enable_motor);
  else ek_phys2d_revolute_set_target_motor_speed(c->world, s->motor_joint, s->motor_speed);
}

static void theo_jansen_key(demo_ctx_t *c, s32 key) {
  theo_jansen_t *s = DEMO_STATE(theo_jansen_t, c);
  ek_phys2d_world_t *w = c->world;
  switch (key) {
    case 'A': ek_phys2d_revolute_set_target_motor_speed(w, s->motor_joint, -s->motor_speed); break;
    case 'S': ek_phys2d_revolute_set_target_motor_speed(w, s->motor_joint, 0.0f); break;
    case 'D': ek_phys2d_revolute_set_target_motor_speed(w, s->motor_joint, s->motor_speed); break;
    case 'F':
      s->enable_motor = !ek_phys2d_revolute_is_motor_enabled(w, s->motor_joint);
      ek_phys2d_revolute_enable_motor(w, s->motor_joint, s->enable_motor);
      break;
    default: break;
  }
}

static void theo_jansen_step(demo_ctx_t *c) {
  demo_text(c, "Keys: left = a, brake = s, right = d, toggle motor = f");
  demo_world_step(c);
}

static const demo_param_t THEO_JANSEN_PARAMS[] = {
  DEMO_PARAM_BOOL(theo_jansen_t, enable_motor, "Motor"),
  DEMO_PARAM_F32(theo_jansen_t, motor_speed, "Speed", -5.0f, 5.0f),
};

static const demo_def_t DEMO_THEO_JANSEN = {
  .category = "Joints",
  .name = "Theo Jansen",
  .help = "Theo Jansen's walking linkage: A left, S stop, D right, F switches the motor.",
  .state_size = sizeof(theo_jansen_t),
  .params = DEMO_PARAMS(THEO_JANSEN_PARAMS),
  .keys = "ASDF",
  .create = theo_jansen_create,
  .step = theo_jansen_step,
  .changed = theo_jansen_changed,
  .key = theo_jansen_key,
};
