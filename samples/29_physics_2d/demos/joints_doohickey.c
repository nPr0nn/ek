// Joints / Doohickey: four doohickeys (wheels, motorised bars and a springy slider) drop on a step.

static void doohickey_farm_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 25.0f * 0.35f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(1.0f, 1.0f, (ek_vec2_t){ 0.0f, 1.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &box);

  f32 y = 4.0f;
  for (u32 i = 0u; i < 4u; ++i) {
    doohickey_t d;
    doohickey_spawn(&d, w, (ek_vec2_t){ 0.0f, y }, 0.5f);
    y += 2.0f;
  }
}

static const demo_def_t DEMO_DOOHICKEY = {
  .category = "Joints",
  .name = "Doohickey",
  .help = "Doohickeys: wheels with motorised bars joined by a springy slider.",
  .create = doohickey_farm_create,
};
