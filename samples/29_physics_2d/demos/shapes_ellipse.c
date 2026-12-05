// Shapes / Ellipse: a thin diamond rounded into an ellipse-like shape, a hundred of them.
static void ellipse_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_zoom = 25.0f * 0.55f;
  c->camera_center = (ek_vec2_t){ 2.0f, 8.0f };
  rounded_ground(w);

  static const ek_vec2_t points[6] = {
    { 0.0f, -0.25f }, { 0.0f, 0.25f }, { 0.05f, 0.075f }, { -0.05f, 0.075f }, { 0.05f, -0.075f }, { -0.05f, -0.075f },
  };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 6u, DEMO_LINEAR_SLOP);
  ek_phys2d_polygon_t poly = ek_phys2d_poly_from_hull(&hull, 0.2f);
  ek_phys2d_shape_desc_t sd = { .material.rolling_resistance = 0.2f };
  f32 y = 2.0f;
  for (s32 i = 0; i < 10; ++i) {
    f32 x = -5.0f;
    for (s32 j = 0; j < 10; ++j) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, body, &sd, &poly);
      x += 1.0f;
    }
    y += 1.0f;
  }
}

static const demo_def_t DEMO_ELLIPSE = {
  .category = "Shapes",
  .name = "Ellipse",
  .help = "A rounded diamond rolls like an ellipse.",
  .create = ellipse_create,
};
