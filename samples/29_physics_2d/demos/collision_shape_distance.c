// Collision / Shape Distance: GJK between two shapes (a point, a segment, a triangle or a box, rounded or not), the
// closest points and the normal; the simplexes GJK went through can be stepped one by one. The mouse drags shape B,
// with shift it turns it.

enum { SHAPE_DISTANCE_POINT, SHAPE_DISTANCE_SEGMENT, SHAPE_DISTANCE_TRIANGLE, SHAPE_DISTANCE_BOX };
#define SHAPE_DISTANCE_SIMPLEXES 20

typedef struct {
  ek_phys2d_polygon_t box, triangle;
  ek_vec2_t point;
  ek_phys2d_segment_t segment;

  s32 type_a, type_b;
  f32 radius_a, radius_b;
  ek_phys2d_shape_proxy_t proxy_a, proxy_b;

  ek_phys2d_simplex_cache_t cache;
  ek_phys2d_simplex_t simplexes[SHAPE_DISTANCE_SIMPLEXES];
  s32 simplex_count;
  s32 simplex_index;

  ek_phys2d_transform_t transform;
  f32 angle;

  ek_vec2_t base_position, start_point;
  f32 base_angle;
  bool dragging, rotating;
  bool show_indices, use_cache, draw_simplex;
} shape_distance_t;

static ek_phys2d_shape_proxy_t shape_distance_proxy(const shape_distance_t *s, s32 type, f32 radius) {
  ek_phys2d_shape_proxy_t proxy = { .radius = radius };
  switch (type) {
  case SHAPE_DISTANCE_POINT: proxy.points[0] = (ek_vec2_t){ 0.0f, 0.0f }; proxy.count = 1u; break;
  case SHAPE_DISTANCE_SEGMENT: proxy.points[0] = s->segment.point1; proxy.points[1] = s->segment.point2; proxy.count = 2u; break;
  case SHAPE_DISTANCE_TRIANGLE:
    for (u32 i = 0u; i < s->triangle.count; ++i) proxy.points[i] = s->triangle.vertices[i];
    proxy.count = s->triangle.count;
    break;
  default:
    for (u32 i = 0u; i < 4u; ++i) proxy.points[i] = s->box.vertices[i];
    proxy.count = 4u;
    break;
  }
  return proxy;
}

static void shape_distance_create(demo_ctx_t *c) {
  shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 3.0f;

  s->point = (ek_vec2_t){ 0.0f, 0.0f };
  s->segment = (ek_phys2d_segment_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f } };
  ek_vec2_t points[3] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { 0.0f, 1.0f } };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 3u, DEMO_LINEAR_SLOP);
  s->triangle = ek_phys2d_poly_from_hull(&hull, 0.0f);
  s->box = ek_phys2d_poly_square(0.5f);

  s->transform = EK_PHYS2D_TRANSFORM_IDENTITY;
  s->angle = 0.0f;
  s->cache = (ek_phys2d_simplex_cache_t){ 0 };
  s->simplex_count = 0;
  s->simplex_index = 0;
  s->dragging = s->rotating = false;
  s->show_indices = s->use_cache = s->draw_simplex = false;
  s->type_a = s->type_b = SHAPE_DISTANCE_BOX;
  s->radius_a = s->radius_b = 0.0f;
  s->proxy_a = shape_distance_proxy(s, s->type_a, s->radius_a);
  s->proxy_b = shape_distance_proxy(s, s->type_b, s->radius_b);
}

static void shape_distance_changed(demo_ctx_t *c, u32 param) {
  shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
  switch (param) {
  case 0: s->proxy_a = shape_distance_proxy(s, s->type_a, s->radius_a); break;
  case 1: s->proxy_a.radius = s->radius_a; break;
  case 2: s->proxy_b = shape_distance_proxy(s, s->type_b, s->radius_b); break;
  case 3: s->proxy_b.radius = s->radius_b; break;
  case 6: s->transform.q = ek_phys2d_rot_make(s->angle); break;
  case 9: s->simplex_index = 0; break;
  default: break;
  }
}

static bool shape_distance_visible(const demo_ctx_t *c, u32 param) {
  const shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
  return param != 10u || (s->draw_simplex && s->simplex_count > 0);
}

static bool shape_distance_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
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

static bool shape_distance_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
  if (button == DEMO_MOUSE_LEFT) s->dragging = s->rotating = false;
  return true;
}

static void shape_distance_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
  ek_vec2_t d = ek_vec2_sub(p, s->start_point);
  if (s->dragging) {
    s->transform.p = ek_phys2d_mul_add(s->base_position, 0.5f, d);
  } else if (s->rotating) {
    s->angle = ek_clampf(s->base_angle + 1.0f * d.x, -EK_PI, EK_PI);
    s->transform.q = ek_phys2d_rot_make(s->angle);
  }
}

