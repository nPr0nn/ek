// Shapes / Chain Shape: a closed chain (one-sided, smooth segments) holding a launched circle, capsule or box.
enum { CHAIN_SHAPE_CIRCLE = 0, CHAIN_SHAPE_CAPSULE, CHAIN_SHAPE_BOX };

typedef struct {
  ek_phys2d_body_h ground, body;
  ek_phys2d_chain_h chain;
  ek_phys2d_shape_h shape;
  s32 shape_type;
  ek_phys_material_t material;
} chain_shape_t;

static void chain_shape_scene(demo_ctx_t *c) {
  chain_shape_t *s = DEMO_STATE(chain_shape_t, c);
  if (!ek_phys2d_body_is_null(s->ground)) ek_phys2d_body_destroy(c->world, s->ground);
  static const ek_vec2_t points[] = {
    { -56.885498f, 12.8985004f },  { -56.885498f, 16.2057495f },  { 56.885498f, 16.2057495f },   { 56.885498f, -16.2057514f },
    { 51.5935059f, -16.2057514f }, { 43.6559982f, -10.9139996f }, { 35.7184982f, -10.9139996f }, { 27.7809982f, -10.9139996f },
    { 21.1664963f, -14.2212505f }, { 11.9059982f, -16.2057514f }, { 0.0f, -16.2057514f },        { -10.5835037f, -14.8827496f },
    { -17.1980019f, -13.5597477f }, { -21.1665001f, -12.2370014f }, { -25.1355019f, -9.5909977f }, { -31.75f, -3.63799858f },
    { -38.3644981f, 6.2840004f },  { -42.3334999f, 9.59125137f },  { -47.625f, 11.5755005f },
  };
  ek_phys2d_chain_desc_t cd = {
    .points = points,
    .count = sizeof(points) / sizeof(points[0]),
    .materials = &s->material,
    .material_count = 1u,
    .is_loop = true,
  };
  s->ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  s->chain = ek_phys2d_chain_create(c->world, s->ground, &cd);
}

static void chain_shape_launch(demo_ctx_t *c) {
  chain_shape_t *s = DEMO_STATE(chain_shape_t, c);
  ek_phys2d_world_t *w = c->world;
  if (!ek_phys2d_body_is_null(s->body)) ek_phys2d_body_destroy(w, s->body);
  s->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -55.0f, 13.5f } });
  ek_phys2d_shape_desc_t sd = { .material = s->material, .zero_friction = s->material.friction == 0.0f };
  if (s->shape_type == CHAIN_SHAPE_CIRCLE) {
    s->shape = ek_phys2d_shape_create_circle(w, s->body, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  } else if (s->shape_type == CHAIN_SHAPE_CAPSULE) {
    s->shape = ek_phys2d_shape_create_capsule(w, s->body, &sd, &(ek_phys2d_capsule_t){ { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f });
  } else {
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
    s->shape = ek_phys2d_shape_create_polygon(w, s->body, &sd, &box);
  }
  c->step_count = 0u;
}

static void chain_shape_create(demo_ctx_t *c) {
  chain_shape_t *s = DEMO_STATE(chain_shape_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 1.75f;
  s->ground = (ek_phys2d_body_h){ 0 };
  s->body = (ek_phys2d_body_h){ 0 };
  s->shape_type = CHAIN_SHAPE_CIRCLE;
  s->material = ek_phys_material_default();
  s->material.friction = 0.2f;
  s->material.user_material_id = 42u;
  chain_shape_scene(c);
  chain_shape_launch(c);
}

enum { CHAIN_SHAPE_P_SHAPE, CHAIN_SHAPE_P_FRICTION, CHAIN_SHAPE_P_RESTITUTION, CHAIN_SHAPE_P_LAUNCH };

static void chain_shape_changed(demo_ctx_t *c, u32 param) {
  chain_shape_t *s = DEMO_STATE(chain_shape_t, c);
  switch (param) {
  case CHAIN_SHAPE_P_SHAPE: case CHAIN_SHAPE_P_LAUNCH: chain_shape_launch(c); break;
  case CHAIN_SHAPE_P_FRICTION:
    ek_phys2d_shape_set_material(c->world, s->shape, &s->material);
    ek_phys2d_chain_set_all_materials(c->world, s->chain, &s->material);
    break;
  case CHAIN_SHAPE_P_RESTITUTION: ek_phys2d_shape_set_material(c->world, s->shape, &s->material); break;
  }
}

static void chain_shape_step(demo_ctx_t *c) {
  demo_world_step(c);
  demo_draw_segment(c, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ 0.5f, 0.0f }, 0xFF0000);
  demo_draw_segment(c, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ 0.0f, 0.5f }, 0x008000);
}

static const c8 *const CHAIN_SHAPE_TYPES[] = { "Circle", "Capsule", "Box" };
static const demo_param_t CHAIN_SHAPE_PARAMS[] = {
  DEMO_PARAM_CHOICE(chain_shape_t, shape_type, "Shape", CHAIN_SHAPE_TYPES),
  DEMO_PARAM_F32(chain_shape_t, material.friction, "Friction", 0.0f, 1.0f),
  DEMO_PARAM_F32(chain_shape_t, material.restitution, "Restitution", 0.0f, 2.0f),
  DEMO_PARAM_BUTTON("Launch"),
};

static const demo_def_t DEMO_CHAIN_SHAPE = {
  .category = "Shapes",
  .name = "Chain Shape",
  .help = "A closed chain: smooth one-sided segments. Launch a shape along it.",
  .state_size = sizeof(chain_shape_t),
  .create = chain_shape_create,
  .step = chain_shape_step,
  .changed = chain_shape_changed,
  .params = DEMO_PARAMS(CHAIN_SHAPE_PARAMS),
};
