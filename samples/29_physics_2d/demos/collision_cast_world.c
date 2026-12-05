// Collision / Cast World: ray and shape casts through a world of shapes the buttons add (static, kinematic and
// dynamic in turn), with the callbacks games use: any hit, the closest, several, several sorted. Shape 7 is skipped
// through its user data. The mouse drags the ray; with shift it turns the cast shape.

enum { CAST_WORLD_ANY, CAST_WORLD_CLOSEST, CAST_WORLD_MULTIPLE, CAST_WORLD_SORTED };
enum { CAST_WORLD_RAY, CAST_WORLD_CIRCLE, CAST_WORLD_CAPSULE, CAST_WORLD_POLYGON };
#define CAST_WORLD_MAX_COUNT 64

typedef struct {
  s32 index;
  bool ignore;
} cast_world_user_data_t;

typedef struct {
  ek_vec2_t points[3];
  ek_vec2_t normals[3];
  f32 fractions[3];
  s32 count;
} cast_world_context_t;

typedef struct {
  s32 body_index;
  ek_phys2d_body_h bodies[CAST_WORLD_MAX_COUNT];
  cast_world_user_data_t user_data[CAST_WORLD_MAX_COUNT];
  ek_phys2d_polygon_t polygons[2];
  ek_phys2d_polygon_t box;
  ek_phys2d_capsule_t capsule;
  ek_phys2d_circle_t circle;
  ek_phys2d_segment_t segment;
  bool simple;
  s32 mode;
  s32 ignore_index;
  s32 cast_type;
  f32 cast_radius;
  ek_vec2_t angle_anchor;
  f32 base_angle, angle;
  bool rotating;
  ek_vec2_t ray_start, ray_end;
  bool dragging;
} cast_world_t;

static const c8 *const CAST_WORLD_MODE_TEXT[] = {
  "Cast mode: any - check for obstruction - unsorted",
  "Cast mode: closest - find closest shape along the cast",
  "Cast mode: multiple - gather up to 3 shapes - unsorted",
  "Cast mode: sorted - gather up to 3 shapes sorted by closeness",
};

static bool cast_world_ignored(demo_ctx_t *c, ek_phys2d_shape_h shape) {
  const cast_world_user_data_t *u = (const cast_world_user_data_t *)ek_phys2d_shape_get_user_data(c->world, shape);
  return u != NULL && u->ignore;
}

// The callbacks get the demo's context through this
typedef struct {
  demo_ctx_t *demo;
  cast_world_context_t *result;
} cast_world_query_t;

// The closest hit: the most common in games. Clipping the ray to each hit leaves the closest.
static f32 cast_world_closest(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  cast_world_query_t *q = (cast_world_query_t *)ctx;
  if (cast_world_ignored(q->demo, shape) || fraction == 0.0f) return -1.0f; // skip it (and initial overlap)
  q->result->points[0] = point;
  q->result->normals[0] = normal;
  q->result->fractions[0] = fraction;
  q->result->count = 1;
  return fraction;
}

// Any hit: only whether something is in the way (not necessarily the closest).
static f32 cast_world_any(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  cast_world_query_t *q = (cast_world_query_t *)ctx;
  if (cast_world_ignored(q->demo, shape) || fraction == 0.0f) return -1.0f;
  q->result->points[0] = point;
  q->result->normals[0] = normal;
  q->result->fractions[0] = fraction;
  q->result->count = 1;
  return 0.0f; // stop
}

// Up to 3 hits in the order the tree reports them (so not always the closest).
static f32 cast_world_multiple(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  cast_world_query_t *q = (cast_world_query_t *)ctx;
  if (cast_world_ignored(q->demo, shape) || fraction == 0.0f) return -1.0f;
  cast_world_context_t *r = q->result;
  s32 count = r->count;
  EK_ASSERT(count < 3);
  r->points[count] = point;
  r->normals[count] = normal;
  r->fractions[count] = fraction;
  r->count = count + 1;
  if (r->count == 3) return 0.0f; // full
  return 1.0f;                    // go on without clipping
}

