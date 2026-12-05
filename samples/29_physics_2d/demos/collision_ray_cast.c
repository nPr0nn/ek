// Collision / Ray Cast: one ray against a circle, a capsule, a box, a triangle and a segment (each in its own frame),
// the nearest hit with its normal. The mouse aims the ray; with shift it moves the shapes, with control turns them.

typedef struct {
  ek_phys2d_polygon_t box, triangle;
  ek_phys2d_circle_t circle;
  ek_phys2d_capsule_t capsule;
  ek_phys2d_segment_t segment;
  ek_phys2d_transform_t transform;
  f32 angle;
  ek_vec2_t ray_start, ray_end;
  ek_vec2_t base_position, start_position;
  f32 base_angle;
  bool ray_drag, translating, rotating;
  bool show_fraction;
} ray_cast_t;

static void ray_cast_create(demo_ctx_t *c) {
  ray_cast_t *s = DEMO_STATE(ray_cast_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 20.0f };
  c->camera_zoom = 17.5f;
  s->circle = (ek_phys2d_circle_t){ { 0.0f, 0.0f }, 2.0f };
  s->capsule = (ek_phys2d_capsule_t){ { -1.0f, 1.0f }, { 1.0f, -1.0f }, 1.5f };
  s->box = ek_phys2d_poly_box(2.0f, 2.0f);
  ek_vec2_t vertices[3] = { { -2.0f, 0.0f }, { 2.0f, 0.0f }, { 2.0f, 3.0f } };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 3u, DEMO_LINEAR_SLOP);
  s->triangle = ek_phys2d_poly_from_hull(&hull, 0.0f);
  s->segment = (ek_phys2d_segment_t){ { -3.0f, 0.0f }, { 3.0f, 0.0f } };
  s->transform = EK_PHYS2D_TRANSFORM_IDENTITY;
  s->angle = 0.0f;
  s->base_position = s->start_position = (ek_vec2_t){ 0.0f, 0.0f };
  s->base_angle = 0.0f;
  s->ray_start = (ek_vec2_t){ 0.0f, 30.0f };
  s->ray_end = (ek_vec2_t){ 0.0f, 0.0f };
  s->ray_drag = s->translating = s->rotating = false;
  s->show_fraction = false;
}

static void ray_cast_changed(demo_ctx_t *c, u32 param) {
  ray_cast_t *s = DEMO_STATE(ray_cast_t, c);
  if (param == 2u) s->transform.q = ek_phys2d_rot_make(s->angle);
  if (param == 4u) { // Reset
    s->transform = EK_PHYS2D_TRANSFORM_IDENTITY;
    s->angle = 0.0f;
  }
}

static bool ray_cast_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  ray_cast_t *s = DEMO_STATE(ray_cast_t, c);
  if (button != DEMO_MOUSE_LEFT) return true;
  s->start_position = p;
  if (mods == 0) {
    s->ray_start = p;
    s->ray_drag = true;
  } else if (mods == DEMO_MOD_SHIFT) {
    s->translating = true;
    s->base_position = s->transform.p;
  } else if (mods == DEMO_MOD_CONTROL) {
    s->rotating = true;
    s->base_angle = s->angle;
  }
  return true;
}

static bool ray_cast_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  ray_cast_t *s = DEMO_STATE(ray_cast_t, c);
  if (button == DEMO_MOUSE_LEFT) s->ray_drag = s->rotating = s->translating = false;
  return true;
}

static void ray_cast_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  ray_cast_t *s = DEMO_STATE(ray_cast_t, c);
  ek_vec2_t d = ek_vec2_sub(p, s->start_position);
  if (s->ray_drag) {
    s->ray_end = p;
  } else if (s->translating) {
    s->transform.p.x = s->base_position.x + 0.5f * d.x;
    s->transform.p.y = s->base_position.y + 0.5f * d.y;
  } else if (s->rotating) {
    s->angle = ek_clampf(s->base_angle + 0.5f * d.x, -EK_PI, EK_PI);
    s->transform.q = ek_phys2d_rot_make(s->angle);
  }
}

// The cast of the ray in a shape's frame: a hit nearer than the last one replaces it (in the world).
typedef struct {
  ek_phys2d_cast_output_t output;
  ek_vec2_t hit_point;
  f32 max_fraction;
} ray_cast_best_t;

static ek_phys2d_ray_input_t ray_cast_local(const ray_cast_t *s, ek_phys2d_transform_t xf, f32 max_fraction) {
  ek_phys2d_ray_input_t input = { ek_phys2d_inv_xform_point(xf, s->ray_start), ek_phys2d_inv_rot_vec(xf.q, ek_vec2_sub(s->ray_end, s->ray_start)), max_fraction };
  return input;
}

static void ray_cast_keep(ray_cast_best_t *best, ek_phys2d_cast_output_t local, ek_phys2d_transform_t xf) {
  if (!local.hit) return;
  best->output = local;
  best->hit_point = ek_phys2d_xform_point(xf, local.point);
  best->output.normal = ek_phys2d_rot_vec(xf.q, local.normal);
  best->max_fraction = local.fraction;
}

