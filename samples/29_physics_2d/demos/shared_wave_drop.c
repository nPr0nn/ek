// Box2D's shared wave_drop.c: a 2D port of Box3D's Mesh Drop. A generation drops a grid of small bodies with
// random velocities on a wave-shaped chain loop and steps until they sleep; a body that falls out of the world
// tunneled. The depth tracker measures how far each body sinks into the wave. The rough wave has bumps smaller than
// the bodies, so a body touches many chain segments with different normals.

typedef enum { WAVE_DROP_BOX, WAVE_DROP_CAPSULE, WAVE_DROP_ROUNDED, WAVE_DROP_CIRCLE, WAVE_DROP_SHAPE_COUNT } wave_drop_shape_t;

#define WAVE_DROP_GRID_COUNT 32
#define WAVE_DROP_BODY_COUNT (WAVE_DROP_GRID_COUNT * WAVE_DROP_GRID_COUNT)
#define WAVE_DROP_MAX_WAVE_COUNT 640 // the rough wave's cells

static const c8 *const WAVE_DROP_SHAPE_NAMES[WAVE_DROP_SHAPE_COUNT] = { "box", "capsule", "rounded", "circle" };

typedef struct {
  s32 shape;    // wave_drop_shape_t
  f32 amplitude;
  bool rough;   // fine bumps instead of the broad wave (the amplitude should be a few centimetres)
  bool collide; // the bodies collide with each other; off isolates chain collision
} wave_drop_settings_t;

typedef struct {
  s32 count;
  f32 cell_width, row_frequency, column_frequency;
} wave_grid_t;

typedef struct {
  f32 heights[WAVE_DROP_MAX_WAVE_COUNT + 1]; // at each chain vertex
  s32 wave_count;
  f32 cell_width;
  ek_vec2_t probes[EK_PHYS2D_MAX_POLY_VERTS]; // collision points in the body frame, rounded by the radius
  s32 probe_count;
  f32 radius, bounding_radius, amplitude;
  f32 body_depths[WAVE_DROP_BODY_COUNT]; // deepest sink of each body so far, positive inside the wave
  f32 max_depth;
  s32 max_index, max_step, step_count;
} wave_drop_depth_t;

#define WAVE_DROP_SPACING 0.5f
#define WAVE_DROP_HEIGHT 5.0f
#define WAVE_DROP_BODY_RADIUS 0.05f
#define WAVE_DROP_CAPSULE_HALF_LENGTH 0.2f
#define WAVE_DROP_GROUND_DEPTH 1.0f // the bottom of the loop: a body that crosses the wave leaves through it

// The samples' XorShift32 and mapping, with local state.
static f32 wave_drop_random(u32 *state, f32 lo, f32 hi) {
  u32 x = *state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *state = x;
  s32 i = (s32)(x % 32768u);
  f32 r = (f32)(i & 32767) / 32767.0f;
  return (hi - lo) * r + lo;
}

static u32 wave_drop_hash(u32 x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x != 0u ? x : 1u;
}

// Hashes the base before adding the generation, so nearby bases share no generations.
static inline u32 wave_drop_seed(u32 base, s32 generation) { return wave_drop_hash(wave_drop_hash(base) + (u32)generation); }
static inline f32 wave_drop_default_amplitude(bool rough) { return rough ? 0.015f : 0.5f; }
static inline s32 wave_drop_step_limit(s32 shape) { return shape == WAVE_DROP_CAPSULE ? 3000 : 1000; }
static inline f32 wave_drop_tunnel_height(void) { return -2.0f; }

static inline wave_grid_t wave_drop_grid(bool rough) {
  // Rough: bumps about 20 cm across on cells a few times smaller; a power of two, so the chain's vertices land where
  // the depth tracker computes them.
  return rough ? (wave_grid_t){ 640, 0.03125f, 4.7f, 5.9f } : (wave_grid_t){ 40, 1.0f, 0.1f, 0.2f };
}

// Box3D's wave is a product of two sines across its grid: this is that surface along the diagonal.
static f32 wave_drop_height(wave_grid_t grid, f32 amplitude, s32 index) {
  f32 omega_a = 2.0f * EK_PI * grid.row_frequency * grid.cell_width;
  f32 omega_b = 2.0f * EK_PI * grid.column_frequency * grid.cell_width;
  return amplitude * ek_phys2d_cos_sin(omega_a * (f32)index).s * ek_phys2d_cos_sin(omega_b * (f32)index).s;
}

