// Shapes / Tangent Speed: a loop of chain segments, each with its own tangent speed, throwing balls around.
enum { TANGENT_SPEED_TOTAL = 200 };

typedef struct {
  ek_phys2d_body_h bodies[TANGENT_SPEED_TOTAL];
  u32 body_count;
  f32 friction;
  f32 rolling_resistance;
} tangent_speed_t;

static void tangent_speed_create(demo_ctx_t *c) {
  tangent_speed_t *s = DEMO_STATE(tangent_speed_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 60.0f, -15.0f };
  c->camera_zoom = 38.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  const c8 *path = "m 613.8334,185.20833 -42.33338,0 h -37.04166 l -34.39581,0 -29.10417,-2.64583 -26.45834,-7.9375 "
                   "-26.45833,-13.22917 -23.81251,-21.16666 h -13.22916 v 44.97916 H 68.791712 V 0 h -21.16671 v "
                   "206.375 l 566.208398,-1e-5 z";
  ek_vec2_t points[20] = { 0 };
  u32 count = demo_parse_path(path, (ek_vec2_t){ -47.375002f, 0.25f }, points, 20u, 0.2f);
  ek_phys_material_t materials[20] = { 0 };
  for (u32 i = 0u; i < 20u; ++i) materials[i].friction = 0.6f;
  for (u32 i = 0u; i < 7u; ++i) materials[i].tangent_speed = -10.0f * (f32)(i + 1u);
  ek_phys2d_chain_desc_t cd = { .points = points, .count = count, .is_loop = true, .materials = materials, .material_count = count };
  ek_phys2d_chain_create(w, ground, &cd);
  s->friction = 0.6f;
  s->rolling_resistance = 0.3f;
  s->body_count = 0u;
}

static ek_phys2d_body_h tangent_speed_drop(demo_ctx_t *c) {
  tangent_speed_t *s = DEMO_STATE(tangent_speed_t, c);
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 110.0f, -30.0f } });
  ek_phys2d_shape_desc_t sd = { .material = { .friction = s->friction, .rolling_resistance = s->rolling_resistance },
                            .zero_friction = s->friction == 0.0f };
  ek_phys2d_shape_create_circle(c->world, body, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  return body;
}

// A setting changed: the balls go, and new ones fall with it
static void tangent_speed_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  tangent_speed_t *s = DEMO_STATE(tangent_speed_t, c);
  for (u32 i = 0u; i < s->body_count; ++i) ek_phys2d_body_destroy(c->world, s->bodies[i]);
  s->body_count = 0u;
}

static void tangent_speed_step(demo_ctx_t *c) {
  tangent_speed_t *s = DEMO_STATE(tangent_speed_t, c);
  if (c->step_count % 25u == 0u && s->body_count < TANGENT_SPEED_TOTAL && !c->pause) {
    s->bodies[s->body_count++] = tangent_speed_drop(c);
  }
  demo_world_step(c);
}

static const demo_param_t TANGENT_SPEED_PARAMS[] = {
  DEMO_PARAM_F32(tangent_speed_t, friction, "Friction", 0.0f, 2.0f),
  DEMO_PARAM_F32(tangent_speed_t, rolling_resistance, "Rolling Resistance", 0.0f, 1.0f),
};

static const demo_def_t DEMO_TANGENT_SPEED = {
  .category = "Shapes",
  .name = "Tangent Speed",
  .help = "Chain segments with tangent speeds from -10 to -70 throw the balls.",
  .state_size = sizeof(tangent_speed_t),
  .create = tangent_speed_create,
  .step = tangent_speed_step,
  .changed = tangent_speed_changed,
  .params = DEMO_PARAMS(TANGENT_SPEED_PARAMS),
};
