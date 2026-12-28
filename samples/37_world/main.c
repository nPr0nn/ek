// Sample 37: a world of entities and components (world/ek_world.h). Stations made from a prefab, their guns as children,
// shoot rocks that break into smaller ones; every system runs on all lanes and comes out the same on any number.
//
//   Click a station   Hold R back in time   F5 save   F9 load
//
// Everything that is the game is in the world, the clock too, so going back in time is keeping a snapshot of every
// other tick, and a save is one call.
#include "ek.h"

#define WIDTH 1280.0f
#define HEIGHT 720.0f
#define DT (1.0f / 60.0f)
#define ROCKS 420u
#define PAST 180u // snapshots kept: 6 seconds

typedef struct { u32 tick, broken; } round_t;
EK_REFLECT(round_t, EK_FIELD(u32, tick), EK_FIELD(u32, broken));

typedef struct { ek_vec2_t speed; f32 spin; } moving_t;
EK_REFLECT(moving_t, EK_FIELD(ek_vec2_t, speed), EK_FIELD(f32, spin));

typedef struct { f32 radius, hue; } rock_t;
EK_REFLECT(rock_t, EK_FIELD(f32, radius), EK_FIELD(f32, hue));

typedef struct { ek_vec2_t from; } hit_t; // on a rock for one tick: the bullet's speed
EK_REFLECT(hit_t, EK_FIELD(ek_vec2_t, from));

typedef struct { f32 wait; } gun_t; // seconds to its next shot
EK_REFLECT(gun_t, EK_FIELD(f32, wait));

typedef struct { f32 left, hue; } life_t; // seconds
EK_REFLECT(life_t, EK_FIELD(f32, left), EK_FIELD(f32, hue));

#define COMPONENTS(C, TAG) \
  C(ek_place2d_t) C(ek_placed2d_t) C(round_t) C(moving_t) C(rock_t) C(hit_t) C(gun_t) C(life_t) TAG(station) TAG(bullet) TAG(spark)
EK_COMPONENTS(components, COMPONENTS);

typedef struct {
  ek_world_t *world, *prefabs;
  ek_entity_t station;         // in prefabs
  ek_arena_t *past[PAST];      // a ring of snapshots, each in an arena of its own
  sp_mem_slice_t snapshots[PAST];
  u32 newest, kept;
  f32 behind;                  // time not simulated yet
  ek_request_t load;
  const c8 *said;
} state_t;

static f32 chance(u64 seed, u64 index, f32 lo, f32 hi) { return lo + (hi - lo) * ek_hash_rand_f32(seed, index); }

static round_t *world_clock(ek_world_t *w) {
  ek_rows_t r = ek_world_rows(w, (ek_query_t){ .with = { EK_ID(round_t) } });
  return ek_rows_next(&r) ? ek_rows_write(&r, round_t) : NULL;
}

// ---------------------------------------------------------------------------
// Systems: functions over rows, run on every lane

static void move_rows(void *ctx, ek_rows_t *r) {
  (void)ctx;
  ek_place2d_t *place = ek_rows_write(r, ek_place2d_t);
  const moving_t *moving = ek_rows_read(r, moving_t);
  for (u32 i = 0; i < r->count; i++) {
    place[i].pos.x += moving[i].speed.x * DT;
    place[i].pos.y += moving[i].speed.y * DT;
    place[i].degrees += moving[i].spin * DT;
  }
  if (!ek_rows_has(r, rock_t)) return;
  for (u32 i = 0; i < r->count; i++) { // out on one side, in on the other
    ek_vec2_t *p = &place[i].pos;
    p->x += p->x < -50.0f ? WIDTH + 100.0f : p->x > WIDTH + 50.0f ? -WIDTH - 100.0f : 0.0f;
    p->y += p->y < -50.0f ? HEIGHT + 100.0f : p->y > HEIGHT + 50.0f ? -HEIGHT - 100.0f : 0.0f;
  }
}

