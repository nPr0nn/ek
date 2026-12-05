// Continuous / Polygon Chains: terrain made of tiles, as polygons or welded into chain loops
// (ek_phys2d_compute_chains), against a player body. Each scene measures the player along a travel surface: how far
// it hops above and sinks below its rest height, its kick off the surface, and snags (steps that lose 10% of its
// speed).

enum {
  POLY_CHAINS_SLIDING_BOX,
  POLY_CHAINS_MISALIGNED_TILES,
  POLY_CHAINS_TILTED_BOX,
  POLY_CHAINS_FAST_LANDING,
  POLY_CHAINS_MARBLE,
  POLY_CHAINS_SLOPE_TILES,
  POLY_CHAINS_SLOPE_TRIANGLES,
  POLY_CHAINS_TILE_WALL,
  POLY_CHAINS_CLIFF_PIT,
  POLY_CHAINS_WALL_SLIDE,
  POLY_CHAINS_VEHICLE_CREST,
  POLY_CHAINS_SMALL_GAPS,
  POLY_CHAINS_PARABOLA_CRATES,
  POLY_CHAINS_TILE_HOLE,
  POLY_CHAINS_SCENE_COUNT
};

typedef struct {
  const c8 *summary;
  f32 speed, gravity_scale, knob;
} poly_chains_scene_t;

static const c8 *const POLY_CHAINS_SCENE_NAMES[POLY_CHAINS_SCENE_COUNT] = {
  "Sliding Box", "Misaligned Tiles", "Tilted Box", "Fast Landing", "Marble", "Slope Tiles", "Slope Triangles",
  "Tile Wall", "Cliff Pit", "Wall Slide", "Vehicle Crest", "Small Gaps", "Parabola Crates", "Tile Hole",
};

static const poly_chains_scene_t POLY_CHAINS_SCENES[POLY_CHAINS_SCENE_COUNT] = {
  { "Locked box sliding over box tiles, gravity scale loads the contact", 10.0f, 1.0f, 0.0f },
  { "Odd tiles raised by a small step, a step below the weld tolerance merges", 10.0f, 1.0f, 0.001f },
  { "Locked box tilted onto one corner, point face contacts", 10.0f, 1.0f, 10.0f },
  { "Fast diagonal landing onto 0.5 m tiles", 40.0f, 1.0f, 0.0f },
  { "Fast marble rolling over 1 m tiles", 25.0f, 2.0f, 0.0f },
  { "Free box sliding down a 30 degree slope of slanted tiles", 5.0f, 1.0f, 0.0f },
  { "Triangle tiles touching only at corners, chains warn and still snag", 5.0f, 1.0f, 0.0f },
  { "Box pushed into a wall of 0.5 m tiles, it should stop at x = 1.5", 10.0f, 1.0f, 0.0f },
  { "Floor ends at a pit of stacked tiles, the box should end up in the pit", 10.0f, 1.0f, 0.0f },
  { "Box pushed into a tiled wall slides down into the corner", 2.0f, 1.0f, 0.0f },
  { "Vehicle over a crest onto a slope of quads, it should reach the lower floor", 8.0f, 1.0f, 0.0f },
  { "Tiles separated by small gaps, a gap below the weld tolerance merges", 10.0f, 1.0f, 0.05f },
  { "Ball rolling over unevenly cut static slices on a curved floor", 6.0f, 1.0f, 0.0f },
  { "Box sliding on the floor of a hole in a tile map, chains make the hole an inner loop", 10.0f, 1.0f, 0.0f },
};

#define POLY_CHAINS_MAX_POLYGONS 256u
#define POLY_CHAINS_MAX_SURFACE 16u

typedef struct {
  ek_vec2_t position, velocity;
  f32 angular_velocity, friction, restitution;
  bool lock_rotation, is_bullet;
} poly_chains_player_t;

