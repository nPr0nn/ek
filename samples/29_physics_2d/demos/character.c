// Character: Box2D's two character movers and ghost culling. Geometric Mover moves a capsule by casts and collision
// planes (ek_phys2d_world_collide_mover, ek_phys2d_solve_planes), the game in full control; Dynamic Mover is a body
// driven by a mover joint and held up by a pogo joint rebuilt each step; both walk up steps on a pogo spring. Ghost
// Culling drops shallow contacts at tile seams in pre-solve. A/D/Space move and jump; Shift/Ctrl sprint and walk.

enum {
  CHARACTER_STATIC_BIT = 0x0001,
  CHARACTER_MOVER_BIT = 0x0002,
  CHARACTER_DYNAMIC_BIT = 0x0004,
};
#define CHARACTER_ALL_BITS 0xFFFFFFFFull // Box2D's sample takes ~0u: 32 bits

static inline ek_color_t character_color(u32 rgb) { return ek_color_hex((rgb << 8) | 0xFFu); }

static inline f32 character_spring_damper(f32 hertz, f32 damping_ratio, f32 position, f32 velocity, f32 time_step) {
  f32 omega = 2.0f * EK_PI * hertz;
  f32 omega_h = omega * time_step;
  return (velocity - omega * omega_h * position) / (1.0f + 2.0f * damping_ratio * omega_h + omega_h * omega_h);
}

// The ground probe: a ray from the capsule's lower centre.
static void character_draw_pogo(demo_ctx_t *c, ek_vec2_t origin, ek_vec2_t translation, f32 fraction, bool hit) {
  u32 color = hit ? DEMO_COLOR_PLUM : DEMO_COLOR_GRAY;
  ek_vec2_t delta = ek_vec2_scale(translation, fraction);
  demo_draw_segment(c, origin, ek_vec2_add(origin, delta), DEMO_COLOR_GRAY);
  demo_draw_point(c, ek_vec2_add(origin, delta), 10.0f, color);
}

typedef struct {
  ek_vec2_t point, normal;
  ek_phys2d_body_h body;
  u32 user_material_id;
  f32 fraction;
  bool hit;
  const ek_phys2d_world_t *world;
} character_cast_t;

static f32 character_cast_cb(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  character_cast_t *r = ctx;
  r->point = point;
  r->normal = normal;
  r->body = ek_phys2d_shape_get_body(r->world, shape);
  r->user_material_id = ek_phys2d_shape_get_user_material(r->world, shape);
  r->fraction = fraction;
  r->hit = true;
  return fraction;
}

static const c8 *const CHARACTER_SVG_RIGHT =
  "M 2.6458333,201.08333 H 399.52085 v -23.8125 h -23.8125 l 21.16667,18.52084 -232.83335,-1e-5 -0.0575,2.64584 h "
  "-5.29166 v -2.64583 l -7.86855,-1e-5 -0.0114,-2.64583 h -2.64583 l -2.64583,2.64584 h -7.9375 l "
  "-2.64584,2.64583 -2.58891,-2.64584 -10.64031,2e-5 v -2.64583 l -7.9375,0 v -2.64584 l -7.9375,0 v -2.64583 l "
  "-7.9375,0 v -2.64583 l -7.9375,0 v -2.64583 l -7.937501,-1e-5 v -2.64584 l -7.9375,1e-5 v -2.64583 l "
  "-7.937501,-2e-5 V 174.625 l -7.937501,1e-5 v -2.64584 l -5.291669,0 -7.9375,-2.64584 -7.9375,-2.64583 "
  "-5.291667,-5.29167 H 21.166667 L 13.229167,158.75 5.2916668,153.45833 H 2.6458334 l -10e-8,47.625";

// The two ground bodies: a chain loop each, from SVG paths
static ek_phys2d_body_h character_ground(demo_ctx_t *c, ek_vec2_t position, const c8 *name, const c8 *path, ek_vec2_t offset) {
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = position, .name = name });
  ek_vec2_t points[64];
  u32 count = demo_parse_path(path, offset, points, 64u, 0.2f);
  ek_phys2d_chain_create(c->world, ground, &(ek_phys2d_chain_desc_t){ .points = points, .count = count, .is_loop = true });
  return ground;
}

// A sprung bridge of 50 planks between the two grounds
static void character_bridge(demo_ctx_t *c, ek_phys2d_body_h ground1, ek_phys2d_body_h ground2) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.55f, 0.125f);
  ek_phys2d_revolute_joint_desc_t jd = { .max_motor_torque = 10.0f, .enable_motor = true, .hertz = 3.0f, .damping_ratio = 0.8f, .enable_spring = true };
  const f32 x_base = 48.7f, y_base = 9.2f;
  const s32 count = 50;
  ek_phys2d_body_h prev = ground1;
  for (s32 i = 0; i < count; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { x_base + 0.5f + 1.0f * (f32)i, y_base }, .angular_damping = 0.2f });
    ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    ek_vec2_t pivot = { x_base + 1.0f * (f32)i, y_base };
    jd.base.body_a = prev;
    jd.base.body_b = body;
    jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
    jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, body, pivot);
    ek_phys2d_joint_create_revolute(w, &jd);
    prev = body;
  }
  ek_vec2_t pivot = { x_base + 1.0f * (f32)count, y_base };
  jd.base.body_a = prev;
  jd.base.body_b = ground2;
  jd.base.local_frame_a.p = ek_phys2d_body_local_point(w, prev, pivot);
  jd.base.local_frame_b.p = ek_phys2d_body_local_point(w, ground2, pivot);
  ek_phys2d_joint_create_revolute(w, &jd);
}

static void character_balls(demo_ctx_t *c) {
  for (s32 i = 0; i < 5; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 7.0f, 7.0f + 0.5f * (f32)i } });
    ek_phys2d_shape_desc_t sd = {
      .filter = { .category_bits = CHARACTER_DYNAMIC_BIT, .mask_bits = CHARACTER_ALL_BITS },
      .material = { .restitution = 0.7f, .rolling_resistance = 0.2f },
    };
    ek_phys2d_shape_create_circle(c->world, body, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.25f });
  }
}

static void character_stack(demo_ctx_t *c) {
  const f32 a = 0.25f;
  ek_phys2d_polygon_t square = ek_phys2d_poly_square(a);
  ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = CHARACTER_DYNAMIC_BIT, .mask_bits = CHARACTER_ALL_BITS } };
  for (s32 i = 0; i < 10; ++i) {
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 140.0f, (2.0f * (f32)i + 1.0f) * a + 1.0f } });
    ek_phys2d_shape_create_polygon(c->world, body, &sd, &square);
  }
}

// A motorised pendulum hanging from the right ground
static void character_pendulum(demo_ctx_t *c, ek_phys2d_body_h ground2, ek_vec2_t position) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = position });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.1f, 4.0f);
  ek_phys2d_shape_create_polygon(w, body, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &box);
  ek_vec2_t pivot = ek_vec2_add(position, (ek_vec2_t){ 0.0f, 4.0f });
  ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = ground2, .body_b = body,
              .local_frame_a = { .p = ek_phys2d_body_local_point(w, ground2, pivot) },
              .local_frame_b = { .p = ek_phys2d_body_local_point(w, body, pivot) } },
    .enable_motor = true, .motor_speed = 1.0f, .max_motor_torque = 500.0f });
}

#define CHARACTER_ELEVATOR_BASE ((ek_vec2_t){ 112.0f, 10.0f })
#define CHARACTER_ELEVATOR_AMPLITUDE 4.0f

