// Stacking / Arch: an arch of sixteen blocks with a keystone, and boxes on top. Only friction holds it.
static void arch_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.35f;
  ek_vec2_t ps1[9] = { { 16.0f, 0.0f },
                       { 14.93803712795643f, 5.133601056842984f },
                       { 13.79871746027416f, 10.24928069555078f },
                       { 12.56252963284711f, 15.34107019122473f },
                       { 11.20040987372525f, 20.39856541571217f },
                       { 9.66521217819836f, 25.40369899225096f },
                       { 7.87179930638133f, 30.3179337000085f },
                       { 5.635199558196225f, 35.03820717801641f },
                       { 2.405937953536585f, 39.09554102558315f } };
  ek_vec2_t ps2[9] = { { 24.0f, 0.0f },
                       { 22.33619528222415f, 6.02299846205841f },
                       { 20.54936888969905f, 12.00964361211476f },
                       { 18.60854610798073f, 17.9470321677465f },
                       { 16.46769273811807f, 23.81367936585418f },
                       { 14.05325025774858f, 29.57079353071012f },
                       { 11.23551045834022f, 35.13775818285372f },
                       { 7.752568160730571f, 40.30450679009583f },
                       { 3.016931552701656f, 44.28891593799322f } };
  f32 scale = 0.25f;
  for (s32 i = 0; i < 9; ++i) {
    ps1[i] = ek_vec2_scale(ps1[i], scale);
    ps2[i] = ek_vec2_scale(ps2[i], scale);
  }
  ek_phys2d_shape_desc_t sd = { .material.friction = 0.6f };
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_segment_t segment = { { -100.0f, 0.0f }, { 100.0f, 0.0f } };
    ek_phys2d_shape_create_segment(c->world, ground, &sd, &segment);
  }
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  for (s32 i = 0; i < 8; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_vec2_t ps[4] = { ps1[i], ps2[i], ps2[i + 1], ps1[i + 1] };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(ps, 4u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_from_hull(&hull, 0.0f);
    ek_phys2d_shape_create_polygon(c->world, body, &sd, &polygon);
  }
  for (s32 i = 0; i < 8; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_vec2_t ps[4] = { { -ps2[i].x, ps2[i].y }, { -ps1[i].x, ps1[i].y }, { -ps1[i + 1].x, ps1[i + 1].y }, { -ps2[i + 1].x, ps2[i + 1].y } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(ps, 4u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_from_hull(&hull, 0.0f);
    ek_phys2d_shape_create_polygon(c->world, body, &sd, &polygon);
  }
  {
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_vec2_t ps[4] = { ps1[8], ps2[8], { -ps2[8].x, ps2[8].y }, { -ps1[8].x, ps1[8].y } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(ps, 4u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_from_hull(&hull, 0.0f);
    ek_phys2d_shape_create_polygon(c->world, body, &sd, &polygon);
  }
  for (s32 i = 0; i < 4; ++i) {
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(2.0f, 0.5f);
    bd.position = (ek_vec2_t){ 0.0f, 0.5f + ps2[8].y + 1.0f * (f32)i };
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_polygon(c->world, body, &sd, &box);
  }
}

static const demo_def_t DEMO_ARCH = {
  .category = "Stacking", .name = "Arch", .help = "Sixteen blocks and a keystone; friction holds them.", .create = arch_create,
};
