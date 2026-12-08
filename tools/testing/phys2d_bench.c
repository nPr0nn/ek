// 2D physics benchmark: ek_phys2d's step time on six scenes, best of N runs, at 1 lane and at N lanes, with a hash of
// every step's body moves (the same hash at any lane count and SIMD width; a change of it means a change of results).
// Build and run (from the repository's root, -O2 like a release build; add -mavx2 for 8 wide, as the builder does):
//   clang -std=c11 -O2 -ffp-contract=off -fno-strict-aliasing -D_DEFAULT_SOURCE -DEK_PLATFORM_LINUX -Iek \
//     -isystem ek/_vendors tools/testing/phys2d_bench.c -o out/phys2d_bench -lm -ldl -lpthread
//   out/phys2d_bench [runs (3)] [lanes (4)] [scene]

#define EK_BASE_ONLY
#define EK_CORE_ONLY
#include "ek_engine.c"
#include "physics/2d/ek_phys2d.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void bench_lane_worker(void *arg) {
  (void)arg;
  ek_lane_sync();
}

static f64 now_ms(void) {
  return (f64)ek_platform_time_ns() * 1e-6;
}

typedef struct {
  const char *name;
  u32 steps;
  u32 max_bodies, max_shapes, max_contacts, max_joints, max_islands;
  void (*build)(ek_phys2d_world_t *w);
} bench_scene_t;

// 1. Large Pyramid: 100-row pyramid = 5,050 dynamic boxes
static void ek_build_large_pyramid(ek_phys2d_world_t *w) {
  ek_phys2d_world_enable_sleep(w, false);
  ek_phys2d_body_h g = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 0.0f, -1.0f } });
  ek_phys2d_polygon_t gbox = ek_phys2d_poly_box(100.0f, 1.0f);
  ek_phys2d_shape_create_polygon(w, g, NULL, &gbox);

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  int base = 100;
  for (int i = 0; i < base; i++) {
    f32 y = (2.0f * (f32)i + 1.0f) * 0.5f;
    for (int j = i; j < base; j++) {
      f32 x = ((f32)i + 1.0f) * 0.5f + 2.0f * (f32)(j - i) * 0.5f - 0.5f * (f32)base;
      ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, b, NULL, &box);
    }
  }
}

// 2. Many Pyramids: 20x20 = 400 small 10-row pyramids = 22,000 dynamic boxes
static void ek_build_many_pyramids(ek_phys2d_world_t *w) {
  ek_phys2d_world_enable_sleep(w, false);
  int base = 10, rows = 20, cols = 20;
  f32 ext = 0.5f;
  ek_phys2d_body_h g = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  f32 dy = 2.0f * ext * (f32)(base + 1);
  f32 gw = 2.0f * ext * (f32)cols * (f32)(base + 1);
  for (int i = 0; i < rows; i++) {
    ek_phys2d_segment_t seg = { { -0.5f * gw, (f32)i * dy }, { 0.5f * gw, (f32)i * dy } };
    ek_phys2d_shape_create_segment(w, g, NULL, &seg);
  }
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(ext, ext);
  f32 bw = 2.0f * ext * (f32)base;
  for (int r = 0; r < rows; r++) {
    f32 by = (f32)r * dy;
    for (int c = 0; c < cols; c++) {
      f32 cx = -0.5f * gw + (f32)c * (bw + 2.0f * ext) + 2.0f * ext;
      for (int i = 0; i < base; i++) {
        f32 y = (2.0f * (f32)i + 1.0f) * ext + by;
        for (int j = i; j < base; j++) {
          f32 x = ((f32)i + 1.0f) * ext + 2.0f * (f32)(j - i) * ext + cx - 0.5f;
          ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
          ek_phys2d_shape_create_polygon(w, b, NULL, &box);
        }
      }
    }
  }
}

