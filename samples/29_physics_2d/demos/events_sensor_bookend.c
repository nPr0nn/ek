// Events / Sensor Bookend: a static sensor, a dynamic one and a visitor ball, each of which can be destroyed,
// recreated, disabled or have its events switched off; the begin and end events must always pair up.

typedef struct {
  ek_phys2d_body_h sensor_body1, sensor_body2, visitor_body;
  ek_phys2d_shape_h sensor_shape1, sensor_shape2, visitor_shape;
  bool is_visiting1, is_visiting2;
  s32 sensors_overlap_count;
  // The checkboxes, kept equal to the world's state
  bool visitor_events, visitor_enabled, sensor1_events, sensor1_enabled, sensor2_events, sensor2_enabled;
} sensor_bookend_t;

static void sensor_bookend_create_sensor1(demo_ctx_t *c, sensor_bookend_t *s) {
  s->sensor_body1 = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { -2.0f, 1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  s->sensor_shape1 = ek_phys2d_shape_create_polygon(c->world, s->sensor_body1, &(ek_phys2d_shape_desc_t){ .is_sensor = true, .enable_sensor_events = true }, &box);
  s->sensor1_events = s->sensor1_enabled = true;
}

static void sensor_bookend_create_sensor2(demo_ctx_t *c, sensor_bookend_t *s) {
  s->sensor_body2 = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 2.0f, 1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(0.5f, 0.5f, 0.5f);
  s->sensor_shape2 = ek_phys2d_shape_create_polygon(c->world, s->sensor_body2, &(ek_phys2d_shape_desc_t){ .is_sensor = true, .enable_sensor_events = true }, &box);
  box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_shape_create_polygon(c->world, s->sensor_body2, NULL, &box);
  s->sensor2_events = s->sensor2_enabled = true;
}

static void sensor_bookend_create_visitor(demo_ctx_t *c, sensor_bookend_t *s) {
  s->visitor_body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -4.0f, 1.0f } });
  s->visitor_shape = ek_phys2d_shape_create_circle(c->world, s->visitor_body, &(ek_phys2d_shape_desc_t){ .enable_sensor_events = true },
                                               &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  s->visitor_events = s->visitor_enabled = true;
}

static void sensor_bookend_create(demo_ctx_t *c) {
  sensor_bookend_t *s = DEMO_STATE(sensor_bookend_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 6.0f };
  c->camera_zoom = 7.5f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { -10.0f, 10.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { 10.0f, 0.0f }, { 10.0f, 10.0f } });
  s->is_visiting1 = s->is_visiting2 = false;
  s->sensors_overlap_count = 0;
  sensor_bookend_create_sensor1(c, s);
  sensor_bookend_create_sensor2(c, s);
  sensor_bookend_create_visitor(c, s);
}

enum {
  BOOKEND_VISITOR_EVENTS, BOOKEND_VISITOR_ENABLE, BOOKEND_VISITOR_DESTROY, BOOKEND_VISITOR_CREATE,
  BOOKEND_SENSOR1_EVENTS, BOOKEND_SENSOR1_ENABLE, BOOKEND_SENSOR1_DESTROY, BOOKEND_SENSOR1_CREATE,
  BOOKEND_SENSOR2_EVENTS, BOOKEND_SENSOR2_ENABLE, BOOKEND_SENSOR2_DESTROY, BOOKEND_SENSOR2_CREATE,
};