typedef struct {
  ek_phys2d_body_h ground, player;
  ek_phys2d_polygon_t polygons[POLY_CHAINS_MAX_POLYGONS];
  u32 polygon_count;
  ek_vec2_t surface[POLY_CHAINS_MAX_SURFACE]; // the travel surface, the outside on its left; progress 0 at its start
  u32 surface_count;
  s32 chain_count, point_count;
  ek_phys2d_chain_status_t chain_status;

  s32 scene;
  bool use_chains;
  f32 speed, gravity_scale, knob, weld_tolerance;

  f32 friction;
  ek_vec2_t push;
  bool measure;
  f32 rest_height, measure_start, path_length;

  f32 progress, max_hop, max_sink, max_kick;
  s32 snag_count;
  f32 last_tangent_speed;
} poly_chains_t;

static void poly_chains_defaults(poly_chains_t *s) {
  const poly_chains_scene_t *info = &POLY_CHAINS_SCENES[s->scene];
  s->speed = info->speed;
  s->gravity_scale = info->gravity_scale;
  s->knob = info->knob;
}

static void poly_chains_add(poly_chains_t *s, ek_phys2d_polygon_t polygon) {
  if (s->polygon_count < POLY_CHAINS_MAX_POLYGONS) s->polygons[s->polygon_count++] = polygon;
}

static void poly_chains_box(poly_chains_t *s, f32 x0, f32 y0, f32 x1, f32 y1) {
  ek_vec2_t center = { 0.5f * (x0 + x1), 0.5f * (y0 + y1) };
  poly_chains_add(s, ek_phys2d_poly_offset_box(0.5f * (x1 - x0), 0.5f * (y1 - y0), center, EK_PHYS2D_ROT_IDENTITY));
}

static void poly_chains_tiled_block(poly_chains_t *s, f32 x0, f32 y0, f32 x1, f32 y1, s32 nx, s32 ny) {
  f32 w = (x1 - x0) / (f32)nx, h = (y1 - y0) / (f32)ny;
  for (s32 i = 0; i < nx; ++i) {
    for (s32 j = 0; j < ny; ++j) poly_chains_box(s, x0 + (f32)i * w, y0 + (f32)j * h, x0 + (f32)(i + 1) * w, y0 + (f32)(j + 1) * h);
  }
}

// Floor tiles half a metre thick, odd tiles raised by the step.
static void poly_chains_floor(poly_chains_t *s, f32 x0, s32 count, f32 width, f32 top_y, f32 step) {
  for (s32 i = 0; i < count; ++i) {
    f32 y = (i & 1) ? top_y + step : top_y;
    poly_chains_box(s, x0 + (f32)i * width, y - 0.5f, x0 + (f32)(i + 1) * width, y);
  }
}

static void poly_chains_hull(poly_chains_t *s, const ek_vec2_t *points, u32 count) {
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, count, DEMO_LINEAR_SLOP);
  poly_chains_add(s, ek_phys2d_poly_from_hull(&hull, 0.0f));
}

static void poly_chains_quad(poly_chains_t *s, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_vec2_t d) {
  ek_vec2_t points[4] = { a, b, c, d };
  poly_chains_hull(s, points, 4u);
}

static poly_chains_player_t poly_chains_player_at(const poly_chains_t *s, ek_vec2_t position) {
  return (poly_chains_player_t){ .position = position, .velocity = { s->speed, 0.0f }, .lock_rotation = true };
}

static ek_phys2d_shape_desc_t poly_chains_player_body(demo_ctx_t *c, poly_chains_t *s, const poly_chains_player_t *def) {
  s->player = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC,
    .position = def->position,
    .linear_velocity = def->velocity,
    .angular_velocity = def->angular_velocity,
    .gravity_scale = s->gravity_scale,
    .zero_gravity_scale = s->gravity_scale == 0.0f,
    .fixed_rotation = def->lock_rotation,
    .is_bullet = def->is_bullet,
    .disable_sleep = true,
  });
  return (ek_phys2d_shape_desc_t){ .material = { .friction = def->friction, .restitution = def->restitution }, .zero_friction = def->friction == 0.0f };
}

static void poly_chains_player_polygon(demo_ctx_t *c, poly_chains_t *s, const poly_chains_player_t *def, ek_phys2d_polygon_t polygon) {
  ek_phys2d_shape_desc_t sd = poly_chains_player_body(c, s, def);
  ek_phys2d_shape_create_polygon(c->world, s->player, &sd, &polygon);
}