// 3. Tumbler: 45x45 = 2,025 boxes in motor-driven box
static void ek_build_tumbler(ek_phys2d_world_t *w) {
  ek_phys2d_body_h g = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  ek_phys2d_body_h box_b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 10.0f } });
  ek_phys2d_shape_desc_t sd = { .density = 50.0f };
  ek_phys2d_polygon_t p1 = ek_phys2d_poly_offset_box(0.5f, 10.0f, (ek_vec2_t){ 10.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t p2 = ek_phys2d_poly_offset_box(0.5f, 10.0f, (ek_vec2_t){ -10.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t p3 = ek_phys2d_poly_offset_box(10.0f, 0.5f, (ek_vec2_t){ 0.0f, 10.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t p4 = ek_phys2d_poly_offset_box(10.0f, 0.5f, (ek_vec2_t){ 0.0f, -10.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, box_b, &sd, &p1);
  ek_phys2d_shape_create_polygon(w, box_b, &sd, &p2);
  ek_phys2d_shape_create_polygon(w, box_b, &sd, &p3);
  ek_phys2d_shape_create_polygon(w, box_b, &sd, &p4);

  ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = g, .body_b = box_b, .local_frame_a = { .p = { 0.0f, 10.0f } } },
    .enable_motor = true, .motor_speed = (EK_PI / 180.0f) * 25.0f, .max_motor_torque = 1e8f,
  });

  int gc = 45;
  ek_phys2d_polygon_t sq = ek_phys2d_poly_box(0.125f, 0.125f);
  f32 y = -0.2f * (f32)gc + 10.0f;
  for (int i = 0; i < gc; i++) {
    f32 x = -0.2f * (f32)gc;
    for (int j = 0; j < gc; j++) {
      ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
      ek_phys2d_shape_create_polygon(w, b, NULL, &sq);
      x += 0.4f;
    }
    y += 0.4f;
  }
}

// 4. Joint Grid: 100x100 = 10,000 bodies + 19,800 revolute joints
static void ek_build_joint_grid(ek_phys2d_world_t *w) {
  ek_phys2d_world_enable_sleep(w, false);
  int N = 100;
  ek_phys2d_body_h *bodies = (ek_phys2d_body_h *)malloc((size_t)(N * N) * sizeof(ek_phys2d_body_h));
  ek_phys2d_shape_desc_t sd = { .filter = { .category_bits = 2ull, .mask_bits = ~2ull } };
  ek_phys2d_circle_t circ = { { 0.0f, 0.0f }, 0.4f };
  int idx = 0;
  for (int k = 0; k < N; k++) {
    for (int i = 0; i < N; i++) {
      ek_phys_body_type_t tp = (k >= N / 2 - 3 && k <= N / 2 + 3 && i == 0) ? EK_PHYS_STATIC : EK_PHYS_DYNAMIC;
      ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = tp, .position = { (f32)k, -(f32)i } });
      ek_phys2d_shape_create_circle(w, b, &sd, &circ);
      if (i > 0) {
        ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
          .base = { .body_a = bodies[idx - 1], .body_b = b, .local_frame_a = { .p = { 0.0f, -0.5f } }, .local_frame_b = { .p = { 0.0f, 0.5f } } },
        });
      }
      if (k > 0) {
        ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
          .base = { .body_a = bodies[idx - N], .body_b = b, .local_frame_a = { .p = { 0.5f, 0.0f } }, .local_frame_b = { .p = { -0.5f, 0.0f } } },
        });
      }
      bodies[idx++] = b;
    }
  }
  free(bodies);
}

