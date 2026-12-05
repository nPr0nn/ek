// Robustness: High Mass Ratio 1 to 3 (heavy bodies on light ones), Overlap Recovery (a pyramid built overlapping,
// pushed apart by the contact tuning), Tiny Pyramid (5 cm squares), Cart (high gravity and mass ratio with tuned
// contacts and joints at 12 sub-steps), Multiple Prismatic (a stack of prismatic joints, pulled hard by the mouse).

static ek_phys2d_body_h robustness_ground_box(demo_ctx_t *c, f32 half_width) {
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(half_width, 1.0f, (ek_vec2_t){ 0.0f, -1.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &box);
  return ground;
}

// Three pyramids, each topped by a box 100, 200 and 300 times denser.
static void high_mass_ratio1_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 3.0f, 14.0f };
  c->camera_zoom = 25.0f;
  const f32 extent = 1.0f;
  robustness_ground_box(c, 50.0f);
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(extent, extent);
  for (s32 j = 0; j < 3; ++j) {
    s32 count = 10;
    f32 offset = -20.0f * extent + 2.0f * ((f32)count + 1.0f) * extent * (f32)j;
    f32 y = extent;
    while (count > 0) {
      for (s32 i = 0; i < count; ++i) {
        f32 coeff = (f32)i - 0.5f * (f32)count;
        f32 yy = count == 1 ? y + 2.0f : y;
        ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
          .type = EK_PHYS_DYNAMIC, .position = { 2.0f * coeff * extent + offset, yy } });
        ek_phys2d_shape_create_polygon(c->world, body, &(ek_phys2d_shape_desc_t){ .density = count == 1 ? ((f32)j + 1.0f) * 100.0f : 1.0f }, &box);
      }
      --count;
      y += 2.0f * extent;
    }
  }
}

// A big box on two small boxes (2) or triangles (3).
static void high_mass_ratio_create_pro(demo_ctx_t *c, bool triangles) {
  c->camera_center = (ek_vec2_t){ 0.0f, 16.5f };
  c->camera_zoom = 25.0f;
  const f32 extent = 1.0f;
  robustness_ground_box(c, 50.0f);
  ek_phys2d_polygon_t small_shape;
  if (triangles) {
    ek_vec2_t points[3] = { { -0.5f * extent, 0.0f }, { 0.5f * extent, 0.0f }, { 0.0f, 1.0f * extent } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 3u, DEMO_LINEAR_SLOP);
    small_shape = ek_phys2d_poly_from_hull(&hull, 0.0f);
  } else {
    small_shape = ek_phys2d_poly_box(0.5f * extent, 0.5f * extent);
  }
  ek_phys2d_polygon_t big_box = ek_phys2d_poly_box(10.0f * extent, 10.0f * extent);
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { -9.0f * extent, 0.5f * extent } };
  ek_phys2d_shape_create_polygon(c->world, ek_phys2d_body_create(c->world, &bd), NULL, &small_shape);
  bd.position = (ek_vec2_t){ 9.0f * extent, 0.5f * extent };
  ek_phys2d_shape_create_polygon(c->world, ek_phys2d_body_create(c->world, &bd), NULL, &small_shape);
  bd.position = (ek_vec2_t){ 0.0f, (10.0f + (triangles ? 4.0f : 16.0f)) * extent };
  ek_phys2d_shape_create_polygon(c->world, ek_phys2d_body_create(c->world, &bd), NULL, &big_box);
}
static void high_mass_ratio2_create(demo_ctx_t *c) { high_mass_ratio_create_pro(c, false); }
static void high_mass_ratio3_create(demo_ctx_t *c) { high_mass_ratio_create_pro(c, true); }

// ---------------------------------------------------------------------------

#define OVERLAP_RECOVERY_MAX_BASE 10

typedef struct {
  ek_phys2d_body_h bodies[OVERLAP_RECOVERY_MAX_BASE * (OVERLAP_RECOVERY_MAX_BASE + 1) / 2];
  u32 body_count;
  s32 base_count;
  f32 overlap, extent, speed, hertz, damping_ratio;
} overlap_recovery_t;

