// Joints / Gear Lift: a motorised gear turns a second gear that winds a chain lifting a door; a heap of small
// pebbles sits on top. A and D change the motor's speed.

typedef struct {
  ek_phys2d_joint_h driver;
  f32 motor_torque, motor_speed;
  bool enable_motor;
} gear_lift_t;

static void gear_lift_add_teeth(ek_phys2d_world_t *w, ek_phys2d_body_h body, ek_phys2d_shape_desc_t *sd, f32 gear_radius, f32 offset,
                                f32 tooth_half_width, f32 tooth_half_height, f32 tooth_radius) {
  s32 count = 16;
  f32 delta_angle = 2.0f * EK_PI / 16.0f;
  ek_phys2d_rot_t dq = ek_phys2d_rot_make(delta_angle);
  ek_vec2_t center = { gear_radius + offset, 0.0f };
  ek_phys2d_rot_t rotation = EK_PHYS2D_ROT_IDENTITY;
  for (s32 i = 0; i < count; ++i) {
    ek_phys2d_polygon_t tooth = ek_phys2d_poly_offset_rounded_box(tooth_half_width, tooth_half_height, center, rotation, tooth_radius);
    sd->material.custom_color = ek_color_hex(0x808080FFu);
    ek_phys2d_shape_create_polygon(w, body, sd, &tooth);
    rotation = ek_phys2d_rot_mul(dq, rotation);
    center = ek_phys2d_rot_vec(rotation, (ek_vec2_t){ gear_radius + offset, 0.0f });
  }
}

