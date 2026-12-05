// Bodies / Pivot: a falling stick given an angular velocity that holds its bottom end still at the start.
typedef struct {
  ek_phys2d_body_h body;
  f32 lever;
} pivot_t;

static void pivot_create(demo_ctx_t *c) {
  pivot_t *s = DEMO_STATE(pivot_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.8f, 6.4f };
  c->camera_zoom = 25.0f * 0.4f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  // Pivot about the bottom end: v + w x r = 0 there
  ek_vec2_t v = { 5.0f, 0.0f };
  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 3.0f }, .gravity_scale = 1.0f,
                                                       .linear_velocity = v });
  s->lever = 3.0f;
  ek_vec2_t r = { 0.0f, -s->lever };
  f32 omega = ek_phys2d_cross(v, r) / ek_vec2_dot(r, r);
  ek_phys2d_body_set_angular_velocity(w, s->body, omega);
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.1f, s->lever);
  ek_phys2d_shape_create_polygon(w, s->body, NULL, &box);
}

static void pivot_step(demo_ctx_t *c) {
  pivot_t *s = DEMO_STATE(pivot_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  ek_vec2_t v = ek_phys2d_body_get_linear_velocity(w, s->body);
  f32 omega = ek_phys2d_body_get_angular_velocity(w, s->body);
  ek_vec2_t r = ek_phys2d_body_world_vector(w, s->body, (ek_vec2_t){ 0.0f, -s->lever });
  ek_vec2_t vp = ek_vec2_add(v, ek_phys2d_cross_sv(omega, r));
  demo_text(c, "pivot velocity = ({}, {})", sp_fmt_str(demo_g(c, vp.x)), sp_fmt_str(demo_g(c, vp.y)));
}

static const demo_def_t DEMO_PIVOT = {
  .category = "Bodies",
  .name = "Pivot",
  .help = "The stick starts turning about its bottom end, which keeps still for a moment.",
  .state_size = sizeof(pivot_t),
  .create = pivot_create,
  .step = pivot_step,
};
