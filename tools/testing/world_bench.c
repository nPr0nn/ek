// The world's benchmark (ek/world): nanoseconds an entity, best of several runs. Build it with ./build tools (-O2).
//
//   out/tools/world_bench [lanes] [runs]
//
// "array" is the same work on plain arrays, one per component: what a world can at best be.
#define EK_BASE_ONLY
#include "ek_engine.c"

typedef struct { f32 x, y, z; } pos_t;
typedef struct { f32 x, y, z; } vel_t;
typedef struct { f32 a[4]; } extra_t;
EK_REFLECT(pos_t, EK_FIELD(f32, x), EK_FIELD(f32, y), EK_FIELD(f32, z));
EK_REFLECT(vel_t, EK_FIELD(f32, x), EK_FIELD(f32, y), EK_FIELD(f32, z));
EK_REFLECT(extra_t, EK_FIELD(f32, a));

#define COMPONENTS(C, TAG)                                                                                      \
  C(pos_t) C(vel_t) C(extra_t) C(ek_place_t) C(ek_placed_t) TAG(t0) TAG(t1) TAG(t2) TAG(t3) TAG(t4) TAG(t5) TAG(t6) \
  TAG(t7) TAG(t8) TAG(t9)
EK_COMPONENTS(bench_components, COMPONENTS);

#define N 1000000u
#define FEW 100000u

static void move_rows(void *ctx, ek_rows_t *r) {
  f32 dt = *(const f32 *)ctx;
  pos_t *p = ek_rows_write(r, pos_t);
  const vel_t *v = ek_rows_read(r, vel_t);
  for (u32 i = 0; i < r->count; i++) {
    p[i].x += v[i].x * dt;
    p[i].y += v[i].y * dt;
    p[i].z += v[i].z * dt;
  }
}

static void turn_rows(void *ctx, ek_rows_t *r) {
  (void)ctx;
  ek_place_t *p = ek_rows_write(r, ek_place_t);
  for (u32 i = 0; i < r->count; i++) p[i].pos.x += 0.01f;
}

static void lane_body(void *arg) { // helps until lane 0 is done
  (void)arg;
  ek_lane_sync();
}

enum { SPAWN, SPAWN_MANY, ARRAY, ITERATE, WIDE, PIECES, ADD, REMOVE, READ, DESPAWN, PLACE, PLACE_TREE, PLACE_STILL, SNAP, RESTORE, TIMES };
static const c8 *const names[TIMES] = {
  "spawn one by one, 1M", "spawn_many, 1M", "array: pos += vel, 1M", "pos += vel, 1M", "the same on every lane", "pos += vel, 100k in 1024 tables",
  "add a component, 100k", "remove it, 100k", "read at random, 1M", "despawn, 1M", "transforms, 100k moved", "transforms, 100k in trees of 10",
  "transforms, nothing moved", "snapshot, 100k", "restore, 100k",
};

