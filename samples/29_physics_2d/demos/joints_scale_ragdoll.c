// Joints / Scale Ragdoll: a ragdoll whose size changes live (shapes, joints and mass rescaled).

typedef struct {
  human_t human;
  f32 scale;
} scale_ragdoll_t;

static void scale_ragdoll_spawn(demo_ctx_t *c, scale_ragdoll_t *s) {
  f32 joint_friction_torque = 0.03f;
  f32 joint_hertz = 1.0f;
  f32 joint_damping_ratio = 0.5f;
  human_create(&s->human, c->world, (ek_vec2_t){ 0.0f, 5.0f }, s->scale, joint_friction_torque, joint_hertz,
               joint_damping_ratio, 1, NULL, false);
  human_apply_random_angular_impulse(&s->human, c, 0.1f);
}

static void scale_ragdoll_create(demo_ctx_t *c) {
  scale_ragdoll_t *s = DEMO_STATE(scale_ragdoll_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 4.5f };
  c->camera_zoom = 6.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(20.0f, 1.0f, (ek_vec2_t){ 0.0f, -1.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  s->scale = 1.0f;
  s->human = (human_t){ 0 };
  scale_ragdoll_spawn(c, s);
}

static void scale_ragdoll_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  scale_ragdoll_t *s = DEMO_STATE(scale_ragdoll_t, c);
  human_set_scale(&s->human, c->world, s->scale);
}

static const demo_param_t SCALE_RAGDOLL_PARAMS[] = {
  DEMO_PARAM_F32(scale_ragdoll_t, scale, "Scale", 0.1f, 10.0f),
};

static const demo_def_t DEMO_SCALE_RAGDOLL = {
  .category = "Joints",
  .name = "Scale Ragdoll",
  .help = "A ragdoll you rescale live: shapes, joints and mass follow.",
  .state_size = sizeof(scale_ragdoll_t),
  .params = DEMO_PARAMS(SCALE_RAGDOLL_PARAMS),
  .create = scale_ragdoll_create,
  .changed = scale_ragdoll_changed,
};
