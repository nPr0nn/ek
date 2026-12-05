// Shapes / Rolling Resistance: rolling balls slowed by more resistance on each floor. 1, 2, 3: flat, uphill,
// downhill (a new world each time).
typedef struct {
  f32 resist_scale;
  f32 lift;
} rolling_resistance_t;

static void rolling_resistance_scene(demo_ctx_t *c) {
  rolling_resistance_t *s = DEMO_STATE(rolling_resistance_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  for (s32 i = 0; i < 20; ++i) {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 2.0f * (f32)i }, { 40.0f, 2.0f * (f32)i + s->lift } });
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -39.5f, 2.0f * (f32)i + 0.75f },
                                                                   .angular_velocity = -10.0f, .linear_velocity = { 5.0f, 0.0f } });
    ek_phys2d_shape_desc_t sd = { .material.rolling_resistance = s->resist_scale * (f32)i };
    ek_phys2d_shape_create_circle(w, body, &sd, &circle);
  }
}

static void rolling_resistance_create(demo_ctx_t *c) {
  rolling_resistance_t *s = DEMO_STATE(rolling_resistance_t, c);
  c->camera_center = (ek_vec2_t){ 5.0f, 20.0f };
  c->camera_zoom = 27.5f;
  s->lift = 0.0f;
  s->resist_scale = 0.02f;
  rolling_resistance_scene(c);
}

static void rolling_resistance_key(demo_ctx_t *c, s32 key) {
  rolling_resistance_t *s = DEMO_STATE(rolling_resistance_t, c);
  if (key < '1' || key > '3') return;
  s->lift = key == '1' ? 0.0f : key == '2' ? 5.0f : -5.0f;
  demo_create_world(c, NULL);
  rolling_resistance_scene(c);
}

static void rolling_resistance_step(demo_ctx_t *c) {
  rolling_resistance_t *s = DEMO_STATE(rolling_resistance_t, c);
  demo_world_step(c);
  for (s32 i = 0; i < 20; ++i) {
    demo_draw_string(c, (ek_vec2_t){ -41.5f, 2.0f * (f32)i + 1.0f }, 0xFFFFFF, "{}", sp_fmt_str(demo_f(c, s->resist_scale * (f32)i, 2)));
  }
}

static const demo_def_t DEMO_ROLLING_RESISTANCE = {
  .category = "Shapes",
  .name = "Rolling Resistance",
  .help = "1 flat, 2 uphill, 3 downhill.",
  .keys = "123",
  .state_size = sizeof(rolling_resistance_t),
  .create = rolling_resistance_create,
  .step = rolling_resistance_step,
  .key = rolling_resistance_key,
};
