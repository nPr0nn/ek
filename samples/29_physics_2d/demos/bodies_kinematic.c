// Bodies / Kinematic: a kinematic body driven along a figure eight by target transforms: the body's velocity is
// set to reach each target in one step.
typedef struct {
  ek_phys2d_body_h body;
  f32 amplitude;
  f32 time;
} kinematic_t;

static void kinematic_create(demo_ctx_t *c) {
  kinematic_t *s = DEMO_STATE(kinematic_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 4.0f;
  s->amplitude = 2.0f;
  s->body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .position = { 2.0f * s->amplitude, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.1f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, s->body, NULL, &box);
  s->time = 0.0f;
}

static void kinematic_step(demo_ctx_t *c) {
  kinematic_t *s = DEMO_STATE(kinematic_t, c);
  f32 time_step = c->time_step;
  if (time_step > 0.0f) {
    ek_vec2_t point = { 2.0f * s->amplitude * ek_cosf(s->time), s->amplitude * ek_sinf(2.0f * s->time) };
    ek_phys2d_rot_t rotation = ek_phys2d_rot_make(2.0f * s->time);
    ek_vec2_t axis = ek_phys2d_rot_vec(rotation, (ek_vec2_t){ 0.0f, 1.0f });
    demo_draw_segment(c, ek_vec2_sub(point, ek_vec2_scale(axis, 0.5f)), ek_vec2_add(point, ek_vec2_scale(axis, 0.5f)), 0xDDA0DD);
    demo_draw_point(c, point, 10.0f, 0xDDA0DD);
    ek_phys2d_body_set_target_transform(c->world, s->body, (ek_phys2d_transform_t){ point, rotation }, time_step, true);
  }
  demo_world_step(c);
  s->time += time_step;
}

static const demo_def_t DEMO_KINEMATIC = {
  .category = "Bodies",
  .name = "Kinematic",
  .help = "A kinematic body follows a path through target transforms.",
  .state_size = sizeof(kinematic_t),
  .create = kinematic_create,
  .step = kinematic_step,
};
