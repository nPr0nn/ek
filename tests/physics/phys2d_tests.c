// 2D physics tests: shapes, distance and time of impact, manifolds, the tree, stacking and sleep, bullets, chains,
// every joint, sensors, movers, explosions, snapshots and determinism across lane counts.
// A fragment of tests/ek_tests.c (which defines CHECK); test_phys2d is its entry.

#define CHECK_NEAR(a, b, eps) CHECK(ek_absf((a) - (b)) <= (eps))

// ---------------------------------------------------------------------------
// Multi-lane worker harness (matches ek_engine_init lane loop)

static void phys2d_lane_worker_fn(void *arg) {
  (void)arg;
  ek_lane_sync();
}

// ---------------------------------------------------------------------------
// 1. Common primitives & geometry tests

static void phys2d_common(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(4));
  CHECK(a != NULL);

  ek_phys_softness_t s = ek_phys_make_soft(30.0f, 10.0f, 1.0f / 240.0f);
  CHECK_NEAR(s.mass_scale + s.impulse_scale, 1.0f, 1e-6f);
  CHECK(s.bias_rate > 0.0f);

  ek_phys_softness_t rigid = ek_phys_make_soft(0.0f, 1.0f, 1.0f / 240.0f);
  CHECK(rigid.bias_rate == 0.0f && rigid.mass_scale == 0.0f && rigid.impulse_scale == 0.0f);

  ek_phys_bitset_t bs = ek_phys_bitset_create(a, 200u);
  ek_phys_bitset_set(&bs, 0u);
  ek_phys_bitset_set(&bs, 63u);
  ek_phys_bitset_set(&bs, 64u);
  ek_phys_bitset_set(&bs, 199u);
  CHECK(ek_phys_bitset_count(&bs) == 4u);
  CHECK(ek_phys_bitset_get(&bs, 64u));
  ek_phys_bitset_clear(&bs, 64u);
  CHECK(!ek_phys_bitset_get(&bs, 64u));
  CHECK(ek_phys_bitset_count(&bs) == 3u);

  ek_phys_pair_set_t set = ek_phys_pair_set_create(a, 2048u);
  for (u32 i = 0u; i < 2000u; i++) {
    u64 k = ek_phys_pair_key_2d(i, i + 7u);
    CHECK(!ek_phys_pair_set_add(&set, k));
  }
  CHECK(set.count == 2000u);
  for (u32 i = 1u; i < 2000u; i += 2u) {
    CHECK(ek_phys_pair_set_remove(&set, ek_phys_pair_key_2d(i, i + 7u)));
  }
  CHECK(set.count == 1000u);
  for (u32 i = 0u; i < 2000u; i++) {
    bool found = ek_phys_pair_set_contains(&set, ek_phys_pair_key_2d(i, i + 7u));
    CHECK(found == ((i & 1u) == 0u));
  }

  ek_phys_slab_t slab;
  ek_phys_slab_init(&slab, a);
  void *p1 = ek_phys_slab_alloc(&slab, 256u);
  u64 alloc_after_first = slab.allocated_bytes;
  ek_phys_slab_free(&slab, p1, 256u);
  void *p2 = ek_phys_slab_alloc(&slab, 256u);
  CHECK(p2 == p1);
  CHECK(slab.allocated_bytes == alloc_after_first);
  ek_phys_slab_free(&slab, p2, 256u);
  CHECK(slab.live_bytes == 0u);

  ek_arena_destroy(a);
}

static void phys2d_hull_and_mass(u32 *failures) {
  f32 slop = EK_PHYS2D_SLOP(1.0f);
  ek_vec2_t pts[8] = {
    { -1.0f, -1.0f }, {  1.0f, -1.0f }, {  1.0f,  1.0f }, { -1.0f,  1.0f },
    {  0.0f,  0.0f }, {  0.5f,  0.2f }, {  0.0f, -1.0f }, { -1.0f, -1.0f },
  };
  ek_phys2d_hull_t hull = ek_phys2d_hull_compute(pts, 8u, slop);
  CHECK(hull.count == 4u);
  CHECK(ek_phys2d_hull_validate(&hull, slop));

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 2.0f);
  ek_phys2d_mass_data_t bm = ek_phys2d_poly_mass(&box, 1.0f);
  CHECK_NEAR(bm.mass, 8.0f, 1e-4f);
  CHECK_NEAR(bm.inertia, 8.0f * (4.0f + 16.0f) / 12.0f, 1e-4f);

  ek_phys2d_circle_t circ = { { 2.0f, 3.0f }, 1.5f };
  ek_phys2d_mass_data_t cm = ek_phys2d_circle_mass(&circ, 2.0f);
  CHECK_NEAR(cm.mass, 2.0f * EK_PI * 2.25f, 1e-4f);
  CHECK_NEAR(cm.inertia, 0.5f * cm.mass * 2.25f, 1e-4f);

  ek_phys2d_capsule_t cap = { { 0.0f, -1.0f }, { 0.0f, 1.0f }, 0.5f };
  ek_phys2d_mass_data_t capm = ek_phys2d_capsule_mass(&cap, 1.0f);
  CHECK_NEAR(capm.mass, EK_PI * 0.25f + 2.0f, 1e-4f);
  CHECK(capm.inertia > 0.0f);

  CHECK(ek_phys2d_point_in_circle((ek_vec2_t){ 2.5f, 3.0f }, &circ));
  CHECK(!ek_phys2d_point_in_circle((ek_vec2_t){ 5.0f, 3.0f }, &circ));
  CHECK(ek_phys2d_point_in_capsule((ek_vec2_t){ 0.2f, 0.5f }, &cap));
  CHECK(ek_phys2d_point_in_poly((ek_vec2_t){ 0.5f, -1.5f }, &box));
  CHECK(!ek_phys2d_point_in_poly((ek_vec2_t){ 1.5f, 0.0f }, &box));

  ek_phys2d_ray_input_t ray = { .origin = { -5.0f, 0.0f }, .translation = { 10.0f, 0.0f }, .max_fraction = 1.0f };
  ek_phys2d_cast_output_t hit = ek_phys2d_ray_cast_poly(&ray, &box, slop);
  CHECK(hit.hit);
  CHECK_NEAR(hit.fraction, 0.4f, 1e-5f);
  CHECK_NEAR(hit.normal.x, -1.0f, 1e-5f);
}

