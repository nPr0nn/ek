// Collision / Shape Cast: shape B swept along a translation against shape A (each a point, segment, triangle or
// box, rounded or not), where it stops and the distance left there. Drag moves B, shift + drag turns it,
// control + drag sets the sweep.

enum { SHAPE_CAST_POINT, SHAPE_CAST_SEGMENT, SHAPE_CAST_TRIANGLE, SHAPE_CAST_BOX };

typedef struct {
  ek_phys2d_polygon_t box, triangle;
  ek_vec2_t point;
  ek_phys2d_segment_t segment;
  s32 type_a, type_b;
  f32 radius_a, radius_b;
  ek_phys2d_shape_proxy_t proxy_a, proxy_b;
  ek_phys2d_transform_t transform;
  f32 angle;
  ek_vec2_t translation;
  ek_vec2_t base_position, start_point;
  f32 base_angle;
  bool dragging, sweeping, rotating;
  bool show_indices, encroach;
} shape_cast_t;

static ek_phys2d_shape_proxy_t shape_cast_proxy(const shape_cast_t *s, s32 type, f32 radius) {
  ek_phys2d_shape_proxy_t proxy = { .radius = radius };
  if (type == SHAPE_CAST_POINT) {
    proxy.points[0] = (ek_vec2_t){ 0.0f, 0.0f };
    proxy.count = 1u;
  } else if (type == SHAPE_CAST_SEGMENT) {
    proxy.points[0] = s->segment.point1;
    proxy.points[1] = s->segment.point2;
    proxy.count = 2u;
  } else if (type == SHAPE_CAST_TRIANGLE) {
    for (u32 i = 0u; i < s->triangle.count; ++i) proxy.points[i] = s->triangle.vertices[i];
    proxy.count = s->triangle.count;
  } else {
    for (u32 i = 0u; i < 4u; ++i) proxy.points[i] = s->box.vertices[i];
    proxy.count = 4u;
  }
  return proxy;
}

static void shape_cast_create(demo_ctx_t *c) {
  shape_cast_t *s = DEMO_STATE(shape_cast_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.25f };
  c->camera_zoom = 3.0f;
  s->point = (ek_vec2_t){ 0.0f, 0.0f };
  s->segment = (ek_phys2d_segment_t){ { 0.0f, 0.0f }, { 0.5f, 0.0f } };
  ek_vec2_t points[3] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { 0.0f, 1.0f } };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 3u, DEMO_LINEAR_SLOP);
  s->triangle = ek_phys2d_poly_from_hull(&hull, 0.0f);
  s->box = ek_phys2d_poly_box(8.984375f, 0.5f);
  s->transform = (ek_phys2d_transform_t){ { -0.6f, 0.0f }, EK_PHYS2D_ROT_IDENTITY };
  s->translation = (ek_vec2_t){ 2.0f, 0.0f };
  s->angle = 0.0f;
  s->start_point = s->base_position = (ek_vec2_t){ 0.0f, 0.0f };
  s->base_angle = 0.0f;
  s->dragging = s->sweeping = s->rotating = false;
  s->show_indices = s->encroach = false;
  s->type_a = SHAPE_CAST_BOX;
  s->type_b = SHAPE_CAST_POINT;
  s->radius_a = 0.0f;
  s->radius_b = 0.2f;
  s->proxy_a = shape_cast_proxy(s, s->type_a, s->radius_a);
  s->proxy_b = shape_cast_proxy(s, s->type_b, s->radius_b);
}

static void shape_cast_changed(demo_ctx_t *c, u32 param) {
  shape_cast_t *s = DEMO_STATE(shape_cast_t, c);
  if (param == 0u) s->proxy_a = shape_cast_proxy(s, s->type_a, s->radius_a);
  if (param == 1u) s->proxy_a.radius = s->radius_a;
  if (param == 2u) s->proxy_b = shape_cast_proxy(s, s->type_b, s->radius_b);
  if (param == 3u) s->proxy_b.radius = s->radius_b;
  if (param == 6u) s->transform.q = ek_phys2d_rot_make(s->angle);
}

