// Shapes / Custom Filter: a world callback stops odd and even shapes from colliding.
enum { CUSTOM_FILTER_COUNT = 10 };

typedef struct {
  ek_phys2d_body_h bodies[CUSTOM_FILTER_COUNT];
} custom_filter_t;

static bool custom_filter_should_collide(ek_phys2d_shape_h a, ek_phys2d_shape_h b, void *ctx) {
  demo_ctx_t *c = (demo_ctx_t *)ctx;
  void *ua = ek_phys2d_shape_get_user_data(c->world, a), *ub = ek_phys2d_shape_get_user_data(c->world, b);
  if (ua == NULL || ub == NULL) return true;
  s32 ia = (s32)(uintptr_t)ua, ib = (s32)(uintptr_t)ub;
  return ((ia & 1) + (ib & 1)) != 1;
}

static void custom_filter_create(demo_ctx_t *c) {
  custom_filter_t *s = DEMO_STATE(custom_filter_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 10.0f;
  ek_phys2d_world_set_custom_filter(w, custom_filter_should_collide, c);

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_square(1.0f);
  f32 x = -(f32)CUSTOM_FILTER_COUNT;
  for (s32 i = 0; i < CUSTOM_FILTER_COUNT; ++i) {
    s->bodies[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, 5.0f } });
    ek_phys2d_shape_desc_t sd = { .enable_custom_filtering = true, .user_data = (void *)(uintptr_t)(i + 1) };
    ek_phys2d_shape_create_polygon(w, s->bodies[i], &sd, &box);
    x += 2.0f;
  }
}

static void custom_filter_step(demo_ctx_t *c) {
  custom_filter_t *s = DEMO_STATE(custom_filter_t, c);
  demo_text(c, "Custom filter disables collision between odd and even shapes");
  demo_world_step(c);
  for (s32 i = 0; i < CUSTOM_FILTER_COUNT; ++i) {
    demo_draw_string(c, ek_phys2d_body_get_position(c->world, s->bodies[i]), 0xFFFFFF, "{}", sp_fmt_int(i));
  }
}

static const demo_def_t DEMO_CUSTOM_FILTER = {
  .category = "Shapes",
  .name = "Custom Filter",
  .help = "Odd and even boxes pass through each other.",
  .state_size = sizeof(custom_filter_t),
  .create = custom_filter_create,
  .step = custom_filter_step,
};
