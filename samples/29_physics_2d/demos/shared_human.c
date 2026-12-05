// A ragdoll: 11 capsule bones joined by revolute joints with limits, friction motors and springs (Box2D's shared
// human, used by several demos). Bones of one human share a negative group index so they never collide.

typedef enum {
  BONE_HIP,
  BONE_TORSO,
  BONE_HEAD,
  BONE_UPPER_LEFT_LEG,
  BONE_LOWER_LEFT_LEG,
  BONE_UPPER_RIGHT_LEG,
  BONE_LOWER_RIGHT_LEG,
  BONE_UPPER_LEFT_ARM,
  BONE_LOWER_LEFT_ARM,
  BONE_UPPER_RIGHT_ARM,
  BONE_LOWER_RIGHT_ARM,
  BONE_COUNT,
} human_bone_id_t;

typedef struct {
  ek_phys2d_body_h body;
  ek_phys2d_joint_h joint;
  f32 friction_scale;
  s32 parent;
} human_bone_t;

typedef struct {
  human_bone_t bones[BONE_COUNT];
  f32 friction_torque;
  f32 original_scale;
  f32 scale;
  bool is_spawned;
} human_t;

// Each bone as Box2D builds it, in its order; heights and sizes are multiples of the scale.
typedef struct {
  const c8 *name;
  s32 parent;
  f32 y, linear_damping, friction_scale;
  f32 c1, c2, radius; // capsule (vertical)
  f32 pivot_y, lower, upper; // joint (limits are multiples of pi)
  bool turned_frame;         // frame A turned a quarter of pi (the forearms)
  bool foot;
  u32 color;                 // 0: pants, 1: shirt, 2: skin
} human_bone_desc_t;

static const human_bone_desc_t HUMAN_BONES[BONE_COUNT] = {
  { "hip", -1, 0.95f, 0.0f, 1.0f, -0.02f, 0.02f, 0.095f, 0.0f, 0.0f, 0.0f, false, false, 0 },
  { "torso", BONE_HIP, 1.2f, 0.0f, 0.5f, -0.135f, 0.135f, 0.09f, 1.0f, -0.25f, 0.0f, false, false, 1 },
  { "head", BONE_TORSO, 1.475f, 0.1f, 0.25f, -0.038f, 0.039f, 0.075f, 1.4f, -0.3f, 0.1f, false, false, 2 },
  { "upper_left_leg", BONE_HIP, 0.775f, 0.0f, 1.0f, -0.125f, 0.125f, 0.06f, 0.9f, -0.05f, 0.4f, false, false, 0 },
  { "lower_left_leg", BONE_UPPER_LEFT_LEG, 0.475f, 0.0f, 0.5f, -0.155f, 0.125f, 0.045f, 0.625f, -0.5f, -0.02f, false, true, 0 },
  { "upper_right_leg", BONE_HIP, 0.775f, 0.0f, 1.0f, -0.125f, 0.125f, 0.06f, 0.9f, -0.05f, 0.4f, false, false, 0 },
  { "lower_right_leg", BONE_UPPER_RIGHT_LEG, 0.475f, 0.0f, 0.5f, -0.155f, 0.125f, 0.045f, 0.625f, -0.5f, -0.02f, false, true, 0 },
  { "upper_left_arm", BONE_TORSO, 1.225f, 0.0f, 0.5f, -0.125f, 0.125f, 0.035f, 1.35f, -0.1f, 0.8f, false, false, 1 },
  { "lower_left_arm", BONE_UPPER_LEFT_ARM, 0.975f, 0.1f, 0.1f, -0.125f, 0.125f, 0.03f, 1.1f, -0.2f, 0.3f, true, false, 2 },
  { "upper_right_arm", BONE_TORSO, 1.225f, 0.0f, 0.5f, -0.125f, 0.125f, 0.035f, 1.35f, -0.1f, 0.8f, false, false, 1 },
  { "lower_right_arm", BONE_UPPER_RIGHT_ARM, 0.975f, 0.1f, 0.1f, -0.125f, 0.125f, 0.03f, 1.1f, -0.2f, 0.3f, true, false, 2 },
};

static inline ek_color_t human_rgb(u32 rgb) { return ek_color_hex((rgb << 8) | 0xFFu); }

