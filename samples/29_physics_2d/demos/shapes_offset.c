// Shapes / Offset: shapes placed away from their body's origin.
static void offset_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_zoom = 25.0f * 0.55f;
  c->camera_center = (ek_vec2_t){ 2.0f, 8.0f };

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { -1.0f, 1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(1.0f, 1.0f, (ek_vec2_t){ 10.0f, -2.0f }, ek_phys2d_rot_make(0.5f * EK_PI));
  ek_phys2d_shape_create_polygon(w, ground, NULL, &box);

  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 13.5f, -0.75f } });
  ek_phys2d_shape_create_capsule(w, body, NULL, &(ek_phys2d_capsule_t){ { -5.0f, 1.0f }, { -4.0f, 1.0f }, 0.25f });

  body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.0f } });
  box = ek_phys2d_poly_offset_box(0.75f, 0.5f, (ek_vec2_t){ 9.0f, 2.0f }, ek_phys2d_rot_make(0.5f * EK_PI));
  ek_phys2d_shape_create_polygon(w, body, NULL, &box);
}

static void offset_step(demo_ctx_t *c) {
  demo_world_step(c);
  demo_draw_transform(c, (ek_phys2d_transform_t){ { 0.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY });
}

static const demo_def_t DEMO_OFFSET = {
  .category = "Shapes",
  .name = "Offset",
  .help = "Shapes far from their body's origin (the axes show the world's).",
  .create = offset_create,
  .step = offset_step,
};