static ek_vec2_t character_elevator_point(f32 time) {
  return (ek_vec2_t){ CHARACTER_ELEVATOR_BASE.x, CHARACTER_ELEVATOR_AMPLITUDE * ek_cosf(1.0f * time + EK_PI) + CHARACTER_ELEVATOR_BASE.y };
}

// ---------------------------------------------------------------------------
// Geometric mover: casts and collision planes; Quake's ground and air model

#define GEO_MOVER_PLANES 8

// Shape user data the geometric mover reads; shapes without it are rigid and clip.
typedef struct {
  f32 max_push;       // how far this surface may push the mover; FLT_MAX is rigid
  bool clip_velocity; // false keeps the velocity along the surface (soft collision)
} mover_shape_data_t;

typedef struct {
  f32 jump_speed, max_speed, min_speed, stop_speed, accelerate;
  f32 air_steer;          // the fraction of ground acceleration available in the air
  f32 friction;           // 1/time
  f32 gravity;            // the mover isn't simulated: its own gravity
  f32 pogo_rest_length, pogo_hertz, pogo_damping_ratio;
  f32 pogo_ground_force;  // down on whatever the pogo rests on
  f32 min_ground_normal_y;
  bool push_bodies;       // solve a normal constraint against each plane's body, else it slides along crates
  ek_phys2d_capsule_t capsule;
  ek_phys_query_filter_t filter;
  ek_vec2_t position, velocity; // the capsule's centre
  f32 pogo_velocity;
  bool on_ground;
  ek_phys2d_collision_plane_t planes[GEO_MOVER_PLANES];
  ek_vec2_t plane_points[GEO_MOVER_PLANES];
  ek_phys2d_shape_h plane_shapes[GEO_MOVER_PLANES];
  u32 plane_count, total_iterations;
  ek_vec2_t pogo_origin, pogo_translation;
  f32 pogo_fraction;
  bool pogo_hit;
} geo_mover_t;

typedef struct {
  geo_mover_t *mover;
  const ek_phys2d_world_t *world;
} geo_mover_planes_t;

static bool geo_mover_plane_cb(ek_phys2d_shape_h shape, const ek_phys2d_plane_result_t *result, void *ctx) {
  geo_mover_planes_t *p = ctx;
  geo_mover_t *m = p->mover;
  f32 max_push = FLT_MAX;
  bool clip_velocity = true;
  const mover_shape_data_t *data = ek_phys2d_shape_get_user_data(p->world, shape);
  if (data) {
    max_push = data->max_push;
    clip_velocity = data->clip_velocity;
  }
  if (m->plane_count < GEO_MOVER_PLANES) {
    m->planes[m->plane_count] = (ek_phys2d_collision_plane_t){ result->plane, max_push, 0.0f, clip_velocity };
    m->plane_points[m->plane_count] = ek_vec2_add(m->position, result->point); // relative to the collide origin
    m->plane_shapes[m->plane_count] = shape;
    m->plane_count += 1u;
  }
  return true;
}

static void geo_mover_init(geo_mover_t *m, ek_vec2_t position, ek_phys_query_filter_t filter) {
  *m = (geo_mover_t){
    .jump_speed = 10.0f, .max_speed = 6.0f, .min_speed = 0.1f, .stop_speed = 3.0f, .accelerate = 20.0f, .air_steer = 0.2f,
    .friction = 8.0f, .gravity = 30.0f, .pogo_rest_length = 0.9f, .pogo_hertz = 5.0f, .pogo_damping_ratio = 0.8f,
    .pogo_ground_force = 50.0f, .min_ground_normal_y = 0.7f, .push_bodies = true,
    .capsule = { { 0.0f, -0.5f }, { 0.0f, 0.5f }, 0.3f }, .filter = filter, .position = position, .pogo_fraction = 1.0f,
  };
}

static bool geo_mover_jump(geo_mover_t *m) {
  if (!m->on_ground) return false;
  m->velocity.y = m->jump_speed;
  m->on_ground = false;
  return true;
}

// The contact solver's normal constraint against each touched body, the mover of infinite mass: the body takes it all
static void geo_mover_push_bodies(geo_mover_t *m, ek_phys2d_world_t *w) {
  for (u32 i = 0u; i < m->plane_count; ++i) {
    ek_phys2d_body_h body = ek_phys2d_shape_get_body(w, m->plane_shapes[i]);
    if (ek_phys2d_body_get_type(w, body) != EK_PHYS_DYNAMIC) continue;
    // Plane normals point at the mover
    ek_vec2_t point = m->plane_points[i];
    ek_vec2_t normal = (ek_vec2_t){ -m->planes[i].plane.normal.x, -m->planes[i].plane.normal.y };
    f32 inv_mass_a = 0.0f;
    f32 mass_b = ek_phys2d_body_get_mass(w, body);
    f32 inv_mass_b = mass_b > 0.0f ? 1.0f / mass_b : 0.0f;
    f32 inertia_b = ek_phys2d_body_get_inertia(w, body);
    bool fixed_rotation_b = ek_phys2d_body_is_fixed_rotation(w, body);
    f32 inv_i_b = inertia_b > 0.0f && !fixed_rotation_b ? 1.0f / inertia_b : 0.0f;
    ek_vec2_t center_b = ek_phys2d_body_get_world_center(w, body);
    ek_vec2_t r_b = ek_vec2_sub(point, center_b);
    f32 rn_b = ek_phys2d_cross(r_b, normal);
    f32 k_normal = inv_mass_a + inv_mass_b + inv_i_b * rn_b * rn_b;
    f32 normal_mass = k_normal > 0.0f ? 1.0f / k_normal : 0.0f;
    ek_vec2_t v_b = ek_phys2d_body_get_linear_velocity(w, body);
    f32 omega_b = ek_phys2d_body_get_angular_velocity(w, body);
    ek_vec2_t vr_b = ek_vec2_add(v_b, ek_phys2d_cross_sv(omega_b, r_b));
    f32 vn = ek_vec2_dot(ek_vec2_sub(vr_b, m->velocity), normal);
    // Push only: a separating body is left alone
    f32 impulse = EK_MAX(-normal_mass * vn, 0.0f);
    ek_vec2_t p = ek_vec2_scale(normal, impulse);
    m->velocity = ek_phys2d_mul_sub(m->velocity, inv_mass_a, p);
    ek_phys2d_body_apply_linear_impulse(w, body, p, point, true);
  }
}

