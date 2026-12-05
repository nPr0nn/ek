// Continuous / Speculative Fallback, Speculative Sliver, Speculative Ghost: the cases speculative contacts get
// wrong and how Box2D's solver copes. A thin fast box onto a ledge (a fallback keeps it from tunnelling; its shape
// sits far from its body's origin), a sliver of a triangle at 100 m/s, and a box passing a corner closer than the
// speculative distance without catching on it.

static void speculative_fallback_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 1.0f, 5.0f };
  c->camera_zoom = 25.0f * 0.25f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
    ek_vec2_t points[5] = { { -2.0f, 4.0f }, { 2.0f, 4.0f }, { 2.0f, 4.1f }, { -0.5f, 4.2f }, { -2.0f, 4.2f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 5u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t poly = ek_phys2d_poly_from_hull(&hull, 0.0f);
    ek_phys2d_shape_create_polygon(c->world, ground, NULL, &poly);
  }
  {
    f32 offset = 8.0f;
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { offset, 12.0f }, .linear_velocity = { 0.0f, -100.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(2.0f, 0.05f, (ek_vec2_t){ -offset, 0.0f }, ek_phys2d_rot_make(EK_PI));
    ek_phys2d_shape_create_polygon(c->world, body, NULL, &box);
  }
}

static void speculative_sliver_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 1.75f };
  c->camera_zoom = 2.5f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 12.0f }, .linear_velocity = { 0.0f, -100.0f } });
  ek_vec2_t points[3] = { { -2.0f, 0.0f }, { -1.0f, 0.0f }, { 2.0f, 0.5f } };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 3u, DEMO_LINEAR_SLOP);
  ek_phys2d_polygon_t poly = ek_phys2d_poly_from_hull(&hull, 0.0f);
  ek_phys2d_shape_create_polygon(c->world, body, NULL, &poly);
}

static void speculative_ghost_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 1.75f };
  c->camera_zoom = 2.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(1.0f, 0.1f, (ek_vec2_t){ 0.0f, 0.9f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);

  // The speculative distance is 0.02 m: this passes the corner just outside it
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.015f, 2.515f }, .zero_gravity_scale = true,
    .linear_velocity = { 0.1f * 1.25f * c->hertz, -0.1f * 1.25f * c->hertz } });
  ek_phys2d_polygon_t square = ek_phys2d_poly_square(0.25f);
  ek_phys2d_shape_create_polygon(c->world, body, NULL, &square);
}

static const demo_def_t DEMO_SPECULATIVE_FALLBACK = {
  .category = "Continuous",
  .name = "Speculative Fallback",
  .help = "A thin fast box onto a ledge: a fallback keeps it from tunnelling.",
  .create = speculative_fallback_create,
};

static const demo_def_t DEMO_SPECULATIVE_SLIVER = {
  .category = "Continuous",
  .name = "Speculative Sliver",
  .help = "A sliver of a triangle at 100 m/s onto the ground.",
  .create = speculative_sliver_create,
};

static const demo_def_t DEMO_SPECULATIVE_GHOST = {
  .category = "Continuous",
  .name = "Speculative Ghost",
  .help = "A box passing a corner just outside the speculative distance doesn't catch on it.",
  .create = speculative_ghost_create,
};