// Up to 3 hits, the closest ones, sorted.
static f32 cast_world_sorted(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  cast_world_query_t *q = (cast_world_query_t *)ctx;
  if (cast_world_ignored(q->demo, shape) || fraction == 0.0f) return -1.0f;
  cast_world_context_t *r = q->result;
  s32 count = r->count;
  EK_ASSERT(count <= 3);
  s32 index = 3;
  while (fraction < r->fractions[index - 1]) {
    index -= 1;
    if (index == 0) break;
  }
  if (index == 3) {
    // Not closer: go on, but no further than the farthest kept (the buffer is full)
    EK_ASSERT(r->count == 3);
    return r->fractions[2];
  }
  for (s32 j = 2; j > index; --j) {
    r->points[j] = r->points[j - 1];
    r->normals[j] = r->normals[j - 1];
    r->fractions[j] = r->fractions[j - 1];
  }
  r->points[index] = point;
  r->normals[index] = normal;
  r->fractions[index] = fraction;
  r->count = count < 3 ? count + 1 : 3;
  if (r->count == 3) return r->fractions[2];
  return 1.0f;
}

static void cast_world_create(demo_ctx_t *c) {
  cast_world_t *s = DEMO_STATE(cast_world_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 2.0f, 14.0f };
  c->camera_zoom = 25.0f * 0.75f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });

  {
    ek_vec2_t vertices[3] = { { -0.1f, 0.0f }, { 0.1f, 0.0f }, { 0.0f, 1.5f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 3u, DEMO_LINEAR_SLOP);
    s->polygons[0] = ek_phys2d_poly_from_hull(&hull, 0.0f);
    s->polygons[0].radius = 0.5f;
  }
  {
    f32 wd = 1.0f;
    f32 b = wd / (2.0f + ek_sqrtf(2.0f));
    f32 sq = ek_sqrtf(2.0f) * b;
    ek_vec2_t vertices[8] = { { 0.5f * sq, 0.0f }, { 0.5f * wd, b }, { 0.5f * wd, b + sq }, { 0.5f * sq, wd },
                              { -0.5f * sq, wd }, { -0.5f * wd, b + sq }, { -0.5f * wd, b }, { -0.5f * sq, 0.0f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 8u, DEMO_LINEAR_SLOP);
    s->polygons[1] = ek_phys2d_poly_from_hull(&hull, 0.0f);
  }
  s->box = ek_phys2d_poly_box(0.5f, 0.5f);
  s->capsule = (ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f };
  s->circle = (ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f };
  s->segment = (ek_phys2d_segment_t){ { -1.0f, 0.0f }, { 1.0f, 0.0f } };

  s->body_index = 0;
  for (u32 i = 0u; i < CAST_WORLD_MAX_COUNT; ++i) {
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
    s->user_data[i] = (cast_world_user_data_t){ 0 };
  }
  s->mode = CAST_WORLD_CLOSEST;
  s->ignore_index = 7;
  s->cast_type = CAST_WORLD_RAY;
  s->cast_radius = 0.5f;
  s->ray_start = (ek_vec2_t){ -20.0f, 10.0f };
  s->ray_end = (ek_vec2_t){ 20.0f, 10.0f };
  s->dragging = false;
  s->angle = s->base_angle = 0.0f;
  s->angle_anchor = (ek_vec2_t){ 0.0f, 0.0f };
  s->rotating = false;
  s->simple = false;
}

static void cast_world_add(demo_ctx_t *c, cast_world_t *s, s32 index) {
  ek_phys2d_world_t *w = c->world;
  if (s->bodies[s->body_index].v != 0u) {
    ek_phys2d_body_destroy(w, s->bodies[s->body_index]);
    s->bodies[s->body_index] = EK_PHYS2D_NULL_BODY;
  }
  f32 x = demo_random_float_range(c, -20.0f, 20.0f);
  f32 y = demo_random_float_range(c, 0.0f, 20.0f);
  ek_phys2d_body_desc_t bd = { .position = { x, y }, .rotation = ek_phys2d_rot_make(demo_random_float_range(c, -EK_PI, EK_PI)) };
  s32 mod = s->body_index % 3;
  if (mod == 0) bd.type = EK_PHYS_STATIC;
  else if (mod == 1) bd.type = EK_PHYS_KINEMATIC;
  else {
    bd.type = EK_PHYS_DYNAMIC;
    bd.zero_gravity_scale = true;
  }
  ek_phys2d_body_h body = s->bodies[s->body_index] = ek_phys2d_body_create(w, &bd);

  cast_world_user_data_t *u = &s->user_data[s->body_index];
  u->ignore = s->body_index == s->ignore_index;
  ek_phys2d_shape_desc_t sd = { .user_data = u };
  if (index == 0) ek_phys2d_shape_create_polygon(w, body, &sd, &s->polygons[s->body_index & 1]);
  else if (index == 1) ek_phys2d_shape_create_polygon(w, body, &sd, &s->box);
  else if (index == 2) ek_phys2d_shape_create_circle(w, body, &sd, &s->circle);
  else if (index == 3) ek_phys2d_shape_create_capsule(w, body, &sd, &s->capsule);
  else if (index == 4) ek_phys2d_shape_create_segment(w, body, &sd, &s->segment);
  else {
    ek_vec2_t points[4] = { { 1.0f, 0.0f }, { -1.0f, 0.0f }, { -1.0f, -1.0f }, { 1.0f, -1.0f } };
    ek_phys2d_chain_create(w, body, &(ek_phys2d_chain_desc_t){ .points = points, .count = 4u, .is_loop = true, .user_data = u });
  }
  s->body_index = (s->body_index + 1) % CAST_WORLD_MAX_COUNT;
}

static void cast_world_destroy_body(demo_ctx_t *c, cast_world_t *s) {
  for (u32 i = 0u; i < CAST_WORLD_MAX_COUNT; ++i) {
    if (s->bodies[i].v != 0u) {
      ek_phys2d_body_destroy(c->world, s->bodies[i]);
      s->bodies[i] = EK_PHYS2D_NULL_BODY;
      return;
    }
  }
}

// Params 4 to 15 are the buttons: a shape kind, then 10 of it; 16 destroys one
static void cast_world_changed(demo_ctx_t *c, u32 param) {
  cast_world_t *s = DEMO_STATE(cast_world_t, c);
  if (param >= 4u && param < 16u) {
    u32 k = param - 4u;
    for (u32 i = 0u; i < (k % 2u == 0u ? 1u : 10u); ++i) cast_world_add(c, s, (s32)(k / 2u));
  } else if (param == 16u) {
    cast_world_destroy_body(c, s);
  }
}

static bool cast_world_visible(const demo_ctx_t *c, u32 param) {
  const cast_world_t *s = DEMO_STATE(cast_world_t, c);
  if (param >= 1u && param <= 3u && s->simple) return false;
  if (param == 2u && s->cast_type == CAST_WORLD_RAY) return false;
  return true;
}

static bool cast_world_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  cast_world_t *s = DEMO_STATE(cast_world_t, c);
  if (button != DEMO_MOUSE_LEFT) return true;
  if (mods == 0 && !s->rotating) {
    s->ray_start = s->ray_end = p;
    s->dragging = true;
  } else if (mods == DEMO_MOD_SHIFT && !s->dragging) {
    s->rotating = true;
    s->angle_anchor = p;
    s->base_angle = s->angle;
  }
  return true;
}

