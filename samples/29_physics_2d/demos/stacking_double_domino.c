// Stacking / Double Domino: a row of dominoes, the first one pushed.
static void double_domino_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 4.0f };
  c->camera_zoom = 25.0f * 0.25f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(100.0f, 1.0f);
    ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  }
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.125f, 0.5f);
  ek_phys2d_shape_desc_t sd = { .material.friction = 0.6f };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  s32 count = 15;
  f32 x = -0.5f * (f32)count;
  for (s32 i = 0; i < count; ++i) {
    bd.position = (ek_vec2_t){ x, 0.5f };
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_polygon(c->world, body, &sd, &box);
    if (i == 0) ek_phys2d_body_apply_linear_impulse(c->world, body, (ek_vec2_t){ 0.2f, 0.0f }, (ek_vec2_t){ x, 1.0f }, true);
    x += 1.0f;
  }
}

static const demo_def_t DEMO_DOUBLE_DOMINO = {
  .category = "Stacking", .name = "Double Domino", .help = "Fifteen dominoes; the first is pushed.", .create = double_domino_create,
};
