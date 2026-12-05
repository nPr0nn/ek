// Stacking / Confined: 625 circles without gravity packed in a capsule box.
enum { CONFINED_GRID = 25, CONFINED_MAX = CONFINED_GRID * CONFINED_GRID };

static void confined_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
  c->camera_zoom = 25.0f * 0.5f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_capsule_t capsule = { { -10.5f, 0.0f }, { 10.5f, 0.0f }, 0.5f };
    ek_phys2d_shape_create_capsule(c->world, ground, NULL, &capsule);
    capsule = (ek_phys2d_capsule_t){ { -10.5f, 0.0f }, { -10.5f, 20.5f }, 0.5f };
    ek_phys2d_shape_create_capsule(c->world, ground, NULL, &capsule);
    capsule = (ek_phys2d_capsule_t){ { 10.5f, 0.0f }, { 10.5f, 20.5f }, 0.5f };
    ek_phys2d_shape_create_capsule(c->world, ground, NULL, &capsule);
    capsule = (ek_phys2d_capsule_t){ { -10.5f, 20.5f }, { 10.5f, 20.5f }, 0.5f };
    ek_phys2d_shape_create_capsule(c->world, ground, NULL, &capsule);
  }
  s32 row = 0, column = 0, count = 0;
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .zero_gravity_scale = true };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  while (count < CONFINED_MAX) {
    row = 0;
    for (s32 i = 0; i < CONFINED_GRID; ++i) {
      f32 x = -8.75f + (f32)column * 18.0f / (f32)CONFINED_GRID;
      f32 y = 1.5f + (f32)row * 18.0f / (f32)CONFINED_GRID;
      bd.position = (ek_vec2_t){ x, y };
      ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
      ek_phys2d_shape_create_circle(c->world, body, NULL, &circle);
      count += 1;
      row += 1;
    }
    column += 1;
  }
}

static const demo_def_t DEMO_CONFINED = {
  .category = "Stacking", .name = "Confined", .help = "625 circles without gravity in a box.", .create = confined_create,
};
