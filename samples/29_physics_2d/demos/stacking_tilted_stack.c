// Stacking / Tilted Stack: ten leaning columns of rounded boxes.
enum { TILTED_COLUMNS = 10, TILTED_ROWS = 10 };

static void tilted_stack_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 7.5f, 7.5f };
  c->camera_zoom = 20.0f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(1000.0f, 1.0f);
    ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  }
  ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(0.45f, 0.45f, 0.05f);
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material.friction = 0.3f };
  f32 offset = 0.2f;
  f32 dx = 5.0f;
  f32 xroot = -0.5f * dx * ((f32)TILTED_COLUMNS - 1.0f);
  for (s32 j = 0; j < TILTED_COLUMNS; ++j) {
    f32 x = xroot + (f32)j * dx;
    for (s32 i = 0; i < TILTED_ROWS; ++i) {
      ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { x + offset * (f32)i, 0.5f + 1.0f * (f32)i } };
      ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
      ek_phys2d_shape_create_polygon(c->world, body, &sd, &box);
    }
  }
}

static const demo_def_t DEMO_TILTED_STACK = {
  .category = "Stacking", .name = "Tilted Stack", .help = "Ten leaning columns of rounded boxes.",
  .create = tilted_stack_create,
};
