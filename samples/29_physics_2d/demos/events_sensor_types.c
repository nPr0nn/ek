// Events / Sensor Types: static, kinematic and dynamic sensors, and the bodies each one overlaps. Sensors detect
// only shapes with sensor events on, and rays pass through sensors.

enum { SENSOR_TYPES_GROUND = 1u, SENSOR_TYPES_SENSOR = 2u, SENSOR_TYPES_DEFAULT = 4u };

typedef struct {
  ek_phys2d_shape_h static_sensor, kinematic_sensor, dynamic_sensor;
  ek_phys2d_body_h kinematic_body;
} sensor_types_t;

static void sensor_types_create(demo_ctx_t *c) {
  sensor_types_t *s = DEMO_STATE(sensor_types_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 3.0f };
  c->camera_zoom = 4.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "ground" });
  ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = SENSOR_TYPES_GROUND, .mask_bits = SENSOR_TYPES_DEFAULT }, .enable_sensor_events = true };
  ek_phys2d_shape_create_segment(w, ground, &sd, &(ek_phys2d_segment_t){ { -6.0f, 0.0f }, { 6.0f, 0.0f } });
  ek_phys2d_shape_create_segment(w, ground, &sd, &(ek_phys2d_segment_t){ { -6.0f, 0.0f }, { -6.0f, 4.0f } });
  ek_phys2d_shape_create_segment(w, ground, &sd, &(ek_phys2d_segment_t){ { 6.0f, 0.0f }, { 6.0f, 4.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  // The sensors' masks are Box2D's default (everything)
  ek_phys2d_shape_desc_t sensor = { .filter = { .category_bits = SENSOR_TYPES_SENSOR, .mask_bits = ~0ull }, .is_sensor = true, .enable_sensor_events = true };
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "static sensor", .position = { -3.0f, 0.8f } });
  s->static_sensor = ek_phys2d_shape_create_polygon(w, body, &sensor, &box);

  s->kinematic_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .name = "kinematic sensor", .type = EK_PHYS_KINEMATIC, .linear_velocity = { 0.0f, 1.0f } });
  s->kinematic_sensor = ek_phys2d_shape_create_polygon(w, s->kinematic_body, &sensor, &box);

  body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "dynamic sensor", .type = EK_PHYS_DYNAMIC, .position = { 3.0f, 1.0f } });
  s->dynamic_sensor = ek_phys2d_shape_create_polygon(w, body, &sensor, &box);
  ek_phys2d_polygon_t inner = ek_phys2d_poly_box(0.8f, 0.8f);
  ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .filter = { .category_bits = SENSOR_TYPES_DEFAULT, .mask_bits = ~0ull } }, &inner);

  body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "ball_01", .position = { -5.0f, 1.0f }, .type = EK_PHYS_DYNAMIC });
  ek_phys2d_shape_create_circle(w, body, &(ek_phys2d_shape_desc_t){
    .filter = { .category_bits = SENSOR_TYPES_DEFAULT, .mask_bits = SENSOR_TYPES_GROUND | SENSOR_TYPES_DEFAULT | SENSOR_TYPES_SENSOR },
    .enable_sensor_events = true }, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
}

static void sensor_types_print_overlaps(demo_ctx_t *c, ek_phys2d_shape_h sensor, const c8 *prefix) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_shape_h visitors[32];
  u32 capacity = ek_phys2d_shape_get_sensor_capacity(w, sensor);
  u32 count = ek_phys2d_shape_get_sensor_data(w, sensor, visitors, capacity < 32u ? capacity : 32u);
  c8 line[256];
  u32 len = 0u;
  for (const c8 *p = prefix; *p && len < 200u; ++p) line[len++] = *p;
  line[len++] = ':';
  line[len++] = ' ';
  for (u32 i = 0u; i < count; ++i) {
    if (!ek_phys2d_shape_valid(w, visitors[i])) continue;
    const c8 *name = ek_phys2d_body_get_name(w, ek_phys2d_shape_get_body(w, visitors[i]));
    if (name == NULL) continue;
    for (const c8 *p = name; *p && len < 250u; ++p) line[len++] = *p;
    if (len < 252u) { line[len++] = ','; line[len++] = ' '; }
  }
  line[len] = 0;
  demo_text(c, "{}", sp_fmt_cstr(line));
}

static void sensor_types_step(demo_ctx_t *c) {
  sensor_types_t *s = DEMO_STATE(sensor_types_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_vec2_t position = ek_phys2d_body_get_position(w, s->kinematic_body);
  if (position.y < 0.0f) ek_phys2d_body_set_linear_velocity(w, s->kinematic_body, (ek_vec2_t){ 0.0f, 1.0f });
  else if (position.y > 3.0f) ek_phys2d_body_set_linear_velocity(w, s->kinematic_body, (ek_vec2_t){ 0.0f, -1.0f });
  demo_world_step(c);

  sensor_types_print_overlaps(c, s->static_sensor, "static");
  sensor_types_print_overlaps(c, s->kinematic_sensor, "kinematic");
  sensor_types_print_overlaps(c, s->dynamic_sensor, "dynamic");

  ek_vec2_t origin = { 5.0f, 1.0f }, translation = { -10.0f, 0.0f };
  ek_phys2d_ray_result_t r = ek_phys2d_world_cast_ray_closest(w, origin, translation, ek_phys_query_filter_default());
  demo_draw_segment(c, origin, ek_vec2_add(origin, translation), 0x696969u);
  if (r.hit) demo_draw_point(c, r.point, 10.0f, 0x00FFFFu);
}

static const demo_def_t DEMO_SENSOR_TYPES = {
  .category = "Events",
  .name = "Sensor Types",
  .help = "Static, kinematic and dynamic sensors list the bodies they overlap.",
  .state_size = sizeof(sensor_types_t),
  .create = sensor_types_create,
  .step = sensor_types_step,
};
