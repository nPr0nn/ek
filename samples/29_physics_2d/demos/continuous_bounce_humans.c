// Continuous / Bounce Humans: five ragdolls in a very bouncy box with a bouncier circle, under gravity that turns
// (the white line shows it).

typedef struct {
  human_t humans[5];
  s32 human_count;
  f32 count_down;
  f32 time;
} bounce_humans_t;

static void bounce_humans_create(demo_ctx_t *c) {
  bounce_humans_t *s = DEMO_STATE(bounce_humans_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 12.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_desc_t sd = { .material.restitution = 1.3f, .material.friction = 0.1f };
  const ek_phys2d_segment_t walls[4] = {
    { { -10.0f, -10.0f }, { 10.0f, -10.0f } }, { { 10.0f, -10.0f }, { 10.0f, 10.0f } },
    { { 10.0f, 10.0f }, { -10.0f, 10.0f } },   { { -10.0f, 10.0f }, { -10.0f, -10.0f } },
  };
  for (u32 i = 0u; i < 4u; ++i) ek_phys2d_shape_create_segment(c->world, ground, &sd, &walls[i]);
  sd.material.restitution = 2.0f;
  ek_phys2d_shape_create_circle(c->world, ground, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 2.0f });
  s->human_count = 0;
  s->count_down = 0.0f;
  s->time = 0.0f;
}

static void bounce_humans_step(demo_ctx_t *c) {
  bounce_humans_t *s = DEMO_STATE(bounce_humans_t, c);
  if (s->human_count < 5 && s->count_down <= 0.0f) {
    human_create(&s->humans[s->human_count], c->world, (ek_vec2_t){ 0.0f, 5.0f }, 1.0f, 0.0f, 1.0f, 0.1f, 1, NULL, true);
    s->count_down = 2.0f;
    s->human_count += 1;
  }
  const f32 time_step = 1.0f / 60.0f;
  ek_phys2d_rot_t cs1 = ek_phys2d_cos_sin(0.5f * s->time);
  ek_phys2d_rot_t cs2 = ek_phys2d_cos_sin(s->time);
  const f32 gravity = 10.0f;
  demo_draw_segment(c, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ 3.0f * cs1.s, 3.0f * cs2.c }, DEMO_COLOR_WHITE);
  s->time += time_step;
  s->count_down -= time_step;
  ek_phys2d_world_set_gravity(c->world, (ek_vec2_t){ gravity * cs1.s, gravity * cs2.c });
  demo_world_step(c);
}

static const demo_def_t DEMO_BOUNCE_HUMANS = {
  .category = "Continuous",
  .name = "Bounce Humans",
  .help = "Ragdolls in a bouncy box under turning gravity (the white line).",
  .state_size = sizeof(bounce_humans_t),
  .create = bounce_humans_create,
  .step = bounce_humans_step,
};
