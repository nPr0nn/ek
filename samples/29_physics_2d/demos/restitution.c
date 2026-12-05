// Restitution: bounces measured by height, rebound speed and energy. Restitution is approximate, since contacts are
// speculative. Varying, Single Box, Single Circle, Circle Stack, Restitution Propagation, Box, Rotated Box, Two Box and
// Circle Restitution.

// Kinetic (linear and angular) and potential energy of some bodies.
static void restitution_energy(demo_ctx_t *c, const ek_phys2d_body_h *bodies, u32 count, f32 *linear, f32 *angular, f32 *potential) {
  ek_vec2_t gravity = ek_phys2d_world_get_gravity(c->world);
  f32 linear_sum = 0.0f, angular_sum = 0.0f, potential_sum = 0.0f;
  for (u32 i = 0u; i < count; ++i) {
    ek_phys2d_mass_data_t md = ek_phys2d_body_get_mass_data(c->world, bodies[i]);
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(c->world, bodies[i]);
    f32 w = ek_phys2d_body_get_angular_velocity(c->world, bodies[i]);
    linear_sum += 0.5f * md.mass * ek_vec2_dot(v, v);
    angular_sum += 0.5f * md.inertia * w * w;
    potential_sum -= md.mass * ek_vec2_dot(gravity, ek_phys2d_body_get_world_center(c->world, bodies[i]));
  }
  *linear = linear_sum;
  *angular = angular_sum;
  *potential = potential_sum;
}

static f32 restitution_total(demo_ctx_t *c, const ek_phys2d_body_h *bodies, u32 count) {
  f32 linear, angular, potential;
  restitution_energy(c, bodies, count, &linear, &angular, &potential);
  return linear + angular + potential;
}

// The three energy lines every measuring demo prints; returns the total and raises the peak.
static void restitution_energy_text(demo_ctx_t *c, const ek_phys2d_body_h *bodies, u32 count, f32 start, f32 *peak) {
  f32 linear, angular, potential;
  restitution_energy(c, bodies, count, &linear, &angular, &potential);
  f32 total = linear + angular + potential;
  *peak = EK_MAX(*peak, total);
  f32 scale = start != 0.0f ? 100.0f / start : 0.0f;
  demo_text(c, "kinetic   = {} J linear + {} J angular", sp_fmt_str(demo_f(c, linear, 3)), sp_fmt_str(demo_f(c, angular, 3)));
  demo_text(c, "potential = {} J", sp_fmt_str(demo_f(c, potential, 3)));
  demo_text(c, "total     = {} J ({}% of start, peak {}%)", sp_fmt_str(demo_f(c, total, 3)), sp_fmt_str(demo_f(c, scale * total, 2)),
            sp_fmt_str(demo_f(c, scale * *peak, 2)));
}

// A body name: the restitution with two decimals.
static void restitution_name(demo_ctx_t *c, f32 restitution, c8 out[32]) {
  sp_str_t text = demo_f(c, restitution, 2);
  u32 n = text.len < 31u ? (u32)text.len : 31u;
  for (u32 i = 0u; i < n; ++i) out[i] = text.data[i];
  out[n] = 0;
}

// ---------------------------------------------------------------------------
// Varying: 40 circles or boxes, restitution 0 to 1, dropped from 40 m.

#define VARYING_COUNT 40

typedef struct {
  ek_phys2d_body_h bodies[VARYING_COUNT];
  s32 shape_type; // 0 circle, 1 box
} varying_restitution_t;

static void varying_restitution_bodies(demo_ctx_t *c, varying_restitution_t *s) {
  for (u32 i = 0u; i < VARYING_COUNT; ++i) {
    if (s->bodies[i].v != 0u) ek_phys2d_body_destroy(c->world, s->bodies[i]);
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
  }
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .zero_friction = true };
  f32 dr = 1.0f / (f32)(VARYING_COUNT > 1 ? VARYING_COUNT - 1 : 1);
  f32 x = -1.0f * (f32)(VARYING_COUNT - 1);
  for (u32 i = 0u; i < VARYING_COUNT; ++i) {
    c8 name[32];
    restitution_name(c, sd.material.restitution, name);
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, 40.0f }, .name = name });
    s->bodies[i] = body;
    if (s->shape_type == 0) ek_phys2d_shape_create_circle(c->world, body, &sd, &circle);
    else ek_phys2d_shape_create_polygon(c->world, body, &sd, &box);
    sd.material.restitution += dr;
    x += 2.0f;
  }
}

