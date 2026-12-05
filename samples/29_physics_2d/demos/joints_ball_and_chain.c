// Joints / Ball & Chain: a heavy ball on a chain of 30 links with joint friction; the ball and the links only
// collide with each other.

#define BALL_CHAIN_COUNT 30

typedef struct {
  ek_phys2d_joint_h joints[BALL_CHAIN_COUNT + 1];
  f32 friction_torque;
} ball_chain_t;

static void ball_chain_create(demo_ctx_t *c) {
  ball_chain_t *s = DEMO_STATE(ball_chain_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, -8.0f };
  c->camera_zoom = 27.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  s->friction_torque = 100.0f;

  f32 hx = 0.5f;
  f32 n = (f32)BALL_CHAIN_COUNT;
  ek_phys2d_capsule_t capsule = { { -hx, 0.0f }, { hx, 0.0f }, 0.125f };
  ek_phys2d_shape_desc_t sd = { .density = 20.0f, .filter = { .category_bits = 0x1, .mask_bits = 0x2 } };
  ek_phys2d_revolute_joint_desc_t jd = { 0 };
  u32 joint_index = 0u;
  ek_phys2d_body_h prev = ground;
  for (u32 i = 0u; i < BALL_CHAIN_COUNT; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { (1.0f + 2.0f * (f32)i) * hx, n * hx } });
    ek_phys2d_shape_create_capsule(w, body, &sd, &capsule);
    ek_vec2_t pivot = { (2.0f * (f32)i) * hx, n * hx };
    jd.base.body_a = prev;
    jd.base.body_b = body;
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot);
    jd.enable_motor = true;
    jd.max_motor_torque = s->friction_torque;
    jd.enable_spring = i > 0u;
    jd.hertz = 4.0f;
    s->joints[joint_index++] = ek_phys2d_joint_create_revolute(w, &jd);
    prev = body;
  }

  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 4.0f };
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { (1.0f + 2.0f * n) * hx + circle.radius - hx, n * hx } });
  sd.filter = (ek_phys_filter_t){ .category_bits = 0x2, .mask_bits = 0x1 };
  ek_phys2d_shape_create_circle(w, body, &sd, &circle);
  ek_vec2_t pivot = { (2.0f * n) * hx, n * hx };
  jd.base.body_a = prev;
  jd.base.body_b = body;
  jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
  jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot);
  jd.enable_motor = true;
  jd.max_motor_torque = s->friction_torque;
  jd.enable_spring = true;
  jd.hertz = 4.0f;
  s->joints[joint_index++] = ek_phys2d_joint_create_revolute(w, &jd);
  EK_ASSERT(joint_index == BALL_CHAIN_COUNT + 1u);
}

static void ball_chain_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  ball_chain_t *s = DEMO_STATE(ball_chain_t, c);
  for (u32 i = 0u; i <= BALL_CHAIN_COUNT; ++i) ek_phys2d_revolute_set_max_motor_torque(c->world, s->joints[i], s->friction_torque);
}

static const demo_param_t BALL_CHAIN_PARAMS[] = {
  DEMO_PARAM_F32(ball_chain_t, friction_torque, "Joint Friction", 0.0f, 1000.0f),
};

static const demo_def_t DEMO_BALL_CHAIN = {
  .category = "Joints",
  .name = "Ball & Chain",
  .help = "A heavy ball on a chain of links with joint friction.",
  .state_size = sizeof(ball_chain_t),
  .params = DEMO_PARAMS(BALL_CHAIN_PARAMS),
  .create = ball_chain_create,
  .changed = ball_chain_changed,
};