// Quake's ground and air model: https://github.com/id-Software/Quake/blob/master/QW/client/pmove.c#L390
static void geo_mover_update(geo_mover_t *m, ek_phys2d_world_t *w, f32 time_step, f32 throttle) {
  // Friction
  f32 speed = ek_vec2_length(m->velocity);
  if (speed < m->min_speed) {
    m->velocity.x = 0.0f;
    m->velocity.y = 0.0f;
  } else if (m->on_ground) {
    // Linear damping above the stop speed, a fixed reduction below it
    f32 control = speed < m->stop_speed ? m->stop_speed : speed;
    f32 drop = control * m->friction * time_step;
    f32 new_speed = EK_MAX(0.0f, speed - drop);
    f32 scale = new_speed / speed;
    m->velocity.x *= scale;
    m->velocity.y *= scale;
  }

  ek_vec2_t desired_velocity = { m->max_speed * throttle, 0.0f };
  f32 desired_speed;
  ek_vec2_t desired_direction = ek_phys2d_get_length_and_normalize(&desired_speed, desired_velocity);
  if (desired_speed > m->max_speed) desired_speed = m->max_speed;

  // Accelerate
  f32 current_speed = ek_vec2_dot(m->velocity, desired_direction);
  f32 add_speed = desired_speed - current_speed;
  if (add_speed > 0.0f) {
    f32 steer = m->on_ground ? 1.0f : m->air_steer;
    f32 accel_speed = steer * m->accelerate * m->max_speed * time_step;
    if (accel_speed > add_speed) accel_speed = add_speed;
    m->velocity = ek_vec2_add(m->velocity, ek_vec2_scale(desired_direction, accel_speed));
  }

  // The probe reaches past the rest length so the spring can stretch
  f32 ray_length = m->on_ground ? 2.0f * m->pogo_rest_length : m->pogo_rest_length;
  ek_vec2_t translation = { 0.0f, -ray_length };
  ek_vec2_t origin = ek_vec2_add(m->position, m->capsule.center1);
  character_cast_t cast = { .world = w };
  ek_phys2d_world_cast_ray(w, origin, translation, m->filter, character_cast_cb, &cast);
  m->pogo_origin = origin;
  m->pogo_translation = translation;
  m->pogo_fraction = cast.hit ? cast.fraction : 1.0f;
  m->pogo_hit = cast.hit;

  // No snapping to the ground while still going up
  bool have_ground = cast.hit && cast.normal.y > m->min_ground_normal_y;
  if (!m->on_ground) m->on_ground = have_ground && m->velocity.y <= 0.01f;
  else m->on_ground = have_ground;

  if (!m->on_ground) {
    m->velocity.y -= m->gravity * time_step;
    m->pogo_velocity = 0.0f;
  } else {
    m->velocity.y = 0.0f;
    f32 pogo_current_length = cast.fraction * ray_length;
    f32 offset = pogo_current_length - m->pogo_rest_length;
    m->pogo_velocity = character_spring_damper(m->pogo_hertz, m->pogo_damping_ratio, offset, m->pogo_velocity, time_step);
    ek_phys2d_body_apply_force(w, cast.body, (ek_vec2_t){ 0.0f, -m->pogo_ground_force }, cast.point, true);
  }

  ek_vec2_t target = ek_vec2_add(ek_vec2_add(m->position, ek_vec2_scale(m->velocity, time_step)),
                                 ek_vec2_scale((ek_vec2_t){ 0.0f, 1.0f }, time_step * m->pogo_velocity));
  m->total_iterations = 0u;
  const f32 tolerance = 0.01f;
  // No casts against other movers
  ek_phys_query_filter_t cast_filter = { m->filter.category_bits, m->filter.mask_bits & ~m->filter.category_bits };
  geo_mover_planes_t planes = { m, w };
  for (s32 iteration = 0; iteration < 5; ++iteration) {
    m->plane_count = 0u;
    ek_phys2d_world_collide_mover(w, m->position, &m->capsule, m->filter, geo_mover_plane_cb, &planes);
    ek_phys2d_plane_solver_result_t result = ek_phys2d_solve_planes(ek_vec2_sub(target, m->position), m->planes, m->plane_count, DEMO_LINEAR_SLOP);
    m->total_iterations += result.iteration_count;
    f32 fraction = ek_phys2d_world_cast_mover(w, m->position, &m->capsule, result.translation, cast_filter);
    ek_vec2_t delta = ek_vec2_scale(result.translation, fraction);
    m->position = ek_vec2_add(m->position, delta);
    if (ek_vec2_dot(delta, delta) < tolerance * tolerance) break;
  }
  if (m->push_bodies) geo_mover_push_bodies(m, w);
  // Stop pushing into surfaces so speed can't build up against a wall
  m->velocity = ek_phys2d_clip_vector(m->velocity, m->planes, m->plane_count);
}

typedef struct {
  geo_mover_t mover;
  ek_phys2d_body_h elevator;
  mover_shape_data_t friendly_shape, elevator_shape;
  f32 time;
  bool jump_released, lock_camera;
} geometric_mover_demo_t;

static const c8 *const GEO_MOVER_SVG_LEFT =
  "M -34.395834,201.08333 H 293.68751 v -47.625 h -2.64584 l -10.58333,7.9375 -13.22916,7.9375 -13.24648,5.29167 "
  "-31.73269,7.9375 -21.16667,2.64583 -23.8125,10.58333 -15.875,2e-5 v -3.96875 l -17.19792,2e-5 v 2.64582 l "
  "-17.19791,0 v -1.32292 h -3.96875 v -1.32292 h -3.96875 v -1.32292 h -3.96875 v -1.32291 h -3.96875 v -1.32292 "
  "h -3.96875 v -1.32292 h -3.96875 v -1.32291 l -3.968754,0 v -1.32292 h -3.96875 v -1.32292 h -3.968751 v "
  "-1.32291 h -3.96875 v -1.32292 h -3.96875 v -1.32292 h -3.96875 v -1.32291 h -3.96875 v -1.32292 l -3.96875,0 v "
  "-1.32292 h -3.968751 v -1.32291 h -3.96875 l -2e-6,-1.32294 H 52.916669 L 39.6875,177.27083 h -5.291667 l "
  "-7.937499,5.29167 H 15.875001 l -47.625002,-50.27083 v -26.45834 h -2.645834 l 10e-7,95.25";

static void geometric_mover_create(demo_ctx_t *c) {
  geometric_mover_demo_t *s = DEMO_STATE(geometric_mover_demo_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 20.0f, 9.0f };
  c->camera_zoom = 10.0f;
  geo_mover_init(&s->mover, (ek_vec2_t){ 0.0f, 8.0f },
                 (ek_phys_query_filter_t){ CHARACTER_MOVER_BIT, CHARACTER_STATIC_BIT | CHARACTER_DYNAMIC_BIT | CHARACTER_MOVER_BIT });

  ek_phys2d_body_h ground1 = character_ground(c, (ek_vec2_t){ 0.0f, 0.0f }, "svg", GEO_MOVER_SVG_LEFT, (ek_vec2_t){ -50.0f, -200.0f });
  ek_phys2d_body_h ground2 = character_ground(c, (ek_vec2_t){ 98.0f, 0.0f }, NULL, CHARACTER_SVG_RIGHT, (ek_vec2_t){ 0.0f, -200.0f });

  // A soft capsule the mover walks through, pushed only a little
  {
    s->friendly_shape = (mover_shape_data_t){ .max_push = 0.025f, .clip_velocity = false };
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 32.0f, 4.5f } });
    ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = CHARACTER_MOVER_BIT, .mask_bits = CHARACTER_ALL_BITS }, .user_data = &s->friendly_shape };
    ek_phys2d_shape_create_capsule(w, body, &sd, &s->mover.capsule);
  }
  character_bridge(c, ground1, ground2);
  character_balls(c);
  {
    s->elevator = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_KINEMATIC, .position = { CHARACTER_ELEVATOR_BASE.x, CHARACTER_ELEVATOR_BASE.y - CHARACTER_ELEVATOR_AMPLITUDE } });
    // A small push limit: the elevator would otherwise shove the mover through the floor
    s->elevator_shape = (mover_shape_data_t){ .max_push = 0.1f, .clip_velocity = true };
    ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = CHARACTER_DYNAMIC_BIT, .mask_bits = CHARACTER_ALL_BITS }, .user_data = &s->elevator_shape };
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(2.0f, 0.1f);
    ek_phys2d_shape_create_polygon(w, s->elevator, &sd, &box);
  }
  character_stack(c);
  character_pendulum(c, ground2, (ek_vec2_t){ 160.0f, 5.0f });
  s->jump_released = true;
  s->lock_camera = true;
  s->time = 0.0f;
}

