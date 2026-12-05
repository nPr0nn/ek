// Continuous / Ghost Bumps: a shape slides down a ramp, across a floor and up the other side. Made of a loop chain
// it rolls smoothly; made of separate boxes (bevelled or not) it can catch on their corners: the ghost bumps chains
// avoid. Launch drops it again.

enum { GHOST_BUMPS_CIRCLE, GHOST_BUMPS_CAPSULE, GHOST_BUMPS_BOX };

typedef struct {
  ek_phys2d_body_h ground, body;
  ek_phys2d_shape_h shape;
  s32 shape_type;
  f32 round, friction, bevel;
  bool use_chain;
} ghost_bumps_t;

static void ghost_bumps_scene(demo_ctx_t *c, ghost_bumps_t *s) {
  ek_phys2d_world_t *w = c->world;
  if (s->ground.v != 0u) ek_phys2d_body_destroy(w, s->ground);
  s->shape = (ek_phys2d_shape_h){ 0 };
  s->ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });

  const f32 m = 1.0f / ek_sqrtf(2.0f);
  const f32 mm = 2.0f * (ek_sqrtf(2.0f) - 1.0f);
  const f32 hx = 4.0f, hy = 0.25f;
  if (s->use_chain) {
    ek_vec2_t p[20];
    p[0] = (ek_vec2_t){ -3.0f * hx, hy };
    p[1] = ek_vec2_add(p[0], (ek_vec2_t){ -2.0f * hx * m, 2.0f * hx * m });
    p[2] = ek_vec2_add(p[1], (ek_vec2_t){ -2.0f * hx * m, 2.0f * hx * m });
    p[3] = ek_vec2_add(p[2], (ek_vec2_t){ -2.0f * hx * m, 2.0f * hx * m });
    p[4] = ek_vec2_add(p[3], (ek_vec2_t){ -2.0f * hy * m, -2.0f * hy * m });
    p[5] = ek_vec2_add(p[4], (ek_vec2_t){ 2.0f * hx * m, -2.0f * hx * m });
    p[6] = ek_vec2_add(p[5], (ek_vec2_t){ 2.0f * hx * m, -2.0f * hx * m });
    p[7] = ek_vec2_add(p[6], (ek_vec2_t){ 2.0f * hx * m + 2.0f * hy * (1.0f - m), -2.0f * hx * m - 2.0f * hy * (1.0f - m) });
    p[8] = ek_vec2_add(p[7], (ek_vec2_t){ 2.0f * hx + hy * mm, 0.0f });
    p[9] = ek_vec2_add(p[8], (ek_vec2_t){ 2.0f * hx, 0.0f });
    p[10] = ek_vec2_add(p[9], (ek_vec2_t){ 2.0f * hx + hy * mm, 0.0f });
    p[11] = ek_vec2_add(p[10], (ek_vec2_t){ 2.0f * hx * m + 2.0f * hy * (1.0f - m), 2.0f * hx * m + 2.0f * hy * (1.0f - m) });
    p[12] = ek_vec2_add(p[11], (ek_vec2_t){ 2.0f * hx * m, 2.0f * hx * m });
    p[13] = ek_vec2_add(p[12], (ek_vec2_t){ 2.0f * hx * m, 2.0f * hx * m });
    p[14] = ek_vec2_add(p[13], (ek_vec2_t){ -2.0f * hy * m, 2.0f * hy * m });
    p[15] = ek_vec2_add(p[14], (ek_vec2_t){ -2.0f * hx * m, -2.0f * hx * m });
    p[16] = ek_vec2_add(p[15], (ek_vec2_t){ -2.0f * hx * m, -2.0f * hx * m });
    p[17] = ek_vec2_add(p[16], (ek_vec2_t){ -2.0f * hx * m, -2.0f * hx * m });
    p[18] = ek_vec2_add(p[17], (ek_vec2_t){ -2.0f * hx, 0.0f });
    p[19] = ek_vec2_add(p[18], (ek_vec2_t){ -2.0f * hx, 0.0f });
    ek_phys_material_t material = { .friction = s->friction };
    ek_phys2d_chain_create(w, s->ground, &(ek_phys2d_chain_desc_t){ .points = p, .count = 20u, .is_loop = true, .materials = &material, .material_count = 1u });
    return;
  }

  ek_phys2d_shape_desc_t sd = { .material.friction = s->friction, .zero_friction = s->friction == 0.0f };
  ek_phys2d_hull_t hull;
  if (s->bevel > 0.0f) {
    f32 hb = s->bevel;
    ek_vec2_t vs[8] = { { hx + hb, hy - 0.05f },   { hx, hy },   { -hx, hy }, { -hx - hb, hy - 0.05f },
                        { -hx - hb, -hy + 0.05f }, { -hx, -hy }, { hx, -hy }, { hx + hb, -hy + 0.05f } };
    hull = ek_phys2d_hull_compute(vs, 8u, DEMO_LINEAR_SLOP);
  } else {
    ek_vec2_t vs[4] = { { hx, hy }, { -hx, hy }, { -hx, -hy }, { hx, -hy } };
    hull = ek_phys2d_hull_compute(vs, 4u, DEMO_LINEAR_SLOP);
  }

  // Left slope, floor, right slope: three boxes each
  f32 x = -3.0f * hx - m * hx - m * hy, y = hy + m * hx - m * hy;
  ek_phys2d_rot_t q = ek_phys2d_rot_make(-0.25f * EK_PI);
  for (u32 i = 0u; i < 3u; ++i) {
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_offset(&hull, 0.0f, (ek_vec2_t){ x, y }, q);
    ek_phys2d_shape_create_polygon(w, s->ground, &sd, &polygon);
    x -= 2.0f * m * hx;
    y += 2.0f * m * hx;
  }
  x = -2.0f * hx;
  y = 0.0f;
  q = ek_phys2d_rot_make(0.0f);
  for (u32 i = 0u; i < 3u; ++i) {
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_offset(&hull, 0.0f, (ek_vec2_t){ x, y }, q);
    ek_phys2d_shape_create_polygon(w, s->ground, &sd, &polygon);
    x += 2.0f * hx;
  }
  x = 3.0f * hx + m * hx + m * hy;
  y = hy + m * hx - m * hy;
  q = ek_phys2d_rot_make(0.25f * EK_PI);
  for (u32 i = 0u; i < 3u; ++i) {
    ek_phys2d_polygon_t polygon = ek_phys2d_poly_offset(&hull, 0.0f, (ek_vec2_t){ x, y }, q);
    ek_phys2d_shape_create_polygon(w, s->ground, &sd, &polygon);
    x += 2.0f * m * hx;
    y += 2.0f * m * hx;
  }
}

