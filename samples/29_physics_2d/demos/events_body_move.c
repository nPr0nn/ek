// Events / Body Move: bodies pour into a box; move events report every body that moved (with its new transform)
// and whether it fell asleep, which keeps a sleep count without polling.

#define BODY_MOVE_COUNT 50

typedef struct {
  ek_phys2d_body_h bodies[BODY_MOVE_COUNT];
  bool sleeping[BODY_MOVE_COUNT];
  s32 count;
  s32 sleep_count;
  ek_vec2_t explosion_position;
  f32 explosion_radius;
  f32 explosion_magnitude;
} body_move_t;

static void body_move_create(demo_ctx_t *c) {
  body_move_t *s = DEMO_STATE(body_move_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 2.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.55f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_desc_t sd = { .material.friction = 0.1f };
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(12.0f, 0.1f, (ek_vec2_t){ -10.0f, -0.1f }, ek_phys2d_rot_make(-0.15f * EK_PI));
  ek_phys2d_shape_create_polygon(w, ground, &sd, &box);
  box = ek_phys2d_poly_offset_box(12.0f, 0.1f, (ek_vec2_t){ 10.0f, -0.1f }, ek_phys2d_rot_make(0.15f * EK_PI));
  ek_phys2d_shape_create_polygon(w, ground, &sd, &box);
  sd.material.restitution = 0.8f;
  box = ek_phys2d_poly_offset_box(0.1f, 10.0f, (ek_vec2_t){ 19.9f, 10.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, &sd, &box);
  box = ek_phys2d_poly_offset_box(0.1f, 10.0f, (ek_vec2_t){ -19.9f, 10.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, &sd, &box);
  box = ek_phys2d_poly_offset_box(20.0f, 0.1f, (ek_vec2_t){ 0.0f, 20.1f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, &sd, &box);

  s->sleep_count = 0;
  s->count = 0;
  s->explosion_position = (ek_vec2_t){ 0.0f, -5.0f };
  s->explosion_radius = 10.0f;
  s->explosion_magnitude = 10.0f;
}

static void body_move_create_bodies(demo_ctx_t *c, body_move_t *s) {
  ek_phys2d_capsule_t capsule = { { -0.25f, 0.0f }, { 0.25f, 0.0f }, 0.25f };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.35f };
  ek_phys2d_polygon_t square = ek_phys2d_poly_box(0.35f, 0.35f);
  f32 x = -5.0f, y = 10.0f;
  for (s32 i = 0; i < 10 && s->count < BODY_MOVE_COUNT; ++i) {
    s32 n = s->count;
    s->bodies[n] = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { x, y }, .is_bullet = n % 12 == 0, .user_data = &s->bodies[n] });
    s->sleeping[n] = false;
    switch (n % 4) {
      case 0: ek_phys2d_shape_create_capsule(c->world, s->bodies[n], NULL, &capsule); break;
      case 1: ek_phys2d_shape_create_circle(c->world, s->bodies[n], NULL, &circle); break;
      case 2: ek_phys2d_shape_create_polygon(c->world, s->bodies[n], NULL, &square); break;
      default: {
        ek_phys2d_polygon_t poly = demo_random_polygon(c, 0.75f);
        poly.radius = 0.1f;
        ek_phys2d_shape_create_polygon(c->world, s->bodies[n], NULL, &poly);
      } break;
    }
    s->count += 1;
    x += 1.0f;
  }
}

static void body_move_changed(demo_ctx_t *c, u32 param) {
  body_move_t *s = DEMO_STATE(body_move_t, c);
  if (param != 0u) return;
  ek_phys2d_world_explode(c->world, &(ek_phys2d_explosion_t){
    .position = s->explosion_position, .radius = s->explosion_radius, .falloff = 0.1f, .impulse_per_length = s->explosion_magnitude });
}

static void body_move_step(demo_ctx_t *c) {
  body_move_t *s = DEMO_STATE(body_move_t, c);
  if (!c->pause && (c->step_count & 15u) == 15u && s->count < BODY_MOVE_COUNT) body_move_create_bodies(c, s);
  demo_world_step(c);

  ek_phys2d_body_events_t ev = ek_phys2d_world_body_events(c->world);
  for (u32 i = 0u; i < ev.move_count; ++i) {
    const ek_phys2d_body_move_event_t *e = &ev.move_events[i];
    if (e->user_data == NULL) continue;
    demo_draw_transform(c, e->transform);
    s32 index = (s32)((ek_phys2d_body_h *)e->user_data - s->bodies);
    bool *sleeping = &s->sleeping[index];
    if (e->fell_asleep) {
      *sleeping = true;
      s->sleep_count += 1;
    } else if (*sleeping) {
      *sleeping = false;
      s->sleep_count -= 1;
    }
  }
  demo_draw_circle(c, s->explosion_position, s->explosion_radius, 0xF0FFFFu);
  demo_text(c, "sleep count: {}", sp_fmt_int(s->sleep_count));
}

static const demo_param_t BODY_MOVE_PARAMS[] = {
  DEMO_PARAM_BUTTON("Explode"),
  DEMO_PARAM_F32(body_move_t, explosion_magnitude, "Magnitude", -20.0f, 20.0f),
};

static const demo_def_t DEMO_BODY_MOVE = {
  .category = "Events",
  .name = "Body Move",
  .help = "Move events report moved bodies and which fell asleep; the count of sleepers follows them.",
  .state_size = sizeof(body_move_t),
  .params = DEMO_PARAMS(BODY_MOVE_PARAMS),
  .create = body_move_create,
  .step = body_move_step,
  .changed = body_move_changed,
};