static void poly_chains_player_circle(demo_ctx_t *c, poly_chains_t *s, const poly_chains_player_t *def, f32 radius) {
  ek_phys2d_shape_desc_t sd = poly_chains_player_body(c, s, def);
  ek_phys2d_shape_create_circle(c->world, s->player, &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, radius });
}

static void poly_chains_flat_surface(poly_chains_t *s, ek_vec2_t p1, ek_vec2_t p2, f32 rest_height, f32 measure_start, f32 path_length) {
  s->surface[0] = p1;
  s->surface[1] = p2;
  s->surface_count = 2u;
  s->rest_height = rest_height;
  s->measure_start = measure_start;
  s->path_length = path_length;
}

#define POLY_CHAINS_CRATES 14
static const f32 POLY_CHAINS_CRATE_WIDTHS[POLY_CHAINS_CRATES] = { 1.0f, 1.3f, 0.8f, 1.15f, 0.9f, 1.25f, 0.85f, 1.1f, 1.35f, 0.95f, 1.2f, 0.8f, 1.05f, 1.3f };
static const f32 POLY_CHAINS_CRATE_SKEWS[POLY_CHAINS_CRATES + 1] = { 0.06f, -0.08f, 0.1f, -0.05f, 0.09f, -0.1f, 0.04f, 0.12f, -0.07f, 0.08f, -0.09f, 0.05f, -0.06f, 0.1f, -0.04f };

static inline f32 poly_chains_floor_height(f32 x) { return 0.125f * x * x; }

// Slices of the band above y = x^2 / 8, uneven widths and slanted cuts: neighbours share a sloped face.
static void poly_chains_parabola_crates(demo_ctx_t *c, poly_chains_t *s) {
  enum { CRATES = POLY_CHAINS_CRATES };
  const f32 *widths = POLY_CHAINS_CRATE_WIDTHS, *skews = POLY_CHAINS_CRATE_SKEWS;
  const f32 thickness = 0.4f, x0 = -3.5f, span = 7.0f;
  f32 width_sum = 0.0f;
  for (s32 i = 0; i < CRATES; ++i) width_sum += widths[i];
  ek_vec2_t bottom[CRATES + 1], top[CRATES + 1];
  f32 xb = x0;
  for (s32 i = 0; i <= CRATES; ++i) {
    f32 xt = xb + skews[i];
    bottom[i] = (ek_vec2_t){ xb, poly_chains_floor_height(xb) };
    top[i] = (ek_vec2_t){ xt, poly_chains_floor_height(xt) + thickness };
    if (i < CRATES) xb += widths[i] * span / width_sum;
  }
  s->friction = 1.0f;
  for (s32 i = 0; i < CRATES; ++i) poly_chains_quad(s, bottom[i], bottom[i + 1], top[i + 1], top[i]);
  // Rim walls keep the ball in the bowl
  poly_chains_add(s, ek_phys2d_poly_offset_box(0.1f, 1.0f, (ek_vec2_t){ x0 - 0.2f, poly_chains_floor_height(x0) + 1.0f }, EK_PHYS2D_ROT_IDENTITY));
  poly_chains_add(s, ek_phys2d_poly_offset_box(0.1f, 1.0f, (ek_vec2_t){ -x0 + 0.2f, poly_chains_floor_height(x0) + 1.0f }, EK_PHYS2D_ROT_IDENTITY));

  const f32 radius = 0.25f;
  ek_vec2_t tangent = ek_phys2d_normalize(ek_vec2_sub(top[1], top[0]));
  poly_chains_player_t def = poly_chains_player_at(s, ek_phys2d_mul_add(ek_phys2d_lerp(top[0], top[1], 0.5f), radius, ek_phys2d_left_perp(tangent)));
  def.velocity = (ek_vec2_t){ s->speed * tangent.x, s->speed * tangent.y };
  def.angular_velocity = -s->speed / radius;
  def.lock_rotation = false;
  def.friction = 0.6f;
  poly_chains_player_circle(c, s, &def, radius);

  for (s32 i = 0; i <= CRATES; ++i) s->surface[i] = top[i];
  s->surface_count = CRATES + 1;
  f32 arc_length = 0.0f;
  for (s32 i = 1; i < CRATES; ++i) arc_length += ek_vec2_length(ek_vec2_sub(top[i], top[i - 1]));
  s->rest_height = radius;
  s->measure_start = 0.5f;
  s->path_length = arc_length;
}

