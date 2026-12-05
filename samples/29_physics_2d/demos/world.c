// World: big and far worlds. Tiles (a tile world 400 m wide in dev builds, 24 km in release, as tiles or chains
// built per chunk like a streaming world; boxes, ragdolls, donuts, a car and a moving explosion; A/S/D drive),
// Far Pyramid and Far Ragdolls (10000 km from the origin), Far Gate (Gear Lift 1000 km out). ek's positions are f32,
// as Box2D's in its single-precision build: far from the origin the float grid is coarse, and these show it.

#ifdef EK_DEV
#define TILE_WORLD_CYCLES 10 // Box2D's samples in a debug build
#else
#define TILE_WORLD_CYCLES 600
#endif
#define TILE_WORLD_PERIOD 40.0f
#define TILE_WORLD_GRID 1.0f
#define TILE_WORLD_COLUMNS (TILE_WORLD_CYCLES * 40) // period / grid
#define TILE_WORLD_COLUMNS_PER_BODY 40
#define TILE_WORLD_MAX_GROUNDS ((TILE_WORLD_COLUMNS + TILE_WORLD_COLUMNS_PER_BODY - 1) / TILE_WORLD_COLUMNS_PER_BODY)

static const u32 TILE_WORLD_CHUNK_COLORS[6] = {
  DEMO_COLOR_GOLD, DEMO_COLOR_DEEP_SKY_BLUE, DEMO_COLOR_ORCHID, DEMO_COLOR_LIME_GREEN, DEMO_COLOR_TOMATO, DEMO_COLOR_AQUAMARINE,
};

typedef struct {
  car_t car;
  ek_vec2_t view_position, explosion_position;
  s32 cycle_index;
  f32 speed;
  bool explode, follow_car, use_chains;
  ek_phys2d_body_h grounds[TILE_WORLD_MAX_GROUNDS];
  u32 ground_count;
  s32 loop_count, problem_chunk_count, chain_count, tile_count;
} tile_world_t;

static inline ek_color_t tile_world_color(u32 rgb) { return ek_color_hex((rgb << 8) | 0xFFu); }

static s32 tile_world_column_height(f32 x) {
  f32 omega = 2.0f * EK_PI / TILE_WORLD_PERIOD;
  const f32 height = 4.0f;
  return (s32)(height * ek_cosf(omega * x)) + 12;
}

static void tile_world_tiles(demo_ctx_t *c, tile_world_t *s, f32 x_start) {
  // Static shapes made without looking for contacts are much cheaper
  ek_phys2d_shape_desc_t sd = { .skip_contact_creation = true };
  f32 x_body = x_start, x_shape = x_start;
  ek_phys2d_body_h ground = EK_PHYS2D_NULL_BODY;
  for (s32 i = 0; i < TILE_WORLD_COLUMNS; ++i) {
    // A new body every 40 columns keeps shapes near their body's origin: contact points are relative to it, which
    // keeps contacts steady far from the world's origin
    if (i % TILE_WORLD_COLUMNS_PER_BODY == 0) {
      ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { x_body, 0.0f } });
      s->grounds[s->ground_count++] = ground;
      x_shape = 0.0f;
      sd.material.custom_color = tile_world_color(TILE_WORLD_CHUNK_COLORS[(s->ground_count - 1u) % 6u]);
    }
    f32 y = 0.0f;
    s32 y_count = tile_world_column_height(x_body);
    for (s32 j = 0; j < y_count; ++j) {
      ek_phys2d_polygon_t square = ek_phys2d_poly_offset_box(0.4f * TILE_WORLD_GRID, 0.4f * TILE_WORLD_GRID, (ek_vec2_t){ x_shape, y }, EK_PHYS2D_ROT_IDENTITY);
      square.radius = 0.1f;
      ek_phys2d_shape_create_polygon(c->world, ground, &sd, &square);
      y += TILE_WORLD_GRID;
    }
    x_body += TILE_WORLD_GRID;
    x_shape += TILE_WORLD_GRID;
  }
}