static void phys2d_distance_and_toi(u32 *failures) {
  f32 slop = EK_PHYS2D_SLOP(1.0f);
  ek_phys2d_polygon_t b1 = ek_phys2d_poly_box(1.0f, 1.0f);
  ek_phys2d_distance_input_t di = {
    .proxy_a = ek_phys2d_make_proxy(b1.vertices, b1.count, 0.0f),
    .proxy_b = ek_phys2d_make_proxy(b1.vertices, b1.count, 0.0f),
    .xf_a = EK_PHYS2D_TRANSFORM_IDENTITY,
    .xf_b = { { 4.5f, 0.0f }, EK_PHYS2D_ROT_IDENTITY },
    .use_radii = true,
  };
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t dout = ek_phys2d_shape_distance(&di, &cache);
  CHECK_NEAR(dout.distance, 2.5f, 1e-4f);
  CHECK_NEAR(dout.normal.x, 1.0f, 1e-4f);

  ek_phys2d_toi_input_t ti = {
    .proxy_a = di.proxy_a,
    .proxy_b = di.proxy_b,
    .sweep_a = { { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY, EK_PHYS2D_ROT_IDENTITY },
    .sweep_b = { { 0.0f, 0.0f }, { 12.0f, 0.0f }, { -8.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY, EK_PHYS2D_ROT_IDENTITY },
    .max_fraction = 1.0f,
  };
  ek_phys2d_toi_output_t tout = ek_phys2d_time_of_impact(&ti, slop);
  CHECK(tout.state == EK_PHYS2D_TOI_HIT);
  CHECK_NEAR(tout.fraction, 0.5f, 2e-3f);
}

static void phys2d_manifolds_and_chains(u32 *failures) {
  f32 slop = EK_PHYS2D_SLOP(1.0f);
  f32 spec = EK_PHYS2D_SPECULATIVE_DIST(1.0f);

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  ek_phys2d_manifold_t m = ek_phys2d_collide_polys(&box, EK_PHYS2D_TRANSFORM_IDENTITY,
                                           &box, (ek_phys2d_transform_t){ { 0.0f, 1.98f }, EK_PHYS2D_ROT_IDENTITY },
                                           spec, slop);
  CHECK(m.point_count == 2u);
  CHECK_NEAR(m.normal.y, 1.0f, 1e-5f);
  CHECK_NEAR(m.points[0].separation, -0.02f, 1e-4f);

  // Chain ghost-vertex smooth sliding check
  ek_phys2d_chain_segment_t cs1 = { .ghost1 = { 10.0f, 0.0f }, .segment = { { 5.0f, 0.0f }, { 0.0f, 0.0f } }, .ghost2 = { -5.0f, 0.0f } };
  ek_phys2d_chain_segment_t cs2 = { .ghost1 = { 5.0f, 0.0f }, .segment = { { 0.0f, 0.0f }, { -5.0f, 0.0f } }, .ghost2 = { -10.0f, 0.0f } };
  ek_phys2d_circle_t ball = { { 0.0f, 0.0f }, 0.5f };
  for (s32 i = -10; i <= 10; i++) {
    f32 x = (f32)i * 0.05f;
    ek_phys2d_transform_t xf_b = { { x, 0.49f }, EK_PHYS2D_ROT_IDENTITY };
    ek_phys2d_manifold_t m1 = ek_phys2d_collide_chain_circle(&cs1, EK_PHYS2D_TRANSFORM_IDENTITY, &ball, xf_b, spec);
    ek_phys2d_manifold_t m2 = ek_phys2d_collide_chain_circle(&cs2, EK_PHYS2D_TRANSFORM_IDENTITY, &ball, xf_b, spec);
    CHECK(m1.point_count + m2.point_count >= 1u);
    if (m1.point_count > 0u) CHECK_NEAR(m1.normal.x, 0.0f, 1e-4f);
    if (m2.point_count > 0u) CHECK_NEAR(m2.normal.x, 0.0f, 1e-4f);
  }

  ek_arena_t *a = ek_arena_create(EK_MB(4));
  ek_phys2d_polygon_t tiles[2] = {
    ek_phys2d_poly_offset_box(1.0f, 1.0f, (ek_vec2_t){ 0.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY),
    ek_phys2d_poly_offset_box(1.0f, 1.0f, (ek_vec2_t){ 2.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY),
  };
  ek_phys2d_chain_build_result_t cbr = ek_phys2d_compute_chains(a, tiles, 2u, 0.01f, slop);
  CHECK(cbr.status == EK_PHYS2D_CHAIN_OK);
  CHECK(cbr.chain_count == 1u);
  if (cbr.chain_count == 1u) {
    CHECK(cbr.chains[0].count == 4u);
    CHECK(cbr.chains[0].is_loop);
  }
  ek_arena_destroy(a);
}

static bool phys2d_tree_count_cb(s32 proxy_id, u64 user_data, void *ctx) {
  (void)proxy_id; (void)user_data;
  (*(u32 *)ctx)++;
  return true;
}

static void phys2d_dynamic_tree(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(8));
  ek_phys2d_tree_t *tree = ek_phys2d_tree_create(a, 1024u);
  s32 proxies[500];
  for (u32 i = 0u; i < 500u; i++) {
    f32 x = (f32)(i % 25u) * 2.0f;
    f32 y = (f32)(i / 25u) * 2.0f;
    proxies[i] = ek_phys2d_tree_create_proxy(tree, (ek_phys2d_aabb_t){ { x - 0.5f, y - 0.5f }, { x + 0.5f, y + 0.5f } }, 1ull, i);
  }
  CHECK(ek_phys2d_tree_rebuild(tree, true) == 500u);
  u32 hits = 0u;
  ek_phys2d_tree_query(tree, (ek_phys2d_aabb_t){ { -0.1f, -0.1f }, { 2.1f, 2.1f } }, UINT64_MAX, phys2d_tree_count_cb, &hits);
  CHECK(hits == 4u);
  ek_arena_destroy(a);
}

// ---------------------------------------------------------------------------
// 2. Full World Simulation Tests: Pyramid + Sleep/Wake, Bullet CCD, Ghost Chain, Restitution

static void phys2d_pyramid_and_sleep(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(32));
  ek_phys2d_world_desc_t wd = { .max_bodies = 512u, .max_shapes = 512u, .max_contacts = 2048u, .max_joints = 64u, .max_islands = 256u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);

  // Ground
  ek_phys2d_body_desc_t gbd = { .type = EK_PHYS_STATIC, .position = { 0.0f, -1.0f } };
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &gbd);
  ek_phys2d_polygon_t gbox = ek_phys2d_poly_box(50.0f, 1.0f);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &gbox);

  // 15-row pyramid (120 dynamic boxes)
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_body_h top_body = EK_PHYS2D_NULL_BODY;
  u32 rows = 15u;
  for (u32 r = 0u; r < rows; r++) {
    u32 cols = rows - r;
    f32 y = 0.5f + (f32)r * 1.0f;
    f32 x0 = -0.5f * (f32)(cols - 1u) * 1.05f;
    for (u32 c = 0u; c < cols; c++) {
      ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { x0 + (f32)c * 1.05f, y } };
      ek_phys2d_body_h b = ek_phys2d_body_create(w, &bd);
      ek_phys2d_shape_create_polygon(w, b, NULL, &box);
      top_body = b;
    }
  }

  for (u32 step = 0u; step < 300u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    if (step == 0u || step == 5u || step == 20u || step == 60u || step == 120u) {
      ek_vec2_t tp = ek_phys2d_body_get_position(w, top_body);
      ek_phys_counters_t cc = ek_phys2d_world_counters(w);
      EK_LOG(EK_LOG_DEBUG, "phys2d", "step {}: top ({}, {}), awake {}, contacts {}", sp_fmt_uint(step),
             sp_fmt_float(tp.x), sp_fmt_float(tp.y), sp_fmt_uint(cc.awake_body_count), sp_fmt_uint(cc.contact_count));
    }
  }

  ek_vec2_t top_pos = ek_phys2d_body_get_position(w, top_body);
  ek_phys_counters_t cnt = ek_phys2d_world_counters(w);
  EK_LOG(EK_LOG_DEBUG, "phys2d", "pyramid: top ({}, {}), awake {}, contacts {}, islands {}", sp_fmt_float(top_pos.x),
         sp_fmt_float(top_pos.y), sp_fmt_uint(cnt.awake_body_count), sp_fmt_uint(cnt.contact_count),
         sp_fmt_uint(cnt.island_count));
  CHECK(top_pos.y > 14.0f && top_pos.y < 15.0f);
  CHECK(ek_absf(top_pos.x) < 0.5f);

  // After settling, bodies should go to sleep!
  CHECK(cnt.awake_body_count == 0u);

  // Wake by impulse -> top wakes and island wakes
  ek_phys2d_body_apply_linear_impulse_to_center(w, top_body, (ek_vec2_t){ 10.0f, 0.0f }, true);
  CHECK(ek_phys2d_body_is_awake(w, top_body));
  ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_world_counters(w).awake_body_count > 0u);

  ek_arena_destroy(a);
}