static bool shape_cast_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  shape_cast_t *s = DEMO_STATE(shape_cast_t, c);
  if (button != DEMO_MOUSE_LEFT) return true;
  if (mods == 0) {
    s->dragging = true;
    s->sweeping = s->rotating = false;
    s->start_point = p;
    s->base_position = s->transform.p;
  } else if (mods == DEMO_MOD_SHIFT) {
    s->dragging = s->sweeping = false;
    s->rotating = true;
    s->start_point = p;
    s->base_angle = s->angle;
  } else if (mods == DEMO_MOD_CONTROL) {
    s->dragging = s->rotating = false;
    s->sweeping = true;
    s->start_point = p;
    s->base_position = (ek_vec2_t){ 0.0f, 0.0f };
  }
  return true;
}

static bool shape_cast_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  shape_cast_t *s = DEMO_STATE(shape_cast_t, c);
  if (button == DEMO_MOUSE_LEFT) s->dragging = s->sweeping = s->rotating = false;
  return true;
}

static void shape_cast_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  shape_cast_t *s = DEMO_STATE(shape_cast_t, c);
  ek_vec2_t d = ek_vec2_sub(p, s->start_point);
  if (s->dragging) {
    s->transform.p = ek_phys2d_mul_add(s->base_position, 0.5f, d);
  } else if (s->rotating) {
    s->angle = ek_clampf(s->base_angle + 1.0f * d.x, -EK_PI, EK_PI);
    s->transform.q = ek_phys2d_rot_make(s->angle);
  } else if (s->sweeping) {
    s->translation = d;
  }
}

static void shape_cast_draw_shape(demo_ctx_t *c, const shape_cast_t *s, s32 type, ek_phys2d_transform_t xf, f32 radius, u32 color) {
  if (type == SHAPE_CAST_POINT) {
    ek_vec2_t p = ek_phys2d_xform_point(xf, s->point);
    if (radius > 0.0f) {
      ek_phys2d_transform_t at = { p, xf.q };
      demo_draw_solid_circle(c, (ek_phys2d_transform_t){ ek_phys2d_xform_point(at, (ek_vec2_t){ 0.0f, 0.0f }), xf.q }, radius, color);
    } else {
      demo_draw_point(c, p, 5.0f, color);
    }
  } else if (type == SHAPE_CAST_SEGMENT) {
    ek_vec2_t p1 = ek_phys2d_xform_point(xf, s->segment.point1);
    ek_vec2_t p2 = ek_phys2d_xform_point(xf, s->segment.point2);
    if (radius > 0.0f) demo_draw_capsule(c, p1, p2, radius, color);
    else demo_draw_segment(c, p1, p2, color);
  } else if (type == SHAPE_CAST_TRIANGLE) {
    demo_draw_solid_polygon(c, xf, s->triangle.vertices, s->triangle.count, radius, color);
  } else {
    demo_draw_solid_polygon(c, xf, s->box.vertices, s->box.count, radius, color);
  }
}

