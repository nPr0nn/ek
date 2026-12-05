// Continuous / Bounce House: a bullet with full restitution and no friction bouncing in a box of segments; where it
// hits, and how fast, for half a second. Circle, capsule or a long thin box.

enum { BOUNCE_HOUSE_CIRCLE, BOUNCE_HOUSE_CAPSULE, BOUNCE_HOUSE_BOX };

typedef struct {
  ek_vec2_t point;
  f32 speed;
  s32 step_index;
} bounce_house_hit_t;

typedef struct {
  bounce_house_hit_t hits[4];
  ek_phys2d_body_h body;
  s32 shape_type;
  bool enable_hit_events;
} bounce_house_t;

static void bounce_house_launch(demo_ctx_t *c, bounce_house_t *s) {
  ek_phys2d_world_t *w = c->world;
  if (s->body.v != 0u) ek_phys2d_body_destroy(w, s->body);
  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .linear_velocity = { 10.0f, 20.0f }, .zero_gravity_scale = true, .is_bullet = true,
    .allow_fast_rotation = s->shape_type == BOUNCE_HOUSE_CIRCLE, // circles about the body's centre may spin fast safely
  });
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material.restitution = 1.0f, .zero_friction = true, .enable_hit_events = s->enable_hit_events };
  if (s->shape_type == BOUNCE_HOUSE_CIRCLE) {
    ek_phys2d_shape_create_circle(w, s->body, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  } else if (s->shape_type == BOUNCE_HOUSE_CAPSULE) {
    ek_phys2d_shape_create_capsule(w, s->body, &sd, &(ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f });
  } else {
    f32 h = 0.1f;
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(20.0f * h, h);
    ek_phys2d_shape_create_polygon(w, s->body, &sd, &box);
  }
}

static void bounce_house_create(demo_ctx_t *c) {
  bounce_house_t *s = DEMO_STATE(bounce_house_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 0.45f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  const ek_phys2d_segment_t walls[4] = {
    { { -10.0f, -10.0f }, { 10.0f, -10.0f } }, { { 10.0f, -10.0f }, { 10.0f, 10.0f } },
    { { 10.0f, 10.0f }, { -10.0f, 10.0f } },   { { -10.0f, 10.0f }, { -10.0f, -10.0f } },
  };
  for (u32 i = 0u; i < 4u; ++i) ek_phys2d_shape_create_segment(c->world, ground, NULL, &walls[i]);
  s->shape_type = BOUNCE_HOUSE_CIRCLE;
  s->body = EK_PHYS2D_NULL_BODY;
  s->enable_hit_events = true;
  for (u32 i = 0u; i < 4u; ++i) s->hits[i] = (bounce_house_hit_t){ 0 };
  bounce_house_launch(c, s);
}

static void bounce_house_changed(demo_ctx_t *c, u32 param) {
  bounce_house_t *s = DEMO_STATE(bounce_house_t, c);
  if (param == 0u) bounce_house_launch(c, s);
  if (param == 1u) ek_phys2d_body_enable_hit_events(c->world, s->body, s->enable_hit_events);
}

static void bounce_house_step(demo_ctx_t *c) {
  bounce_house_t *s = DEMO_STATE(bounce_house_t, c);
  demo_world_step(c);
  s32 step = (s32)c->step_count;
  ek_phys2d_contact_events_t events = ek_phys2d_world_contact_events(c->world);
  for (u32 i = 0u; i < events.hit_count; ++i) {
    const ek_phys2d_contact_hit_event_t *ev = &events.hit_events[i];
    bounce_house_hit_t *e = &s->hits[0]; // the oldest is replaced
    for (u32 j = 1u; j < 4u; ++j) {
      if (s->hits[j].step_index < e->step_index) e = &s->hits[j];
    }
    e->point = ev->point;
    e->speed = ev->approach_speed;
    e->step_index = step;
  }
  for (u32 i = 0u; i < 4u; ++i) {
    const bounce_house_hit_t *e = &s->hits[i];
    if (e->step_index > 0 && step <= e->step_index + 30) {
      demo_draw_circle(c, e->point, 0.1f, DEMO_COLOR_ORANGE_RED);
      demo_draw_string(c, e->point, DEMO_COLOR_WHITE, "{}", sp_fmt_str(demo_f(c, e->speed, 1)));
    }
  }
}

static const c8 *const BOUNCE_HOUSE_SHAPES[] = { "Circle", "Capsule", "Box" };

static const demo_param_t BOUNCE_HOUSE_PARAMS[] = {
  DEMO_PARAM_CHOICE(bounce_house_t, shape_type, "Shape", BOUNCE_HOUSE_SHAPES),
  DEMO_PARAM_BOOL(bounce_house_t, enable_hit_events, "hit events"),
};

static const demo_def_t DEMO_BOUNCE_HOUSE = {
  .category = "Continuous",
  .name = "Bounce House",
  .help = "A bullet that keeps all its speed bouncing in a box; its hits, and how fast.",
  .state_size = sizeof(bounce_house_t),
  .params = DEMO_PARAMS(BOUNCE_HOUSE_PARAMS),
  .create = bounce_house_create,
  .step = bounce_house_step,
  .changed = bounce_house_changed,
};