static void poly_chains_build_scene(demo_ctx_t *c, poly_chains_t *s) {
  switch (s->scene) {
  case POLY_CHAINS_SLIDING_BOX:
  case POLY_CHAINS_MISALIGNED_TILES: {
    f32 step = s->scene == POLY_CHAINS_MISALIGNED_TILES ? s->knob : 0.0f;
    poly_chains_floor(s, -24.0f, 24, 2.0f, 0.0f, step);
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -22.0f, 0.5f });
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    poly_chains_flat_surface(s, (ek_vec2_t){ -22.0f, 0.0f }, (ek_vec2_t){ 24.0f, 0.0f }, 0.5f, 0.5f, 40.0f);
  } break;

  case POLY_CHAINS_TILTED_BOX: {
    poly_chains_floor(s, -24.0f, 24, 2.0f, 0.0f, 0.0f);
    const f32 h = 0.5f;
    ek_phys2d_rot_t q = ek_phys2d_rot_make(s->knob * EK_PI / 180.0f);
    f32 rest_height = h * (ek_absf(q.s) + q.c); // the lowest corner touches the floor
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -22.0f, rest_height });
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_offset_box(h, h, (ek_vec2_t){ 0.0f, 0.0f }, q));
    poly_chains_flat_surface(s, (ek_vec2_t){ -22.0f, 0.0f }, (ek_vec2_t){ 24.0f, 0.0f }, rest_height, 0.5f, 40.0f);
  } break;

  case POLY_CHAINS_FAST_LANDING: {
    poly_chains_floor(s, -24.0f, 96, 0.5f, 0.0f, 0.0f);
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -22.0f, 3.0f });
    def.velocity = (ek_vec2_t){ s->speed, -15.0f };
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    // Landing takes about 0.17 seconds
    poly_chains_flat_surface(s, (ek_vec2_t){ -22.0f, 0.0f }, (ek_vec2_t){ 24.0f, 0.0f }, 0.5f, 0.3f * s->speed, EK_MIN(3.0f * s->speed, 40.0f));
  } break;

  case POLY_CHAINS_MARBLE: {
    s->friction = 0.01f;
    poly_chains_tiled_block(s, -10.0f, -1.0f, 10.0f, 0.0f, 20, 1);
    const f32 radius = 0.2f;
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -9.5f, radius });
    def.lock_rotation = false;
    def.is_bullet = true;
    def.friction = 0.01f;
    def.restitution = 0.1f;
    poly_chains_player_circle(c, s, &def, radius);
    poly_chains_flat_surface(s, (ek_vec2_t){ -6.0f, 0.0f }, (ek_vec2_t){ 10.0f, 0.0f }, radius, -3.0f, 14.0f);
  } break;

  case POLY_CHAINS_SLOPE_TILES:
  case POLY_CHAINS_SLOPE_TRIANGLES: {
    f32 slope = 30.0f * EK_PI / 180.0f;
    ek_vec2_t down = { ek_cosf(slope), -ek_sinf(slope) };
    ek_vec2_t up = ek_phys2d_left_perp(down);
    ek_vec2_t origin = { -13.0f, 10.0f };
    ek_vec2_t points[31];
    for (s32 i = 0; i <= 30; ++i) points[i] = ek_phys2d_mul_add(origin, (f32)i, down);
    // Slanted slabs with vertical cuts share whole edges. Triangles touch at one corner, which leaves the step face
    // below each corner exposed to the slope.
    ek_vec2_t thickness = { 0.0f, 0.5f };
    for (s32 i = 0; i < 30; ++i) {
      if (s->scene == POLY_CHAINS_SLOPE_TILES) {
        poly_chains_quad(s, points[i], points[i + 1], ek_vec2_sub(points[i + 1], thickness), ek_vec2_sub(points[i], thickness));
      } else {
        ek_vec2_t triangle[3] = { points[i], points[i + 1], { points[i].x, points[i + 1].y } };
        poly_chains_hull(s, triangle, 3u);
      }
    }
    // Low friction lets a caught corner tip the box over
    const f32 h = 0.5f;
    poly_chains_player_t def = poly_chains_player_at(s, ek_phys2d_mul_add(ek_vec2_add(origin, down), h, up));
    def.velocity = (ek_vec2_t){ s->speed * down.x, s->speed * down.y };
    def.lock_rotation = false;
    def.friction = 0.1f;
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_offset_box(h, h, (ek_vec2_t){ 0.0f, 0.0f }, ek_phys2d_rot_make(-slope)));
    poly_chains_flat_surface(s, points[0], points[30], h, 1.5f, 26.0f);
  } break;

  case POLY_CHAINS_TILE_WALL: {
    poly_chains_floor(s, -12.0f, 12, 2.0f, 0.0f, 0.0f);
    poly_chains_tiled_block(s, 2.0f, 0.0f, 3.5f, 1.0f, 3, 4);
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -10.0f, 0.5f });
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    s->push = (ek_vec2_t){ 20.0f, 0.0f };
    poly_chains_flat_surface(s, (ek_vec2_t){ -10.0f, 0.0f }, (ek_vec2_t){ 12.0f, 0.0f }, 0.5f, 0.5f, 14.0f);
  } break;

  case POLY_CHAINS_CLIFF_PIT: {
    poly_chains_floor(s, -16.0f, 6, 2.0f, 0.0f, 0.0f);
    poly_chains_tiled_block(s, -6.0f, -3.5f, -4.0f, -0.5f, 1, 6);
    poly_chains_tiled_block(s, -4.0f, -3.5f, 0.0f, -3.0f, 2, 1);
    poly_chains_tiled_block(s, 0.0f, -3.5f, 2.0f, -0.5f, 1, 6);
    poly_chains_floor(s, 0.0f, 8, 2.0f, 0.0f, 0.0f);
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -14.0f, 0.5f });
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    s->measure = false;
  } break;

  case POLY_CHAINS_WALL_SLIDE: {
    poly_chains_tiled_block(s, -4.0f, 0.0f, -3.0f, 10.0f, 1, 20);
    poly_chains_tiled_block(s, -5.0f, -0.5f, 5.0f, 0.0f, 5, 1);
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -2.5f, 9.0f });
    def.velocity = (ek_vec2_t){ 0.0f, -s->speed };
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    s->push = (ek_vec2_t){ -20.0f, 0.0f };
    // Progress runs down the wall face
    poly_chains_flat_surface(s, (ek_vec2_t){ -3.0f, 9.0f }, (ek_vec2_t){ -3.0f, 0.0f }, 0.5f, 0.3f, 7.5f);
  } break;

  case POLY_CHAINS_VEHICLE_CREST: {
    f32 slope = 20.0f * EK_PI / 180.0f;
    ek_vec2_t crest = { -6.0f, 0.0f };
    ek_vec2_t foot = { crest.x + 2.0f / ek_tanf(slope), -2.0f };
    poly_chains_floor(s, -20.0f, 7, 2.0f, 0.0f, 0.0f);
    for (s32 i = 0; i < 3; ++i) {
      ek_vec2_t a = ek_phys2d_lerp(crest, foot, (f32)i / 3.0f);
      ek_vec2_t b = ek_phys2d_lerp(crest, foot, (f32)(i + 1) / 3.0f);
      poly_chains_quad(s, a, b, (ek_vec2_t){ b.x, -2.5f }, (ek_vec2_t){ a.x, -2.5f });
    }
    poly_chains_floor(s, foot.x, 10, 2.0f, -2.0f, 0.0f);
    const f32 radius = 0.4f;
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -16.0f, radius });
    def.lock_rotation = false;
    ek_phys2d_shape_desc_t sd = poly_chains_player_body(c, s, &def);
    ek_phys2d_shape_create_circle(c->world, s->player, &sd, &(ek_phys2d_circle_t){ { -1.5f, 0.0f }, radius });
    ek_phys2d_shape_create_circle(c->world, s->player, &sd, &(ek_phys2d_circle_t){ { 1.5f, 0.0f }, radius });
    sd.density = 0.2f;
    ek_phys2d_polygon_t chassis = ek_phys2d_poly_offset_box(2.0f, 0.3f, (ek_vec2_t){ 0.0f, 0.9f }, EK_PHYS2D_ROT_IDENTITY);
    ek_phys2d_shape_create_polygon(c->world, s->player, &sd, &chassis);
    s->measure = false;
  } break;

  case POLY_CHAINS_SMALL_GAPS: {
    f32 x = -22.0f;
    for (s32 i = 0; i < 20; ++i) {
      poly_chains_box(s, x, -0.5f, x + 2.0f, 0.0f);
      x += 2.0f + s->knob;
    }
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -20.0f, 0.5f });
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    poly_chains_flat_surface(s, (ek_vec2_t){ -20.0f, 0.0f }, (ek_vec2_t){ 20.0f, 0.0f }, 0.5f, 0.5f, 30.0f);
  } break;

  case POLY_CHAINS_PARABOLA_CRATES: poly_chains_parabola_crates(c, s); break;

  case POLY_CHAINS_TILE_HOLE: {
    // A 20 by 8 map of 1 m tiles with a 16 by 4 hole
    for (s32 i = 0; i < 20; ++i) {
      for (s32 j = 0; j < 8; ++j) {
        bool in_hole = 2 <= i && i < 18 && 2 <= j && j < 6;
        if (!in_hole) poly_chains_box(s, -10.0f + (f32)i, (f32)j, -9.0f + (f32)i, (f32)j + 1.0f);
      }
    }
    poly_chains_player_t def = poly_chains_player_at(s, (ek_vec2_t){ -7.0f, 2.5f });
    poly_chains_player_polygon(c, s, &def, ek_phys2d_poly_box(0.5f, 0.5f));
    // Measuring stops before the box reaches the far wall
    poly_chains_flat_surface(s, (ek_vec2_t){ -7.0f, 2.0f }, (ek_vec2_t){ 8.0f, 2.0f }, 0.5f, 0.5f, 13.0f);
  } break;

  default: break;
  }
}

