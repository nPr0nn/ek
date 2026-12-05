// Joints / Desk Lamp: a balanced-arm desk lamp: a parallelogram of links on revolute joints with friction, held up
// by two springs (distance joints), and a sprung shade.

typedef struct {
  ek_phys2d_joint_h spring_joints[2];
  ek_phys2d_joint_h post_joint, elbow_joint, head_joint;
  ek_phys2d_body_h top_link;
  f32 arm_spring_hertz, head_spring_hertz;
  f32 spring_damping, lower_friction, elbow_friction, head_angle;
} desk_lamp_t;

static void desk_lamp_create(demo_ctx_t *c) {
  desk_lamp_t *s = DEMO_STATE(desk_lamp_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.2f, 1.42f };
  c->camera_zoom = 1.6f;
  c->sub_steps = 8;

  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });
  }

  f32 scale = 5.0f;
  f32 base_half_width = 0.070f * scale;
  f32 base_half_height = 0.018f * scale;
  f32 post_half_width = 0.008f * scale;
  f32 pivot_height = 0.185f * scale;
  f32 spring_anchor_height = 0.095f * scale;
  f32 top_link_length = 0.296f * scale;
  f32 silver_foot = 0.024f * scale;
  f32 top_lever_length = 0.019f * scale;
  f32 lower_lever_length = 0.028f * scale;
  f32 upper_arm_length = 0.324f * scale;
  f32 tube_radius = 0.0036f * scale;
  f32 shade_length = 0.161f * scale;
  f32 shade_neck_radius = 0.020f * scale;
  f32 shade_mouth_radius = 0.061f * scale;
  ek_vec2_t silver_span = { 0.0212f * scale, 0.0109f * scale };
  f32 silver_length = ek_sqrtf(ek_phys2d_len_sq(silver_span));
  f32 top_link_angle = -0.878f;
  f32 upper_arm_angle = 1.192f;
  f32 shade_tilt = -0.41f;

  s->arm_spring_hertz = 5.0f;
  s->head_spring_hertz = 5.0f;
  s->spring_damping = 4.0f;
  s->lower_friction = 100.0f;
  s->elbow_friction = 100.0f;
  s->head_angle = 0.0f;

  ek_phys2d_rot_t top_rotation = ek_phys2d_rot_make(top_link_angle);
  ek_phys2d_rot_t upper_rotation = ek_phys2d_rot_make(upper_arm_angle);
  ek_vec2_t top_axis = { -top_rotation.s, top_rotation.c }; // the rotation's y axis
  ek_vec2_t silver_world = ek_phys2d_rot_vec(top_rotation, silver_span);

  ek_vec2_t post_pivot = { 0.0f, pivot_height };
  ek_vec2_t upper_pin = ek_vec2_add(post_pivot, ek_vec2_scale(top_axis, top_link_length));
  ek_vec2_t silver_base = ek_vec2_add(post_pivot, ek_vec2_scale(top_axis, silver_foot));
  ek_vec2_t lower_foot = ek_vec2_add(silver_base, silver_world);
  ek_vec2_t lower_pin = ek_vec2_add(upper_pin, silver_world);
  f32 lower_link_length = top_link_length - silver_foot;
  ek_vec2_t silver_dir = ek_phys2d_normalize(silver_world);
  ek_phys2d_rot_t silver_rotation = { silver_dir.y, -silver_dir.x }; // its right perpendicular as a rotation
  ek_vec2_t head_pivot = ek_vec2_add(upper_pin, ek_vec2_scale((ek_vec2_t){ -upper_rotation.s, upper_rotation.c }, upper_arm_length));

  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  ek_phys2d_shape_desc_t sd = { 0 };

  ek_phys2d_body_h base;
  {
    bd.type = EK_PHYS_STATIC;
    bd.position = (ek_vec2_t){ 0.0f, 0.0f };
    bd.rotation = EK_PHYS2D_ROT_IDENTITY;
    base = ek_phys2d_body_create(w, &bd);
    ek_phys2d_polygon_t plinth = ek_phys2d_poly_offset_box(base_half_width, base_half_height, (ek_vec2_t){ 0.0f, base_half_height }, EK_PHYS2D_ROT_IDENTITY);
    f32 post_half_height = 0.5f * (pivot_height - 2.0f * base_half_height);
    ek_phys2d_polygon_t post = ek_phys2d_poly_offset_box(post_half_width, post_half_height, (ek_vec2_t){ 0.0f, pivot_height - post_half_height }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, base, &sd, &plinth);
    ek_phys2d_shape_create_polygon(w, base, &sd, &post);
  }

  bd.type = EK_PHYS_DYNAMIC;
  sd.density = 20.0f;

  {
    bd.position = post_pivot;
    bd.rotation = top_rotation;
    s->top_link = ek_phys2d_body_create(w, &bd);
    ek_phys2d_capsule_t capsule = { { 0.0f, -top_lever_length }, { 0.0f, top_link_length }, tube_radius };
    ek_phys2d_shape_create_capsule(w, s->top_link, &sd, &capsule);
  }

  ek_phys2d_body_h lower_link;
  {
    bd.position = lower_foot;
    bd.rotation = top_rotation;
    lower_link = ek_phys2d_body_create(w, &bd);
    ek_phys2d_capsule_t capsule = { { 0.0f, -lower_lever_length }, { 0.0f, lower_link_length }, tube_radius };
    ek_phys2d_shape_create_capsule(w, lower_link, &sd, &capsule);
  }

  ek_phys2d_body_h silver;
  {
    bd.position = silver_base;
    bd.rotation = silver_rotation;
    silver = ek_phys2d_body_create(w, &bd);
    ek_phys2d_capsule_t capsule = { { 0.0f, 0.0f }, { 0.0f, silver_length }, 1.4f * tube_radius };
    sd.material.custom_color = ek_color_hex(0xC0C0C0FFu);
    ek_phys2d_shape_create_capsule(w, silver, &sd, &capsule);
    sd.material.custom_color = (ek_color_t){ 0 };
  }

  ek_phys2d_body_h upper_arm;
  {
    bd.position = upper_pin;
    bd.rotation = upper_rotation;
    upper_arm = ek_phys2d_body_create(w, &bd);
    ek_phys2d_capsule_t capsule = { { 0.0f, 0.0f }, { 0.0f, upper_arm_length }, 0.8f * tube_radius };
    ek_phys2d_shape_create_capsule(w, upper_arm, &sd, &capsule);
    ek_phys2d_capsule_t bracket = { { 0.0f, 0.0f }, ek_phys2d_body_local_point(w, upper_arm, lower_pin), tube_radius };
    ek_phys2d_shape_create_capsule(w, upper_arm, &sd, &bracket);
  }

  ek_phys2d_revolute_joint_desc_t pin = {
    .base = { .draw_scale = 0.03f * scale, .constraint_hertz = 240.0f, .constraint_damping_ratio = 2.0f },
  };

  pin.base.body_a = base;
  pin.base.body_b = s->top_link;
  pin.base.local_frame_a.p = ek_phys2d_body_local_point(w, base, post_pivot);
  pin.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
  pin.enable_motor = true;
  pin.max_motor_torque = s->lower_friction;
  s->post_joint = ek_phys2d_joint_create_revolute(w, &pin);

  pin.enable_motor = false;
  pin.base.body_a = s->top_link;
  pin.base.body_b = silver;
  pin.base.local_frame_a.p = (ek_vec2_t){ 0.0f, silver_foot };
  pin.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
  ek_phys2d_joint_create_revolute(w, &pin);

  pin.base.body_a = silver;
  pin.base.body_b = lower_link;
  pin.base.local_frame_a.p = (ek_vec2_t){ 0.0f, silver_length };
  pin.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
  ek_phys2d_joint_create_revolute(w, &pin);

  pin.base.body_a = lower_link;
  pin.base.body_b = upper_arm;
  pin.base.local_frame_a.p = (ek_vec2_t){ 0.0f, lower_link_length };
  pin.base.local_frame_b.p = ek_phys2d_body_local_point(w, upper_arm, lower_pin);
  ek_phys2d_joint_create_revolute(w, &pin);

  pin.base.body_a = s->top_link;
  pin.base.body_b = upper_arm;
  pin.base.local_frame_a.p = (ek_vec2_t){ 0.0f, top_link_length };
  pin.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
  pin.enable_motor = true;
  pin.max_motor_torque = s->elbow_friction;
  s->elbow_joint = ek_phys2d_joint_create_revolute(w, &pin);

  {
    ek_phys2d_distance_joint_desc_t spring = {
      .base = { .draw_scale = 0.03f * scale },
      .enable_spring = true,
      .damping_ratio = s->spring_damping,
      .length = 0.01f,
    };
    ek_vec2_t spring_base = { 0.0f, spring_anchor_height };
    ek_phys2d_body_h levers[2] = { s->top_link, lower_link };
    f32 lever_lengths[2] = { top_lever_length, lower_lever_length };
    f32 hertz[2] = { s->arm_spring_hertz, s->head_spring_hertz };
    for (u32 k = 0u; k < 2u; ++k) {
      spring.base.body_a = base;
      spring.base.body_b = levers[k];
      spring.base.local_frame_a.p = ek_phys2d_body_local_point(w, base, spring_base);
      spring.base.local_frame_b.p = (ek_vec2_t){ 0.0f, -lever_lengths[k] };
      spring.hertz = hertz[k];
      s->spring_joints[k] = ek_phys2d_joint_create_distance(w, &spring);
    }
  }

  {
    bd.position = head_pivot;
    bd.rotation = ek_phys2d_rot_make(shade_tilt);
    ek_phys2d_body_h head = ek_phys2d_body_create(w, &bd);
    f32 neck = 0.45f * shade_length;
    f32 mouth = neck - shade_length;
    ek_vec2_t points[4] = {
      { -shade_neck_radius, neck }, { shade_neck_radius, neck }, { shade_mouth_radius, mouth }, { -shade_mouth_radius, mouth },
    };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 4u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t shade = ek_phys2d_poly_from_hull(&hull, 0.01f * scale);
    sd.density = 1.0f;
    ek_phys2d_shape_create_polygon(w, head, &sd, &shade);

    pin.base.body_a = upper_arm;
    pin.base.body_b = head;
    pin.base.local_frame_a.p = (ek_vec2_t){ 0.0f, upper_arm_length };
    pin.base.local_frame_a.q = ek_phys2d_rot_inv_mul(upper_rotation, ek_phys2d_rot_make(shade_tilt));
    pin.base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
    pin.enable_motor = false;
    pin.max_motor_torque = 10.0f;
    pin.enable_spring = true;
    pin.hertz = 8.0f;
    pin.damping_ratio = 2.0f;
    pin.target_angle = s->head_angle;
    pin.enable_limit = true;
    pin.lower_angle = -1.2f;
    pin.upper_angle = 1.2f;
    s->head_joint = ek_phys2d_joint_create_revolute(w, &pin);
  }
}