// A thinner box is past the soft solver at 4 sub-steps, and near the time of impact tolerances.
static inline ek_phys2d_polygon_t wave_drop_box(void) { return ek_phys2d_poly_box(0.02f, 0.2f); }
static inline ek_phys2d_polygon_t wave_drop_rounded(void) { return ek_phys2d_poly_rounded_box(0.03f, 0.17f, 0.02f); }

static inline wave_drop_settings_t wave_drop_default_settings(void) {
  return (wave_drop_settings_t){ .shape = WAVE_DROP_BOX, .amplitude = 0.5f };
}

// A static body with the wave chain and two walls.
static ek_phys2d_body_h wave_drop_create_ground(ek_phys2d_world_t *w, wave_drop_settings_t settings) {
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  wave_grid_t grid = wave_drop_grid(settings.rough);
  f32 extent = 0.5f * (f32)grid.count * grid.cell_width;
  // Counter-clockwise, so the one-sided segments face out; the wave runs right to left.
  ek_vec2_t points[WAVE_DROP_MAX_WAVE_COUNT + 3];
  u32 count = (u32)grid.count + 3u;
  for (s32 i = 0; i <= grid.count; ++i) {
    s32 index = grid.count - i;
    points[i] = (ek_vec2_t){ -extent + (f32)index * grid.cell_width, wave_drop_height(grid, settings.amplitude, index) };
  }
  points[grid.count + 1] = (ek_vec2_t){ -extent, -WAVE_DROP_GROUND_DEPTH };
  points[grid.count + 2] = (ek_vec2_t){ extent, -WAVE_DROP_GROUND_DEPTH };
  ek_phys_material_t material = { .friction = 0.6f };
  ek_phys_filter_t filter = ek_phys_filter_default();
  filter.category_bits = 1u;
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){
    .points = points, .count = count, .materials = &material, .material_count = 1u, .filter = filter, .is_loop = true });
  const f32 half_height = 1.0f;
  for (s32 i = 0; i < 2; ++i) {
    ek_phys2d_polygon_t wall = ek_phys2d_poly_offset_box(0.1f, half_height, (ek_vec2_t){ i == 0 ? -extent : extent, half_height }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(w, ground, &(ek_phys2d_shape_desc_t){ .filter = filter }, &wall);
  }
  return ground;
}

// One generation's bodies in grid order; user data is the grid index + 1. solo >= 0 creates that body alone (it
// moves the same as in the full drop without body collision).
static void wave_drop_create_bodies(ek_phys2d_world_t *w, wave_drop_settings_t settings, u32 seed, s32 solo, ek_phys2d_body_h *bodies) {
  ek_phys2d_polygon_t box = wave_drop_box(), rounded = wave_drop_rounded();
  ek_phys2d_capsule_t capsule = { { 0.0f, -WAVE_DROP_CAPSULE_HALF_LENGTH }, { 0.0f, WAVE_DROP_CAPSULE_HALF_LENGTH }, WAVE_DROP_BODY_RADIUS };
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, WAVE_DROP_BODY_RADIUS };
  bool round = settings.shape == WAVE_DROP_CAPSULE || settings.shape == WAVE_DROP_CIRCLE;
  ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.6f, .rolling_resistance = round ? 0.4f : 0.1f } };
  if (!settings.collide) {
    sd.filter = ek_phys_filter_default();
    sd.filter.category_bits = 2u;
    sd.filter.mask_bits = 1u;
  }
  u32 state = seed;
  s32 index = 0;
  for (s32 i = 0; i < WAVE_DROP_GRID_COUNT; ++i) {
    for (s32 j = 0; j < WAVE_DROP_GRID_COUNT; ++j) {
      // Drawn for every body, so a solo body gets its velocity of the full drop
      ek_vec2_t v;
      v.x = wave_drop_random(&state, -1.0f, 1.0f);
      v.y = wave_drop_random(&state, -1.0f, 1.0f);
      f32 angular_velocity = wave_drop_random(&state, -5.0f, 5.0f);
      if (solo >= 0 && solo != index) {
        bodies[index++] = EK_PHYS2D_NULL_BODY;
        continue;
      }
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC,
        .position = { WAVE_DROP_SPACING * ((f32)i - 0.5f * WAVE_DROP_GRID_COUNT), WAVE_DROP_HEIGHT + WAVE_DROP_SPACING * (f32)j },
        .linear_velocity = v,
        .angular_velocity = angular_velocity,
        .user_data = (void *)(uintptr_t)(index + 1),
      });
      switch (settings.shape) {
      case WAVE_DROP_BOX: ek_phys2d_shape_create_polygon(w, body, &sd, &box); break;
      case WAVE_DROP_CAPSULE: ek_phys2d_shape_create_capsule(w, body, &sd, &capsule); break;
      case WAVE_DROP_ROUNDED: ek_phys2d_shape_create_polygon(w, body, &sd, &rounded); break;
      default: ek_phys2d_shape_create_circle(w, body, &sd, &circle); break;
      }
      bodies[index++] = body;
    }
  }
}

