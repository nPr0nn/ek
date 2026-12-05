// A donut: 7 capsules welded in a ring with soft angular welds (Box2D's sample donut).

#define DONUT_SIDES 7

typedef struct {
  ek_phys2d_body_h bodies[DONUT_SIDES];
  ek_phys2d_joint_h joints[DONUT_SIDES];
  bool is_spawned;
} donut_t;

static void donut_create(donut_t *d, ek_phys2d_world_t *w, ek_vec2_t position, f32 scale, s32 group_index,
                         bool enable_sensor_events, void *user_data) {
  EK_ASSERT(!d->is_spawned);
  f32 radius = 1.0f * scale;
  f32 delta_angle = 2.0f * EK_PI / (f32)DONUT_SIDES;
  f32 length = 2.0f * EK_PI * radius / (f32)DONUT_SIDES;
  ek_phys2d_capsule_t capsule = { { 0.0f, -0.5f * length }, { 0.0f, 0.5f * length }, 0.25f * scale };
  ek_phys2d_shape_desc_t sd = {
    .enable_sensor_events = enable_sensor_events,
    .filter = { .group_index = -group_index },
    .material.friction = 0.3f,
  };
  f32 angle = 0.0f;
  for (u32 i = 0u; i < DONUT_SIDES; ++i) {
    d->bodies[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC,
      .position = { radius * ek_cosf(angle) + position.x, radius * ek_sinf(angle) + position.y },
      .rotation = ek_phys2d_rot_make(angle),
      .user_data = user_data,
    });
    ek_phys2d_shape_create_capsule(w, d->bodies[i], &sd, &capsule);
    angle += delta_angle;
  }
  ek_phys2d_weld_joint_desc_t wd = {
    .angular_hertz = 5.0f,
    .angular_damping_ratio = 0.0f,
    .base.local_frame_a.p = { 0.0f, 0.5f * length },
    .base.local_frame_b.p = { 0.0f, -0.5f * length },
    .base.draw_scale = 0.5f * scale,
  };
  ek_phys2d_body_h prev = d->bodies[DONUT_SIDES - 1];
  for (u32 i = 0u; i < DONUT_SIDES; ++i) {
    wd.base.body_a = prev;
    wd.base.body_b = d->bodies[i];
    wd.base.local_frame_a.q = ek_phys2d_rot_inv_mul(ek_phys2d_body_get_rotation(w, prev), ek_phys2d_body_get_rotation(w, d->bodies[i]));
    d->joints[i] = ek_phys2d_joint_create_weld(w, &wd);
    prev = wd.base.body_b;
  }
  d->is_spawned = true;
}

static void donut_destroy(donut_t *d, ek_phys2d_world_t *w) {
  EK_ASSERT(d->is_spawned);
  for (u32 i = 0u; i < DONUT_SIDES; ++i) {
    ek_phys2d_body_destroy(w, d->bodies[i]);
    d->bodies[i] = EK_PHYS2D_NULL_BODY;
    d->joints[i] = EK_PHYS2D_NULL_JOINT;
  }
  d->is_spawned = false;
}