static void poly_chains_terrain(demo_ctx_t *c, poly_chains_t *s) {
  s->ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
  if (!s->use_chains) {
    ek_phys2d_shape_desc_t sd = { .material.friction = s->friction, .zero_friction = s->friction == 0.0f };
    for (u32 i = 0u; i < s->polygon_count; ++i) ek_phys2d_shape_create_polygon(c->world, s->ground, &sd, &s->polygons[i]);
    return;
  }
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_phys2d_chain_build_result_t result = ek_phys2d_compute_chains(t.arena, s->polygons, s->polygon_count, s->weld_tolerance, DEMO_LINEAR_SLOP);
  ek_phys_material_t material = { .friction = s->friction };
  for (u32 i = 0u; i < result.chain_count; ++i) {
    const ek_phys2d_chain_loop_t *chain = &result.chains[i];
    ek_phys2d_chain_create(c->world, s->ground, &(ek_phys2d_chain_desc_t){
      .points = chain->points, .count = chain->count, .is_loop = true, .materials = &material, .material_count = 1u });
    s->point_count += (s32)chain->count;
  }
  s->chain_count = (s32)result.chain_count;
  s->chain_status = result.status;
  ek_temp_end(t);
}

static void poly_chains_rebuild(demo_ctx_t *c, poly_chains_t *s) {
  if (s->ground.v != 0u) ek_phys2d_body_destroy(c->world, s->ground);
  if (s->player.v != 0u) ek_phys2d_body_destroy(c->world, s->player);
  s->ground = s->player = EK_PHYS2D_NULL_BODY;
  s->polygon_count = 0u;
  s->surface_count = 0u;
  s->chain_count = 0;
  s->point_count = 0;
  s->chain_status = EK_PHYS2D_CHAIN_OK;
  s->friction = 0.0f;
  s->push = (ek_vec2_t){ 0.0f, 0.0f };
  s->measure = true;
  s->rest_height = s->measure_start = s->path_length = 0.0f;
  s->progress = s->max_hop = s->max_sink = s->max_kick = 0.0f;
  s->snag_count = 0;
  s->last_tangent_speed = 0.0f;
  poly_chains_build_scene(c, s);
  poly_chains_terrain(c, s);
}

