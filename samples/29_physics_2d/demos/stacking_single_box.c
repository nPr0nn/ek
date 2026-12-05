// Stacking / Single Box: a box slides along a long segment.
typedef struct {
  ek_phys2d_body_h body;
} single_box_t;

static void single_box_create(demo_ctx_t *c) {
  single_box_t *s = DEMO_STATE(single_box_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 2.5f };
  c->camera_zoom = 3.5f;
  f32 extent = 1.0f;
  ek_phys2d_body_desc_t bd = { 0 };
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &bd);
  f32 ground_width = 66.0f * extent;
  ek_phys2d_segment_t segment = { { -0.5f * 2.0f * ground_width, 0.0f }, { 0.5f * 2.0f * ground_width, 0.0f } };
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &segment);
  bd.type = EK_PHYS_DYNAMIC;
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(extent, extent);
  bd.position = (ek_vec2_t){ 0.0f, 1.0f };
  bd.linear_velocity = (ek_vec2_t){ 5.0f, 0.0f };
  s->body = ek_phys2d_body_create(c->world, &bd);
  ek_phys2d_shape_create_polygon(c->world, s->body, NULL, &box);
}

static void single_box_step(demo_ctx_t *c) {
  single_box_t *s = DEMO_STATE(single_box_t, c);
  demo_world_step(c);
  ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->body);
  demo_text(c, "(x, y) = ({}, {})", sp_fmt_str(demo_g_pro(c, p.x, 2)), sp_fmt_str(demo_g_pro(c, p.y, 2)));
}

static const demo_def_t DEMO_SINGLE_BOX = {
  .category = "Stacking", .name = "Single Box", .help = "A box slides along a segment.",
  .state_size = sizeof(single_box_t), .create = single_box_create, .step = single_box_step,
};