static void phys2d_bullet_ccd(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .zero_gravity = true, .max_bodies = 64u, .max_shapes = 64u, .max_contacts = 128u, .max_joints = 16u, .max_islands = 32u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);

  // Thin static wall at x = 5.0 (half-width 0.05)
  ek_phys2d_body_desc_t wbd = { .type = EK_PHYS_STATIC, .position = { 5.0f, 0.0f } };
  ek_phys2d_body_h wall = ek_phys2d_body_create(w, &wbd);
  ek_phys2d_polygon_t wall_poly = ek_phys2d_poly_box(0.05f, 10.0f);
  ek_phys2d_shape_create_polygon(w, wall, NULL, &wall_poly);

  // Fast bullet moving at 200 m/s (> 3.3 m/frame vs 0.1 m wall)
  ek_phys2d_body_desc_t bbd = {
    .type = EK_PHYS_DYNAMIC,
    .position = { 0.0f, 0.0f },
    .linear_velocity = { 200.0f, 0.0f },
    .is_bullet = true,
  };
  ek_phys2d_body_h bullet = ek_phys2d_body_create(w, &bbd);
  ek_phys2d_circle_t bc = { { 0.0f, 0.0f }, 0.1f };
  ek_phys2d_shape_create_circle(w, bullet, NULL, &bc);

  for (u32 step = 0u; step < 30u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  }
  // Bullet MUST NOT tunnel past x = 5.0!
  ek_vec2_t pos = ek_phys2d_body_get_position(w, bullet);
  CHECK(pos.x < 5.0f);

  ek_arena_destroy(a);
}

// Dynamic continuous (opt-in): fast dynamic bodies sweep against dynamic bodies and each other. Off, a box at 2 m a step
// goes through a resting box (Box2D's rule: fast bodies sweep against static ones only).
static void phys2d_dynamic_ccd_scene(bool dynamic_ccd, bool head_on, ek_vec2_t *out_a, ek_vec2_t *out_b) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .zero_gravity = true, .dynamic_continuous = dynamic_ccd, .max_bodies = 16u, .max_shapes = 16u,
                                .max_contacts = 32u, .max_joints = 4u, .max_islands = 8u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
  ek_phys2d_polygon_t small_box = ek_phys2d_poly_box(0.25f, 0.25f);
  ek_phys2d_polygon_t big_box = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_body_h fast = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.0f }, .linear_velocity = { 120.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, fast, NULL, &small_box);
  ek_phys2d_body_h other = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { head_on ? 10.0f : 5.0f, 0.0f }, .linear_velocity = { head_on ? -120.0f : 0.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, other, NULL, head_on ? &small_box : &big_box);
  for (u32 step = 0u; step < 6u; step++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  *out_a = ek_phys2d_body_get_position(w, fast);
  *out_b = ek_phys2d_body_get_position(w, other);
  ek_arena_destroy(a);
}

static void phys2d_dynamic_ccd(u32 *failures) {
  ek_vec2_t pa, pb;
  phys2d_dynamic_ccd_scene(false, false, &pa, &pb);
  CHECK(pa.x > pb.x); // through
  phys2d_dynamic_ccd_scene(true, false, &pa, &pb);
  CHECK(pa.x < pb.x);
  CHECK(pb.x > 5.1f); // hit: the resting box was pushed
  phys2d_dynamic_ccd_scene(false, true, &pa, &pb);
  CHECK(pa.x > pb.x);
  phys2d_dynamic_ccd_scene(true, true, &pa, &pb); // two fast bodies: each sweeps against the other's whole motion
  CHECK(pa.x < pb.x);
}

// A fast box hits a big box moving away from it (a ball on a bridge swinging down). Left where they met, it would end
// each step a gap behind and keep its speed for good, hit again every step; riding the big box, a contact forms the
// next step and takes its speed.
static void phys2d_dynamic_ccd_moving_target(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .zero_gravity = true, .dynamic_continuous = true, .max_bodies = 16u, .max_shapes = 16u,
                                .max_contacts = 32u, .max_joints = 4u, .max_islands = 8u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
  ek_phys2d_polygon_t small_box = ek_phys2d_poly_square(0.1f);
  ek_phys2d_polygon_t big_box = ek_phys2d_poly_box(2.0f, 0.5f); // 10 m/s is under its fast speed: its motion is final
  ek_phys2d_body_h target = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.0f }, .linear_velocity = { 0.0f, -10.0f } });
  ek_phys2d_shape_create_polygon(w, target, &(ek_phys2d_shape_desc_t){ .density = 50.0f }, &big_box);
  ek_phys2d_body_h fast = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 3.0f }, .linear_velocity = { 0.0f, -60.0f } });
  ek_phys2d_shape_create_polygon(w, fast, NULL, &small_box);
  for (u32 step = 0u; step < 20u; step++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  ek_vec2_t pf = ek_phys2d_body_get_position(w, fast), pt = ek_phys2d_body_get_position(w, target);
  CHECK(pf.y > pt.y);                                                     // still on top
  CHECK(ek_phys2d_body_get_linear_velocity(w, fast).y > -20.0f);           // its speed went into the contact
  CHECK(ek_phys2d_body_get_contact_capacity(w, fast) > 0u);
  ek_arena_destroy(a);
}

// Two jointed boxes fly into a resting box. Stopping the front one at the impact while its partner moves the whole step
// would stretch the joint: jointed bodies sweep against static bodies only, as in Box2D.
static void phys2d_dynamic_ccd_jointed(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .zero_gravity = true, .dynamic_continuous = true, .max_bodies = 16u, .max_shapes = 16u,
                                .max_contacts = 32u, .max_joints = 4u, .max_islands = 8u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
  ek_phys2d_polygon_t link = ek_phys2d_poly_box(0.5f, 0.1f);
  ek_phys2d_body_h front = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.0f }, .linear_velocity = { 60.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, front, NULL, &link);
  ek_phys2d_body_h back = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = { -1.0f, 0.0f }, .linear_velocity = { 60.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, back, NULL, &link);
  ek_phys2d_joint_h joint = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = back, .body_b = front, .local_frame_a = { .p = { 0.5f, 0.0f } }, .local_frame_b = { .p = { -0.5f, 0.0f } } } });
  ek_phys2d_body_h wall = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 4.0f, 0.0f } });
  ek_phys2d_polygon_t wall_box = ek_phys2d_poly_box(0.25f, 1.0f);
  ek_phys2d_shape_create_polygon(w, wall, NULL, &wall_box);
  f32 worst = 0.0f;
  for (u32 step = 0u; step < 10u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    worst = ek_phys_maxf(worst, ek_phys2d_joint_get_linear_separation(w, joint));
  }
  CHECK(worst < 0.1f);
  ek_arena_destroy(a);
}

