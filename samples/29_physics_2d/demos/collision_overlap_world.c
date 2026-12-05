// Collision / Overlap World: a query shape (circle, capsule or box) the mouse drags through the world; every shape
// it overlaps is destroyed, except the one its user data marks to skip. The buttons add shapes; shift + drag turns
// the query shape.

enum { OVERLAP_WORLD_CIRCLE, OVERLAP_WORLD_CAPSULE, OVERLAP_WORLD_BOX };
#define OVERLAP_WORLD_MAX_COUNT 64
#define OVERLAP_WORLD_MAX_DOOMED 16

typedef struct {
  s32 index;
  bool ignore;
} overlap_world_user_data_t;

typedef struct {
  s32 body_index;
  ek_phys2d_body_h bodies[OVERLAP_WORLD_MAX_COUNT];
  overlap_world_user_data_t user_data[OVERLAP_WORLD_MAX_COUNT];
  ek_phys2d_polygon_t polygons[4];
  ek_phys2d_capsule_t capsule;
  ek_phys2d_circle_t circle;
  ek_phys2d_segment_t segment;
  s32 ignore_index;
  ek_phys2d_shape_h doomed[OVERLAP_WORLD_MAX_DOOMED];
  s32 doom_count;
  s32 shape_type;
  ek_vec2_t start_position, position;
  f32 angle, base_angle;
  bool dragging, rotating;
} overlap_world_t;

typedef struct {
  demo_ctx_t *demo;
  overlap_world_t *state;
} overlap_world_query_t;

static bool overlap_world_result(ek_phys2d_shape_h shape, void *ctx) {
  overlap_world_query_t *q = (overlap_world_query_t *)ctx;
  const overlap_world_user_data_t *u = (const overlap_world_user_data_t *)ek_phys2d_shape_get_user_data(q->demo->world, shape);
  if (u != NULL && u->ignore) return true; // go on
  overlap_world_t *s = q->state;
  if (s->doom_count < OVERLAP_WORLD_MAX_DOOMED) s->doomed[s->doom_count++] = shape;
  return true;
}

static void overlap_world_add(demo_ctx_t *c, overlap_world_t *s, s32 index) {
  ek_phys2d_world_t *w = c->world;
  if (s->bodies[s->body_index].v != 0u) {
    ek_phys2d_body_destroy(w, s->bodies[s->body_index]);
    s->bodies[s->body_index] = EK_PHYS2D_NULL_BODY;
  }
  f32 x = demo_random_float_range(c, -20.0f, 20.0f);
  f32 y = demo_random_float_range(c, 0.0f, 20.0f);
  ek_phys2d_body_h body = s->bodies[s->body_index] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .position = { x, y }, .rotation = ek_phys2d_rot_make(demo_random_float_range(c, -EK_PI, EK_PI)) });

  overlap_world_user_data_t *u = &s->user_data[s->body_index];
  u->index = s->body_index;
  u->ignore = s->body_index == s->ignore_index;
  ek_phys2d_shape_desc_t sd = { .user_data = u };
  if (index < 4) ek_phys2d_shape_create_polygon(w, body, &sd, &s->polygons[index]);
  else if (index == 4) ek_phys2d_shape_create_circle(w, body, &sd, &s->circle);
  else if (index == 5) ek_phys2d_shape_create_capsule(w, body, &sd, &s->capsule);
  else ek_phys2d_shape_create_segment(w, body, &sd, &s->segment);
  s->body_index = (s->body_index + 1) % OVERLAP_WORLD_MAX_COUNT;
}

