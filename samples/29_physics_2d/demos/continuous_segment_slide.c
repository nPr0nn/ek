// Continuous / Segment Slide: a circle at 100 m/s along a segment into a wall; it stops there.

static void segment_slide_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
  c->camera_zoom = 15.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { 40.0f, 0.0f }, { 40.0f, 10.0f } });
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .linear_velocity = { 100.0f, 0.0f }, .position = { -20.0f, 0.7f } });
  ek_phys2d_shape_create_circle(c->world, body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
}

static const demo_def_t DEMO_SEGMENT_SLIDE = {
  .category = "Continuous",
  .name = "Segment Slide",
  .help = "A fast circle along the ground into a wall.",
  .create = segment_slide_create,
};
