// Continuous / Drop: fast things dropped on thin ground. 1: a ball at 100 m/s onto a row of thin boxes, 2: a thin
// ruler turning onto a segment, 3: a ragdoll from 40 m, 4: a bullet into a stack beside a wall. C turns continuous
// collision off and on, S slows time (one step a second).

#define DROP_MAX_BODIES 8u

typedef struct {
  ek_phys2d_body_h ground;
  ek_phys2d_body_h bodies[DROP_MAX_BODIES];
  u32 body_count;
  human_t human;
  s32 frame_skip, frame_count;
  bool continuous;
} drop_t;

static void drop_clear(demo_ctx_t *c, drop_t *s) {
  for (u32 i = 0u; i < s->body_count; ++i) ek_phys2d_body_destroy(c->world, s->bodies[i]);
  s->body_count = 0u;
  if (s->human.is_spawned) human_destroy(&s->human, c->world);
}

static void drop_add(drop_t *s, ek_phys2d_body_h body) {
  if (s->body_count < DROP_MAX_BODIES) s->bodies[s->body_count++] = body;
}

// 1: a segment 10 m long; 2: 41 thin boxes; 3: the segment and a wall at x = 3.
static void drop_ground(demo_ctx_t *c, drop_t *s, s32 kind) {
  ek_phys2d_world_t *w = c->world;
  if (s->ground.v != 0u) ek_phys2d_body_destroy(w, s->ground);
  s->ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  const f32 width = 0.25f;
  const s32 count = 40;
  if (kind == 2) {
    f32 x = -0.5f * (f32)count * width;
    const f32 h = 0.05f;
    for (s32 j = 0; j <= count; ++j) {
      ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.5f * width, h, (ek_vec2_t){ x, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
      ek_phys2d_shape_create_polygon(w, s->ground, NULL, &box);
      x += width;
    }
    return;
  }
  ek_phys2d_shape_create_segment(w, s->ground, NULL,
                                 &(ek_phys2d_segment_t){ { -0.5f * (f32)count * width, 0.0f }, { 0.5f * (f32)count * width, 0.0f } });
  if (kind == 3) ek_phys2d_shape_create_segment(w, s->ground, NULL, &(ek_phys2d_segment_t){ { 3.0f, 0.0f }, { 3.0f, 8.0f } });
}

static void drop_scene(demo_ctx_t *c, drop_t *s, s32 scene) {
  ek_phys2d_world_t *w = c->world;
  drop_clear(c, s);
  switch (scene) {
  case 1: { // ball
    drop_ground(c, s, 2);
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 4.0f }, .linear_velocity = { 0.0f, -100.0f } });
    ek_phys2d_shape_create_circle(w, body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.125f });
    drop_add(s, body);
  } break;
  case 2: { // ruler
    drop_ground(c, s, 1);
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 4.0f }, .rotation = ek_phys2d_rot_make(0.5f * EK_PI), .angular_velocity = -0.5f });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.75f, 0.01f);
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    drop_add(s, body);
  } break;
  case 3: // ragdoll
    drop_ground(c, s, 2);
    human_create(&s->human, w, (ek_vec2_t){ 0.0f, 40.0f }, 1.0f, 0.03f, 1.0f, 0.5f, 1, NULL, true);
    break;
  default: { // a bullet into a stack
    drop_ground(c, s, 3);
    const f32 a = 0.25f, offset = 0.01f;
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(a);
    for (s32 i = 0; i < 5; ++i) {
      f32 shift = i % 2 == 0 ? -offset : offset;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC, .position = { 2.5f + shift, a + 2.0f * a * (f32)i } });
      drop_add(s, body);
      ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    }
    ek_phys2d_body_h bullet = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { -7.7f, 1.9f }, .linear_velocity = { 200.0f, 0.0f }, .is_bullet = true });
    ek_phys2d_shape_create_circle(w, bullet, &(ek_phys2d_shape_desc_t){ .density = 4.0f }, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.125f });
    drop_add(s, bullet);
  } break;
  }
  s->frame_count = 1;
}

static void drop_create(demo_ctx_t *c) {
  drop_t *s = DEMO_STATE(drop_t, c);
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 1.5f };
    c->camera_zoom = 3.0f;
    c->enable_sleep = false;
  }
  *s = (drop_t){ .continuous = true };
  drop_scene(c, s, 1);
}

static void drop_key(demo_ctx_t *c, s32 key) {
  drop_t *s = DEMO_STATE(drop_t, c);
  if (key >= '1' && key <= '4') drop_scene(c, s, key - '0');
  else if (key == 'C') {
    drop_clear(c, s);
    s->continuous = !s->continuous;
  } else if (key == 'S') s->frame_skip = s->frame_skip > 0 ? 0 : 60;
}

static void drop_step(demo_ctx_t *c) {
  drop_t *s = DEMO_STATE(drop_t, c);
  c->enable_continuous = s->continuous;
  if ((s->frame_skip == 0 || s->frame_count % s->frame_skip == 0) && !c->pause) {
    demo_world_step(c);
  } else { // a slowed frame: the world steps by zero
    f32 time_step = c->time_step;
    c->time_step = 0.0f;
    demo_world_step(c);
    c->time_step = time_step;
  }
  s->frame_count += 1; // the World panel's Continuous checkbox shows C's state
}

static const demo_def_t DEMO_DROP = {
  .category = "Continuous", .name = "Drop",
  .help = "1 ball, 2 ruler, 3 ragdoll, 4 bullet into a stack. C: continuous on or off, S: slow time.",
  .keys = "1234CS", .state_size = sizeof(drop_t), .create = drop_create, .step = drop_step, .key = drop_key,
};