static void poly_chains_create(demo_ctx_t *c) {
  poly_chains_t *s = DEMO_STATE(poly_chains_t, c);
  if (!c->restart) {
    c->camera_center = (ek_vec2_t){ 0.0f, 10.0f };
    c->camera_zoom = 20.0f;
  }
  s->ground = s->player = EK_PHYS2D_NULL_BODY;
  s->scene = POLY_CHAINS_SLIDING_BOX;
  s->use_chains = false;
  s->weld_tolerance = DEMO_LINEAR_SLOP;
  poly_chains_defaults(s);
  poly_chains_rebuild(c, s);
}

static void poly_chains_update_metrics(demo_ctx_t *c, poly_chains_t *s) {
  ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->player);
  ek_vec2_t v = ek_phys2d_body_get_linear_velocity(c->world, s->player);
  u32 best_index = 0u;
  f32 best_distance = FLT_MAX, best_progress = 0.0f, arc_length = 0.0f;
  for (u32 i = 0u; i + 1u < s->surface_count; ++i) {
    ek_vec2_t a = s->surface[i];
    ek_vec2_t d = ek_vec2_sub(s->surface[i + 1u], a);
    f32 length = ek_vec2_length(d);
    f32 t = ek_vec2_dot(ek_vec2_sub(p, a), d) / (length * length);
    f32 tc = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    f32 distance = ek_vec2_length(ek_vec2_sub(p, ek_phys2d_mul_add(a, tc, d)));
    if (distance < best_distance) {
      best_index = i;
      best_distance = distance;
      best_progress = arc_length + t * length;
    }
    arc_length += length;
  }
  ek_vec2_t a = s->surface[best_index];
  ek_vec2_t tangent = ek_phys2d_normalize(ek_vec2_sub(s->surface[best_index + 1u], a));
  ek_vec2_t normal = ek_phys2d_left_perp(tangent);
  f32 height = ek_vec2_dot(ek_vec2_sub(p, a), normal);
  f32 tangent_speed = ek_vec2_dot(v, tangent);
  s->progress = best_progress;
  if (s->measure_start <= s->progress && s->progress <= s->path_length) {
    s->max_hop = EK_MAX(s->max_hop, height - s->rest_height);
    s->max_sink = EK_MAX(s->max_sink, s->rest_height - height);
    s->max_kick = EK_MAX(s->max_kick, ek_vec2_dot(v, normal));
    // Slow climbs lose 10% a step without any ghost
    if (s->last_tangent_speed > 1.0f && tangent_speed < 0.9f * s->last_tangent_speed) s->snag_count += 1;
  }
  s->last_tangent_speed = tangent_speed;
}