static void human_create(human_t *h, ek_phys2d_world_t *w, ek_vec2_t position, f32 scale, f32 friction_torque, f32 hertz,
                         f32 damping_ratio, s32 group_index, void *user_data, bool colorize) {
  EK_ASSERT(!h->is_spawned);
  for (u32 i = 0u; i < BONE_COUNT; ++i) {
    h->bones[i] = (human_bone_t){ .friction_scale = 1.0f, .parent = -1 };
  }
  h->original_scale = scale;
  h->scale = scale;
  h->friction_torque = friction_torque;

  ek_phys2d_shape_desc_t shape_desc = {
    .material.friction = 0.2f,
    .filter = { .category_bits = 2u, .mask_bits = 1u | 2u, .group_index = -group_index },
  };
  ek_phys2d_shape_desc_t foot_desc = shape_desc;
  foot_desc.material.friction = 0.05f;
  foot_desc.filter.mask_bits = 1u;
  if (colorize) foot_desc.material.custom_color = human_rgb(0x8B4513); // saddle brown

  f32 s = scale;
  f32 max_torque = friction_torque * s;
  static const u32 skin_colors[4] = { 0xFFDEAD, 0xFFFFE0, 0xCD853F, 0xD2B48C }; // navajo white, light yellow, peru, tan
  u32 colors[3] = { 0x1E90FF, 0x48D1CC, skin_colors[group_index % 4] }; // pants (dodger blue), shirt (turquoise)

  ek_vec2_t foot_points[4] = {
    { -0.03f * s, -0.185f * s },
    { 0.11f * s, -0.185f * s },
    { 0.11f * s, -0.16f * s },
    { -0.03f * s, -0.14f * s },
  };
  ek_phys2d_hull_t foot_hull = ek_phys2d_hull_compute(foot_points, 4u, DEMO_LINEAR_SLOP);
  ek_phys2d_polygon_t foot = ek_phys2d_poly_from_hull(&foot_hull, 0.015f * s);

  for (u32 i = 0u; i < BONE_COUNT; ++i) {
    const human_bone_desc_t *d = &HUMAN_BONES[i];
    human_bone_t *bone = &h->bones[i];
    bone->parent = d->parent;
    bone->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC,
      .position = { position.x + 0.0f, position.y + d->y * s },
      .sleep_threshold = 0.1f,
      .linear_damping = d->linear_damping,
      .name = d->name,
      .user_data = user_data,
    });
    bone->friction_scale = d->friction_scale;
    if (colorize) shape_desc.material.custom_color = human_rgb(colors[d->color]);
    ek_phys2d_capsule_t capsule = { { 0.0f, d->c1 * s }, { 0.0f, d->c2 * s }, d->radius * s };
    ek_phys2d_shape_create_capsule(w, bone->body, &shape_desc, &capsule);
    if (d->foot) ek_phys2d_shape_create_polygon(w, bone->body, &foot_desc, &foot);
    if (d->parent < 0) continue;

    ek_vec2_t pivot = { position.x + 0.0f, position.y + d->pivot_y * s };
    ek_phys2d_body_h parent = h->bones[d->parent].body;
    ek_phys2d_revolute_joint_desc_t jd = {
      .base = {
        .body_a = parent,
        .body_b = bone->body,
        .local_frame_a.p = ek_phys2d_body_local_point(w, parent, pivot),
        .local_frame_b.p = ek_phys2d_body_local_point(w, bone->body, pivot),
        .draw_scale = 0.05f,
      },
      .enable_limit = true,
      .lower_angle = d->lower * EK_PI,
      .upper_angle = d->upper * EK_PI,
      .enable_motor = true,
      .max_motor_torque = bone->friction_scale * max_torque,
      .enable_spring = hertz > 0.0f,
      .hertz = hertz,
      .damping_ratio = damping_ratio,
    };
    if (d->turned_frame) jd.base.local_frame_a.q = ek_phys2d_rot_make(0.25f * EK_PI);
    bone->joint = ek_phys2d_joint_create_revolute(w, &jd);
  }
  h->is_spawned = true;
}

static void human_destroy(human_t *h, ek_phys2d_world_t *w) {
  EK_ASSERT(h->is_spawned);
  for (u32 i = 0u; i < BONE_COUNT; ++i) {
    if (h->bones[i].joint.v == 0u) continue;
    ek_phys2d_joint_destroy(w, h->bones[i].joint, true);
    h->bones[i].joint = EK_PHYS2D_NULL_JOINT;
  }
  for (u32 i = 0u; i < BONE_COUNT; ++i) {
    if (h->bones[i].body.v == 0u) continue;
    ek_phys2d_body_destroy(w, h->bones[i].body);
    h->bones[i].body = EK_PHYS2D_NULL_BODY;
  }
  h->is_spawned = false;
}

static inline void human_set_velocity(human_t *h, ek_phys2d_world_t *w, ek_vec2_t velocity) {
  for (u32 i = 0u; i < BONE_COUNT; ++i) {
    if (h->bones[i].body.v != 0u) ek_phys2d_body_set_linear_velocity(w, h->bones[i].body, velocity);
  }
}

static inline void human_apply_random_angular_impulse(human_t *h, demo_ctx_t *c, f32 magnitude) {
  EK_ASSERT(h->is_spawned);
  f32 impulse = demo_random_float_range(c, -magnitude, magnitude);
  ek_phys2d_body_apply_angular_impulse(c->world, h->bones[BONE_TORSO].body, impulse, true);
}

static inline void human_set_joint_friction_torque(human_t *h, ek_phys2d_world_t *w, f32 torque) {
  EK_ASSERT(h->is_spawned);
  for (u32 i = 1u; i < BONE_COUNT; ++i) {
    ek_phys2d_revolute_enable_motor(w, h->bones[i].joint, torque != 0.0f);
    if (torque != 0.0f) ek_phys2d_revolute_set_max_motor_torque(w, h->bones[i].joint, h->scale * h->bones[i].friction_scale * torque);
  }
}