// Each ground body builds its own chains, as a streaming world builds a chunk: it sees one neighbour column on each
// side, keeps the segments inside its span, and takes the ghosts at its open ends from the neighbours, so chunks link
// without a seam. A face on a boundary goes to the chunk on the right; a flat surface across a boundary ends there.
static void tile_world_chains(demo_ctx_t *c, tile_world_t *s, f32 x_start) {
  ek_temp_t t = ek_scratch_begin(NULL);
  s32 column_count = TILE_WORLD_COLUMNS;
  s32 body_count = (column_count + TILE_WORLD_COLUMNS_PER_BODY - 1) / TILE_WORLD_COLUMNS_PER_BODY;
  s32 *heights = EK_PUSH_ARRAY(t.arena, s32, (u64)column_count);
  f32 *column_x = EK_PUSH_ARRAY(t.arena, f32, (u64)column_count);
  f32 x = x_start;
  for (s32 i = 0; i < column_count; ++i) {
    column_x[i] = x;
    heights[i] = tile_world_column_height(x);
    x += TILE_WORLD_GRID;
  }
  s->loop_count = s->problem_chunk_count = s->chain_count = s->tile_count = 0;
  // A chunk's polygons: its columns and one on each side, at most 16 tiles each
  u32 polygon_capacity = (TILE_WORLD_COLUMNS_PER_BODY + 2) * 16;
  ek_phys2d_polygon_t *polygons = EK_PUSH_ARRAY(t.arena, ek_phys2d_polygon_t, polygon_capacity);
  for (s32 body_index = 0; body_index < body_count; ++body_index) {
    ek_temp_t chunk = ek_temp_begin(t.arena);
    s32 first = body_index * TILE_WORLD_COLUMNS_PER_BODY;
    s32 last = EK_MIN(first + TILE_WORLD_COLUMNS_PER_BODY, column_count) - 1;
    s32 halo_first = EK_MAX(first - 1, 0), halo_last = EK_MIN(last + 1, column_count - 1);
    // The tile builder ignores the polygon radius: the rounded square's full extent
    u32 polygon_count = 0u;
    for (s32 i = halo_first; i <= halo_last; ++i) {
      for (s32 j = 0; j < heights[i] && polygon_count < polygon_capacity; ++j) {
        ek_vec2_t center = { (f32)(i - first) * TILE_WORLD_GRID, (f32)j * TILE_WORLD_GRID };
        polygons[polygon_count++] = ek_phys2d_poly_offset_box(0.5f * TILE_WORLD_GRID, 0.5f * TILE_WORLD_GRID, center, EK_PHYS2D_ROT_IDENTITY);
      }
    }
    s->tile_count += (s32)polygon_count;
    ek_phys2d_chain_build_result_t result = ek_phys2d_compute_chains(chunk.arena, polygons, polygon_count, DEMO_LINEAR_SLOP, DEMO_LINEAR_SLOP);
    s->loop_count += (s32)result.chain_count;
    s->problem_chunk_count += result.status == EK_PHYS2D_CHAIN_OK ? 0 : 1;
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ .position = { column_x[first], 0.0f } });
    s->grounds[s->ground_count++] = ground;
    // A colour per chunk shows where the chains end and link
    ek_phys_material_t material = { .friction = 0.6f, .custom_color = tile_world_color(TILE_WORLD_CHUNK_COLORS[body_index % 6]) };
    // The world's ends keep their caps
    f32 lower = body_index == 0 ? -FLT_MAX : -0.5f * TILE_WORLD_GRID;
    f32 upper = body_index == body_count - 1 ? FLT_MAX : ((f32)(last - first) + 0.5f) * TILE_WORLD_GRID;
    f32 cuts[2] = { lower, upper };
    for (u32 loop_index = 0u; loop_index < result.chain_count; ++loop_index) {
      const ek_phys2d_chain_loop_t *loop = &result.chains[loop_index];
      // Each segment splits at most twice: 3 points and 3 keeps per input point
      ek_vec2_t *points = EK_PUSH_ARRAY(chunk.arena, ek_vec2_t, 3u * (u64)loop->count + 1u);
      bool *keep = EK_PUSH_ARRAY(chunk.arena, bool, 3u * (u64)loop->count + 1u);
      u32 n = 0u, keep_count = 0u;
      for (u32 i = 0u; i < loop->count; ++i) {
        ek_vec2_t a = loop->points[i];
        ek_vec2_t b = loop->points[i + 1u < loop->count ? i + 1u : 0u];
        points[n++] = a;
        // Split where the segment crosses the span, nearest cut first
        for (u32 k = 0u; k < 2u; ++k) {
          f32 cut = cuts[a.x < b.x ? k : 1u - k];
          bool crosses = EK_MIN(a.x, b.x) + 2.0f * DEMO_LINEAR_SLOP < cut && cut < EK_MAX(a.x, b.x) - 2.0f * DEMO_LINEAR_SLOP;
          if (crosses) {
            f32 tt = (cut - a.x) / (b.x - a.x);
            f32 mid_x = 0.5f * (points[n - 1u].x + cut);
            keep[keep_count++] = lower <= mid_x && mid_x < upper;
            points[n++] = (ek_vec2_t){ cut, a.y + tt * (b.y - a.y) };
          }
        }
        f32 mid_x = 0.5f * (points[n - 1u].x + b.x);
        keep[keep_count++] = lower <= mid_x && mid_x < upper;
      }
      u32 kept = 0u;
      for (u32 i = 0u; i < keep_count; ++i) kept += keep[i] ? 1u : 0u;
      if (kept == 0u) continue;
      if (kept == n) {
        ek_phys2d_chain_create(c->world, ground, &(ek_phys2d_chain_desc_t){
          .points = points, .count = n, .is_loop = true, .materials = &material, .material_count = 1u });
        s->chain_count += 1;
        continue;
      }
      // Each run of kept segments becomes an open chain, its ghosts from the neighbour columns
      for (u32 i = 0u; i < n; ++i) {
        if (!keep[i] || keep[(i + n - 1u) % n]) continue;
        u32 segment_count = 0u;
        while (keep[(i + segment_count) % n]) segment_count += 1u;
        ek_vec2_t *run = EK_PUSH_ARRAY(chunk.arena, ek_vec2_t, segment_count + 1u);
        for (u32 j = 0u; j <= segment_count; ++j) run[j] = points[(i + j) % n];
        ek_phys2d_chain_create(c->world, ground, &(ek_phys2d_chain_desc_t){
          .points = run, .count = segment_count + 1u, .has_ghosts = true,
          .ghost1 = points[(i + n - 1u) % n], .ghost2 = points[(i + segment_count + 1u) % n],
          .materials = &material, .material_count = 1u });
        s->chain_count += 1;
      }
    }
    ek_temp_end(chunk);
  }
  ek_temp_end(t);
}