// The mechanism with its ground at origin (World / Far Gate builds it 1000 km out); sums in Box2D's order.
static void gear_lift_build(demo_ctx_t *c, gear_lift_t *s, ek_vec2_t origin, f32 motor_speed) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = origin });
  {
    const c8 *path =
      "m 63.500002,201.08333 103.187498,0 1e-5,-37.04166 h -2.64584 l 0,34.39583 h -42.33333 v -2.64583 l "
      "-2.64584,-1e-5 v -2.64583 h -2.64583 v -2.64584 h -2.64584 v -2.64583 H 111.125 v -2.64583 h -2.64583 v "
      "-2.64583 h -2.64583 v -2.64584 l -2.64584,1e-5 v -2.64583 l -2.64583,-1e-5 V 174.625 h -2.645834 v -2.64584 l "
      "-2.645833,1e-5 v -2.64584 H 92.60417 v -2.64583 h -2.645834 v -2.64583 l -26.458334,0 0,37.04166";
    ek_vec2_t points[128];
    u32 count = demo_parse_path(path, (ek_vec2_t){ -120.0f, -200.0f }, points, 64u, 0.2f);
    ek_phys_material_t material = { .friction = 0.6f, .custom_color = ek_color_hex(0x8FBC8FFFu) };
    ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){
      .points = points, .count = count, .is_loop = true, .materials = &material, .material_count = 1u });
  }

  f32 gear_radius = 1.0f;
  f32 tooth_half_width = 0.09f;
  f32 tooth_half_height = 0.06f;
  f32 tooth_radius = 0.03f;
  f32 link_half_length = 0.07f;
  f32 link_radius = 0.05f;
  f32 link_count = 40.0f;
  f32 door_half_height = 1.5f;

  ek_vec2_t gear_position1 = ek_vec2_add(origin, (ek_vec2_t){ -4.25f, 9.75f });
  ek_vec2_t gear_position2 = ek_vec2_add(gear_position1, (ek_vec2_t){ 2.0f, 1.0f });
  ek_vec2_t link_attach_position = ek_vec2_add(gear_position2, (ek_vec2_t){ gear_radius + 2.0f * tooth_half_width + tooth_radius, 0.0f });
  ek_vec2_t door_position = ek_vec2_sub(link_attach_position, (ek_vec2_t){ 0.0f, 2.0f * link_count * link_half_length + door_half_height });

  {
    ek_vec2_t position = gear_position1;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = position });
    ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.1f, .custom_color = ek_color_hex(0x8B4513FFu) } };
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, gear_radius };
    ek_phys2d_shape_create_circle(w, body, &sd, &circle);
    gear_lift_add_teeth(w, body, &sd, gear_radius, tooth_half_height, tooth_half_width, tooth_half_height, tooth_radius);

    s->motor_torque = 80.0f;
    s->motor_speed = motor_speed;
    s->enable_motor = true;
    s->driver = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = body, .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground, position) } },
      .enable_motor = s->enable_motor, .max_motor_torque = s->motor_torque, .motor_speed = s->motor_speed });
  }

  ek_phys2d_body_h follower;
  {
    ek_vec2_t position = gear_position2;
    follower = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = position });
    ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.1f, .custom_color = ek_color_hex(0x8B4513FFu) } };
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, gear_radius };
    ek_phys2d_shape_create_circle(w, follower, &sd, &circle);
    // Box2D's follower places its teeth by the half width, the driver's by the half height
    gear_lift_add_teeth(w, follower, &sd, gear_radius, tooth_half_width, tooth_half_width, tooth_half_height, tooth_radius);

    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = ground, .body_b = follower,
                .local_frame_a = { ek_phys2d_body_local_point(w, ground, position), ek_phys2d_rot_make(0.25f * EK_PI) } },
      .enable_motor = true, .max_motor_torque = 0.5f,
      .lower_angle = -0.3f * EK_PI, .upper_angle = 0.8f * EK_PI, .enable_limit = true });
  }

  ek_phys2d_body_h last_link;
  {
    ek_phys2d_capsule_t capsule = { { 0.0f, -link_half_length }, { 0.0f, link_half_length }, link_radius };
    ek_phys2d_shape_desc_t sd = { .density = 2.0f, .material = { .custom_color = ek_color_hex(0xB0C4DEFFu) } };
    ek_phys2d_revolute_joint_desc_t jd = { .max_motor_torque = 0.05f, .enable_motor = true };
    ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
    ek_vec2_t position = ek_vec2_add(link_attach_position, (ek_vec2_t){ 0.0f, -link_half_length });
    s32 count = 40;
    ek_phys2d_body_h prev = follower;
    for (s32 i = 0; i < count; ++i) {
      bd.position = position;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
      ek_phys2d_shape_create_capsule(w, body, &sd, &capsule);
      ek_vec2_t pivot = { position.x, position.y + link_half_length };
      jd.base.body_a = prev;
      jd.base.body_b = body;
      jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
      jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot);
      jd.base.draw_scale = 0.2f;
      ek_phys2d_joint_create_revolute(w, &jd);
      position.y -= 2.0f * link_half_length;
      prev = body;
    }
    last_link = prev;
  }

  {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = door_position });
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.15f, door_half_height);
    ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.1f, .custom_color = ek_color_hex(0x008B8BFFu) } };
    ek_phys2d_shape_create_polygon(w, body, &sd, &box);

    ek_vec2_t pivot = ek_vec2_add(door_position, (ek_vec2_t){ 0.0f, door_half_height });
    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = last_link, .body_b = body,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, last_link, pivot) },
                .local_frame_b = { .p = { 0.0f, door_half_height } } },
      .enable_motor = true, .max_motor_torque = 0.05f });

    ek_phys2d_rot_t axis = { 0.0f, 1.0f }; // the local axis { 0, 1 } as a rotation
    ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
      .base = { .body_a = ground, .body_b = body,
                .local_frame_a = { ek_phys2d_body_local_point(w, ground, door_position), axis },
                .local_frame_b = { { 0.0f, 0.0f }, axis },
                .collide_connected = true },
      .max_motor_force = 0.2f, .enable_motor = true });
  }

  {
    ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
    ek_phys2d_shape_desc_t sd = { .material = { .rolling_resistance = 0.3f } };
    static const u32 colors[5] = { 0x808080FFu, 0xDCDCDCFFu, 0xD3D3D3FFu, 0x778899FFu, 0xA9A9A9FFu };
    f32 y = 4.25f;
    s32 x_count = 10, y_count = 20;
    for (s32 i = 0; i < y_count; ++i) {
      f32 x = -3.15f;
      for (s32 j = 0; j < x_count; ++j) {
        bd.position = ek_vec2_add(origin, (ek_vec2_t){ x, y });
        ek_phys2d_body_h body = ek_phys2d_body_create(w, &bd);
        ek_phys2d_polygon_t poly = demo_random_polygon(c, 0.1f);
        poly.radius = demo_random_float_range(c, 0.01f, 0.02f);
        s32 color_index = demo_random_int_range(c, 0, 4);
        sd.material.custom_color = ek_color_hex(colors[color_index]);
        ek_phys2d_shape_create_polygon(w, body, &sd, &poly);
        x += 0.2f;
      }
      y += 0.2f;
    }
  }
}