static void shape_cast_step(demo_ctx_t *c) {
  shape_cast_t *s = DEMO_STATE(shape_cast_t, c);
  demo_world_step(c);

  ek_phys2d_shape_cast_pair_input_t input = {
    .proxy_a = s->proxy_a, .proxy_b = s->proxy_b, .transform = s->transform, .translation_b = s->translation,
    .max_fraction = 1.0f, .can_encroach = s->encroach,
  };
  ek_phys2d_cast_output_t output = ek_phys2d_shape_cast(&input, DEMO_LINEAR_SLOP);

  f32 t = output.hit ? output.fraction : 1.0f;
  ek_phys2d_transform_t xf = { ek_phys2d_mul_add(s->transform.p, t, input.translation_b), s->transform.q };
  ek_phys2d_distance_input_t din = { .proxy_a = s->proxy_a, .proxy_b = s->proxy_b, .xf_a = EK_PHYS2D_TRANSFORM_IDENTITY, .xf_b = xf };
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t dout = ek_phys2d_shape_distance(&din, &cache);

  demo_text(c, "hit = {}, iterations = {}, fraction = {}, distance = {}", sp_fmt_cstr(output.hit ? "true" : "false"),
            sp_fmt_uint(output.iterations), sp_fmt_str(demo_g(c, output.fraction)), sp_fmt_str(demo_g(c, dout.distance)));

  shape_cast_draw_shape(c, s, s->type_a, EK_PHYS2D_TRANSFORM_IDENTITY, s->radius_a, DEMO_COLOR_CYAN);
  shape_cast_draw_shape(c, s, s->type_b, s->transform, s->radius_b, DEMO_COLOR_LIGHT_GREEN);
  ek_phys2d_transform_t xf2 = { ek_vec2_add(s->transform.p, s->translation), s->transform.q };
  shape_cast_draw_shape(c, s, s->type_b, xf2, s->radius_b, DEMO_COLOR_INDIAN_RED);

  if (output.hit) {
    shape_cast_draw_shape(c, s, s->type_b, xf, s->radius_b, DEMO_COLOR_PLUM);
    if (output.fraction > 0.0f) {
      demo_draw_point(c, output.point, 5.0f, DEMO_COLOR_WHITE);
      demo_draw_segment(c, output.point, ek_phys2d_mul_add(output.point, 0.5f, output.normal), DEMO_COLOR_YELLOW);
    } else {
      demo_draw_point(c, output.point, 5.0f, DEMO_COLOR_PERU);
    }
  }

  if (s->show_indices) { // A sits at the origin, B at the offset transform
    for (u32 i = 0u; i < s->proxy_a.count; ++i) demo_draw_string(c, s->proxy_a.points[i], DEMO_COLOR_WHITE, " {}", sp_fmt_uint(i));
    for (u32 i = 0u; i < s->proxy_b.count; ++i) {
      demo_draw_string(c, ek_phys2d_xform_point(s->transform, s->proxy_b.points[i]), DEMO_COLOR_WHITE, " {}", sp_fmt_uint(i));
    }
  }

  demo_text(c, "mouse button 1: drag");
  demo_text(c, "mouse button 1 + shift: rotate");
  demo_text(c, "mouse button 1 + control: sweep");
  demo_text(c, "distance = {}, iterations = {}", sp_fmt_str(demo_f(c, dout.distance, 2)), sp_fmt_uint(output.iterations));
}

static const c8 *const SHAPE_CAST_TYPES[] = { "point", "segment", "triangle", "box" };

static const demo_param_t SHAPE_CAST_PARAMS[] = {
  DEMO_PARAM_CHOICE(shape_cast_t, type_a, "shape A", SHAPE_CAST_TYPES),
  DEMO_PARAM_F32(shape_cast_t, radius_a, "radius A", 0.0f, 0.5f),
  DEMO_PARAM_CHOICE(shape_cast_t, type_b, "shape B", SHAPE_CAST_TYPES),
  DEMO_PARAM_F32(shape_cast_t, radius_b, "radius B", 0.0f, 0.5f),
  DEMO_PARAM_F32(shape_cast_t, transform.p.x, "x offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(shape_cast_t, transform.p.y, "y offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(shape_cast_t, angle, "angle", -EK_PI, EK_PI),
  DEMO_PARAM_BOOL(shape_cast_t, show_indices, "show indices"),
  DEMO_PARAM_BOOL(shape_cast_t, encroach, "encroach"),
};

static const demo_def_t DEMO_SHAPE_CAST = {
  .category = "Collision",
  .name = "Shape Cast",
  .help = "Shape B swept against shape A. Drag moves B, shift + drag turns it, control + drag sets the sweep.",
  .state_size = sizeof(shape_cast_t),
  .params = DEMO_PARAMS(SHAPE_CAST_PARAMS),
  .create = shape_cast_create,
  .step = shape_cast_step,
  .mouse_down = shape_cast_mouse_down,
  .mouse_up = shape_cast_mouse_up,
  .mouse_move = shape_cast_mouse_move,
  .changed = shape_cast_changed,
};
