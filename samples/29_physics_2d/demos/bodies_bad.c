// Bodies / Bad: a dynamic body with no mass behaves like a kinematic body (a user bug: Box2D makes no promises).
typedef struct {
  ek_phys2d_body_h bad_body;
} bad_body_t;

static void bad_body_create(demo_ctx_t *c) {
  bad_body_t *s = DEMO_STATE(bad_body_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 2.3f, 10.0f };
  c->camera_zoom = 25.0f * 0.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_capsule_t capsule = { { 0.0f, -1.0f }, { 0.0f, 1.0f }, 1.0f };
  // Zero density: no mass
  s->bad_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 3.0f }, .angular_velocity = 0.5f,
                                                           .rotation = ek_phys2d_rot_make(0.25f * EK_PI) });
  ek_phys2d_shape_create_capsule(w, s->bad_body, &(ek_phys2d_shape_desc_t){ .zero_density = true }, &capsule);

  // A normal body for the bad one to hit
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 2.0f, 3.0f },
                                                                 .rotation = ek_phys2d_rot_make(0.25f * EK_PI) });
  ek_phys2d_shape_create_capsule(w, body, NULL, &capsule);
}

static void bad_body_step(demo_ctx_t *c) {
  bad_body_t *s = DEMO_STATE(bad_body_t, c);
  demo_world_step(c);
  demo_text(c, "A bad body is a dynamic body with no mass and behaves like a kinematic body.");
  demo_text(c, "Bad bodies are considered invalid and a user bug. Behavior is not guaranteed.");
  // The force does nothing: the body has no mass
  ek_phys2d_body_apply_force_to_center(c->world, s->bad_body, (ek_vec2_t){ 0.0f, 10.0f }, true);
}

static const demo_def_t DEMO_BAD_BODY = {
  .category = "Bodies",
  .name = "Bad",
  .help = "A dynamic body without mass: it moves like a kinematic body.",
  .state_size = sizeof(bad_body_t),
  .create = bad_body_create,
  .step = bad_body_step,
};