static void geometric_mover_step(demo_ctx_t *c) {
  geometric_mover_demo_t *s = DEMO_STATE(geometric_mover_demo_t, c);
  ek_phys2d_world_t *w = c->world;
  geo_mover_t *m = &s->mover;
  demo_text(c, "left/right/jump = A/D/Space");
  f32 time_step = c->time_step; // 0 when paused
  bool pause = time_step == 0.0f;
  if (time_step > 0.0f) {
    ek_phys2d_body_set_target_transform(w, s->elevator, (ek_phys2d_transform_t){ character_elevator_point(s->time), EK_PHYS2D_ROT_IDENTITY }, time_step, true);
  }
  s->time += time_step;
  demo_world_step(c);
  if (!pause) {
    f32 throttle = 0.0f;
    if (demo_key_down(c, 'A')) throttle -= 1.0f;
    if (demo_key_down(c, 'D')) throttle += 1.0f;
    if (demo_key_down(c, DEMO_KEY_SPACE)) {
      if (s->jump_released && geo_mover_jump(m)) s->jump_released = false;
    } else {
      s->jump_released = true;
    }
    geo_mover_update(m, w, time_step, throttle);
  }

  character_draw_pogo(c, m->pogo_origin, m->pogo_translation, m->pogo_fraction, m->pogo_hit);
  demo_draw_transform(c, (ek_phys2d_transform_t){ m->position, EK_PHYS2D_ROT_IDENTITY });
  for (u32 i = 0u; i < m->plane_count; ++i) {
    ek_phys2d_plane_t plane = m->planes[i].plane;
    ek_vec2_t p1 = ek_vec2_add(m->position, ek_vec2_scale(plane.normal, plane.offset - m->capsule.radius));
    ek_vec2_t p2 = ek_vec2_add(p1, ek_vec2_scale(plane.normal, 0.1f));
    demo_draw_point(c, p1, 5.0f, DEMO_COLOR_YELLOW);
    demo_draw_segment(c, p1, p2, DEMO_COLOR_YELLOW);
  }
  ek_vec2_t p1 = ek_vec2_add(m->position, m->capsule.center1);
  ek_vec2_t p2 = ek_vec2_add(m->position, m->capsule.center2);
  demo_draw_capsule(c, p1, p2, m->capsule.radius, m->on_ground ? DEMO_COLOR_ORANGE : DEMO_COLOR_AQUAMARINE);
  demo_draw_segment(c, m->position, ek_vec2_add(m->position, m->velocity), DEMO_COLOR_PURPLE);
  demo_text(c, "position {} {}", sp_fmt_str(demo_f(c, m->position.x, 2)), sp_fmt_str(demo_f(c, m->position.y, 2)));
  demo_text(c, "velocity {} {}", sp_fmt_str(demo_f(c, m->velocity.x, 2)), sp_fmt_str(demo_f(c, m->velocity.y, 2)));
  demo_text(c, "iterations {}", sp_fmt_uint(m->total_iterations));
  if (s->lock_camera) c->camera_center.x = m->position.x;
}

static const demo_param_t GEOMETRIC_MOVER_PARAMS[] = {
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.jump_speed, "Jump Speed", 0.0f, 40.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.min_speed, "Min Speed", 0.0f, 1.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.max_speed, "Max Speed", 0.0f, 20.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.stop_speed, "Stop Speed", 0.0f, 10.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.accelerate, "Accelerate", 0.0f, 100.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.friction, "Friction", 0.0f, 10.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.gravity, "Gravity", 0.0f, 100.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.air_steer, "Air Steer", 0.0f, 1.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.pogo_hertz, "Pogo Hertz", 0.0f, 30.0f),
  DEMO_PARAM_F32(geometric_mover_demo_t, mover.pogo_damping_ratio, "Pogo Damping", 0.0f, 4.0f),
  DEMO_PARAM_BOOL(geometric_mover_demo_t, mover.push_bodies, "Push Bodies"),
  DEMO_PARAM_BOOL(geometric_mover_demo_t, lock_camera, "Lock Camera"),
};

// ---------------------------------------------------------------------------
// Dynamic mover: a body on a mover joint, held up by a pogo joint

typedef struct {
  ek_vec2_t origin, translation;
  f32 fraction;
  bool hit;
} dyn_mover_probe_t;

typedef struct {
  f32 jump_speed, max_speed, min_speed, stop_speed, accelerate;
  f32 air_steer;               // the fraction of ground acceleration available in the air
  f32 friction;                // 1/time
  f32 gravity_scale;           // a character falls faster than the world; sizes the pogo forces
  f32 max_ground_force, max_air_force; // the mover joint's budget; small in the air to keep momentum
  f32 pogo_rest_length, pogo_hertz, pogo_damping_ratio;
  f32 pogo_compression_scale, pogo_tension_scale; // pogo force limits in mover weights
  bool enable_side_pogo;       // two more rays when the centre one misses
  u32 platform_material_id;    // the pogo rides kinematic bodies with this material
  f32 min_ground_normal_y;
  ek_phys2d_capsule_t capsule;
  ek_phys_filter_t filter;
  ek_phys2d_body_h ground, body;
  ek_phys2d_joint_h mover_joint, pogo_joint;
  character_cast_t cast;
  ek_vec2_t velocity;
  bool on_ground;  // friction, the mover's force and the pogo's step-down reach
  bool walkable;   // air steer
  bool jumping;    // keeps the pogo from pulling down
  s32 jump_ticks;
  f32 pogo_impulse, pogo_velocity, pogo_length; // across the pogo joint's rebuilds
  dyn_mover_probe_t probes[3];
  s32 probe_count, selected_probe;
} dyn_mover_t;

static void dyn_mover_create_joint(dyn_mover_t *m, ek_phys2d_world_t *w, ek_phys2d_body_h base, ek_vec2_t max_force) {
  m->mover_joint = ek_phys2d_joint_create_mover(w, &(ek_phys2d_mover_joint_desc_t){
    .base = { .body_a = base, .body_b = m->body, .collide_connected = true },
    .linear_velocity = m->velocity, .max_velocity_force = max_force });
}

static void dyn_mover_create(dyn_mover_t *m, ek_phys2d_world_t *w, ek_vec2_t position, ek_phys_filter_t filter, u32 platform_material_id,
                             bool enable_pre_solve_events) {
  *m = (dyn_mover_t){
    .jump_speed = 7.0f, .max_speed = 6.0f, .min_speed = 0.1f, .stop_speed = 3.0f, .accelerate = 20.0f, .air_steer = 0.5f,
    .friction = 8.0f, .gravity_scale = 1.5f, .max_ground_force = 70.0f, .max_air_force = 20.0f,
    .pogo_rest_length = 0.9f, .pogo_hertz = 5.0f, .pogo_damping_ratio = 0.8f, .pogo_compression_scale = 100.0f,
    .pogo_tension_scale = 100.0f, .platform_material_id = platform_material_id, .min_ground_normal_y = 0.7f,
    .capsule = { { 0.0f, -0.5f }, { 0.0f, 0.5f }, 0.3f }, .filter = filter,
  };
  m->ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  // The position is the capsule's centre
  m->body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = position, .gravity_scale = m->gravity_scale, .fixed_rotation = true, .disable_sleep = true, .name = "mover" });
  // The mover and pogo joints do all the moving: surface friction would fight them
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .zero_friction = true, .filter = filter, .enable_pre_solve_events = enable_pre_solve_events };
  ek_phys2d_shape_create_capsule(w, m->body, &sd, &m->capsule);
  dyn_mover_create_joint(m, w, m->ground, (ek_vec2_t){ m->max_ground_force, 0.0f });
}