static void poly_chains_step(demo_ctx_t *c) {
  poly_chains_t *s = DEMO_STATE(poly_chains_t, c);
  if (s->push.x != 0.0f || s->push.y != 0.0f) {
    f32 mass = ek_phys2d_body_get_mass(c->world, s->player);
    ek_phys2d_body_apply_force_to_center(c->world, s->player, (ek_vec2_t){ mass * s->push.x, mass * s->push.y }, true);
  }
  demo_world_step(c);
  if (c->time_step > 0.0f && s->measure) poly_chains_update_metrics(c, s);

  demo_text(c, "{}", sp_fmt_cstr(POLY_CHAINS_SCENES[s->scene].summary));
  if (s->use_chains) {
    demo_text(c, "{} polygons became {} chain loops with {} points", sp_fmt_uint(s->polygon_count), sp_fmt_int(s->chain_count), sp_fmt_int(s->point_count));
    if (s->chain_status == EK_PHYS2D_CHAIN_CORNER_TOUCH) demo_text(c, "status: polygons touch at a corner");
    else if (s->chain_status == EK_PHYS2D_CHAIN_OVERLAP) demo_text(c, "status: polygons overlap");
  } else {
    demo_text(c, "{} polygons", sp_fmt_uint(s->polygon_count));
  }
  if (s->measure) {
    demo_text(c, "progress {} of {}", sp_fmt_str(demo_f(c, s->progress, 2)), sp_fmt_str(demo_f(c, s->path_length, 2)));
    demo_text(c, "max hop {}, max sink {}, max kick {}, snags {}", sp_fmt_str(demo_f(c, s->max_hop, 4)), sp_fmt_str(demo_f(c, s->max_sink, 4)),
              sp_fmt_str(demo_f(c, s->max_kick, 3)), sp_fmt_int(s->snag_count));
  }
  ek_vec2_t p = ek_phys2d_body_get_position(c->world, s->player);
  demo_text(c, "position ({}, {})", sp_fmt_str(demo_f(c, p.x, 2)), sp_fmt_str(demo_f(c, p.y, 2)));
}

