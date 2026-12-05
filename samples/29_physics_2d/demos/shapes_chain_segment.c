// Shapes / Chain Segment: loose chain segments (no chain), each with its own ghosts; Mutate raises points and
// rewrites the segments around them.
enum { CHAIN_SEGMENT_COUNT = 32, CHAIN_SEGMENT_POINTS = CHAIN_SEGMENT_COUNT + 3 };
enum { CHAIN_SEGMENT_CIRCLE = 0, CHAIN_SEGMENT_CAPSULE, CHAIN_SEGMENT_BOX };

typedef struct {
  ek_phys2d_body_h body;
  s32 shape_type;
  ek_phys2d_shape_h segments[CHAIN_SEGMENT_COUNT];
  ek_vec2_t points[CHAIN_SEGMENT_POINTS];
  s32 mutate_index;
} chain_segment_t;

static void chain_segment_launch(demo_ctx_t *c) {
  chain_segment_t *s = DEMO_STATE(chain_segment_t, c);
  ek_phys2d_world_t *w = c->world;
  if (!ek_phys2d_body_is_null(s->body)) ek_phys2d_body_destroy(w, s->body);
  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -18.0f, 5.0f } });
  if (s->shape_type == CHAIN_SEGMENT_CIRCLE) {
    ek_phys2d_shape_create_circle(w, s->body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.25f });
  } else if (s->shape_type == CHAIN_SEGMENT_CAPSULE) {
    ek_phys2d_shape_create_capsule(w, s->body, NULL, &(ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f });
  } else {
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f);
    ek_phys2d_shape_create_polygon(w, s->body, NULL, &box);
  }
}

static ek_phys2d_chain_segment_t chain_segment_at(const chain_segment_t *s, s32 first) {
  return (ek_phys2d_chain_segment_t){ s->points[first], { s->points[first + 1], s->points[first + 2] }, s->points[first + 3], -1 };
}

static void chain_segment_create(demo_ctx_t *c) {
  chain_segment_t *s = DEMO_STATE(chain_segment_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 1.0f;
  s->body = (ek_phys2d_body_h){ 0 };
  s->shape_type = CHAIN_SEGMENT_CIRCLE;
  s->mutate_index = 0;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  for (s32 i = 0; i < CHAIN_SEGMENT_POINTS; ++i) {
    f32 x = 25.0f - 50.0f * (f32)i / (f32)(CHAIN_SEGMENT_POINTS - 1);
    f32 y = 1.5f * ek_sinf(0.18f * x);
    s->points[i] = (ek_vec2_t){ x, y };
  }
  for (s32 i = 0; i < CHAIN_SEGMENT_COUNT; ++i) {
    ek_phys2d_chain_segment_t cs = chain_segment_at(s, i);
    s->segments[i] = ek_phys2d_shape_create_chain_segment(w, ground, NULL, &cs);
  }
  chain_segment_launch(c);
}

static void chain_segment_mutate(demo_ctx_t *c) {
  chain_segment_t *s = DEMO_STATE(chain_segment_t, c);
  ek_phys2d_world_t *w = c->world;
  s32 index = s->mutate_index + 1;
  s->mutate_index += 1;
  if (s->mutate_index == CHAIN_SEGMENT_COUNT) s->mutate_index = 0;
  s->points[index].y += 0.25f;
  // The segment the point starts, the one it ends, and the one after that sees it as a ghost
  ek_phys2d_chain_segment_t cs = chain_segment_at(s, index - 1);
  ek_phys2d_shape_set_chain_segment(w, s->segments[index - 1], &cs);
  if (index - 1 > 0) {
    cs = chain_segment_at(s, index - 2);
    ek_phys2d_shape_set_chain_segment(w, s->segments[index - 2], &cs);
  }
  if (index + 1 < CHAIN_SEGMENT_POINTS - 2) {
    cs = chain_segment_at(s, index);
    ek_phys2d_shape_set_chain_segment(w, s->segments[index], &cs);
  }
}

static void chain_segment_changed(demo_ctx_t *c, u32 param) {
  if (param == 2u) chain_segment_mutate(c);
  else chain_segment_launch(c);
}

static const c8 *const CHAIN_SEGMENT_TYPES[] = { "Circle", "Capsule", "Box" };
static const demo_param_t CHAIN_SEGMENT_PARAMS[] = {
  DEMO_PARAM_CHOICE(chain_segment_t, shape_type, "Shape", CHAIN_SEGMENT_TYPES),
  DEMO_PARAM_BUTTON("Launch"),
  DEMO_PARAM_BUTTON("Mutate"),
};

static const demo_def_t DEMO_CHAIN_SEGMENT = {
  .category = "Shapes",
  .name = "Chain Segment",
  .help = "Chain segments made one by one; Mutate moves a point and remakes its segments.",
  .state_size = sizeof(chain_segment_t),
  .create = chain_segment_create,
  .changed = chain_segment_changed,
  .params = DEMO_PARAMS(CHAIN_SEGMENT_PARAMS),
};
