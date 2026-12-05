// Stacking / Circle Stack: bouncing circles of growing density, and the hit events they make.
enum { CIRCLE_STACK_MAX_EVENTS = 256 };

typedef struct {
  struct { s32 index_a, index_b; } events[CIRCLE_STACK_MAX_EVENTS];
  u32 event_count;
} circle_stack_t;

static void circle_stack_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 6.0f;
  intptr_t shape_index = 0;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_shape_desc_t sd = { .user_data = (void *)shape_index };
    shape_index += 1;
    ek_phys2d_segment_t segment = { { -10.0f, 0.0f }, { 10.0f, 0.0f } };
    ek_phys2d_shape_create_segment(c->world, ground, &sd, &segment);
  }
  ek_phys2d_world_set_gravity(c->world, (ek_vec2_t){ 0.0f, -20.0f });
  ek_phys2d_world_set_contact_tuning(c->world, 0.25f * 360.0f, 10.0f, 3.0f);

  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  ek_phys2d_circle_t circle = { .radius = 0.5f };
  ek_phys2d_shape_desc_t sd = { .enable_hit_events = true, .zero_friction = true, .material.restitution = 0.8f };
  f32 y = 0.75f;
  for (s32 i = 0; i < 4; ++i) {
    bd.position.y = y;
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
    sd.user_data = (void *)shape_index;
    sd.density = 1.0f + 4.0f * (f32)i;
    shape_index += 1;
    ek_phys2d_shape_create_circle(c->world, body, &sd, &circle);
    y += 1.25f;
  }
}

static void circle_stack_step(demo_ctx_t *c) {
  circle_stack_t *s = DEMO_STATE(circle_stack_t, c);
  demo_world_step(c);
  ek_phys2d_contact_events_t events = ek_phys2d_world_contact_events(c->world);
  for (u32 i = 0u; i < events.hit_count; ++i) {
    const ek_phys2d_contact_hit_event_t *ev = &events.hit_events[i];
    s32 a = (s32)(intptr_t)ek_phys2d_shape_get_user_data(c->world, ev->shape_a);
    s32 b = (s32)(intptr_t)ek_phys2d_shape_get_user_data(c->world, ev->shape_b);
    demo_draw_point(c, ev->point, 10.0f, 0xFFFFFFu);
    if (s->event_count < CIRCLE_STACK_MAX_EVENTS) {
      s->events[s->event_count].index_a = a;
      s->events[s->event_count].index_b = b;
      s->event_count++;
    }
  }
  for (u32 i = 0u; i < s->event_count; ++i) demo_text(c, "{}, {}", sp_fmt_int(s->events[i].index_a), sp_fmt_int(s->events[i].index_b));
}

static const demo_def_t DEMO_CIRCLE_STACK = {
  .category = "Stacking", .name = "Circle Stack", .help = "Bouncing circles; the list shows their hit events.",
  .state_size = sizeof(circle_stack_t), .create = circle_stack_create, .step = circle_stack_step,
};