static inline void human_set_joint_spring_hertz(human_t *h, ek_phys2d_world_t *w, f32 hertz) {
  EK_ASSERT(h->is_spawned);
  for (u32 i = 1u; i < BONE_COUNT; ++i) {
    ek_phys2d_revolute_enable_spring(w, h->bones[i].joint, hertz != 0.0f);
    if (hertz != 0.0f) ek_phys2d_revolute_set_spring_hertz(w, h->bones[i].joint, hertz);
  }
}

static inline void human_set_joint_damping_ratio(human_t *h, ek_phys2d_world_t *w, f32 damping_ratio) {
  EK_ASSERT(h->is_spawned);
  for (u32 i = 1u; i < BONE_COUNT; ++i) ek_phys2d_revolute_set_spring_damping_ratio(w, h->bones[i].joint, damping_ratio);
}

static inline void human_enable_sensor_events(human_t *h, ek_phys2d_world_t *w, bool enable) {
  EK_ASSERT(h->is_spawned);
  ek_phys2d_shape_h shape;
  if (ek_phys2d_body_get_shapes(w, h->bones[BONE_TORSO].body, &shape, 1u) == 1u) ek_phys2d_shape_enable_sensor_events(w, shape, enable);
}

// Resizes the human about its hip: bodies, joint frames, shapes and friction (which goes with the scale cubed).
static inline void human_set_scale(human_t *h, ek_phys2d_world_t *w, f32 scale) {
  EK_ASSERT(h->is_spawned && 0.01f < scale && scale < 100.0f && 0.0f < h->scale);
  f32 ratio = scale / h->scale;
  f32 original_ratio = scale / h->original_scale;
  f32 friction_torque = (original_ratio * original_ratio * original_ratio) * h->friction_torque;
  ek_vec2_t origin = ek_phys2d_body_get_position(w, h->bones[0].body);
  for (u32 i = 0u; i < BONE_COUNT; ++i) {
    human_bone_t *bone = &h->bones[i];
    if (i > 0u) {
      ek_phys2d_transform_t xf = ek_phys2d_body_get_transform(w, bone->body);
      ek_vec2_t d = ek_vec2_sub(xf.p, origin);
      d = (ek_vec2_t){ ratio * d.x, ratio * d.y };
      ek_phys2d_body_set_transform(w, bone->body, ek_vec2_add(origin, d), xf.q);
      ek_phys2d_transform_t fa = ek_phys2d_joint_get_local_frame_a(w, bone->joint);
      ek_phys2d_transform_t fb = ek_phys2d_joint_get_local_frame_b(w, bone->joint);
      fa.p = (ek_vec2_t){ ratio * fa.p.x, ratio * fa.p.y };
      fb.p = (ek_vec2_t){ ratio * fb.p.x, ratio * fb.p.y };
      ek_phys2d_joint_set_local_frame_a(w, bone->joint, fa);
      ek_phys2d_joint_set_local_frame_b(w, bone->joint, fb);
      if (ek_phys2d_joint_get_type(w, bone->joint) == EK_PHYS2D_JOINT_REVOLUTE) {
        ek_phys2d_revolute_set_max_motor_torque(w, bone->joint, bone->friction_scale * friction_torque);
      }
    }
    ek_phys2d_shape_h shapes[2];
    u32 count = ek_phys2d_body_get_shapes(w, bone->body, shapes, 2u);
    for (u32 k = 0u; k < count; ++k) {
      ek_phys2d_shape_type_t type = ek_phys2d_shape_get_type(w, shapes[k]);
      if (type == EK_PHYS2D_SHAPE_CAPSULE) {
        ek_phys2d_capsule_t cap = ek_phys2d_shape_get_capsule(w, shapes[k]);
        cap.center1 = (ek_vec2_t){ ratio * cap.center1.x, ratio * cap.center1.y };
        cap.center2 = (ek_vec2_t){ ratio * cap.center2.x, ratio * cap.center2.y };
        cap.radius *= ratio;
        ek_phys2d_shape_set_capsule(w, shapes[k], &cap);
      } else if (type == EK_PHYS2D_SHAPE_POLYGON) {
        ek_phys2d_polygon_t poly = ek_phys2d_shape_get_polygon(w, shapes[k]);
        for (u32 p = 0u; p < poly.count; ++p) poly.vertices[p] = (ek_vec2_t){ ratio * poly.vertices[p].x, ratio * poly.vertices[p].y };
        poly.centroid = (ek_vec2_t){ ratio * poly.centroid.x, ratio * poly.centroid.y };
        poly.radius *= ratio;
        ek_phys2d_shape_set_polygon(w, shapes[k], &poly);
      }
    }
    ek_phys2d_body_update_mass(w, bone->body);
  }
  h->scale = scale;
}