static void age_rows(void *ctx, ek_rows_t *r) {
  (void)ctx;
  life_t *life = ek_rows_write(r, life_t);
  for (u32 i = 0; i < r->count; i++) {
    life[i].left -= DT;
    if (life[i].left <= 0.0f) ek_world_despawn(r->world, r->entities[i]);
  }
}

// The rocks by where they are, made anew each tick: what guns and bullets look through.
#define CELL 80.0f
#define CELLS_X 18u // with the border rocks wrap in
#define CELLS_Y 11u
typedef struct {
  ek_entity_t entity;
  ek_vec2_t pos;
  f32 radius;
} near_t;
typedef struct {
  u32 start[CELLS_X * CELLS_Y + 1u];
  near_t *rocks;
  u32 count, tick;
} grid_t;

static u32 cell_x(f32 x) { return (u32)EK_CLAMP((x + 80.0f) / CELL, 0.0f, (f32)CELLS_X - 1.0f); }
static u32 cell_y(f32 y) { return (u32)EK_CLAMP((y + 80.0f) / CELL, 0.0f, (f32)CELLS_Y - 1.0f); }

static grid_t *grid_make(ek_arena_t *arena, ek_world_t *w, u32 tick) {
  ek_query_t rocks = { .with = { EK_ID(rock_t), EK_ID(ek_place2d_t) } };
  grid_t *g = EK_PUSH(arena, grid_t);
  g->tick = tick;
  g->count = ek_world_count(w, rocks);
  g->rocks = EK_PUSH_ARRAY(arena, near_t, g->count);
  for (u32 pass = 0; pass < 2; pass++) { // count each cell, then fill them from their ends
    for (ek_rows_t r = ek_world_rows(w, rocks); ek_rows_next(&r);) {
      const ek_place2d_t *place = ek_rows_read(&r, ek_place2d_t);
      const rock_t *rock = ek_rows_read(&r, rock_t);
      for (u32 i = 0; i < r.count; i++) {
        u32 cell = cell_y(place[i].pos.y) * CELLS_X + cell_x(place[i].pos.x);
        if (pass == 0) g->start[cell]++;
        else g->rocks[--g->start[cell]] = (near_t){ r.entities[i], place[i].pos, rock[i].radius };
      }
    }
    for (u32 c = 1; pass == 0 && c <= CELLS_X * CELLS_Y; c++) g->start[c] += g->start[c - 1u];
  }
  return g;
}

static void gun_rows(void *ctx, ek_rows_t *r) {
  const grid_t *g = ctx;
  ek_place2d_t *place = ek_rows_write(r, ek_place2d_t);
  gun_t *gun = ek_rows_write(r, gun_t);
  const ek_placed2d_t *placed = ek_rows_read(r, ek_placed2d_t);
  for (u32 i = 0; i < r->count; i++) {
    ek_vec2_t at = ek_affine_apply(&placed[i].m, (ek_vec2_t){ 0, 0 }), muzzle = ek_affine_apply(&placed[i].m, (ek_vec2_t){ 22, 0 });
    ek_vec2_t ahead = { (muzzle.x - at.x) / 22.0f, (muzzle.y - at.y) / 22.0f }, to = ahead;
    f32 closest = 300.0f * 300.0f;
    for (u32 k = 0; k < g->count; k++) {
      ek_vec2_t d = { g->rocks[k].pos.x - at.x, g->rocks[k].pos.y - at.y };
      f32 distance = d.x * d.x + d.y * d.y;
      if (distance < closest) closest = distance, to = d;
    }
    f32 off = ek_atan2f(ahead.x * to.y - ahead.y * to.x, ahead.x * to.x + ahead.y * to.y) * (180.0f / EK_PI);
    place[i].degrees += EK_CLAMP(off, -4.0f, 4.0f);
    gun[i].wait -= DT;
    if (gun[i].wait > 0.0f || ek_absf(off) > 3.0f || closest >= 300.0f * 300.0f) continue;
    gun[i].wait = 0.12f;
    ek_world_spawn(r->world, EK_TAG(bullet), EK_C(life_t, .left = 0.9f), EK_C(ek_place2d_t, .pos = muzzle),
                   EK_C(moving_t, .speed = { ahead.x * 460.0f, ahead.y * 460.0f }));
  }
}