// Two jointed planks flung up into a light ball: they sweep static bodies only (stopping them alone stretches their
// joints), so the ball is carried with them from the impact instead of being passed through.
static void phys2d_dynamic_ccd_carry(u32 *failures) {
  f32 speeds[] = { 30.0f, 120.0f };
  for (u32 si = 0u; si < 2u; si++) {
    ek_arena_t *a = ek_arena_create(EK_MB(16));
    ek_phys2d_world_desc_t wd = { .zero_gravity = true, .dynamic_continuous = true, .max_bodies = 16u, .max_shapes = 16u,
                                  .max_contacts = 32u, .max_joints = 4u, .max_islands = 8u };
    ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
    ek_phys2d_polygon_t plank = ek_phys2d_poly_box(0.5f, 0.125f);
    ek_phys2d_shape_desc_t heavy = { .density = 20.0f };
    ek_phys2d_body_h p0 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.0f }, .linear_velocity = { 0.0f, speeds[si] } });
    ek_phys2d_shape_create_polygon(w, p0, &heavy, &plank);
    ek_phys2d_body_h p1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { 1.0f, 0.0f }, .linear_velocity = { 0.0f, speeds[si] } });
    ek_phys2d_shape_create_polygon(w, p1, &heavy, &plank);
    ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
      .base = { .body_a = p0, .body_b = p1, .local_frame_a = { .p = { 0.5f, 0.0f } }, .local_frame_b = { .p = { -0.5f, 0.0f } } } });
    ek_phys2d_body_h ball = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 2.0f } });
    ek_phys2d_shape_create_circle(w, ball, NULL, &(ek_phys2d_circle_t){ .center = { 0.0f, 0.0f }, .radius = 0.25f });
    f32 lowest = 1e9f; // the ball's height over the plank under it, in the plank's frame (resting: 0.375)
    for (u32 step = 0u; step < 30u; step++) {
      ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
      ek_phys2d_transform_t xf = ek_phys2d_body_get_transform(w, p0);
      ek_vec2_t l = ek_phys2d_inv_rot_vec(xf.q, ek_vec2_sub(ek_phys2d_body_get_position(w, ball), xf.p));
      if (ek_absf(l.x) < 0.5f && l.y < lowest) lowest = l.y;
    }
    CHECK(lowest > 0.25f);
    ek_arena_destroy(a);
  }
}

static void phys2d_chain_sliding_and_restitution(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .max_bodies = 64u, .max_shapes = 128u, .max_contacts = 256u, .max_joints = 16u, .max_islands = 32u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);

  // Flat chain floor spanning x = +20 down to -20 (right-to-left => +Y normal)
  ek_phys2d_body_desc_t gbd = { .type = EK_PHYS_STATIC };
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &gbd);
  ek_vec2_t pts[12];
  for (u32 i = 0u; i < 12u; i++) pts[i] = (ek_vec2_t){ 22.0f - (f32)i * 4.0f, 0.0f };
  ek_phys_material_t zero_f = { .friction = 0.0f, .restitution = 0.0f };
  ek_phys2d_chain_desc_t chd = { .points = pts, .count = 12u, .materials = &zero_f, .material_count = 1u };
  ek_phys2d_chain_h ch = ek_phys2d_chain_create(w, ground, &chd);
  CHECK(ek_phys2d_chain_valid(w, ch));
  CHECK(ek_phys2d_chain_segment_count(w, ch) == 9u);

  // Sliding box with zero friction moving horizontally across 8 internal vertices
  ek_phys2d_body_desc_t sbd = { .type = EK_PHYS_DYNAMIC, .position = { -12.0f, 0.5f }, .linear_velocity = { 12.0f, 0.0f }, .fixed_rotation = true };
  ek_phys2d_body_h slider = ek_phys2d_body_create(w, &sbd);
  ek_phys2d_shape_desc_t sd = { .zero_friction = true };
  ek_phys2d_polygon_t sbox = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_shape_create_polygon(w, slider, &sd, &sbox);

  f32 max_vy = 0.0f;
  for (u32 step = 0u; step < 90u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(w, slider);
    if (ek_absf(v.y) > max_vy) max_vy = ek_absf(v.y);
  }
  // Ghost vertices must prevent any snagging!
  CHECK(max_vy < 0.2f);
  CHECK(ek_phys2d_body_get_position(w, slider).x > 4.0f);

  // Bouncing ball with restitution = 1.0f
  ek_phys2d_body_desc_t bbd = { .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 5.0f } };
  ek_phys2d_body_h ball = ek_phys2d_body_create(w, &bbd);
  ek_phys2d_shape_desc_t bsd = { .material = { .friction = 0.0f, .restitution = 1.0f }, .zero_friction = true };
  ek_phys2d_circle_t bc = { { 0.0f, 0.0f }, 0.5f };
  ek_phys2d_shape_create_circle(w, ball, &bsd, &bc);

  f32 peak_after_bounce = 0.0f;
  bool bounced = false;
  for (u32 step = 0u; step < 120u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    ek_vec2_t p = ek_phys2d_body_get_position(w, ball);
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(w, ball);
    if (v.y > 1.0f) bounced = true;
    if (bounced && p.y > peak_after_bounce) peak_after_bounce = p.y;
  }
  CHECK(bounced);
  CHECK(peak_after_bounce > 4.5f && peak_after_bounce < 5.5f);

  ek_arena_destroy(a);
}

// ---------------------------------------------------------------------------
// 3. All 10 Joint Types + Threshold Events

