// Continuous / Chain Drop: a fast circle dropped on a loop chain; continuous collision keeps it from passing
// through the chain's one-sided segments.

typedef struct {
  ek_phys2d_body_h body;
  f32 y_offset;
  f32 speed;
} chain_drop_t;

static void chain_drop_launch(demo_ctx_t *c, chain_drop_t *s) {
  if (s->body.v != 0u) ek_phys2d_body_destroy(c->world, s->body);
  s->body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .linear_velocity = { 0.0f, s->speed }, .position = { 0.0f, 10.0f + s->y_offset },
    .rotation = ek_phys2d_rot_make(0.5f * EK_PI), .fixed_rotation = true });
  ek_phys2d_shape_create_circle(c->world, s->body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
}

static void chain_drop_create(demo_ctx_t *c) {
  chain_drop_t *s = DEMO_STATE(chain_drop_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 0.35f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -6.0f } });
  ek_vec2_t points[4] = { { -10.0f, -2.0f }, { 10.0f, -2.0f }, { 10.0f, 1.0f }, { -10.0f, 1.0f } };
  ek_phys2d_chain_create(c->world, ground, &(ek_phys2d_chain_desc_t){ .points = points, .count = 4u, .is_loop = true });
  s->body = EK_PHYS2D_NULL_BODY;
  s->y_offset = -0.1f;
  s->speed = -42.0f;
  chain_drop_launch(c, s);
}

static void chain_drop_changed(demo_ctx_t *c, u32 param) {
  if (param == 2u) chain_drop_launch(c, DEMO_STATE(chain_drop_t, c));
}

static const demo_param_t CHAIN_DROP_PARAMS[] = {
  DEMO_PARAM_F32(chain_drop_t, speed, "Speed", -100.0f, 0.0f),
  DEMO_PARAM_F32(chain_drop_t, y_offset, "Y Offset", -1.0f, 1.0f),
  DEMO_PARAM_BUTTON("Launch"),
};

static const demo_def_t DEMO_CHAIN_DROP = {
  .category = "Continuous",
  .name = "Chain Drop",
  .help = "A fast circle dropped on a loop chain. Launch drops it again.",
  .state_size = sizeof(chain_drop_t),
  .params = DEMO_PARAMS(CHAIN_DROP_PARAMS),
  .create = chain_drop_create,
  .changed = chain_drop_changed,
};