// Only the ground bodies: the swap happens between two steps with everything else live.
static void tile_world_terrain(demo_ctx_t *c, tile_world_t *s) {
  for (u32 i = 0u; i < s->ground_count; ++i) ek_phys2d_body_destroy(c->world, s->grounds[i]);
  s->ground_count = 0u;
  f32 x_start = -0.5f * ((f32)TILE_WORLD_CYCLES * TILE_WORLD_PERIOD);
  if (s->use_chains) tile_world_chains(c, s, x_start);
  else tile_world_tiles(c, s, x_start);
}

static void tile_world_create(demo_ctx_t *c) {
  tile_world_t *s = DEMO_STATE(tile_world_t, c);
  ek_phys2d_world_t *w = c->world;
  f32 x_start = -0.5f * ((f32)TILE_WORLD_CYCLES * TILE_WORLD_PERIOD);
  s->view_position = (ek_vec2_t){ x_start, 15.0f };
  if (!c->restart) {
    c->camera_center = s->view_position;
    c->camera_zoom = 25.0f * 1.0f;
  }
  tile_world_terrain(c, s);
  s32 human_index = 0;
  for (s32 cycle = 0; cycle < TILE_WORLD_CYCLES; ++cycle) {
    f32 x_base = (0.5f + (f32)cycle) * TILE_WORLD_PERIOD + x_start;
    s32 remainder = cycle % 3;
    if (remainder == 0) {
      ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { x_base - 3.0f, 10.0f } };
      ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.3f, 0.2f);
      for (s32 i = 0; i < 10; ++i) {
        bd.position.y = 10.0f;
        for (s32 j = 0; j < 5; ++j) {
          ek_phys2d_shape_create_polygon(w, ek_phys2d_body_create(w, &bd), NULL, &box);
          bd.position.y += 0.5f;
        }
        bd.position.x += 0.6f;
      }
    } else if (remainder == 1) {
      ek_vec2_t position = { x_base - 2.0f, 10.0f };
      for (s32 i = 0; i < 5; ++i) {
        human_t human = { 0 };
        human_create(&human, w, position, 1.5f, 0.05f, 0.0f, 0.0f, human_index + 1, NULL, false);
        human_index += 1;
        position.x += 1.0f;
      }
    } else {
      ek_vec2_t position = { x_base - 4.0f, 12.0f };
      for (s32 i = 0; i < 5; ++i) {
        donut_t donut = { 0 };
        donut_create(&donut, w, position, 0.75f, 0, false, NULL);
        position.x += 2.0f;
      }
    }
  }
  car_spawn(&s->car, w, (ek_vec2_t){ x_start + 20.0f, 40.0f }, 10.0f, 2.0f, 0.7f, 2000.0f, NULL);
  s->cycle_index = 0;
  s->speed = 0.0f;
  s->explosion_position = (ek_vec2_t){ (0.5f + (f32)s->cycle_index) * TILE_WORLD_PERIOD + x_start, 7.0f };
  s->explode = true;
  s->follow_car = false;
}