static void overlap_recovery_scene(demo_ctx_t *c, overlap_recovery_t *s) {
  for (u32 i = 0u; i < s->body_count; ++i) ek_phys2d_body_destroy(c->world, s->bodies[i]);
  ek_phys2d_world_set_contact_tuning(c->world, s->hertz, s->damping_ratio, s->speed);
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(s->extent, s->extent);
  ek_phys2d_shape_desc_t sd = { .density = 1.0f };
  s->body_count = (u32)(s->base_count * (s->base_count + 1) / 2);
  u32 index = 0u;
  f32 fraction = 1.0f - s->overlap;
  f32 y = s->extent;
  for (s32 i = 0; i < s->base_count; ++i) {
    f32 x = fraction * s->extent * (f32)(i - s->base_count);
    for (s32 j = i; j < s->base_count; ++j) {
      ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(c->world, body, &sd, &box);
      s->bodies[index++] = body;
      x += 2.0f * fraction * s->extent;
    }
    y += 2.0f * fraction * s->extent;
  }
  EK_ASSERT(index == s->body_count);
}

static void overlap_recovery_create(demo_ctx_t *c) {
  overlap_recovery_t *s = DEMO_STATE(overlap_recovery_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 2.5f };
  c->camera_zoom = 3.75f;
  s->body_count = 0u;
  s->base_count = 4;
  s->overlap = 0.25f;
  s->extent = 0.5f;
  s->speed = 3.0f;
  s->hertz = 30.0f;
  s->damping_ratio = 10.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });
  overlap_recovery_scene(c, s);
}

static void overlap_recovery_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  overlap_recovery_scene(c, DEMO_STATE(overlap_recovery_t, c));
}

static const demo_param_t OVERLAP_RECOVERY_PARAMS[] = {
  DEMO_PARAM_F32(overlap_recovery_t, extent, "Extent", 0.1f, 1.0f),
  DEMO_PARAM_S32(overlap_recovery_t, base_count, "Base Count", 1.0f, (f32)OVERLAP_RECOVERY_MAX_BASE),
  DEMO_PARAM_F32(overlap_recovery_t, overlap, "Overlap", 0.0f, 1.0f),
  DEMO_PARAM_F32(overlap_recovery_t, speed, "Speed", 0.0f, 10.0f),
  DEMO_PARAM_F32(overlap_recovery_t, hertz, "Hertz", 0.0f, 240.0f),
  DEMO_PARAM_F32(overlap_recovery_t, damping_ratio, "Damping Ratio", 0.0f, 20.0f),
  DEMO_PARAM_BUTTON("Reset Scene"),
};

// ---------------------------------------------------------------------------
// Tiny Pyramid: 5 cm squares. Hard for any engine (rotation), and for this one too: the AABB margin and linear slop
// are close to the shape's size, so there are many pairs and some overlap.

typedef struct {
  f32 extent;
} tiny_pyramid_t;

static void tiny_pyramid_create(demo_ctx_t *c) {
  tiny_pyramid_t *s = DEMO_STATE(tiny_pyramid_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 0.8f };
  c->camera_zoom = 1.0f;
  robustness_ground_box(c, 5.0f);
  s->extent = 0.025f;
  const s32 base_count = 30;
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(s->extent);
  for (s32 i = 0; i < base_count; ++i) {
    f32 y = (2.0f * (f32)i + 1.0f) * s->extent;
    for (s32 j = i; j < base_count; ++j) {
      f32 x = ((f32)i + 1.0f) * s->extent + 2.0f * (f32)(j - i) * s->extent - (f32)base_count * s->extent;
      ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(c->world, body, NULL, &box);
    }
  }
}

static void tiny_pyramid_step(demo_ctx_t *c) {
  demo_text(c, "{}cm squares", sp_fmt_str(demo_f(c, 200.0f * DEMO_STATE(tiny_pyramid_t, c)->extent, 1)));
  demo_world_step(c);
}

// ---------------------------------------------------------------------------
// Cart: high gravity and a high mass ratio; contact and joint stiffness tuned for 12 sub-steps (still some bounce).

typedef struct {
  ek_phys2d_body_h chassis, wheel1, wheel2;
  ek_phys2d_joint_h joint1, joint2;
  f32 contact_hertz, contact_damping_ratio, contact_speed;
  f32 constraint_hertz, constraint_damping_ratio;
} cart_t;

