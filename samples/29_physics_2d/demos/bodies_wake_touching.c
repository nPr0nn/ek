// Bodies / Wake Touching: boxes asleep on the ground, woken through the ground's contacts.
enum { WAKE_TOUCHING_COUNT = 10 };

typedef struct {
  ek_phys2d_body_h ground;
} wake_touching_t;

static void wake_touching_create(demo_ctx_t *c) {
  wake_touching_t *s = DEMO_STATE(wake_touching_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 4.0f };
  c->camera_zoom = 8.0f;

  s->ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, s->ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  f32 x = -1.0f * (f32)(WAKE_TOUCHING_COUNT - 1);
  for (s32 i = 0; i < WAKE_TOUCHING_COUNT; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, 4.0f } });
    ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &box);
    x += 2.0f;
  }
}

static void wake_touching_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  ek_phys2d_body_wake_touching(c->world, DEMO_STATE(wake_touching_t, c)->ground);
}

static const demo_param_t WAKE_TOUCHING_PARAMS[] = {
  DEMO_PARAM_BUTTON("Wake Touching"),
};

static const demo_def_t DEMO_WAKE_TOUCHING = {
  .category = "Bodies",
  .name = "Wake Touching",
  .help = "Wait for the boxes to sleep, then wake everything touching the ground.",
  .state_size = sizeof(wake_touching_t),
  .create = wake_touching_create,
  .changed = wake_touching_changed,
  .params = DEMO_PARAMS(WAKE_TOUCHING_PARAMS),
};