enum { POLY_CHAINS_P_SCENE, POLY_CHAINS_P_CHAINS, POLY_CHAINS_P_WELD, POLY_CHAINS_P_SPEED, POLY_CHAINS_P_GRAVITY, POLY_CHAINS_P_STEP,
       POLY_CHAINS_P_TILT, POLY_CHAINS_P_GAP, POLY_CHAINS_P_RELAUNCH, POLY_CHAINS_P_DEFAULTS };

static void poly_chains_changed(demo_ctx_t *c, u32 param) {
  poly_chains_t *s = DEMO_STATE(poly_chains_t, c);
  if (param == POLY_CHAINS_P_SCENE || param == POLY_CHAINS_P_DEFAULTS) poly_chains_defaults(s);
  poly_chains_rebuild(c, s);
}

// Weld shows with chains; the knob is one slider whose name and range follow the scene.
static bool poly_chains_visible(const demo_ctx_t *c, u32 param) {
  const poly_chains_t *s = (const poly_chains_t *)c->state;
  switch (param) {
  case POLY_CHAINS_P_WELD: return s->use_chains;
  case POLY_CHAINS_P_STEP: return s->scene == POLY_CHAINS_MISALIGNED_TILES;
  case POLY_CHAINS_P_TILT: return s->scene == POLY_CHAINS_TILTED_BOX;
  case POLY_CHAINS_P_GAP: return s->scene == POLY_CHAINS_SMALL_GAPS;
  default: return true;
  }
}

static const demo_param_t POLY_CHAINS_PARAMS[] = {
  DEMO_PARAM_CHOICE(poly_chains_t, scene, "Scene", POLY_CHAINS_SCENE_NAMES),
  DEMO_PARAM_BOOL(poly_chains_t, use_chains, "Chains"),
  DEMO_PARAM_F32(poly_chains_t, weld_tolerance, "Weld", DEMO_LINEAR_SLOP, 0.25f),
  DEMO_PARAM_F32(poly_chains_t, speed, "Speed", 0.0f, 100.0f),
  DEMO_PARAM_F32(poly_chains_t, gravity_scale, "Gravity", 1.0f, 100.0f),
  DEMO_PARAM_F32(poly_chains_t, knob, "step height", 0.0f, 0.05f),
  DEMO_PARAM_F32(poly_chains_t, knob, "tilt (deg)", 0.0f, 45.0f),
  DEMO_PARAM_F32(poly_chains_t, knob, "gap", 0.0f, 0.2f),
  DEMO_PARAM_BUTTON("Relaunch"),
  DEMO_PARAM_BUTTON("Defaults"),
};

static const demo_def_t DEMO_POLYGON_CHAINS = {
  .category = "Continuous", .name = "Polygon Chains",
  .help = "Tile terrain as polygons or welded chain loops, measured against a sliding or rolling player.",
  .state_size = sizeof(poly_chains_t), .params = DEMO_PARAMS(POLY_CHAINS_PARAMS), .create = poly_chains_create,
  .step = poly_chains_step, .changed = poly_chains_changed, .visible = poly_chains_visible,
};
