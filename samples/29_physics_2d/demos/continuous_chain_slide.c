// Continuous / Chain Slide: a frictionless circle at 100 m/s inside a loop chain of many short segments; it must
// slide along the inside without catching on the joints or leaving.

static void chain_slide_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
  c->camera_zoom = 15.0f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    enum { COUNT = 80 };
    ek_vec2_t points[COUNT];
    const f32 w = 2.0f, h = 1.0f;
    f32 x = 20.0f, y = 0.0f;
    for (u32 i = 0u; i < 20u; ++i) { points[i] = (ek_vec2_t){ x, y }; x -= w; }
    for (u32 i = 20u; i < 40u; ++i) { points[i] = (ek_vec2_t){ x, y }; y += h; }
    for (u32 i = 40u; i < 60u; ++i) { points[i] = (ek_vec2_t){ x, y }; x += w; }
    for (u32 i = 60u; i < 80u; ++i) { points[i] = (ek_vec2_t){ x, y }; y -= h; }
    ek_phys2d_chain_create(c->world, ground, &(ek_phys2d_chain_desc_t){ .points = points, .count = COUNT, .is_loop = true });
  }
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .linear_velocity = { 100.0f, 0.0f }, .position = { -19.5f, 0.0f + 0.5f } });
  ek_phys2d_shape_create_circle(c->world, body, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
}

static const demo_def_t DEMO_CHAIN_SLIDE = {
  .category = "Continuous",
  .name = "Chain Slide",
  .help = "A fast circle sliding around the inside of a loop chain.",
  .create = chain_slide_create,
};
