// Continuous / Pixel Imperfect: a small rounded box (sizes in pixels at 30 per metre) dropped on a block. It stops
// a little above it, not on the exact pixel: Box2D's collision is not pixel perfect.

typedef struct {
  ek_phys2d_body_h ball;
} pixel_imperfect_t;

static void pixel_imperfect_create(demo_ctx_t *c) {
  pixel_imperfect_t *s = DEMO_STATE(pixel_imperfect_t, c);
  c->camera_center = (ek_vec2_t){ 7.0f, 5.0f };
  c->camera_zoom = 6.0f;
  const f32 pixels_per_meter = 30.0f;
  {
    ek_phys2d_body_h block = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_STATIC, .position = { 175.0f / pixels_per_meter, 150.0f / pixels_per_meter } });
    ek_phys2d_polygon_t shape = ek_phys2d_poly_box(20.0f / pixels_per_meter, 10.0f / pixels_per_meter);
    ek_phys2d_shape_create_polygon(c->world, block, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &shape);
  }
  {
    s->ball = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { 200.0f / pixels_per_meter, 275.0f / pixels_per_meter }, .zero_gravity_scale = true });
    ek_phys2d_polygon_t shape = ek_phys2d_poly_rounded_box(4.0f / pixels_per_meter, 4.0f / pixels_per_meter, 0.9f / pixels_per_meter);
    ek_phys2d_shape_create_polygon(c->world, s->ball, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &shape);
    ek_phys2d_body_set_linear_velocity(c->world, s->ball, (ek_vec2_t){ 0.0f, -5.0f });
    ek_phys2d_body_set_fixed_rotation(c->world, s->ball, true);
  }
}

static void pixel_imperfect_step(demo_ctx_t *c) {
  pixel_imperfect_t *s = DEMO_STATE(pixel_imperfect_t, c);
  ek_phys2d_contact_data_t data;
  ek_phys2d_body_get_contact_data(c->world, s->ball, &data, 1u);
  ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->ball);
  ek_vec2_t v = ek_phys2d_body_get_linear_velocity(c->world, s->ball);
  demo_text(c, "p.x = {}, v.y = {}", sp_fmt_str(demo_f(c, p.x, 9)), sp_fmt_str(demo_f(c, v.y, 9)));
  demo_world_step(c);
}

static const demo_def_t DEMO_PIXEL_IMPERFECT = {
  .category = "Continuous",
  .name = "Pixel Imperfect",
  .help = "A small box dropped on a block stops near it, not on the exact pixel.",
  .state_size = sizeof(pixel_imperfect_t),
  .create = pixel_imperfect_create,
  .step = pixel_imperfect_step,
};
