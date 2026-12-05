// Box2D's sample car: a hull chassis on two wheel joints with springs, limits and motors.

typedef struct {
  ek_phys2d_body_h chassis, rear_wheel, front_wheel;
  ek_phys2d_joint_h rear_axle, front_axle;
} car_t;

static void car_spawn(car_t *car, ek_phys2d_world_t *w, ek_vec2_t position, f32 scale, f32 hertz, f32 damping_ratio, f32 torque, void *user_data) {
  (void)user_data;
  ek_vec2_t vertices[6] = {
    { -1.5f, -0.5f }, { 1.5f, -0.5f }, { 1.5f, 0.0f }, { 0.0f, 0.9f }, { -1.15f, 0.9f }, { -1.5f, 0.2f },
  };
  for (u32 i = 0u; i < 6u; ++i) {
    vertices[i].x *= 0.85f * scale;
    vertices[i].y *= 0.85f * scale;
  }
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(vertices, 6u, DEMO_LINEAR_SLOP);
  ek_phys2d_polygon_t chassis = ek_phys2d_poly_from_hull(&hull, 0.15f * scale);

  ek_phys2d_shape_desc_t sd = { .density = 1.0f / scale, .material = { .friction = 0.2f } };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.4f * scale };

  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = ek_vec2_add(position, (ek_vec2_t){ 0.0f, 1.0f * scale }) };
  car->chassis = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_polygon(w, car->chassis, &sd, &chassis);

  sd.density = 2.0f / scale;
  sd.material.friction = 1.5f;
  sd.material.rolling_resistance = 0.1f;

  bd.position = ek_vec2_add(position, (ek_vec2_t){ -1.0f * scale, 0.35f * scale });
  bd.allow_fast_rotation = true;
  car->rear_wheel = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, car->rear_wheel, &sd, &circle);

  bd.position = ek_vec2_add(position, (ek_vec2_t){ 1.0f * scale, 0.4f * scale });
  car->front_wheel = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, car->front_wheel, &sd, &circle);

  ek_phys2d_wheel_joint_desc_t jd = {
    .motor_speed = 0.0f,
    .max_motor_torque = torque,
    .enable_motor = true,
    .hertz = hertz,
    .damping_ratio = damping_ratio,
    .lower_translation = -0.25f * scale,
    .upper_translation = 0.25f * scale,
    .enable_limit = true,
  };
  ek_vec2_t pivot = ek_phys2d_body_get_position(w, car->rear_wheel);
  jd.base.body_a = car->chassis;
  jd.base.body_b = car->rear_wheel;
  jd.base.local_frame_a = (ek_phys2d_transform_t){ ek_phys2d_body_local_point(w, car->chassis, pivot), ek_phys2d_rot_make(0.5f * EK_PI) };
  jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, car->rear_wheel, pivot);
  car->rear_axle = ek_phys2d_joint_create_wheel(w, &jd);

  pivot = ek_phys2d_body_get_position(w, car->front_wheel);
  jd.base.body_a = car->chassis;
  jd.base.body_b = car->front_wheel;
  jd.base.local_frame_a = (ek_phys2d_transform_t){ ek_phys2d_body_local_point(w, car->chassis, pivot), ek_phys2d_rot_make(0.5f * EK_PI) };
  jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, car->front_wheel, pivot);
  car->front_axle = ek_phys2d_joint_create_wheel(w, &jd);
}

static void car_set_speed(car_t *car, ek_phys2d_world_t *w, f32 speed) {
  ek_phys2d_wheel_set_target_motor_speed(w, car->rear_axle, speed);
  ek_phys2d_wheel_set_target_motor_speed(w, car->front_axle, speed);
  ek_phys2d_joint_wake_bodies(w, car->rear_axle);
}

static void car_set_torque(car_t *car, ek_phys2d_world_t *w, f32 torque) {
  ek_phys2d_wheel_set_max_motor_torque(w, car->rear_axle, torque);
  ek_phys2d_wheel_set_max_motor_torque(w, car->front_axle, torque);
}

static void car_set_hertz(car_t *car, ek_phys2d_world_t *w, f32 hertz) {
  ek_phys2d_wheel_set_spring_hertz(w, car->rear_axle, hertz);
  ek_phys2d_wheel_set_spring_hertz(w, car->front_axle, hertz);
}

static void car_set_damping_ratio(car_t *car, ek_phys2d_world_t *w, f32 damping_ratio) {
  ek_phys2d_wheel_set_spring_damping_ratio(w, car->rear_axle, damping_ratio);
  ek_phys2d_wheel_set_spring_damping_ratio(w, car->front_axle, damping_ratio);
}
