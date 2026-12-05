// Joints / Filter Joint: a filter joint only stops two bodies colliding with each other: the boxes pass through
// each other but still land on the ground.

static void filter_joint_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 7.0f };
  c->camera_zoom = 25.0f * 0.4f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_square(2.0f);
  ek_phys2d_body_h body1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -4.0f, 2.0f } });
  ek_phys2d_shape_create_polygon(w, body1, NULL, &box);
  ek_phys2d_body_h body2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 4.0f, 2.0f } });
  ek_phys2d_shape_create_polygon(w, body2, NULL, &box);
  ek_phys2d_joint_create_filter(w, &(ek_phys2d_filter_joint_desc_t){ .base = { .body_a = body1, .body_b = body2 } });
}

static const demo_def_t DEMO_FILTER_JOINT = {
  .category = "Joints",
  .name = "Filter Joint",
  .help = "A filter joint stops two boxes colliding with each other; drag one through the other.",
  .create = filter_joint_create,
};