static inline s32 wave_drop_body_index(void *user_data) {
  uintptr_t value = (uintptr_t)user_data;
  return 1u <= value && value <= WAVE_DROP_BODY_COUNT ? (s32)value - 1 : -1;
}

static void wave_drop_depth_reset(wave_drop_depth_t *d, wave_drop_settings_t settings) {
  wave_grid_t grid = wave_drop_grid(settings.rough);
  for (s32 i = 0; i <= grid.count; ++i) d->heights[i] = wave_drop_height(grid, settings.amplitude, i);
  d->wave_count = grid.count;
  d->cell_width = grid.cell_width;
  d->amplitude = ek_absf(settings.amplitude);
  d->probe_count = 0;
  d->radius = 0.0f;
  switch (settings.shape) {
  case WAVE_DROP_BOX:
  case WAVE_DROP_ROUNDED: {
    ek_phys2d_polygon_t polygon = settings.shape == WAVE_DROP_BOX ? wave_drop_box() : wave_drop_rounded();
    for (u32 i = 0u; i < polygon.count; ++i) d->probes[i] = polygon.vertices[i];
    d->probe_count = (s32)polygon.count;
    d->radius = polygon.radius;
  } break;
  case WAVE_DROP_CAPSULE:
    d->probes[0] = (ek_vec2_t){ 0.0f, -WAVE_DROP_CAPSULE_HALF_LENGTH };
    d->probes[1] = (ek_vec2_t){ 0.0f, WAVE_DROP_CAPSULE_HALF_LENGTH };
    d->probe_count = 2;
    d->radius = WAVE_DROP_BODY_RADIUS;
    break;
  default:
    d->probes[0] = (ek_vec2_t){ 0.0f, 0.0f };
    d->probe_count = 1;
    d->radius = WAVE_DROP_BODY_RADIUS;
    break;
  }
  f32 max_length = 0.0f;
  for (s32 i = 0; i < d->probe_count; ++i) max_length = EK_MAX(max_length, ek_vec2_length(d->probes[i]));
  d->bounding_radius = max_length + d->radius;
  for (s32 i = 0; i < WAVE_DROP_BODY_COUNT; ++i) d->body_depths[i] = -FLT_MAX;
  d->max_depth = -FLT_MAX;
  d->max_index = -1;
  d->max_step = 0;
  d->step_count = 0;
}

// Signed distance to the line of the wave segment under the point: exact away from the joints, a little deep on a
// crest and shallow in a valley.
static f32 wave_drop_distance(const wave_drop_depth_t *d, ek_vec2_t p) {
  f32 w = d->cell_width;
  f32 origin = -0.5f * (f32)d->wave_count * w;
  s32 ix = (s32)ek_floorf((p.x - origin) / w);
  ix = ix < 0 ? 0 : ix > d->wave_count - 1 ? d->wave_count - 1 : ix;
  ek_vec2_t a = { origin + (f32)ix * w, d->heights[ix] };
  ek_vec2_t b = { origin + (f32)(ix + 1) * w, d->heights[ix + 1] };
  ek_vec2_t normal = ek_phys2d_normalize(ek_phys2d_left_perp(ek_vec2_sub(b, a)));
  return ek_vec2_dot(normal, ek_vec2_sub(p, a));
}

// After each world step.
static void wave_drop_depth_update(ek_phys2d_world_t *w, wave_drop_depth_t *d) {
  d->step_count += 1;
  ek_phys2d_body_events_t events = ek_phys2d_world_body_events(w);
  for (u32 i = 0u; i < events.move_count; ++i) {
    const ek_phys2d_body_move_event_t *event = &events.move_events[i];
    s32 index = wave_drop_body_index(event->user_data);
    if (index < 0) continue;
    ek_phys2d_transform_t xf = event->transform;
    if (xf.p.y - d->bounding_radius > d->amplitude) continue;
    f32 sink = -FLT_MAX;
    for (s32 j = 0; j < d->probe_count; ++j) {
      ek_vec2_t p = ek_phys2d_xform_point(xf, d->probes[j]);
      sink = EK_MAX(sink, d->radius - wave_drop_distance(d, p));
    }
    if (sink > d->body_depths[index]) d->body_depths[index] = sink;
    if (sink > d->max_depth) {
      d->max_depth = sink;
      d->max_index = index;
      d->max_step = d->step_count;
    }
  }
}