static void ray_cast_draw_ray(demo_ctx_t *c, const ray_cast_t *s, const ek_phys2d_cast_output_t *output, ek_vec2_t hit_point) {
  ek_vec2_t p1 = s->ray_start, p2 = s->ray_end;
  ek_vec2_t d = ek_vec2_sub(p2, p1);
  if (output->hit) {
    ek_vec2_t p;
    if (output->fraction == 0.0f) {
      p = hit_point;
      demo_draw_point(c, hit_point, 5.0f, DEMO_COLOR_PERU);
    } else {
      p = ek_phys2d_mul_add(p1, output->fraction, d);
      demo_draw_segment(c, p1, p, DEMO_COLOR_WHITE);
      demo_draw_point(c, p1, 5.0f, DEMO_COLOR_GREEN);
      demo_draw_point(c, hit_point, 5.0f, DEMO_COLOR_WHITE);
      demo_draw_segment(c, p, ek_vec2_add(p, output->normal), DEMO_COLOR_VIOLET);
    }
    if (s->show_fraction) {
      demo_draw_string(c, ek_vec2_add(p, (ek_vec2_t){ 0.05f, -0.02f }), DEMO_COLOR_WHITE, "{}", sp_fmt_str(demo_f(c, output->fraction, 2)));
    }
  } else {
    demo_draw_segment(c, p1, p2, DEMO_COLOR_WHITE);
    demo_draw_point(c, p1, 5.0f, DEMO_COLOR_GREEN);
    demo_draw_point(c, p2, 5.0f, DEMO_COLOR_RED);
  }
}

static void ray_cast_step(demo_ctx_t *c) {
  ray_cast_t *s = DEMO_STATE(ray_cast_t, c);
  ek_vec2_t offset = { -20.0f, 20.0f };
  const ek_vec2_t increment = { 10.0f, 0.0f };
  const u32 color = DEMO_COLOR_YELLOW;
  ray_cast_best_t best = { .max_fraction = 1.0f };

  // circle
  ek_phys2d_transform_t xf = { ek_vec2_add(s->transform.p, offset), s->transform.q };
  demo_draw_solid_circle(c, (ek_phys2d_transform_t){ ek_phys2d_xform_point(xf, s->circle.center), xf.q }, s->circle.radius, color);
  ek_phys2d_ray_input_t input = ray_cast_local(s, xf, best.max_fraction);
  ray_cast_keep(&best, ek_phys2d_ray_cast_circle(&input, &s->circle), xf);
  offset = ek_vec2_add(offset, increment);

  // capsule
  xf = (ek_phys2d_transform_t){ ek_vec2_add(s->transform.p, offset), s->transform.q };
  demo_draw_capsule(c, ek_phys2d_xform_point(xf, s->capsule.center1), ek_phys2d_xform_point(xf, s->capsule.center2), s->capsule.radius, color);
  input = ray_cast_local(s, xf, best.max_fraction);
  ray_cast_keep(&best, ek_phys2d_ray_cast_capsule(&input, &s->capsule), xf);
  offset = ek_vec2_add(offset, increment);

  // box
  xf = (ek_phys2d_transform_t){ ek_vec2_add(s->transform.p, offset), s->transform.q };
  demo_draw_solid_polygon(c, xf, s->box.vertices, s->box.count, 0.0f, color);
  input = ray_cast_local(s, xf, best.max_fraction);
  ray_cast_keep(&best, ek_phys2d_ray_cast_poly(&input, &s->box, DEMO_LINEAR_SLOP), xf);
  offset = ek_vec2_add(offset, increment);

  // triangle
  xf = (ek_phys2d_transform_t){ ek_vec2_add(s->transform.p, offset), s->transform.q };
  demo_draw_solid_polygon(c, xf, s->triangle.vertices, s->triangle.count, 0.0f, color);
  input = ray_cast_local(s, xf, best.max_fraction);
  ray_cast_keep(&best, ek_phys2d_ray_cast_poly(&input, &s->triangle, DEMO_LINEAR_SLOP), xf);
  offset = ek_vec2_add(offset, increment);

  // segment
  xf = (ek_phys2d_transform_t){ ek_vec2_add(s->transform.p, offset), s->transform.q };
  demo_draw_segment(c, ek_phys2d_xform_point(xf, s->segment.point1), ek_phys2d_xform_point(xf, s->segment.point2), color);
  input = ray_cast_local(s, xf, best.max_fraction);
  ray_cast_keep(&best, ek_phys2d_ray_cast_segment(&input, &s->segment, false), xf);

  ray_cast_draw_ray(c, s, &best.output, best.hit_point);
}

static const demo_param_t RAY_CAST_PARAMS[] = {
  DEMO_PARAM_F32(ray_cast_t, transform.p.x, "x offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(ray_cast_t, transform.p.y, "y offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(ray_cast_t, angle, "angle", -EK_PI, EK_PI),
  DEMO_PARAM_BOOL(ray_cast_t, show_fraction, "show fraction"),
  DEMO_PARAM_BUTTON("Reset"),
};

static const demo_def_t DEMO_RAY_CAST = {
  .category = "Collision",
  .name = "Ray Cast",
  .help = "A ray against each kind of shape. Drag to aim it; shift + drag moves the shapes, control + drag turns them.",
  .state_size = sizeof(ray_cast_t),
  .params = DEMO_PARAMS(RAY_CAST_PARAMS),
  .create = ray_cast_create,
  .step = ray_cast_step,
  .mouse_down = ray_cast_mouse_down,
  .mouse_up = ray_cast_mouse_up,
  .mouse_move = ray_cast_mouse_move,
  .changed = ray_cast_changed,
};
