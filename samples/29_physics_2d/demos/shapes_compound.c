// Shapes / Compound Shapes: tables and ships made of several polygons on one body; Intrude drops overlapping
// bodies into them.
typedef struct {
  ek_phys2d_body_h table1, table2, ship1, ship2;
  bool draw_body_aabbs;
} compound_t;

static ek_phys2d_polygon_t compound_hull_polygon(ek_vec2_t a, ek_vec2_t b, ek_vec2_t c3) {
  ek_vec2_t v[3] = { a, b, c3 };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(v, 3u, DEMO_LINEAR_SLOP);
  return ek_phys2d_poly_from_hull(&hull, 0.0f);
}

static ek_phys2d_body_h compound_table(ek_phys2d_world_t *w, f32 x, f32 leg) {
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, 1.0f } });
  ek_phys2d_polygon_t top = ek_phys2d_poly_offset_box(3.0f, 0.5f, (ek_vec2_t){ 0.0f, 3.5f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t left_leg = ek_phys2d_poly_offset_box(0.5f, leg, (ek_vec2_t){ -2.5f, leg }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t right_leg = ek_phys2d_poly_offset_box(0.5f, leg, (ek_vec2_t){ 2.5f, leg }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, body, NULL, &top);
  ek_phys2d_shape_create_polygon(w, body, NULL, &left_leg);
  ek_phys2d_shape_create_polygon(w, body, NULL, &right_leg);
  return body;
}

static void compound_create(demo_ctx_t *c) {
  compound_t *s = DEMO_STATE(compound_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 6.0f };
  c->camera_zoom = 25.0f * 0.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { 50.0f, 0.0f }, { -50.0f, 0.0f } });

  s->table1 = compound_table(w, -15.0f, 1.5f);
  s->table2 = compound_table(w, -5.0f, 2.0f);

  s->ship1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 5.0f, 1.0f } });
  ek_phys2d_polygon_t left = compound_hull_polygon((ek_vec2_t){ -2.0f, 0.0f }, (ek_vec2_t){ 0.0f, 4.0f / 3.0f }, (ek_vec2_t){ 0.0f, 4.0f });
  ek_phys2d_polygon_t right = compound_hull_polygon((ek_vec2_t){ 2.0f, 0.0f }, (ek_vec2_t){ 0.0f, 4.0f / 3.0f }, (ek_vec2_t){ 0.0f, 4.0f });
  ek_phys2d_shape_create_polygon(w, s->ship1, NULL, &left);
  ek_phys2d_shape_create_polygon(w, s->ship1, NULL, &right);

  s->ship2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 15.0f, 1.0f } });
  left = compound_hull_polygon((ek_vec2_t){ -2.0f, 0.0f }, (ek_vec2_t){ 1.0f, 2.0f }, (ek_vec2_t){ 0.0f, 4.0f });
  right = compound_hull_polygon((ek_vec2_t){ 2.0f, 0.0f }, (ek_vec2_t){ -1.0f, 2.0f }, (ek_vec2_t){ 0.0f, 4.0f });
  ek_phys2d_shape_create_polygon(w, s->ship2, NULL, &left);
  ek_phys2d_shape_create_polygon(w, s->ship2, NULL, &right);
  s->draw_body_aabbs = false;
}

// A body made where another is, overlapping it
static ek_phys2d_body_h compound_twin(ek_phys2d_world_t *w, ek_phys2d_body_h of) {
  return ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = ek_phys2d_body_get_position(w, of),
                                                    .rotation = ek_phys2d_body_get_rotation(w, of) });
}

static void compound_spawn(demo_ctx_t *c) {
  compound_t *s = DEMO_STATE(compound_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(4.0f, 0.1f, (ek_vec2_t){ 0.0f, 3.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, compound_twin(w, s->table1), NULL, &box);
  ek_phys2d_shape_create_polygon(w, compound_twin(w, s->table2), NULL, &box);
  ek_phys2d_circle_t circle = { { 0.0f, 2.0f }, 0.5f };
  ek_phys2d_shape_create_circle(w, compound_twin(w, s->ship1), NULL, &circle);
  ek_phys2d_shape_create_circle(w, compound_twin(w, s->ship2), NULL, &circle);
}

static void compound_changed(demo_ctx_t *c, u32 param) {
  if (param == 0u) compound_spawn(c);
}

static void compound_step(demo_ctx_t *c) {
  compound_t *s = DEMO_STATE(compound_t, c);
  demo_world_step(c);
  if (s->draw_body_aabbs) {
    ek_phys2d_body_h bodies[] = { s->table1, s->table2, s->ship1, s->ship2 };
    for (u32 i = 0u; i < 4u; ++i) demo_draw_bounds(c, ek_phys2d_body_compute_aabb(c->world, bodies[i]), 0xFFFF00);
  }
}

static const demo_param_t COMPOUND_PARAMS[] = {
  DEMO_PARAM_BUTTON("Intrude"),
  DEMO_PARAM_BOOL(compound_t, draw_body_aabbs, "Body AABBs"),
};

static const demo_def_t DEMO_COMPOUND = {
  .category = "Shapes",
  .name = "Compound Shapes",
  .help = "Bodies of several polygons. Intrude makes overlapping bodies, which push out.",
  .state_size = sizeof(compound_t),
  .create = compound_create,
  .step = compound_step,
  .changed = compound_changed,
  .params = DEMO_PARAMS(COMPOUND_PARAMS),
};