static void phys2d_all_10_joints(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .max_bodies = 128u, .max_shapes = 128u, .max_contacts = 256u, .max_joints = 64u, .max_islands = 64u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);

  ek_phys2d_body_h anchor = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.4f, 0.4f);

  // 1. Distance joint (rigid + force threshold)
  ek_phys2d_body_h b_dist = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 3.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_dist, NULL, &box);
  ek_phys2d_joint_h j_dist = ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_dist, .force_threshold = 0.1f },
    .length = 3.0f,
  });
  CHECK(ek_phys2d_joint_valid(w, j_dist));

  // 2. Revolute joint with motor & limits
  ek_phys2d_body_h b_rev = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 6.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_rev, NULL, &box);
  ek_phys2d_joint_h j_rev = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_rev, .local_frame_a = { .p = { 6.0f, 0.0f } } },
    .enable_motor = true, .motor_speed = 4.0f, .max_motor_torque = 100.0f,
    .enable_limit = true, .lower_angle = -1.0f, .upper_angle = 1.0f,
  });

  // 3. Prismatic joint with spring & limits
  ek_phys2d_body_h b_pris = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 10.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_pris, NULL, &box);
  ek_phys2d_joint_h j_pris = ek_phys2d_joint_create_prismatic(w, &(ek_phys2d_prismatic_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_pris, .local_frame_a = { .p = { 10.0f, 0.0f } } },
    .enable_spring = true, .hertz = 3.0f, .damping_ratio = 0.5f, .target_translation = 1.0f,
    .enable_limit = true, .lower_translation = -2.0f, .upper_translation = 2.0f,
  });

  // 4. Weld joint
  ek_phys2d_body_h b_weld = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 14.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_weld, NULL, &box);
  ek_phys2d_joint_h j_weld = ek_phys2d_joint_create_weld(w, &(ek_phys2d_weld_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_weld, .local_frame_a = { .p = { 14.0f, 0.0f } } },
  });

  // 5. Wheel joint
  ek_phys2d_body_h b_whl = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 18.0f, 0.0f } });
  ek_phys2d_shape_create_circle(w, b_whl, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.4f });
  ek_phys2d_joint_h j_whl = ek_phys2d_joint_create_wheel(w, &(ek_phys2d_wheel_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_whl, .local_frame_a = { .p = { 18.0f, 0.0f }, .q = ek_phys2d_rot_make(EK_PI * 0.5f) } },
    .hertz = 4.0f, .damping_ratio = 0.7f, .enable_motor = true, .motor_speed = 5.0f, .max_motor_torque = 50.0f,
  });

  // 6. Motor joint
  ek_phys2d_body_h b_mot = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 22.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_mot, NULL, &box);
  ek_phys2d_joint_h j_mot = ek_phys2d_joint_create_motor(w, &(ek_phys2d_motor_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_mot, .local_frame_a = { .p = { 22.0f, 0.0f } } },
    .linear_hertz = 5.0f, .linear_damping_ratio = 0.8f, .max_spring_force = 200.0f,
    .angular_hertz = 5.0f, .angular_damping_ratio = 0.8f, .max_spring_torque = 100.0f,
  });

  // 7. Mover joint
  ek_phys2d_body_h b_mov = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 26.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_mov, NULL, &box);
  ek_phys2d_joint_h j_mov = ek_phys2d_joint_create_mover(w, &(ek_phys2d_mover_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_mov },
    .linear_velocity = { 2.0f, 0.0f }, .max_velocity_force = { 100.0f, 100.0f },
  });

  // 8. Pogo joint
  ek_phys2d_body_h b_pogo = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 30.0f, 1.0f } });
  ek_phys2d_shape_create_polygon(w, b_pogo, NULL, &box);
  ek_phys2d_joint_h j_pogo = ek_phys2d_joint_create_pogo(w, &(ek_phys2d_pogo_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_pogo, .local_frame_a = { .p = { 30.0f, 0.0f } } },
    .normal = { 0.0f, 1.0f }, .rest_length = 1.5f, .hertz = 6.0f, .damping_ratio = 0.8f,
    .max_tension_force = 50.0f, .max_compression_force = 200.0f,
  });

  // 9. Motion lock joint (lock Y only)
  ek_phys2d_body_h b_lock = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 34.0f, 0.0f } });
  ek_phys2d_shape_create_polygon(w, b_lock, NULL, &box);
  ek_phys2d_joint_h j_lock = ek_phys2d_joint_create_motion_lock(w, &(ek_phys2d_motion_lock_joint_desc_t){
    .base = { .body_a = anchor, .body_b = b_lock, .local_frame_a = { .p = { 34.0f, 0.0f } } },
    .lock_linear_y = true,
  });

  // 10. Filter joint
  ek_phys2d_joint_h j_filt = ek_phys2d_joint_create_filter(w, &(ek_phys2d_filter_joint_desc_t){
    .base = { .body_a = b_weld, .body_b = b_lock },
  });
  CHECK(ek_phys2d_joint_valid(w, j_filt));

  bool saw_joint_event = false;
  for (u32 step = 0u; step < 60u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    if (ek_phys2d_world_joint_events(w).count > 0u) saw_joint_event = true;
  }

  CHECK(saw_joint_event);
  // Distance joint length stays ~3.0
  CHECK_NEAR(ek_vec2_length(ek_phys2d_body_get_position(w, b_dist)), 3.0f, 0.1f);
  // Revolute hits upper limit (+1.0 rad)
  CHECK_NEAR(ek_phys2d_revolute_get_current_angle(w, j_rev), 1.0f, 0.1f);
  // Prismatic moved toward target_translation = 1.0
  CHECK(ek_phys2d_prismatic_get_current_translation(w, j_pris) > 0.3f);
  // Weld stays glued at (14, 0)
  CHECK_NEAR(ek_phys2d_body_get_position(w, b_weld).y, 0.0f, 0.05f);
  // Wheel spinning
  CHECK(ek_phys2d_body_get_angular_velocity(w, b_whl) > 1.0f);
  // Motor holds near (22, 0)
  CHECK(ek_absf(ek_phys2d_body_get_position(w, b_mot).y) < 0.5f);
  // Mover tracks linear_velocity (2, 0)
  CHECK_NEAR(ek_phys2d_body_get_linear_velocity(w, b_mov).x, 2.0f, 0.2f);
  // Pogo holds body up near rest_length
  CHECK(ek_phys2d_body_get_position(w, b_pogo).y > 0.5f);
  // Motion lock prevents Y drop
  CHECK_NEAR(ek_phys2d_body_get_position(w, b_lock).y, 0.0f, 0.05f);

  ek_phys2d_joint_destroy(w, j_dist, true);
  ek_phys2d_joint_destroy(w, j_rev, true);
  ek_phys2d_joint_destroy(w, j_pris, true);
  ek_phys2d_joint_destroy(w, j_weld, true);
  ek_phys2d_joint_destroy(w, j_whl, true);
  ek_phys2d_joint_destroy(w, j_mot, true);
  ek_phys2d_joint_destroy(w, j_mov, true);
  ek_phys2d_joint_destroy(w, j_pogo, true);
  ek_phys2d_joint_destroy(w, j_lock, true);
  ek_phys2d_joint_destroy(w, j_filt, true);
  CHECK(ek_phys2d_world_counters(w).joint_count == 0u);

  ek_arena_destroy(a);
}

// ---------------------------------------------------------------------------
// 4. Sensors, Mover, Queries & Explosions

static bool phys2d_mover_plane_cb(ek_phys2d_shape_h shape, const ek_phys2d_plane_result_t *pr, void *ctx) {
  (void)shape; (void)pr;
  (*(u32 *)ctx)++;
  return true;
}