static void overlap_world_create(demo_ctx_t *c) {
  overlap_world_t *s = DEMO_STATE(overlap_world_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
  c->camera_zoom = 25.0f * 0.7f;
  {
    ek_vec2_t vertices[3] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { 0.0f, 1.5f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 3u, DEMO_LINEAR_SLOP);
    s->polygons[0] = ek_phys2d_poly_from_hull(&hull, 0.0f);
  }
  {
    ek_vec2_t vertices[3] = { { -0.1f, 0.0f }, { 0.1f, 0.0f }, { 0.0f, 1.5f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 3u, DEMO_LINEAR_SLOP);
    s->polygons[1] = ek_phys2d_poly_from_hull(&hull, 0.0f);
  }
  {
    f32 wd = 1.0f;
    f32 b = wd / (2.0f + ek_sqrtf(2.0f));
    f32 sq = ek_sqrtf(2.0f) * b;
    ek_vec2_t vertices[8] = { { 0.5f * sq, 0.0f }, { 0.5f * wd, b }, { 0.5f * wd, b + sq }, { 0.5f * sq, wd },
                              { -0.5f * sq, wd }, { -0.5f * wd, b + sq }, { -0.5f * wd, b }, { -0.5f * sq, 0.0f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 8u, DEMO_LINEAR_SLOP);
    s->polygons[2] = ek_phys2d_poly_from_hull(&hull, 0.0f);
  }
  s->polygons[3] = ek_phys2d_poly_box(0.5f, 0.5f);
  s->capsule = (ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f };
  s->circle = (ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f };
  s->segment = (ek_phys2d_segment_t){ { -1.0f, 0.0f }, { 1.0f, 0.0f } };

  s->body_index = 0;
  for (u32 i = 0u; i < OVERLAP_WORLD_MAX_COUNT; ++i) s->bodies[i] = EK_PHYS2D_NULL_BODY;
  s->ignore_index = 7;
  s->shape_type = OVERLAP_WORLD_CIRCLE;
  s->position = (ek_vec2_t){ 0.0f, 10.0f };
  s->angle = 0.0f;
  s->dragging = s->rotating = false;
  s->doom_count = 0;
  for (u32 i = 0u; i < 10u; ++i) overlap_world_add(c, s, 0);
}

// Params 0 to 13 are the buttons: a shape kind, then 10 of it; 14 destroys one
static void overlap_world_changed(demo_ctx_t *c, u32 param) {
  overlap_world_t *s = DEMO_STATE(overlap_world_t, c);
  if (param < 14u) {
    for (u32 i = 0u; i < (param % 2u == 0u ? 1u : 10u); ++i) overlap_world_add(c, s, (s32)(param / 2u));
  } else if (param == 14u) {
    for (u32 i = 0u; i < OVERLAP_WORLD_MAX_COUNT; ++i) {
      if (s->bodies[i].v != 0u) {
        ek_phys2d_body_destroy(c->world, s->bodies[i]);
        s->bodies[i] = EK_PHYS2D_NULL_BODY;
        break;
      }
    }
  }
}

static bool overlap_world_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  overlap_world_t *s = DEMO_STATE(overlap_world_t, c);
  if (button != DEMO_MOUSE_LEFT) return true;
  if (mods == 0 && !s->rotating) {
    s->dragging = true;
    s->position = p;
  } else if (mods == DEMO_MOD_SHIFT && !s->dragging) {
    s->rotating = true;
    s->start_position = p;
    s->base_angle = s->angle;
  }
  return true;
}

static bool overlap_world_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  overlap_world_t *s = DEMO_STATE(overlap_world_t, c);
  if (button == DEMO_MOUSE_LEFT) s->dragging = s->rotating = false;
  return true;
}

static void overlap_world_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  overlap_world_t *s = DEMO_STATE(overlap_world_t, c);
  if (s->dragging) s->position = p;
  else if (s->rotating) s->angle = s->base_angle + 1.0f * (p.x - s->start_position.x);
}

