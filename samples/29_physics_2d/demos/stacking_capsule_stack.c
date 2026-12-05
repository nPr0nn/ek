// Stacking / Capsule Stack: twenty capsules in a column.
static void capsule_stack_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 6.0f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_box(10.0f, 1.0f);
    ek_phys2d_shape_create_polygon(c->world, ground, NULL, &polygon);
  }
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  f32 a = 0.25f;
  ek_phys2d_capsule_t capsule = { { -4.0f * a, 0.0f }, { 4.0f * a, 0.0f }, a };
  f32 y = 2.0f * a;
  for (s32 i = 0; i < 20; ++i) {
    bd.position.y = y;
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_capsule(c->world, body, NULL, &capsule);
    y += 3.0f * a;
  }
}

static const demo_def_t DEMO_CAPSULE_STACK = {
  .category = "Stacking", .name = "Capsule Stack", .help = "Twenty capsules in a column.", .create = capsule_stack_create,
};
