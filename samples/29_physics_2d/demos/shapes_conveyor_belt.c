// Shapes / Conveyor Belt: a static rounded box with a tangent speed carries boxes along.
static void conveyor_belt_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 2.0f, 7.5f };
  c->camera_zoom = 12.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_body_h belt = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { -5.0f, 5.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(10.0f, 0.25f, 0.25f);
  ek_phys2d_shape_create_polygon(w, belt, &(ek_phys2d_shape_desc_t){ .material = { .friction = 0.8f, .tangent_speed = 2.0f } }, &box);

  ek_phys2d_polygon_t cube = ek_phys2d_poly_square(0.5f);
  for (s32 i = 0; i < 5; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -10.0f + 2.0f * (f32)i, 7.0f } });
    ek_phys2d_shape_create_polygon(w, body, NULL, &cube);
  }
}

static const demo_def_t DEMO_CONVEYOR_BELT = {
  .category = "Shapes",
  .name = "Conveyor Belt",
  .help = "The belt is static: its tangent speed moves what sits on it.",
  .create = conveyor_belt_create,
};