static void shape_distance_draw_shape(demo_ctx_t *c, const shape_distance_t *s, s32 type, ek_phys2d_transform_t xf, f32 radius, u32 color) {
  switch (type) {
  case SHAPE_DISTANCE_POINT: {
    ek_vec2_t p = ek_phys2d_xform_point(xf, s->point);
    if (radius > 0.0f) demo_draw_solid_circle(c, (ek_phys2d_transform_t){ p, xf.q }, radius, color);
    else demo_draw_point(c, p, 5.0f, color);
  } break;
  case SHAPE_DISTANCE_SEGMENT: {
    ek_vec2_t p1 = ek_phys2d_xform_point(xf, s->segment.point1);
    ek_vec2_t p2 = ek_phys2d_xform_point(xf, s->segment.point2);
    if (radius > 0.0f) demo_draw_capsule(c, p1, p2, radius, color);
    else demo_draw_segment(c, p1, p2, color);
  } break;
  case SHAPE_DISTANCE_TRIANGLE: demo_draw_solid_polygon(c, xf, s->triangle.vertices, s->triangle.count, radius, color); break;
  default: demo_draw_solid_polygon(c, xf, s->box.vertices, s->box.count, radius, color); break;
  }
}

static ek_vec2_t shape_distance_weight2(f32 a1, ek_vec2_t w1, f32 a2, ek_vec2_t w2) {
  return (ek_vec2_t){ a1 * w1.x + a2 * w2.x, a1 * w1.y + a2 * w2.y };
}
static ek_vec2_t shape_distance_weight3(f32 a1, ek_vec2_t w1, f32 a2, ek_vec2_t w2, f32 a3, ek_vec2_t w3) {
  return (ek_vec2_t){ a1 * w1.x + a2 * w2.x + a3 * w3.x, a1 * w1.y + a2 * w2.y + a3 * w3.y };
}

