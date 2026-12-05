// Joints / Cantilever: a beam of capsules on soft weld joints, sticking out from a wall. Starts asleep.

#define CANTILEVER_COUNT 8

typedef struct {
  f32 linear_hertz, linear_damping_ratio;
  f32 angular_hertz, angular_damping_ratio;
  f32 gravity_scale;
  ek_phys2d_body_h tip;
  ek_phys2d_body_h bodies[CANTILEVER_COUNT];
  ek_phys2d_joint_h joints[CANTILEVER_COUNT];
  bool collide_connected;
} cantilever_t;

static void cantilever_create(demo_ctx_t *c) {
  cantilever_t *s = DEMO_STATE(cantilever_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 0.35f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });

  s->linear_hertz = 15.0f;
  s->linear_damping_ratio = 0.5f;
  s->angular_hertz = 5.0f;
  s->angular_damping_ratio = 0.5f;
  s->gravity_scale = 1.0f;
  s->collide_connected = false;

  f32 hx = 0.5f;
  ek_phys2d_capsule_t capsule = { { -hx, 0.0f }, { hx, 0.0f }, 0.125f };
  ek_phys2d_shape_desc_t sd = { .density = 20.0f };
  ek_phys2d_weld_joint_desc_t jd = { 0 };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .start_asleep = true };
  ek_phys2d_body_h prev = ground;
  for (u32 i = 0u; i < CANTILEVER_COUNT; ++i) {
    bd.position = (ek_vec2_t){ (1.0f + 2.0f * (f32)i) * hx, 0.0f };
    s->bodies[i] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_shape_create_capsule(w, s->bodies[i], &sd, &capsule);
    ek_vec2_t pivot = { (2.0f * (f32)i) * hx, 0.0f };
    jd.base.body_a = prev;
    jd.base.body_b = s->bodies[i];
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, s->bodies[i], pivot);
    jd.linear_hertz = s->linear_hertz;
    jd.linear_damping_ratio = s->linear_damping_ratio;
    jd.angular_hertz = s->angular_hertz;
    jd.angular_damping_ratio = s->angular_damping_ratio;
    jd.base.collide_connected = s->collide_connected;
    s->joints[i] = ek_phys2d_joint_create_weld(w, &jd);
    ek_phys2d_joint_set_constraint_tuning(w, s->joints[i], 120.0f, 10.0f);
    prev = s->bodies[i];
  }
  s->tip = prev;
}

enum { CANTILEVER_LINEAR_HERTZ, CANTILEVER_LINEAR_DAMPING, CANTILEVER_ANGULAR_HERTZ, CANTILEVER_ANGULAR_DAMPING,
       CANTILEVER_GRAVITY, CANTILEVER_COLLIDE };

static void cantilever_changed(demo_ctx_t *c, u32 param) {
  cantilever_t *s = DEMO_STATE(cantilever_t, c);
  ek_phys2d_world_t *w = c->world;
  for (u32 i = 0u; i < CANTILEVER_COUNT; ++i) {
    switch (param) {
      case CANTILEVER_LINEAR_HERTZ: ek_phys2d_weld_set_linear_hertz(w, s->joints[i], s->linear_hertz); break;
      case CANTILEVER_LINEAR_DAMPING: ek_phys2d_weld_set_linear_damping_ratio(w, s->joints[i], s->linear_damping_ratio); break;
      case CANTILEVER_ANGULAR_HERTZ: ek_phys2d_weld_set_angular_hertz(w, s->joints[i], s->angular_hertz); break;
      case CANTILEVER_ANGULAR_DAMPING: ek_phys2d_weld_set_angular_damping_ratio(w, s->joints[i], s->angular_damping_ratio); break;
      case CANTILEVER_GRAVITY: ek_phys2d_body_set_gravity_scale(w, s->bodies[i], s->gravity_scale); break;
      default: ek_phys2d_joint_set_collide_connected(w, s->joints[i], s->collide_connected); break;
    }
  }
}

static void cantilever_step(demo_ctx_t *c) {
  cantilever_t *s = DEMO_STATE(cantilever_t, c);
  demo_world_step(c);
  demo_text(c, "tip-y = {}", sp_fmt_str(demo_f(c, ek_phys2d_body_get_position(c->world, s->tip).y, 2)));
}

static const demo_param_t CANTILEVER_PARAMS[] = {
  DEMO_PARAM_F32(cantilever_t, linear_hertz, "Linear Hertz", 0.0f, 20.0f),
  DEMO_PARAM_F32(cantilever_t, linear_damping_ratio, "Linear Damping Ratio", 0.0f, 10.0f),
  DEMO_PARAM_F32(cantilever_t, angular_hertz, "Angular Hertz", 0.0f, 20.0f),
  DEMO_PARAM_F32(cantilever_t, angular_damping_ratio, "Angular Damping Ratio", 0.0f, 10.0f),
  DEMO_PARAM_F32(cantilever_t, gravity_scale, "Gravity Scale", -1.0f, 1.0f),
  DEMO_PARAM_BOOL(cantilever_t, collide_connected, "Collide Connected"),
};

static const demo_def_t DEMO_CANTILEVER = {
  .category = "Joints",
  .name = "Cantilever",
  .help = "A beam of capsules on soft weld joints; it starts asleep: drag it.",
  .state_size = sizeof(cantilever_t),
  .params = DEMO_PARAMS(CANTILEVER_PARAMS),
  .create = cantilever_create,
  .step = cantilever_step,
  .changed = cantilever_changed,
};
