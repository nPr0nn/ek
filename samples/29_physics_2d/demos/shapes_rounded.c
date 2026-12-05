// Shapes / Rounded: random rounded polygons with rolling resistance, in a box.
static void rounded_ground(ek_phys2d_world_t *w) {
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(20.0f, 1.0f, (ek_vec2_t){ 0.0f, -1.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
  box = ek_phys2d_poly_offset_box(1.0f, 5.0f, (ek_vec2_t){ 19.0f, 5.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
  box = ek_phys2d_poly_offset_box(1.0f, 5.0f, (ek_vec2_t){ -19.0f, 5.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &box);
}

static void rounded_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_zoom = 25.0f * 0.55f;
  c->camera_center = (ek_vec2_t){ 2.0f, 8.0f };
  rounded_ground(w);
  ek_phys2d_shape_desc_t sd = { .material.rolling_resistance = 0.3f };
  f32 y = 2.0f;
  for (s32 i = 0; i < 10; ++i) {
    f32 x = -5.0f;
    for (s32 j = 0; j < 10; ++j) {
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_polygon_t poly = demo_random_polygon(c, 0.5f);
      poly.radius = demo_random_float_range(c, 0.05f, 0.25f);
      ek_phys2d_shape_create_polygon(w, body, &sd, &poly);
      x += 1.0f;
    }
    y += 1.0f;
  }
}

static const demo_def_t DEMO_ROUNDED = {
  .category = "Shapes",
  .name = "Rounded",
  .help = "Random polygons with rounded corners.",
  .create = rounded_create,
};
