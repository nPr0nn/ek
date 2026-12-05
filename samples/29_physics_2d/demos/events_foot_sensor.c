// Events / Foot Sensor: a capsule player with a sensor under its feet counts the ground pieces it stands on.
// A and D push it.

enum { FOOT_GROUND = 1u, FOOT_PLAYER = 2u, FOOT_FOOT = 4u };

typedef struct {
  ek_phys2d_body_h player;
  ek_phys2d_shape_h sensor;
  s32 overlap_count;
} foot_sensor_t;

static void foot_sensor_create(demo_ctx_t *c) {
  foot_sensor_t *s = DEMO_STATE(foot_sensor_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 6.0f };
  c->camera_zoom = 7.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_vec2_t points[18];
  f32 x = 9.0f;
  for (u32 i = 0u; i < 18u; ++i) {
    points[i] = (ek_vec2_t){ x, 0.0f };
    x -= 1.0f;
  }
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){
    .points = points, .count = 18u, .has_ghosts = true, .ghost1 = { 10.0f, 0.0f }, .ghost2 = { -9.0f, 0.0f },
    .filter = { .category_bits = FOOT_GROUND, .mask_bits = FOOT_FOOT | FOOT_PLAYER }, .enable_sensor_events = true });

  s->player = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .fixed_rotation = true, .position = { 0.0f, 1.0f } });
  ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = FOOT_PLAYER, .mask_bits = FOOT_GROUND }, .material.friction = 0.3f };
  ek_phys2d_shape_create_capsule(w, s->player, &sd, &(ek_phys2d_capsule_t){ { 0.0f, -0.5f }, { 0.0f, 0.5f }, 0.5f });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.5f, 0.25f, (ek_vec2_t){ 0.0f, -1.0f }, EK_PHYS2D_ROT_IDENTITY);
  sd.filter = (ek_phys_filter_t){ .category_bits = FOOT_FOOT, .mask_bits = FOOT_GROUND };
  sd.is_sensor = true;
  sd.enable_sensor_events = true;
  s->sensor = ek_phys2d_shape_create_polygon(w, s->player, &sd, &box);
  s->overlap_count = 0;
}

static void foot_sensor_step(demo_ctx_t *c) {
  foot_sensor_t *s = DEMO_STATE(foot_sensor_t, c);
  ek_phys2d_world_t *w = c->world;
  if (demo_key_down(c, 'A')) ek_phys2d_body_apply_force_to_center(w, s->player, (ek_vec2_t){ -50.0f, 0.0f }, true);
  if (demo_key_down(c, 'D')) ek_phys2d_body_apply_force_to_center(w, s->player, (ek_vec2_t){ 50.0f, 0.0f }, true);
  demo_world_step(c);

  ek_phys2d_sensor_events_t ev = ek_phys2d_world_sensor_events(w);
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    if (ev.begin_events[i].sensor_shape.v == s->sensor.v) s->overlap_count += 1;
  }
  for (u32 i = 0u; i < ev.end_count; ++i) {
    if (ev.end_events[i].sensor_shape.v == s->sensor.v) s->overlap_count -= 1;
  }
  demo_text(c, "count == {}", sp_fmt_int(s->overlap_count));

  ek_phys2d_shape_h visitors[32];
  u32 capacity = ek_phys2d_shape_get_sensor_capacity(w, s->sensor);
  u32 count = ek_phys2d_shape_get_sensor_data(w, s->sensor, visitors, capacity < 32u ? capacity : 32u);
  for (u32 i = 0u; i < count; ++i) {
    ek_phys2d_aabb_t box = ek_phys2d_shape_get_aabb(w, visitors[i]);
    ek_vec2_t center = { 0.5f * (box.lower.x + box.upper.x), 0.5f * (box.lower.y + box.upper.y) };
    demo_draw_point(c, center, 10.0f, 0xFFFFFFu);
  }
}

static const demo_def_t DEMO_FOOT_SENSOR = {
  .category = "Events",
  .name = "Foot Sensor",
  .help = "A: left, D: right. The sensor under the player counts the ground pieces it touches.",
  .keys = "AD",
  .state_size = sizeof(foot_sensor_t),
  .create = foot_sensor_create,
  .step = foot_sensor_step,
};
