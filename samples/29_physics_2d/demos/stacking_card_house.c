// Stacking / Card House (from PEEL): thin cards, friction 0.7.
static void card_house_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.75f, 0.9f };
  c->camera_zoom = 25.0f * 0.05f;
  ek_phys2d_body_desc_t bd = { .position = { 0.0f, -2.0f } };
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &bd);
  ek_phys2d_shape_desc_t sd = { .material.friction = 0.7f };
  ek_phys2d_polygon_t ground_box = ek_phys2d_poly_box(40.0f, 2.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, &sd, &ground_box);

  f32 card_height = 0.2f;
  f32 card_thickness = 0.001f;
  f32 angle0 = 25.0f * EK_PI / 180.0f;
  f32 angle1 = -25.0f * EK_PI / 180.0f;
  f32 angle2 = 0.5f * EK_PI;
  ek_phys2d_polygon_t card_box = ek_phys2d_poly_box(card_thickness, card_height);
  bd.type = EK_PHYS_DYNAMIC;
  s32 nb = 5;
  f32 z0 = 0.0f;
  f32 y = card_height - 0.02f;
  while (nb) {
    f32 z = z0;
    for (s32 i = 0; i < nb; i++) {
      if (i != nb - 1) {
        bd.position = (ek_vec2_t){ z + 0.25f, y + card_height - 0.015f };
        bd.rotation = ek_phys2d_rot_make(angle2);
        ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
        ek_phys2d_shape_create_polygon(c->world, body, &sd, &card_box);
      }
      bd.position = (ek_vec2_t){ z, y };
      bd.rotation = ek_phys2d_rot_make(angle1);
      ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
      ek_phys2d_shape_create_polygon(c->world, body, &sd, &card_box);
      z += 0.175f;
      bd.position = (ek_vec2_t){ z, y };
      bd.rotation = ek_phys2d_rot_make(angle0);
      body = ek_phys2d_body_create(c->world, &bd);
      ek_phys2d_shape_create_polygon(c->world, body, &sd, &card_box);
      z += 0.175f;
    }
    y += card_height * 2.0f - 0.03f;
    z0 += 0.175f;
    nb--;
  }
}

static const demo_def_t DEMO_CARD_HOUSE = {
  .category = "Stacking", .name = "Card House", .help = "Thin cards, friction 0.7.", .create = card_house_create,
};
