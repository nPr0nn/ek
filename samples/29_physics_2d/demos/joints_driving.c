// Joints / Driving: a car on wheel joints over hills, a seesaw, a bridge and a stack of boxes. A, S and D drive.

typedef struct {
  car_t car;
  f32 throttle, hertz, damping_ratio, torque, speed;
} driving_t;

static void driving_create(demo_ctx_t *c) {
  driving_t *s = DEMO_STATE(driving_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center.y = 5.0f;
  c->camera_zoom = 25.0f * 0.4f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  {
    ek_vec2_t points[25];
    s32 count = 24;
    // the chain is wound clockwise, as Box2D's: filled from the end
    points[count--] = (ek_vec2_t){ -20.0f, -20.0f };
    points[count--] = (ek_vec2_t){ -20.0f, 0.0f };
    points[count--] = (ek_vec2_t){ 20.0f, 0.0f };
    f32 hs[10] = { 0.25f, 1.0f, 4.0f, 0.0f, 0.0f, -1.0f, -2.0f, -2.0f, -1.25f, 0.0f };
    f32 x = 20.0f, dx = 5.0f;
    for (u32 j = 0u; j < 2u; ++j) {
      for (u32 i = 0u; i < 10u; ++i) {
        points[count--] = (ek_vec2_t){ x + dx, hs[i] };
        x += dx;
      }
    }
    points[count--] = (ek_vec2_t){ x + 40.0f, 0.0f };
    points[count--] = (ek_vec2_t){ x + 40.0f, -20.0f };
    EK_ASSERT(count == -1);
    ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){ .points = points, .count = 25u, .is_loop = true });

    x += 80.0f;
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { x, 0.0f }, { x + 40.0f, 0.0f } });
    x += 40.0f;
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { x, 0.0f }, { x + 10.0f, 5.0f } });
    x += 20.0f;
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { x, 0.0f }, { x + 40.0f, 0.0f } });
    x += 40.0f;
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { x, 0.0f }, { x, 20.0f } });
  }

  // Teeter
  {
    ek_vec2_t pivot = { 140.0f, 1.0f };
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = pivot, .angular_velocity = 1.0f });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(10.0f, 0.25f);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, pivot) },
                .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) } },
      .lower_angle = -8.0f * EK_PI / 180.0f,
      .upper_angle = 8.0f * EK_PI / 180.0f,
      .enable_limit = true });
  }

  // Bridge
  {
    s32 n = 20;
    ek_phys2d_capsule_t capsule = { { -1.0f, 0.0f }, { 1.0f, 0.0f }, 0.125f };
    ek_phys2d_revolute_joint_desc_t jd = { 0 };
    ek_phys2d_body_h prev = ground;
    for (s32 i = 0; i < n; ++i) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 161.0f + 2.0f * (f32)i, -0.125f } });
      ek_phys2d_shape_create_capsule(w, body, NULL, &capsule);
      ek_vec2_t pivot = { 160.0f + 2.0f * (f32)i, -0.125f };
      jd.base.body_a = prev;
      jd.base.body_b = body;
      jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
      jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot);
      ek_phys2d_joint_create_revolute(w, &jd);
      prev = body;
    }
    ek_vec2_t pivot = { 160.0f + 2.0f * (f32)n, -0.125f };
    jd.base.body_a = prev;
    jd.base.body_b = ground;
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, ground, pivot);
    jd.enable_motor = true;
    jd.max_motor_torque = 50.0f;
    ek_phys2d_joint_create_revolute(w, &jd);
  }

  // Boxes
  {
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
    ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.25f, .restitution = 0.25f }, .density = 0.25f };
    for (u32 i = 0u; i < 5u; ++i) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 230.0f, 0.5f + (f32)i } });
      ek_phys2d_shape_create_polygon(w, body, &sd, &box);
    }
  }

  s->throttle = 0.0f;
  s->speed = 35.0f;
  s->torque = 5.0f;
  s->hertz = 5.0f;
  s->damping_ratio = 0.7f;
  car_spawn(&s->car, w, (ek_vec2_t){ 0.0f, 0.0f }, 1.0f, s->hertz, s->damping_ratio, s->torque, NULL);
}

enum { DRIVING_HERTZ, DRIVING_DAMPING, DRIVING_SPEED, DRIVING_TORQUE };

static void driving_changed(demo_ctx_t *c, u32 param) {
  driving_t *s = DEMO_STATE(driving_t, c);
  ek_phys2d_world_t *w = c->world;
  switch (param) {
    case DRIVING_HERTZ: car_set_hertz(&s->car, w, s->hertz); break;
    case DRIVING_DAMPING: car_set_damping_ratio(&s->car, w, s->damping_ratio); break;
    case DRIVING_SPEED: car_set_speed(&s->car, w, s->throttle * s->speed); break;
    default: car_set_torque(&s->car, w, s->torque); break;
  }
}

static void driving_step(demo_ctx_t *c) {
  driving_t *s = DEMO_STATE(driving_t, c);
  ek_phys2d_world_t *w = c->world;
  if (demo_key_down(c, 'A')) {
    s->throttle = 1.0f;
    car_set_speed(&s->car, w, s->speed);
  }
  if (demo_key_down(c, 'S')) {
    s->throttle = 0.0f;
    car_set_speed(&s->car, w, 0.0f);
  }
  if (demo_key_down(c, 'D')) {
    s->throttle = -1.0f;
    car_set_speed(&s->car, w, -s->speed);
  }
  demo_text(c, "Keys: left = a, brake = s, right = d");
  f32 kph = ek_phys2d_body_get_linear_velocity(w, s->car.chassis).x * 3.6f;
  demo_text(c, "speed in kph: {}", sp_fmt_str(demo_g_pro(c, kph, 2)));
  c->camera_center.x = ek_phys2d_body_get_position(w, s->car.chassis).x;
  demo_world_step(c);
}

static const demo_param_t DRIVING_PARAMS[] = {
  DEMO_PARAM_F32(driving_t, hertz, "Spring Hertz", 0.0f, 20.0f),
  DEMO_PARAM_F32(driving_t, damping_ratio, "Damping Ratio", 0.0f, 10.0f),
  DEMO_PARAM_F32(driving_t, speed, "Speed", 0.0f, 50.0f),
  DEMO_PARAM_F32(driving_t, torque, "Torque", 0.0f, 10.0f),
};

static const demo_def_t DEMO_DRIVING = {
  .category = "Joints",
  .name = "Driving",
  .help = "A car on wheel joints: A drives left, S brakes, D drives right.",
  .state_size = sizeof(driving_t),
  .params = DEMO_PARAMS(DRIVING_PARAMS),
  .keys = "ASD",
  .create = driving_create,
  .step = driving_step,
  .changed = driving_changed,
};
