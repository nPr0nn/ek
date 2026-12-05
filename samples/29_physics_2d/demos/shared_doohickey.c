// Box2D's sample doohickey: two wheels with motorised bars joined by a springy, motorised prismatic slider.

typedef struct {
  ek_phys2d_body_h wheel1, wheel2, bar1, bar2;
  ek_phys2d_joint_h axle1, axle2, slider;
} doohickey_t;

static void doohickey_spawn(doohickey_t *d, ek_phys2d_world_t *w, ek_vec2_t position, f32 scale) {
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC };
  ek_phys2d_shape_desc_t sd = { .material = { .rolling_resistance = 0.1f } };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 1.0f * scale };
  ek_phys2d_capsule_t capsule = { { -3.5f * scale, 0.0f }, { 3.5f * scale, 0.0f }, 0.15f * scale };

  bd.position = ek_vec2_add(position, ek_vec2_scale((ek_vec2_t){ -5.0f, 3.0f }, scale));
  d->wheel1 = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, d->wheel1, &sd, &circle);

  bd.position = ek_vec2_add(position, ek_vec2_scale((ek_vec2_t){ 5.0f, 3.0f }, scale));
  d->wheel2 = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_circle(w, d->wheel2, &sd, &circle);

  bd.position = ek_vec2_add(position, ek_vec2_scale((ek_vec2_t){ -1.5f, 3.0f }, scale));
  d->bar1 = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_capsule(w, d->bar1, &sd, &capsule);

  bd.position = ek_vec2_add(position, ek_vec2_scale((ek_vec2_t){ 1.5f, 3.0f }, scale));
  d->bar2 = ek_phys2d_body_create(w, &bd);
  ek_phys2d_shape_create_capsule(w, d->bar2, &sd, &capsule);

  d->axle1 = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = d->wheel1, .body_b = d->bar1, .local_frame_b = { .p = { -3.5f * scale, 0.0f } } },
    .enable_motor = true, .max_motor_torque = 2.0f * scale });
  d->axle2 = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = d->wheel2, .body_b = d->bar2, .local_frame_b = { .p = { 3.5f * scale, 0.0f } } },
    .enable_motor = true, .max_motor_torque = 2.0f * scale });
  d->slider = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
    .base = { .body_a = d->bar1, .body_b = d->bar2,
              .local_frame_a = { .p = { 2.0f * scale, 0.0f } }, .local_frame_b = { .p = { -2.0f * scale, 0.0f } } },
    .lower_translation = -2.0f * scale, .upper_translation = 2.0f * scale, .enable_limit = true,
    .enable_motor = true, .max_motor_force = 2.0f * scale,
    .enable_spring = true, .hertz = 1.0f, .damping_ratio = 0.5f });
}
