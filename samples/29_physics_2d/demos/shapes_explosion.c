// Shapes / Explosion: a ring of boxes on soft weld joints that turn with time; explode them from the middle.
enum { EXPLOSION_MAX_JOINTS = 12 };

typedef struct {
  ek_phys2d_joint_h joints[EXPLOSION_MAX_JOINTS];
  u32 joint_count;
  f32 radius;
  f32 falloff;
  f32 impulse;
  f32 reference_angle;
} explosion_t;

static void explosion_create(demo_ctx_t *c) {
  explosion_t *s = DEMO_STATE(explosion_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 14.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  s->reference_angle = 0.0f;
  ek_phys2d_weld_joint_desc_t wd = {
    .base = { .body_a = ground, .local_frame_a.q = ek_phys2d_rot_make(s->reference_angle), .local_frame_b.p = { 0.0f, 0.0f } },
    .angular_hertz = 0.5f,
    .angular_damping_ratio = 0.7f,
    .linear_hertz = 0.5f,
    .linear_damping_ratio = 0.7f,
  };
  f32 r = 8.0f;
  s->joint_count = 0u;
  for (f32 angle = 0.0f; angle < 360.0f; angle += 30.0f) {
    ek_phys2d_rot_t cs = ek_phys2d_cos_sin(angle * EK_PI / 180.0f);
    ek_vec2_t position = { r * cs.c, r * cs.s };
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = position, .zero_gravity_scale = true });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 0.1f);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    wd.base.local_frame_a.p = position;
    wd.base.body_b = body;
    s->joints[s->joint_count++] = ek_phys2d_joint_create_weld(w, &wd);
  }
  s->radius = 7.0f;
  s->falloff = 3.0f;
  s->impulse = 10.0f;
}

static void explosion_changed(demo_ctx_t *c, u32 param) {
  explosion_t *s = DEMO_STATE(explosion_t, c);
  if (param != 0u) return; // the sliders are read when exploding
  ek_phys2d_explosion_t ex = { .position = { 0.0f, 0.0f }, .radius = s->radius,
                           .falloff = s->falloff, .impulse_per_length = s->impulse };
  ek_phys2d_world_explode(c->world, &ex);
}

static void explosion_step(demo_ctx_t *c) {
  explosion_t *s = DEMO_STATE(explosion_t, c);
  if (c->time_step > 0.0f) { // Box2D: not paused, or single stepping
    s->reference_angle += c->hertz > 0.0f ? 60.0f * EK_PI / 180.0f / c->hertz : 0.0f;
    s->reference_angle = ek_phys2d_unwind_angle(s->reference_angle);
    for (u32 i = 0u; i < s->joint_count; ++i) {
      ek_phys2d_transform_t frame = ek_phys2d_joint_get_local_frame_a(c->world, s->joints[i]);
      frame.q = ek_phys2d_rot_make(s->reference_angle);
      ek_phys2d_joint_set_local_frame_a(c->world, s->joints[i], frame);
    }
  }
  demo_world_step(c);
  demo_text(c, "reference angle = {}", sp_fmt_str(demo_g(c, s->reference_angle)));
  demo_draw_circle(c, (ek_vec2_t){ 0.0f, 0.0f }, s->radius + s->falloff, 0x30AEBF);
  demo_draw_circle(c, (ek_vec2_t){ 0.0f, 0.0f }, s->radius, 0xFFEE8C);
}

static const demo_param_t EXPLOSION_PARAMS[] = {
  DEMO_PARAM_BUTTON("Explode"),
  DEMO_PARAM_F32(explosion_t, radius, "radius", 0.0f, 20.0f),
  DEMO_PARAM_F32(explosion_t, falloff, "falloff", 0.0f, 20.0f),
  DEMO_PARAM_F32(explosion_t, impulse, "impulse", -20.0f, 20.0f),
};

static const demo_def_t DEMO_EXPLOSION = {
  .category = "Shapes",
  .name = "Explosion",
  .help = "Explode from the centre: full impulse inside the radius, fading over the falloff.",
  .state_size = sizeof(explosion_t),
  .create = explosion_create,
  .step = explosion_step,
  .changed = explosion_changed,
  .params = DEMO_PARAMS(EXPLOSION_PARAMS),
};