static void phys2d_sensors_mover_and_explode(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .zero_gravity = true, .max_bodies = 64u, .max_shapes = 64u, .max_contacts = 128u, .max_joints = 16u, .max_islands = 32u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);

  // Static sensor at (3, 0)
  ek_phys2d_body_h sb = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 3.0f, 0.0f } });
  ek_phys2d_shape_desc_t ssd = { .is_sensor = true };
  ek_phys2d_circle_t sc = { { 0.0f, 0.0f }, 1.0f };
  ek_phys2d_shape_h ssh = ek_phys2d_shape_create_circle(w, sb, &ssd, &sc);
  CHECK(ek_phys2d_shape_is_sensor(w, ssh));

  // Dynamic visitor moving right through the sensor
  ek_phys2d_body_h vb = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.0f }, .linear_velocity = { 6.0f, 0.0f } });
  ek_phys2d_shape_desc_t vsd = { .enable_sensor_events = true };
  ek_phys2d_circle_t vc = { { 0.0f, 0.0f }, 0.5f };
  ek_phys2d_shape_create_circle(w, vb, &vsd, &vc);

  u32 begins = 0u, ends = 0u;
  for (u32 step = 0u; step < 90u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    ek_phys2d_sensor_events_t se = ek_phys2d_world_sensor_events(w);
    begins += se.begin_count;
    ends += se.end_count;
  }
  CHECK(begins == 1u);
  CHECK(ends == 1u);

  // Static wall for raycast & mover
  ek_phys2d_body_h wb = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 0.0f, -5.0f } });
  ek_phys2d_polygon_t wbox = ek_phys2d_poly_box(10.0f, 1.0f);
  ek_phys2d_shape_create_polygon(w, wb, NULL, &wbox);

  ek_phys2d_ray_result_t rr = ek_phys2d_world_cast_ray_closest(w, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ 0.0f, -10.0f }, (ek_phys_query_filter_t){ 0 });
  CHECK(rr.hit);
  CHECK_NEAR(rr.fraction, 0.4f, 1e-4f);
  CHECK_NEAR(rr.normal.y, 1.0f, 1e-4f);

  // Mover cast & collide & plane solver
  ek_phys2d_capsule_t mover = { { 0.0f, -2.0f }, { 0.0f, -1.0f }, 0.5f };
  f32 mfrac = ek_phys2d_world_cast_mover(w, (ek_vec2_t){ 0.0f, 0.0f }, &mover, (ek_vec2_t){ 0.0f, -5.0f }, (ek_phys_query_filter_t){ 0 });
  CHECK(mfrac > 0.25f && mfrac < 0.35f);

  ek_phys2d_capsule_t mover_hit = { { 0.0f, -3.6f }, { 0.0f, -2.6f }, 0.5f };
  u32 plane_hits = 0u;
  ek_phys2d_world_collide_mover(w, (ek_vec2_t){ 0.0f, 0.0f }, &mover_hit, (ek_phys_query_filter_t){ 0 }, phys2d_mover_plane_cb, &plane_hits);
  CHECK(plane_hits >= 1u);

  ek_phys2d_collision_plane_t planes[1] = {
    { .plane = { .normal = { 0.0f, 1.0f }, .offset = 0.0f }, .push_limit = FLT_MAX, .clip_velocity = true },
  };
  ek_phys2d_plane_solver_result_t psr = ek_phys2d_solve_planes((ek_vec2_t){ 1.0f, -0.5f }, planes, 1u, 0.005f);
  CHECK_NEAR(psr.translation.x, 1.0f, 1e-4f);
  CHECK(psr.translation.y >= -0.01f);
  ek_vec2_t clipped = ek_phys2d_clip_vector((ek_vec2_t){ 3.0f, -4.0f }, planes, 1u);
  CHECK_NEAR(clipped.x, 3.0f, 1e-4f);
  CHECK_NEAR(clipped.y, 0.0f, 1e-4f);

  // Explosion pushes dynamic body away
  ek_phys2d_body_set_linear_velocity(w, vb, (ek_vec2_t){ 0.0f, 0.0f });
  ek_phys2d_body_set_transform(w, vb, (ek_vec2_t){ 2.0f, 0.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_world_explode(w, &(ek_phys2d_explosion_t){ .position = { 0.0f, 0.0f }, .radius = 3.0f, .falloff = 2.0f, .impulse_per_length = 10.0f });
  CHECK(ek_phys2d_body_get_linear_velocity(w, vb).x > 1.0f);

  ek_arena_destroy(a);
}

// ---------------------------------------------------------------------------
// 5. Arena Snapshot/Rewind & Multi-Lane Bit-Exact Determinism

static u64 phys2d_run_determinism_scene(u32 lane_count, u32 max_workers, bool dynamic_ccd) {
  ek_arena_t *a = ek_arena_create(EK_MB(32));
  ek_lane_group_t *lg = ek_lane_group_create(a, lane_count);
  ek_lane_group_start(lg, phys2d_lane_worker_fn, NULL);

  ek_phys2d_world_desc_t wd = {
    .max_bodies = 512u, .max_shapes = 512u, .max_contacts = 2048u,
    .max_joints = 64u, .max_islands = 256u, .max_workers = max_workers, .dynamic_continuous = dynamic_ccd,
  };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);

  // Bowl floor + walls
  ek_phys2d_body_h g = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  ek_phys2d_polygon_t floor_p = ek_phys2d_poly_offset_box(20.0f, 0.5f, (ek_vec2_t){ 0.0f, -0.5f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t left_p  = ek_phys2d_poly_offset_box(0.5f, 15.0f, (ek_vec2_t){ -10.0f, 14.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_polygon_t right_p = ek_phys2d_poly_offset_box(0.5f, 15.0f, (ek_vec2_t){ 10.0f, 14.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, g, NULL, &floor_p);
  ek_phys2d_shape_create_polygon(w, g, NULL, &left_p);
  ek_phys2d_shape_create_polygon(w, g, NULL, &right_p);

  // 160 falling boxes & circles + 10 revolute chains + 2 sensors
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.35f, 0.35f);
  ek_phys2d_circle_t circ = { { 0.0f, 0.0f }, 0.35f };
  ek_phys2d_body_h prev = g;
  for (u32 i = 0u; i < 160u; i++) {
    f32 x = -7.0f + (f32)(i % 16u) * 0.92f + ((i / 16u) & 1u ? 0.25f : 0.0f);
    f32 y = 1.0f + (f32)(i / 16u) * 0.9f;
    ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
      .type = EK_PHYS_DYNAMIC, .position = { x, y },
      .rotation = ek_phys2d_rot_make((f32)(i % 7u) * 0.12f),
    });
    if ((i % 3u) == 0u) ek_phys2d_shape_create_circle(w, b, NULL, &circ);
    else ek_phys2d_shape_create_polygon(w, b, NULL, &box);
    if (i < 10u) {
      ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
        .base = { .body_a = prev, .body_b = b, .local_frame_a = { .p = { 0.5f, 0.0f } }, .local_frame_b = { .p = { -0.5f, 0.0f } } },
      });
      prev = b;
    }
  }

  if (dynamic_ccd) {
    ek_phys2d_polygon_t pellet = ek_phys2d_poly_box(0.15f, 0.15f);
    // Fast boxes shot into the pile and at each other: many deferred sweeps a step, on every lane.
    for (u32 i = 0u; i < 24u; i++) {
      f32 side = (i & 1u) ? 1.0f : -1.0f;
      ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
        .type = EK_PHYS_DYNAMIC, .position = { -8.0f * side, 2.0f + (f32)(i / 2u) * 0.8f },
        .linear_velocity = { 90.0f * side, -10.0f }, .angular_velocity = 20.0f * side });
      ek_phys2d_shape_create_polygon(w, b, NULL, &pellet);
    }
  }
  for (u32 step = 0u; step < 90u; step++) {
    ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  }
  u64 hash = ek_phys2d_world_state_hash(w);

  ek_lane_sync();
  ek_lane_check_scratch();
  ek_lane_group_join(lg);
  ek_lane_group_destroy(lg);
  ek_arena_destroy(a);
  return hash;
}