static bool cast_world_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  cast_world_t *s = DEMO_STATE(cast_world_t, c);
  if (button == DEMO_MOUSE_LEFT) s->dragging = s->rotating = false;
  return true;
}

static void cast_world_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  cast_world_t *s = DEMO_STATE(cast_world_t, c);
  if (s->dragging) s->ray_end = p;
  else if (s->rotating) s->angle = s->base_angle + 1.0f * (p.x - s->angle_anchor.x);
}

static void cast_world_step(demo_ctx_t *c) {
  cast_world_t *s = DEMO_STATE(cast_world_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);

  demo_text(c, "Click left mouse button and drag to modify ray cast");
  demo_text(c, "Shape 7 is intentionally ignored by the ray");
  const u32 color1 = DEMO_COLOR_GREEN, color2 = DEMO_COLOR_LIGHT_GRAY, color3 = DEMO_COLOR_MAGENTA;
  ek_vec2_t ray_translation = ek_vec2_sub(s->ray_end, s->ray_start);

  if (s->simple) {
    demo_text(c, "Simple closest point ray cast");
    // No callback: it doesn't skip the ignored shape
    ek_phys2d_ray_result_t result = ek_phys2d_world_cast_ray_closest(w, s->ray_start, ray_translation, ek_phys_query_filter_default());
    if (result.hit && result.fraction > 0.0f) {
      ek_vec2_t cp = ek_phys2d_mul_add(s->ray_start, result.fraction, ray_translation);
      demo_draw_point(c, result.point, 5.0f, color1);
      demo_draw_segment(c, s->ray_start, cp, color2);
      demo_draw_segment(c, result.point, ek_phys2d_mul_add(result.point, 0.5f, result.normal), color3);
    } else {
      demo_draw_segment(c, s->ray_start, s->ray_end, color2);
    }
  } else {
    demo_text(c, CAST_WORLD_MODE_TEXT[s->mode]);
    ek_phys2d_cast_cb_t *const functions[] = { cast_world_any, cast_world_closest, cast_world_multiple, cast_world_sorted };

    cast_world_context_t result = { .fractions = { FLT_MAX, FLT_MAX, FLT_MAX } }; // the sort needs them
    cast_world_query_t query = { c, &result };
    ek_phys2d_rot_t rotation = ek_phys2d_rot_make(s->angle);
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, s->cast_radius };
    ek_phys2d_capsule_t capsule = { ek_phys2d_rot_vec(rotation, (ek_vec2_t){ -0.25f, 0.0f }), ek_phys2d_rot_vec(rotation, (ek_vec2_t){ 0.25f, 0.0f }),
                                    s->cast_radius };
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_rounded_box(0.125f, 0.25f, (ek_vec2_t){ 0.0f, 0.0f }, rotation, s->cast_radius);

    if (s->cast_type == CAST_WORLD_RAY) {
      ek_phys2d_world_cast_ray(w, s->ray_start, ray_translation, ek_phys_query_filter_default(), functions[s->mode], &query);
    } else {
      ek_phys2d_shape_proxy_t proxy;
      if (s->cast_type == CAST_WORLD_CIRCLE) proxy = ek_phys2d_make_proxy(&circle.center, 1u, circle.radius);
      else if (s->cast_type == CAST_WORLD_CAPSULE) proxy = ek_phys2d_make_proxy(&capsule.center1, 2u, capsule.radius);
      else proxy = ek_phys2d_make_proxy(box.vertices, box.count, box.radius);
      ek_phys2d_world_cast_shape(w, s->ray_start, &proxy, ray_translation, ek_phys_query_filter_default(), functions[s->mode], &query);
    }

    if (result.count > 0) {
      EK_ASSERT(result.count <= 3);
      const u32 colors[3] = { DEMO_COLOR_RED, DEMO_COLOR_GREEN, DEMO_COLOR_BLUE };
      for (s32 i = 0; i < result.count; ++i) {
        ek_vec2_t cp = ek_phys2d_mul_add(s->ray_start, result.fractions[i], ray_translation);
        ek_vec2_t p = result.points[i];
        ek_vec2_t n = result.normals[i];
        demo_draw_point(c, p, 5.0f, colors[i]);
        demo_draw_segment(c, s->ray_start, cp, color2);
        demo_draw_segment(c, p, ek_phys2d_mul_add(p, 1.0f, n), color3);
        // The cast shape where it stops
        if (s->cast_type == CAST_WORLD_CIRCLE) {
          demo_draw_solid_circle(c, (ek_phys2d_transform_t){ cp, EK_PHYS2D_ROT_IDENTITY }, s->cast_radius, DEMO_COLOR_YELLOW);
        } else if (s->cast_type == CAST_WORLD_CAPSULE) {
          demo_draw_capsule(c, ek_vec2_add(cp, capsule.center1), ek_vec2_add(cp, capsule.center2), s->cast_radius, DEMO_COLOR_YELLOW);
        } else if (s->cast_type == CAST_WORLD_POLYGON) {
          demo_draw_solid_polygon(c, (ek_phys2d_transform_t){ cp, EK_PHYS2D_ROT_IDENTITY }, box.vertices, box.count, box.radius, DEMO_COLOR_YELLOW);
        }
      }
    } else {
      demo_draw_segment(c, s->ray_start, s->ray_end, color2);
      // No hit: the cast shape at the end of the ray
      if (s->cast_type == CAST_WORLD_CIRCLE) {
        demo_draw_solid_circle(c, (ek_phys2d_transform_t){ s->ray_end, EK_PHYS2D_ROT_IDENTITY }, s->cast_radius, DEMO_COLOR_GRAY);
      } else if (s->cast_type == CAST_WORLD_CAPSULE) {
        demo_draw_capsule(c, ek_vec2_add(s->ray_end, capsule.center1), ek_vec2_add(s->ray_end, capsule.center2), s->cast_radius, DEMO_COLOR_YELLOW);
      } else if (s->cast_type == CAST_WORLD_POLYGON) {
        demo_draw_solid_polygon(c, (ek_phys2d_transform_t){ s->ray_end, EK_PHYS2D_ROT_IDENTITY }, box.vertices, box.count, box.radius, DEMO_COLOR_YELLOW);
      }
    }
  }

  demo_draw_point(c, s->ray_start, 5.0f, DEMO_COLOR_GREEN);
  if (s->bodies[s->ignore_index].v != 0u) {
    ek_vec2_t p = ek_phys2d_body_get_position(w, s->bodies[s->ignore_index]);
    p.x -= 0.2f;
    demo_draw_string(c, p, DEMO_COLOR_WHITE, "ign");
  }
}