int main(int argc, char **argv) {
  u32 lanes = argc > 1 ? (u32)sp_parse_u64(sp_cstr_as_str(argv[1])) : 0, runs = argc > 2 ? (u32)sp_parse_u64(sp_cstr_as_str(argv[2])) : 7u;
  if (!lanes) lanes = EK_MAX(ek_platform_core_count(), 2u) - 1u;
  ek_arena_t *arena = ek_arena_create(EK_GB(1));
  ek_lane_group_t *group = ek_lane_group_create(arena, lanes);
  lanes = ek_lane_group_start(group, lane_body, NULL);
  u64 best[TIMES], per[TIMES];
  for (u32 i = 0; i < TIMES; i++) best[i] = UINT64_MAX, per[i] = FEW;
  per[SPAWN] = per[SPAWN_MANY] = per[ARRAY] = per[ITERATE] = per[WIDE] = per[READ] = per[DESPAWN] = N;
  f32 dt = 0.01f, sum = 0;
#define TIME(what, ...)                                                                                         \
  do {                                                                                                          \
    u64 t0 = ek_platform_time_ns();                                                                             \
    __VA_ARGS__;                                                                                                \
    u64 t1 = ek_platform_time_ns() - t0;                                                                        \
    best[what] = EK_MIN(best[what], t1);                                                                        \
  } while (0)

  ek_entity_t *es = EK_PUSH_ARRAY(arena, ek_entity_t, N);
  u32 *shuffle = EK_PUSH_ARRAY(arena, u32, N);
  for (u32 i = 0; i < N; i++) shuffle[i] = i;
  ek_rng_t rng = ek_rng_seed(1, 1);
  for (u32 i = N - 1u; i; i--) {
    u32 j = ek_rng_below(&rng, i + 1u), t = shuffle[i];
    shuffle[i] = shuffle[j], shuffle[j] = t;
  }
  pos_t *ap = EK_PUSH_ARRAY(arena, pos_t, N);
  vel_t *av = EK_PUSH_ARRAY(arena, vel_t, N);
  for (u32 i = 0; i < N; i++) av[i] = (vel_t){ 1, 2, 3 };
  ek_query_t moving = { .with = { EK_ID(pos_t), EK_ID(vel_t) } };
  ek_world_desc_t desc = { .components = bench_components(), .max_entities = N };

  for (u32 run = 0; run < runs; run++) {
    ek_world_t *w = ek_world_create(&desc);
    TIME(SPAWN, for (u32 i = 0; i < N; i++) es[i] = ek_world_spawn(w, EK_C(pos_t, (f32)i, 0, 0), EK_C(vel_t, 1, 2, 3)); ek_world_apply(w));
    TIME(ARRAY, for (u32 i = 0; i < N; i++) ap[i].x += av[i].x * dt, ap[i].y += av[i].y * dt, ap[i].z += av[i].z * dt);
    for (u32 k = 0; k < 5; k++) TIME(ITERATE, for (ek_rows_t r = ek_world_rows(w, moving); ek_rows_next(&r);) move_rows(&dt, &r));
    for (u32 k = 0; k < 5; k++) TIME(WIDE, ek_world_run(w, moving, move_rows, &dt));
    TIME(READ, for (u32 i = 0; i < N; i++) sum += ek_world_read(w, es[shuffle[i]], pos_t)->x);
    TIME(ADD, for (u32 i = 0; i < FEW; i++) ek_world_add(w, es[shuffle[i]], extra_t, { 1, 2, 3, 4 }); ek_world_apply(w));
    TIME(REMOVE, for (u32 i = 0; i < FEW; i++) ek_world_remove(w, es[shuffle[i]], extra_t); ek_world_apply(w));
    TIME(DESPAWN, for (u32 i = 0; i < N; i++) ek_world_despawn(w, es[shuffle[i]]); ek_world_apply(w));
    ek_world_destroy(w);

    w = ek_world_create(&desc);
    TIME(SPAWN_MANY, for (ek_rows_t r = ek_world_spawn_many(w, N, EK_C(pos_t), EK_C(vel_t, 1, 2, 3)); ek_rows_next(&r);) {
      pos_t *p = ek_rows_write(&r, pos_t);
      for (u32 i = 0; i < r.count; i++) p[i].x = (f32)i;
    });
    ek_world_destroy(w);

    w = ek_world_create(&desc);
    for (u32 i = 0; i < FEW; i++) {
      ek_component_value_t v[12] = { EK_C(pos_t), EK_C(vel_t, 1, 2, 3) };
      u32 n = 2;
      for (u32 t = 0; t < 10; t++) if (i >> t & 1u) v[n++] = (ek_component_value_t){ .id = EK_ID(t0) + t };
      ek_world_spawn_pro(w, v, n);
    }
    ek_world_apply(w);
    for (u32 k = 0; k < 5; k++) TIME(PIECES, for (ek_rows_t r = ek_world_rows(w, moving); ek_rows_next(&r);) move_rows(&dt, &r));
    ek_world_destroy(w);

    w = ek_world_create(&desc);
    for (ek_rows_t r = ek_world_spawn_many(w, FEW, EK_C(pos_t), EK_C(vel_t, 1, 2, 3), EK_C(ek_place_t)); ek_rows_next(&r);) {}
    ek_world_apply(w);
    for (u32 k = 0; k < 5; k++) {
      ek_temp_t t = ek_temp_begin(arena);
      sp_mem_slice_t snapshot;
      TIME(SNAP, snapshot = ek_world_snapshot(arena, w));
      TIME(RESTORE, ek_world_restore(w, snapshot));
      ek_temp_end(t);
    }
    ek_world_destroy(w);

    for (u32 tree = 0; tree < 2; tree++) {
      w = ek_world_create(&desc);
      for (u32 i = 0; i < FEW; i++) {
        es[i] = ek_world_spawn(w, EK_C(ek_place_t, .pos = { 1, 2, 3 }, .turn = { 0, 1, 0, 0 }), EK_C(ek_placed_t));
        if (tree && i % 10u) ek_world_set_parent(w, es[i], es[i - i % 10u + (i % 10u - 1u) / 3u]);
      }
      ek_world_apply(w);
      ek_world_place_all(w);
      for (u32 k = 0; k < 5; k++) {
        ek_world_run(w, (ek_query_t){ .with = { EK_ID(ek_place_t) } }, turn_rows, NULL);
        TIME(tree ? PLACE_TREE : PLACE, ek_world_place_all(w));
      }
      if (tree) TIME(PLACE_STILL, ek_world_place_all(w));
      ek_world_destroy(w);
    }
  }
  printf("%u lanes, chunks of %u KB; ns an entity, best of %u runs (%.0f)\n", lanes, EK_WORLD_CHUNK_BYTES / 1024u, runs, (f64)(sum + ap[7].x > 1 ? 1 : 0));
  for (u32 i = 0; i < TIMES; i++) {
    if (best[i] != UINT64_MAX) printf("  %-34s %8.2f   (%.3f ms)\n", names[i], (f64)best[i] / (f64)per[i], (f64)best[i] / 1e6);
  }
  ek_lane_sync();
  ek_lane_group_join(group);
  return 0;
}
