// Events / Joint: six joint types hold boxes to the ground with force and torque thresholds; a joint pushed past
// them (drag a box) reports an event, and the demo breaks it.

#define JOINT_EVENT_COUNT 6

typedef struct {
  ek_phys2d_joint_h joints[JOINT_EVENT_COUNT];
} joint_event_t;

static void joint_event_create(demo_ctx_t *c) {
  joint_event_t *s = DEMO_STATE(joint_event_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 25.0f * 0.7f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });
  for (u32 i = 0u; i < JOINT_EVENT_COUNT; ++i) s->joints[i] = EK_PHYS2D_NULL_JOINT;

  ek_vec2_t position = { -12.5f, 10.0f };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  ek_phys2d_joint_base_t base = { .body_a = ground, .force_threshold = 20000.0f, .torque_threshold = 10000.0f, .collide_connected = true };
  for (u32 index = 0u; index < JOINT_EVENT_COUNT; ++index) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .disable_sleep = true, .position = position });
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    base.body_b = body;
    base.user_data = (void *)(uintptr_t)index;
    ek_vec2_t pivot = { position.x - 1.0f, position.y };
    base.local_frame_a.p = ek_phys2d_body_local_point(w, ground, pivot);
    base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot);
    switch (index) {
      case 0: {
        f32 length = 2.0f;
        ek_vec2_t pivot1 = { position.x, position.y + 1.0f + length };
        ek_vec2_t pivot2 = { position.x, position.y + 1.0f };
        base.local_frame_a.p = ek_phys2d_body_local_point(w, ground, pivot1);
        base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot2);
        s->joints[index] = ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){ .base = base, .length = length });
      } break;
      case 1:
        base.local_frame_a.p = position;
        base.local_frame_b.p = (ek_vec2_t){ 0.0f, 0.0f };
        s->joints[index] = ek_phys2d_joint_create_motor(w, &(ek_phys2d_motor_joint_desc_t){
          .base = base, .max_velocity_force = 1000.0f, .max_velocity_torque = 20.0f });
        break;
      case 2: s->joints[index] = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){ .base = base }); break;
      case 3: s->joints[index] = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){ .base = base }); break;
      case 4:
        s->joints[index] = ek_phys2d_joint_create_weld(w, &(ek_phys2d_weld_joint_desc_t){ .base = base, .angular_hertz = 2.0f, .angular_damping_ratio = 0.5f });
        break;
      default:
        s->joints[index] = ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
          .base = base, .hertz = 1.0f, .damping_ratio = 0.7f, .lower_translation = -1.0f, .upper_translation = 1.0f,
          .enable_limit = true, .enable_motor = true, .max_motor_torque = 10.0f, .motor_speed = 1.0f });
        break;
    }
    position.x += 5.0f;
  }
}

static void joint_event_step(demo_ctx_t *c) {
  joint_event_t *s = DEMO_STATE(joint_event_t, c);
  demo_world_step(c);
  ek_phys2d_joint_events_t ev = ek_phys2d_world_joint_events(c->world);
  for (u32 i = 0u; i < ev.count; ++i) {
    const ek_phys2d_joint_event_t *e = &ev.events[i];
    if (!ek_phys2d_joint_valid(c->world, e->joint)) continue;
    u32 index = (u32)(uintptr_t)e->user_data;
    EK_ASSERT(index < JOINT_EVENT_COUNT);
    ek_phys2d_joint_destroy(c->world, e->joint, true);
    s->joints[index] = EK_PHYS2D_NULL_JOINT;
  }
}

static const demo_def_t DEMO_JOINT_EVENT = {
  .category = "Events",
  .name = "Joint",
  .help = "Pull a box hard: its joint passes its force threshold, reports an event and breaks.",
  .state_size = sizeof(joint_event_t),
  .create = joint_event_create,
  .step = joint_event_step,
};