static void cart_scene(demo_ctx_t *c, cart_t *s) {
  ek_phys2d_world_t *w = c->world;
  if (s->chassis.v != 0u) ek_phys2d_body_destroy(w, s->chassis);
  if (s->wheel1.v != 0u) ek_phys2d_body_destroy(w, s->wheel1);
  if (s->wheel2.v != 0u) ek_phys2d_body_destroy(w, s->wheel2);
  const f32 y_base = 2.0f;
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { 0.0f, y_base } };
  s->chassis = ek_phys2d_body_create(w, &bd);
  ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(1.0f, 0.25f, (ek_vec2_t){ 0.0f, 0.25f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, s->chassis, &(ek_phys2d_shape_desc_t){ .density = 1000.0f }, &box);
  ek_phys2d_shape_desc_t sd = { .material.rolling_resistance = 0.02f, .density = 50.0f };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.1f };
  bd.position = (ek_vec2_t){ -0.9f, y_base - 0.15f };
  s->wheel1 = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, s->wheel1, &sd, &circle);
  bd.position = (ek_vec2_t){ 0.9f, y_base - 0.15f };
  s->wheel2 = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, s->wheel2, &sd, &circle);
  ek_phys2d_revolute_joint_desc_t jd = { .base = { .constraint_hertz = 120.0f, .body_a = s->chassis, .body_b = s->wheel1 } };
  jd.base.local_frame_a.p = (ek_vec2_t){ -0.9f, -0.15f };
  s->joint1 = ek_phys2d_joint_create_revolute(w, &jd);
  ek_phys2d_joint_set_constraint_tuning(w, s->joint1, s->constraint_hertz, s->constraint_damping_ratio);
  jd.base.body_b = s->wheel2;
  jd.base.local_frame_a.p = (ek_vec2_t){ 0.9f, -0.15f };
  s->joint2 = ek_phys2d_joint_create_revolute(w, &jd);
  ek_phys2d_joint_set_constraint_tuning(w, s->joint2, s->constraint_hertz, s->constraint_damping_ratio);
}

static void cart_create(demo_ctx_t *c) {
  cart_t *s = DEMO_STATE(cart_t, c);
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 1.0f };
    c->camera_zoom = 1.5f;
    c->sub_steps = 12;
  }
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t ground_box = ek_phys2d_poly_box(20.0f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, NULL, &ground_box);
  ek_phys2d_world_set_gravity(c->world, (ek_vec2_t){ 0.0f, -22.0f });
  s->contact_hertz = 240.0f;
  s->contact_damping_ratio = 10.0f;
  s->contact_speed = 0.5f;
  ek_phys2d_world_set_contact_tuning(c->world, s->contact_hertz, s->contact_damping_ratio, s->contact_speed);
  s->constraint_hertz = 240.0f;
  s->constraint_damping_ratio = 0.0f;
  cart_scene(c, s);
}

enum { CART_P_CONTACT_HERTZ, CART_P_CONTACT_DAMPING, CART_P_CONTACT_SPEED, CART_P_JOINT_HERTZ, CART_P_JOINT_DAMPING, CART_P_RESET };

static void cart_changed(demo_ctx_t *c, u32 param) {
  cart_t *s = DEMO_STATE(cart_t, c);
  if (param <= CART_P_CONTACT_SPEED) {
    ek_phys2d_world_set_contact_tuning(c->world, s->contact_hertz, s->contact_damping_ratio, s->contact_speed);
  } else {
    ek_phys2d_joint_set_constraint_tuning(c->world, s->joint1, s->constraint_hertz, s->constraint_damping_ratio);
    ek_phys2d_joint_set_constraint_tuning(c->world, s->joint2, s->constraint_hertz, s->constraint_damping_ratio);
  }
  cart_scene(c, s);
}

static const demo_param_t CART_PARAMS[] = {
  DEMO_PARAM_F32(cart_t, contact_hertz, "Hertz##contact", 0.0f, 240.0f),
  DEMO_PARAM_F32(cart_t, contact_damping_ratio, "Damping Ratio##contact", 0.0f, 100.0f),
  DEMO_PARAM_F32(cart_t, contact_speed, "Speed", 0.0f, 5.0f),
  DEMO_PARAM_F32(cart_t, constraint_hertz, "Hertz##joint", 0.0f, 240.0f),
  DEMO_PARAM_F32(cart_t, constraint_damping_ratio, "Damping Ratio##joint", 0.0f, 20.0f),
  DEMO_PARAM_BUTTON("Reset Scene"),
};

// ---------------------------------------------------------------------------
// Multiple Prismatic: six boxes stacked on prismatic joints, stable when distorted (the mouse pulls 1000 times
// harder).