static bool dyn_mover_jump(dyn_mover_t *m, ek_phys2d_world_t *w) {
  if (!m->on_ground || !m->walkable) return false;
  f32 surface_velocity = 0.0f;
  if (ek_phys2d_body_valid(w, m->cast.body)) surface_velocity = ek_phys2d_body_get_world_point_velocity(w, m->cast.body, m->cast.point).y;
  f32 mass = ek_phys2d_body_get_mass(w, m->body);
  f32 vy = ek_phys2d_body_get_linear_velocity(w, m->body).y;
  // Take away the pogo's velocity, add the surface's
  f32 dv = EK_MAX(0.0f, m->jump_speed - vy) + surface_velocity;
  ek_phys2d_body_apply_linear_impulse_to_center(w, m->body, (ek_vec2_t){ 0.0f, mass * dv }, true);
  // No pogo step-down on the next update
  m->on_ground = false;
  m->walkable = false;
  m->jumping = true;
  m->jump_ticks = 0;
  return true;
}

static void dyn_mover_update(dyn_mover_t *m, ek_phys2d_world_t *w, f32 time_step, f32 throttle, f32 speed_scale) {
  // Reach further on the ground so the spring finds it over a step
  f32 step_down_length = m->pogo_rest_length;
  f32 ray_length = m->on_ground ? m->pogo_rest_length + step_down_length : m->pogo_rest_length;
  ek_vec2_t translation = { 0.0f, -ray_length };
  ek_vec2_t position = ek_phys2d_body_get_position(w, m->body);
  ek_vec2_t origin = ek_vec2_add(position, m->capsule.center1);
  ek_phys_query_filter_t query_filter = { m->filter.category_bits, m->filter.mask_bits };
  m->cast = (character_cast_t){ .world = w };
  ek_phys2d_world_cast_ray(w, origin, translation, query_filter, character_cast_cb, &m->cast);
  m->probes[0] = (dyn_mover_probe_t){ origin, translation, m->cast.hit ? m->cast.fraction : 1.0f, m->cast.hit };
  m->probe_count = 1;
  m->selected_probe = 0;

  ek_vec2_t pogo_offset = { 0.0f, 0.0f };
  if (!m->cast.hit && m->enable_side_pogo) {
    f32 direction = ek_phys2d_body_get_linear_velocity(w, m->body).x < 0.0f ? -1.0f : 1.0f;
    ek_vec2_t offsets[2] = { { direction * m->capsule.radius, 0.0f }, { -direction * m->capsule.radius, 0.0f } };
    f32 best_displacement = FLT_MAX;
    for (u32 k = 0u; k < 2u; ++k) {
      character_cast_t result = { .world = w };
      ek_vec2_t side_origin = ek_vec2_add(origin, offsets[k]);
      ek_phys2d_world_cast_ray(w, side_origin, translation, query_filter, character_cast_cb, &result);
      m->probes[m->probe_count] = (dyn_mover_probe_t){ side_origin, translation, result.hit ? result.fraction : 1.0f, result.hit };
      // The hit that moves the mover least
      if (result.hit) {
        f32 displacement = ek_absf(result.fraction * ray_length - m->pogo_rest_length);
        if (displacement < best_displacement) {
          best_displacement = displacement;
          m->cast = result;
          m->selected_probe = m->probe_count;
          pogo_offset = offsets[k];
        }
      }
      m->probe_count += 1;
    }
  }

  // Does the jump end? A few ticks to leave the ground, then it ends when the character comes back to it
  if (m->jumping) {
    m->jump_ticks += 1;
    if (m->jump_ticks > 2 && m->cast.hit && ek_vec2_dot(m->velocity, m->cast.normal) <= 0.0f) m->jumping = false;
  }
  if (m->cast.hit) {
    m->on_ground = !m->jumping; // the cast can still hit while jumping
    m->walkable = m->cast.normal.y >= m->min_ground_normal_y; // too steep to walk?
  } else {
    m->on_ground = false;
    m->walkable = false;
  }

  // The mover joint holds on to a moving platform: it acts like friction
  ek_phys2d_body_h base = m->ground;
  if (m->cast.hit && m->platform_material_id != 0u && m->cast.user_material_id == m->platform_material_id &&
      ek_phys2d_body_get_type(w, m->cast.body) == EK_PHYS_KINEMATIC) {
    base = m->cast.body;
  }
  if (ek_phys2d_joint_get_body_a(w, m->mover_joint).v != base.v) {
    ek_vec2_t max_force = ek_phys2d_mover_get_max_velocity_force(w, m->mover_joint);
    ek_phys2d_joint_destroy(w, m->mover_joint, true);
    dyn_mover_create_joint(m, w, base, max_force);
  }
  m->velocity = ek_vec2_sub(ek_phys2d_body_get_linear_velocity(w, m->body), ek_phys2d_body_get_linear_velocity(w, base));

  // Friction
  if (m->on_ground) {
    f32 speed = ek_vec2_length(m->velocity);
    if (speed < m->min_speed) {
      m->velocity.x = 0.0f;
    } else {
      f32 control = speed < m->stop_speed ? m->stop_speed : speed;
      f32 drop = control * m->friction * time_step;
      f32 new_speed = EK_MAX(0.0f, speed - drop);
      m->velocity.x *= new_speed / speed;
    }
  }

  // The mover's force
  if (m->on_ground) ek_phys2d_mover_set_max_velocity_force(w, m->mover_joint, (ek_vec2_t){ m->walkable ? m->max_ground_force : 0.0f, 0.0f });
  else ek_phys2d_mover_set_max_velocity_force(w, m->mover_joint, (ek_vec2_t){ m->max_air_force, 0.0f });

  f32 max_speed = speed_scale * m->max_speed;
  ek_vec2_t desired_velocity = { max_speed * throttle, 0.0f };
  f32 desired_speed;
  ek_vec2_t desired_direction = ek_phys2d_get_length_and_normalize(&desired_speed, desired_velocity);
  if (desired_speed > max_speed) desired_speed = max_speed;

  // Accelerate
  f32 current_speed = ek_vec2_dot(m->velocity, desired_direction);
  f32 add_speed = desired_speed - current_speed;
  if (add_speed > 0.0f) {
    f32 steer = m->walkable ? 1.0f : m->air_steer;
    f32 accel_speed = steer * m->accelerate * max_speed * time_step;
    if (accel_speed > add_speed) accel_speed = add_speed;
    m->velocity.x += accel_speed * desired_direction.x;
  }

  // The pogo joint is rebuilt every step: it may land on another body
  if (ek_phys2d_joint_valid(w, m->pogo_joint)) {
    m->pogo_length = ek_phys2d_pogo_get_current_length(w, m->pogo_joint);
    m->pogo_impulse = ek_phys2d_pogo_get_impulse(w, m->pogo_joint);
    m->pogo_velocity = ek_phys2d_pogo_get_current_speed(w, m->pogo_joint);
    ek_phys2d_joint_destroy(w, m->pogo_joint, true);
    m->pogo_joint = (ek_phys2d_joint_h){ 0 };
  }
  if (m->cast.hit) {
    f32 mover_mass = ek_phys2d_body_get_mass(w, m->body);
    f32 mover_weight = m->gravity_scale * ek_vec2_length(ek_phys2d_world_get_gravity(w)) * mover_mass;
    m->pogo_joint = ek_phys2d_joint_create_pogo(w, &(ek_phys2d_pogo_joint_desc_t){
      .base = { .body_a = m->cast.body, .body_b = m->body, .collide_connected = true,
                .local_frame_a = { .p = ek_phys2d_body_local_point(w, m->cast.body, m->cast.point) },
                .local_frame_b = { .p = ek_vec2_add(m->capsule.center1, pogo_offset) } },
      .normal = m->cast.normal, .rest_length = m->pogo_rest_length, .hertz = m->pogo_hertz, .damping_ratio = m->pogo_damping_ratio,
      .max_compression_force = m->pogo_compression_scale * mover_weight,
      // Warm started from the joint just destroyed
      .impulse = m->pogo_impulse, .velocity = m->pogo_velocity,
      // Jumping, the pogo doesn't pull down; otherwise it pulls at a multiple of the weight
      .max_tension_force = m->jumping ? 0.0f : m->pogo_tension_scale * mover_weight });
  } else {
    m->pogo_impulse = 0.0f;
    m->pogo_velocity = 0.0f;
  }
  ek_phys2d_mover_set_linear_velocity(w, m->mover_joint, m->velocity);
}