// 5. Smash: 120x80 = 9,600 sleeping boxes hit by giant fast block
static void ek_build_smash(ek_phys2d_world_t *w) {
  ek_phys2d_world_set_gravity(w, (ek_vec2_t){ 0.0f, 0.0f });
  {
    ek_phys2d_polygon_t big = ek_phys2d_poly_box(4.0f, 4.0f);
    ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { -20.0f, 0.0f }, .linear_velocity = { 40.0f, 0.0f },
    });
    ek_phys2d_shape_desc_t sd = { .density = 8.0f };
    ek_phys2d_shape_create_polygon(w, b, &sd, &big);
  }
  f32 d = 0.4f;
  ek_phys2d_polygon_t sq = ek_phys2d_poly_box(0.5f * d, 0.5f * d);
  int cols = 120, rows = 80;
  for (int i = 0; i < cols; i++) {
    for (int j = 0; j < rows; j++) {
      ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC, .position = { (f32)i * d + 30.0f, ((f32)j - 0.5f * (f32)rows) * d }, .start_asleep = true,
      });
      ek_phys2d_shape_create_polygon(w, b, NULL, &sq);
    }
  }
}

// 6. Spinner: 6,076 mixed capsules/circles/squares in 360-seg chain bowl + motor bar
static void ek_build_spinner(ek_phys2d_world_t *w) {
  ek_phys2d_body_h g = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  ek_vec2_t pts[360];
  ek_phys2d_rot_t q = ek_phys2d_rot_make(-2.0f * EK_PI / 360.0f);
  ek_vec2_t p = { 40.0f, 0.0f };
  for (int i = 0; i < 360; i++) { pts[i] = (ek_vec2_t){ p.x, p.y + 32.0f }; p = ek_phys2d_rot_vec(q, p); }
  ek_phys_material_t mat = { .friction = 0.1f };
  ek_phys2d_chain_create(w, g, &(ek_phys2d_chain_desc_t){ .points = pts, .count = 360u, .is_loop = true, .materials = &mat, .material_count = 1u });

  ek_phys2d_body_h sp = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 12.0f }, .disable_sleep = true });
  ek_phys2d_polygon_t bar = ek_phys2d_poly_rounded_box(0.4f, 20.0f, 0.2f);
  ek_phys2d_shape_create_polygon(w, sp, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &bar);
  ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = g, .body_b = sp, .local_frame_a = { .p = { 0.0f, 12.0f } } },
    .enable_motor = true, .motor_speed = 5.0f, .max_motor_torque = 1e12f,
  });

  ek_phys2d_capsule_t cap = { { -0.25f, 0.0f }, { 0.25f, 0.0f }, 0.25f };
  ek_phys2d_circle_t circ = { { 0.0f, 0.0f }, 0.35f };
  ek_phys2d_polygon_t sq = ek_phys2d_poly_box(0.35f, 0.35f);
  ek_phys2d_shape_desc_t sd = { .material = { .friction = 0.1f, .restitution = 0.1f }, .density = 0.25f };
  f32 x = -23.0f, y = 2.0f;
  for (int i = 0; i < 6076; i++) {
    ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x, y } });
    if (i % 3 == 0) ek_phys2d_shape_create_capsule(w, b, &sd, &cap);
    else if (i % 3 == 1) ek_phys2d_shape_create_circle(w, b, &sd, &circ);
    else ek_phys2d_shape_create_polygon(w, b, &sd, &sq);
    x += 0.5f;
    if (x >= 23.0f) { x = -23.0f; y += 0.5f; }
  }
}

