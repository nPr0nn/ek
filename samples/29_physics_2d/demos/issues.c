// Issues: configurations that stress the solver. Unstable Prismatic Joints (a light circle between two heavy ones on
// stiff prismatic springs: stable with a bigger middle circle or more sub-steps), Unstable Windmill (four boxes welded
// to a big circle without gravity: a lower constraint hertz steadies it), Bullet Thin Plate (Box3D issue 219: a small
// bullet into a 2.5 cm plate must stay on its side; a red point has crossed).

static void unstable_prismatic_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 1.75f };
  c->camera_zoom = 32.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -100.0f, 0.0f }, { 100.0f, 0.0f } });
  // A radius of 0.1 diverges (inf/nan)
  ek_phys2d_body_h center = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 3.0f } });
  ek_phys2d_shape_create_circle(w, center, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  ek_phys2d_prismatic_joint_desc_t jd = { .base = { .body_a = center }, .enable_spring = true, .hertz = 10.0f, .damping_ratio = 2.0f };
  for (s32 side = -1; side <= 1; side += 2) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 3.5f * (f32)side, 3.0f } });
    ek_phys2d_shape_create_circle(w, body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 2.0f });
    jd.base.body_b = body;
    jd.target_translation = 3.0f * (f32)side;
    ek_phys2d_joint_create_prismatic(w, &jd);
  }
}

static void unstable_windmill_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 1.75f };
  c->camera_zoom = 32.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -100.0f, -10.0f }, { 100.0f, -10.0f } });
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .zero_gravity_scale = true, .position = { 10.0f, 10.0f } };
  ek_phys2d_shape_desc_t sd = { .material.friction = 0.1f };
  ek_phys2d_body_h center = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, center, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 5.0f });
  // Rotors: a lower constraint hertz (30) would steady them
  const struct {
    ek_vec2_t position, half, frame_a, frame_b;
  } rotors[4] = {
    { { 10.0f, 0.0f }, { 4.0f, 5.0f }, { 0.0f, -5.0f }, { 0.0f, 5.0f } },
    { { 20.0f, 10.0f }, { 5.0f, 4.0f }, { 5.0f, 0.0f }, { -5.0f, 0.0f } },
    { { 10.0f, 20.0f }, { 4.0f, 5.0f }, { 0.0f, 5.0f }, { 0.0f, -5.0f } },
    { { 0.0f, 10.0f }, { 5.0f, 4.0f }, { -5.0f, 0.0f }, { 5.0f, 0.0f } },
  };
  for (u32 i = 0u; i < 4u; ++i) {
    bd.position = rotors[i].position;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(rotors[i].half.x, rotors[i].half.y);
    ek_phys2d_shape_create_polygon(w, body, &sd, &box);
    ek_phys2d_joint_create_weld(w, &(ek_phys2d_weld_joint_desc_t){
      .base = { .body_a = center, .body_b = body, .local_frame_a = { .p = rotors[i].frame_a }, .local_frame_b = { .p = rotors[i].frame_b } } });
  }
}

// ---------------------------------------------------------------------------
// Bullet Thin Plate: a soft contact removes only part of the approach speed in the first sub-step, which may carry
// the circle through. The left plate is a polygon, the right a chain loop.

#define THIN_PLATE_Y 1.0f
#define THIN_PLATE_HALF_THICKNESS 0.0125f
#define THIN_PLATE_HALF_LENGTH 5.0f
#define THIN_PLATE_DROP 2.0f
#define THIN_PLATE_FIRE_INTERVAL 60

typedef struct {
  ek_phys2d_body_h bullets[2];
  f32 plate_x[2];
  s32 shot_count[2], cross_count[2];
  bool crossed[2];
  s32 steps_since_fire;
  f32 fired_radius, radius, speed, lateral_speed;
  bool auto_fire;
} bullet_thin_plate_t;

static void bullet_thin_plate_fire(demo_ctx_t *c, bullet_thin_plate_t *s) {
  ek_phys2d_shape_desc_t sd = { .zero_friction = true };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .is_bullet = true, .disable_sleep = true, .linear_velocity = { s->lateral_speed, -s->speed } };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, s->radius };
  for (u32 i = 0u; i < 2u; ++i) {
    if (s->bullets[i].v != 0u) ek_phys2d_body_destroy(c->world, s->bullets[i]);
    bd.position = (ek_vec2_t){ s->plate_x[i] - THIN_PLATE_HALF_LENGTH + 1.0f, THIN_PLATE_Y + THIN_PLATE_DROP };
    s->bullets[i] = ek_phys2d_body_create(c->world, &bd);
    ek_phys2d_shape_create_circle(c->world, s->bullets[i], &sd, &circle);
    s->shot_count[i] += 1;
    s->crossed[i] = false;
  }
  s->fired_radius = s->radius;
  s->steps_since_fire = 0;
}

