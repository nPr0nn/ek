// Collision / Smooth Manifold: a circle or a rounded box against a closed loop of chain segments, each collided on
// its own; the ghost vertices keep the manifolds smooth across the joints. Drag the shape; shift + drag turns it.

enum { SMOOTH_MANIFOLD_CIRCLE, SMOOTH_MANIFOLD_BOX };
#define SMOOTH_MANIFOLD_COUNT 36

// Box2D's outline (the numbers are doubles rounded to floats, as there)
static const f64 SMOOTH_MANIFOLD_POINTS[SMOOTH_MANIFOLD_COUNT][2] = {
  { -20.58325, 14.54175 },     { -21.90625, 15.8645 },     { -24.552, 17.1875 },      { -27.198, 11.89575 },
  { -29.84375, 15.8645 },      { -29.84375, 21.15625 },    { -25.875, 23.802 },       { -20.58325, 25.125 },
  { -25.875, 29.09375 },       { -20.58325, 31.7395 },     { -11.0089998, 23.2290001 }, { -8.67700005, 21.15625 },
  { -6.03125, 21.15625 },      { -7.35424995, 29.09375 },  { -3.38549995, 29.09375 }, { 1.90625, 30.41675 },
  { 5.875, 17.1875 },          { 11.16675, 25.125 },       { 9.84375, 29.09375 },     { 13.8125, 31.7395 },
  { 21.75, 30.41675 },         { 28.3644981, 26.448 },     { 25.71875, 18.5105 },     { 24.3957481, 13.21875 },
  { 17.78125, 11.89575 },      { 15.1355, 7.92700005 },    { 5.875, 9.25 },           { 1.90625, 11.89575 },
  { -3.25, 11.89575 },         { -3.25, 9.9375 },          { -4.70825005, 9.25 },     { -8.67700005, 9.25 },
  { -11.323, 11.89575 },       { -13.96875, 11.89575 },    { -15.29175, 14.54175 },   { -19.2605, 14.54175 },
};

typedef struct {
  s32 shape_type;
  ek_phys2d_chain_segment_t segments[SMOOTH_MANIFOLD_COUNT];
  ek_phys2d_transform_t transform;
  f32 angle, round;
  ek_vec2_t base_position, start_point;
  f32 base_angle;
  bool dragging, rotating;
  bool show_ids, show_anchors, show_separation;
} smooth_manifold_t;

static void smooth_manifold_create(demo_ctx_t *c) {
  smooth_manifold_t *s = DEMO_STATE(smooth_manifold_t, c);
  c->camera_center = (ek_vec2_t){ 2.0f, 20.0f };
  c->camera_zoom = 21.0f;
  s->shape_type = SMOOTH_MANIFOLD_BOX;
  s->transform = (ek_phys2d_transform_t){ { 0.0f, 20.0f }, EK_PHYS2D_ROT_IDENTITY };
  s->angle = s->round = 0.0f;
  s->start_point = s->base_position = (ek_vec2_t){ 0.0f, 0.0f };
  s->base_angle = 0.0f;
  s->dragging = s->rotating = false;
  s->show_ids = s->show_anchors = s->show_separation = false;

  ek_vec2_t points[SMOOTH_MANIFOLD_COUNT];
  for (u32 i = 0u; i < SMOOTH_MANIFOLD_COUNT; ++i) {
    points[i] = (ek_vec2_t){ (f32)SMOOTH_MANIFOLD_POINTS[i][0], (f32)SMOOTH_MANIFOLD_POINTS[i][1] };
  }
  const u32 n = SMOOTH_MANIFOLD_COUNT;
  for (u32 i = 0u; i < n; ++i) {
    u32 i0 = i > 0u ? i - 1u : n - 1u;
    u32 i1 = i;
    u32 i2 = i1 < n - 1u ? i1 + 1u : 0u;
    u32 i3 = i2 < n - 1u ? i2 + 1u : 0u;
    s->segments[i] = (ek_phys2d_chain_segment_t){ points[i0], { points[i1], points[i2] }, points[i3], -1 };
  }
}

static void smooth_manifold_changed(demo_ctx_t *c, u32 param) {
  smooth_manifold_t *s = DEMO_STATE(smooth_manifold_t, c);
  if (param == 3u) s->transform.q = ek_phys2d_rot_make(s->angle);
  if (param == 8u) { // Reset
    s->transform = EK_PHYS2D_TRANSFORM_IDENTITY;
    s->angle = 0.0f;
  }
}

static bool smooth_manifold_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  smooth_manifold_t *s = DEMO_STATE(smooth_manifold_t, c);
  if (button != DEMO_MOUSE_LEFT) return true;
  if (mods == 0 && !s->rotating) {
    s->dragging = true;
    s->start_point = p;
    s->base_position = s->transform.p;
  } else if (mods == DEMO_MOD_SHIFT && !s->dragging) {
    s->rotating = true;
    s->start_point = p;
    s->base_angle = s->angle;
  }
  return true;
}

static bool smooth_manifold_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  smooth_manifold_t *s = DEMO_STATE(smooth_manifold_t, c);
  if (button == DEMO_MOUSE_LEFT) s->dragging = s->rotating = false;
  return true;
}

