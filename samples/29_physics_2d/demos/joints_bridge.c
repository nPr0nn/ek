// Joints / Bridge: 160 planks on revolute joints with springs and motor friction, under triangles and balls.

#define BRIDGE_COUNT 160

typedef struct {
  ek_phys2d_body_h bodies[BRIDGE_COUNT];
  ek_phys2d_joint_h joints[BRIDGE_COUNT + 1];
  f32 friction_torque;
  f32 constraint_hertz, constraint_damping_ratio;
  f32 spring_hertz, spring_damping_ratio;
} bridge_t;

static void bridge_create(demo_ctx_t *c) {
  bridge_t *s = DEMO_STATE(bridge_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_zoom = 25.0f * 2.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  {
    s->constraint_hertz = 60.0f;
    s->constraint_damping_ratio = 0.0f;
    s->spring_hertz = 2.0f;
    s->spring_damping_ratio = 0.7f;
    s->friction_torque = 200.0f;

    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.125f);
    ek_phys2d_shape_desc_t sd = { .density = 20.0f };
    ek_phys2d_revolute_joint_desc_t jd = {
      .enable_motor = true,
      .max_motor_torque = s->friction_torque,
      .enable_spring = true,
      .hertz = s->spring_hertz,
      .damping_ratio = s->spring_damping_ratio,
    };
    u32 joint_index = 0u;
    f32 xbase = -80.0f;
    ek_phys2d_body_h prev = ground;
    for (u32 i = 0u; i < BRIDGE_COUNT; ++i) {
      s->bodies[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC, .position = { xbase + 0.5f + 1.0f * (f32)i, 20.0f },
        .linear_damping = 0.1f, .angular_damping = 0.1f });
      ek_phys2d_shape_create_polygon(w, s->bodies[i], &sd, &box);
      ek_vec2_t pivot = { xbase + 1.0f * (f32)i, 20.0f };
      jd.base.body_a = prev;
      jd.base.body_b = s->bodies[i];
      jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
      jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, s->bodies[i], pivot);
      s->joints[joint_index++] = ek_phys2d_joint_create_revolute(w, &jd);
      prev = s->bodies[i];
    }
    ek_vec2_t pivot = { xbase + 1.0f * (f32)BRIDGE_COUNT, 20.0f };
    jd.base.body_a = prev;
    jd.base.body_b = ground;
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, ground, pivot);
    s->joints[joint_index++] = ek_phys2d_joint_create_revolute(w, &jd);
    EK_ASSERT(joint_index == BRIDGE_COUNT + 1u);
  }

  for (u32 i = 0u; i < 2u; ++i) {
    ek_vec2_t vertices[3] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { 0.0f, 1.5f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 3u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t triangle = ek_phys2d_poly_from_hull(&hull, 0.0f);
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -8.0f + 8.0f * (f32)i, 22.0f } });
    ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .density = 20.0f }, &triangle);
  }

  for (u32 i = 0u; i < 3u; ++i) {
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -6.0f + 6.0f * (f32)i, 25.0f } });
    ek_phys2d_shape_create_circle(w, body, &(ek_phys2d_shape_desc_t){ .density = 20.0f }, &circle);
  }
}

enum { BRIDGE_FRICTION, BRIDGE_SPRING_HERTZ, BRIDGE_SPRING_DAMPING, BRIDGE_CONSTRAINT_HERTZ, BRIDGE_CONSTRAINT_DAMPING };

static void bridge_changed(demo_ctx_t *c, u32 param) {
  bridge_t *s = DEMO_STATE(bridge_t, c);
  ek_phys2d_world_t *w = c->world;
  for (u32 i = 0u; i <= BRIDGE_COUNT; ++i) {
    ek_phys2d_joint_h j = s->joints[i];
    switch (param) {
      case BRIDGE_FRICTION: ek_phys2d_revolute_set_max_motor_torque(w, j, s->friction_torque); break;
      case BRIDGE_SPRING_HERTZ: ek_phys2d_revolute_set_spring_hertz(w, j, s->spring_hertz); break;
      case BRIDGE_SPRING_DAMPING: ek_phys2d_revolute_set_spring_damping_ratio(w, j, s->spring_damping_ratio); break;
      default: ek_phys2d_joint_set_constraint_tuning(w, j, s->constraint_hertz, s->constraint_damping_ratio); break;
    }
  }
}

static const demo_param_t BRIDGE_PARAMS[] = {
  DEMO_PARAM_F32(bridge_t, friction_torque, "Joint Friction", 0.0f, 10000.0f),
  DEMO_PARAM_F32(bridge_t, spring_hertz, "Spring hertz", 0.0f, 30.0f),
  DEMO_PARAM_F32(bridge_t, spring_damping_ratio, "Spring damping", 0.0f, 2.0f),
  DEMO_PARAM_F32(bridge_t, constraint_hertz, "Constraint hertz", 15.0f, 240.0f),
  DEMO_PARAM_F32(bridge_t, constraint_damping_ratio, "Constraint damping", 0.0f, 10.0f),
};

static const demo_def_t DEMO_BRIDGE = {
  .category = "Joints",
  .name = "Bridge",
  .help = "160 planks on revolute joints with springs and friction; tune them and the joints' stiffness.",
  .state_size = sizeof(bridge_t),
  .params = DEMO_PARAMS(BRIDGE_PARAMS),
  .create = bridge_create,
  .changed = bridge_changed,
};