static u64 fnv(u64 h, const void *p, u64 n) {
  const u8 *b = p;
  for (u64 i = 0u; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
  return h;
}

// ms per step; *hash: every step's move events (transforms and sleep), in order.
static f64 run_scene(const bench_scene_t *sc, u32 lanes, u64 *hash) {
  ek_arena_t *a = ek_arena_create(EK_MB(256));
  ek_lane_group_t *lg = ek_lane_group_create(a, lanes);
  if (lanes > 1u) ek_lane_group_start(lg, bench_lane_worker, NULL);
  else ek_lane_enter(ek_lane_group_ctx(lg, 0u));

  ek_phys2d_world_desc_t wd = {
    .max_bodies = sc->max_bodies,
    .max_shapes = sc->max_shapes,
    .max_contacts = sc->max_contacts,
    .max_joints = sc->max_joints,
    .max_islands = sc->max_islands,
    .max_workers = lanes,
  };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
  sc->build(w);

  u64 h = 1469598103934665603ull;
  f64 step_ms = 0.0;
  for (u32 s = 0u; s < sc->steps; s++) {
    f64 t0 = now_ms();
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    step_ms += now_ms() - t0;
    ek_phys2d_body_events_t ev = ek_phys2d_world_body_events(w);
    for (u32 i = 0u; i < ev.move_count; i++) {
      h = fnv(h, &ev.move_events[i].transform, sizeof(f32) * 4u);
      u8 asleep = ev.move_events[i].fell_asleep;
      h = fnv(h, &asleep, 1u);
    }
  }
  *hash = h;

  if (lanes > 1u) {
    ek_lane_sync();
    ek_lane_group_join(lg);
  }
  ek_lane_group_destroy(lg);
  ek_arena_destroy(a);
  return step_ms / (f64)sc->steps;
}

int main(int argc, char **argv) {
  const bench_scene_t scenes[] = {
    { "large_pyramid", 300u,  6000u,  6000u, 24000u,   64u,  6000u, ek_build_large_pyramid },
    { "many_pyramids", 150u, 24000u, 24000u, 80000u,   64u, 24000u, ek_build_many_pyramids },
    { "tumbler",       400u,  2500u,  2500u, 16000u,   64u,  2500u, ek_build_tumbler       },
    { "joint_grid",    250u, 11000u, 11000u,  4096u, 22000u, 11000u, ek_build_joint_grid   },
    { "smash",         200u, 11000u, 11000u, 60000u,   64u, 11000u, ek_build_smash         },
    { "spinner",       250u,  7000u,  7500u, 45000u,   64u,  7000u, ek_build_spinner       },
  };
  u32 count = (u32)(sizeof(scenes) / sizeof(scenes[0]));
  u32 runs = argc > 1 ? (u32)atoi(argv[1]) : 3u;
  u32 many = argc > 2 ? (u32)atoi(argv[2]) : 4u;
  const char *only = argc > 3 ? argv[3] : NULL;
  if (runs == 0u) runs = 1u;
  if (many == 0u) many = 1u;

#if defined(EK_PHYS_SIMD_AVX2)
  const char *simd_label = "AVX2, 8 wide";
#elif defined(EK_PHYS_SIMD_SSE2)
  const char *simd_label = "SSE2, 4 wide";
#elif defined(EK_PHYS_SIMD_NEON)
  const char *simd_label = "NEON, 4 wide";
#else
  const char *simd_label = "scalar, 4 wide";
#endif
  printf("2D physics, %s, 4 sub-steps, best of %u, ms per step (perf record for where it goes)\n", simd_label, runs);
  printf("%-14s | %8s | %8s | %s\n", "scene", "1 lane", "N lanes", "hash");
  int status = 0;
  for (u32 i = 0u; i < count; i++) {
    if (only && strcmp(only, scenes[i].name) != 0) continue;
    f64 best1 = 1e30, bestn = 1e30;
    u64 h1 = 0u, hn = 0u;
    for (u32 r = 0u; r < runs; r++) { // interleaved, so both feel the same machine
      f64 t1 = run_scene(&scenes[i], 1u, &h1);
      f64 tn = run_scene(&scenes[i], many, &hn);
      best1 = t1 < best1 ? t1 : best1;
      bestn = tn < bestn ? tn : bestn;
    }
    printf("%-14s | %8.3f | %8.3f | %016llx%s\n", scenes[i].name, best1, bestn, (unsigned long long)h1,
           h1 == hn ? "" : "  LANES DIFFER");
    if (h1 != hn) status = 1;
    fflush(stdout);
  }
  printf("(N = %u lanes)\n", many);
  return status;
}
