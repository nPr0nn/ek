// Shapes / Chain Link: two open chains joined end to end, each one's ghosts on the other, so shapes cross the
// seam smoothly.
static void chain_link_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 25.0f * 0.5f;

  // An open chain's first and last points are its ghosts
  static const ek_vec2_t points1[] = { { 40.0f, 1.0f }, { 0.0f, 0.0f }, { -40.0f, 0.0f }, { -40.0f, -1.0f }, { 0.0f, -1.0f }, { 40.0f, -1.0f } };
  static const ek_vec2_t points2[] = { { -40.0f, -1.0f }, { 0.0f, -1.0f }, { 40.0f, -1.0f }, { 40.0f, 0.0f }, { 0.0f, 0.0f }, { -40.0f, 0.0f } };
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){ .points = points1, .count = 6u });
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){ .points = points2, .count = 6u });

  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -5.0f, 2.0f } });
  ek_phys2d_shape_create_circle(w, body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 2.0f } });
  ek_phys2d_shape_create_capsule(w, body, NULL, &(ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f });
  body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 5.0f, 2.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_shape_create_polygon(w, body, NULL, &box);
}

static void chain_link_step(demo_ctx_t *c) {
  demo_world_step(c);
  demo_text(c, "This shows how to link together two chain shapes");
}

static const demo_def_t DEMO_CHAIN_LINK = {
  .category = "Shapes",
  .name = "Chain Link",
  .help = "Two chains linked through their ghost points.",
  .create = chain_link_create,
  .step = chain_link_step,
};