#define DYN_MOVER_PLATFORMS 2
#define DYN_MOVER_PLATFORM_MATERIAL 1u

typedef struct {
  ek_vec2_t base;
  f32 amplitude, rate;
} dyn_mover_platform_t;

static const dyn_mover_platform_t DYN_MOVER_PLATFORM_PATHS[DYN_MOVER_PLATFORMS] = {
  { { 127.0f, 14.0f }, 5.5f, 0.5f },
  { { 144.0f, 14.0f }, 4.5f, 0.8f },
};

typedef struct {
  dyn_mover_t mover;
  ek_phys2d_body_h elevator, platforms[DYN_MOVER_PLATFORMS];
  f32 time;
  bool jump_released, lock_camera;
} dynamic_mover_demo_t;

static const c8 *const DYN_MOVER_SVG_LEFT =
  "M -34.395834,201.08333 H 293.68751 v -47.625 h -2.64584 l -10.58333,7.9375 -13.22916,7.9375 -13.24648,5.29167 "
  "-31.73269,7.9375 -21.16667,2.64583 -23.8125,13.22919 -15.875,2e-5 0,-6.61461 -17.19792,2e-5 v 2.64582 h "
  "-17.19791 v -1.32292 h -3.96875 v -1.32292 h -3.96875 v -1.32292 h -3.96875 v -1.32291 h -3.96875 v -1.32292 h "
  "-3.96875 v -1.32292 h -3.96875 v -1.32291 h -3.968754 v -1.32292 h -3.96875 v -1.32292 h -3.968751 v -1.32291 h "
  "-3.96875 v -1.32292 h -3.96875 v -1.32292 h -3.96875 v -1.32291 h -3.96875 v -1.32292 h -3.96875 v -1.32292 h "
  "-3.968751 v -1.32291 h -3.96875 l -2e-6,-1.32294 H 52.916669 L 39.6875,177.27083 h -5.291667 l "
  "-7.937499,5.29167 H 15.875001 l -47.625002,-50.27083 v -26.45834 h -2.645834 l 10e-7,95.25";

// The elevator is one-way for the mover: contacts pushing the mover down through it are dropped.
static bool dyn_mover_one_way(const dynamic_mover_demo_t *s, const ek_phys2d_world_t *w, ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, ek_vec2_t normal) {
  u32 a = ek_phys2d_shape_get_body(w, shape_a).v, b = ek_phys2d_shape_get_body(w, shape_b).v;
  if (a == s->elevator.v && b == s->mover.body.v) return normal.y >= 0.0f;
  if (a == s->mover.body.v && b == s->elevator.v) return normal.y <= 0.0f;
  return true;
}

typedef struct {
  const dynamic_mover_demo_t *demo;
  const ek_phys2d_world_t *world;
} dyn_mover_callback_t;

static bool dyn_mover_pre_solve(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, const ek_phys2d_manifold_t *manifold, void *ctx) {
  const dyn_mover_callback_t *cb = ctx;
  return dyn_mover_one_way(cb->demo, cb->world, shape_a, shape_b, manifold->normal);
}

static bool dyn_mover_pre_continuous(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  (void)point;
  (void)fraction;
  const dyn_mover_callback_t *cb = ctx;
  return dyn_mover_one_way(cb->demo, cb->world, shape_a, shape_b, normal);
}

static void dynamic_mover_create(demo_ctx_t *c) {
  dynamic_mover_demo_t *s = DEMO_STATE(dynamic_mover_demo_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 20.0f, 9.0f };
  c->camera_zoom = 10.0f;
  // The mover the player drives
  dyn_mover_create(&s->mover, w, (ek_vec2_t){ 0.0f, 8.0f },
                   (ek_phys_filter_t){ .category_bits = CHARACTER_MOVER_BIT, .mask_bits = CHARACTER_STATIC_BIT | CHARACTER_DYNAMIC_BIT },
                   DYN_MOVER_PLATFORM_MATERIAL, true);

  ek_phys2d_body_h ground1 = character_ground(c, (ek_vec2_t){ 0.0f, 0.0f }, "svg", DYN_MOVER_SVG_LEFT, (ek_vec2_t){ -50.0f, -200.0f });
  ek_phys2d_body_h ground2 = character_ground(c, (ek_vec2_t){ 98.0f, 0.0f }, NULL, CHARACTER_SVG_RIGHT, (ek_vec2_t){ 0.0f, -200.0f });
  character_bridge(c, ground1, ground2);
  character_balls(c);
  {
    s->elevator = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_KINEMATIC, .position = { CHARACTER_ELEVATOR_BASE.x, CHARACTER_ELEVATOR_BASE.y - CHARACTER_ELEVATOR_AMPLITUDE } });
    ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = CHARACTER_DYNAMIC_BIT, .mask_bits = CHARACTER_ALL_BITS } };
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(2.0f, 0.1f);
    ek_phys2d_shape_create_polygon(w, s->elevator, &sd, &box);
  }
  // Ledges between the moving platforms
  {
    ek_phys2d_body_h ledge = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(2.95f, 0.25f, (ek_vec2_t){ 117.05f, 13.85f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, ledge, NULL, &box);
    box = ek_phys2d_poly_offset_box(2.0f, 0.25f, (ek_vec2_t){ 136.0f, 13.85f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, ledge, NULL, &box);
    box = ek_phys2d_poly_offset_box(1.75f, 0.25f, (ek_vec2_t){ 151.75f, 13.85f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, ledge, NULL, &box);
  }
  for (u32 i = 0u; i < DYN_MOVER_PLATFORMS; ++i) {
    s->platforms[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .position = DYN_MOVER_PLATFORM_PATHS[i].base });
    ek_phys2d_shape_desc_t sd = {
      .filter = { .category_bits = CHARACTER_DYNAMIC_BIT, .mask_bits = CHARACTER_ALL_BITS },
      .material = { .user_material_id = DYN_MOVER_PLATFORM_MATERIAL },
    };
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.5f, 0.1f);
    ek_phys2d_shape_create_polygon(w, s->platforms[i], &sd, &box);
  }
  character_stack(c);
  character_pendulum(c, ground2, (ek_vec2_t){ 160.0f, 4.0f });

  // One-way collision on the elevator
  dyn_mover_callback_t *cb = EK_PUSH(c->arena, dyn_mover_callback_t);
  *cb = (dyn_mover_callback_t){ s, w };
  ek_phys2d_world_set_pre_solve(w, dyn_mover_pre_solve, cb);
  ek_phys2d_world_set_pre_continuous(w, dyn_mover_pre_continuous, cb);
  s->jump_released = true;
  s->lock_camera = true;
  s->time = 0.0f;
}