static void overlap_world_step(demo_ctx_t *c) {
  overlap_world_t *s = DEMO_STATE(overlap_world_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  demo_text(c, "left mouse button: drag query shape");
  demo_text(c, "left mouse button + shift: rotate query shape");
  s->doom_count = 0;

  // The query shape about the origin, placed by the query's origin
  ek_phys2d_rot_t rotation = ek_phys2d_rot_make(s->angle);
  ek_phys2d_shape_proxy_t proxy = { 0 };
  if (s->shape_type == OVERLAP_WORLD_CIRCLE) {
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 1.0f };
    proxy = ek_phys2d_make_proxy(&circle.center, 1u, circle.radius);
    demo_draw_solid_circle(c, (ek_phys2d_transform_t){ s->position, EK_PHYS2D_ROT_IDENTITY }, circle.radius, DEMO_COLOR_WHITE);
  } else if (s->shape_type == OVERLAP_WORLD_CAPSULE) {
    ek_phys2d_capsule_t capsule = { ek_phys2d_rot_vec(rotation, (ek_vec2_t){ -1.0f, 0.0f }), ek_phys2d_rot_vec(rotation, (ek_vec2_t){ 1.0f, 0.0f }), 0.5f };
    proxy = ek_phys2d_make_proxy(&capsule.center1, 2u, capsule.radius);
    demo_draw_capsule(c, ek_vec2_add(s->position, capsule.center1), ek_vec2_add(s->position, capsule.center2), capsule.radius, DEMO_COLOR_WHITE);
  } else {
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(2.0f, 0.5f, (ek_vec2_t){ 0.0f, 0.0f }, rotation);
    proxy = ek_phys2d_make_proxy(box.vertices, box.count, box.radius);
    demo_draw_polygon_pro(c, DEMO_DRAW_POLYGON, (ek_phys2d_transform_t){ s->position, EK_PHYS2D_ROT_IDENTITY }, box.vertices, box.count, 0.0f, DEMO_COLOR_WHITE);
  }
  overlap_world_query_t query = { c, s };
  ek_phys2d_world_overlap_shape(w, s->position, &proxy, ek_phys_query_filter_default(), overlap_world_result, &query);

  if (s->bodies[s->ignore_index].v != 0u) {
    ek_vec2_t p = ek_phys2d_body_get_position(w, s->bodies[s->ignore_index]);
    p.x -= 0.2f;
    demo_draw_string(c, p, DEMO_COLOR_WHITE, "skip");
  }

  for (s32 i = 0; i < s->doom_count; ++i) {
    const overlap_world_user_data_t *u = (const overlap_world_user_data_t *)ek_phys2d_shape_get_user_data(w, s->doomed[i]);
    if (u == NULL) continue;
    s32 index = u->index;
    EK_ASSERT(0 <= index && index < OVERLAP_WORLD_MAX_COUNT);
    EK_ASSERT(s->bodies[index].v != 0u);
    ek_phys2d_body_destroy(w, s->bodies[index]);
    s->bodies[index] = EK_PHYS2D_NULL_BODY;
  }
}

static const c8 *const OVERLAP_WORLD_SHAPES[] = { "Circle##Overlap", "Capsule##Overlap", "Box##Overlap" };

static const demo_param_t OVERLAP_WORLD_PARAMS[] = {
  DEMO_PARAM_BUTTON("Polygon 1"),
  DEMO_PARAM_BUTTON("10x##Poly1"),
  DEMO_PARAM_BUTTON("Polygon 2"),
  DEMO_PARAM_BUTTON("10x##Poly2"),
  DEMO_PARAM_BUTTON("Polygon 3"),
  DEMO_PARAM_BUTTON("10x##Poly3"),
  DEMO_PARAM_BUTTON("Box"),
  DEMO_PARAM_BUTTON("10x##Box"),
  DEMO_PARAM_BUTTON("Circle"),
  DEMO_PARAM_BUTTON("10x##Circle"),
  DEMO_PARAM_BUTTON("Capsule"),
  DEMO_PARAM_BUTTON("10x##Capsule"),
  DEMO_PARAM_BUTTON("Segment"),
  DEMO_PARAM_BUTTON("10x##Segment"),
  DEMO_PARAM_BUTTON("Destroy Shape"),
  DEMO_PARAM_CHOICE(overlap_world_t, shape_type, "Overlap Shape", OVERLAP_WORLD_SHAPES),
};

static const demo_def_t DEMO_OVERLAP_WORLD = {
  .category = "Collision",
  .name = "Overlap World",
  .help = "Drag the query shape: what it overlaps is destroyed (but the shape marked skip). Shift + drag turns it.",
  .state_size = sizeof(overlap_world_t),
  .params = DEMO_PARAMS(OVERLAP_WORLD_PARAMS),
  .create = overlap_world_create,
  .step = overlap_world_step,
  .mouse_down = overlap_world_mouse_down,
  .mouse_up = overlap_world_mouse_up,
  .mouse_move = overlap_world_mouse_move,
  .changed = overlap_world_changed,
};
