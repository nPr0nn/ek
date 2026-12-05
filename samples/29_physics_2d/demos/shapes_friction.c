// Shapes / Friction: boxes of falling friction sliding down ramps.
static void friction_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 14.0f };
  c->camera_zoom = 25.0f * 0.6f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_desc_t gd = { .material.friction = 0.2f };
  ek_phys2d_shape_create_segment(w, ground, &gd, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(13.0f, 0.25f, (ek_vec2_t){ -4.0f, 22.0f }, ek_phys2d_rot_make(-0.25f));
  ek_phys2d_shape_create_polygon(w, ground, &gd, &box);
  box = ek_phys2d_poly_offset_box(0.25f, 1.0f, (ek_vec2_t){ 10.5f, 19.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, &gd, &box);
  box = ek_phys2d_poly_offset_box(13.0f, 0.25f, (ek_vec2_t){ 4.0f, 14.0f }, ek_phys2d_rot_make(0.25f));
  ek_phys2d_shape_create_polygon(w, ground, &gd, &box);
  box = ek_phys2d_poly_offset_box(0.25f, 1.0f, (ek_vec2_t){ -10.5f, 11.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, &gd, &box);
  box = ek_phys2d_poly_offset_box(13.0f, 0.25f, (ek_vec2_t){ -4.0f, 6.0f }, ek_phys2d_rot_make(-0.25f));
  ek_phys2d_shape_create_polygon(w, ground, &gd, &box);

  ek_phys2d_polygon_t cube = ek_phys2d_poly_box(0.5f, 0.5f);
  static const f32 friction[5] = { 0.75f, 0.5f, 0.35f, 0.1f, 0.0f };
  for (s32 i = 0; i < 5; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -15.0f + 4.0f * (f32)i, 28.0f } });
    ek_phys2d_shape_desc_t sd = { .density = 25.0f, .material.friction = friction[i], .zero_friction = friction[i] == 0.0f };
    ek_phys2d_shape_create_polygon(w, body, &sd, &cube);
  }
}

static const demo_def_t DEMO_FRICTION = {
  .category = "Shapes",
  .name = "Friction",
  .help = "Friction 0.75, 0.5, 0.35, 0.1 and 0, left to right.",
  .create = friction_create,
};
