// Continuous / Skinny Box: a thin spinning box (or capsule) thrown down at 100 m/s onto the ground beside a thin
// post. Continuous collision must catch it whatever its spin. Auto Test throws again every second.

typedef struct {
  ek_phys2d_body_h body, bullet_body;
  f32 angular_velocity;
  f32 x;
  bool capsule, auto_test, bullet;
} skinny_box_t;

static void skinny_box_launch(demo_ctx_t *c, skinny_box_t *s) {
  ek_phys2d_world_t *w = c->world;
  if (s->body.v != 0u) ek_phys2d_body_destroy(w, s->body);
  if (s->bullet_body.v != 0u) ek_phys2d_body_destroy(w, s->bullet_body);
  s->body = s->bullet_body = EK_PHYS2D_NULL_BODY;
  s->angular_velocity = demo_random_float_range(c, -50.0f, 50.0f);
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 8.0f }, .angular_velocity = s->angular_velocity,
                               .linear_velocity = { 0.0f, -100.0f } };
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material.friction = 0.9f };
  s->body = ek_phys2d_body_create(w, &bd);
  if (s->capsule) {
    ek_phys2d_shape_create_capsule(w, s->body, &sd, &(ek_phys2d_capsule_t){ { 0.0f, -1.0f }, { 0.0f, 1.0f }, 0.1f });
  } else {
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_box(2.0f, 0.05f);
    ek_phys2d_shape_create_polygon(w, s->body, &sd, &polygon);
  }
  if (s->bullet) {
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_box(0.25f, 0.25f);
    s->x = demo_random_float_range(c, -1.0f, 1.0f);
    bd.position = (ek_vec2_t){ s->x, 10.0f };
    bd.linear_velocity = (ek_vec2_t){ 0.0f, -50.0f };
    s->bullet_body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_polygon(w, s->bullet_body, &sd, &polygon);
  }
}

static void skinny_box_create(demo_ctx_t *c) {
  skinny_box_t *s = DEMO_STATE(skinny_box_t, c);
  c->camera_center = (ek_vec2_t){ 1.0f, 5.0f };
  c->camera_zoom = 25.0f * 0.25f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_desc_t sd = { .material.friction = 0.9f };
  ek_phys2d_shape_create_segment(c->world, ground, &sd, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.1f, 1.0f, (ek_vec2_t){ 0.0f, 1.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(c->world, ground, &sd, &box);
  s->auto_test = s->bullet = s->capsule = false;
  s->body = s->bullet_body = EK_PHYS2D_NULL_BODY;
  skinny_box_launch(c, s);
}

static void skinny_box_changed(demo_ctx_t *c, u32 param) {
  if (param == 1u) skinny_box_launch(c, DEMO_STATE(skinny_box_t, c));
}

static void skinny_box_step(demo_ctx_t *c) {
  skinny_box_t *s = DEMO_STATE(skinny_box_t, c);
  demo_world_step(c);
  if (s->auto_test && c->step_count % 60u == 0u) skinny_box_launch(c, s);
}

static const demo_param_t SKINNY_BOX_PARAMS[] = {
  DEMO_PARAM_BOOL(skinny_box_t, capsule, "Capsule"),
  DEMO_PARAM_BUTTON("Launch"),
  DEMO_PARAM_BOOL(skinny_box_t, auto_test, "Auto Test"),
};

static const demo_def_t DEMO_SKINNY_BOX = {
  .category = "Continuous",
  .name = "Skinny Box",
  .help = "A thin spinning box thrown down fast. Launch throws again; Auto Test every second.",
  .state_size = sizeof(skinny_box_t),
  .params = DEMO_PARAMS(SKINNY_BOX_PARAMS),
  .create = skinny_box_create,
  .step = skinny_box_step,
  .changed = skinny_box_changed,
};
