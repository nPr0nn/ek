// Joints / Motion Lock Joint: motion lock joints hold a box to a point, to a horizontal line and to a vertical
// line; a 1 kg platform locked in place carries a 10 kg ball. L pushes the boxes.

#define MOTION_LOCK_COUNT 3

typedef struct {
  ek_phys2d_body_h bodies[MOTION_LOCK_COUNT];
  ek_phys2d_body_h circle;
} motion_lock_t;

static void motion_lock_create(demo_ctx_t *c) {
  motion_lock_t *s = DEMO_STATE(motion_lock_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 25.0f * 0.5f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 0.5f);
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .disable_sleep = true };

  static const struct { const c8 *name; bool x, y; } presets[MOTION_LOCK_COUNT] = {
    { "point", true, true },
    { "line x", false, true },
    { "line y", true, false },
  };
  for (u32 i = 0u; i < MOTION_LOCK_COUNT; ++i) {
    ek_vec2_t position = { -6.0f + 6.0f * (f32)i, 4.0f };
    bd.position = position;
    s->bodies[i] = ek_phys2d_body_create(w, &bd);
    ek_phys2d_body_set_name(w, s->bodies[i], presets[i].name);
    ek_phys2d_shape_create_polygon(w, s->bodies[i], NULL, &box);
    ek_phys2d_joint_create_motion_lock(w, &(ek_phys2d_motion_lock_joint_desc_t){
      .base = { .body_a = ground, .body_b = s->bodies[i],
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, position) },
                .collide_connected = true },
      .lock_linear_x = presets[i].x,
      .lock_linear_y = presets[i].y,
    });
  }

  {
    ek_vec2_t position = { 0.0f, 8.0f };
    bd.position = position;
    bd.fixed_rotation = true;
    ek_phys2d_body_h platform = ek_phys2d_body_create(w, &bd);
    ek_phys2d_body_set_name(w, platform, "platform");
    ek_phys2d_polygon_t plank = ek_phys2d_poly_box(2.0f, 0.05f);
    ek_phys2d_shape_create_polygon(w, platform, NULL, &plank);
    ek_phys2d_mass_data_t md = ek_phys2d_body_get_mass_data(w, platform);
    md.inertia = md.inertia / md.mass;
    md.mass = 1.0f;
    ek_phys2d_body_set_mass_data(w, platform, md);
    ek_phys2d_joint_create_motion_lock(w, &(ek_phys2d_motion_lock_joint_desc_t){
      .base = { .body_a = ground, .body_b = platform, .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, position) } },
      .lock_linear_x = true,
      .lock_linear_y = true,
    });

    bd.position = (ek_vec2_t){ 0.0f, 9.0f };
    bd.fixed_rotation = false;
    s->circle = ek_phys2d_body_create(w, &bd);
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    ek_phys2d_shape_create_circle(w, s->circle, NULL, &circle);
    md = ek_phys2d_body_get_mass_data(w, s->circle);
    md.inertia = 10.0f * md.inertia / md.mass;
    md.mass = 10.0f;
    ek_phys2d_body_set_mass_data(w, s->circle, md);
  }
}

static void motion_lock_step(demo_ctx_t *c) {
  motion_lock_t *s = DEMO_STATE(motion_lock_t, c);
  if (demo_key_down(c, 'L')) {
    for (u32 i = 0u; i < MOTION_LOCK_COUNT; ++i) {
      ek_phys2d_body_apply_linear_impulse_to_center(c->world, s->bodies[i], (ek_vec2_t){ 5.0f, 5.0f }, true);
      ek_phys2d_body_apply_angular_impulse(c->world, s->bodies[i], 2.0f, true);
    }
  }
  demo_world_step(c);
  demo_text(c, "Point, line x, line y. Press L to push.");
  demo_text(c, "10 kg circle on a 1 kg locked platform: gap = {} m", sp_fmt_str(demo_f(c, (ek_phys2d_body_get_position(c->world, s->circle).y - 8.55f), 3)));
}

static const demo_def_t DEMO_MOTION_LOCK = {
  .category = "Joints",
  .name = "Motion Lock Joint",
  .help = "Boxes locked to a point, a horizontal and a vertical line; a locked platform carries a heavy ball. L pushes.",
  .state_size = sizeof(motion_lock_t),
  .keys = "L",
  .create = motion_lock_create,
  .step = motion_lock_step,
};