enum { TILE_WORLD_P_SPEED, TILE_WORLD_P_STOP, TILE_WORLD_P_EXPLODE, TILE_WORLD_P_FOLLOW, TILE_WORLD_P_CHAINS };

static void tile_world_changed(demo_ctx_t *c, u32 param) {
  tile_world_t *s = DEMO_STATE(tile_world_t, c);
  if (param == TILE_WORLD_P_STOP) s->speed = 0.0f;
  else if (param == TILE_WORLD_P_CHAINS) tile_world_terrain(c, s);
}

static void tile_world_step(demo_ctx_t *c) {
  tile_world_t *s = DEMO_STATE(tile_world_t, c);
  ek_phys2d_world_t *w = c->world;
  f32 span = 0.5f * (TILE_WORLD_PERIOD * (f32)TILE_WORLD_CYCLES);
  f32 time_step = c->hertz > 0.0f ? 1.0f / c->hertz : 0.0f;
  if (c->pause) time_step = 0.0f;
  s->view_position.x += time_step * s->speed;
  s->view_position.x = EK_MAX(-span, EK_MIN(s->view_position.x, span));
  if (s->speed != 0.0f) c->camera_center = s->view_position;
  if (s->follow_car) c->camera_center.x = ek_phys2d_body_get_position(w, s->car.chassis).x;
  const f32 radius = 2.0f;
  if ((c->step_count & 1u) == 1u && s->explode) {
    s->explosion_position.x = (0.5f + (f32)s->cycle_index) * TILE_WORLD_PERIOD - span;
    ek_phys2d_world_explode(w, &(ek_phys2d_explosion_t){ .position = s->explosion_position, .radius = radius, .falloff = 0.1f, .impulse_per_length = 1.0f });
    s->cycle_index = (s->cycle_index + 1) % TILE_WORLD_CYCLES;
  }
  if (s->explode) demo_draw_circle(c, s->explosion_position, radius, DEMO_COLOR_AZURE);
  if (demo_key_down(c, 'A')) car_set_speed(&s->car, w, 20.0f);
  if (demo_key_down(c, 'S')) car_set_speed(&s->car, w, 0.0f);
  if (demo_key_down(c, 'D')) car_set_speed(&s->car, w, -5.0f);
  demo_world_step(c);
  if (s->use_chains) {
    demo_text(c, "chains built over {} tiles", sp_fmt_int(s->tile_count)); // Box2D prints the time it took too
    demo_text(c, "{} chunks: {} loops trimmed to {} chains", sp_fmt_uint(s->ground_count), sp_fmt_int(s->loop_count), sp_fmt_int(s->chain_count));
    if (s->problem_chunk_count > 0) demo_text(c, "{} chunks reported ambiguous input", sp_fmt_int(s->problem_chunk_count));
  }
}

