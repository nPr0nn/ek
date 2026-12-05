// Joints / Distance Joint: a chain of balls on distance joints, rigid or springy (with tension and compression
// limits), with length limits; every setting changes the live joints.

#define DISTANCE_MAX_COUNT 10

typedef struct {
  ek_phys2d_body_h ground;
  ek_phys2d_body_h bodies[DISTANCE_MAX_COUNT];
  ek_phys2d_joint_h joints[DISTANCE_MAX_COUNT];
  s32 count, new_count;
  f32 hertz, damping_ratio, length;
  f32 tension_force, compression_force;
  f32 min_length, max_length;
  bool enable_spring, enable_limit;
} distance_joint_t;

static void distance_joint_create_scene(demo_ctx_t *c, distance_joint_t *s, s32 new_count) {
  ek_phys2d_world_t *w = c->world;
  for (s32 i = 0; i < s->count; ++i) {
    ek_phys2d_joint_destroy(w, s->joints[i], true);
    s->joints[i] = EK_PHYS2D_NULL_JOINT;
  }
  for (s32 i = 0; i < s->count; ++i) {
    ek_phys2d_body_destroy(w, s->bodies[i]);
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
  }
  s->count = new_count;
  s->new_count = new_count;

  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.25f };
  ek_phys2d_shape_desc_t sd = { .density = 20.0f };
  f32 y_offset = 20.0f;
  ek_phys2d_distance_joint_desc_t jd = {
    .hertz = s->hertz,
    .damping_ratio = s->damping_ratio,
    .length = s->length,
    .lower_spring_force = -s->tension_force,
    .upper_spring_force = s->compression_force,
    .use_spring_force_clamps = true,
    .min_length = s->min_length,
    .max_length = s->max_length,
    .enable_spring = s->enable_spring,
    .enable_limit = s->enable_limit,
  };
  ek_phys2d_body_h prev = s->ground;
  for (s32 i = 0; i < s->count; ++i) {
    s->bodies[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .angular_damping = 1.0f, .position = { s->length * ((f32)i + 1.0f), y_offset } });
    ek_phys2d_shape_create_circle(w, s->bodies[i], &sd, &circle);
    ek_vec2_t pivot_a = { s->length * (f32)i, y_offset };
    ek_vec2_t pivot_b = { s->length * ((f32)i + 1.0f), y_offset };
    jd.base.body_a = prev;
    jd.base.body_b = s->bodies[i];
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot_a);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, s->bodies[i], pivot_b);
    s->joints[i] = ek_phys2d_joint_create_distance(w, &jd);
    prev = s->bodies[i];
  }
}

static void distance_joint_create(demo_ctx_t *c) {
  distance_joint_t *s = DEMO_STATE(distance_joint_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 12.0f };
  c->camera_zoom = 25.0f * 0.35f;
  s->ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  s->count = 0;
  s->hertz = 5.0f;
  s->damping_ratio = 0.5f;
  s->length = 1.0f;
  s->min_length = s->length;
  s->max_length = s->length;
  s->tension_force = 2000.0f;
  s->compression_force = 100.0f;
  s->enable_spring = false;
  s->enable_limit = false;
  for (u32 i = 0u; i < DISTANCE_MAX_COUNT; ++i) {
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
    s->joints[i] = EK_PHYS2D_NULL_JOINT;
  }
  distance_joint_create_scene(c, s, 1);
}

enum { DISTANCE_LENGTH, DISTANCE_SPRING, DISTANCE_TENSION, DISTANCE_COMPRESSION, DISTANCE_HERTZ, DISTANCE_DAMPING,
       DISTANCE_LIMIT, DISTANCE_MIN, DISTANCE_MAX, DISTANCE_COUNT };

static bool distance_joint_visible(const demo_ctx_t *c, u32 param) {
  const distance_joint_t *s = (const distance_joint_t *)c->state;
  if (param >= DISTANCE_TENSION && param <= DISTANCE_DAMPING) return s->enable_spring;
  if (param == DISTANCE_MIN || param == DISTANCE_MAX) return s->enable_limit;
  return true;
}

static void distance_joint_changed(demo_ctx_t *c, u32 param) {
  distance_joint_t *s = DEMO_STATE(distance_joint_t, c);
  ek_phys2d_world_t *w = c->world;
  if (param == DISTANCE_COUNT) {
    distance_joint_create_scene(c, s, s->new_count);
    return;
  }
  for (s32 i = 0; i < s->count; ++i) {
    ek_phys2d_joint_h j = s->joints[i];
    switch (param) {
      case DISTANCE_LENGTH: ek_phys2d_distance_set_rest_length(w, j, s->length); break;
      case DISTANCE_SPRING: ek_phys2d_distance_enable_spring(w, j, s->enable_spring); break;
      case DISTANCE_TENSION:
      case DISTANCE_COMPRESSION: ek_phys2d_distance_set_spring_force_range(w, j, -s->tension_force, s->compression_force); break;
      case DISTANCE_HERTZ: ek_phys2d_distance_set_spring_hertz(w, j, s->hertz); break;
      case DISTANCE_DAMPING: ek_phys2d_distance_set_spring_damping_ratio(w, j, s->damping_ratio); break;
      case DISTANCE_LIMIT: ek_phys2d_distance_enable_limit(w, j, s->enable_limit); break;
      default: ek_phys2d_distance_set_limits(w, j, s->min_length, s->max_length); break;
    }
    ek_phys2d_joint_wake_bodies(w, j);
  }
}

static const demo_param_t DISTANCE_JOINT_PARAMS[] = {
  DEMO_PARAM_F32(distance_joint_t, length, "Length", 0.1f, 4.0f),
  DEMO_PARAM_BOOL(distance_joint_t, enable_spring, "Spring"),
  DEMO_PARAM_F32(distance_joint_t, tension_force, "Tension", 0.0f, 4000.0f),
  DEMO_PARAM_F32(distance_joint_t, compression_force, "Compression", 0.0f, 200.0f),
  DEMO_PARAM_F32(distance_joint_t, hertz, "Hertz", 0.0f, 15.0f),
  DEMO_PARAM_F32(distance_joint_t, damping_ratio, "Damping", 0.0f, 4.0f),
  DEMO_PARAM_BOOL(distance_joint_t, enable_limit, "Limit"),
  DEMO_PARAM_F32(distance_joint_t, min_length, "Min Length", 0.1f, 4.0f),
  DEMO_PARAM_F32(distance_joint_t, max_length, "Max Length", 0.1f, 4.0f),
  DEMO_PARAM_S32(distance_joint_t, new_count, "Count", 1, DISTANCE_MAX_COUNT),
};

static const demo_def_t DEMO_DISTANCE_JOINT = {
  .category = "Joints",
  .name = "Distance Joint",
  .help = "A chain of distance joints: rigid or springy, with force and length limits.",
  .state_size = sizeof(distance_joint_t),
  .params = DEMO_PARAMS(DISTANCE_JOINT_PARAMS),
  .create = distance_joint_create,
  .changed = distance_joint_changed,
  .visible = distance_joint_visible,
};