// Two bullets may hit one rock in the same tick. Both only say so; ek_world_apply makes it one hit_t.
static void bullet_rows(void *ctx, ek_rows_t *r) {
  const grid_t *g = ctx;
  const ek_place2d_t *place = ek_rows_read(r, ek_place2d_t);
  const moving_t *moving = ek_rows_read(r, moving_t);
  for (u32 i = 0; i < r->count; i++) {
    ek_vec2_t p = place[i].pos;
    bool gone = false;
    for (u32 y = cell_y(p.y - CELL); !gone && y <= cell_y(p.y + CELL); y++) {
      u32 from = g->start[y * CELLS_X + cell_x(p.x - CELL)], to = g->start[y * CELLS_X + cell_x(p.x + CELL) + 1u];
      for (u32 k = from; !gone && k < to; k++) {
        f32 x = g->rocks[k].pos.x - p.x, dy = g->rocks[k].pos.y - p.y;
        if (x * x + dy * dy > g->rocks[k].radius * g->rocks[k].radius) continue;
        ek_world_add(r->world, g->rocks[k].entity, hit_t, moving[i].speed);
        ek_world_despawn(r->world, r->entities[i]);
        gone = true;
      }
    }
  }
}

static void break_rows(void *ctx, ek_rows_t *r) {
  u32 tick = *(const u32 *)ctx;
  const ek_place2d_t *place = ek_rows_read(r, ek_place2d_t);
  const moving_t *moving = ek_rows_read(r, moving_t);
  const rock_t *rock = ek_rows_read(r, rock_t);
  const hit_t *hit = ek_rows_read(r, hit_t);
  for (u32 i = 0; i < r->count; i++) {
    u64 seed = (u64)tick << 32 | r->entities[i].index;
    ek_world_despawn(r->world, r->entities[i]);
    for (u32 k = 0; rock[i].radius > 11.0f && k < 3u; k++) {
      f32 a = chance(seed, k, 0, 2.0f * EK_PI), radius = rock[i].radius * chance(seed, k + 10u, 0.45f, 0.65f);
      ek_vec2_t out = { ek_cosf(a), ek_sinf(a) };
      ek_world_spawn(r->world, EK_C(rock_t, radius, rock[i].hue + 14.0f),
                     EK_C(ek_place2d_t, .pos = { place[i].pos.x + out.x * radius, place[i].pos.y + out.y * radius }),
                     EK_C(moving_t, .speed = { moving[i].speed.x + hit[i].from.x * 0.08f + out.x * 40.0f, moving[i].speed.y + hit[i].from.y * 0.08f + out.y * 40.0f },
                          .spin = chance(seed, k + 20u, -120, 120)));
    }
    u32 sparks = 6u + (u32)rock[i].radius / 2u;
    for (u32 k = 0; k < sparks; k++) {
      f32 a = chance(seed, k + 100u, 0, 2.0f * EK_PI), speed = chance(seed, k + 200u, 20, 170);
      ek_world_spawn(r->world, EK_TAG(spark), EK_C(life_t, chance(seed, k + 300u, 0.3f, 1.0f), rock[i].hue), EK_C(ek_place2d_t, .pos = place[i].pos),
                     EK_C(moving_t, .speed = { ek_cosf(a) * speed + hit[i].from.x * 0.2f, ek_sinf(a) * speed + hit[i].from.y * 0.2f }));
    }
  }
}

// ---------------------------------------------------------------------------
// The game

