// Joints / User Constraint: a box hangs from two ropes solved by the program itself, outside the solver: soft
// one-sided constraints applied to the body's velocity after each step.

typedef struct {
  ek_phys2d_body_h body;
  f32 impulses[2];
} user_constraint_t;

static void user_constraint_create(demo_ctx_t *c) {
  user_constraint_t *s = DEMO_STATE(user_constraint_t, c);
  c->camera_center = (ek_vec2_t){ 3.0f, -1.0f };
  c->camera_zoom = 25.0f * 0.15f;
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 0.5f);
  s->body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .gravity_scale = 1.0f, .angular_damping = 0.5f, .linear_damping = 0.2f });
  ek_phys2d_shape_create_polygon(c->world, s->body, &(ek_phys2d_shape_desc_t){ .density = 20.0f }, &box);
  s->impulses[0] = 0.0f;
  s->impulses[1] = 0.0f;
}

static void user_constraint_step(demo_ctx_t *c) {
  user_constraint_t *s = DEMO_STATE(user_constraint_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  demo_draw_transform(c, (ek_phys2d_transform_t){ { 0.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY });

  f32 time_step = c->time_step;
  if (time_step == 0.0f) return; // paused
  f32 inv_time_step = c->hertz; // Box2D shows the forces with the hertz setting

  f32 hertz = 3.0f, zeta = 0.7f, max_force = 1000.0f;
  f32 omega = 2.0f * EK_PI * hertz;
  f32 sigma = 2.0f * zeta + time_step * omega;
  f32 sv = time_step * omega * sigma;
  f32 impulse_coefficient = 1.0f / (1.0f + sv);
  f32 mass_coefficient = sv * impulse_coefficient;
  f32 bias_coefficient = omega / sigma;

  ek_vec2_t local_anchors[2] = { { 1.0f, -0.5f }, { 1.0f, 0.5f } };
  f32 mass = ek_phys2d_body_get_mass(w, s->body);
  f32 inv_mass = mass < 0.0001f ? 0.0f : 1.0f / mass;
  f32 inertia = ek_phys2d_body_get_inertia(w, s->body);
  f32 inv_i = inertia < 0.0001f ? 0.0f : 1.0f / inertia;

  ek_vec2_t vb = ek_phys2d_body_get_linear_velocity(w, s->body);
  f32 omega_b = ek_phys2d_body_get_angular_velocity(w, s->body);
  ek_vec2_t pb = ek_phys2d_body_get_world_center(w, s->body);

  for (u32 i = 0u; i < 2u; ++i) {
    ek_vec2_t anchor_a = { 3.0f, 0.0f };
    ek_vec2_t anchor_b = ek_phys2d_body_world_point(w, s->body, local_anchors[i]);
    ek_vec2_t delta = ek_vec2_sub(anchor_b, anchor_a);
    f32 slack_length = 1.0f;
    f32 length = ek_sqrtf(ek_phys2d_len_sq(delta));
    f32 cc = length - slack_length;
    if (cc < 0.0f || length < 0.001f) {
      demo_draw_segment(c, anchor_a, anchor_b, 0xE0FFFF);
      s->impulses[i] = 0.0f;
      continue;
    }
    demo_draw_segment(c, anchor_a, anchor_b, 0xEE82EE);
    ek_vec2_t axis = ek_phys2d_normalize(delta);
    ek_vec2_t rb = ek_vec2_sub(anchor_b, pb);
    f32 jb = ek_phys2d_cross(rb, axis);
    f32 k = inv_mass + jb * inv_i * jb;
    f32 inv_k = k < 0.0001f ? 0.0f : 1.0f / k;
    f32 cdot = ek_vec2_dot(vb, axis) + jb * omega_b;
    f32 impulse = -mass_coefficient * inv_k * (cdot + bias_coefficient * cc);
    f32 applied = ek_clampf(impulse, -max_force * time_step, 0.0f);
    vb = ek_phys2d_mul_add(vb, inv_mass * applied, axis);
    omega_b += applied * inv_i * jb;
    s->impulses[i] = applied;
  }
  ek_phys2d_body_set_linear_velocity(w, s->body, vb);
  ek_phys2d_body_set_angular_velocity(w, s->body, omega_b);
  demo_text(c, "forces = {}, {}", sp_fmt_str(demo_g(c, (s->impulses[0] * inv_time_step))), sp_fmt_str(demo_g(c, (s->impulses[1] * inv_time_step))));
}

static const demo_def_t DEMO_USER_CONSTRAINT = {
  .category = "Joints",
  .name = "User Constraint",
  .help = "A box on two ropes the program solves itself, outside the physics solver.",
  .state_size = sizeof(user_constraint_t),
  .create = user_constraint_create,
  .step = user_constraint_step,
};