static const c8 *const CAST_WORLD_TYPES[] = { "Ray", "Circle", "Capsule", "Polygon" };
static const c8 *const CAST_WORLD_MODES[] = { "Any", "Closest", "Multiple", "Sorted" };

static const demo_param_t CAST_WORLD_PARAMS[] = {
  DEMO_PARAM_BOOL(cast_world_t, simple, "Simple"),
  DEMO_PARAM_CHOICE(cast_world_t, cast_type, "Type", CAST_WORLD_TYPES),
  DEMO_PARAM_F32(cast_world_t, cast_radius, "Radius", 0.0f, 2.0f),
  DEMO_PARAM_CHOICE(cast_world_t, mode, "Mode", CAST_WORLD_MODES),
  DEMO_PARAM_BUTTON("Polygon"),
  DEMO_PARAM_BUTTON("10x##Poly"),
  DEMO_PARAM_BUTTON("Box"),
  DEMO_PARAM_BUTTON("10x##Box"),
  DEMO_PARAM_BUTTON("Circle"),
  DEMO_PARAM_BUTTON("10x##Circle"),
  DEMO_PARAM_BUTTON("Capsule"),
  DEMO_PARAM_BUTTON("10x##Capsule"),
  DEMO_PARAM_BUTTON("Segment"),
  DEMO_PARAM_BUTTON("10x##Segment"),
  DEMO_PARAM_BUTTON("Chain"),
  DEMO_PARAM_BUTTON("10x##Chain"),
  DEMO_PARAM_BUTTON("Destroy Shape"),
};

static const demo_def_t DEMO_CAST_WORLD = {
  .category = "Collision",
  .name = "Cast World",
  .help = "Ray and shape casts through the world with each kind of callback. Drag the ray; shift + drag turns the cast shape.",
  .state_size = sizeof(cast_world_t),
  .params = DEMO_PARAMS(CAST_WORLD_PARAMS),
  .create = cast_world_create,
  .step = cast_world_step,
  .mouse_down = cast_world_mouse_down,
  .mouse_up = cast_world_mouse_up,
  .mouse_move = cast_world_mouse_move,
  .changed = cast_world_changed,
  .visible = cast_world_visible,
};