static void add_rocks(ek_world_t *w, u32 tick, u32 n, bool anywhere) {
  for (u32 i = 0; i < n; i++) {
    u64 seed = 0x5EEDull << 32 | tick;
    f32 a = chance(seed, i, 0, 2.0f * EK_PI), speed = chance(seed, i + 1000u, 15, 60);
    ek_vec2_t pos = { anywhere ? chance(seed, i + 2000u, 0, WIDTH) : -49.0f, chance(seed, i + 3000u, 0, HEIGHT) };
    ek_world_spawn(w, EK_C(rock_t, chance(seed, i + 4000u, 9, 30), chance(seed, i + 5000u, 190, 280)), EK_C(ek_place2d_t, .pos = pos),
                   EK_C(moving_t, .speed = { ek_cosf(a) * speed, ek_sinf(a) * speed }, .spin = chance(seed, i + 6000u, -60, 60)));
  }
}

static void tick(ek_world_t *w) {
  round_t *now = world_clock(w);
  if (!now) return;
  u32 at = ++now->tick;
  ek_world_run(w, (ek_query_t){ .with = { EK_ID(ek_place2d_t), EK_ID(moving_t) } }, move_rows, NULL);
  ek_world_run(w, (ek_query_t){ .with = { EK_ID(life_t) } }, age_rows, NULL);
  ek_world_apply(w);
  ek_world_place_all_2d(w); // guns turn with their station
  ek_temp_t t = ek_scratch_begin(NULL);
  grid_t *grid = grid_make(t.arena, w, at);
  ek_world_run(w, (ek_query_t){ .with = { EK_ID(gun_t), EK_ID(ek_place2d_t), EK_ID(ek_placed2d_t) } }, gun_rows, grid);
  ek_world_run(w, (ek_query_t){ .with = { EK_ID(bullet), EK_ID(ek_place2d_t), EK_ID(moving_t) } }, bullet_rows, grid);
  if (grid->count < ROCKS && at % 4u == 0) add_rocks(w, at, 1, false);
  ek_temp_end(t);
  ek_world_apply(w);
  ek_query_t hit = { .with = { EK_ID(hit_t), EK_ID(rock_t), EK_ID(ek_place2d_t), EK_ID(moving_t) } };
  world_clock(w)->broken += ek_world_count(w, hit);
  ek_world_run(w, hit, break_rows, &at);
  ek_world_apply(w);
}

static void add_station(state_t *s, ek_vec2_t pos) {
  ek_entity_t e = ek_world_clone(s->world, s->prefabs, s->station); // its guns come along
  ek_world_get(s->world, e, ek_place2d_t)->pos = pos;
}

static void say(state_t *s, const c8 *what) {
  s->said = what;
  EK_LOG(EK_LOG_INFO, "sample", "{}: tick {}, {} entities", sp_fmt_cstr(what), sp_fmt_uint(world_clock(s->world)->tick), sp_fmt_uint(ek_world_info(s->world).entities));
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 37 world", .width = 1280, .height = 720, .canvas_scale = EK_CANVAS_FIT })) return NULL;
  ek_save_set_app(e, "ek", "37_world");
  state_t *s = EK_PUSH(ek_arena(e), state_t);
  ek_world_desc_t desc = { .components = components(), .max_bytes = EK_MB(64) };
  s->world = ek_world_create(&desc);
  s->prefabs = ek_world_create(&(ek_world_desc_t){ .components = components(), .max_entities = 256, .max_bytes = EK_MB(1) });
  if (!s->world || !s->prefabs) return NULL;
  for (u32 i = 0; i < PAST; i++) {
    if (!(s->past[i] = ek_arena_create_pro(EK_KB(128), EK_KB(128)))) return NULL;
  }

  s->station = ek_world_spawn(s->prefabs, EK_TAG(station), EK_C(ek_place2d_t), EK_C(ek_placed2d_t), EK_C(moving_t, .spin = 20));
  for (u32 i = 0; i < 5; i++) {
    f32 a = 2.0f * EK_PI * (f32)i / 5.0f;
    ek_entity_t gun = ek_world_spawn(s->prefabs, EK_C(gun_t, 0.03f * (f32)i), EK_C(ek_placed2d_t),
                                     EK_C(ek_place2d_t, .pos = { ek_cosf(a) * 30.0f, ek_sinf(a) * 30.0f }, .degrees = 72.0f * (f32)i));
    ek_world_set_parent(s->prefabs, gun, s->station);
  }
  ek_world_apply(s->prefabs);

  ek_world_spawn(s->world, EK_C(round_t));
  add_rocks(s->world, 0, 160, true);
  add_station(s, (ek_vec2_t){ 330, 250 });
  add_station(s, (ek_vec2_t){ 940, 470 });
  ek_world_apply(s->world);
  ek_world_place_all_2d(s->world);
  return s;
}

