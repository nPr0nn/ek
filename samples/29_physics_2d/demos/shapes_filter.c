// Shapes / Filter: three players on teams; collision bits decide who collides with whom. (Box2D's panel returns
// early, so only player 1's checkboxes show: the same here.)
enum { FILTER_GROUND = 0x1, FILTER_TEAM1 = 0x2, FILTER_TEAM2 = 0x4, FILTER_TEAM3 = 0x8 };

typedef struct {
  ek_phys2d_body_h player1, player2, player3;
  ek_phys2d_shape_h shape1, shape2, shape3;
  bool team2, team3; // player 1's mask
} shape_filter_t;

static void shape_filter_create(demo_ctx_t *c) {
  shape_filter_t *s = DEMO_STATE(shape_filter_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_zoom = 25.0f * 0.5f;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, &(ek_phys2d_shape_desc_t){ .filter = { .category_bits = FILTER_GROUND, .mask_bits = 0xFFFFFFFFull } },
                             &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  s->player1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 2.0f } });
  s->player2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 5.0f } });
  s->player3 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 8.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(2.0f, 1.0f);
  ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = FILTER_TEAM1, .mask_bits = FILTER_GROUND | FILTER_TEAM2 | FILTER_TEAM3 } };
  s->shape1 = ek_phys2d_shape_create_polygon(w, s->player1, &sd, &box);
  sd.filter = (ek_phys_filter_t){ .category_bits = FILTER_TEAM2, .mask_bits = FILTER_GROUND | FILTER_TEAM1 | FILTER_TEAM3 };
  s->shape2 = ek_phys2d_shape_create_polygon(w, s->player2, &sd, &box);
  sd.filter = (ek_phys_filter_t){ .category_bits = FILTER_TEAM3, .mask_bits = FILTER_GROUND | FILTER_TEAM1 | FILTER_TEAM2 };
  s->shape3 = ek_phys2d_shape_create_polygon(w, s->player3, &sd, &box);
  s->team2 = s->team3 = true;
}

static void shape_filter_changed(demo_ctx_t *c, u32 param) {
  shape_filter_t *s = DEMO_STATE(shape_filter_t, c);
  ek_phys_filter_t filter = ek_phys2d_shape_get_filter(c->world, s->shape1);
  u64 bit = param == 0u ? FILTER_TEAM2 : FILTER_TEAM3;
  bool on = param == 0u ? s->team2 : s->team3;
  if (on) filter.mask_bits |= bit;
  else filter.mask_bits &= ~bit;
  ek_phys2d_shape_set_filter(c->world, s->shape1, filter);
}

static void shape_filter_step(demo_ctx_t *c) {
  shape_filter_t *s = DEMO_STATE(shape_filter_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  ek_phys2d_body_h players[] = { s->player1, s->player2, s->player3 };
  for (u32 i = 0u; i < 3u; ++i) {
    ek_vec2_t p = ek_phys2d_body_get_position(w, players[i]);
    demo_draw_string(c, (ek_vec2_t){ p.x - 0.5f, p.y }, 0xFFFFFF, "player {}", sp_fmt_uint(i + 1u));
  }
  u64 mask = ek_phys2d_shape_get_filter(w, s->shape1).mask_bits;
  s->team2 = (mask & FILTER_TEAM2) != 0u;
  s->team3 = (mask & FILTER_TEAM3) != 0u;
}

static const demo_param_t SHAPE_FILTER_PARAMS[] = {
  DEMO_PARAM_BOOL(shape_filter_t, team2, "Team 2##1"),
  DEMO_PARAM_BOOL(shape_filter_t, team3, "Team 3##1"),
};

static const demo_def_t DEMO_SHAPE_FILTER = {
  .category = "Shapes",
  .name = "Filter",
  .help = "Player 1 collides with the teams checked.",
  .state_size = sizeof(shape_filter_t),
  .create = shape_filter_create,
  .step = shape_filter_step,
  .changed = shape_filter_changed,
  .params = DEMO_PARAMS(SHAPE_FILTER_PARAMS),
};
