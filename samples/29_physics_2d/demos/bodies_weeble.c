// Bodies / Weeble: a capsule whose centre of mass sits below its middle, so it rights itself. Friction and
// restitution come from world callbacks; teleport it, or explode beneath it.
typedef struct {
  ek_phys2d_body_h weeble;
  ek_vec2_t explosion_position;
  f32 explosion_radius;
  f32 explosion_magnitude;
} weeble_t;

static f32 weeble_friction(f32 a, u32 ma, f32 b, u32 mb) { (void)a; (void)ma; (void)b; (void)mb; return 0.1f; }
static f32 weeble_restitution(f32 a, u32 ma, f32 b, u32 mb) { (void)a; (void)ma; (void)b; (void)mb; return 1.0f; }

static void weeble_create(demo_ctx_t *c) {
  weeble_t *s = DEMO_STATE(weeble_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 2.3f, 10.0f };
  c->camera_zoom = 25.0f * 0.5f;
  ek_phys2d_world_set_friction_mix(w, weeble_friction);
  ek_phys2d_world_set_restitution_mix(w, weeble_restitution);

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  s->weeble = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 3.0f }, .rotation = ek_phys2d_rot_make(0.25f * EK_PI) });
  ek_phys2d_shape_create_capsule(w, s->weeble, NULL, &(ek_phys2d_capsule_t){ { 0.0f, -1.0f }, { 0.0f, 1.0f }, 1.0f });
  f32 mass = ek_phys2d_body_get_mass(w, s->weeble);
  f32 inertia = ek_phys2d_body_get_inertia(w, s->weeble);
  f32 offset = 1.5f;
  // See: https://en.wikipedia.org/wiki/Parallel_axis_theorem
  inertia += mass * offset * offset;
  ek_phys2d_body_set_mass_data(w, s->weeble, (ek_phys2d_mass_data_t){ mass, { 0.0f, -offset }, inertia });

  s->explosion_position = (ek_vec2_t){ 0.0f, 0.0f };
  s->explosion_radius = 2.0f;
  s->explosion_magnitude = 8.0f;
}

static void weeble_changed(demo_ctx_t *c, u32 param) {
  weeble_t *s = DEMO_STATE(weeble_t, c);
  if (param == 0u) {
    ek_phys2d_body_set_transform(c->world, s->weeble, (ek_vec2_t){ 0.0f, 5.0f }, ek_phys2d_rot_make((f32)(0.95 * (f64)EK_PI)));
  } else if (param == 1u) {
    ek_phys2d_explosion_t ex = { .position = s->explosion_position, .radius = s->explosion_radius,
                             .falloff = 0.1f, .impulse_per_length = s->explosion_magnitude };
    ek_phys2d_world_explode(c->world, &ex);
  }
}

static void weeble_step(demo_ctx_t *c) {
  weeble_t *s = DEMO_STATE(weeble_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  demo_draw_circle(c, s->explosion_position, s->explosion_radius, 0xF0FFFF);
  // The velocity of a point on the body two ways: from its local point and from its world point
  ek_vec2_t local_point = { 0.0f, 2.0f };
  ek_vec2_t world_point = ek_phys2d_body_world_point(w, s->weeble, local_point);
  ek_vec2_t v1 = ek_phys2d_body_get_local_point_velocity(w, s->weeble, local_point);
  ek_vec2_t v2 = ek_phys2d_body_get_world_point_velocity(w, s->weeble, world_point);
  ek_vec2_t offset = { 0.05f, 0.0f };
  demo_draw_segment(c, world_point, ek_vec2_add(world_point, v1), 0xFF0000);
  demo_draw_segment(c, ek_vec2_add(world_point, offset), ek_vec2_add(ek_vec2_add(world_point, v2), offset), 0x008000);
}

static const demo_param_t WEEBLE_PARAMS[] = {
  DEMO_PARAM_BUTTON("Teleport"),
  DEMO_PARAM_BUTTON("Explode"),
  DEMO_PARAM_F32(weeble_t, explosion_magnitude, "Magnitude", -100.0f, 100.0f),
};

static const demo_def_t DEMO_WEEBLE = {
  .category = "Bodies",
  .name = "Weeble",
  .help = "A capsule with its centre of mass moved down: it always stands back up.",
  .state_size = sizeof(weeble_t),
  .create = weeble_create,
  .step = weeble_step,
  .changed = weeble_changed,
  .params = DEMO_PARAMS(WEEBLE_PARAMS),
};