static void shape_distance_step(demo_ctx_t *c) {
  shape_distance_t *s = DEMO_STATE(shape_distance_t, c);
  if (s->draw_simplex && s->simplex_count > 0) s->simplex_index = s->simplex_index < 0 ? 0 : s->simplex_index > s->simplex_count - 1 ? s->simplex_count - 1 : s->simplex_index;

  ek_phys2d_distance_input_t input = {
    .proxy_a = s->proxy_a,
    .proxy_b = s->proxy_b,
    .xf_a = EK_PHYS2D_TRANSFORM_IDENTITY,
    .xf_b = s->transform,
    .use_radii = s->radius_a > 0.0f || s->radius_b > 0.0f,
  };
  if (!s->use_cache) s->cache.count = 0u;
  ek_phys2d_distance_output_t output = ek_phys2d_shape_distance_pro(&input, &s->cache, s->simplexes, SHAPE_DISTANCE_SIMPLEXES);
  s->simplex_count = (s32)output.simplex_count;

  // Shape A sits at the origin, so the distance's points (in A's frame) are world points
  shape_distance_draw_shape(c, s, s->type_a, EK_PHYS2D_TRANSFORM_IDENTITY, s->radius_a, DEMO_COLOR_CYAN);
  shape_distance_draw_shape(c, s, s->type_b, s->transform, s->radius_b, DEMO_COLOR_BISQUE);

  if (s->draw_simplex) {
    const ek_phys2d_simplex_t *simplex = &s->simplexes[s->simplex_index];
    if (s->simplex_index > 0) {
      // The first simplex has no barycentric coordinates yet
      ek_vec2_t a = { 0 }, b = { 0 };
      const ek_phys2d_simplex_vert_t *v = simplex->v;
      if (simplex->count == 1u) { a = v[0].wa; b = v[0].wb; }
      else if (simplex->count == 2u) { a = shape_distance_weight2(v[0].a, v[0].wa, v[1].a, v[1].wa); b = shape_distance_weight2(v[0].a, v[0].wb, v[1].a, v[1].wb); }
      else if (simplex->count == 3u) { a = shape_distance_weight3(v[0].a, v[0].wa, v[1].a, v[1].wa, v[2].a, v[2].wa); b = a; }
      demo_draw_segment(c, a, b, DEMO_COLOR_WHITE);
      demo_draw_point(c, a, 10.0f, DEMO_COLOR_WHITE);
      demo_draw_point(c, b, 10.0f, DEMO_COLOR_WHITE);
    }
    const u32 colors[3] = { DEMO_COLOR_RED, DEMO_COLOR_GREEN, DEMO_COLOR_BLUE };
    for (u32 i = 0u; i < simplex->count; ++i) {
      demo_draw_point(c, simplex->v[i].wa, 10.0f, colors[i]);
      demo_draw_point(c, simplex->v[i].wb, 10.0f, colors[i]);
    }
  } else {
    demo_draw_segment(c, output.point_a, output.point_b, DEMO_COLOR_DIM_GRAY);
    demo_draw_point(c, output.point_a, 10.0f, DEMO_COLOR_WHITE);
    demo_draw_point(c, output.point_b, 10.0f, DEMO_COLOR_WHITE);
    demo_draw_segment(c, output.point_a, ek_phys2d_mul_add(output.point_a, 0.5f, output.normal), DEMO_COLOR_YELLOW);
  }

  if (s->show_indices) {
    for (u32 i = 0u; i < s->proxy_a.count; ++i) demo_draw_string(c, s->proxy_a.points[i], DEMO_COLOR_WHITE, " {}", sp_fmt_uint(i));
    for (u32 i = 0u; i < s->proxy_b.count; ++i) {
      demo_draw_string(c, ek_phys2d_xform_point(s->transform, s->proxy_b.points[i]), DEMO_COLOR_WHITE, " {}", sp_fmt_uint(i));
    }
  }

  demo_text(c, "mouse button 1: drag");
  demo_text(c, "mouse button 1 + shift: rotate");
  demo_text(c, "distance = {}, iterations = {}", sp_fmt_str(demo_f(c, output.distance, 2)), sp_fmt_uint(output.iterations));
  const ek_phys2d_simplex_cache_t *k = &s->cache;
  if (k->count == 1u) {
    demo_text(c, "cache = {{{}}}, {{{}}}", sp_fmt_uint(k->index_a[0]), sp_fmt_uint(k->index_b[0]));
  } else if (k->count == 2u) {
    demo_text(c, "cache = {{{}, {}}}, {{{}, {}}}", sp_fmt_uint(k->index_a[0]), sp_fmt_uint(k->index_a[1]), sp_fmt_uint(k->index_b[0]),
              sp_fmt_uint(k->index_b[1]));
  } else if (k->count == 3u) {
    demo_text(c, "cache = {{{}, {}, {}}}, {{{}, {}, {}}}", sp_fmt_uint(k->index_a[0]), sp_fmt_uint(k->index_a[1]), sp_fmt_uint(k->index_a[2]),
              sp_fmt_uint(k->index_b[0]), sp_fmt_uint(k->index_b[1]), sp_fmt_uint(k->index_b[2]));
  }
}

static const c8 *const SHAPE_DISTANCE_TYPES[] = { "point", "segment", "triangle", "box" };

static const demo_param_t SHAPE_DISTANCE_PARAMS[] = {
  DEMO_PARAM_CHOICE(shape_distance_t, type_a, "shape A", SHAPE_DISTANCE_TYPES),
  DEMO_PARAM_F32(shape_distance_t, radius_a, "radius A", 0.0f, 0.5f),
  DEMO_PARAM_CHOICE(shape_distance_t, type_b, "shape B", SHAPE_DISTANCE_TYPES),
  DEMO_PARAM_F32(shape_distance_t, radius_b, "radius B", 0.0f, 0.5f),
  DEMO_PARAM_F32(shape_distance_t, transform.p.x, "x offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(shape_distance_t, transform.p.y, "y offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(shape_distance_t, angle, "angle", -EK_PI, EK_PI),
  DEMO_PARAM_BOOL(shape_distance_t, show_indices, "show indices"),
  DEMO_PARAM_BOOL(shape_distance_t, use_cache, "use cache"),
  DEMO_PARAM_BOOL(shape_distance_t, draw_simplex, "draw simplex"),
  DEMO_PARAM_S32(shape_distance_t, simplex_index, "index", 0, SHAPE_DISTANCE_SIMPLEXES - 1),
};

static const demo_def_t DEMO_SHAPE_DISTANCE = {
  .category = "Collision",
  .name = "Shape Distance",
  .help = "GJK distance between two shapes. Drag shape B; shift + drag turns it.",
  .state_size = sizeof(shape_distance_t),
  .params = DEMO_PARAMS(SHAPE_DISTANCE_PARAMS),
  .create = shape_distance_create,
  .step = shape_distance_step,
  .mouse_down = shape_distance_mouse_down,
  .mouse_up = shape_distance_mouse_up,
  .mouse_move = shape_distance_mouse_move,
  .changed = shape_distance_changed,
  .visible = shape_distance_visible,
};