static void draw_rocks(void *ctx, ek_rows_t *r) {
  ek_t *e = ctx;
  const ek_place2d_t *place = ek_rows_read(r, ek_place2d_t);
  const rock_t *rock = ek_rows_read(r, rock_t);
  for (u32 i = 0; i < r->count; i++) {
    ek_shape_style_t style = { .color = ek_color_oklch(0.55f, 0.09f, rock[i].hue, 1), .rotation = place[i].degrees };
    ek_draw_ngon_pro(e, place[i].pos, 5u + r->entities[i].index % 3u, rock[i].radius, &style);
    style.color = ek_color_oklch(0.75f, 0.1f, rock[i].hue, 1);
    style.outline = 1.5f;
    ek_draw_ngon_pro(e, place[i].pos, 5u + r->entities[i].index % 3u, rock[i].radius, &style);
  }
}

static void draw_sparks(void *ctx, ek_rows_t *r) {
  ek_t *e = ctx;
  const ek_place2d_t *place = ek_rows_read(r, ek_place2d_t);
  const life_t *life = ek_rows_read(r, life_t);
  for (u32 i = 0; i < r->count; i++) ek_draw_circle(e, place[i].pos, 1.6f, ek_color_oklch(0.85f, 0.14f, life[i].hue, EK_MIN(life[i].left * 2.0f, 1.0f)));
}

static void draw_bullets(void *ctx, ek_rows_t *r) {
  ek_t *e = ctx;
  const ek_place2d_t *place = ek_rows_read(r, ek_place2d_t);
  const moving_t *moving = ek_rows_read(r, moving_t);
  for (u32 i = 0; i < r->count; i++) {
    ek_vec2_t p = place[i].pos, back = { p.x - moving[i].speed.x * 0.02f, p.y - moving[i].speed.y * 0.02f };
    ek_draw_line(e, back, p, 2.5f, EK_COLOR(255, 214, 120, 255));
  }
}

static void draw_stations(void *ctx, ek_rows_t *r) {
  ek_t *e = ctx;
  const ek_placed2d_t *placed = ek_rows_read(r, ek_placed2d_t);
  bool guns = ek_rows_has(r, gun_t);
  for (u32 i = 0; i < r->count; i++) {
    ek_vec2_t at = ek_affine_apply(&placed[i].m, (ek_vec2_t){ 0, 0 });
    if (!guns) {
      ek_draw_circle(e, at, 34, EK_COLOR(52, 62, 84, 255));
      ek_draw_ring(e, at, 30, 34, 0, 360, EK_COLOR(140, 160, 200, 255));
      continue;
    }
    ek_draw_line(e, at, ek_affine_apply(&placed[i].m, (ek_vec2_t){ 22, 0 }), 6, EK_COLOR(220, 226, 240, 255));
    ek_draw_circle(e, at, 8, EK_COLOR(160, 176, 210, 255));
  }
}

