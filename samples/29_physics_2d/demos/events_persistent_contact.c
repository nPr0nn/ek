// Events / Persistent Contact: a ball rolls over a chain of segments; its contact is followed by id from the begin
// event to the end event, drawing the impulse at each point.

typedef struct {
  ek_phys2d_contact_h contact;
} persistent_contact_t;

static void persistent_contact_create(demo_ctx_t *c) {
  persistent_contact_t *s = DEMO_STATE(persistent_contact_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 6.0f };
  c->camera_zoom = 7.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_vec2_t points[22];
  f32 x = 10.0f;
  for (u32 i = 0u; i < 20u; ++i) {
    points[i] = (ek_vec2_t){ x, 0.0f };
    x -= 1.0f;
  }
  points[20] = (ek_vec2_t){ -9.0f, 10.0f };
  points[21] = (ek_vec2_t){ 10.0f, 10.0f };
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){ .points = points, .count = 22u, .is_loop = true });

  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -8.0f, 1.0f }, .linear_velocity = { 2.0f, 0.0f } });
  ek_phys2d_shape_create_circle(w, body, &(ek_phys2d_shape_desc_t){ .enable_contact_events = true }, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  s->contact = (ek_phys2d_contact_h){ 0 };
}

static void persistent_contact_step(demo_ctx_t *c) {
  persistent_contact_t *s = DEMO_STATE(persistent_contact_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);

  ek_phys2d_contact_events_t ev = ek_phys2d_world_contact_events(w);
  if (ev.begin_count > 0u) s->contact = ev.begin_events[0].contact;
  for (u32 i = 0u; i < ev.end_count; ++i) {
    if (ev.end_events[i].contact.v == s->contact.v) { s->contact = (ek_phys2d_contact_h){ 0 }; break; }
  }
  if (s->contact.v != 0u && ek_phys2d_contact_valid(w, s->contact)) {
    ek_phys2d_contact_data_t data = ek_phys2d_contact_get_data(w, s->contact);
    for (u32 i = 0u; i < data.manifold.point_count; ++i) {
      const ek_phys2d_manifold_point_t *mp = &data.manifold.points[i];
      ek_vec2_t p1 = ek_vec2_add(ek_phys2d_body_get_world_center(w, ek_phys2d_shape_get_body(w, data.shape_a)), mp->anchor_a);
      ek_vec2_t p2 = { p1.x + mp->total_normal_impulse * data.manifold.normal.x, p1.y + mp->total_normal_impulse * data.manifold.normal.y };
      demo_draw_segment(c, p1, p2, 0xDC143Cu);
      demo_draw_point(c, p1, 6.0f, 0xDC143Cu);
      demo_draw_string(c, p1, 0xFFFFFFu, "{}", sp_fmt_str(demo_f(c, mp->total_normal_impulse, 2)));
    }
  } else {
    s->contact = (ek_phys2d_contact_h){ 0 };
  }
}

static const demo_def_t DEMO_PERSISTENT_CONTACT = {
  .category = "Events",
  .name = "Persistent Contact",
  .help = "A contact followed by its id while the ball rolls across many segments.",
  .state_size = sizeof(persistent_contact_t),
  .create = persistent_contact_create,
  .step = persistent_contact_step,
};