static void varying_restitution_create(demo_ctx_t *c) {
  varying_restitution_t *s = DEMO_STATE(varying_restitution_t, c);
  c->camera_center = (ek_vec2_t){ 4.0f, 17.0f };
  c->camera_zoom = 27.5f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  f32 h = 1.0f * VARYING_COUNT;
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -h, 0.0f }, { h, 0.0f } });
  s->shape_type = 0;
  varying_restitution_bodies(c, s);
}

static void varying_restitution_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  varying_restitution_bodies(c, DEMO_STATE(varying_restitution_t, c));
}

static void varying_restitution_step(demo_ctx_t *c) {
  demo_world_step(c);
  f32 h = 1.0f * VARYING_COUNT;
  demo_draw_segment(c, (ek_vec2_t){ -h, 40.5f }, (ek_vec2_t){ h, 40.5f }, DEMO_COLOR_RED);
}

static const c8 *const VARYING_SHAPES[] = { "Circle", "Box" };
static const demo_param_t VARYING_RESTITUTION_PARAMS[] = {
  DEMO_PARAM_CHOICE(varying_restitution_t, shape_type, "Shape", VARYING_SHAPES),
  DEMO_PARAM_BUTTON("Reset"),
};

// ---------------------------------------------------------------------------
// Single Box and Single Circle: one body with restitution 1, its highest point since the last hit and its energy.

typedef struct {
  ek_phys2d_body_h body;
  f32 max_y, start_energy, peak_energy, height;
} single_restitution_t;

static void single_restitution_create_pro(demo_ctx_t *c, bool box) {
  single_restitution_t *s = DEMO_STATE(single_restitution_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 8.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -4.0f, 0.0f }, { 4.0f, 0.0f } });
  s->height = box ? 5.0f : 10.0f;
  s->max_y = s->height;
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material.restitution = 1.0f, .zero_friction = true, .enable_hit_events = true };
  s->body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, s->height }, .safety_factor = 0.01f });
  if (box) {
    ek_phys2d_polygon_t shape = ek_phys2d_poly_box(0.5f, 0.5f);
    ek_phys2d_shape_create_polygon(c->world, s->body, &sd, &shape);
  } else {
    ek_phys2d_shape_create_circle(c->world, s->body, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  }
  s->start_energy = restitution_total(c, &s->body, 1u);
  s->peak_energy = s->start_energy;
}
static void single_box_restitution_create(demo_ctx_t *c) { single_restitution_create_pro(c, true); }
static void single_circle_restitution_create(demo_ctx_t *c) { single_restitution_create_pro(c, false); }

static void single_restitution_step(demo_ctx_t *c) {
  single_restitution_t *s = DEMO_STATE(single_restitution_t, c);
  demo_world_step(c);
  demo_draw_segment(c, (ek_vec2_t){ -4.0f, s->height + 0.5f }, (ek_vec2_t){ 4.0f, s->height + 0.5f }, DEMO_COLOR_RED);
  f32 y = ek_phys2d_body_get_position(c->world, s->body).y;
  if (ek_phys2d_world_contact_events(c->world).hit_count == 1u) s->max_y = y;
  else s->max_y = EK_MAX(s->max_y, y);
  demo_text(c, "maxY = {}", sp_fmt_str(demo_f(c, s->max_y, 2)));
  restitution_energy_text(c, &s->body, 1u, s->start_energy, &s->peak_energy);
}

// ---------------------------------------------------------------------------
// Circle Stack: a ball at 5 m/s onto a stack of resting balls (Box2D's MeasureSupportedBounce test); its rebound
// coefficient, the stack's speed and the energy.

#define CIRCLE_STACK_IMPACT_SPEED 5.0f
#define CIRCLE_STACK_MAX 3

typedef struct {
  ek_phys2d_body_h bodies[CIRCLE_STACK_MAX + 1];
  ek_phys2d_body_h impactor;
  u32 body_count;
  s32 stack_count;
  f32 restitution, start_height, coefficient, start_energy, peak_energy;
  bool gravity, latched, hit;
} circle_stack_restitution_t;

