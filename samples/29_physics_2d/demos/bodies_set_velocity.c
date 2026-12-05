// Bodies / Set Velocity: a box pushed into the ground by setting its velocity every step; the contact holds it.
typedef struct {
  ek_phys2d_body_h body;
} set_velocity_t;

static void set_velocity_create(demo_ctx_t *c) {
  set_velocity_t *s = DEMO_STATE(set_velocity_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 2.5f };
  c->camera_zoom = 3.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -0.25f } });
  ek_phys2d_polygon_t floor_box = ek_phys2d_poly_box(20.0f, 0.25f);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &floor_box);

  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.5f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f);
  ek_phys2d_shape_create_polygon(w, s->body, NULL, &box);
}

static void set_velocity_step(demo_ctx_t *c) {
  set_velocity_t *s = DEMO_STATE(set_velocity_t, c);
  demo_world_step(c);
  ek_phys2d_body_set_linear_velocity(c->world, s->body, (ek_vec2_t){ 0.0f, -20.0f });
  ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->body);
  demo_text(c, "(x, y) = ({}, {})", sp_fmt_str(demo_g_pro(c, p.x, 2)), sp_fmt_str(demo_g_pro(c, p.y, 2)));
}

static const demo_def_t DEMO_SET_VELOCITY = {
  .category = "Bodies",
  .name = "Set Velocity",
  .help = "The box's velocity is set downwards every step; the ground still holds it.",
  .state_size = sizeof(set_velocity_t),
  .create = set_velocity_create,
  .step = set_velocity_step,
};
