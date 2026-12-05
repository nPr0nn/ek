// Geometry: Convex Hull (random points clamped onto a square, for collinear ones: G a new set, A one every frame,
// B 10000 a frame until a hull fails validation) and Chain Builder (two touching boxes, or the chain loop
// ek_phys2d_compute_chains welds them into).

typedef struct {
  ek_vec2_t points[EK_PHYS2D_MAX_POLY_VERTS];
  u32 count;
  s32 generation;
  bool auto_generate, bulk;
} convex_hull_t;

static void convex_hull_generate(demo_ctx_t *c, convex_hull_t *s) {
  f32 angle = EK_PI * demo_random_float(c);
  ek_phys2d_rot_t r = ek_phys2d_rot_make(angle);
  for (u32 i = 0u; i < EK_PHYS2D_MAX_POLY_VERTS; ++i) {
    f32 x = 10.0f * demo_random_float(c);
    f32 y = 10.0f * demo_random_float(c);
    // Clamped onto a square for collinear points, which stress the hull
    ek_vec2_t v = { EK_MAX(-4.0f, EK_MIN(x, 4.0f)), EK_MAX(-4.0f, EK_MIN(y, 4.0f)) };
    s->points[i] = ek_phys2d_rot_vec(r, v);
  }
  s->count = EK_PHYS2D_MAX_POLY_VERTS;
  s->generation += 1;
}

static void convex_hull_create(demo_ctx_t *c) {
  convex_hull_t *s = DEMO_STATE(convex_hull_t, c);
  c->camera_center = (ek_vec2_t){ 0.5f, 0.0f };
  c->camera_zoom = 25.0f * 0.3f;
  s->generation = 0;
  s->auto_generate = false;
  s->bulk = false;
  convex_hull_generate(c, s);
}

static void convex_hull_key(demo_ctx_t *c, s32 key) {
  convex_hull_t *s = DEMO_STATE(convex_hull_t, c);
  if (key == 'A') s->auto_generate = !s->auto_generate;
  else if (key == 'B') s->bulk = !s->bulk;
  else if (key == 'G') convex_hull_generate(c, s);
}

static void convex_hull_step(demo_ctx_t *c) {
  convex_hull_t *s = DEMO_STATE(convex_hull_t, c);
  demo_world_step(c);
  demo_text(c, "Options: generate(g), auto(a), bulk(b)");
  ek_phys2d_hull_t hull = { 0 };
  bool valid = false;
  if (s->bulk) { // defect hunting
    for (u32 i = 0u; i < 10000u; ++i) {
      convex_hull_generate(c, s);
      hull = ek_phys2d_hull_compute(s->points, s->count, DEMO_LINEAR_SLOP);
      if (hull.count == 0u) continue;
      valid = ek_phys2d_hull_validate(&hull, DEMO_LINEAR_SLOP);
      if (!valid) {
        s->bulk = false;
        break;
      }
    }
  } else {
    if (s->auto_generate) convex_hull_generate(c, s);
    hull = ek_phys2d_hull_compute(s->points, s->count, DEMO_LINEAR_SLOP);
    if (hull.count > 0u) {
      valid = ek_phys2d_hull_validate(&hull, DEMO_LINEAR_SLOP);
      if (!valid) s->auto_generate = false;
    }
  }
  if (!valid) demo_text(c, "generation = {}, FAILED", sp_fmt_int(s->generation));
  else demo_text(c, "generation = {}, count = {}", sp_fmt_int(s->generation), sp_fmt_uint(hull.count));
  demo_draw_polygon(c, hull.points, hull.count, DEMO_COLOR_GRAY);
  for (u32 i = 0u; i < s->count; ++i) {
    demo_draw_point(c, s->points[i], 5.0f, DEMO_COLOR_BLUE);
    demo_draw_string(c, ek_vec2_add(s->points[i], (ek_vec2_t){ 0.1f, 0.1f }), DEMO_COLOR_WHITE, "{}", sp_fmt_uint(i));
  }
  for (u32 i = 0u; i < hull.count; ++i) demo_draw_point(c, hull.points[i], 6.0f, DEMO_COLOR_GREEN);
}

// ---------------------------------------------------------------------------

typedef struct {
  ek_phys2d_polygon_t polygons[2];
  ek_phys2d_chain_build_result_t chains; // in the demo's arena
  bool use_chain;
} chain_builder_t;

static void chain_builder_create(demo_ctx_t *c) {
  chain_builder_t *s = DEMO_STATE(chain_builder_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 0.5f;
  s->use_chain = false;
  const f32 a = 0.5f, b = 0.2f, h = 0.1f;
  s->polygons[0] = ek_phys2d_poly_box(a, h);
  s->polygons[1] = ek_phys2d_poly_offset_box(b, h, (ek_vec2_t){ 0.0f, 2.0f * h }, EK_PHYS2D_ROT_IDENTITY);
  s->chains = ek_phys2d_compute_chains(c->arena, s->polygons, 2u, DEMO_LINEAR_SLOP, DEMO_LINEAR_SLOP);
}

static void chain_builder_step(demo_ctx_t *c) {
  chain_builder_t *s = DEMO_STATE(chain_builder_t, c);
  demo_world_step(c);
  if (s->use_chain) {
    for (u32 i = 0u; i < s->chains.chain_count; ++i) {
      const ek_phys2d_chain_loop_t *chain = &s->chains.chains[i];
      if (chain->count == 0u) continue;
      ek_vec2_t p1 = chain->points[chain->count - 1u];
      for (u32 j = 0u; j < chain->count; ++j) {
        ek_vec2_t p2 = chain->points[j];
        demo_draw_segment(c, p1, p2, DEMO_COLOR_GRAY);
        demo_draw_point(c, p1, 5.0f, DEMO_COLOR_GRAY);
        p1 = p2;
      }
    }
  } else {
    demo_draw_polygon(c, s->polygons[0].vertices, s->polygons[0].count, DEMO_COLOR_GRAY);
    demo_draw_polygon(c, s->polygons[1].vertices, s->polygons[1].count, DEMO_COLOR_GRAY);
  }
}

static const demo_param_t CHAIN_BUILDER_PARAMS[] = {
  DEMO_PARAM_BOOL(chain_builder_t, use_chain, "Chain"),
};

static const demo_def_t DEMO_CONVEX_HULL = {
  .category = "Geometry", .name = "Convex Hull", .help = "G: new points, A: new points every frame, B: 10000 hulls a frame until one fails.",
  .keys = "ABG", .state_size = sizeof(convex_hull_t), .create = convex_hull_create, .step = convex_hull_step, .key = convex_hull_key,
};
static const demo_def_t DEMO_CHAIN_BUILDER = {
  .category = "Geometry", .name = "Chain Builder", .help = "Two touching boxes, or the chain loop welded from them.",
  .state_size = sizeof(chain_builder_t), .params = DEMO_PARAMS(CHAIN_BUILDER_PARAMS), .create = chain_builder_create, .step = chain_builder_step,
};
