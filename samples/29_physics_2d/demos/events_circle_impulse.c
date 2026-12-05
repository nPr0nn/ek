// Events / Circle Impulse: a 1 kg ball hits the ground at 25 m/s; hit events report the approach speed and the
// contact's impulses (with or without gravity and restitution) to compare with the momentum.

#define CIRCLE_IMPULSE_EVENTS 16

typedef struct {
  f32 impulse, total_impulse, speed;
} circle_impulse_event_t;

typedef struct {
  f32 mass;
  circle_impulse_event_t events[CIRCLE_IMPULSE_EVENTS];
  u32 event_count;
  ek_phys2d_body_h body;
  f32 gravity;
  f32 restitution;
  bool use_gravity;
  bool use_restitution;
} circle_impulse_t;

static void circle_impulse_spawn(demo_ctx_t *c, circle_impulse_t *s) {
  ek_phys2d_world_t *w = c->world;
  if (s->body.v != 0u) {
    ek_phys2d_body_destroy(w, s->body);
    s->body = EK_PHYS2D_NULL_BODY;
  }
  s->event_count = 0u;
  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .gravity_scale = s->use_gravity ? 1.0f : 0.0f, .zero_gravity_scale = !s->use_gravity,
    .linear_velocity = { 0.0f, -25.0f }, .position = { 0.0f, 5.5f } });
  ek_phys2d_shape_create_circle(w, s->body, &(ek_phys2d_shape_desc_t){
    .enable_hit_events = true, .zero_friction = true,
    .material = { .friction = 0.0f, .restitution = s->use_restitution ? s->restitution : 0.0f } },
    &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.25f });
  ek_phys2d_mass_data_t md = ek_phys2d_body_get_mass_data(w, s->body);
  f32 ratio = s->mass / md.mass;
  md.mass = s->mass;
  md.inertia *= ratio;
  ek_phys2d_body_set_mass_data(w, s->body, md);
}

static void circle_impulse_create(demo_ctx_t *c) {
  circle_impulse_t *s = DEMO_STATE(circle_impulse_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 2.7f };
  c->camera_zoom = 3.4f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  s->gravity = 10.0f;
  s->restitution = 0.25f;
  s->use_gravity = false;
  s->use_restitution = false;
  s->mass = 1.0f;
  s->body = EK_PHYS2D_NULL_BODY;
  circle_impulse_spawn(c, s);
}

static void circle_impulse_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  circle_impulse_spawn(c, DEMO_STATE(circle_impulse_t, c));
}

static void circle_impulse_step(demo_ctx_t *c) {
  circle_impulse_t *s = DEMO_STATE(circle_impulse_t, c);
  demo_world_step(c);
  ek_phys2d_contact_events_t ev = ek_phys2d_world_contact_events(c->world);
  for (u32 i = 0u; i < ev.hit_count; ++i) {
    const ek_phys2d_contact_hit_event_t *e = &ev.hit_events[i];
    demo_draw_point(c, e->point, 10.0f, 0xFFFFFFu);
    ek_phys2d_contact_data_t data = ek_phys2d_contact_get_data(c->world, e->contact);
    circle_impulse_event_t r = { .speed = e->approach_speed };
    if (data.manifold.point_count > 0u) {
      r.impulse = data.manifold.points[0].normal_impulse;
      r.total_impulse = data.manifold.points[0].total_normal_impulse;
    }
    if (s->event_count < CIRCLE_IMPULSE_EVENTS) s->events[s->event_count++] = r;
  }
  demo_text(c, "mass = {}, gravity = {}, restitution = {}", sp_fmt_str(demo_g(c, s->mass)), sp_fmt_str(demo_g(c, s->use_gravity ? 10.0f : 0.0f)), sp_fmt_str(demo_g(c, s->use_restitution ? s->restitution : 0.0f)));
  for (u32 i = 0u; i < s->event_count; ++i) {
    const circle_impulse_event_t *r = &s->events[i];
    demo_text(c, "hit speed = {}, hit momentum = {}, final impulse = {}, total impulse = {}", sp_fmt_str(demo_g(c, r->speed)), sp_fmt_str(demo_g(c, (s->mass * r->speed))), sp_fmt_str(demo_g(c, r->impulse)), sp_fmt_str(demo_g(c, r->total_impulse)));
  }
}

static const demo_param_t CIRCLE_IMPULSE_PARAMS[] = {
  DEMO_PARAM_BOOL(circle_impulse_t, use_gravity, "gravity"),
  DEMO_PARAM_BOOL(circle_impulse_t, use_restitution, "restitution"),
};

static const demo_def_t DEMO_CIRCLE_IMPULSE = {
  .category = "Events",
  .name = "Circle Impulse",
  .help = "Hit events against the ball's momentum, with or without gravity and restitution.",
  .state_size = sizeof(circle_impulse_t),
  .params = DEMO_PARAMS(CIRCLE_IMPULSE_PARAMS),
  .create = circle_impulse_create,
  .step = circle_impulse_step,
  .changed = circle_impulse_changed,
};