#define MULTIPLE_PRISMATIC_COUNT 6

typedef struct {
  ek_phys2d_joint_h joints[MULTIPLE_PRISMATIC_COUNT];
  f32 hertz, damping_ratio;
} multiple_prismatic_t;

static void multiple_prismatic_create(demo_ctx_t *c) {
  multiple_prismatic_t *s = DEMO_STATE(multiple_prismatic_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.5f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_prismatic_joint_desc_t jd = {
    .base = { .body_a = ground, .local_frame_b = { .p = { 0.0f, -0.6f } }, .draw_scale = 1.0f },
    .lower_translation = -6.0f,
    .upper_translation = 6.0f,
    .enable_limit = true,
  };
  s->hertz = 60.0f; // the joint defaults
  s->damping_ratio = 2.0f;
  for (u32 i = 0u; i < MULTIPLE_PRISMATIC_COUNT; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.6f + 1.2f * (f32)i } });
    ek_phys2d_shape_create_polygon(c->world, body, NULL, &box);
    jd.base.body_b = body;
    s->joints[i] = ek_phys2d_joint_create_prismatic(c->world, &jd);
    jd.base.body_a = body;
    jd.base.local_frame_a.p = (ek_vec2_t){ 0.0f, 0.6f };
  }
  c->mouse_force_scale = 100000.0f;
}

static void multiple_prismatic_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  multiple_prismatic_t *s = DEMO_STATE(multiple_prismatic_t, c);
  for (u32 i = 0u; i < MULTIPLE_PRISMATIC_COUNT; ++i) ek_phys2d_joint_set_constraint_tuning(c->world, s->joints[i], s->hertz, s->damping_ratio);
}

static const demo_param_t MULTIPLE_PRISMATIC_PARAMS[] = {
  DEMO_PARAM_F32(multiple_prismatic_t, hertz, "Hertz##contact", 0.0f, 480.0f),
  DEMO_PARAM_F32(multiple_prismatic_t, damping_ratio, "Damping Ratio##contact", 0.0f, 100.0f),
};

// ---------------------------------------------------------------------------

static const demo_def_t DEMO_HIGH_MASS_RATIO1 = {
  .category = "Robustness", .name = "HighMassRatio1", .help = "Pyramids topped by boxes 100, 200 and 300 times denser.", .create = high_mass_ratio1_create,
};
static const demo_def_t DEMO_HIGH_MASS_RATIO2 = {
  .category = "Robustness", .name = "HighMassRatio2", .help = "A big box on two small boxes.", .create = high_mass_ratio2_create,
};
static const demo_def_t DEMO_HIGH_MASS_RATIO3 = {
  .category = "Robustness", .name = "HighMassRatio3", .help = "A big box on two small triangles.", .create = high_mass_ratio3_create,
};
static const demo_def_t DEMO_OVERLAP_RECOVERY = {
  .category = "Robustness", .name = "Overlap Recovery", .help = "A pyramid built overlapping, pushed apart at the contact push speed.",
  .state_size = sizeof(overlap_recovery_t), .params = DEMO_PARAMS(OVERLAP_RECOVERY_PARAMS), .create = overlap_recovery_create,
  .changed = overlap_recovery_changed,
};
static const demo_def_t DEMO_TINY_PYRAMID = {
  .category = "Robustness", .name = "Tiny Pyramid", .help = "A pyramid of 5 cm squares.",
  .state_size = sizeof(tiny_pyramid_t), .create = tiny_pyramid_create, .step = tiny_pyramid_step,
};
static const demo_def_t DEMO_CART = {
  .category = "Robustness", .name = "Cart", .help = "High gravity and mass ratio, tuned contacts and joints at 12 sub-steps.",
  .state_size = sizeof(cart_t), .params = DEMO_PARAMS(CART_PARAMS), .create = cart_create, .changed = cart_changed,
};
static const demo_def_t DEMO_MULTIPLE_PRISMATIC = {
  .category = "Robustness", .name = "Multiple Prismatic", .help = "Stacked prismatic joints stay stable when the mouse distorts them.",
  .state_size = sizeof(multiple_prismatic_t), .params = DEMO_PARAMS(MULTIPLE_PRISMATIC_PARAMS), .create = multiple_prismatic_create,
  .changed = multiple_prismatic_changed,
};