void ek_game_frame(ek_t *e, void *state) {
  state_t *s = state;
  if (!s) return;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  bool back = ek_key_down(e, EK_KEY_R);
  if (back) {
    if (s->kept > 1u) {
      s->kept--;
      s->newest = (s->newest + PAST - 1u) % PAST;
      ek_world_restore(s->world, s->snapshots[s->newest]);
    }
    s->behind = 0;
  } else {
    s->behind = EK_MIN(s->behind + ek_frame_dt(e), 0.1f);
  }
  for (; s->behind >= DT * 0.99f; s->behind -= DT) {
    tick(s->world);
    if (world_clock(s->world)->tick % 2u) continue;
    s->newest = (s->newest + 1u) % PAST;
    s->kept = EK_MIN(s->kept + 1u, PAST);
    ek_arena_clear(s->past[s->newest]);
    s->snapshots[s->newest] = ek_world_snapshot(s->past[s->newest], s->world);
  }
  if (ek_key_pressed(e, EK_KEY_R)) say(s, "back in time");

  if (ek_mouse_pressed(e, EK_MOUSE_LEFT)) {
    add_station(s, ek_mouse_pos(e));
    ek_world_apply(s->world);
  }
  if (ek_key_pressed(e, EK_KEY_F5)) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t file = ek_world_save(t.arena, s->world, 1);
    ek_request_free(e, ek_save_write(e, "world", file.data, file.len));
    ek_temp_end(t);
    say(s, "saved");
  }
  if (ek_key_pressed(e, EK_KEY_F9) && !s->load.v) s->load = ek_save_read(e, "world");
  if (s->load.v && ek_request_status(e, s->load) != EK_REQUEST_PENDING) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t file = {0};
    ek_err_t err = ek_request_take(e, s->load, t.arena, &file);
    if (err == EK_OK) err = ek_world_load(s->world, file, NULL);
    ek_temp_end(t);
    s->load = (ek_request_t){0};
    say(s, err == EK_OK ? "loaded" : err == EK_ERR_NOT_FOUND ? "nothing saved yet" : "the save is damaged");
  }
  ek_world_place_all_2d(s->world);

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(14, 17, 28, 255));
  ek_world_run(s->world, (ek_query_t){ .with = { EK_ID(spark), EK_ID(ek_place2d_t), EK_ID(life_t) } }, draw_sparks, e);
  ek_world_run(s->world, (ek_query_t){ .with = { EK_ID(rock_t), EK_ID(ek_place2d_t) } }, draw_rocks, e);
  ek_world_run(s->world, (ek_query_t){ .with = { EK_ID(bullet), EK_ID(ek_place2d_t), EK_ID(moving_t) } }, draw_bullets, e);
  ek_world_run(s->world, (ek_query_t){ .with = { EK_ID(station), EK_ID(ek_placed2d_t) } }, draw_stations, e);
  ek_world_run(s->world, (ek_query_t){ .with = { EK_ID(gun_t), EK_ID(ek_placed2d_t) } }, draw_stations, e);
  ek_world_info_t info = ek_world_info(s->world);
  const round_t *now = world_clock(s->world);
  ek_draw_textf(e, (ek_vec2_t){ 20, 16 }, 18, EK_COLOR(200, 208, 226, 255), "{} entities in {} tables   {} rocks broken   {} s", sp_fmt_uint(info.entities),
                sp_fmt_uint(info.tables), sp_fmt_uint(now ? now->broken : 0u), sp_fmt_uint(now ? now->tick / 60u : 0u));
  ek_draw_text(e, back ? "<<" : s->said ? s->said : "", (ek_vec2_t){ 20, 42 }, 18, EK_COLOR(255, 214, 120, 255));
  ek_draw_text(e, "Click: a station   Hold R: back in time   F5 save   F9 load", (ek_vec2_t){ 20, 688 }, 16, EK_COLOR(130, 140, 164, 255));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  state_t *s = state;
  if (!s) return;
  for (u32 i = 0; i < PAST; i++) ek_arena_destroy(s->past[i]);
  ek_world_destroy(s->prefabs);
  ek_world_destroy(s->world);
}