static ek_phys2d_body_h circle_stack_ball(demo_ctx_t *c, f32 y, f32 vy, f32 restitution, bool hit_events) {
  ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, y }, .linear_velocity = { 0.0f, vy }, .disable_sleep = true });
  ek_phys2d_shape_create_circle(c->world, body, &(ek_phys2d_shape_desc_t){ .material.restitution = restitution, .zero_friction = true, .enable_hit_events = hit_events },
                                &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  return body;
}

static void circle_stack_scene(demo_ctx_t *c, circle_stack_restitution_t *s) {
  for (u32 i = 0u; i < s->body_count; ++i) ek_phys2d_body_destroy(c->world, s->bodies[i]);
  s->body_count = 0u;
  ek_phys2d_world_set_gravity(c->world, s->gravity ? (ek_vec2_t){ 0.0f, -10.0f } : (ek_vec2_t){ 0.0f, 0.0f });
  for (s32 i = 0; i < s->stack_count; ++i) s->bodies[s->body_count++] = circle_stack_ball(c, 0.5f + 1.0f * (f32)i, 0.0f, 0.0f, false);
  // Half a step of travel above contact, so the impact lands mid-step, as in the test
  s->start_height = 0.5f + 1.0f * (f32)s->stack_count + 0.5f * CIRCLE_STACK_IMPACT_SPEED * (1.0f / 60.0f);
  s->impactor = circle_stack_ball(c, s->start_height, -CIRCLE_STACK_IMPACT_SPEED, s->restitution, true);
  s->bodies[s->body_count++] = s->impactor;
  s->start_energy = restitution_total(c, s->bodies, s->body_count);
  s->peak_energy = s->start_energy;
  s->coefficient = 0.0f;
  s->latched = false;
  s->hit = false;
}

static void circle_stack_restitution_create(demo_ctx_t *c) {
  circle_stack_restitution_t *s = DEMO_STATE(circle_stack_restitution_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 2.5f };
  c->camera_zoom = 6.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(40.0f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &box);
  s->stack_count = 2;
  s->restitution = 1.0f;
  s->gravity = false;
  circle_stack_scene(c, s);
}

static void circle_stack_restitution_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  circle_stack_scene(c, DEMO_STATE(circle_stack_restitution_t, c));
}

static void circle_stack_restitution_step(demo_ctx_t *c) {
  circle_stack_restitution_t *s = DEMO_STATE(circle_stack_restitution_t, c);
  demo_world_step(c);
  if (ek_phys2d_world_contact_events(c->world).hit_count > 0u) s->hit = true;
  f32 vy = ek_phys2d_body_get_linear_velocity(c->world, s->impactor).y;
  // The rebound only means something once the impact happened and the impactor is leaving
  if (!s->latched && s->hit && vy > 0.0f) {
    s->coefficient = vy / CIRCLE_STACK_IMPACT_SPEED;
    s->latched = true;
  }
  f32 support_speed = 0.0f;
  for (s32 i = 0; i < s->stack_count; ++i) support_speed = EK_MAX(support_speed, ek_vec2_length(ek_phys2d_body_get_linear_velocity(c->world, s->bodies[i])));
  demo_draw_segment(c, (ek_vec2_t){ -2.0f, s->start_height }, (ek_vec2_t){ 2.0f, s->start_height }, DEMO_COLOR_RED);
  f32 linear, angular, potential;
  restitution_energy(c, s->bodies, s->body_count, &linear, &angular, &potential);
  demo_text(c, "impactor vy = {} m/s", sp_fmt_str(demo_f(c, vy, 3)));
  demo_text(c, "coefficient = {} live (target {})", sp_fmt_str(demo_f(c, vy / CIRCLE_STACK_IMPACT_SPEED, 4)), sp_fmt_str(demo_f(c, s->restitution, 2)));
  if (s->latched) demo_text(c, "coefficient = {} at first rebound", sp_fmt_str(demo_f(c, s->coefficient, 4)));
  demo_text(c, "support speed = {} m/s", sp_fmt_str(demo_f(c, support_speed, 4)));
  restitution_energy_text(c, s->bodies, s->body_count, s->start_energy, &s->peak_energy);
}