// Each control acts only while Box2D's sample shows it: create while the body is gone, the rest while it exists.
static void sensor_bookend_changed(demo_ctx_t *c, u32 param) {
  sensor_bookend_t *s = DEMO_STATE(sensor_bookend_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_h *bodies[3] = { &s->visitor_body, &s->sensor_body1, &s->sensor_body2 };
  ek_phys2d_shape_h shapes[3] = { s->visitor_shape, s->sensor_shape1, s->sensor_shape2 };
  bool events[3] = { s->visitor_events, s->sensor1_events, s->sensor2_events };
  bool enabled[3] = { s->visitor_enabled, s->sensor1_enabled, s->sensor2_enabled };
  u32 which = param / 4u;
  ek_phys2d_body_h *body = bodies[which];
  bool exists = body->v != 0u;
  switch (param % 4u) {
    case 0: if (exists) ek_phys2d_shape_enable_sensor_events(w, shapes[which], events[which]); break;
    case 1: if (exists) ek_phys2d_body_enable(w, *body, enabled[which]); break;
    case 2: if (exists) { ek_phys2d_body_destroy(w, *body); *body = EK_PHYS2D_NULL_BODY; } break;
    default:
      if (!exists) {
        if (which == 0u) sensor_bookend_create_visitor(c, s);
        else if (which == 1u) sensor_bookend_create_sensor1(c, s);
        else sensor_bookend_create_sensor2(c, s);
      }
      break;
  }
}

static void sensor_bookend_step(demo_ctx_t *c) {
  sensor_bookend_t *s = DEMO_STATE(sensor_bookend_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);

  ek_phys2d_sensor_events_t ev = ek_phys2d_world_sensor_events(w);
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    const ek_phys2d_sensor_touch_event_t *e = &ev.begin_events[i];
    bool sensor1 = e->sensor_shape.v == s->sensor_shape1.v;
    if (e->visitor_shape.v == s->visitor_shape.v) {
      if (sensor1) s->is_visiting1 = true; else s->is_visiting2 = true;
    } else {
      s->sensors_overlap_count += 1;
    }
  }
  for (u32 i = 0u; i < ev.end_count; ++i) {
    const ek_phys2d_sensor_touch_event_t *e = &ev.end_events[i];
    bool sensor1 = e->sensor_shape.v == s->sensor_shape1.v;
    if (e->visitor_shape.v == s->visitor_shape.v) {
      if (sensor1) s->is_visiting1 = false; else s->is_visiting2 = false;
    } else {
      s->sensors_overlap_count -= 1;
    }
  }
  if (!ek_phys2d_shape_valid(w, s->visitor_shape)) s->visitor_shape = EK_PHYS2D_NULL_SHAPE;
  if (!ek_phys2d_shape_valid(w, s->sensor_shape1)) s->sensor_shape1 = EK_PHYS2D_NULL_SHAPE;
  if (!ek_phys2d_shape_valid(w, s->sensor_shape2)) s->sensor_shape2 = EK_PHYS2D_NULL_SHAPE;

  demo_text(c, "visiting 1 == {}", sp_fmt_cstr(s->is_visiting1 ? "true" : "false"));
  demo_text(c, "visiting 2 == {}", sp_fmt_cstr(s->is_visiting2 ? "true" : "false"));
  demo_text(c, "sensors overlap count == {}", sp_fmt_int(s->sensors_overlap_count));
}

static const demo_param_t SENSOR_BOOKEND_PARAMS[] = {
  DEMO_PARAM_BOOL(sensor_bookend_t, visitor_events, "visitor events"),
  DEMO_PARAM_BOOL(sensor_bookend_t, visitor_enabled, "enable visitor body"),
  DEMO_PARAM_BUTTON("destroy visitor"),
  DEMO_PARAM_BUTTON("create visitor"),
  DEMO_PARAM_BOOL(sensor_bookend_t, sensor1_events, "sensor 1 events"),
  DEMO_PARAM_BOOL(sensor_bookend_t, sensor1_enabled, "enable sensor1 body"),
  DEMO_PARAM_BUTTON("destroy sensor1"),
  DEMO_PARAM_BUTTON("create sensor1"),
  DEMO_PARAM_BOOL(sensor_bookend_t, sensor2_events, "sensor2 events"),
  DEMO_PARAM_BOOL(sensor_bookend_t, sensor2_enabled, "enable sensor2 body"),
  DEMO_PARAM_BUTTON("destroy sensor2"),
  DEMO_PARAM_BUTTON("create sensor2"),
};

static const demo_def_t DEMO_SENSOR_BOOKEND = {
  .category = "Events",
  .name = "Sensor Bookend",
  .help = "Sensor begin and end events stay paired while sensors and visitors are destroyed, disabled or muted.",
  .state_size = sizeof(sensor_bookend_t),
  .params = DEMO_PARAMS(SENSOR_BOOKEND_PARAMS),
  .create = sensor_bookend_create,
  .step = sensor_bookend_step,
  .changed = sensor_bookend_changed,
};