static void bullet_thin_plate_create(demo_ctx_t *c) {
  bullet_thin_plate_t *s = DEMO_STATE(bullet_thin_plate_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, THIN_PLATE_Y };
  c->camera_zoom = 8.0f;
  *s = (bullet_thin_plate_t){ .plate_x = { -6.0f, 6.0f }, .fired_radius = 0.01f, .radius = 0.01f, .speed = 300.0f, .lateral_speed = 30.0f, .auto_fire = true };
  ek_phys2d_body_h polygon_plate = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "polygon plate", .position = { s->plate_x[0], THIN_PLATE_Y } });
  // The top face at the body's origin
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(THIN_PLATE_HALF_LENGTH, THIN_PLATE_HALF_THICKNESS, (ek_vec2_t){ 0.0f, -THIN_PLATE_HALF_THICKNESS }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, polygon_plate, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &box);
  ek_phys2d_body_h chain_plate = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "chain plate", .position = { s->plate_x[1], THIN_PLATE_Y } });
  const f32 h = THIN_PLATE_HALF_LENGTH, t = 2.0f * THIN_PLATE_HALF_THICKNESS;
  ek_vec2_t points[4] = { { -h, -t }, { h, -t }, { h, 0.0f }, { -h, 0.0f } };
  ek_phys_material_t material = { .friction = 0.0f };
  ek_phys2d_chain_create(w, chain_plate, &(ek_phys2d_chain_desc_t){ .points = points, .count = 4u, .materials = &material, .material_count = 1u, .is_loop = true });
  bullet_thin_plate_fire(c, s);
}

enum { THIN_PLATE_P_RADIUS, THIN_PLATE_P_SPEED, THIN_PLATE_P_LATERAL, THIN_PLATE_P_AUTO, THIN_PLATE_P_FIRE, THIN_PLATE_P_CLEAR };

static void bullet_thin_plate_changed(demo_ctx_t *c, u32 param) {
  bullet_thin_plate_t *s = DEMO_STATE(bullet_thin_plate_t, c);
  if (param == THIN_PLATE_P_FIRE) bullet_thin_plate_fire(c, s);
  else if (param == THIN_PLATE_P_CLEAR) {
    for (u32 i = 0u; i < 2u; ++i) s->shot_count[i] = s->cross_count[i] = 0;
  } // the sliders apply at the next shot
}

static void bullet_thin_plate_step(demo_ctx_t *c) {
  bullet_thin_plate_t *s = DEMO_STATE(bullet_thin_plate_t, c);
  demo_world_step(c);
  if (c->time_step > 0.0f) {
    f32 plate_bottom = THIN_PLATE_Y - 2.0f * THIN_PLATE_HALF_THICKNESS;
    for (u32 i = 0u; i < 2u; ++i) {
      ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->bullets[i]);
      // A circle that slid off the far end falls past the plate legitimately
      f32 x = p.x - s->plate_x[i];
      if (!s->crossed[i] && x < THIN_PLATE_HALF_LENGTH && p.y + s->fired_radius < plate_bottom) {
        s->crossed[i] = true;
        s->cross_count[i] += 1;
      }
    }
    s->steps_since_fire += 1;
    if (s->auto_fire && s->steps_since_fire >= THIN_PLATE_FIRE_INTERVAL) bullet_thin_plate_fire(c, s);
  }
  const c8 *names[2] = { "polygon", "chain" };
  for (u32 i = 0u; i < 2u; ++i) {
    ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->bullets[i]);
    demo_draw_point(c, p, 10.0f, s->crossed[i] ? DEMO_COLOR_RED : DEMO_COLOR_LIME);
    demo_text(c, "{} plate: {}, crossed {} of {} shots", sp_fmt_cstr(names[i]), sp_fmt_cstr(s->crossed[i] ? "CROSSED" : "ok"),
              sp_fmt_int(s->cross_count[i]), sp_fmt_int(s->shot_count[i]));
  }
  f32 substep_time = 1.0f / (c->hertz * (f32)c->sub_steps);
  demo_text(c, "plate thickness {} m, travel per sub-step {} m", sp_fmt_str(demo_f(c, 2.0f * THIN_PLATE_HALF_THICKNESS, 3)),
            sp_fmt_str(demo_f(c, s->speed * substep_time, 3)));
}

static const demo_param_t BULLET_THIN_PLATE_PARAMS[] = {
  DEMO_PARAM_F32(bullet_thin_plate_t, radius, "Radius", 0.005f, 0.1f),
  DEMO_PARAM_F32(bullet_thin_plate_t, speed, "Speed", 10.0f, 1000.0f),
  DEMO_PARAM_F32(bullet_thin_plate_t, lateral_speed, "Lateral", 0.0f, 100.0f),
  DEMO_PARAM_BOOL(bullet_thin_plate_t, auto_fire, "Auto Fire"),
  DEMO_PARAM_BUTTON("Fire"),
  DEMO_PARAM_BUTTON("Clear Counts"),
};

static const demo_def_t DEMO_UNSTABLE_PRISMATIC = {
  .category = "Issues", .name = "Unstable Prismatic Joints", .help = "A light circle between heavy ones on stiff prismatic springs.",
  .create = unstable_prismatic_create,
};
static const demo_def_t DEMO_UNSTABLE_WINDMILL = {
  .category = "Issues", .name = "Unstable Windmill", .help = "Boxes welded to a big circle without gravity.", .create = unstable_windmill_create,
};
static const demo_def_t DEMO_BULLET_THIN_PLATE = {
  .category = "Issues", .name = "Bullet Thin Plate", .help = "Small bullets into thin plates (polygon left, chain right); red: crossed.",
  .state_size = sizeof(bullet_thin_plate_t), .params = DEMO_PARAMS(BULLET_THIN_PLATE_PARAMS), .create = bullet_thin_plate_create,
  .step = bullet_thin_plate_step, .changed = bullet_thin_plate_changed,
};