static const demo_param_t CIRCLE_STACK_RESTITUTION_PARAMS[] = {
  DEMO_PARAM_F32(circle_stack_restitution_t, restitution, "Restitution", 0.0f, 1.0f),
  DEMO_PARAM_S32(circle_stack_restitution_t, stack_count, "Stack", 0.0f, (f32)CIRCLE_STACK_MAX),
  DEMO_PARAM_BOOL(circle_stack_restitution_t, gravity, "Gravity"),
  DEMO_PARAM_BUTTON("Reset"),
};

// ---------------------------------------------------------------------------
// Restitution Propagation: three bouncy balls dropped together onto bare ground, one crate and two crates. Without
// propagation the restitution stage visits only the ball's own contact, so the rebound is shared with the crate,
// driven into the ground and pushed back the next step; with it, the ground contact under the crate reacts too.

#define PROPAGATION_COLUMNS 3
#define PROPAGATION_DROP 5.0f

typedef struct {
  ek_phys2d_body_h bodies[2 * PROPAGATION_COLUMNS];
  ek_phys2d_body_h balls[PROPAGATION_COLUMNS];
  ek_phys2d_body_h crates[PROPAGATION_COLUMNS];
  f32 rest_height[PROPAGATION_COLUMNS], apex[PROPAGATION_COLUMNS];
  bool rebounding[PROPAGATION_COLUMNS], done[PROPAGATION_COLUMNS];
  u32 body_count, crate_count;
  f32 restitution, kick;
} restitution_propagation_t;

static const c8 *const PROPAGATION_LABELS[PROPAGATION_COLUMNS] = { "ground", "one crate", "two crates" };

static void restitution_propagation_scene(demo_ctx_t *c, restitution_propagation_t *s) {
  for (u32 i = 0u; i < s->body_count; ++i) ek_phys2d_body_destroy(c->world, s->bodies[i]);
  s->body_count = 0u;
  s->crate_count = 0u;
  s->kick = 0.0f;
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  for (s32 column = 0; column < PROPAGATION_COLUMNS; ++column) {
    f32 x = 4.0f * (f32)(column - 1);
    for (s32 k = 0; k < column; ++k) {
      ek_phys2d_body_h crate = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC, .position = { x, 0.5f + 1.0f * (f32)k }, .disable_sleep = true });
      ek_phys2d_shape_create_polygon(c->world, crate, NULL, &box);
      s->bodies[s->body_count++] = crate;
      s->crates[s->crate_count++] = crate;
    }
    s->rest_height[column] = 0.5f + 1.0f * (f32)column;
    ek_phys2d_body_h ball = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { x, s->rest_height[column] + PROPAGATION_DROP }, .disable_sleep = true });
    ek_phys2d_shape_create_circle(c->world, ball, &(ek_phys2d_shape_desc_t){ .material.restitution = s->restitution }, &circle);
    s->bodies[s->body_count++] = ball;
    s->balls[column] = ball;
    s->apex[column] = 0.0f;
    s->rebounding[column] = false;
    s->done[column] = false;
  }
}

static void restitution_propagation_create(demo_ctx_t *c) {
  restitution_propagation_t *s = DEMO_STATE(restitution_propagation_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 4.0f };
  c->camera_zoom = 10.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(40.0f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, &(ek_phys2d_shape_desc_t){ .material.friction = 0.6f }, &box);
  s->restitution = 0.9f;
  restitution_propagation_scene(c, s);
}

static void restitution_propagation_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  restitution_propagation_scene(c, DEMO_STATE(restitution_propagation_t, c));
}

