// Bodies / Mixed Locks: boxes locked in different ways (fixed rotation, one axis, both axes and rotation) by
// motion lock joints to the ground.
static void mixed_locks_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 2.5f };
  c->camera_zoom = 3.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f);
  struct { ek_phys_body_type_t type; ek_vec2_t position; bool fixed; const c8 *name; demo_motion_lock_t lock; bool locked; } bodies[] = {
    { EK_PHYS_STATIC, { 2.0f, 1.0f }, false, "static", { 0 }, false },
    { EK_PHYS_DYNAMIC, { 1.0f, 1.0f }, false, "free", { 0 }, false },
    { EK_PHYS_DYNAMIC, { 1.0f, 3.0f }, false, "free", { 0 }, false },
    { EK_PHYS_DYNAMIC, { -1.0f, 1.0f }, true, "angular z", { 0 }, false },
    { EK_PHYS_DYNAMIC, { -2.0f, 2.0f }, false, "linear x", { .linear_x = true }, true },
    { EK_PHYS_DYNAMIC, { -1.0f, 2.5f }, false, "lin y ang z", { .linear_y = true, .fixed_rotation = true }, true },
    { EK_PHYS_DYNAMIC, { 0.0f, 1.0f }, false, "full", { .linear_x = true, .linear_y = true, .fixed_rotation = true }, true },
  };
  for (u32 i = 0u; i < sizeof(bodies) / sizeof(bodies[0]); ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = bodies[i].type, .position = bodies[i].position,
                                                                   .fixed_rotation = bodies[i].fixed, .name = bodies[i].name });
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    if (bodies[i].locked) demo_create_motion_lock(c, ground, body, bodies[i].lock);
  }
}

static const demo_def_t DEMO_MIXED_LOCKS = {
  .category = "Bodies",
  .name = "Mixed Locks",
  .help = "Boxes free, without rotation, on one axis, and fully locked.",
  .create = mixed_locks_create,
};