static void ghost_bumps_launch(demo_ctx_t *c, ghost_bumps_t *s) {
  ek_phys2d_world_t *w = c->world;
  if (s->body.v != 0u) {
    ek_phys2d_body_destroy(w, s->body);
    s->shape = (ek_phys2d_shape_h){ 0 };
  }
  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -28.0f, 18.0f } });
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material.friction = s->friction, .zero_friction = s->friction == 0.0f };
  if (s->shape_type == GHOST_BUMPS_CIRCLE) {
    s->shape = ek_phys2d_shape_create_circle(w, s->body, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  } else if (s->shape_type == GHOST_BUMPS_CAPSULE) {
    s->shape = ek_phys2d_shape_create_capsule(w, s->body, &sd, &(ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f });
  } else {
    f32 h = 0.5f - s->round;
    ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(h, 2.0f * h, s->round);
    s->shape = ek_phys2d_shape_create_polygon(w, s->body, &sd, &box);
  }
}

static void ghost_bumps_create(demo_ctx_t *c) {
  ghost_bumps_t *s = DEMO_STATE(ghost_bumps_t, c);
  c->camera_center = (ek_vec2_t){ 1.5f, 16.0f };
  c->camera_zoom = 25.0f * 0.8f;
  s->ground = s->body = EK_PHYS2D_NULL_BODY;
  s->shape = (ek_phys2d_shape_h){ 0 };
  s->shape_type = GHOST_BUMPS_CIRCLE;
  s->round = 0.0f;
  s->friction = 0.2f;
  s->bevel = 0.0f;
  s->use_chain = true;
  ghost_bumps_scene(c, s);
  ghost_bumps_launch(c, s);
}

static void ghost_bumps_changed(demo_ctx_t *c, u32 param) {
  ghost_bumps_t *s = DEMO_STATE(ghost_bumps_t, c);
  if (param == 0u || param == 1u) ghost_bumps_scene(c, s); // Chain, Bevel
  if (param == 4u) {                                       // Friction
    if (s->shape.v != 0u) ek_phys2d_shape_set_friction(c->world, s->shape, s->friction);
    ghost_bumps_scene(c, s);
  }
  if (param == 5u) ghost_bumps_launch(c, s);
}

static bool ghost_bumps_visible(const demo_ctx_t *c, u32 param) {
  const ghost_bumps_t *s = DEMO_STATE(ghost_bumps_t, c);
  if (param == 1u) return !s->use_chain;
  if (param == 3u) return s->shape_type == GHOST_BUMPS_BOX;
  return true;
}

static const c8 *const GHOST_BUMPS_SHAPES[] = { "Circle", "Capsule", "Box" };

static const demo_param_t GHOST_BUMPS_PARAMS[] = {
  DEMO_PARAM_BOOL(ghost_bumps_t, use_chain, "Chain"),
  DEMO_PARAM_F32(ghost_bumps_t, bevel, "Bevel", 0.0f, 1.0f),
  DEMO_PARAM_CHOICE(ghost_bumps_t, shape_type, "Shape", GHOST_BUMPS_SHAPES),
  DEMO_PARAM_F32(ghost_bumps_t, round, "Round", 0.0f, 0.4f),
  DEMO_PARAM_F32(ghost_bumps_t, friction, "Friction", 0.0f, 1.0f),
  DEMO_PARAM_BUTTON("Launch"),
};

static const demo_def_t DEMO_GHOST_BUMPS = {
  .category = "Continuous",
  .name = "Ghost Bumps",
  .help = "A shape slides over a chain, or over separate boxes whose corners it can catch on. Launch drops it again.",
  .state_size = sizeof(ghost_bumps_t),
  .params = DEMO_PARAMS(GHOST_BUMPS_PARAMS),
  .create = ghost_bumps_create,
  .changed = ghost_bumps_changed,
  .visible = ghost_bumps_visible,
};