static void restitution_propagation_step(demo_ctx_t *c) {
  restitution_propagation_t *s = DEMO_STATE(restitution_propagation_t, c);
  demo_world_step(c);
  for (s32 column = 0; column < PROPAGATION_COLUMNS; ++column) {
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(c->world, s->balls[column]);
    f32 height = ek_phys2d_body_get_position(c->world, s->balls[column]).y - s->rest_height[column];
    // The first rebound's apex: the ball starts at rest and falls, so upward velocity means it bounced
    if (!s->rebounding[column] && v.y > 0.0f) s->rebounding[column] = true;
    if (s->rebounding[column] && !s->done[column]) {
      s->apex[column] = EK_MAX(s->apex[column], height);
      if (v.y < 0.0f) s->done[column] = true;
    }
    f32 x = 4.0f * (f32)(column - 1);
    demo_draw_segment(c, (ek_vec2_t){ x - 1.0f, s->rest_height[column] + PROPAGATION_DROP },
                      (ek_vec2_t){ x + 1.0f, s->rest_height[column] + PROPAGATION_DROP }, DEMO_COLOR_RED);
    if (s->apex[column] > 0.0f) {
      demo_draw_segment(c, (ek_vec2_t){ x - 1.0f, s->rest_height[column] + s->apex[column] },
                        (ek_vec2_t){ x + 1.0f, s->rest_height[column] + s->apex[column] }, DEMO_COLOR_GREEN);
    }
    demo_text(c, "{}: apex {} m ({}% of drop)", sp_fmt_cstr(PROPAGATION_LABELS[column]), sp_fmt_str(demo_f(c, s->apex[column], 2)),
              sp_fmt_str(demo_f(c, 100.0f * s->apex[column] / PROPAGATION_DROP, 0)));
  }
  for (u32 i = 0u; i < s->crate_count; ++i) s->kick = EK_MAX(s->kick, ek_vec2_length(ek_phys2d_body_get_linear_velocity(c->world, s->crates[i])));
  demo_text(c, "peak crate speed {} m/s", sp_fmt_str(demo_f(c, s->kick, 2)));
}

static const demo_param_t RESTITUTION_PROPAGATION_PARAMS[] = {
  DEMO_PARAM_F32(restitution_propagation_t, restitution, "Restitution", 0.0f, 1.0f),
  DEMO_PARAM_BUTTON("Reset"),
};

// ---------------------------------------------------------------------------
// Box Restitution: a flat box at 5 m/s onto the ground without gravity (Box2D's MeasureFlatBounce and SpinTest);
// its rebound coefficient, spin in and out, and energy.

#define BOX_RESTITUTION_IMPACT_SPEED 5.0f

typedef struct {
  ek_phys2d_body_h box;
  f32 restitution, spin, coefficient, start_energy, peak_energy;
  bool latched, hit;
} box_restitution_t;

static void box_restitution_scene(demo_ctx_t *c, box_restitution_t *s) {
  if (s->box.v != 0u) ek_phys2d_body_destroy(c->world, s->box);
  s->box = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC,
    .position = { 0.0f, 0.25f + 0.5f * BOX_RESTITUTION_IMPACT_SPEED * (1.0f / 60.0f) },
    .linear_velocity = { 0.0f, -BOX_RESTITUTION_IMPACT_SPEED },
    .angular_velocity = s->spin,
    .disable_sleep = true,
  });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 0.25f);
  ek_phys2d_shape_create_polygon(c->world, s->box, &(ek_phys2d_shape_desc_t){
    .density = 1.0f, .material.restitution = s->restitution, .zero_friction = true, .enable_hit_events = true }, &box);
  s->start_energy = restitution_total(c, &s->box, 1u);
  s->peak_energy = s->start_energy;
  s->coefficient = 0.0f;
  s->latched = false;
  s->hit = false;
}

static void box_restitution_create(demo_ctx_t *c) {
  box_restitution_t *s = DEMO_STATE(box_restitution_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 8.0f };
  c->camera_zoom = 10.0f;
  ek_phys2d_world_set_gravity(c->world, (ek_vec2_t){ 0.0f, 0.0f }); // gravity would bias the measured coefficient
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(40.0f, 1.0f);
  ek_phys2d_shape_create_polygon(c->world, ground, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &box);
  s->box = EK_PHYS2D_NULL_BODY;
  s->restitution = 0.9f;
  s->spin = 0.0f;
  box_restitution_scene(c, s);
}

static void box_restitution_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  box_restitution_scene(c, DEMO_STATE(box_restitution_t, c));
}