static const demo_param_t TILE_WORLD_PARAMS[] = {
  DEMO_PARAM_F32(tile_world_t, speed, "speed", -400.0f, 400.0f),
  DEMO_PARAM_BUTTON("stop"),
  DEMO_PARAM_BOOL(tile_world_t, explode, "explode"),
  DEMO_PARAM_BOOL(tile_world_t, follow_car, "follow car"),
  DEMO_PARAM_BOOL(tile_world_t, use_chains, "chains"),
};

// ---------------------------------------------------------------------------

#define FAR_ORIGIN_X 10.0e6f // exact in a float, so whole box offsets stay exact

static void far_precision_text(demo_ctx_t *c) { demo_text(c, "Single precision"); }

static void far_pyramid_create(demo_ctx_t *c) {
  ek_phys2d_world_t *w = c->world;
  ek_vec2_t origin = { FAR_ORIGIN_X, 0.0f };
  c->camera_center = ek_vec2_add(origin, (ek_vec2_t){ 0.0f, 12.0f });
  c->camera_zoom = 17.0f;
  const f32 h = 0.25f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = origin });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -40.0f, 0.0f }, { 40.0f, 0.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(h, h);
  const s32 base_count = 50;
  for (s32 i = 0; i < base_count; ++i) {
    f32 y = (2.0f * (f32)i + 1.0f) * h;
    for (s32 j = i; j < base_count; ++j) {
      f32 x = ((f32)i + 1.0f) * h + 2.0f * (f32)(j - i) * h - h * (f32)base_count;
      ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = ek_vec2_add(origin, (ek_vec2_t){ x, y }) });
      ek_phys2d_shape_create_polygon(w, body, NULL, &box);
    }
  }
}

static void far_pyramid_step(demo_ctx_t *c) {
  demo_world_step(c);
  far_precision_text(c);
  demo_text(c, "view center {} km from world origin", sp_fmt_str(demo_f(c, 0.001f * c->camera_center.x, 0)));
}

#define FAR_RAGDOLL_COLUMNS 5
#define FAR_RAGDOLL_ROWS 5

typedef struct {
  human_t humans[FAR_RAGDOLL_COLUMNS * FAR_RAGDOLL_ROWS];
  s32 human_count;
} far_ragdolls_t;

static void far_ragdolls_create(demo_ctx_t *c) {
  far_ragdolls_t *s = DEMO_STATE(far_ragdolls_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_vec2_t origin = { FAR_ORIGIN_X, 0.0f };
  c->camera_center = ek_vec2_add(origin, (ek_vec2_t){ 0.0f, 6.0f });
  c->camera_zoom = 10.0f;
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = origin });
  const f32 wd = 6.0f, ht = 12.0f;
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -wd, 0.0f }, { wd, 0.0f } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -wd, 0.0f }, { -wd, ht } });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { wd, 0.0f }, { wd, ht } });
  const f32 scale = 1.0f;
  s32 index = 0;
  for (s32 i = 0; i < FAR_RAGDOLL_ROWS; ++i) {
    for (s32 j = 0; j < FAR_RAGDOLL_COLUMNS; ++j) {
      f32 x = 2.4f * scale * ((f32)j - 0.5f * (f32)(FAR_RAGDOLL_COLUMNS - 1)) + demo_random_float_range(c, -0.3f, 0.3f);
      f32 y = 2.0f + 2.2f * scale * (f32)i;
      human_create(&s->humans[index], w, ek_vec2_add(origin, (ek_vec2_t){ x, y }), scale, 0.05f, 1.0f, 0.5f, index + 1, NULL, false);
      index += 1;
    }
  }
  s->human_count = index;
}

