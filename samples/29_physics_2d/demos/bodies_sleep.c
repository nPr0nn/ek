// Bodies / Sleep: bodies that start asleep or can't sleep, sensors that keep reporting while their body sleeps,
// a long pendulum to tune sleep with, and a static body that wakes what it touches when it is created.
typedef struct {
  ek_phys2d_body_h pendulum;
  ek_phys2d_body_h static_body;
  ek_phys2d_shape_h ground_shape;
  ek_phys2d_shape_h sensors[2];
  bool sensor_touching[2];
  f32 sleep_velocity;
  f32 angular_damping;
} sleep_t;

static void sleep_create(demo_ctx_t *c) {
  sleep_t *s = DEMO_STATE(sleep_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 3.0f, 50.0f };
  c->camera_zoom = 25.0f * 2.2f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  s->ground_shape = ek_phys2d_shape_create_segment(w, ground, &(ek_phys2d_shape_desc_t){ .enable_sensor_events = true },
                                               &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });

  // Sleeping bodies with sensors
  for (s32 i = 0; i < 2; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -4.0f, 3.0f + 2.0f * (f32)i },
                                                                   .start_asleep = true });
    ek_phys2d_capsule_t capsule = { { 0.0f, 1.0f }, { 1.0f, 1.0f }, 0.75f };
    ek_phys2d_shape_create_capsule(w, body, NULL, &capsule);
    capsule.radius = 1.0f;
    s->sensors[i] = ek_phys2d_shape_create_capsule(w, body, &(ek_phys2d_shape_desc_t){ .is_sensor = true, .enable_sensor_events = true }, &capsule);
    s->sensor_touching[i] = false;
  }

  // A body that starts asleep but can't sleep: it wakes at once
  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 3.0f }, .start_asleep = true,
                                                                   .disable_sleep = true });
    ek_phys2d_shape_create_circle(w, body, NULL, &(ek_phys2d_circle_t){ { 1.0f, 1.0f }, 1.0f });
  }
  // A body that never sleeps
  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 5.0f, 3.0f }, .disable_sleep = true });
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(1.0f, 1.0f, (ek_vec2_t){ 0.0f, 1.0f }, ek_phys2d_rot_make(0.25f * EK_PI));
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
  }
  // A sleeping body under the one that never sleeps
  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 5.0f, 1.0f }, .start_asleep = true });
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(1.0f);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
  }
  // A long pendulum
  {
    ek_vec2_t pivot = { 0.0f, 100.0f };
    s->pendulum = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = pivot, .angular_damping = 0.5f,
                                                             .sleep_threshold = 0.05f });
    ek_phys2d_shape_create_capsule(w, s->pendulum, NULL, &(ek_phys2d_capsule_t){ { 0.0f, 0.0f }, { 90.0f, 0.0f }, 0.25f });
    ek_phys2d_revolute_joint_desc_t jd = {
      .base = { .body_a = ground, .body_b = s->pendulum,
                .local_frame_a.p = ek_phys2d_body_local_point(w, ground, pivot),
                .local_frame_b.p = ek_phys2d_body_local_point(w, s->pendulum, pivot) },
    };
    ek_phys2d_joint_create_revolute(w, &jd);
  }
  // A sleeping body for the invoker to land on
  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -10.0f, 1.0f }, .start_asleep = true });
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(1.0f);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
  }
  s->static_body = (ek_phys2d_body_h){ 0 };
  s->sleep_velocity = ek_phys2d_body_get_sleep_threshold(w, s->pendulum);
  s->angular_damping = ek_phys2d_body_get_angular_damping(w, s->pendulum);
}

// A static body created over a sleeping one: its new contact wakes it
static void sleep_toggle_invoker(demo_ctx_t *c) {
  sleep_t *s = DEMO_STATE(sleep_t, c);
  ek_phys2d_world_t *w = c->world;
  if (ek_phys2d_body_is_null(s->static_body)) {
    s->static_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { -10.5f, 3.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(2.0f, 0.1f, (ek_vec2_t){ 0.0f, 0.0f }, ek_phys2d_rot_make(0.25f * EK_PI));
    ek_phys2d_shape_create_polygon(w, s->static_body, NULL, &box);
  } else {
    ek_phys2d_body_destroy(w, s->static_body);
    s->static_body = (ek_phys2d_body_h){ 0 };
  }
}

enum { SLEEP_P_VELOCITY, SLEEP_P_DAMPING, SLEEP_P_CREATE, SLEEP_P_DESTROY };

static void sleep_changed(demo_ctx_t *c, u32 param) {
  sleep_t *s = DEMO_STATE(sleep_t, c);
  ek_phys2d_world_t *w = c->world;
  switch (param) {
  case SLEEP_P_VELOCITY:
    ek_phys2d_body_set_sleep_threshold(w, s->pendulum, s->sleep_velocity);
    ek_phys2d_body_set_awake(w, s->pendulum, true);
    break;
  case SLEEP_P_DAMPING: ek_phys2d_body_set_angular_damping(w, s->pendulum, s->angular_damping); break;
  // One button in Box2D: "Create" while there is no static body, "Destroy" while there is one
  case SLEEP_P_CREATE: if (ek_phys2d_body_is_null(s->static_body)) sleep_toggle_invoker(c); break;
  case SLEEP_P_DESTROY: if (!ek_phys2d_body_is_null(s->static_body)) sleep_toggle_invoker(c); break;
  }
}

static void sleep_step(demo_ctx_t *c) {
  sleep_t *s = DEMO_STATE(sleep_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  ek_phys2d_sensor_events_t ev = ek_phys2d_world_sensor_events(w);
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    const ek_phys2d_sensor_touch_event_t *e = &ev.begin_events[i];
    if (e->visitor_shape.v != s->ground_shape.v) continue;
    for (u32 k = 0u; k < 2u; ++k) {
      if (e->sensor_shape.v == s->sensors[k].v) { s->sensor_touching[k] = true; break; }
    }
  }
  for (u32 i = 0u; i < ev.end_count; ++i) {
    const ek_phys2d_sensor_touch_event_t *e = &ev.end_events[i];
    if (e->visitor_shape.v != s->ground_shape.v) continue;
    for (u32 k = 0u; k < 2u; ++k) {
      if (e->sensor_shape.v == s->sensors[k].v) { s->sensor_touching[k] = false; break; }
    }
  }
  for (u32 i = 0u; i < 2u; ++i) demo_text(c, "sensor touch {} = {}", sp_fmt_uint(i), sp_fmt_cstr(s->sensor_touching[i] ? "true" : "false"));
  s->sleep_velocity = ek_phys2d_body_get_sleep_threshold(w, s->pendulum);
  s->angular_damping = ek_phys2d_body_get_angular_damping(w, s->pendulum);
}

static const demo_param_t SLEEP_PARAMS[] = {
  DEMO_PARAM_F32(sleep_t, sleep_velocity, "sleep velocity", 0.0f, 1.0f),
  DEMO_PARAM_F32(sleep_t, angular_damping, "angular damping", 0.0f, 2.0f),
  DEMO_PARAM_BUTTON("Create"),
  DEMO_PARAM_BUTTON("Destroy"),
};

static const demo_def_t DEMO_SLEEP = {
  .category = "Bodies",
  .name = "Sleep",
  .help = "Pendulum tuning: sleep velocity and damping. Create puts a static body over a sleeping box, which wakes.",
  .state_size = sizeof(sleep_t),
  .create = sleep_create,
  .step = sleep_step,
  .changed = sleep_changed,
  .params = DEMO_PARAMS(SLEEP_PARAMS),
};