static void box_restitution_step(demo_ctx_t *c) {
  box_restitution_t *s = DEMO_STATE(box_restitution_t, c);
  demo_world_step(c);
  if (ek_phys2d_world_contact_events(c->world).hit_count > 0u) s->hit = true;
  f32 vy = ek_phys2d_body_get_linear_velocity(c->world, s->box).y;
  f32 w = ek_phys2d_body_get_angular_velocity(c->world, s->box);
  if (!s->latched && s->hit && vy > 0.0f) {
    s->coefficient = vy / BOX_RESTITUTION_IMPACT_SPEED;
    s->latched = true;
  }
  demo_draw_point(c, ek_phys2d_body_world_point(c->world, s->box, (ek_vec2_t){ -1.0f, -0.25f }), 8.0f, DEMO_COLOR_YELLOW);
  demo_draw_point(c, ek_phys2d_body_world_point(c->world, s->box, (ek_vec2_t){ 1.0f, -0.25f }), 8.0f, DEMO_COLOR_YELLOW);
  demo_text(c, "vy = {} m/s", sp_fmt_str(demo_f(c, vy, 3)));
  demo_text(c, "coefficient = {} live (target {})", sp_fmt_str(demo_f(c, vy / BOX_RESTITUTION_IMPACT_SPEED, 4)), sp_fmt_str(demo_f(c, s->restitution, 2)));
  if (s->latched) demo_text(c, "coefficient = {} at first rebound", sp_fmt_str(demo_f(c, s->coefficient, 4)));
  demo_text(c, "spin in = {}, spin out = {} (ideal {} at e = 1)", sp_fmt_str(demo_f(c, s->spin, 2)), sp_fmt_str(demo_f(c, w, 4)),
            sp_fmt_str(demo_f(c, -s->spin, 2)));
  restitution_energy_text(c, &s->box, 1u, s->start_energy, &s->peak_energy);
}

static const demo_param_t BOX_RESTITUTION_PARAMS[] = {
  DEMO_PARAM_F32(box_restitution_t, restitution, "Restitution", 0.0f, 1.0f),
  DEMO_PARAM_F32(box_restitution_t, spin, "Spin", 0.0f, 2.0f),
  DEMO_PARAM_BUTTON("Reset"),
};

// ---------------------------------------------------------------------------
// Rotated Box Restitution: 12 boxes turned through a quarter turn, dropped from 10 m; the energy each keeps.

#define ROTATED_BOX_COUNT 12
#define ROTATED_BOX_DROP 10.0f

typedef struct {
  ek_phys2d_body_h bodies[ROTATED_BOX_COUNT];
  f32 start_energy[ROTATED_BOX_COUNT];
  f32 restitution, friction, safety_factor;
} rotated_box_restitution_t;

static void rotated_box_scene(demo_ctx_t *c, rotated_box_restitution_t *s) {
  for (u32 i = 0u; i < ROTATED_BOX_COUNT; ++i) {
    if (s->bodies[i].v != 0u) ek_phys2d_body_destroy(c->world, s->bodies[i]);
    s->bodies[i] = EK_PHYS2D_NULL_BODY;
  }
  // Boxes in a negative group never collide with each other
  ek_phys2d_shape_desc_t sd = { .material = { .friction = s->friction, .restitution = s->restitution }, .zero_friction = s->friction == 0.0f };
  sd.filter = ek_phys_filter_default();
  sd.filter.group_index = -1;
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  f32 dq = 0.5f * EK_PI / ROTATED_BOX_COUNT; // a square repeats every quarter turn
  f32 x = -1.0f * (f32)(ROTATED_BOX_COUNT - 1);
  for (u32 i = 0u; i < ROTATED_BOX_COUNT; ++i) {
    s->bodies[i] = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { x, ROTATED_BOX_DROP }, .rotation = ek_phys2d_rot_make((f32)i * dq), .safety_factor = s->safety_factor });
    ek_phys2d_shape_create_polygon(c->world, s->bodies[i], &sd, &box);
    s->start_energy[i] = restitution_total(c, &s->bodies[i], 1u);
    x += 2.0f;
  }
}

static void rotated_box_restitution_create(demo_ctx_t *c) {
  rotated_box_restitution_t *s = DEMO_STATE(rotated_box_restitution_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 4.0f };
  c->camera_zoom = 14.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  f32 h = 2.0f * ROTATED_BOX_COUNT + 1.0f;
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -h, 0.0f }, { h, 0.0f } });
  s->restitution = 0.9f;
  s->friction = 0.0f;
  s->safety_factor = 0.5f;
  rotated_box_scene(c, s);
}

static void rotated_box_restitution_changed(demo_ctx_t *c, u32 param) {
  (void)param;
  rotated_box_scene(c, DEMO_STATE(rotated_box_restitution_t, c));
}

