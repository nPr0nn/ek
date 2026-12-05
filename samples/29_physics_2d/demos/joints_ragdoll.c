// Joints / Ragdoll: a ragdoll of capsules on revolute joints with limits, springs and friction; respawn it.

typedef struct {
  human_t human;
  f32 joint_friction_torque, joint_hertz, joint_damping_ratio;
} ragdoll_t;

static void ragdoll_spawn(demo_ctx_t *c, ragdoll_t *s) {
  human_create(&s->human, c->world, (ek_vec2_t){ 0.0f, 25.0f }, 1.0f, s->joint_friction_torque, s->joint_hertz,
               s->joint_damping_ratio, 1, NULL, false);
}

static void ragdoll_create(demo_ctx_t *c) {
  ragdoll_t *s = DEMO_STATE(ragdoll_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 12.0f };
  c->camera_zoom = 16.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  s->joint_friction_torque = 0.03f;
  s->joint_hertz = 5.0f;
  s->joint_damping_ratio = 0.5f;
  s->human = (human_t){ 0 };
  ragdoll_spawn(c, s);
  ek_phys2d_world_set_contact_tuning(w, 240.0f, 0.0f, 2.0f);
}

enum { RAGDOLL_FRICTION, RAGDOLL_HERTZ, RAGDOLL_DAMPING, RAGDOLL_RESPAWN };

static void ragdoll_changed(demo_ctx_t *c, u32 param) {
  ragdoll_t *s = DEMO_STATE(ragdoll_t, c);
  switch (param) {
    case RAGDOLL_FRICTION: human_set_joint_friction_torque(&s->human, c->world, s->joint_friction_torque); break;
    case RAGDOLL_HERTZ: human_set_joint_spring_hertz(&s->human, c->world, s->joint_hertz); break;
    case RAGDOLL_DAMPING: human_set_joint_damping_ratio(&s->human, c->world, s->joint_damping_ratio); break;
    default:
      human_destroy(&s->human, c->world);
      ragdoll_spawn(c, s);
      break;
  }
}

static const demo_param_t RAGDOLL_PARAMS[] = {
  DEMO_PARAM_F32(ragdoll_t, joint_friction_torque, "Friction", 0.0f, 1.0f),
  DEMO_PARAM_F32(ragdoll_t, joint_hertz, "Hertz", 0.0f, 10.0f),
  DEMO_PARAM_F32(ragdoll_t, joint_damping_ratio, "Damping", 0.0f, 4.0f),
  DEMO_PARAM_BUTTON("Respawn"),
};

static const demo_def_t DEMO_RAGDOLL = {
  .category = "Joints",
  .name = "Ragdoll",
  .help = "A ragdoll on revolute joints with limits, springs and friction.",
  .state_size = sizeof(ragdoll_t),
  .params = DEMO_PARAMS(RAGDOLL_PARAMS),
  .create = ragdoll_create,
  .changed = ragdoll_changed,
};