enum { LAMP_ARM_SPRING, LAMP_HEAD_SPRING, LAMP_DAMPING, LAMP_POST_FRICTION, LAMP_ELBOW_FRICTION, LAMP_HEAD };

static void desk_lamp_changed(demo_ctx_t *c, u32 param) {
  desk_lamp_t *s = DEMO_STATE(desk_lamp_t, c);
  ek_phys2d_world_t *w = c->world;
  switch (param) {
    case LAMP_ARM_SPRING:
      ek_phys2d_distance_set_spring_hertz(w, s->spring_joints[0], s->arm_spring_hertz);
      ek_phys2d_joint_wake_bodies(w, s->spring_joints[0]);
      break;
    case LAMP_HEAD_SPRING:
      ek_phys2d_distance_set_spring_hertz(w, s->spring_joints[1], s->head_spring_hertz);
      ek_phys2d_joint_wake_bodies(w, s->spring_joints[1]);
      break;
    case LAMP_DAMPING:
      for (u32 k = 0u; k < 2u; ++k) {
        ek_phys2d_distance_set_spring_damping_ratio(w, s->spring_joints[k], s->spring_damping);
        ek_phys2d_joint_wake_bodies(w, s->spring_joints[k]);
      }
      break;
    case LAMP_POST_FRICTION:
      ek_phys2d_revolute_set_max_motor_torque(w, s->post_joint, s->lower_friction);
      ek_phys2d_joint_wake_bodies(w, s->post_joint);
      break;
    case LAMP_ELBOW_FRICTION:
      ek_phys2d_revolute_set_max_motor_torque(w, s->elbow_joint, s->elbow_friction);
      ek_phys2d_joint_wake_bodies(w, s->elbow_joint);
      break;
    default:
      ek_phys2d_revolute_set_target_angle(w, s->head_joint, s->head_angle);
      ek_phys2d_joint_wake_bodies(w, s->head_joint);
      break;
  }
}