static void phys2d_snapshot_and_determinism(u32 *failures) {
  // 1. Arena snapshot / restore exact rewind
  ek_arena_t *boot = ek_arena_create(EK_MB(4));
  ek_lane_group_t *lg = ek_lane_group_create(boot, 1u);
  ek_lane_enter(ek_lane_group_ctx(lg, 0u));

  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .max_bodies = 128u, .max_shapes = 128u, .max_contacts = 512u, .max_joints = 32u, .max_islands = 64u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
  ek_phys2d_body_h g = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  ek_phys2d_polygon_t gbox = ek_phys2d_poly_box(20.0f, 0.5f);
  ek_phys2d_shape_create_polygon(w, g, NULL, &gbox);
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);
  for (u32 i = 0u; i < 20u; i++) {
    ek_phys2d_body_h b = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { (f32)(i % 5u) * 1.1f - 2.2f, 2.0f + (f32)(i / 5u) * 1.1f } });
    ek_phys2d_shape_create_polygon(w, b, NULL, &box);
  }
  ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);

  // Snapshot live arena via ek_arena_snapshot, step 60 frames, restore, step 60 frames
  ek_arena_t *backup = ek_arena_create(EK_MB(16));
  u64 snap_pos = 0u, snap_len = 0u;
  u8 *snap_bytes = NULL;
  // Arenas that grow in blocks (the web's) can't be snapshotted: nothing to check there.
  if (ek_arena_snapshot(a, backup, &snap_pos, &snap_bytes, &snap_len)) {
    for (u32 step = 0u; step < 60u; step++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    u64 h1 = ek_phys2d_world_state_hash(w);

    CHECK(ek_arena_restore(a, snap_pos, snap_bytes, snap_len));
    for (u32 step = 0u; step < 60u; step++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
    u64 h2 = ek_phys2d_world_state_hash(w);
    CHECK(h1 == h2);
  }

  ek_arena_destroy(backup);
  ek_arena_destroy(a);
  ek_lane_enter(NULL);
  ek_lane_group_destroy(lg);
  ek_arena_destroy(boot);

  // 2. Multi-lane bit-exact determinism (1 vs 2 vs 4 lanes)
  u64 lane1 = phys2d_run_determinism_scene(1u, 1u, false);
  u64 lane2 = phys2d_run_determinism_scene(2u, 2u, false);
  u64 lane4 = phys2d_run_determinism_scene(4u, 4u, false);
  CHECK(lane1 != 0ull);
  CHECK(lane1 == lane2);
  CHECK(lane1 == lane4);
  // Fewer worker contexts than lanes: the world steps on one lane (lanes shared contexts and raced before).
  CHECK(phys2d_run_determinism_scene(4u, 2u, false) == lane1);
  // Dynamic continuous: deferred bodies sweep against each other's snapshots, so the lanes can't change the result.
  u64 ccd1 = phys2d_run_determinism_scene(1u, 1u, true);
  CHECK(ccd1 != lane1);
  CHECK(phys2d_run_determinism_scene(2u, 2u, true) == ccd1);
  CHECK(phys2d_run_determinism_scene(4u, 4u, true) == ccd1);
  EK_LOG(EK_LOG_DEBUG, "phys2d", "determinism hash (1, 2, 4 lanes): {} {} {}", sp_fmt_uint(lane1), sp_fmt_uint(lane2),
         sp_fmt_uint(lane4));
}

// ---------------------------------------------------------------------------
// Body operations: islands follow Box2D (kinematic bodies have them; disabling a body moves its joints out of the
// solver; type changes keep joints; a joint between two sleeping bodies merges their sets and wakes nobody).

static void phys2d_body_operations(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_desc_t wd = { .max_bodies = 64u, .max_shapes = 64u, .max_contacts = 256u, .max_joints = 16u, .max_islands = 64u };
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &wd);
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 0.5f);

  // A kinematic platform is an island; a box resting on it joins that island.
  ek_phys2d_body_h platform = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .position = { 0.0f, 0.0f } });
  ek_phys2d_polygon_t slab = ek_phys2d_poly_box(4.0f, 0.25f);
  ek_phys2d_shape_create_polygon(w, platform, NULL, &slab);
  CHECK(ek_phys2d_world_counters(w).island_count == 1u);
  ek_phys2d_body_h rider = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 0.76f } });
  ek_phys2d_shape_create_polygon(w, rider, NULL, &box);
  for (u32 i = 0u; i < 30u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_world_counters(w).island_count == 1u);
  ek_phys2d_body_set_type(w, platform, EK_PHYS_STATIC); // leaves its island; the rider keeps one of its own
  for (u32 i = 0u; i < 2u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_world_counters(w).island_count == 1u);
  ek_phys2d_body_set_type(w, platform, EK_PHYS_KINEMATIC);
  ek_phys2d_body_set_linear_velocity(w, platform, (ek_vec2_t){ 1.0f, 0.0f });
  for (u32 i = 0u; i < 300u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_body_is_awake(w, rider)); // a moving platform keeps what it carries awake
  CHECK(ek_absf(ek_phys2d_body_get_position(w, rider).x - ek_phys2d_body_get_position(w, platform).x) < 0.1f);
  ek_phys2d_body_destroy(w, platform);
  ek_phys2d_body_destroy(w, rider);
  CHECK(ek_phys2d_world_counters(w).island_count == 0u);

  // A pendulum of two links. Disabling the first frees the second; enabling it joins them again.
  ek_phys2d_body_h anchor = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 0.0f, 10.0f } });
  ek_phys2d_body_h l1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 9.0f } });
  ek_phys2d_body_h l2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 8.0f } });
  ek_phys2d_shape_create_polygon(w, l1, NULL, &box);
  ek_phys2d_shape_create_polygon(w, l2, NULL, &box);
  ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = anchor, .body_b = l1, .local_frame_b = { .p = { 0.0f, 1.0f } } } });
  ek_phys2d_joint_h j12 = ek_phys2d_joint_create_revolute(w, &(ek_phys2d_revolute_joint_desc_t){
    .base = { .body_a = l1, .body_b = l2, .local_frame_a = { .p = { 0.0f, -0.5f } }, .local_frame_b = { .p = { 0.0f, 0.5f } } } });
  for (u32 i = 0u; i < 60u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_world_counters(w).island_count == 1u);
  CHECK(ek_absf(ek_phys2d_body_get_position(w, l2).y - 8.0f) < 0.05f);

  ek_phys2d_body_enable(w, l1, false); // the pendulum was asleep: as in Box2D, disabling wakes nothing
  CHECK(!ek_phys2d_body_is_enabled(w, l1));
  CHECK(ek_phys2d_joint_valid(w, j12));
  CHECK(!ek_phys2d_body_is_awake(w, l2));
  ek_phys2d_body_set_awake(w, l2, true);
  for (u32 i = 0u; i < 60u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_body_get_position(w, l2).y < 5.0f); // fell: the joint no longer holds it
  CHECK(ek_absf(ek_phys2d_body_get_position(w, l1).y - 9.0f) < 0.05f); // disabled: frozen

  ek_phys2d_body_set_transform(w, l2, (ek_vec2_t){ 0.0f, 8.0f }, (ek_phys2d_rot_t){ .c = 1.0f, .s = 0.0f });
  ek_phys2d_body_set_linear_velocity(w, l2, (ek_vec2_t){ 0.0f, 0.0f });
  ek_phys2d_body_enable(w, l1, true);
  CHECK(ek_phys2d_world_counters(w).island_count == 1u);
  for (u32 i = 0u; i < 60u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_absf(ek_phys2d_body_get_position(w, l2).y - 8.0f) < 0.05f);

  // Static for a while, then dynamic: the joints stay and hold again.
  ek_phys2d_body_set_type(w, l1, EK_PHYS_STATIC);
  for (u32 i = 0u; i < 30u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_absf(ek_phys2d_body_get_position(w, l2).y - 8.0f) < 0.05f);
  ek_phys2d_body_set_type(w, l1, EK_PHYS_DYNAMIC);
  for (u32 i = 0u; i < 60u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_absf(ek_phys2d_body_get_position(w, l2).y - 8.0f) < 0.05f);

  // Two bodies created asleep, then joined: their sets merge and both keep sleeping. Destroying the joint wakes them.
  ek_phys2d_body_h s1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 20.0f, 0.0f }, .start_asleep = true });
  ek_phys2d_body_h s2 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 22.0f, 0.0f }, .start_asleep = true });
  ek_phys2d_shape_create_polygon(w, s1, NULL, &box);
  ek_phys2d_shape_create_polygon(w, s2, NULL, &box);
  ek_phys2d_joint_h js = ek_phys2d_joint_create_distance(w, &(ek_phys2d_distance_joint_desc_t){ .base = { .body_a = s1, .body_b = s2 }, .length = 2.0f });
  CHECK(!ek_phys2d_body_is_awake(w, s1) && !ek_phys2d_body_is_awake(w, s2));
  ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(!ek_phys2d_body_is_awake(w, s1) && !ek_phys2d_body_is_awake(w, s2));
  ek_phys2d_joint_destroy(w, js, true);
  CHECK(ek_phys2d_body_is_awake(w, s1) && ek_phys2d_body_is_awake(w, s2));

  // Destroying a body with joints and contacts leaves the world consistent.
  ek_phys2d_body_destroy(w, l1);
  CHECK(!ek_phys2d_joint_valid(w, j12));
  for (u32 i = 0u; i < 30u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(ek_phys2d_body_get_position(w, l2).y < 8.0f);

  ek_arena_destroy(a);
}