static void rotated_box_restitution_step(demo_ctx_t *c) {
  rotated_box_restitution_t *s = DEMO_STATE(rotated_box_restitution_t, c);
  demo_world_step(c);
  f32 h = 1.0f * ROTATED_BOX_COUNT;
  demo_draw_segment(c, (ek_vec2_t){ -h, ROTATED_BOX_DROP + 0.5f }, (ek_vec2_t){ h, ROTATED_BOX_DROP + 0.5f }, DEMO_COLOR_RED);
  f32 min_percent = 0.0f, max_percent = 0.0f;
  f32 x = -1.0f * (f32)(ROTATED_BOX_COUNT - 1);
  for (u32 i = 0u; i < ROTATED_BOX_COUNT; ++i) {
    f32 total = restitution_total(c, &s->bodies[i], 1u);
    f32 percent = s->start_energy[i] != 0.0f ? 100.0f * total / s->start_energy[i] : 0.0f;
    min_percent = i == 0u ? percent : EK_MIN(min_percent, percent);
    max_percent = i == 0u ? percent : EK_MAX(max_percent, percent);
    demo_draw_string(c, (ek_vec2_t){ x - 0.5f, ROTATED_BOX_DROP + 1.5f }, DEMO_COLOR_WHITE, "{}%", sp_fmt_str(demo_f(c, percent, 1)));
    x += 2.0f;
  }
  demo_text(c, "energy: min {}%, max {}% of start", sp_fmt_str(demo_f(c, min_percent, 2)), sp_fmt_str(demo_f(c, max_percent, 2)));
}

static const demo_param_t ROTATED_BOX_RESTITUTION_PARAMS[] = {
  DEMO_PARAM_F32(rotated_box_restitution_t, restitution, "Restitution", 0.0f, 1.0f),
  DEMO_PARAM_F32(rotated_box_restitution_t, friction, "Friction", 0.0f, 1.0f),
  DEMO_PARAM_F32(rotated_box_restitution_t, safety_factor, "Safety Factor", 0.01f, 0.5f),
  DEMO_PARAM_BUTTON("Reset"),
};

// ---------------------------------------------------------------------------
// Two Box Restitution: a bouncy box dropped on another (Box2D discussion 957); the pair's energy.

typedef struct {
  ek_phys2d_body_h bodies[2];
  f32 start_energy, peak_energy;
} two_box_restitution_t;

static void two_box_restitution_create(demo_ctx_t *c) {
  two_box_restitution_t *s = DEMO_STATE(two_box_restitution_t, c);
  c->camera_center = (ek_vec2_t){ 0.0f, 3.0f };
  c->camera_zoom = 5.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -10.0f, 0.0f }, { 10.0f, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f);
  ek_phys2d_shape_desc_t sd = { .material.restitution = 0.9f };
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.5f } };
  s->bodies[0] = ek_phys2d_body_create(c->world, &bd);
  ek_phys2d_shape_create_polygon(c->world, s->bodies[0], &sd, &box);
  bd.position.x += 0.1f;
  bd.position.y = 6.0f;
  s->bodies[1] = ek_phys2d_body_create(c->world, &bd);
  ek_phys2d_shape_create_polygon(c->world, s->bodies[1], &sd, &box);
  s->start_energy = restitution_total(c, s->bodies, 2u);
  s->peak_energy = s->start_energy;
}

static void two_box_restitution_step(demo_ctx_t *c) {
  two_box_restitution_t *s = DEMO_STATE(two_box_restitution_t, c);
  demo_world_step(c);
  restitution_energy_text(c, s->bodies, 2u, s->start_energy, &s->peak_energy);
}

// ---------------------------------------------------------------------------
// Circle Restitution: ten pairs of stacked circles, restitution 0 to 1.

#define CIRCLE_RESTITUTION_COUNT 10