static void gear_lift_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 6.0f };
  c->camera_zoom = 7.0f;
  gear_lift_build(c, DEMO_STATE(gear_lift_t, c), (ek_vec2_t){ 0.0f, 0.0f }, 0.0f);
}

enum { GEAR_LIFT_MOTOR, GEAR_LIFT_TORQUE, GEAR_LIFT_SPEED };

static void gear_lift_changed(demo_ctx_t *c, u32 param) {
  gear_lift_t *s = DEMO_STATE(gear_lift_t, c);
  ek_phys2d_world_t *w = c->world;
  if (param == GEAR_LIFT_MOTOR) ek_phys2d_revolute_enable_motor(w, s->driver, s->enable_motor);
  else if (param == GEAR_LIFT_TORQUE) ek_phys2d_revolute_set_max_motor_torque(w, s->driver, s->motor_torque);
  else ek_phys2d_revolute_set_target_motor_speed(w, s->driver, s->motor_speed);
  ek_phys2d_joint_wake_bodies(w, s->driver);
}

static void gear_lift_step(demo_ctx_t *c) {
  gear_lift_t *s = DEMO_STATE(gear_lift_t, c);
  ek_phys2d_world_t *w = c->world;
  if (demo_key_down(c, 'A')) {
    s->motor_speed = s->motor_speed - 0.01f > -0.3f ? s->motor_speed - 0.01f : -0.3f;
    ek_phys2d_revolute_set_target_motor_speed(w, s->driver, s->motor_speed);
    ek_phys2d_joint_wake_bodies(w, s->driver);
  }
  if (demo_key_down(c, 'D')) {
    s->motor_speed = s->motor_speed + 0.01f < 0.3f ? s->motor_speed + 0.01f : 0.3f;
    ek_phys2d_revolute_set_target_motor_speed(w, s->driver, s->motor_speed);
    ek_phys2d_joint_wake_bodies(w, s->driver);
  }
  demo_world_step(c);
}

static const demo_param_t GEAR_LIFT_PARAMS[] = {
  DEMO_PARAM_BOOL(gear_lift_t, enable_motor, "Motor"),
  DEMO_PARAM_F32(gear_lift_t, motor_torque, "Max Torque", 0.0f, 100.0f),
  DEMO_PARAM_F32(gear_lift_t, motor_speed, "Speed", -0.3f, 0.3f),
};

static const demo_def_t DEMO_GEAR_LIFT = {
  .category = "Joints",
  .name = "Gear Lift",
  .help = "Gears wind a chain that lifts a door: A and D change the motor's speed.",
  .state_size = sizeof(gear_lift_t),
  .params = DEMO_PARAMS(GEAR_LIFT_PARAMS),
  .keys = "AD",
  .create = gear_lift_create,
  .step = gear_lift_step,
  .changed = gear_lift_changed,
};