static void smooth_manifold_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  smooth_manifold_t *s = DEMO_STATE(smooth_manifold_t, c);
  ek_vec2_t d = ek_vec2_sub(p, s->start_point);
  if (s->dragging) {
    s->transform.p.x = s->base_position.x + d.x;
    s->transform.p.y = s->base_position.y + d.y;
  } else if (s->rotating) {
    s->angle = ek_clampf(s->base_angle + 1.0f * d.x, -EK_PI, EK_PI);
    s->transform.q = ek_phys2d_rot_make(s->angle);
  }
}

static void smooth_manifold_draw(demo_ctx_t *c, const smooth_manifold_t *s, const ek_phys2d_manifold_t *m) {
  for (u32 i = 0u; i < m->point_count; ++i) {
    const ek_phys2d_manifold_point_t *mp = &m->points[i];
    ek_vec2_t p1 = mp->point;
    demo_draw_segment(c, p1, ek_phys2d_mul_add(p1, 0.5f, m->normal), DEMO_COLOR_WHITE);
    demo_draw_point(c, p1, 5.0f, DEMO_COLOR_GREEN);
    if (s->show_ids) demo_draw_string(c, ek_vec2_add(p1, (ek_vec2_t){ 0.05f, -0.02f }), DEMO_COLOR_WHITE, "0x{}", sp_fmt_str(manifold_hex(c, mp->id)));
    if (s->show_separation) {
      demo_draw_string(c, ek_vec2_add(p1, (ek_vec2_t){ 0.05f, 0.03f }), DEMO_COLOR_WHITE, "{}", sp_fmt_str(demo_f(c, mp->separation, 3)));
    }
  }
}

static void smooth_manifold_step(demo_ctx_t *c) {
  smooth_manifold_t *s = DEMO_STATE(smooth_manifold_t, c);
  const u32 color1 = DEMO_COLOR_YELLOW, color2 = DEMO_COLOR_MAGENTA;
  const ek_phys2d_transform_t xf1 = EK_PHYS2D_TRANSFORM_IDENTITY, xf2 = s->transform;

  for (u32 i = 0u; i < SMOOTH_MANIFOLD_COUNT; ++i) {
    const ek_phys2d_chain_segment_t *segment = &s->segments[i];
    ek_vec2_t p1 = ek_phys2d_xform_point(xf1, segment->segment.point1);
    ek_vec2_t p2 = ek_phys2d_xform_point(xf1, segment->segment.point2);
    demo_draw_segment(c, p1, p2, color1);
    demo_draw_point(c, p1, 4.0f, color1);
  }

  if (s->shape_type == SMOOTH_MANIFOLD_CIRCLE) {
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    demo_draw_solid_circle(c, (ek_phys2d_transform_t){ ek_phys2d_xform_point(xf2, circle.center), xf2.q }, circle.radius, color2);
    for (u32 i = 0u; i < SMOOTH_MANIFOLD_COUNT; ++i) {
      ek_phys2d_manifold_t m = ek_phys2d_collide_chain_circle(&s->segments[i], xf1, &circle, xf2, MANIFOLD_SPECULATIVE);
      smooth_manifold_draw(c, s, &m);
    }
  } else {
    f32 h = 0.5f - s->round;
    ek_phys2d_polygon_t rox = ek_phys2d_poly_rounded_box(h, h, s->round);
    demo_draw_solid_polygon(c, xf2, rox.vertices, rox.count, rox.radius, color2);
    for (u32 i = 0u; i < SMOOTH_MANIFOLD_COUNT; ++i) {
      ek_phys2d_simplex_cache_t cache = { 0 };
      ek_phys2d_manifold_t m = ek_phys2d_collide_chain_poly(&s->segments[i], xf1, &rox, xf2, &cache, MANIFOLD_SPECULATIVE, DEMO_LINEAR_SLOP);
      smooth_manifold_draw(c, s, &m);
    }
  }
}

static const c8 *const SMOOTH_MANIFOLD_SHAPES[] = { "Circle", "Box" };

static const demo_param_t SMOOTH_MANIFOLD_PARAMS[] = {
  DEMO_PARAM_CHOICE(smooth_manifold_t, shape_type, "Shape", SMOOTH_MANIFOLD_SHAPES),
  DEMO_PARAM_F32(smooth_manifold_t, transform.p.x, "x Offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(smooth_manifold_t, transform.p.y, "y Offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(smooth_manifold_t, angle, "Angle", -EK_PI, EK_PI),
  DEMO_PARAM_F32(smooth_manifold_t, round, "Round", 0.0f, 0.4f),
  DEMO_PARAM_BOOL(smooth_manifold_t, show_ids, "Show Ids"),
  DEMO_PARAM_BOOL(smooth_manifold_t, show_separation, "Show Separation"),
  DEMO_PARAM_BOOL(smooth_manifold_t, show_anchors, "Show Anchors"),
  DEMO_PARAM_BUTTON("Reset"),
};

static const demo_def_t DEMO_SMOOTH_MANIFOLD = {
  .category = "Collision",
  .name = "Smooth Manifold",
  .help = "A shape against a loop of chain segments, each collided alone. Drag the shape; shift + drag turns it.",
  .state_size = sizeof(smooth_manifold_t),
  .params = DEMO_PARAMS(SMOOTH_MANIFOLD_PARAMS),
  .create = smooth_manifold_create,
  .step = smooth_manifold_step,
  .mouse_down = smooth_manifold_mouse_down,
  .mouse_up = smooth_manifold_mouse_up,
  .mouse_move = smooth_manifold_mouse_move,
  .changed = smooth_manifold_changed,
};
