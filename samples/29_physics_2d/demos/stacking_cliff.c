// Stacking / Cliff: capsules, squares and circles slide off ledges at low friction.
typedef struct {
  ek_phys2d_body_h bodies[9];
  bool flip;
} cliff_t;

static void cliff_create_bodies(demo_ctx_t *c) {
  cliff_t *s = DEMO_STATE(cliff_t, c);
  for (s32 i = 0; i < 9; ++i) {
    if (s->bodies[i].v != 0u) {
      ek_phys2d_body_destroy(c->world, s->bodies[i]);
      s->bodies[i] = (ek_phys2d_body_h){ 0 };
    }
  }
  f32 sign = s->flip ? -1.0f : 1.0f;
  ek_phys2d_capsule_t capsule = { { -0.25f, 0.0f }, { 0.25f, 0.0f }, 0.25f };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  ek_phys2d_polygon_t square = ek_phys2d_poly_square(0.5f);
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  {
    ek_phys2d_shape_desc_t sd = { .material.friction = 0.01f };
    bd.linear_velocity = (ek_vec2_t){ 2.0f * sign, 0.0f };
    f32 offset = s->flip ? -4.0f : 0.0f;
    bd.position = (ek_vec2_t){ -9.0f + offset, 4.25f };
    s->bodies[0] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_capsule(c->world, s->bodies[0], &sd, &capsule);
    bd.position = (ek_vec2_t){ 2.0f + offset, 4.75f };
    s->bodies[1] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_capsule(c->world, s->bodies[1], &sd, &capsule);
    bd.position = (ek_vec2_t){ 13.0f + offset, 4.75f };
    s->bodies[2] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_capsule(c->world, s->bodies[2], &sd, &capsule);
  }
  {
    ek_phys2d_shape_desc_t sd = { .material.friction = 0.01f };
    bd.linear_velocity = (ek_vec2_t){ 2.5f * sign, 0.0f };
    bd.position = (ek_vec2_t){ -11.0f, 4.5f };
    s->bodies[3] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_polygon(c->world, s->bodies[3], &sd, &square);
    bd.position = (ek_vec2_t){ 0.0f, 5.0f };
    s->bodies[4] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_polygon(c->world, s->bodies[4], &sd, &square);
    bd.position = (ek_vec2_t){ 11.0f, 5.0f };
    s->bodies[5] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_polygon(c->world, s->bodies[5], &sd, &square);
  }
  {
    ek_phys2d_shape_desc_t sd = { .material.friction = 0.2f };
    bd.linear_velocity = (ek_vec2_t){ 1.5f * sign, 0.0f };
    f32 offset = s->flip ? 4.0f : 0.0f;
    bd.position = (ek_vec2_t){ -13.0f + offset, 4.5f };
    s->bodies[6] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_circle(c->world, s->bodies[6], &sd, &circle);
    bd.position = (ek_vec2_t){ -2.0f + offset, 5.0f };
    s->bodies[7] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_circle(c->world, s->bodies[7], &sd, &circle);
    bd.position = (ek_vec2_t){ 9.0f + offset, 5.0f };
    s->bodies[8] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_circle(c->world, s->bodies[8], &sd, &circle);
  }
}

static void cliff_create(demo_ctx_t *c) {
  cliff_t *s = DEMO_STATE(cliff_t, c);
  c->camera_zoom = 25.0f * 0.5f;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(100.0f, 1.0f, (ek_vec2_t){ 0.0f, -1.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
    ek_phys2d_segment_t segment = { { -14.0f, 4.0f }, { -8.0f, 4.0f } };
    ek_phys2d_shape_create_segment(c->world, ground, NULL, &segment);
    box = ek_phys2d_poly_offset_box(3.0f, 0.5f, (ek_vec2_t){ 0.0f, 4.0f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
    ek_phys2d_capsule_t capsule = { { 8.5f, 4.0f }, { 13.5f, 4.0f }, 0.5f };
    ek_phys2d_shape_create_capsule(c->world, ground, NULL, &capsule);
  }
  s->flip = false;
  EK_MEM_ZERO(s->bodies, sizeof(s->bodies));
  cliff_create_bodies(c);
}

static void cliff_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  cliff_t *s = DEMO_STATE(cliff_t, c);
  s->flip = !s->flip;
  cliff_create_bodies(c);
}

static const demo_param_t CLIFF_PARAMS[] = { DEMO_PARAM_BUTTON("Flip") };

static const demo_def_t DEMO_CLIFF = {
  .category = "Stacking", .name = "Cliff", .help = "Shapes slide off ledges at low friction.",
  .state_size = sizeof(cliff_t), .create = cliff_create, .changed = cliff_changed, .params = DEMO_PARAMS(CLIFF_PARAMS),
};