typedef struct {
  u32 point_count;
  ek_vec2_t last_point;
  ek_color_t last_color;
  f32 last_size;
  u32 polygon_count;
} phys2d_draw_probe_t;

static void phys2d_probe_point(ek_vec2_t p, f32 size, ek_color_t color, void *ctx) {
  phys2d_draw_probe_t *pr = (phys2d_draw_probe_t *)ctx;
  pr->point_count++;
  pr->last_point = p;
  pr->last_color = color;
  pr->last_size = size;
}

static void phys2d_probe_poly(const ek_vec2_t *vs, u32 count, ek_color_t color, void *ctx) {
  (void)vs;
  (void)count;
  (void)color;
  ((phys2d_draw_probe_t *)ctx)->polygon_count++;
}

static void phys2d_debug_draw_and_api_parity(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(16));
  ek_phys2d_world_t *w = ek_phys2d_world_create(a, &(ek_phys2d_world_desc_t){
    .max_bodies = 128u, .max_shapes = 256u, .max_contacts = 512u, .max_joints = 64u, .max_islands = 64u,
    .clock_ns = ek_platform_time_ns,
  });
  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  ek_phys2d_segment_t floor_seg = { { -20.0f, 0.0f }, { 20.0f, 0.0f } };
  ek_phys2d_shape_create_segment(w, ground, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &floor_seg);

  // Dynamic box sliding horizontally along frictionless ground: contact points must track the moving box
  // even while contact recycling is active, and must still draw after sleeping.
  ek_phys2d_body_h box = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC,
    .position = { -5.0f, 0.5f },
    .linear_velocity = { 4.0f, 0.0f },
    .name = "slider",
  });
  ek_phys2d_polygon_t bp = ek_phys2d_poly_box(0.5f, 0.5f);
  ek_phys2d_shape_h bsh = ek_phys2d_shape_create_polygon(w, box, &(ek_phys2d_shape_desc_t){ .zero_friction = true }, &bp);

  CHECK(ek_phys2d_body_get_shape_count(w, box) == 1u);
  ek_phys2d_shape_h shapes_out[4] = { 0 };
  CHECK(ek_phys2d_body_get_shapes(w, box, shapes_out, 4u) == 1u && shapes_out[0].v == bsh.v);
  CHECK(ek_phys2d_shape_get_polygon(w, bsh).count == 4u);
  CHECK(ek_phys2d_body_get_name(w, box)[0] == 's');

  for (u32 i = 0u; i < 60u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  ek_vec2_t pos = ek_phys2d_body_get_position(w, box);
  CHECK_NEAR(pos.x, -1.0f, 0.05f); // zero friction -> slides without sticking!
  CHECK(ek_phys2d_world_profile(w).step_ms > 0.0f);

  phys2d_draw_probe_t probe = { 0 };
  ek_phys2d_debug_draw_t dd = {
    .draw_point = phys2d_probe_point,
    .draw_polygon = phys2d_probe_poly,
    .flags = EK_PHYS_DRAW_CONTACTS | EK_PHYS_DRAW_ISLANDS,
    .ctx = &probe,
  };
  ek_phys2d_world_draw(w, &dd);
  CHECK(probe.point_count == 2u);
  CHECK(probe.polygon_count >= 1u);
  // Contact X must track the box around x = -1 (within half-width 0.5), never stuck back at x = -5!
  CHECK(ek_absf(probe.last_point.x - pos.x) <= 0.6f);

  // Stop the box, let it sleep, and confirm contacts STILL draw when asleep!
  ek_phys2d_body_set_linear_velocity(w, box, (ek_vec2_t){ 0.0f, 0.0f });
  for (u32 i = 0u; i < 60u; i++) ek_phys2d_world_step(w, 1.0f / 60.0f, 4u);
  CHECK(!ek_phys2d_body_is_awake(w, box));
  probe = (phys2d_draw_probe_t){ 0 };
  ek_phys2d_world_draw(w, &dd);
  CHECK(probe.point_count == 2u);

  // Reshape box into a circle at runtime and verify proxy reset wakes it.
  ek_phys2d_circle_t new_circ = { { 0.0f, 0.0f }, 0.75f };
  ek_phys2d_shape_set_circle(w, bsh, &new_circ);
  CHECK(ek_phys2d_shape_get_type(w, bsh) == EK_PHYS2D_SHAPE_CIRCLE);
  CHECK_NEAR(ek_phys2d_shape_get_circle(w, bsh).radius, 0.75f, 1e-6f);
  CHECK(ek_phys2d_body_is_awake(w, box));

  ek_arena_destroy(a);
}

static void test_phys2d(u32 *failures) {
  ek_arena_t *boot = ek_arena_create(EK_MB(4));
  ek_lane_group_t *lg = ek_lane_group_create(boot, 1u);
  ek_lane_enter(ek_lane_group_ctx(lg, 0u));

  phys2d_common(failures);
  phys2d_hull_and_mass(failures);
  phys2d_distance_and_toi(failures);
  phys2d_manifolds_and_chains(failures);
  phys2d_dynamic_tree(failures);
  phys2d_pyramid_and_sleep(failures);
  phys2d_bullet_ccd(failures);
  phys2d_dynamic_ccd(failures);
  phys2d_dynamic_ccd_moving_target(failures);
  phys2d_dynamic_ccd_jointed(failures);
  phys2d_dynamic_ccd_carry(failures);
  phys2d_chain_sliding_and_restitution(failures);
  phys2d_all_10_joints(failures);
  phys2d_sensors_mover_and_explode(failures);
  phys2d_body_operations(failures);
  phys2d_debug_draw_and_api_parity(failures);

  ek_lane_enter(NULL);
  ek_lane_group_destroy(lg);
  ek_arena_destroy(boot);

  phys2d_snapshot_and_determinism(failures);
}