enum { DYN_MOVER_P_GRAVITY_SCALE = 6 };

static void dynamic_mover_changed(demo_ctx_t *c, u32 param) {
  dynamic_mover_demo_t *s = DEMO_STATE(dynamic_mover_demo_t, c);
  if (param == DYN_MOVER_P_GRAVITY_SCALE) ek_phys2d_body_set_gravity_scale(c->world, s->mover.body, s->mover.gravity_scale);
}

static void dynamic_mover_step(demo_ctx_t *c) {
  dynamic_mover_demo_t *s = DEMO_STATE(dynamic_mover_demo_t, c);
  ek_phys2d_world_t *w = c->world;
  dyn_mover_t *m = &s->mover;
  demo_text(c, "left/right/jump/sprint/walk = A/D/Space/Shift/Ctrl");
  f32 time_step = c->time_step; // 0 when paused
  bool pause = time_step == 0.0f;
  if (time_step > 0.0f) {
    ek_phys2d_body_set_target_transform(w, s->elevator, (ek_phys2d_transform_t){ character_elevator_point(s->time), EK_PHYS2D_ROT_IDENTITY }, time_step, true);
    for (u32 i = 0u; i < DYN_MOVER_PLATFORMS; ++i) {
      const dyn_mover_platform_t *p = &DYN_MOVER_PLATFORM_PATHS[i];
      ek_vec2_t point = { p->amplitude * ek_sinf(p->rate * s->time) + p->base.x, p->base.y };
      ek_phys2d_body_set_target_transform(w, s->platforms[i], (ek_phys2d_transform_t){ point, EK_PHYS2D_ROT_IDENTITY }, time_step, true);
    }
  }
  s->time += time_step;
  if (!pause) {
    f32 throttle = 0.0f;
    if (demo_key_down(c, 'A')) throttle -= 1.0f;
    if (demo_key_down(c, 'D')) throttle += 1.0f;
    f32 speed_scale = 1.0f;
    if (demo_key_down(c, DEMO_KEY_LEFT_CONTROL) || demo_key_down(c, DEMO_KEY_RIGHT_CONTROL)) speed_scale = 0.25f;
    else if (demo_key_down(c, DEMO_KEY_LEFT_SHIFT) || demo_key_down(c, DEMO_KEY_RIGHT_SHIFT)) speed_scale = 1.5f;
    if (demo_key_down(c, DEMO_KEY_SPACE)) {
      if (s->jump_released && dyn_mover_jump(m, w)) s->jump_released = false;
    } else {
      s->jump_released = true;
    }
    dyn_mover_update(m, w, time_step, throttle, speed_scale);
  }
  demo_world_step(c);

  for (s32 i = 0; i < m->probe_count; ++i) {
    const dyn_mover_probe_t *probe = &m->probes[i];
    character_draw_pogo(c, probe->origin, probe->translation, probe->fraction, probe->hit && i == m->selected_probe);
  }
  ek_vec2_t position = ek_phys2d_body_get_position(w, m->body);
  demo_draw_segment(c, position, ek_vec2_add(position, m->velocity), m->on_ground ? DEMO_COLOR_ORANGE : DEMO_COLOR_AQUAMARINE);
  demo_text(c, "position {} {}", sp_fmt_str(demo_f(c, position.x, 2)), sp_fmt_str(demo_f(c, position.y, 2)));
  demo_text(c, "velocity {} {}", sp_fmt_str(demo_f(c, m->velocity.x, 2)), sp_fmt_str(demo_f(c, m->velocity.y, 2)));
  demo_text(c, "pogo: impulse {}, velocity {}", sp_fmt_str(demo_f(c, m->pogo_impulse, 3)), sp_fmt_str(demo_f(c, m->pogo_velocity, 3)));
  demo_text(c, "pogo: length = {}/{}", sp_fmt_str(demo_f(c, m->pogo_length, 2)), sp_fmt_str(demo_f(c, m->pogo_rest_length, 2)));
  demo_text(c, "on ground: {}", sp_fmt_int(m->on_ground ? 1 : 0));
  f32 normal_y = m->cast.hit ? m->cast.normal.y : 0.0f;
  demo_text(c, "walkable: {}, normal y: {}/{}", sp_fmt_int(m->walkable ? 1 : 0), sp_fmt_str(demo_f(c, normal_y, 3)), sp_fmt_str(demo_f(c, m->min_ground_normal_y, 3)));
  demo_text(c, "jumping/ticks: {}/{}", sp_fmt_int(m->jumping ? 1 : 0), sp_fmt_int(m->jump_ticks));
  if (s->lock_camera) c->camera_center.x = position.x;
}

static const demo_param_t DYNAMIC_MOVER_PARAMS[] = {
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.jump_speed, "Jump Speed", 0.0f, 40.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.min_speed, "Min Speed", 0.0f, 1.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.max_speed, "Max Speed", 0.0f, 20.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.stop_speed, "Stop Speed", 0.0f, 10.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.accelerate, "Accelerate", 0.0f, 100.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.friction, "Friction", 0.0f, 10.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.gravity_scale, "Gravity Scale", 0.0f, 4.0f), // DYN_MOVER_P_GRAVITY_SCALE
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.air_steer, "Air Steer", 0.0f, 1.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.pogo_hertz, "Pogo Hertz", 0.0f, 30.0f),
  DEMO_PARAM_F32(dynamic_mover_demo_t, mover.pogo_damping_ratio, "Pogo Damping", 0.0f, 4.0f),
  DEMO_PARAM_BOOL(dynamic_mover_demo_t, mover.enable_side_pogo, "Side Pogo"),
  DEMO_PARAM_BOOL(dynamic_mover_demo_t, lock_camera, "Lock Camera"),
};

// ---------------------------------------------------------------------------
// Ghost culling (https://briansemrau.github.io/dealing-with-ghost-collisions/): two boxes slide across rows of tiles;
// the lower one's pre-solve drops the short face contacts at tile seams (overlap slop, not a wall), and its
// pre-continuous skips sideways hits on floor tiles (CCD keeps velocity but loses time: a stutter).

#define GHOST_FLOOR_MATERIAL 42u

typedef struct {
  ek_phys2d_body_h players[2];
  sp_atomic_s32_t rejected; // pre-solve runs on every lane
  f32 speed;
} ghost_culling_t;

typedef struct {
  ghost_culling_t *demo;
  const ek_phys2d_world_t *world;
} ghost_culling_callback_t;

static bool ghost_culling_pre_solve(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, const ek_phys2d_manifold_t *manifold, void *ctx) {
  const ghost_culling_callback_t *cb = ctx;
  ghost_culling_t *s = cb->demo;
  if (manifold->point_count != 2u) return true;
  ek_vec2_t normal = manifold->normal;
  if (ek_phys2d_shape_get_body(cb->world, shape_a).v != s->players[1].v) {
    if (ek_phys2d_shape_get_body(cb->world, shape_b).v != s->players[1].v) return true;
    normal = (ek_vec2_t){ -normal.x, -normal.y };
  }
  ek_vec2_t velocity = ek_phys2d_body_get_linear_velocity(cb->world, s->players[1]);
  if (ek_vec2_dot(normal, velocity) < 0.0f) return true;
  // A short face contact is overlap slop at a tile seam, not a wall
  f32 contact_area = ek_vec2_length(ek_vec2_sub(manifold->points[1].anchor_a, manifold->points[0].anchor_a));
  if (contact_area < 4.0f * DEMO_LINEAR_SLOP) {
    sp_atomic_s32_add(&s->rejected, 1, SP_ATOMIC_RELAXED);
    return false;
  }
  return true;
}