static void circle_restitution_create(demo_ctx_t *c) {
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };
  c->camera_zoom = 10.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  f32 h = 2.0f * CIRCLE_RESTITUTION_COUNT;
  ek_phys2d_shape_create_segment(c->world, ground, NULL, &(ek_phys2d_segment_t){ { -h, 0.0f }, { h, 0.0f } });
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
  ek_phys2d_shape_desc_t sd = { .density = 1.0f };
  f32 dr = 1.0f / (f32)(CIRCLE_RESTITUTION_COUNT > 1 ? CIRCLE_RESTITUTION_COUNT - 1 : 1);
  f32 x = -1.0f * (f32)(CIRCLE_RESTITUTION_COUNT - 1);
  for (u32 i = 0u; i < CIRCLE_RESTITUTION_COUNT; ++i) {
    c8 name[32];
    restitution_name(c, sd.material.restitution, name);
    ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, 1.0f }, .name = name });
    ek_phys2d_shape_create_circle(c->world, body, &sd, &circle);
    body = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, 4.0f }, .name = name });
    ek_phys2d_shape_create_circle(c->world, body, &sd, &circle);
    sd.material.restitution += dr;
    x += 2.0f;
  }
}

// ---------------------------------------------------------------------------

static const demo_def_t DEMO_VARYING_RESTITUTION = {
  .category = "Restitution", .name = "Varying", .help = "40 bodies with restitution from 0 (left) to 1 (right).",
  .state_size = sizeof(varying_restitution_t), .params = DEMO_PARAMS(VARYING_RESTITUTION_PARAMS), .create = varying_restitution_create,
  .step = varying_restitution_step, .changed = varying_restitution_changed,
};
static const demo_def_t DEMO_SINGLE_BOX_RESTITUTION = {
  .category = "Restitution", .name = "Single Box Restitution", .help = "A box with restitution 1: its height after each hit and its energy.",
  .state_size = sizeof(single_restitution_t), .create = single_box_restitution_create, .step = single_restitution_step,
};
static const demo_def_t DEMO_SINGLE_CIRCLE_RESTITUTION = {
  .category = "Restitution", .name = "Single Circle Restitution", .help = "A circle with restitution 1: its height after each hit and its energy.",
  .state_size = sizeof(single_restitution_t), .create = single_circle_restitution_create, .step = single_restitution_step,
};
static const demo_def_t DEMO_CIRCLE_STACK_RESTITUTION = {
  .category = "Restitution", .name = "Circle Stack Restitution", .help = "A ball onto a stack of resting balls: rebound coefficient and energy.",
  .state_size = sizeof(circle_stack_restitution_t), .params = DEMO_PARAMS(CIRCLE_STACK_RESTITUTION_PARAMS),
  .create = circle_stack_restitution_create, .step = circle_stack_restitution_step, .changed = circle_stack_restitution_changed,
};
static const demo_def_t DEMO_RESTITUTION_PROPAGATION = {
  .category = "Restitution", .name = "Restitution Propagation",
  .help = "Bouncy balls onto ground, one crate and two crates. World > restitution propagation changes the rebound.",
  .state_size = sizeof(restitution_propagation_t), .params = DEMO_PARAMS(RESTITUTION_PROPAGATION_PARAMS),
  .create = restitution_propagation_create, .step = restitution_propagation_step, .changed = restitution_propagation_changed,
};
static const demo_def_t DEMO_BOX_RESTITUTION = {
  .category = "Restitution", .name = "Box Restitution", .help = "A flat box onto the ground without gravity: rebound, spin and energy.",
  .state_size = sizeof(box_restitution_t), .params = DEMO_PARAMS(BOX_RESTITUTION_PARAMS), .create = box_restitution_create,
  .step = box_restitution_step, .changed = box_restitution_changed,
};
static const demo_def_t DEMO_ROTATED_BOX_RESTITUTION = {
  .category = "Restitution", .name = "Rotated Box Restitution", .help = "Boxes turned through a quarter turn: the energy each keeps.",
  .state_size = sizeof(rotated_box_restitution_t), .params = DEMO_PARAMS(ROTATED_BOX_RESTITUTION_PARAMS),
  .create = rotated_box_restitution_create, .step = rotated_box_restitution_step, .changed = rotated_box_restitution_changed,
};
static const demo_def_t DEMO_TWO_BOX_RESTITUTION = {
  .category = "Restitution", .name = "Two Box Restitution", .help = "A bouncy box dropped on another: the pair's energy.",
  .state_size = sizeof(two_box_restitution_t), .create = two_box_restitution_create, .step = two_box_restitution_step,
};
static const demo_def_t DEMO_CIRCLE_RESTITUTION = {
  .category = "Restitution", .name = "Circle Restitution", .help = "Pairs of stacked circles, restitution 0 (left) to 1 (right).",
  .create = circle_restitution_create,
};