static void far_ragdolls_step(demo_ctx_t *c) {
  demo_world_step(c);
  far_precision_text(c);
  demo_text(c, "{} ragdolls piled {} km from the world origin", sp_fmt_int(DEMO_STATE(far_ragdolls_t, c)->human_count),
            sp_fmt_str(demo_f(c, 0.001f * c->camera_center.x, 0)));
}

// Gear Lift 1000 km out: the float grid there (on screen) is coarser than the gear teeth, so it grinds and jitters.
#define FAR_GATE_ORIGIN_X 1.0e6f

static void far_gate_create(demo_ctx_t *c) {
  ek_vec2_t origin = { FAR_GATE_ORIGIN_X, 0.0f };
  c->camera_center = ek_vec2_add(origin, (ek_vec2_t){ 0.0f, 6.0f });
  c->camera_zoom = 7.0f;
  gear_lift_build(c, DEMO_STATE(gear_lift_t, c), origin, -0.3f);
}

static void far_gate_step(demo_ctx_t *c) {
  gear_lift_step(c);
  f32 fx = FAR_GATE_ORIGIN_X;
  u32 bits;
  EK_MEM_COPY(&bits, &fx, sizeof bits);
  bits += 1u;
  f32 next;
  EK_MEM_COPY(&next, &bits, sizeof next);
  far_precision_text(c);
  demo_text(c, "{} km from the origin", sp_fmt_str(demo_f(c, FAR_GATE_ORIGIN_X / 1000.0f, 0)));
  demo_text(c, "float grid step here = {} m, gear teeth are about 0.12 m", sp_fmt_str(demo_g(c, next - fx)));
}

// ---------------------------------------------------------------------------

static const demo_def_t DEMO_TILE_WORLD = {
  .category = "World", .name = "Tiles", .help = "A tile world with a moving explosion. A, S, D drive the car; chains builds chunks of chains.",
  .keys = "ASD", .state_size = sizeof(tile_world_t),
#ifndef EK_DEV
  .world = { .max_bodies = 32768u, .max_shapes = 327680u, .max_contacts = 262144u, .max_joints = 32768u, .max_islands = 32768u, .max_chains = 8192u },
#endif
  .params = DEMO_PARAMS(TILE_WORLD_PARAMS), .create = tile_world_create, .step = tile_world_step, .changed = tile_world_changed,
};
static const demo_def_t DEMO_FAR_PYRAMID = {
  .category = "World", .name = "Far Pyramid", .help = "A pyramid 10000 km from the origin: f32 positions round to a metre there.",
  .create = far_pyramid_create, .step = far_pyramid_step,
};
static const demo_def_t DEMO_FAR_RAGDOLLS = {
  .category = "World", .name = "Far Ragdolls", .help = "25 ragdolls piled 10000 km from the origin.",
  .state_size = sizeof(far_ragdolls_t), .create = far_ragdolls_create, .step = far_ragdolls_step,
};
static const demo_def_t DEMO_FAR_GATE = {
  .category = "World", .name = "Far Gate", .help = "Gear Lift 1000 km out: the float grid is coarser than the teeth. A and D: motor speed.",
  .keys = "AD", .state_size = sizeof(gear_lift_t), .params = DEMO_PARAMS(GEAR_LIFT_PARAMS), .create = far_gate_create,
  .step = far_gate_step, .changed = gear_lift_changed,
};
