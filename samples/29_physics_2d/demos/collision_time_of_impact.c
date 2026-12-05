// Collision / Time of Impact: a thin capsule's sweep (one step of a fast body) against a box, where the time of
// impact stops it, and the distance left there. The numbers come from a case that once failed.

typedef struct {
  u32 unused;
} time_of_impact_t;

static void time_of_impact_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ -16.0f, 45.0f };
  c->camera_zoom = 5.0f;
}

static void time_of_impact_step(demo_ctx_t *c) {
  demo_world_step(c);
  const ek_vec2_t vertices_a[4] = { { -16.25f, 44.75f }, { -15.75f, 44.75f }, { -15.75f, 45.25f }, { -16.25f, 45.25f } };
  const ek_vec2_t vertices_b[2] = { { 0.0f, -0.125f }, { 0.0f, 0.125f } };
  const f32 radius_a = 0.0f, radius_b = 0.0299999993f;

  ek_phys2d_sweep_t sweep_a = { { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY, EK_PHYS2D_ROT_IDENTITY };
  ek_phys2d_sweep_t sweep_b = {
    { 0.0f, 0.0f },
    { (f32)-15.8332710, (f32)45.3520279 },
    { (f32)-15.8324337, (f32)45.3413048 },
    { (f32)-0.540891349, (f32)0.841092527 },
    { (f32)-0.457797021, (f32)0.889056742 },
  };
  ek_phys2d_toi_input_t input = {
    .proxy_a = ek_phys2d_make_proxy(vertices_a, 4u, radius_a), .proxy_b = ek_phys2d_make_proxy(vertices_b, 2u, radius_b),
    .sweep_a = sweep_a, .sweep_b = sweep_b, .max_fraction = 1.0f,
  };
  ek_phys2d_toi_output_t output = ek_phys2d_time_of_impact(&input, DEMO_LINEAR_SLOP);
  demo_text(c, "toi = {}", sp_fmt_str(demo_g(c, output.fraction)));

  ek_phys2d_transform_t xf_a = ek_phys2d_get_sweep_transform(&sweep_a, 0.0f);
  demo_draw_polygon_pro(c, DEMO_DRAW_POLYGON, xf_a, vertices_a, 4u, 0.0f, DEMO_COLOR_GRAY);

  ek_phys2d_transform_t xf_b = ek_phys2d_get_sweep_transform(&sweep_b, 0.0f); // B at the start
  demo_draw_capsule(c, ek_phys2d_xform_point(xf_b, vertices_b[0]), ek_phys2d_xform_point(xf_b, vertices_b[1]), radius_b, DEMO_COLOR_GREEN);
  xf_b = ek_phys2d_get_sweep_transform(&sweep_b, output.fraction); // at the hit
  demo_draw_polygon_pro(c, DEMO_DRAW_POLYGON, xf_b, vertices_b, 2u, 0.0f, DEMO_COLOR_ORANGE);
  xf_b = ek_phys2d_get_sweep_transform(&sweep_b, 1.0f); // at the end
  demo_draw_capsule(c, ek_phys2d_xform_point(xf_b, vertices_b[0]), ek_phys2d_xform_point(xf_b, vertices_b[1]), radius_b, DEMO_COLOR_RED);

  if (output.state == EK_PHYS2D_TOI_HIT) {
    ek_phys2d_distance_input_t din = {
      .proxy_a = input.proxy_a, .proxy_b = input.proxy_b,
      .xf_a = ek_phys2d_get_sweep_transform(&sweep_a, output.fraction), .xf_b = ek_phys2d_get_sweep_transform(&sweep_b, output.fraction),
    };
    ek_phys2d_simplex_cache_t cache = { 0 };
    ek_phys2d_distance_output_t dout = ek_phys2d_shape_distance(&din, &cache);
    demo_text(c, "distance = {}", sp_fmt_str(demo_g(c, dout.distance)));
  }
}

static const demo_def_t DEMO_TIME_OF_IMPACT = {
  .category = "Collision",
  .name = "Time of Impact",
  .help = "A fast capsule's sweep against a box: where the time of impact stops it.",
  .state_size = sizeof(time_of_impact_t),
  .create = time_of_impact_create,
  .step = time_of_impact_step,
};