static void desk_lamp_step(demo_ctx_t *c) {
  desk_lamp_t *s = DEMO_STATE(desk_lamp_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_world_step(c);
  demo_text(c, "friction carrying: post {}, elbow {} N m", sp_fmt_str(demo_f(c, ek_phys2d_revolute_get_current_motor_torque(w, s->post_joint), 2)), sp_fmt_str(demo_f(c, ek_phys2d_revolute_get_current_motor_torque(w, s->elbow_joint), 2)));
  demo_text(c, "spring forces: {}, {} N", sp_fmt_str(demo_f(c, ek_phys2d_distance_get_spring_force(w, s->spring_joints[0]), 2)), sp_fmt_str(demo_f(c, ek_phys2d_distance_get_spring_force(w, s->spring_joints[1]), 2)));
}

static const demo_param_t DESK_LAMP_PARAMS[] = {
  DEMO_PARAM_F32(desk_lamp_t, arm_spring_hertz, "Arm Spring", 0.0f, 20.0f),
  DEMO_PARAM_F32(desk_lamp_t, head_spring_hertz, "Head Spring", 0.0f, 20.0f),
  DEMO_PARAM_F32(desk_lamp_t, spring_damping, "Spring Damping", 0.0f, 5.0f),
  DEMO_PARAM_F32(desk_lamp_t, lower_friction, "Post Friction", 0.0f, 20.0f),
  DEMO_PARAM_F32(desk_lamp_t, elbow_friction, "Elbow Friction", 0.0f, 60.0f),
  DEMO_PARAM_F32(desk_lamp_t, head_angle, "Head", -1.2f, 1.2f),
};

static const demo_def_t DEMO_DESK_LAMP = {
  .category = "Joints",
  .name = "Desk Lamp",
  .help = "A balanced-arm desk lamp: links on joints with friction, held up by springs.",
  .state_size = sizeof(desk_lamp_t),
  .params = DEMO_PARAMS(DESK_LAMP_PARAMS),
  .create = desk_lamp_create,
  .step = desk_lamp_step,
  .changed = desk_lamp_changed,
};
