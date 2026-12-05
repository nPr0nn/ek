// Shapes / Recreate Static: the ground is destroyed and made again every step; the box on it must not notice.
typedef struct {
  ek_phys2d_body_h ground;
} recreate_static_t;

static void recreate_static_create(demo_ctx_t *c) {
  recreate_static_t *s = DEMO_STATE(recreate_static_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 2.5f };
  c->camera_zoom = 3.5f;
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, body, NULL, &box);
  s->ground = (ek_phys2d_body_h){ 0 };
}

static void recreate_static_step(demo_ctx_t *c) {
  recreate_static_t *s = DEMO_STATE(recreate_static_t, c);
  ek_phys2d_world_t *w = c->world;
  if (!ek_phys2d_body_is_null(s->ground)) {
    ek_phys2d_body_destroy(w, s->ground);
    s->ground = (ek_phys2d_body_h){ 0 };
  }
  s->ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  // The new ground makes its contacts at once (Box2D's invokeContactCreation)
  ek_phys2d_shape_create_segment(w, s->ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  demo_world_step(c);
}

static const demo_def_t DEMO_RECREATE_STATIC = {
  .category = "Shapes",
  .name = "Recreate Static",
  .help = "The ground is remade every step.",
  .state_size = sizeof(recreate_static_t),
  .create = recreate_static_create,
  .step = recreate_static_step,
};