// CCD has no full manifold, so no contact area: skip sideways hits against floor tiles (their material) instead
static bool ghost_culling_pre_continuous(ek_phys2d_shape_h shape_a, ek_phys2d_shape_h shape_b, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *ctx) {
  (void)point;
  (void)fraction;
  const ghost_culling_callback_t *cb = ctx;
  if (ek_absf(normal.y) > 0.1f) return true;
  ek_phys2d_shape_h floor;
  if (ek_phys2d_shape_get_body(cb->world, shape_a).v == cb->demo->players[1].v) floor = shape_b;
  else if (ek_phys2d_shape_get_body(cb->world, shape_b).v == cb->demo->players[1].v) floor = shape_a;
  else return true;
  return ek_phys2d_shape_get_user_material(cb->world, floor) != GHOST_FLOOR_MATERIAL;
}

static void ghost_culling_launch(demo_ctx_t *c, ghost_culling_t *s) {
  ek_phys2d_world_t *w = c->world;
  sp_atomic_s32_store(&s->rejected, 0, SP_ATOMIC_RELAXED);
  const f32 surface_heights[2] = { 3.0f, 0.0f };
  for (u32 i = 0u; i < 2u; ++i) {
    if (s->players[i].v != 0u) ek_phys2d_body_destroy(w, s->players[i]);
    s->players[i] = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { -9.0f, surface_heights[i] + 0.5f }, .linear_velocity = { s->speed, 0.0f }, .fixed_rotation = true,
      .disable_contact_recycling = true }); // pre-solve must see a fresh manifold at every tile seam
    ek_phys2d_shape_desc_t sd = { .density = 1.0f, .zero_friction = true, .enable_pre_solve_events = i == 1u };
    ek_phys2d_polygon_t player = ek_phys2d_poly_box(0.5f, 0.5f);
    ek_phys2d_shape_create_polygon(w, s->players[i], &sd, &player);
  }
}

static void ghost_culling_create(demo_ctx_t *c) {
  ghost_culling_t *s = DEMO_STATE(ghost_culling_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 1.5f };
  c->camera_zoom = 12.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  const f32 surface_heights[2] = { 3.0f, 0.0f };
  for (u32 k = 0u; k < 2u; ++k) {
    f32 surface_height = surface_heights[k];
    for (s32 i = 0; i < 10; ++i) {
      f32 x = -9.0f + 2.0f * (f32)i;
      ek_phys2d_polygon_t tile = ek_phys2d_poly_offset_box(1.0f, 0.25f, (ek_vec2_t){ x, surface_height - 0.25f }, EK_PHYS2D_ROT_IDENTITY);
      // The horizontal tiles carry a material of their own
      ek_phys2d_shape_desc_t sd = { .zero_friction = true, .material = {
        .user_material_id = GHOST_FLOOR_MATERIAL, .custom_color = character_color(i % 2 == 0 ? DEMO_COLOR_GRAY : DEMO_COLOR_DARK_GRAY) } };
      ek_phys2d_shape_create_polygon(w, ground, &sd, &tile);
    }
    ek_phys2d_polygon_t wall = ek_phys2d_poly_offset_box(0.25f, 1.25f, (ek_vec2_t){ 10.25f, surface_height + 1.25f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_desc_t sd = { .zero_friction = true, .material = { .custom_color = character_color(DEMO_COLOR_DARK_GRAY) } };
    ek_phys2d_shape_create_polygon(w, ground, &sd, &wall);
  }
  s->speed = 20.0f;
  s->players[0] = s->players[1] = (ek_phys2d_body_h){ 0 };
  ghost_culling_callback_t *cb = EK_PUSH(c->arena, ghost_culling_callback_t);
  *cb = (ghost_culling_callback_t){ s, w };
  ek_phys2d_world_set_pre_solve(w, ghost_culling_pre_solve, cb);
  ek_phys2d_world_set_pre_continuous(w, ghost_culling_pre_continuous, cb);
  ghost_culling_launch(c, s);
}

enum { GHOST_CULLING_P_SPEED, GHOST_CULLING_P_LAUNCH };

static void ghost_culling_changed(demo_ctx_t *c, u32 param) {
  if (param == GHOST_CULLING_P_LAUNCH) ghost_culling_launch(c, DEMO_STATE(ghost_culling_t, c));
}

static void ghost_culling_step(demo_ctx_t *c) {
  ghost_culling_t *s = DEMO_STATE(ghost_culling_t, c);
  demo_world_step(c);
  demo_draw_string(c, (ek_vec2_t){ -9.8f, 4.2f }, DEMO_COLOR_WHITE, "unfiltered");
  demo_draw_string(c, (ek_vec2_t){ -9.8f, 1.2f }, DEMO_COLOR_WHITE, "shallow contacts rejected");
  demo_text(c, "Rejected contacts: {}", sp_fmt_int(sp_atomic_s32_load(&s->rejected, SP_ATOMIC_RELAXED)));
  for (u32 i = 0u; i < 2u; ++i) {
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(c->world, s->players[i]);
    demo_text(c, "player {} velocity.x = {}", sp_fmt_uint(i), sp_fmt_str(demo_f(c, v.x, 3)));
  }
}

static const demo_param_t GHOST_CULLING_PARAMS[] = {
  DEMO_PARAM_F32(ghost_culling_t, speed, "Speed", 1.0f, 100.0f),
  DEMO_PARAM_BUTTON("Launch"),
};

// ---------------------------------------------------------------------------

static const demo_def_t DEMO_GEOMETRIC_MOVER = {
  .category = "Character", .name = "Geometric Mover",
  .help = "A capsule moved by casts and collision planes. A/D walk, Space jumps; it pushes crates and rides the elevator.",
  .keys = "AD ", .state_size = sizeof(geometric_mover_demo_t), .params = DEMO_PARAMS(GEOMETRIC_MOVER_PARAMS),
  .create = geometric_mover_create, .step = geometric_mover_step,
};
static const demo_def_t DEMO_DYNAMIC_MOVER = {
  .category = "Character", .name = "Dynamic Mover",
  .help = "A body on a mover joint and a pogo. A/D walk, Space jumps, Shift sprints, Ctrl walks; platforms carry it.",
  .keys = "AD ", .state_size = sizeof(dynamic_mover_demo_t), .params = DEMO_PARAMS(DYNAMIC_MOVER_PARAMS),
  .create = dynamic_mover_create, .step = dynamic_mover_step, .changed = dynamic_mover_changed,
};
static const demo_def_t DEMO_GHOST_CULLING = {
  .category = "Character", .name = "Ghost Culling",
  .help = "Two boxes slide over tiles: the lower one drops the ghost contacts at the seams in pre-solve.",
  .state_size = sizeof(ghost_culling_t), .params = DEMO_PARAMS(GHOST_CULLING_PARAMS),
  .create = ghost_culling_create, .step = ghost_culling_step, .changed = ghost_culling_changed,
};
