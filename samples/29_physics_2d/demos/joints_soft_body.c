// Joints / Soft Body: a donut of capsules on soft angular welds.

typedef struct {
  donut_t donut;
} soft_body_t;

static void soft_body_create(demo_ctx_t *c) {
  soft_body_t *s = DEMO_STATE(soft_body_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 25.0f * 0.25f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });
  donut_create(&s->donut, c->world, (ek_vec2_t){ 0.0f, 10.0f }, 2.0f, 0, false, NULL);
}

static const demo_def_t DEMO_SOFT_BODY = {
  .category = "Joints",
  .name = "Soft Body",
  .help = "A donut of capsules held together by soft weld joints.",
  .state_size = sizeof(soft_body_t),
  .create = soft_body_create,
};
