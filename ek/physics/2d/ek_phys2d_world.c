// 2D Physics World, Bodies, Shapes, Chains, Spatial Queries, Explosions,
// State Hashing, Counters, and Debug Draw.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// ---------------------------------------------------------------------------
// Internal Helpers

static ek_phys2d_body_t *ek_phys2d_body_resolve(ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  if (!w || !ek_pool_alive(&w->body_pool, h.v)) return NULL;
  return &w->bodies[ek_handle_index(h.v)];
}

static const ek_phys2d_body_t *ek_phys2d_body_resolve_const(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  if (!w || !ek_pool_alive(&w->body_pool, h.v)) return NULL;
  return &w->bodies[ek_handle_index(h.v)];
}

static ek_phys2d_shape_t *ek_phys2d_shape_resolve(ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  if (!w || !ek_pool_alive(&w->shape_pool, h.v)) return NULL;
  return &w->shapes[ek_handle_index(h.v)];
}

static const ek_phys2d_shape_t *ek_phys2d_shape_resolve_const(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  if (!w || !ek_pool_alive(&w->shape_pool, h.v)) return NULL;
  return &w->shapes[ek_handle_index(h.v)];
}

static ek_phys2d_chain_t *ek_phys2d_chain_resolve(ek_phys2d_world_t *w, ek_phys2d_chain_h h) {
  if (!w || !ek_pool_alive(&w->chain_pool, h.v)) return NULL;
  return &w->chains[ek_handle_index(h.v)];
}

static const ek_phys2d_chain_t *ek_phys2d_chain_resolve_const(const ek_phys2d_world_t *w, ek_phys2d_chain_h h) {
  if (!w || !ek_pool_alive(&w->chain_pool, h.v)) return NULL;
  return &w->chains[ek_handle_index(h.v)];
}

static void ek_phys2d_destroy_shape_contacts(ek_phys2d_world_t *w, ek_phys2d_shape_t *s) {
  ek_phys2d_body_t *b = &w->bodies[s->body_id];
  s32 key = b->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    s32 cid = key >> 1;
    s32 eidx = key & 1;
    ek_phys2d_contact_t *c = &w->contacts[cid];
    s32 next_key = c->edges[eidx].next_key;
    if (c->shape_id_a == s->id || c->shape_id_b == s->id) {
      ek_phys2d_contact_destroy(w, c);
    }
    key = next_key;
  }
}

static void ek_phys2d_destroy_body_contacts(ek_phys2d_world_t *w, ek_phys2d_body_t *b) {
  s32 key = b->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    s32 cid = key >> 1;
    s32 eidx = key & 1;
    ek_phys2d_contact_t *c = &w->contacts[cid];
    s32 next_key = c->edges[eidx].next_key;
    ek_phys2d_contact_destroy(w, c);
    key = next_key;
  }
}

// Box2D's b2Body_SetTransform: refresh the shape boxes; the fat box (and the tree) only changes when the shape box
// leaves it.
static void ek_phys2d_move_body_proxies(ek_phys2d_world_t *w, ek_phys2d_body_t *b, ek_phys2d_transform_t xf, bool mark_moved) {
  s32 sid = b->head_shape_id;
  while (sid != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_shape_t *s = &w->shapes[sid];
    s->aabb = ek_phys2d_shape_compute_fat_aabb(s, xf, w->speculative_distance);
    if (!ek_phys2d_aabb_contains(w->fat_aabbs[sid], s->aabb)) {
      f32 m = s->aabb_margin;
      ek_phys2d_aabb_t fat = { { s->aabb.lower.x - m, s->aabb.lower.y - m }, { s->aabb.upper.x + m, s->aabb.upper.y + m } };
      w->fat_aabbs[sid] = fat;
      if (s->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_tree_move_proxy_internal(w->trees[b->type], s->proxy_key >> 2, fat, mark_moved);
    }
    sid = s->next_shape_id;
  }
}

// ---------------------------------------------------------------------------
// World Creation & Step

ek_phys2d_world_t *ek_phys2d_world_create(ek_arena_t *arena, const ek_phys2d_world_desc_t *desc) {
  EK_ASSERT(arena != NULL);
  ek_phys2d_world_desc_t d = desc ? *desc : (ek_phys2d_world_desc_t){ 0 };

  ek_phys2d_world_t *w = EK_PUSH(arena, ek_phys2d_world_t);
  w->arena = arena;
  ek_phys_slab_init(&w->slab, arena);

  f32 L = d.length_units_per_meter > 0.0f ? d.length_units_per_meter : 1.0f;
  w->length_units_per_meter = L;
  w->linear_slop = 0.005f * L;
  w->speculative_distance = 4.0f * w->linear_slop;
  w->recycle_distance = 10.0f * w->linear_slop; // Box2D: B2_CONTACT_RECYCLE_DISTANCE
  w->max_aabb_margin = 0.05f * L;

  if (d.zero_gravity) {
    w->gravity = (ek_vec2_t){ 0.0f, 0.0f };
  } else if (d.gravity.x == 0.0f && d.gravity.y == 0.0f) {
    w->gravity = (ek_vec2_t){ 0.0f, -10.0f * L };
  } else {
    w->gravity = d.gravity;
  }

  w->restitution_threshold = d.restitution_threshold > 0.0f ? d.restitution_threshold : 1.0f * L;
  if (d.disable_restitution) {
    w->restitution_iterations = 0u;
  } else {
    u32 ri = d.restitution_iterations > 0u ? d.restitution_iterations : 2u;
    w->restitution_iterations = ri > 63u ? 63u : ri;
  }
  w->enable_restitution_propagation = d.enable_restitution_propagation;
  w->hit_event_threshold = d.hit_event_threshold > 0.0f ? d.hit_event_threshold : 1.0f * L;
  w->contact_hertz = d.contact_hertz > 0.0f ? d.contact_hertz : 30.0f;
  w->contact_damping_ratio = d.contact_damping_ratio > 0.0f ? d.contact_damping_ratio : 10.0f;
  w->contact_speed = d.contact_speed > 0.0f ? d.contact_speed : 3.0f * L;
  w->max_linear_speed = d.max_linear_speed > 0.0f ? d.max_linear_speed : 400.0f * L;
  w->enable_sleep = !d.disable_sleep;
  w->enable_continuous = !d.disable_continuous;
  w->enable_dynamic_continuous = d.dynamic_continuous;
  w->enable_warm_starting = !d.disable_warm_starting;
  w->user_data = d.user_data;

  w->friction_mix_fn = ek_phys_mix_friction_default;
  w->restitution_mix_fn = ek_phys_mix_restitution_default;
  w->clock_ns = d.clock_ns;

  u32 max_bodies   = d.max_bodies   > 0u ? d.max_bodies   : 16384u;
  u32 max_shapes   = d.max_shapes   > 0u ? d.max_shapes   : 32768u;
  u32 max_contacts = d.max_contacts > 0u ? d.max_contacts : 65536u;
  u32 max_joints   = d.max_joints   > 0u ? d.max_joints   : 16384u;
  u32 max_islands  = d.max_islands  > 0u ? d.max_islands  : 8192u;
  u32 max_chains   = d.max_chains   > 0u ? d.max_chains   : 1024u;
  u32 max_sensors  = d.max_sensors  > 0u ? d.max_sensors  : 1024u;
  u32 max_sets     = max_islands + EK_PHYS2D_SET_FIRST_SLEEPING + 4u;

  ek_pool_init(&w->body_pool, arena, max_bodies);
  w->bodies       = EK_PUSH_ARRAY(arena, ek_phys2d_body_t, max_bodies);
  for (u32 i = 0u; i < max_bodies; i++) {
    w->bodies[i].id = (s32)i;
    w->bodies[i].set_index = EK_PHYS2D_NULL_INDEX;
    w->bodies[i].head_shape_id = EK_PHYS2D_NULL_INDEX;
    w->bodies[i].head_chain_id = EK_PHYS2D_NULL_INDEX;
    w->bodies[i].head_contact_key = EK_PHYS2D_NULL_INDEX;
    w->bodies[i].head_joint_key = EK_PHYS2D_NULL_INDEX;
    w->bodies[i].island_id = EK_PHYS2D_NULL_INDEX;
  }

  ek_pool_init(&w->shape_pool, arena, max_shapes);
  w->shapes       = EK_PUSH_ARRAY(arena, ek_phys2d_shape_t, max_shapes);
  w->fat_aabbs    = EK_PUSH_ARRAY(arena, ek_phys2d_aabb_t, max_shapes);
  for (u32 i = 0u; i < max_shapes; i++) {
    w->shapes[i].id = (s32)i;
    w->shapes[i].body_id = EK_PHYS2D_NULL_INDEX;
    w->shapes[i].proxy_key = EK_PHYS2D_NULL_INDEX;
    w->shapes[i].sensor_index = EK_PHYS2D_NULL_INDEX;
  }

  ek_pool_init(&w->chain_pool, arena, max_chains);
  w->chains       = EK_PUSH_ARRAY(arena, ek_phys2d_chain_t, max_chains);
  ek_pool_init(&w->contact_pool, arena, max_contacts);
  w->contacts     = EK_PUSH_ARRAY(arena, ek_phys2d_contact_t, max_contacts);
  for (u32 i = 0u; i < max_contacts; i++) w->contacts[i].set_index = EK_PHYS2D_NULL_INDEX;

  ek_pool_init(&w->joint_pool, arena, max_joints);
  w->joints       = EK_PUSH_ARRAY(arena, ek_phys2d_joint_t, max_joints);
  for (u32 i = 0u; i < max_joints; i++) w->joints[i].set_index = EK_PHYS2D_NULL_INDEX;

  ek_pool_init(&w->island_pool, arena, max_islands);
  w->islands      = EK_PUSH_ARRAY(arena, ek_phys2d_island_t, max_islands);
  for (u32 i = 0u; i < max_islands; i++) w->islands[i].set_index = EK_PHYS2D_NULL_INDEX;

  ek_pool_init(&w->set_pool, arena, max_sets);
  w->solver_sets  = EK_PUSH_ARRAY(arena, ek_phys2d_solver_set_t, max_sets);
  w->solver_set_cap = max_sets;
  for (u32 i = 0u; i < max_sets; i++) w->solver_sets[i].set_index = EK_PHYS2D_NULL_INDEX;

  // Reserve sets 0 (static), 1 (disabled), 2 (awake) permanently
  for (s32 si = 0; si < EK_PHYS2D_SET_FIRST_SLEEPING; si++) {
    u32 sh = ek_pool_alloc(&w->set_pool);
    EK_ASSERT((s32)ek_handle_index(sh) == si);
    (void)sh;
    w->solver_sets[si].set_index = si;
  }

  // Broad-phase trees & pair set
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    w->trees[t] = ek_phys2d_tree_create(arena, max_shapes);
  }
  w->pair_set = ek_phys_pair_set_create(arena, max_contacts);

  // 24-color constraint graph
  ek_phys2d_graph_init(w, max_bodies);

  // Sensors
  w->max_sensors = max_sensors;

  // Worker scratch state
  u32 lanes = ek_lane_count();
  if (lanes == 0u) lanes = 1u;
  w->max_workers = d.max_workers > 0u ? d.max_workers : lanes;
  if (w->max_workers > 64u) w->max_workers = 64u;
  w->workers = EK_PUSH_ARRAY(arena, ek_phys2d_worker_ctx_t, w->max_workers);
  for (u32 i = 0u; i < w->max_workers; i++) {
    w->workers[i].contact_state_bits = ek_phys_bitset_create(arena, max_contacts);
    w->workers[i].joint_state_bits   = ek_phys_bitset_create(arena, max_joints);
    w->workers[i].hit_event_bits     = ek_phys_bitset_create(arena, max_contacts);
    w->workers[i].awake_island_bits  = ek_phys_bitset_create(arena, max_islands);
    w->workers[i].sensor_event_bits  = ek_phys_bitset_create(arena, max_sensors);
    w->workers[i].split_island_id    = EK_PHYS2D_NULL_INDEX;
  }

  w->split_island_id = EK_PHYS2D_NULL_INDEX;
  w->inv_dt0 = 0.0f;
  w->inv_h0 = 0.0f;
  return w;
}

void ek_phys2d_world_step(ek_phys2d_world_t *w, f32 dt, u32 sub_steps) {
  if (!w) return;
  EK_ASSERT(!w->locked);
  if (sub_steps == 0u) sub_steps = 1u;

  w->locked = true;
  ek_temp_t stmp = ek_scratch_begin(w->arena);
  // ek_lane_assist hands work to every lane, and each lane writes its own worker context: a world with fewer
  // contexts than lanes steps on this lane alone.
  u32 workers = ek_lane_can_assist() ? ek_lane_count() : 1u;
  if (workers == 0u || workers > w->max_workers) workers = 1u;

  ek_phys2d_step_solve_and_finalize(w, dt, sub_steps, stmp.arena, workers);

  ek_temp_end(stmp);
  w->locked = false;
}

u64 ek_phys2d_world_state_hash(const ek_phys2d_world_t *w) {
  if (!w) return 0ull;
  u64 h = 14695981039346656037ull;
  for (u32 i = 0u; i < w->body_pool.capacity; i++) {
    const ek_phys2d_body_t *b = &w->bodies[i];
    if (b->set_index == EK_PHYS2D_NULL_INDEX || b->handle.v == 0u) continue;
    const ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim_const(w, b);
    h = ek_phys_state_hash_u32(h, i);
    h = ek_phys_state_hash_u32(h, (u32)b->type);
    h = ek_phys_state_hash_u32(h, (u32)(b->set_index == EK_PHYS2D_SET_AWAKE));
    h = ek_phys_state_hash_f32(h, sim->transform.p.x);
    h = ek_phys_state_hash_f32(h, sim->transform.p.y);
    h = ek_phys_state_hash_f32(h, sim->transform.q.c);
    h = ek_phys_state_hash_f32(h, sim->transform.q.s);
    if (b->set_index == EK_PHYS2D_SET_AWAKE) {
      const ek_phys2d_body_state_t *st = &w->solver_sets[EK_PHYS2D_SET_AWAKE].body_states.data[b->local_index];
      h = ek_phys_state_hash_f32(h, st->linear_velocity.x);
      h = ek_phys_state_hash_f32(h, st->linear_velocity.y);
      h = ek_phys_state_hash_f32(h, st->angular_velocity);
    }
  }
  return h;
}

ek_phys_profile_t ek_phys2d_world_profile(const ek_phys2d_world_t *w) {
  return w ? w->profile : (ek_phys_profile_t){ 0 };
}

ek_phys_counters_t ek_phys2d_world_counters(const ek_phys2d_world_t *w) {
  ek_phys_counters_t c;
  EK_MEM_ZERO(&c, sizeof(c));
  if (!w) return c;
  c.body_count = w->body_pool.used_slots - w->body_pool.free_count;
  c.shape_count = w->shape_pool.used_slots - w->shape_pool.free_count;
  c.contact_count = w->contact_pool.used_slots - w->contact_pool.free_count;
  c.joint_count = w->joint_pool.used_slots - w->joint_pool.free_count;
  c.island_count = w->island_pool.used_slots - w->island_pool.free_count;
  c.awake_body_count = w->solver_sets[EK_PHYS2D_SET_AWAKE].body_sims.count;
  c.static_tree_height = ek_phys2d_tree_get_height(w->trees[EK_PHYS_STATIC]);
  c.dynamic_tree_height = ek_phys2d_tree_get_height(w->trees[EK_PHYS_DYNAMIC]);
  c.byte_count = (u32)w->arena->pos;
  c.task_count = w->max_workers;
  for (u32 i = 0u; i < EK_PHYS_GRAPH_COLORS; i++) {
    c.color_counts[i] = w->graph.colors[i].contact_sims.count + w->graph.colors[i].joint_sims.count;
  }
  return c;
}

void ek_phys2d_world_set_gravity(ek_phys2d_world_t *w, ek_vec2_t gravity) { if (w) w->gravity = gravity; }
ek_vec2_t ek_phys2d_world_get_gravity(const ek_phys2d_world_t *w) { return w ? w->gravity : (ek_vec2_t){ 0.0f, 0.0f }; }
ek_phys2d_aabb_t ek_phys2d_world_get_bounds(const ek_phys2d_world_t *w) {
  if (!w || w->locked) return (ek_phys2d_aabb_t){ 0 };
  ek_phys2d_aabb_t bounds = { 0 };
  bool have = false;
  for (u32 i = 0u; i < EK_PHYS_BODY_TYPE_COUNT; i++) {
    if (ek_phys2d_tree_get_proxy_count(w->trees[i]) == 0u) continue;
    ek_phys2d_aabb_t tb = ek_phys2d_tree_get_root_bounds(w->trees[i]);
    bounds = have ? ek_phys2d_aabb_union(bounds, tb) : tb;
    have = true;
  }
  return bounds;
}
u32 ek_phys2d_world_get_awake_body_count(const ek_phys2d_world_t *w) {
  return w ? w->solver_sets[EK_PHYS2D_SET_AWAKE].body_sims.count : 0u;
}
void ek_phys2d_world_rebuild_static_tree(ek_phys2d_world_t *w) {
  if (!w || w->locked) return;
  ek_phys2d_tree_t *st = w->trees[EK_PHYS_STATIC];
  u32 cap = ek_phys2d_tree_get_proxy_count(st);
  ek_temp_t t = ek_scratch_begin(w->arena);
  s32 *moved = NULL;
  u32 moved_count = 0u;
  if (cap > 0u && ek_phys2d_tree_has_moved(st)) {
    moved = EK_PUSH_ARRAY_NO_ZERO(t.arena, s32, cap);
    moved_count = ek_phys2d_tree_gather_moved(st, moved);
  }
  ek_phys2d_tree_rebuild(st, true);
  for (u32 i = 0u; i < moved_count; i++) {
    ek_phys2d_tree_mark_moved_serial(st, moved[i]);
  }
  ek_temp_end(t);
}
void ek_phys2d_world_set_contact_tuning(ek_phys2d_world_t *w, f32 hertz, f32 damping_ratio, f32 push_speed) {
  if (!w) return;
  w->contact_hertz = hertz;
  w->contact_damping_ratio = damping_ratio;
  w->contact_speed = push_speed;
}
void ek_phys2d_world_get_contact_tuning(const ek_phys2d_world_t *w, f32 *hertz, f32 *damping_ratio, f32 *push_speed) {
  if (hertz) *hertz = w ? w->contact_hertz : 0.0f;
  if (damping_ratio) *damping_ratio = w ? w->contact_damping_ratio : 0.0f;
  if (push_speed) *push_speed = w ? w->contact_speed : 0.0f;
}
void ek_phys2d_world_set_restitution_threshold(ek_phys2d_world_t *w, f32 value) {
  if (w) w->restitution_threshold = ek_phys_clampf(value, 0.0f, FLT_MAX);
}
f32 ek_phys2d_world_get_restitution_threshold(const ek_phys2d_world_t *w) { return w ? w->restitution_threshold : 0.0f; }
void ek_phys2d_world_set_restitution_iterations(ek_phys2d_world_t *w, u32 iterations) {
  if (w) w->restitution_iterations = iterations > 63u ? 63u : iterations;
}
u32 ek_phys2d_world_get_restitution_iterations(const ek_phys2d_world_t *w) { return w ? w->restitution_iterations : 0u; }
void ek_phys2d_world_enable_restitution_propagation(ek_phys2d_world_t *w, bool enable) {
  if (w) w->enable_restitution_propagation = enable;
}
bool ek_phys2d_world_is_restitution_propagation_enabled(const ek_phys2d_world_t *w) { return w ? w->enable_restitution_propagation : false; }
void ek_phys2d_world_set_hit_event_threshold(ek_phys2d_world_t *w, f32 value) {
  if (w) w->hit_event_threshold = ek_phys_clampf(value, 0.0f, FLT_MAX);
}
f32 ek_phys2d_world_get_hit_event_threshold(const ek_phys2d_world_t *w) { return w ? w->hit_event_threshold : 0.0f; }
void ek_phys2d_world_set_recycle_distance(ek_phys2d_world_t *w, f32 distance) {
  if (w) w->recycle_distance = ek_phys_clampf(distance, 0.0f, FLT_MAX);
}
f32 ek_phys2d_world_get_recycle_distance(const ek_phys2d_world_t *w) { return w ? w->recycle_distance : 0.0f; }
void ek_phys2d_world_set_max_linear_speed(ek_phys2d_world_t *w, f32 max_linear_speed) {
  if (w && max_linear_speed > 0.0f) w->max_linear_speed = max_linear_speed;
}
f32 ek_phys2d_world_get_max_linear_speed(const ek_phys2d_world_t *w) { return w ? w->max_linear_speed : 0.0f; }
void ek_phys2d_world_set_clock(ek_phys2d_world_t *w, u64 (*clock_ns)(void)) {
  if (w) w->clock_ns = clock_ns;
}
u64 ek_phys2d_world_clock_ns(const ek_phys2d_world_t *w) { return w && w->clock_ns ? w->clock_ns() : 0u; }
void ek_phys2d_world_enable_sleep(ek_phys2d_world_t *w, bool enable) {
  if (!w) return;
  w->enable_sleep = enable;
  if (!enable) {
    for (u32 si = EK_PHYS2D_SET_FIRST_SLEEPING; si < w->solver_set_cap; si++) {
      if (w->solver_sets[si].set_index != EK_PHYS2D_NULL_INDEX) ek_phys2d_wake_solver_set(w, (s32)si);
    }
  }
}
bool ek_phys2d_world_is_sleep_enabled(const ek_phys2d_world_t *w) { return w ? w->enable_sleep : false; }
void ek_phys2d_world_enable_continuous(ek_phys2d_world_t *w, bool enable) { if (w) w->enable_continuous = enable; }
bool ek_phys2d_world_is_continuous_enabled(const ek_phys2d_world_t *w) { return w ? w->enable_continuous : false; }
void ek_phys2d_world_enable_dynamic_continuous(ek_phys2d_world_t *w, bool enable) {
  if (w && !w->locked) w->enable_dynamic_continuous = enable;
}
bool ek_phys2d_world_is_dynamic_continuous_enabled(const ek_phys2d_world_t *w) { return w ? w->enable_dynamic_continuous : false; }
void ek_phys2d_world_enable_warm_starting(ek_phys2d_world_t *w, bool enable) { if (w) w->enable_warm_starting = enable; }
bool ek_phys2d_world_is_warm_starting_enabled(const ek_phys2d_world_t *w) { return w ? w->enable_warm_starting : false; }
void ek_phys2d_world_set_custom_filter(ek_phys2d_world_t *w, ek_phys2d_custom_filter_fn_t *fn, void *ctx) {
  if (!w) return; w->custom_filter_fn = fn; w->custom_filter_ctx = ctx;
}
void ek_phys2d_world_set_pre_solve(ek_phys2d_world_t *w, ek_phys2d_pre_solve_fn_t *fn, void *ctx) {
  if (!w) return; w->pre_solve_fn = fn; w->pre_solve_ctx = ctx;
}
void ek_phys2d_world_set_pre_continuous(ek_phys2d_world_t *w, ek_phys2d_pre_continuous_fn_t *fn, void *ctx) {
  if (!w) return; w->pre_continuous_fn = fn; w->pre_continuous_ctx = ctx;
}
void ek_phys2d_world_set_friction_mix(ek_phys2d_world_t *w, ek_phys_mix_fn_t *fn) {
  if (w) w->friction_mix_fn = fn ? fn : ek_phys_mix_friction_default;
}
void ek_phys2d_world_set_restitution_mix(ek_phys2d_world_t *w, ek_phys_mix_fn_t *fn) {
  if (w) w->restitution_mix_fn = fn ? fn : ek_phys_mix_restitution_default;
}
void ek_phys2d_world_set_user_data(ek_phys2d_world_t *w, void *user_data) { if (w) w->user_data = user_data; }
void *ek_phys2d_world_get_user_data(const ek_phys2d_world_t *w) { return w ? w->user_data : NULL; }

ek_phys2d_body_events_t ek_phys2d_world_body_events(const ek_phys2d_world_t *w) {
  if (!w) return (ek_phys2d_body_events_t){ 0 };
  return (ek_phys2d_body_events_t){ w->body_move_events.data, w->body_move_events.count };
}
ek_phys2d_contact_events_t ek_phys2d_world_contact_events(const ek_phys2d_world_t *w) {
  if (!w) return (ek_phys2d_contact_events_t){ 0 };
  u32 read_end = w->end_event_idx ^ 1u;
  return (ek_phys2d_contact_events_t){
    .begin_events = w->contact_begin_events.data,
    .end_events   = w->contact_end_events[read_end].data,
    .hit_events   = w->contact_hit_events.data,
    .begin_count  = w->contact_begin_events.count,
    .end_count    = w->contact_end_events[read_end].count,
    .hit_count    = w->contact_hit_events.count,
  };
}
ek_phys2d_sensor_events_t ek_phys2d_world_sensor_events(const ek_phys2d_world_t *w) {
  if (!w) return (ek_phys2d_sensor_events_t){ 0 };
  u32 read_end = w->end_event_idx ^ 1u;
  return (ek_phys2d_sensor_events_t){
    .begin_events = w->sensor_begin_events.data,
    .end_events   = w->sensor_end_events[read_end].data,
    .begin_count  = w->sensor_begin_events.count,
    .end_count    = w->sensor_end_events[read_end].count,
  };
}
ek_phys2d_joint_events_t ek_phys2d_world_joint_events(const ek_phys2d_world_t *w) {
  if (!w) return (ek_phys2d_joint_events_t){ 0 };
  return (ek_phys2d_joint_events_t){ w->joint_events.data, w->joint_events.count };
}

// ---------------------------------------------------------------------------
// World Spatial Queries & Explosions

typedef struct {
  const ek_phys2d_world_t *world;
  ek_phys_query_filter_t filter;
  ek_phys2d_overlap_cb_t *cb;
  void *user_ctx;
  const ek_phys2d_shape_proxy_t *proxy;
  ek_vec2_t origin;
} ek_phys2d_overlap_query_t;

static bool ek_phys2d_overlap_aabb_cb(s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_overlap_query_t *q = (ek_phys2d_overlap_query_t *)vctx;
  const ek_phys2d_shape_t *s = &q->world->shapes[(u32)user_data];
  if (!ek_phys_query_match(q->filter, s->filter)) return true;
  return q->cb(s->handle, q->user_ctx);
}

// Box2D's b2MakeAABB then b2OffsetAABB: the box of a proxy relative to the query's origin, moved to the world.
static ek_phys2d_aabb_t ek_phys2d_proxy_world_box(const ek_vec2_t *points, u32 count, f32 radius, ek_vec2_t origin) {
  ek_phys2d_aabb_t a = { points[0], points[0] };
  for (u32 i = 1u; i < count; i++) {
    a.lower = (ek_vec2_t){ ek_phys_minf(a.lower.x, points[i].x), ek_phys_minf(a.lower.y, points[i].y) };
    a.upper = (ek_vec2_t){ ek_phys_maxf(a.upper.x, points[i].x), ek_phys_maxf(a.upper.y, points[i].y) };
  }
  a.lower = (ek_vec2_t){ a.lower.x - radius, a.lower.y - radius };
  a.upper = (ek_vec2_t){ a.upper.x + radius, a.upper.y + radius };
  return (ek_phys2d_aabb_t){ ek_vec2_add(origin, a.lower), ek_vec2_add(origin, a.upper) };
}

// A body's transform relative to a query's origin (Box2D's b2ToRelativeTransform).
static inline ek_phys2d_transform_t ek_phys2d_relative_transform(const ek_phys2d_world_t *w, const ek_phys2d_shape_t *s, ek_vec2_t origin) {
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, &w->bodies[s->body_id])->transform;
  xf.p = ek_vec2_sub(xf.p, origin);
  return xf;
}

static bool ek_phys2d_overlap_shape_cb(s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_overlap_query_t *q = (ek_phys2d_overlap_query_t *)vctx;
  const ek_phys2d_world_t *w = q->world;
  const ek_phys2d_shape_t *s = &w->shapes[(u32)user_data];
  if (!ek_phys_query_match(q->filter, s->filter)) return true;
  ek_phys2d_distance_input_t din = {
    .proxy_a = *q->proxy,
    .proxy_b = ek_phys2d_shape_make_proxy(s),
    .xf_a = EK_PHYS2D_TRANSFORM_IDENTITY,
    .xf_b = ek_phys2d_relative_transform(w, s, q->origin),
    .use_radii = true,
  };
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t dout = ek_phys2d_shape_distance(&din, &cache);
  if (dout.distance > 0.1f * w->linear_slop) return true;
  return q->cb(s->handle, q->user_ctx);
}

ek_phys2d_tree_stats_t ek_phys2d_world_overlap_aabb(const ek_phys2d_world_t *w, ek_phys2d_aabb_t aabb, ek_phys_query_filter_t filter,
                                            ek_phys2d_overlap_cb_t *cb, void *user_ctx) {
  ek_phys2d_tree_stats_t tot = { 0 };
  if (!w || !cb) return tot;
  if (filter.category_bits == 0ull && filter.mask_bits == 0ull) filter = ek_phys_query_filter_default();
  ek_phys2d_overlap_query_t q = { .world = w, .filter = filter, .cb = cb, .user_ctx = user_ctx };
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    ek_phys2d_tree_stats_t st = ek_phys2d_tree_query(w->trees[t], aabb, filter.mask_bits, ek_phys2d_overlap_aabb_cb, &q);
    tot.node_visits += st.node_visits;
    tot.leaf_visits += st.leaf_visits;
  }
  return tot;
}

ek_phys2d_tree_stats_t ek_phys2d_world_overlap_shape(const ek_phys2d_world_t *w, ek_vec2_t origin, const ek_phys2d_shape_proxy_t *proxy,
                                                     ek_phys_query_filter_t filter, ek_phys2d_overlap_cb_t *cb, void *user_ctx) {
  ek_phys2d_tree_stats_t tot = { 0 };
  if (!w || !proxy || proxy->count == 0u || !cb) return tot;
  if (filter.category_bits == 0ull && filter.mask_bits == 0ull) filter = ek_phys_query_filter_default();
  ek_phys2d_aabb_t aabb = ek_phys2d_proxy_world_box(proxy->points, proxy->count, proxy->radius, origin);
  ek_phys2d_overlap_query_t q = { .world = w, .filter = filter, .cb = cb, .user_ctx = user_ctx, .proxy = proxy, .origin = origin };
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    ek_phys2d_tree_stats_t st = ek_phys2d_tree_query(w->trees[t], aabb, filter.mask_bits, ek_phys2d_overlap_shape_cb, &q);
    tot.node_visits += st.node_visits;
    tot.leaf_visits += st.leaf_visits;
  }
  return tot;
}

typedef struct {
  const ek_phys2d_world_t *world;
  ek_phys_query_filter_t filter;
  ek_phys2d_cast_cb_t *cb;
  void *user_ctx;
  f32 fraction;
  ek_vec2_t origin; // rays: shapes are tested relative to the ray's origin, as Box2D does
} ek_phys2d_cast_query_t;

static f32 ek_phys2d_ray_tree_cb(const ek_phys2d_ray_input_t *in, s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_cast_query_t *q = (ek_phys2d_cast_query_t *)vctx;
  const ek_phys2d_world_t *w = q->world;
  const ek_phys2d_shape_t *s = &w->shapes[(u32)user_data];
  if (!ek_phys_query_match(q->filter, s->filter)) return in->max_fraction;
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, &w->bodies[s->body_id])->transform;
  xf.p = ek_vec2_sub(xf.p, q->origin);
  ek_phys2d_ray_input_t local = *in;
  local.origin = (ek_vec2_t){ 0.0f, 0.0f };
  ek_phys2d_cast_output_t out = ek_phys2d_shape_ray_cast_local(&local, s, xf, w->linear_slop);
  if (out.hit) {
    ek_vec2_t point = ek_vec2_add(q->origin, out.point);
    f32 frac = q->cb(s->handle, point, out.normal, out.fraction, q->user_ctx);
    // The callback may return -1 to skip this shape.
    if (0.0f <= frac && frac <= 1.0f) q->fraction = frac;
    return frac;
  }
  return in->max_fraction;
}

ek_phys2d_tree_stats_t ek_phys2d_world_cast_ray(const ek_phys2d_world_t *w, ek_vec2_t origin, ek_vec2_t translation,
                                        ek_phys_query_filter_t filter, ek_phys2d_cast_cb_t *cb, void *user_ctx) {
  ek_phys2d_tree_stats_t tot = { 0 };
  if (!w || !cb) return tot;
  if (filter.category_bits == 0ull && filter.mask_bits == 0ull) filter = ek_phys_query_filter_default();
  ek_phys2d_ray_input_t in = { .origin = origin, .translation = translation, .max_fraction = 1.0f };
  ek_phys2d_cast_query_t q = { .world = w, .filter = filter, .cb = cb, .user_ctx = user_ctx, .fraction = 1.0f, .origin = origin };
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    ek_phys2d_tree_stats_t st = ek_phys2d_tree_ray_cast(w->trees[t], &in, filter.mask_bits, ek_phys2d_ray_tree_cb, &q);
    tot.node_visits += st.node_visits;
    tot.leaf_visits += st.leaf_visits;
    if (q.fraction == 0.0f) break;
    in.max_fraction = q.fraction;
  }
  return tot;
}

static f32 ek_phys2d_ray_closest_cb(ek_phys2d_shape_h shape, ek_vec2_t point, ek_vec2_t normal, f32 fraction, void *vctx) {
  ek_phys2d_ray_result_t *res = (ek_phys2d_ray_result_t *)vctx;
  if (fraction == 0.0f) return -1.0f; // a ray that starts inside a shape doesn't hit it
  res->shape = shape;
  res->point = point;
  res->normal = normal;
  res->fraction = fraction;
  res->hit = true;
  return fraction;
}

ek_phys2d_ray_result_t ek_phys2d_world_cast_ray_closest(const ek_phys2d_world_t *w, ek_vec2_t origin, ek_vec2_t translation,
                                                ek_phys_query_filter_t filter) {
  ek_phys2d_ray_result_t res = { .fraction = 1.0f };
  ek_phys2d_tree_stats_t st = ek_phys2d_world_cast_ray(w, origin, translation, filter, ek_phys2d_ray_closest_cb, &res);
  res.node_visits = st.node_visits;
  res.leaf_visits = st.leaf_visits;
  return res;
}

typedef struct {
  const ek_phys2d_world_t *world;
  ek_phys_query_filter_t filter;
  ek_phys2d_cast_cb_t *cb;
  void *user_ctx;
  f32 fraction;
  ek_vec2_t origin;
  ek_phys2d_shape_cast_input_t input; // relative to the origin
} ek_phys2d_shape_cast_query_t;

static f32 ek_phys2d_shape_cast_tree_cb(const ek_phys2d_box_cast_input_t *in, s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_shape_cast_query_t *q = (ek_phys2d_shape_cast_query_t *)vctx;
  const ek_phys2d_world_t *w = q->world;
  const ek_phys2d_shape_t *s = &w->shapes[(u32)user_data];
  if (!ek_phys_query_match(q->filter, s->filter)) return in->max_fraction;
  // The tree's world box only gives the fraction reached; the cast itself stays relative to the origin
  ek_phys2d_shape_cast_input_t local = q->input;
  local.max_fraction = in->max_fraction;
  ek_phys2d_cast_output_t out = ek_phys2d_shape_cast_local(&local, s, ek_phys2d_relative_transform(w, s, q->origin), w->linear_slop);
  if (out.hit) {
    f32 frac = q->cb(s->handle, ek_vec2_add(q->origin, out.point), out.normal, out.fraction, q->user_ctx);
    // The callback may return -1 to skip this shape.
    if (0.0f <= frac && frac <= 1.0f) q->fraction = frac;
    return frac;
  }
  return in->max_fraction;
}

ek_phys2d_tree_stats_t ek_phys2d_world_cast_shape(const ek_phys2d_world_t *w, ek_vec2_t origin, const ek_phys2d_shape_proxy_t *proxy, ek_vec2_t translation,
                                                  ek_phys_query_filter_t filter, ek_phys2d_cast_cb_t *cb, void *user_ctx) {
  ek_phys2d_tree_stats_t tot = { 0 };
  if (!w || !proxy || proxy->count == 0u || !cb) return tot;
  if (filter.category_bits == 0ull && filter.mask_bits == 0ull) filter = ek_phys_query_filter_default();
  ek_phys2d_shape_cast_query_t q = {
    .world = w, .filter = filter, .cb = cb, .user_ctx = user_ctx, .fraction = 1.0f, .origin = origin,
    .input = { .proxy = *proxy, .translation = translation, .max_fraction = 1.0f },
  };
  ek_phys2d_box_cast_input_t in = { ek_phys2d_proxy_world_box(proxy->points, proxy->count, proxy->radius, origin), translation, 1.0f };
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    ek_phys2d_tree_stats_t st = ek_phys2d_tree_box_cast(w->trees[t], &in, filter.mask_bits, ek_phys2d_shape_cast_tree_cb, &q);
    tot.node_visits += st.node_visits;
    tot.leaf_visits += st.leaf_visits;
    if (q.fraction == 0.0f) break;
    in.max_fraction = q.fraction;
  }
  return tot;
}

typedef struct {
  ek_phys2d_world_t *world;
  ek_vec2_t position;
  f32 radius;
  f32 falloff;
  f32 impulse_per_length;
} ek_phys2d_explode_ctx_t;

static bool ek_phys2d_explode_cb(s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_explode_ctx_t *ctx = (ek_phys2d_explode_ctx_t *)vctx;
  ek_phys2d_world_t *w = ctx->world;
  // Box2D's: the tree query already tested the shape's category against the mask; nothing else filters
  const ek_phys2d_shape_t *s = &w->shapes[(u32)user_data];
  ek_phys2d_body_t *b = &w->bodies[s->body_id];
  if (b->type != EK_PHYS_DYNAMIC) return true;

  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, b)->transform;
  ek_vec2_t local_pos = ek_phys2d_inv_xform_point(xf, ctx->position);
  ek_phys2d_distance_input_t din = {
    .proxy_a = ek_phys2d_shape_make_proxy(s),
    .proxy_b = ek_phys2d_make_proxy(&local_pos, 1u, 0.0f),
    .xf_a = EK_PHYS2D_TRANSFORM_IDENTITY,
    .xf_b = EK_PHYS2D_TRANSFORM_IDENTITY,
    .use_radii = true,
  };
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t dout = ek_phys2d_shape_distance(&din, &cache);
  if (dout.distance > ctx->radius + ctx->falloff) return true;

  ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return true;

  ek_vec2_t closest = dout.distance == 0.0f ? s->local_centroid : dout.point_a;
  ek_vec2_t dir = ek_vec2_sub(closest, local_pos);
  f32 dlen_sq = ek_phys2d_len_sq(dir);
  if (dlen_sq > 100.0f * FLT_EPSILON * FLT_EPSILON) {
    f32 inv = 1.0f / ek_sqrtf(dlen_sq);
    dir = (ek_vec2_t){ dir.x * inv, dir.y * inv };
  } else {
    dir = (ek_vec2_t){ 1.0f, 0.0f };
  }

  f32 perim = ek_phys2d_shape_projected_perimeter(s, ek_phys2d_left_perp(dir));
  f32 scale = 1.0f;
  if (dout.distance > ctx->radius && ctx->falloff > 0.0f) {
    scale = ek_phys_clampf((ctx->radius + ctx->falloff - dout.distance) / ctx->falloff, 0.0f, 1.0f);
  }
  f32 mag = ctx->impulse_per_length * perim * scale;
  ek_vec2_t world_dir = ek_phys2d_rot_vec(xf.q, dir);
  ek_vec2_t imp = { mag * world_dir.x, mag * world_dir.y };

  ek_phys2d_body_sim_t *sim = &w->solver_sets[EK_PHYS2D_SET_AWAKE].body_sims.data[b->local_index];
  ek_phys2d_body_state_t *st = &w->solver_sets[EK_PHYS2D_SET_AWAKE].body_states.data[b->local_index];
  st->linear_velocity = ek_phys2d_mul_add(st->linear_velocity, sim->inv_mass, imp);
  ek_vec2_t r = ek_phys2d_rot_vec(xf.q, ek_vec2_sub(closest, sim->local_center));
  st->angular_velocity += sim->inv_inertia * ek_phys2d_cross(r, imp);
  return true;
}

void ek_phys2d_world_explode(ek_phys2d_world_t *w, const ek_phys2d_explosion_t *ex) {
  if (!w || !ex || w->locked) return;
  u64 mask_bits = ex->mask_bits ? ex->mask_bits : ~0ull;
  f32 ext = ek_phys_maxf(0.0f, ex->radius) + ek_phys_maxf(0.0f, ex->falloff);
  ek_phys2d_aabb_t aabb = {
    { ex->position.x - ext, ex->position.y - ext },
    { ex->position.x + ext, ex->position.y + ext },
  };
  ek_phys2d_explode_ctx_t ctx = {
    .world = w, .position = ex->position,
    .radius = ek_phys_maxf(0.0f, ex->radius), .falloff = ek_phys_maxf(0.0f, ex->falloff),
    .impulse_per_length = ex->impulse_per_length,
  };
  ek_phys2d_tree_query(w->trees[EK_PHYS_DYNAMIC], aabb, mask_bits, ek_phys2d_explode_cb, &ctx);
}

// ---------------------------------------------------------------------------
// Body API

ek_phys2d_body_h ek_phys2d_body_create(ek_phys2d_world_t *w, const ek_phys2d_body_desc_t *desc) {
  if (!w || w->locked) return EK_PHYS2D_NULL_BODY;
  ek_phys2d_body_desc_t d = desc ? *desc : (ek_phys2d_body_desc_t){ 0 };

  u32 raw_h = ek_pool_alloc(&w->body_pool);
  if (raw_h == 0u) return EK_PHYS2D_NULL_BODY;
  s32 bid = (s32)ek_handle_index(raw_h);

  ek_phys2d_body_t *b = &w->bodies[bid];
  EK_MEM_ZERO(b, sizeof(*b));
  b->id = bid;
  b->handle = (ek_phys2d_body_h){ raw_h };
  b->type = d.type;
  b->user_data = d.user_data;
  b->head_shape_id = EK_PHYS2D_NULL_INDEX;
  b->head_chain_id = EK_PHYS2D_NULL_INDEX;
  b->head_contact_key = EK_PHYS2D_NULL_INDEX;
  b->head_joint_key = EK_PHYS2D_NULL_INDEX;
  b->island_id = EK_PHYS2D_NULL_INDEX;
  b->island_index = EK_PHYS2D_NULL_INDEX;
  b->body_move_index = EK_PHYS2D_NULL_INDEX;
  b->sleep_threshold = d.sleep_threshold > 0.0f ? d.sleep_threshold : 0.05f * w->length_units_per_meter;
  b->safety_factor = d.safety_factor > 0.0f ? d.safety_factor : 0.5f;

  u32 flags = 0u;
  if (d.type == EK_PHYS_DYNAMIC) flags |= EK_PHYS2D_BODY_DYNAMIC_FLAG;
  if (d.fixed_rotation) flags |= EK_PHYS2D_BODY_FIXED_ROTATION;
  if (d.is_bullet) flags |= EK_PHYS2D_BODY_IS_BULLET;
  if (d.allow_fast_rotation) flags |= EK_PHYS2D_BODY_ALLOW_FAST_ROTATION;
  if (!d.disable_sleep) flags |= EK_PHYS2D_BODY_ENABLE_SLEEP;
  if (!d.disable_contact_recycling) flags |= EK_PHYS2D_BODY_ENABLE_RECYCLING;
  b->flags = flags;

  if (d.name) {
    u32 k = 0u;
    while (k + 1u < EK_PHYS2D_BODY_NAME_LEN && d.name[k]) { b->name[k] = d.name[k]; k++; }
    b->name[k] = '\0';
  }

  ek_phys2d_rot_t rot = ek_phys2d_rot_sanitize(d.rotation);
  ek_phys2d_body_sim_t sim;
  EK_MEM_ZERO(&sim, sizeof(sim));
  sim.transform = (ek_phys2d_transform_t){ d.position, rot };
  sim.center = d.position;
  sim.center0 = d.position;
  sim.rotation0 = rot;
  sim.linear_damping = d.linear_damping;
  sim.angular_damping = d.angular_damping;
  sim.gravity_scale = d.zero_gravity_scale ? 0.0f : (d.gravity_scale != 0.0f ? d.gravity_scale : 1.0f);
  sim.body_id = bid;
  sim.flags = flags;

  ek_phys2d_body_state_t st = {
    .linear_velocity = d.type == EK_PHYS_STATIC ? (ek_vec2_t){ 0.0f, 0.0f } : d.linear_velocity,
    .angular_velocity = d.type == EK_PHYS_STATIC ? 0.0f : d.angular_velocity,
    .flags = flags,
    .delta_position = { 0.0f, 0.0f },
    .delta_rotation = EK_PHYS2D_ROT_IDENTITY,
  };

  if (d.start_disabled) {
    ek_phys2d_solver_set_t *set = &w->solver_sets[EK_PHYS2D_SET_DISABLED];
    b->set_index = EK_PHYS2D_SET_DISABLED;
    b->local_index = (s32)set->body_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->body_sims, sim);
  } else if (d.type == EK_PHYS_STATIC) {
    ek_phys2d_solver_set_t *set = &w->solver_sets[EK_PHYS2D_SET_STATIC];
    b->set_index = EK_PHYS2D_SET_STATIC;
    b->local_index = (s32)set->body_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->body_sims, sim);
  } else if (d.start_asleep && !d.disable_sleep) {
    // Box2D: a body created asleep gets a sleeping set of its own.
    u32 sh = ek_pool_alloc(&w->set_pool);
    s32 sidx = (s32)ek_handle_index(sh);
    ek_phys2d_solver_set_t *set = &w->solver_sets[sidx];
    EK_MEM_ZERO(set, sizeof(*set));
    set->set_index = sidx;
    b->set_index = sidx;
    b->local_index = 0;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->body_sims, sim);
    ek_phys2d_island_create_for_body(w, sidx, b);
  } else {
    ek_phys2d_solver_set_t *set = &w->solver_sets[EK_PHYS2D_SET_AWAKE];
    b->set_index = EK_PHYS2D_SET_AWAKE;
    b->local_index = (s32)set->body_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->body_sims, sim);
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->body_states, st);
    ek_phys2d_island_create_for_body(w, EK_PHYS2D_SET_AWAKE, b); // dynamic and kinematic bodies have islands (Box2D)
  }

  return b->handle;
}

void ek_phys2d_body_destroy(ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;

  // Box2D's b2DestroyBody order: joints (no waking), contacts, shapes in list order, chains, island, set.
  while (b->head_joint_key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_joint_t *j = &w->joints[b->head_joint_key >> 1];
    ek_phys2d_joint_destroy(w, j->handle, true); // Box2D wakes the attached bodies
  }
  ek_phys2d_destroy_body_contacts(w, b);
  while (b->head_shape_id != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_shape_destroy(w, w->shapes[b->head_shape_id].handle, false);
  }
  while (b->head_chain_id != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_chain_destroy(w, w->chains[b->head_chain_id].handle);
  }
  ek_phys2d_island_remove_body(w, b);

  s32 set_idx = b->set_index;
  ek_phys2d_solver_set_t *set = &w->solver_sets[set_idx];
  u32 last = set->body_sims.count - 1u;
  if ((u32)b->local_index != last) {
    set->body_sims.data[b->local_index] = set->body_sims.data[last];
    if (set_idx == EK_PHYS2D_SET_AWAKE) set->body_states.data[b->local_index] = set->body_states.data[last];
    ek_phys2d_body_t *moved = &w->bodies[set->body_sims.data[b->local_index].body_id];
    moved->local_index = b->local_index;
    ek_phys2d_refresh_body_contact_indices(w, moved); // its contacts cache where its sim lives
  }
  set->body_sims.count = last;
  if (set_idx == EK_PHYS2D_SET_AWAKE) set->body_states.count = last;
  else if (set_idx >= EK_PHYS2D_SET_FIRST_SLEEPING && set->body_sims.count == 0u) ek_phys2d_free_solver_set(w, set_idx);

  b->set_index = EK_PHYS2D_NULL_INDEX;
  b->local_index = EK_PHYS2D_NULL_INDEX;
  b->handle = EK_PHYS2D_NULL_BODY;
  ek_pool_free(&w->body_pool, h.v);
}

bool ek_phys2d_body_valid(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  return w && ek_pool_alive(&w->body_pool, h.v);
}

ek_phys_body_type_t ek_phys2d_body_get_type(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->type : EK_PHYS_STATIC;
}

// Box2D's b2SyncBodyFlags: the sim keeps its own fast and time-of-impact bits.
static void ek_phys2d_sync_body_flags(ek_phys2d_world_t *w, ek_phys2d_body_t *b) {
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  u32 keep = (u32)(EK_PHYS2D_BODY_IS_FAST | EK_PHYS2D_BODY_HAD_TOI);
  sim->flags = (sim->flags & keep) | (b->flags & ~(u32)EK_PHYS2D_BODY_TRANSIENT_FLAGS);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  if (st) st->flags = b->flags & ~(u32)EK_PHYS2D_BODY_TRANSIENT_FLAGS;
}

// Box2D's b2Body_SetType.
void ek_phys2d_body_set_type(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_phys_body_type_t type) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type == type || w->locked) return;
  ek_phys_body_type_t old_type = b->type;

  if (b->set_index == EK_PHYS2D_SET_DISABLED) {
    b->type = type;
    if (type == EK_PHYS_DYNAMIC) b->flags |= EK_PHYS2D_BODY_DYNAMIC_FLAG;
    else b->flags &= ~(u32)EK_PHYS2D_BODY_DYNAMIC_FLAG;
    ek_phys2d_sync_body_flags(w, b);
    ek_phys2d_update_body_mass(w, b);
    return;
  }

  ek_phys2d_destroy_body_contacts(w, b);
  ek_phys2d_wake_body(w, b);

  // Joints go to the static set for now, their bodies awake.
  s32 key = b->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_joint_t *j = &w->joints[key >> 1];
    key = j->edges[key & 1].next_key;
    if (j->set_index == EK_PHYS2D_SET_DISABLED) continue;
    ek_phys2d_wake_body(w, &w->bodies[j->edges[0].body_id]);
    ek_phys2d_wake_body(w, &w->bodies[j->edges[1].body_id]);
    ek_phys2d_island_unlink_joint(w, j);
    ek_phys2d_transfer_joint(w, EK_PHYS2D_SET_STATIC, j);
  }

  b->type = type;
  if (type == EK_PHYS_DYNAMIC) b->flags |= EK_PHYS2D_BODY_DYNAMIC_FLAG;
  else b->flags &= ~(u32)EK_PHYS2D_BODY_DYNAMIC_FLAG;
  ek_phys2d_transfer_body(w, type == EK_PHYS_STATIC ? EK_PHYS2D_SET_STATIC : EK_PHYS2D_SET_AWAKE, b->set_index, b);

  if (old_type == EK_PHYS_STATIC) ek_phys2d_island_create_for_body(w, EK_PHYS2D_SET_AWAKE, b);
  else if (type == EK_PHYS_STATIC) ek_phys2d_island_remove_body(w, b);

  // Joints with a dynamic body go back to the awake set.
  key = b->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_joint_t *j = &w->joints[key >> 1];
    key = j->edges[key & 1].next_key;
    if (j->set_index == EK_PHYS2D_SET_DISABLED) continue;
    if (w->bodies[j->edges[0].body_id].type == EK_PHYS_DYNAMIC || w->bodies[j->edges[1].body_id].type == EK_PHYS_DYNAMIC) {
      ek_phys2d_transfer_joint(w, EK_PHYS2D_SET_AWAKE, j);
    }
  }

  // The shapes move to the new type's tree.
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim(w, b)->transform;
  s32 sid = b->head_shape_id;
  while (sid != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_shape_t *s = &w->shapes[sid];
    sid = s->next_shape_id;
    if (s->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_bp_destroy_proxy(w, s);
    ek_phys2d_bp_create_proxy(w, s, type, xf, true);
  }

  // Relink the joints.
  key = b->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    s32 edge = key & 1;
    ek_phys2d_joint_t *j = &w->joints[key >> 1];
    key = j->edges[edge].next_key;
    ek_phys2d_body_t *other = &w->bodies[j->edges[edge ^ 1].body_id];
    if (other->set_index == EK_PHYS2D_SET_DISABLED) continue;
    if (b->type != EK_PHYS_DYNAMIC && other->type != EK_PHYS_DYNAMIC) continue;
    ek_phys2d_island_link_joint(w, j);
  }

  ek_phys2d_sync_body_flags(w, b);
  ek_phys2d_update_body_mass(w, b);
}

ek_vec2_t ek_phys2d_body_get_position(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->transform.p : (ek_vec2_t){ 0.0f, 0.0f };
}
ek_phys2d_rot_t ek_phys2d_body_get_rotation(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->transform.q : EK_PHYS2D_ROT_IDENTITY;
}
ek_phys2d_transform_t ek_phys2d_body_get_transform(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->transform : EK_PHYS2D_TRANSFORM_IDENTITY;
}

void ek_phys2d_body_set_transform(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t position, ek_phys2d_rot_t rotation) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;
  ek_phys2d_rot_t q = ek_phys2d_rot_sanitize(rotation);
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  sim->transform = (ek_phys2d_transform_t){ position, q };
  sim->center = ek_phys2d_xform_point(sim->transform, sim->local_center);
  sim->center0 = sim->center;
  sim->rotation0 = q;
  if (b->set_index != EK_PHYS2D_SET_DISABLED) {
    ek_phys2d_move_body_proxies(w, b, sim->transform, true);
  }
}

ek_vec2_t ek_phys2d_body_get_world_center(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->center : (ek_vec2_t){ 0.0f, 0.0f };
}
ek_vec2_t ek_phys2d_body_get_local_center(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->local_center : (ek_vec2_t){ 0.0f, 0.0f };
}
ek_vec2_t ek_phys2d_body_get_linear_velocity(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b || b->set_index != EK_PHYS2D_SET_AWAKE) return (ek_vec2_t){ 0.0f, 0.0f };
  return w->solver_sets[EK_PHYS2D_SET_AWAKE].body_states.data[b->local_index].linear_velocity;
}
f32 ek_phys2d_body_get_angular_velocity(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b || b->set_index != EK_PHYS2D_SET_AWAKE) return 0.0f;
  return w->solver_sets[EK_PHYS2D_SET_AWAKE].body_states.data[b->local_index].angular_velocity;
}
void ek_phys2d_body_set_linear_velocity(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t v) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type == EK_PHYS_STATIC) return;
  if (ek_phys2d_len_sq(v) > 0.0f) ek_phys2d_wake_body(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  if (st) st->linear_velocity = v;
}
void ek_phys2d_body_set_angular_velocity(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 av) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type == EK_PHYS_STATIC || (b->flags & EK_PHYS2D_BODY_FIXED_ROTATION)) return;
  if (av != 0.0f) ek_phys2d_wake_body(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  if (st) st->angular_velocity = av;
}

void ek_phys2d_body_set_target_transform(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_phys2d_transform_t target, f32 time_step, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type == EK_PHYS_STATIC || time_step <= 0.0f) return;
  if (wake) ek_phys2d_wake_body(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  if (!st) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  f32 inv_dt = 1.0f / time_step;
  ek_vec2_t target_center = ek_phys2d_xform_point(target, sim->local_center);
  ek_vec2_t dp = ek_vec2_sub(target_center, sim->center);
  st->linear_velocity = (ek_vec2_t){ dp.x * inv_dt, dp.y * inv_dt };
  if (!(b->flags & EK_PHYS2D_BODY_FIXED_ROTATION)) {
    f32 da = ek_phys2d_rot_rel_angle(sim->transform.q, target.q);
    st->angular_velocity = da * inv_dt;
  }
}

void ek_phys2d_body_apply_force(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t force, ek_vec2_t point, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type != EK_PHYS_DYNAMIC) return;
  if (wake) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  sim->force = ek_vec2_add(sim->force, force);
  sim->torque += ek_phys2d_cross(ek_vec2_sub(point, sim->center), force);
}
void ek_phys2d_body_apply_force_to_center(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t force, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type != EK_PHYS_DYNAMIC) return;
  if (wake) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  sim->force = ek_vec2_add(sim->force, force);
}
void ek_phys2d_body_apply_torque(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 torque, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type != EK_PHYS_DYNAMIC) return;
  if (wake) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return;
  ek_phys2d_get_body_sim(w, b)->torque += torque;
}
// Box2D's b2LimitVelocity: impulses can't push a body past the world's maximum linear speed.
static void ek_phys2d_limit_velocity(ek_phys2d_body_state_t *st, f32 max_linear_speed) {
  f32 v2 = ek_phys2d_len_sq(st->linear_velocity);
  if (v2 > max_linear_speed * max_linear_speed) {
    f32 s = max_linear_speed / ek_sqrtf(v2);
    st->linear_velocity = (ek_vec2_t){ s * st->linear_velocity.x, s * st->linear_velocity.y };
  }
}

void ek_phys2d_body_apply_linear_impulse(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t impulse, ek_vec2_t point, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type != EK_PHYS_DYNAMIC) return;
  if (wake) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  st->linear_velocity = ek_phys2d_mul_add(st->linear_velocity, sim->inv_mass, impulse);
  st->angular_velocity += sim->inv_inertia * ek_phys2d_cross(ek_vec2_sub(point, sim->center), impulse);
  ek_phys2d_limit_velocity(st, w->max_linear_speed);
}
void ek_phys2d_body_apply_linear_impulse_to_center(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t impulse, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type != EK_PHYS_DYNAMIC) return;
  if (wake) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  st->linear_velocity = ek_phys2d_mul_add(st->linear_velocity, sim->inv_mass, impulse);
  ek_phys2d_limit_velocity(st, w->max_linear_speed);
}
void ek_phys2d_body_apply_angular_impulse(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 impulse, bool wake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || b->type != EK_PHYS_DYNAMIC) return;
  if (wake) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  st->angular_velocity += sim->inv_inertia * impulse;
}
void ek_phys2d_body_clear_forces(ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b) return;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  sim->force = (ek_vec2_t){ 0.0f, 0.0f };
  sim->torque = 0.0f;
}

f32 ek_phys2d_body_get_mass(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->mass : 0.0f;
}
f32 ek_phys2d_body_get_inertia(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->inertia : 0.0f;
}
ek_phys2d_mass_data_t ek_phys2d_body_get_mass_data(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b) return (ek_phys2d_mass_data_t){ 0 };
  const ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim_const(w, b);
  return (ek_phys2d_mass_data_t){ b->mass, sim->local_center, b->inertia };
}
// Box2D's b2Body_SetMassData: the centre moves (and the linear velocity with it), extents are measured from the
// new centre, and cached manifolds are no longer valid.
void ek_phys2d_body_set_mass_data(ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_phys2d_mass_data_t md) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;
  b->mass = md.mass > 0.0f ? md.mass : 0.0f;
  b->inertia = md.inertia > 0.0f ? md.inertia : 0.0f;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  sim->local_center = md.center;
  ek_vec2_t old_center = sim->center;
  sim->center = ek_phys2d_xform_point(sim->transform, md.center);
  sim->center0 = sim->center;
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  if (st) {
    ek_vec2_t delta = ek_phys2d_cross_sv(st->angular_velocity, ek_vec2_sub(sim->center, old_center));
    st->linear_velocity = ek_vec2_add(st->linear_velocity, delta);
  }
  sim->inv_mass = b->mass > 0.0f ? 1.0f / b->mass : 0.0f;
  sim->inv_inertia = (b->inertia > 0.0f && !(b->flags & EK_PHYS2D_BODY_FIXED_ROTATION)) ? 1.0f / b->inertia : 0.0f;

  sim->min_extent = EK_PHYS2D_HUGE(w->length_units_per_meter);
  sim->max_extent = 0.0f;
  for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
    f32 lo, hi;
    ek_phys2d_shape_compute_extent(&w->shapes[sid], md.center, &lo, &hi);
    sim->min_extent = ek_phys_minf(sim->min_extent, lo);
    sim->max_extent = ek_phys_maxf(sim->max_extent, hi);
  }
  for (s32 key = b->head_contact_key; key != EK_PHYS2D_NULL_INDEX;) {
    ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    key = c->edges[key & 1].next_key;
    ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim(w, c);
    if (cs) cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_REL_TRANSFORM_VALID;
  }
  b->flags &= ~(u32)EK_PHYS2D_BODY_DIRTY_MASS;
}
void ek_phys2d_body_update_mass(ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b && !w->locked) ek_phys2d_update_body_mass(w, b);
}
void ek_phys2d_body_set_linear_damping(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 damp) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b) ek_phys2d_get_body_sim(w, b)->linear_damping = damp;
}
void ek_phys2d_body_set_angular_damping(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 damp) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b) ek_phys2d_get_body_sim(w, b)->angular_damping = damp;
}
void ek_phys2d_body_set_gravity_scale(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 scale) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b) ek_phys2d_get_body_sim(w, b)->gravity_scale = scale;
}
void ek_phys2d_body_set_bullet(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool is_bullet) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b) return;
  if (is_bullet) b->flags |= EK_PHYS2D_BODY_IS_BULLET;
  else b->flags &= ~(u32)EK_PHYS2D_BODY_IS_BULLET;
  ek_phys2d_get_body_sim(w, b)->flags = b->flags;
}
void ek_phys2d_body_set_fixed_rotation(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool fixed) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked || ((b->flags & EK_PHYS2D_BODY_FIXED_ROTATION) != 0) == fixed) return;
  if (fixed) b->flags |= EK_PHYS2D_BODY_FIXED_ROTATION;
  else b->flags &= ~(u32)EK_PHYS2D_BODY_FIXED_ROTATION;
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  sim->flags = b->flags;
  sim->inv_inertia = (b->inertia > 0.0f && !fixed) ? 1.0f / b->inertia : 0.0f; // Box2D: no type check
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  if (st) {
    st->flags = b->flags;
    if (fixed) st->angular_velocity = 0.0f;
  }
}
bool ek_phys2d_body_is_awake(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && b->set_index == EK_PHYS2D_SET_AWAKE;
}
void ek_phys2d_body_set_awake(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool awake) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked || b->type != EK_PHYS_DYNAMIC || b->set_index == EK_PHYS2D_SET_DISABLED) return;
  if (awake) {
    ek_phys2d_wake_body(w, b);
  } else if (b->set_index == EK_PHYS2D_SET_AWAKE && b->island_id != EK_PHYS2D_NULL_INDEX) {
    // Box2D: put the body's island to sleep now, splitting it first if it has a pending split (expensive).
    if (w->islands[b->island_id].constraint_remove_count > 0u) {
      ek_temp_t t = ek_scratch_begin(NULL);
      ek_phys2d_island_split(w, b->island_id, t.arena);
      ek_temp_end(t);
    }
    ek_phys2d_try_sleep_island(w, b->island_id);
  }
}

void ek_phys2d_body_enable_sleep(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool enable) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;
  if (enable) b->flags |= EK_PHYS2D_BODY_ENABLE_SLEEP;
  else {
    b->flags &= ~(u32)EK_PHYS2D_BODY_ENABLE_SLEEP;
    if (b->type == EK_PHYS_DYNAMIC) ek_phys2d_wake_body(w, b);
  }
  ek_phys2d_sync_body_flags(w, b);
}
// Box2D's b2Body_Disable and b2Body_Enable: a disabled body leaves its island, and its joints go to the disabled set.
void ek_phys2d_body_enable(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool enable) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;
  bool currently_enabled = (b->set_index != EK_PHYS2D_SET_DISABLED);
  if (enable == currently_enabled) return;

  if (!enable) {
    ek_phys2d_destroy_body_contacts(w, b);
    s32 set_idx = b->set_index;
    s32 key = b->head_joint_key;
    while (key != EK_PHYS2D_NULL_INDEX) {
      ek_phys2d_joint_t *j = &w->joints[key >> 1];
      key = j->edges[key & 1].next_key;
      if (j->set_index == EK_PHYS2D_SET_DISABLED) continue;
      ek_phys2d_island_unlink_joint(w, j);
      ek_phys2d_transfer_joint(w, EK_PHYS2D_SET_DISABLED, j);
    }
    s32 sid = b->head_shape_id;
    while (sid != EK_PHYS2D_NULL_INDEX) {
      if (w->shapes[sid].proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_bp_destroy_proxy(w, &w->shapes[sid]);
      sid = w->shapes[sid].next_shape_id;
    }
    ek_phys2d_island_remove_body(w, b);
    ek_phys2d_transfer_body(w, EK_PHYS2D_SET_DISABLED, set_idx, b);
    if (set_idx >= EK_PHYS2D_SET_FIRST_SLEEPING && w->solver_sets[set_idx].body_sims.count == 0u) {
      ek_phys2d_free_solver_set(w, set_idx);
    }
    return;
  }

  s32 target = b->type == EK_PHYS_STATIC ? EK_PHYS2D_SET_STATIC : EK_PHYS2D_SET_AWAKE;
  ek_phys2d_transfer_body(w, target, EK_PHYS2D_SET_DISABLED, b);
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, b)->transform;
  s32 sid = b->head_shape_id;
  while (sid != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_bp_create_proxy(w, &w->shapes[sid], b->type, xf, true);
    sid = w->shapes[sid].next_shape_id;
  }
  if (target != EK_PHYS2D_SET_STATIC) ek_phys2d_island_create_for_body(w, target, b);

  // Joints whose other body is enabled come back; a sleeping other body wakes when the joint links.
  s32 key = b->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_joint_t *j = &w->joints[key >> 1];
    key = j->edges[key & 1].next_key;
    ek_phys2d_body_t *ba = &w->bodies[j->edges[0].body_id];
    ek_phys2d_body_t *bb = &w->bodies[j->edges[1].body_id];
    if (ba->set_index == EK_PHYS2D_SET_DISABLED || bb->set_index == EK_PHYS2D_SET_DISABLED) continue;
    s32 jset;
    if (ba->type != EK_PHYS_DYNAMIC && bb->type != EK_PHYS_DYNAMIC) jset = EK_PHYS2D_SET_STATIC;
    else if (ba->set_index == EK_PHYS2D_SET_STATIC) jset = bb->set_index;
    else jset = ba->set_index;
    ek_phys2d_transfer_joint(w, jset, j);
    if (jset != EK_PHYS2D_SET_STATIC) ek_phys2d_island_link_joint(w, j);
  }
}
bool ek_phys2d_body_is_enabled(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && b->set_index != EK_PHYS2D_SET_DISABLED;
}
void ek_phys2d_body_set_user_data(ek_phys2d_world_t *w, ek_phys2d_body_h h, void *ud) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b) b->user_data = ud;
}
void *ek_phys2d_body_get_user_data(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->user_data : NULL;
}
const c8 *ek_phys2d_body_get_name(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->name : "";
}
u32 ek_phys2d_body_get_shape_count(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? (u32)b->shape_count : 0u;
}
u32 ek_phys2d_body_get_shapes(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_phys2d_shape_h *out_shapes, u32 capacity) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b || !out_shapes || capacity == 0u) return 0u;
  u32 n = 0u;
  s32 sid = b->head_shape_id;
  while (sid != EK_PHYS2D_NULL_INDEX && n < capacity) {
    out_shapes[n++] = w->shapes[sid].handle;
    sid = w->shapes[sid].next_shape_id;
  }
  return n;
}
ek_vec2_t ek_phys2d_body_world_point(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t lp) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_xform_point(ek_phys2d_get_body_sim_const(w, b)->transform, lp) : lp;
}
ek_vec2_t ek_phys2d_body_local_point(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t wp) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_inv_xform_point(ek_phys2d_get_body_sim_const(w, b)->transform, wp) : wp;
}
ek_phys2d_aabb_t ek_phys2d_body_compute_aabb(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b || b->head_shape_id == EK_PHYS2D_NULL_INDEX) {
    ek_vec2_t p = b ? ek_phys2d_get_body_sim_const(w, b)->transform.p : (ek_vec2_t){ 0.0f, 0.0f };
    return (ek_phys2d_aabb_t){ p, p };
  }
  s32 sid = b->head_shape_id;
  ek_phys2d_aabb_t aabb = w->shapes[sid].aabb;
  sid = w->shapes[sid].next_shape_id;
  while (sid != EK_PHYS2D_NULL_INDEX) {
    aabb = ek_phys2d_aabb_union(aabb, w->shapes[sid].aabb);
    sid = w->shapes[sid].next_shape_id;
  }
  return aabb;
}

// Box2D's body getters and toggles (body.c), in its order.
ek_vec2_t ek_phys2d_body_get_local_point_velocity(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t local_point) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  const ek_phys2d_body_state_t *st = b ? ek_phys2d_get_body_state_const(w, b) : NULL;
  if (!st) return (ek_vec2_t){ 0.0f, 0.0f };
  const ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim_const(w, b);
  ek_vec2_t r = ek_phys2d_rot_vec(sim->transform.q, ek_vec2_sub(local_point, sim->local_center));
  return ek_vec2_add(st->linear_velocity, ek_phys2d_cross_sv(st->angular_velocity, r));
}
ek_vec2_t ek_phys2d_body_get_world_point_velocity(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t world_point) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  const ek_phys2d_body_state_t *st = b ? ek_phys2d_get_body_state_const(w, b) : NULL;
  if (!st) return (ek_vec2_t){ 0.0f, 0.0f };
  const ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim_const(w, b);
  ek_vec2_t r = ek_vec2_sub(world_point, sim->center);
  return ek_vec2_add(st->linear_velocity, ek_phys2d_cross_sv(st->angular_velocity, r));
}
ek_vec2_t ek_phys2d_body_local_vector(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t world_vector) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_inv_rot_vec(ek_phys2d_get_body_sim_const(w, b)->transform.q, world_vector) : world_vector;
}
ek_vec2_t ek_phys2d_body_world_vector(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_vec2_t local_vector) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_rot_vec(ek_phys2d_get_body_sim_const(w, b)->transform.q, local_vector) : local_vector;
}
// Wakes every body this one has a contact with (touching or not).
void ek_phys2d_body_wake_touching(ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;
  s32 key = b->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    s32 body_a = w->shapes[c->shape_id_a].body_id;
    s32 body_b = w->shapes[c->shape_id_b].body_id;
    ek_phys2d_wake_body(w, &w->bodies[body_a == b->id ? body_b : body_a]);
    key = c->edges[key & 1].next_key;
  }
}
f32 ek_phys2d_body_get_linear_damping(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->linear_damping : 0.0f;
}
f32 ek_phys2d_body_get_angular_damping(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->angular_damping : 0.0f;
}
f32 ek_phys2d_body_get_gravity_scale(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->gravity_scale : 0.0f;
}
bool ek_phys2d_body_is_sleep_enabled(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && (b->flags & EK_PHYS2D_BODY_ENABLE_SLEEP);
}
void ek_phys2d_body_set_sleep_threshold(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 threshold) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b && !w->locked && threshold >= 0.0f) b->sleep_threshold = threshold;
}
f32 ek_phys2d_body_get_sleep_threshold(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->sleep_threshold : 0.0f;
}
void ek_phys2d_body_set_safety_factor(ek_phys2d_world_t *w, ek_phys2d_body_h h, f32 factor) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (b && !w->locked && factor >= 0.0f) b->safety_factor = factor;
}
f32 ek_phys2d_body_get_safety_factor(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? b->safety_factor : 0.0f;
}
bool ek_phys2d_body_is_fixed_rotation(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && (b->flags & EK_PHYS2D_BODY_FIXED_ROTATION);
}
bool ek_phys2d_body_is_bullet(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && (b->flags & EK_PHYS2D_BODY_IS_BULLET);
}
void ek_phys2d_body_enable_contact_recycling(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool enable) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b || w->locked) return;
  u32 flag = enable ? (u32)EK_PHYS2D_BODY_ENABLE_RECYCLING : 0u;
  if ((b->flags & EK_PHYS2D_BODY_ENABLE_RECYCLING) == flag) return;
  b->flags = (b->flags & ~(u32)EK_PHYS2D_BODY_ENABLE_RECYCLING) | flag;
  ek_phys2d_sync_body_flags(w, b);
}
bool ek_phys2d_body_is_contact_recycling_enabled(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && (b->flags & EK_PHYS2D_BODY_ENABLE_RECYCLING);
}
// Sets the flag on every shape of the body (Box2D leaves recycled contacts as they are here).
void ek_phys2d_body_enable_contact_events(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool enable) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b) return;
  for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
    w->shapes[sid].enable_contact_events = enable;
  }
}
void ek_phys2d_body_enable_hit_events(ek_phys2d_world_t *w, ek_phys2d_body_h h, bool enable) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b) return;
  for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
    w->shapes[sid].enable_hit_events = enable;
  }
}
void ek_phys2d_body_set_name(ek_phys2d_world_t *w, ek_phys2d_body_h h, const c8 *name) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, h);
  if (!b) return;
  EK_MEM_ZERO(b->name, sizeof(b->name));
  for (u32 i = 0u; name && name[i] != 0 && i + 1u < EK_PHYS2D_BODY_NAME_LEN; i++) b->name[i] = name[i];
}
u32 ek_phys2d_body_get_joint_count(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? (u32)b->joint_count : 0u;
}
u32 ek_phys2d_body_get_joints(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_phys2d_joint_h *out_joints, u32 capacity) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b || !out_joints) return 0u;
  u32 n = 0u;
  s32 key = b->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX && n < capacity) {
    const ek_phys2d_joint_t *j = &w->joints[key >> 1];
    out_joints[n++] = j->handle;
    key = j->edges[key & 1].next_key;
  }
  return n;
}
u32 ek_phys2d_body_get_contact_capacity(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b && !w->locked ? (u32)b->contact_count : 0u;
}
u32 ek_phys2d_body_get_contact_data(const ek_phys2d_world_t *w, ek_phys2d_body_h h, ek_phys2d_contact_data_t *out_data, u32 capacity) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b || !out_data || w->locked) return 0u;
  s32 key = b->head_contact_key;
  u32 n = 0u;
  while (key != EK_PHYS2D_NULL_INDEX && n < capacity) {
    const ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    key = c->edges[key & 1].next_key;
    if (!(c->flags & EK_PHYS2D_CONTACT_TOUCHING)) continue;
    const ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim_const(w, c);
    if (!cs) continue;
    out_data[n++] = (ek_phys2d_contact_data_t){
      .contact = c->handle,
      .shape_a = w->shapes[c->shape_id_a].handle,
      .shape_b = w->shapes[c->shape_id_b].handle,
      .manifold = cs->manifold,
    };
  }
  return n;
}
f32 ek_phys2d_body_get_min_extent(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->min_extent : 0.0f;
}
f32 ek_phys2d_body_get_max_extent(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  return b ? ek_phys2d_get_body_sim_const(w, b)->max_extent : 0.0f;
}
f32 ek_phys2d_body_get_max_extent_from_origin(const ek_phys2d_world_t *w, ek_phys2d_body_h h) {
  const ek_phys2d_body_t *b = ek_phys2d_body_resolve_const(w, h);
  if (!b) return 0.0f;
  const ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim_const(w, b);
  return sim->max_extent + ek_vec2_length(sim->local_center);
}

// ---------------------------------------------------------------------------
// Shape & Chain API

static ek_phys2d_shape_h ek_phys2d_shape_create_internal(ek_phys2d_world_t *w, ek_phys2d_body_h bh, const ek_phys2d_shape_desc_t *desc,
                                                 ek_phys2d_shape_type_t type, const void *geom) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, bh);
  if (!b || w->locked) return EK_PHYS2D_NULL_SHAPE;
  ek_phys2d_shape_desc_t d = desc ? *desc : (ek_phys2d_shape_desc_t){ 0 };

  u32 raw_h = ek_pool_alloc(&w->shape_pool);
  if (raw_h == 0u) return EK_PHYS2D_NULL_SHAPE;
  s32 sid = (s32)ek_handle_index(raw_h);

  ek_phys2d_shape_t *s = &w->shapes[sid];
  EK_MEM_ZERO(s, sizeof(*s));
  s->id = sid;
  s->handle = (ek_phys2d_shape_h){ raw_h };
  s->body_id = b->id;
  s->type = type;
  s->proxy_key = EK_PHYS2D_NULL_INDEX;
  s->sensor_index = EK_PHYS2D_NULL_INDEX;
  s->user_data = d.user_data;

  s->material = d.material;
  if (!d.zero_friction && d.material.friction == 0.0f) s->material.friction = 0.6f;
  s->density = d.zero_density ? 0.0f : (d.density > 0.0f ? d.density : 1.0f);
  // Zero bits mean Box2D's default bits; the group index is kept (group -1 alone: "never collide with my group")
  s->filter = d.filter;
  if (d.filter.category_bits == 0ull && d.filter.mask_bits == 0ull) {
    s->filter = ek_phys_filter_default();
    s->filter.group_index = d.filter.group_index;
  }
  s->enable_sensor_events = d.is_sensor ? true : d.enable_sensor_events;
  s->enable_contact_events = d.enable_contact_events;
  s->enable_hit_events = d.enable_hit_events;
  s->enable_pre_solve_events = d.enable_pre_solve_events;
  s->enable_custom_filtering = d.enable_custom_filtering;

  switch (type) {
    case EK_PHYS2D_SHAPE_CIRCLE:
      s->circle = *(const ek_phys2d_circle_t *)geom;
      s->local_centroid = s->circle.center;
      break;
    case EK_PHYS2D_SHAPE_CAPSULE:
      s->capsule = *(const ek_phys2d_capsule_t *)geom;
      s->local_centroid = (ek_vec2_t){ 0.5f * (s->capsule.center1.x + s->capsule.center2.x),
                                       0.5f * (s->capsule.center1.y + s->capsule.center2.y) };
      break;
    case EK_PHYS2D_SHAPE_SEGMENT:
      s->segment = *(const ek_phys2d_segment_t *)geom;
      s->local_centroid = (ek_vec2_t){ 0.5f * (s->segment.point1.x + s->segment.point2.x),
                                       0.5f * (s->segment.point1.y + s->segment.point2.y) };
      break;
    case EK_PHYS2D_SHAPE_POLYGON:
      s->polygon = *(const ek_phys2d_polygon_t *)geom;
      s->local_centroid = s->polygon.centroid;
      break;
    case EK_PHYS2D_SHAPE_CHAIN_SEGMENT:
      s->chain_segment = *(const ek_phys2d_chain_segment_t *)geom;
      s->local_centroid = (ek_vec2_t){ 0.5f * (s->chain_segment.segment.point1.x + s->chain_segment.segment.point2.x),
                                       0.5f * (s->chain_segment.segment.point1.y + s->chain_segment.segment.point2.y) };
      break;
    default: break;
  }

  // Link into body's shape list
  s->next_shape_id = b->head_shape_id;
  b->head_shape_id = sid;
  b->shape_count++;

  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, b)->transform;
  s->aabb_margin = ek_phys2d_shape_compute_margin(s, w->max_aabb_margin);

  if (d.is_sensor) {
    ek_phys2d_sensor_create(w, s);
  }

  if (b->set_index != EK_PHYS2D_SET_DISABLED) {
    bool mark = !d.skip_contact_creation;
    ek_phys2d_bp_create_proxy(w, s, b->type, xf, mark);
  } else {
    s->aabb = ek_phys2d_shape_compute_fat_aabb(s, xf, w->speculative_distance);
  }

  if (!d.defer_body_mass) {
    ek_phys2d_update_body_mass(w, b);
  }

  return s->handle;
}

ek_phys2d_shape_h ek_phys2d_shape_create_circle(ek_phys2d_world_t *w, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_circle_t *circle) {
  return circle ? ek_phys2d_shape_create_internal(w, body, desc, EK_PHYS2D_SHAPE_CIRCLE, circle) : EK_PHYS2D_NULL_SHAPE;
}
ek_phys2d_shape_h ek_phys2d_shape_create_capsule(ek_phys2d_world_t *w, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_capsule_t *capsule) {
  return capsule ? ek_phys2d_shape_create_internal(w, body, desc, EK_PHYS2D_SHAPE_CAPSULE, capsule) : EK_PHYS2D_NULL_SHAPE;
}
ek_phys2d_shape_h ek_phys2d_shape_create_segment(ek_phys2d_world_t *w, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_segment_t *segment) {
  return segment ? ek_phys2d_shape_create_internal(w, body, desc, EK_PHYS2D_SHAPE_SEGMENT, segment) : EK_PHYS2D_NULL_SHAPE;
}
ek_phys2d_shape_h ek_phys2d_shape_create_polygon(ek_phys2d_world_t *w, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc, const ek_phys2d_polygon_t *polygon) {
  return (polygon && polygon->count >= 3u) ? ek_phys2d_shape_create_internal(w, body, desc, EK_PHYS2D_SHAPE_POLYGON, polygon) : EK_PHYS2D_NULL_SHAPE;
}

// Box2D's b2FixGhostVertices: a ghost on top of its segment end is moved one unit out along the normal.
static void ek_phys2d_fix_ghost_vertices(ek_phys2d_chain_segment_t *cs, f32 linear_slop) {
  ek_vec2_t p1 = cs->segment.point1, p2 = cs->segment.point2;
  f32 tol_sq = linear_slop * linear_slop;
  if (ek_phys2d_dist_sq(cs->ghost1, p1) <= tol_sq) {
    ek_vec2_t normal = ek_phys2d_right_perp(ek_phys2d_normalize(ek_vec2_sub(p2, p1)));
    cs->ghost1 = ek_vec2_sub(p1, normal);
  }
  if (ek_phys2d_dist_sq(cs->ghost2, p2) <= tol_sq) {
    ek_vec2_t normal = ek_phys2d_right_perp(ek_phys2d_normalize(ek_vec2_sub(p2, p1)));
    cs->ghost2 = ek_vec2_sub(p2, normal);
  }
}
// A chain segment without a chain: one-sided, smooth against its ghosts (Box2D's b2CreateChainSegmentShape).
ek_phys2d_shape_h ek_phys2d_shape_create_chain_segment(ek_phys2d_world_t *w, ek_phys2d_body_h body, const ek_phys2d_shape_desc_t *desc,
                                               const ek_phys2d_chain_segment_t *chain_segment) {
  if (!chain_segment) return EK_PHYS2D_NULL_SHAPE;
  if (ek_phys2d_dist_sq(chain_segment->segment.point1, chain_segment->segment.point2) <= w->linear_slop * w->linear_slop) return EK_PHYS2D_NULL_SHAPE;
  ek_phys2d_chain_segment_t local = *chain_segment;
  local.chain_id = EK_PHYS2D_NULL_INDEX;
  ek_phys2d_fix_ghost_vertices(&local, w->linear_slop);
  return ek_phys2d_shape_create_internal(w, body, desc, EK_PHYS2D_SHAPE_CHAIN_SEGMENT, &local);
}

void ek_phys2d_shape_destroy(ek_phys2d_world_t *w, ek_phys2d_shape_h h, bool update_body_mass) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  ek_phys2d_body_t *b = &w->bodies[s->body_id];

  ek_phys2d_destroy_shape_contacts(w, s);
  if (s->sensor_index != EK_PHYS2D_NULL_INDEX) ek_phys2d_sensor_destroy(w, s);
  if (s->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_bp_destroy_proxy(w, s);

  // Unlink from body's shape list
  s32 *ptr = &b->head_shape_id;
  while (*ptr != EK_PHYS2D_NULL_INDEX) {
    if (*ptr == s->id) { *ptr = s->next_shape_id; break; }
    ptr = &w->shapes[*ptr].next_shape_id;
  }
  b->shape_count--;

  s->body_id = EK_PHYS2D_NULL_INDEX;
  s->handle = EK_PHYS2D_NULL_SHAPE;
  ek_pool_free(&w->shape_pool, h.v);

  if (update_body_mass) {
    ek_phys2d_update_body_mass(w, b);
  }
}

bool ek_phys2d_shape_valid(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) { return w && ek_pool_alive(&w->shape_pool, h.v); }
ek_phys2d_shape_type_t ek_phys2d_shape_get_type(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->type : EK_PHYS2D_SHAPE_CIRCLE;
}
ek_phys2d_body_h ek_phys2d_shape_get_body(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? w->bodies[s->body_id].handle : EK_PHYS2D_NULL_BODY;
}
bool ek_phys2d_shape_is_sensor(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s && s->sensor_index != EK_PHYS2D_NULL_INDEX;
}
void ek_phys2d_shape_set_density(ek_phys2d_world_t *w, ek_phys2d_shape_h h, f32 density, bool update_body_mass) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  s->density = ek_phys_maxf(0.0f, density);
  if (update_body_mass) ek_phys2d_update_body_mass(w, &w->bodies[s->body_id]);
}
f32 ek_phys2d_shape_get_density(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->density : 0.0f;
}
// A recycled contact keeps last step's friction, restitution and flags: after a change, collide it again.
static void ek_phys2d_invalidate_contact_recycling(ek_phys2d_world_t *w, const ek_phys2d_shape_t *s) {
  const ek_phys2d_body_t *b = &w->bodies[s->body_id];
  for (s32 key = b->head_contact_key; key != EK_PHYS2D_NULL_INDEX;) {
    ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    key = c->edges[key & 1].next_key;
    if (c->shape_id_a != s->id && c->shape_id_b != s->id) continue;
    ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim(w, c);
    if (cs) cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_REL_TRANSFORM_VALID;
  }
}
void ek_phys2d_shape_set_friction(ek_phys2d_world_t *w, ek_phys2d_shape_h h, f32 friction) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked || friction < 0.0f) return;
  s->material.friction = friction;
  ek_phys2d_invalidate_contact_recycling(w, s);
}
f32 ek_phys2d_shape_get_friction(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->material.friction : 0.0f;
}
void ek_phys2d_shape_set_restitution(ek_phys2d_world_t *w, ek_phys2d_shape_h h, f32 restitution) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked || restitution < 0.0f) return;
  s->material.restitution = restitution;
  ek_phys2d_invalidate_contact_recycling(w, s);
}
f32 ek_phys2d_shape_get_restitution(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->material.restitution : 0.0f;
}
void ek_phys2d_shape_set_user_material(ek_phys2d_world_t *w, ek_phys2d_shape_h h, u32 user_material_id) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  s->material.user_material_id = user_material_id;
  ek_phys2d_invalidate_contact_recycling(w, s);
}
u32 ek_phys2d_shape_get_user_material(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->material.user_material_id : 0u;
}
void ek_phys2d_shape_set_material(ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys_material_t *mat) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || !mat || w->locked) return;
  s->material = *mat;
  ek_phys2d_invalidate_contact_recycling(w, s);
}
ek_phys_material_t ek_phys2d_shape_get_material(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->material : ek_phys_material_default();
}
static void ek_phys2d_shape_reset_proxy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s, bool destroy_proxy);
void ek_phys2d_shape_set_filter(ek_phys2d_world_t *w, ek_phys2d_shape_h h, ek_phys_filter_t filter) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  if (filter.category_bits == s->filter.category_bits && filter.mask_bits == s->filter.mask_bits &&
      filter.group_index == s->filter.group_index)
    return;
  // The category bits sort the tree: changing them makes the proxy again. Sensors see the change next step.
  bool destroy_proxy = filter.category_bits != s->filter.category_bits;
  s->filter = filter;
  ek_phys2d_shape_reset_proxy(w, s, destroy_proxy);
}
ek_phys_filter_t ek_phys2d_shape_get_filter(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->filter : ek_phys_filter_default();
}

ek_phys2d_circle_t ek_phys2d_shape_get_circle(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return (s && s->type == EK_PHYS2D_SHAPE_CIRCLE) ? s->circle : (ek_phys2d_circle_t){ 0 };
}
ek_phys2d_capsule_t ek_phys2d_shape_get_capsule(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return (s && s->type == EK_PHYS2D_SHAPE_CAPSULE) ? s->capsule : (ek_phys2d_capsule_t){ 0 };
}
ek_phys2d_segment_t ek_phys2d_shape_get_segment(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return (s && s->type == EK_PHYS2D_SHAPE_SEGMENT) ? s->segment : (ek_phys2d_segment_t){ 0 };
}
ek_phys2d_polygon_t ek_phys2d_shape_get_polygon(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return (s && s->type == EK_PHYS2D_SHAPE_POLYGON) ? s->polygon : (ek_phys2d_polygon_t){ 0 };
}
ek_phys2d_chain_segment_t ek_phys2d_shape_get_chain_segment(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return (s && s->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) ? s->chain_segment : (ek_phys2d_chain_segment_t){ 0 };
}

// Box2D's b2ResetProxy: the shape's contacts go (waking what touched), its boxes are recomputed, and its proxy is
// moved, or made again when its place in the tree changes (category bits, geometry).
static void ek_phys2d_shape_reset_proxy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s, bool destroy_proxy) {
  ek_phys2d_body_t *b = &w->bodies[s->body_id];
  ek_phys2d_destroy_shape_contacts(w, s);
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, b)->transform;
  if (s->proxy_key != EK_PHYS2D_NULL_INDEX && destroy_proxy) {
    ek_phys_body_type_t type = EK_PHYS2D_PROXY_TYPE(s->proxy_key);
    ek_phys2d_bp_destroy_proxy(w, s);
    ek_phys2d_bp_create_proxy(w, s, type, xf, true);
    return;
  }
  ek_phys_body_type_t type = s->proxy_key != EK_PHYS2D_NULL_INDEX ? EK_PHYS2D_PROXY_TYPE(s->proxy_key) : b->type;
  f32 spec = w->speculative_distance;
  s->aabb = ek_phys2d_shape_compute_fat_aabb(s, xf, spec);
  f32 m = type == EK_PHYS_STATIC ? spec : s->aabb_margin;
  w->fat_aabbs[s->id] = (ek_phys2d_aabb_t){ { s->aabb.lower.x - m, s->aabb.lower.y - m }, { s->aabb.upper.x + m, s->aabb.upper.y + m } };
  if (s->proxy_key != EK_PHYS2D_NULL_INDEX)
    ek_phys2d_tree_move_proxy_internal(w->trees[type], EK_PHYS2D_PROXY_ID(s->proxy_key), w->fat_aabbs[s->id], true);
}

void ek_phys2d_shape_set_circle(ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys2d_circle_t *circle) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || !circle || w->locked || s->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) return;
  s->type = EK_PHYS2D_SHAPE_CIRCLE;
  s->circle = *circle;
  s->local_centroid = circle->center;
  s->aabb_margin = ek_phys2d_shape_compute_margin(s, w->max_aabb_margin);
  ek_phys2d_shape_reset_proxy(w, s, true);
}
void ek_phys2d_shape_set_capsule(ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys2d_capsule_t *capsule) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || !capsule || w->locked || s->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) return;
  if (ek_phys2d_dist_sq(capsule->center1, capsule->center2) <= w->linear_slop * w->linear_slop) return;
  s->type = EK_PHYS2D_SHAPE_CAPSULE;
  s->capsule = *capsule;
  s->local_centroid = (ek_vec2_t){ 0.5f * (capsule->center1.x + capsule->center2.x),
                                   0.5f * (capsule->center1.y + capsule->center2.y) };
  s->aabb_margin = ek_phys2d_shape_compute_margin(s, w->max_aabb_margin);
  ek_phys2d_shape_reset_proxy(w, s, true);
}
void ek_phys2d_shape_set_segment(ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys2d_segment_t *segment) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || !segment || w->locked || s->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) return;
  if (ek_phys2d_dist_sq(segment->point1, segment->point2) <= w->linear_slop * w->linear_slop) return;
  s->type = EK_PHYS2D_SHAPE_SEGMENT;
  s->segment = *segment;
  s->local_centroid = (ek_vec2_t){ 0.5f * (segment->point1.x + segment->point2.x),
                                   0.5f * (segment->point1.y + segment->point2.y) };
  s->aabb_margin = ek_phys2d_shape_compute_margin(s, w->max_aabb_margin);
  ek_phys2d_shape_reset_proxy(w, s, true);
}
// Box2D's b2Shape_SetChainSegment: not for segments of a chain.
void ek_phys2d_shape_set_chain_segment(ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys2d_chain_segment_t *chain_segment) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || !chain_segment || w->locked) return;
  if (s->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT && s->chain_segment.chain_id != EK_PHYS2D_NULL_INDEX) return;
  if (ek_phys2d_dist_sq(chain_segment->segment.point1, chain_segment->segment.point2) <= w->linear_slop * w->linear_slop) return;
  s->chain_segment = *chain_segment;
  s->chain_segment.chain_id = EK_PHYS2D_NULL_INDEX;
  ek_phys2d_fix_ghost_vertices(&s->chain_segment, w->linear_slop);
  s->type = EK_PHYS2D_SHAPE_CHAIN_SEGMENT;
  s->local_centroid = (ek_vec2_t){ 0.5f * (s->chain_segment.segment.point1.x + s->chain_segment.segment.point2.x),
                                   0.5f * (s->chain_segment.segment.point1.y + s->chain_segment.segment.point2.y) };
  s->aabb_margin = ek_phys2d_shape_compute_margin(s, w->max_aabb_margin);
  ek_phys2d_shape_reset_proxy(w, s, true);
}
ek_phys2d_chain_h ek_phys2d_shape_get_parent_chain(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s || s->type != EK_PHYS2D_SHAPE_CHAIN_SEGMENT || s->chain_segment.chain_id == EK_PHYS2D_NULL_INDEX) return EK_PHYS2D_NULL_CHAIN;
  return w->chains[s->chain_segment.chain_id].handle;
}
void ek_phys2d_shape_set_polygon(ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys2d_polygon_t *polygon) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || !polygon || polygon->count < 3u || w->locked || s->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) return;
  s->type = EK_PHYS2D_SHAPE_POLYGON;
  s->polygon = *polygon;
  s->local_centroid = polygon->centroid;
  s->aabb_margin = ek_phys2d_shape_compute_margin(s, w->max_aabb_margin);
  ek_phys2d_shape_reset_proxy(w, s, true);
}

void ek_phys2d_shape_enable_sensor_events(ek_phys2d_world_t *w, ek_phys2d_shape_h h, bool enable) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (s && !w->locked) s->enable_sensor_events = enable;
}
void ek_phys2d_shape_enable_contact_events(ek_phys2d_world_t *w, ek_phys2d_shape_h h, bool enable) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  s->enable_contact_events = enable;
  ek_phys2d_body_t *b = &w->bodies[s->body_id];
  s32 key = b->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    key = c->edges[key & 1].next_key;
    if (c->shape_id_a == s->id || c->shape_id_b == s->id) {
      if (w->shapes[c->shape_id_a].enable_contact_events || w->shapes[c->shape_id_b].enable_contact_events) {
        c->flags |= EK_PHYS2D_CONTACT_ENABLE_EVENTS;
      } else {
        c->flags &= ~(u32)EK_PHYS2D_CONTACT_ENABLE_EVENTS;
      }
    }
  }
}
void ek_phys2d_shape_enable_hit_events(ek_phys2d_world_t *w, ek_phys2d_shape_h h, bool enable) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  s->enable_hit_events = enable;
  ek_phys2d_invalidate_contact_recycling(w, s); // the contact's hit flag is set when it collides
}
void ek_phys2d_shape_enable_pre_solve_events(ek_phys2d_world_t *w, ek_phys2d_shape_h h, bool enable) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s || w->locked) return;
  s->enable_pre_solve_events = enable;
  ek_phys2d_body_t *b = &w->bodies[s->body_id];
  s32 key = b->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    key = c->edges[key & 1].next_key;
    if (c->shape_id_a == s->id || c->shape_id_b == s->id) {
      bool any = w->shapes[c->shape_id_a].enable_pre_solve_events || w->shapes[c->shape_id_b].enable_pre_solve_events;
      ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim(w, c);
      if (cs) {
        if (any) {
          cs->sim_flags |= EK_PHYS2D_SIM_ENABLE_PRE_SOLVE;
          cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_RECYCLE;
        } else {
          cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_ENABLE_PRE_SOLVE;
          if (w->bodies[c->edges[0].body_id].flags & w->bodies[c->edges[1].body_id].flags & EK_PHYS2D_BODY_ENABLE_RECYCLING) {
            cs->sim_flags |= EK_PHYS2D_SIM_RECYCLE;
          }
        }
      }
    }
  }
}
bool ek_phys2d_shape_are_sensor_events_enabled(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->enable_sensor_events : false;
}
bool ek_phys2d_shape_are_contact_events_enabled(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->enable_contact_events : false;
}
bool ek_phys2d_shape_are_hit_events_enabled(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->enable_hit_events : false;
}
bool ek_phys2d_shape_are_pre_solve_events_enabled(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->enable_pre_solve_events : false;
}
ek_phys2d_aabb_t ek_phys2d_shape_get_aabb(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->aabb : (ek_phys2d_aabb_t){ 0 };
}
ek_phys2d_mass_data_t ek_phys2d_shape_compute_mass_data(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? ek_phys2d_shape_compute_mass(s) : (ek_phys2d_mass_data_t){ 0 };
}
u32 ek_phys2d_shape_get_contact_capacity(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s || w->locked || s->sensor_index != EK_PHYS2D_NULL_INDEX) return 0u;
  return (u32)w->bodies[s->body_id].contact_count;
}
u32 ek_phys2d_shape_get_contact_data(const ek_phys2d_world_t *w, ek_phys2d_shape_h h, ek_phys2d_contact_data_t *out_data, u32 capacity) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s || !out_data || w->locked || s->sensor_index != EK_PHYS2D_NULL_INDEX) return 0u;
  const ek_phys2d_body_t *b = &w->bodies[s->body_id];
  s32 key = b->head_contact_key;
  u32 n = 0u;
  while (key != EK_PHYS2D_NULL_INDEX && n < capacity) {
    const ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    key = c->edges[key & 1].next_key;
    if ((c->shape_id_a != s->id && c->shape_id_b != s->id) || !(c->flags & EK_PHYS2D_CONTACT_TOUCHING)) continue;
    const ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim_const(w, c);
    if (!cs) continue;
    out_data[n++] = (ek_phys2d_contact_data_t){
      .contact = c->handle,
      .shape_a = w->shapes[c->shape_id_a].handle,
      .shape_b = w->shapes[c->shape_id_b].handle,
      .manifold = cs->manifold,
    };
  }
  return n;
}
u32 ek_phys2d_shape_get_sensor_capacity(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s || w->locked || s->sensor_index == EK_PHYS2D_NULL_INDEX) return 0u;
  return w->sensors.data[s->sensor_index].overlaps2.count;
}
u32 ek_phys2d_shape_get_sensor_data(const ek_phys2d_world_t *w, ek_phys2d_shape_h h, ek_phys2d_shape_h *out_visitors, u32 capacity) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s || !out_visitors || w->locked || s->sensor_index == EK_PHYS2D_NULL_INDEX) return 0u;
  const ek_phys2d_sensor_t *sen = &w->sensors.data[s->sensor_index];
  u32 n = sen->overlaps2.count < capacity ? sen->overlaps2.count : capacity;
  for (u32 i = 0u; i < n; i++) out_visitors[i] = sen->overlaps2.data[i].handle;
  return n;
}
bool ek_phys2d_shape_test_point(const ek_phys2d_world_t *w, ek_phys2d_shape_h h, ek_vec2_t point) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s) return false;
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, &w->bodies[s->body_id])->transform;
  ek_vec2_t lp = ek_phys2d_inv_xform_point(xf, point);
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:  return ek_phys2d_point_in_circle(lp, &s->circle);
    case EK_PHYS2D_SHAPE_CAPSULE: return ek_phys2d_point_in_capsule(lp, &s->capsule);
    case EK_PHYS2D_SHAPE_POLYGON: return ek_phys2d_point_in_poly(lp, &s->polygon);
    default: return false;
  }
}
ek_phys2d_cast_output_t ek_phys2d_shape_ray_cast(const ek_phys2d_world_t *w, ek_phys2d_shape_h h, const ek_phys2d_ray_input_t *in) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s || !in) return (ek_phys2d_cast_output_t){ 0 };
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, &w->bodies[s->body_id])->transform;
  return ek_phys2d_shape_ray_cast_local(in, s, xf, w->linear_slop);
}
ek_vec2_t ek_phys2d_shape_closest_point(const ek_phys2d_world_t *w, ek_phys2d_shape_h h, ek_vec2_t target) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  if (!s) return target;
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, &w->bodies[s->body_id])->transform;
  ek_phys2d_distance_input_t din = {
    .proxy_a = ek_phys2d_shape_make_proxy(s),
    .proxy_b = ek_phys2d_make_proxy(&target, 1u, 0.0f),
    .xf_a = xf,
    .xf_b = EK_PHYS2D_TRANSFORM_IDENTITY,
    .use_radii = true,
  };
  ek_phys2d_simplex_cache_t cache = { 0 };
  return ek_phys2d_shape_distance(&din, &cache).point_a;
}
// Box2D's b2Shape_ApplyWind: air drag on circles (their diameter), capsules (with lift off their side) and the
// wind-facing edges of polygons (radius ignored), at the shape's velocity relative to the wind times `drag`.
void ek_phys2d_shape_apply_wind(ek_phys2d_world_t *w, ek_phys2d_shape_h h, ek_vec2_t wind, f32 drag, f32 lift, bool wake) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (!s) return;
  if (s->type != EK_PHYS2D_SHAPE_CIRCLE && s->type != EK_PHYS2D_SHAPE_CAPSULE && s->type != EK_PHYS2D_SHAPE_POLYGON) return;
  ek_phys2d_body_t *b = &w->bodies[s->body_id];
  if (b->type != EK_PHYS_DYNAMIC) return;
  if (b->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING && !wake) return;
  if (b->set_index != EK_PHYS2D_SET_AWAKE) ek_phys2d_wake_body(w, b);
  if (b->set_index != EK_PHYS2D_SET_AWAKE) return; // disabled

  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
  ek_phys2d_rot_t q = sim->transform.q;
  f32 l = w->length_units_per_meter;
  f32 air_density = 1.2250f / (l * l * l); // unit depth in 2D

  ek_vec2_t lever = ek_phys2d_rot_vec(q, ek_vec2_sub(s->local_centroid, sim->local_center));
  ek_vec2_t shape_velocity = ek_vec2_add(st->linear_velocity, ek_phys2d_cross_sv(st->angular_velocity, lever));
  ek_vec2_t relative_velocity = ek_phys2d_mul_sub(wind, drag, shape_velocity);
  f32 speed;
  ek_vec2_t direction = ek_phys2d_get_length_and_normalize(&speed, relative_velocity);
  ek_vec2_t force = { 0.0f, 0.0f };
  f32 torque = 0.0f;

  if (s->type == EK_PHYS2D_SHAPE_CIRCLE) {
    f32 projected_area = 2.0f * s->circle.radius;
    f32 m = 0.5f * air_density * projected_area * speed * speed;
    force = (ek_vec2_t){ m * direction.x, m * direction.y };
    torque = ek_phys2d_cross(lever, force);
  } else if (s->type == EK_PHYS2D_SHAPE_CAPSULE) {
    ek_vec2_t d = ek_phys2d_rot_vec(q, ek_vec2_sub(s->capsule.center2, s->capsule.center1));
    f32 radius = s->capsule.radius;
    f32 projected_area = 2.0f * radius + ek_absf(ek_phys2d_cross(d, direction));
    ek_vec2_t normal = ek_phys2d_left_perp(ek_phys2d_normalize(d)); // the side facing the wind
    if (ek_vec2_dot(normal, direction) > 0.0f) normal = (ek_vec2_t){ -normal.x, -normal.y };
    ek_vec2_t lift_direction = ek_phys2d_cross_sv(ek_phys2d_cross(normal, direction), direction);
    f32 m = 0.5f * air_density * projected_area * speed * speed;
    ek_vec2_t dl = ek_phys2d_mul_add(direction, lift, lift_direction);
    force = (ek_vec2_t){ m * dl.x, m * dl.y };
    torque = ek_phys2d_cross(ek_phys2d_mul_add(lever, radius, normal), force);
  } else {
    u32 count = s->polygon.count;
    const ek_vec2_t *vertices = s->polygon.vertices;
    ek_vec2_t v1 = vertices[count - 1u];
    for (u32 i = 0u; i < count; ++i) {
      ek_vec2_t v2 = vertices[i];
      ek_vec2_t d = ek_vec2_sub(v2, v1);
      ek_vec2_t edge_center = ek_phys2d_lerp(v1, v2, 0.5f);
      v1 = v2;
      d = ek_phys2d_rot_vec(q, d);
      f32 projected_area = ek_phys2d_cross(d, direction);
      if (projected_area <= 0.0f) continue; // facing away
      ek_vec2_t normal = ek_phys2d_right_perp(ek_phys2d_normalize(d));
      ek_vec2_t lift_direction = ek_phys2d_cross_sv(ek_phys2d_cross(normal, direction), direction);
      f32 m = 0.5f * air_density * projected_area * speed * speed;
      ek_vec2_t dl = ek_phys2d_mul_add(direction, lift, lift_direction);
      ek_vec2_t f = { m * dl.x, m * dl.y };
      ek_vec2_t edge_lever = ek_phys2d_rot_vec(q, ek_vec2_sub(edge_center, sim->local_center));
      force = ek_vec2_add(force, f);
      torque += ek_phys2d_cross(edge_lever, f);
    }
  }
  sim->force = ek_vec2_add(sim->force, force);
  sim->torque += torque;
}
void ek_phys2d_shape_set_user_data(ek_phys2d_world_t *w, ek_phys2d_shape_h h, void *user_data) {
  ek_phys2d_shape_t *s = ek_phys2d_shape_resolve(w, h);
  if (s) s->user_data = user_data;
}
void *ek_phys2d_shape_get_user_data(const ek_phys2d_world_t *w, ek_phys2d_shape_h h) {
  const ek_phys2d_shape_t *s = ek_phys2d_shape_resolve_const(w, h);
  return s ? s->user_data : NULL;
}

bool ek_phys2d_contact_valid(const ek_phys2d_world_t *w, ek_phys2d_contact_h h) {
  if (!w || !ek_pool_alive(&w->contact_pool, h.v)) return false;
  const ek_phys2d_contact_t *c = &w->contacts[ek_handle_index(h.v)];
  return c->set_index != EK_PHYS2D_NULL_INDEX;
}
ek_phys2d_contact_data_t ek_phys2d_contact_get_data(const ek_phys2d_world_t *w, ek_phys2d_contact_h h) {
  if (!ek_phys2d_contact_valid(w, h) || w->locked) return (ek_phys2d_contact_data_t){ 0 };
  const ek_phys2d_contact_t *c = &w->contacts[ek_handle_index(h.v)];
  const ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim_const(w, c);
  return (ek_phys2d_contact_data_t){
    .contact = c->handle,
    .shape_a = w->shapes[c->shape_id_a].handle,
    .shape_b = w->shapes[c->shape_id_b].handle,
    .manifold = cs ? cs->manifold : (ek_phys2d_manifold_t){ 0 },
  };
}

// Chains
ek_phys2d_chain_h ek_phys2d_chain_create(ek_phys2d_world_t *w, ek_phys2d_body_h bh, const ek_phys2d_chain_desc_t *desc) {
  ek_phys2d_body_t *b = ek_phys2d_body_resolve(w, bh);
  if (!b || !desc || !desc->points || w->locked) return EK_PHYS2D_NULL_CHAIN;
  u32 min_pts = desc->is_loop ? 3u : (desc->has_ghosts ? 2u : 4u);
  if (desc->count < min_pts) return EK_PHYS2D_NULL_CHAIN;

  u32 raw_h = ek_pool_alloc(&w->chain_pool);
  if (raw_h == 0u) return EK_PHYS2D_NULL_CHAIN;
  s32 cid = (s32)ek_handle_index(raw_h);

  u32 n = desc->count;
  u32 seg_count = desc->is_loop ? n : (desc->has_ghosts ? (n - 1u) : (n - 3u));
  ek_phys2d_chain_t *ch = &w->chains[cid];
  EK_MEM_ZERO(ch, sizeof(*ch));
  ch->id = cid;
  ch->handle = (ek_phys2d_chain_h){ raw_h };
  ch->body_id = b->id;
  ch->next_chain_id = b->head_chain_id;
  b->head_chain_id = cid;
  EK_PHYS2D_BUCKET_RESERVE(&w->slab, ch->shape_indices, seg_count);
  ch->segment_count = seg_count;

  ek_phys2d_shape_desc_t sdesc = {
    .filter = desc->filter,
    .enable_sensor_events = desc->enable_sensor_events,
    .defer_body_mass = true,
    .zero_density = true,
    .user_data = desc->user_data,
  };

  for (u32 i = 0u; i < seg_count; i++) {
    ek_phys2d_chain_segment_t cs;
    cs.chain_id = cid;
    if (desc->is_loop) {
      u32 i0 = (i + n - 1u) % n;
      u32 i1 = i;
      u32 i2 = (i + 1u) % n;
      u32 i3 = (i + 2u) % n;
      cs.ghost1 = desc->points[i0];
      cs.segment.point1 = desc->points[i1];
      cs.segment.point2 = desc->points[i2];
      cs.ghost2 = desc->points[i3];
    } else if (desc->has_ghosts) {
      cs.ghost1 = (i == 0u) ? desc->ghost1 : desc->points[i - 1u];
      cs.segment.point1 = desc->points[i];
      cs.segment.point2 = desc->points[i + 1u];
      cs.ghost2 = (i == seg_count - 1u) ? desc->ghost2 : desc->points[i + 2u];
    } else {
      cs.ghost1 = desc->points[i];
      cs.segment.point1 = desc->points[i + 1u];
      cs.segment.point2 = desc->points[i + 2u];
      cs.ghost2 = desc->points[i + 3u];
    }
    if (desc->materials && desc->material_count > 0u) {
      sdesc.material = desc->materials[i < desc->material_count ? i : 0u];
      sdesc.zero_friction = (sdesc.material.friction == 0.0f);
    } else {
      sdesc.material = ek_phys_material_default();
      sdesc.zero_friction = false;
    }
    ek_phys2d_shape_h sh = ek_phys2d_shape_create_internal(w, bh, &sdesc, EK_PHYS2D_SHAPE_CHAIN_SEGMENT, &cs);
    s32 sid = ek_phys2d_shape_is_null(sh) ? EK_PHYS2D_NULL_INDEX : (s32)ek_handle_index(sh.v);
    EK_PHYS2D_BUCKET_PUSH(&w->slab, ch->shape_indices, sid);
  }

  return ch->handle;
}

u32 ek_phys2d_chain_get_segments(const ek_phys2d_world_t *w, ek_phys2d_chain_h h, ek_phys2d_shape_h *out_segments, u32 capacity) {
  const ek_phys2d_chain_t *ch = ek_phys2d_chain_resolve_const(w, h);
  if (!ch || !out_segments || w->locked) return 0u;
  u32 n = ch->shape_indices.count < capacity ? ch->shape_indices.count : capacity;
  for (u32 i = 0u; i < n; i++) out_segments[i] = w->shapes[ch->shape_indices.data[i]].handle;
  return n;
}
// Box2D sets chain materials without touching recycled contacts.
void ek_phys2d_chain_set_all_materials(ek_phys2d_world_t *w, ek_phys2d_chain_h h, const ek_phys_material_t *material) {
  ek_phys2d_chain_t *ch = ek_phys2d_chain_resolve(w, h);
  if (!ch || !material || w->locked) return;
  for (u32 i = 0u; i < ch->shape_indices.count; i++) w->shapes[ch->shape_indices.data[i]].material = *material;
}
void ek_phys2d_chain_set_material(ek_phys2d_world_t *w, ek_phys2d_chain_h h, const ek_phys_material_t *material, u32 segment_index) {
  ek_phys2d_chain_t *ch = ek_phys2d_chain_resolve(w, h);
  if (!ch || !material || w->locked || segment_index >= ch->shape_indices.count) return;
  w->shapes[ch->shape_indices.data[segment_index]].material = *material;
}
ek_phys_material_t ek_phys2d_chain_get_material(const ek_phys2d_world_t *w, ek_phys2d_chain_h h, u32 segment_index) {
  const ek_phys2d_chain_t *ch = ek_phys2d_chain_resolve_const(w, h);
  if (!ch || segment_index >= ch->shape_indices.count) return (ek_phys_material_t){ 0 };
  return w->shapes[ch->shape_indices.data[segment_index]].material;
}

void ek_phys2d_chain_destroy(ek_phys2d_world_t *w, ek_phys2d_chain_h h) {
  ek_phys2d_chain_t *ch = ek_phys2d_chain_resolve(w, h);
  if (!ch || w->locked) return;
  ek_phys2d_body_t *b = &w->bodies[ch->body_id];

  for (u32 i = 0u; i < ch->shape_indices.count; i++) {
    s32 sid = ch->shape_indices.data[i];
    if (sid != EK_PHYS2D_NULL_INDEX && w->shapes[sid].handle.v != 0u) {
      ek_phys2d_shape_destroy(w, w->shapes[sid].handle, false);
    }
  }
  EK_PHYS2D_BUCKET_FREE(&w->slab, ch->shape_indices);

  s32 *ptr = &b->head_chain_id;
  while (*ptr != EK_PHYS2D_NULL_INDEX) {
    if (*ptr == ch->id) { *ptr = ch->next_chain_id; break; }
    ptr = &w->chains[*ptr].next_chain_id;
  }
  ch->handle = EK_PHYS2D_NULL_CHAIN;
  ek_pool_free(&w->chain_pool, h.v);
}

bool ek_phys2d_chain_valid(const ek_phys2d_world_t *w, ek_phys2d_chain_h h) { return w && ek_pool_alive(&w->chain_pool, h.v); }
u32 ek_phys2d_chain_segment_count(const ek_phys2d_world_t *w, ek_phys2d_chain_h h) {
  const ek_phys2d_chain_t *ch = ek_phys2d_chain_resolve_const(w, h);
  return ch ? ch->segment_count : 0u;
}

// ---------------------------------------------------------------------------
// Debug Draw (All Flags)

static const ek_color_t ek_phys2d_graph_colors[EK_PHYS_GRAPH_COLORS] = {
  { 255u,  99u,  71u, 255u }, // 0  Tomato
  {  65u, 105u, 225u, 255u }, // 1  RoyalBlue
  {  50u, 205u,  50u, 255u }, // 2  LimeGreen
  { 255u, 215u,   0u, 255u }, // 3  Gold
  { 186u,  85u, 211u, 255u }, // 4  MediumOrchid
  {   0u, 206u, 209u, 255u }, // 5  DarkTurquoise
  { 255u, 140u,   0u, 255u }, // 6  DarkOrange
  { 144u, 238u, 144u, 255u }, // 7  LightGreen
  { 255u, 105u, 180u, 255u }, // 8  HotPink
  {  30u, 144u, 255u, 255u }, // 9  DodgerBlue
  { 240u, 230u, 140u, 255u }, // 10 Khaki
  { 147u, 112u, 219u, 255u }, // 11 MediumPurple
  {  64u, 224u, 208u, 255u }, // 12 Turquoise
  { 250u, 128u, 114u, 255u }, // 13 Salmon
  { 154u, 205u,  50u, 255u }, // 14 YellowGreen
  { 135u, 206u, 250u, 255u }, // 15 LightSkyBlue
  { 218u, 165u,  32u, 255u }, // 16 GoldenRod
  { 221u, 160u, 221u, 255u }, // 17 Plum
  { 102u, 205u, 170u, 255u }, // 18 MediumAquamarine
  { 244u, 164u,  96u, 255u }, // 19 SandyBrown
  { 173u, 255u,  47u, 255u }, // 20 GreenYellow
  { 176u, 196u, 222u, 255u }, // 21 LightSteelBlue
  { 255u, 182u, 193u, 255u }, // 22 LightPink
  { 220u,  20u,  60u, 255u }, // 23 Crimson (overflow)
};

ek_color_t ek_phys2d_graph_color_palette(u32 idx) {
  return ek_phys2d_graph_colors[idx < EK_PHYS_GRAPH_COLORS ? idx : EK_PHYS_OVERFLOW_COLOR];
}

static ek_color_t ek_phys2d_body_color(const ek_phys2d_body_t *b, const ek_phys2d_body_sim_t *sim, const ek_phys2d_shape_t *s, u32 flags) {
  if (s->material.custom_color.a > 0u) return s->material.custom_color;
  if (b->set_index == EK_PHYS2D_SET_DISABLED) return (ek_color_t){ 112u, 128u, 144u, 160u }; // SlateGray
  if (s->sensor_index != EK_PHYS2D_NULL_INDEX) return (ek_color_t){ 138u,  92u, 232u, 140u }; // BlueViolet sensor
  if (b->type == EK_PHYS_STATIC) return (ek_color_t){ 132u, 212u, 140u, 255u };           // PaleGreen
  if (b->type == EK_PHYS_KINEMATIC) return (ek_color_t){ 168u, 124u, 232u, 255u };        // LightPurple
  if (b->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) return (ek_color_t){ 148u, 154u, 168u, 255u };
  if (b->flags & EK_PHYS2D_BODY_IS_SPEED_CAPPED) return (ek_color_t){ 242u, 216u,  64u, 255u };
  if (sim->flags & EK_PHYS2D_BODY_IS_FAST) return (ek_color_t){ 250u, 128u, 114u, 255u };     // Salmon (fast/CCD)
  if ((flags & EK_PHYS_DRAW_SLEEP) && b->sleep_time > 0.0f) {
    f32 t = ek_phys_clampf(b->sleep_time / EK_PHYS2D_TIME_TO_SLEEP, 0.0f, 1.0f);
    return (ek_color_t){
      (u8)(242.0f * (1.0f - t) + 128.0f * t),
      (u8)(164.0f * (1.0f - t) + 148.0f * t),
      (u8)(152.0f * (1.0f - t) + 216.0f * t),
      255u,
    };
  }
  return (ek_color_t){ 242u, 168u, 152u, 255u }; // Box2D LightPink/Coral dynamic
}

static void ek_phys2d_u32_to_str(u32 v, c8 *buf) {
  c8 tmp[12];
  u32 n = 0u;
  if (v == 0u) { buf[0] = '0'; buf[1] = '\0'; return; }
  while (v > 0u) { tmp[n++] = (c8)('0' + (v % 10u)); v /= 10u; }
  for (u32 i = 0u; i < n; i++) buf[i] = tmp[n - 1u - i];
  buf[n] = '\0';
}

void ek_phys2d_world_draw(ek_phys2d_world_t *w, const ek_phys2d_debug_draw_t *dd) {
  if (!w || !dd) return;
  u32 flags = dd->flags;
  if (flags == 0u) flags = EK_PHYS_DRAW_SHAPES | EK_PHYS_DRAW_JOINTS;

  if (flags & (EK_PHYS_DRAW_SHAPES | EK_PHYS_DRAW_BOUNDS | EK_PHYS_DRAW_MASS |
               EK_PHYS_DRAW_BODY_NAMES | EK_PHYS_DRAW_SURFACE_NORMALS)) {
    for (u32 i = 0u; i < w->body_pool.used_slots; i++) {
      const ek_phys2d_body_t *b = &w->bodies[i];
      if (b->set_index == EK_PHYS2D_NULL_INDEX || b->handle.v == 0u) continue;
      const ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim_const(w, b);
      ek_phys2d_transform_t xf = sim->transform;

      s32 sid = b->head_shape_id;
      while (sid != EK_PHYS2D_NULL_INDEX) {
        const ek_phys2d_shape_t *s = &w->shapes[sid];
        if (!dd->use_bounds || ek_phys2d_aabb_overlaps(dd->bounds, w->fat_aabbs[sid])) {
          if (flags & EK_PHYS_DRAW_SHAPES) {
            ek_color_t col = ek_phys2d_body_color(b, sim, s, flags);
            switch (s->type) {
              case EK_PHYS2D_SHAPE_CIRCLE: {
                ek_phys2d_transform_t cxf = { ek_phys2d_xform_point(xf, s->circle.center), xf.q };
                if (dd->draw_solid_circle) dd->draw_solid_circle(cxf, s->circle.radius, col, dd->ctx);
                else if (dd->draw_circle) dd->draw_circle(cxf.p, s->circle.radius, col, dd->ctx);
              } break;
              case EK_PHYS2D_SHAPE_CAPSULE: {
                ek_vec2_t p1 = ek_phys2d_xform_point(xf, s->capsule.center1);
                ek_vec2_t p2 = ek_phys2d_xform_point(xf, s->capsule.center2);
                if (dd->draw_solid_capsule) dd->draw_solid_capsule(p1, p2, s->capsule.radius, col, dd->ctx);
                else if (dd->draw_line) dd->draw_line(p1, p2, col, dd->ctx);
              } break;
              case EK_PHYS2D_SHAPE_SEGMENT: {
                if (dd->draw_line) {
                  dd->draw_line(ek_phys2d_xform_point(xf, s->segment.point1), ek_phys2d_xform_point(xf, s->segment.point2), col, dd->ctx);
                }
              } break;
              case EK_PHYS2D_SHAPE_CHAIN_SEGMENT: {
                ek_vec2_t p1 = ek_phys2d_xform_point(xf, s->chain_segment.segment.point1);
                ek_vec2_t p2 = ek_phys2d_xform_point(xf, s->chain_segment.segment.point2);
                if (dd->draw_line) dd->draw_line(p1, p2, col, dd->ctx);
                if ((flags & EK_PHYS_DRAW_SURFACE_NORMALS) && dd->draw_line) {
                  ek_vec2_t mid = { 0.5f * (p1.x + p2.x), 0.5f * (p1.y + p2.y) };
                  ek_vec2_t e = ek_vec2_sub(p2, p1);
                  f32 len = ek_vec2_length(e);
                  if (len > FLT_EPSILON) {
                    ek_vec2_t n = { e.y / len, -e.x / len };
                    dd->draw_line(mid, ek_phys2d_mul_add(mid, 0.3f * w->length_units_per_meter, n),
                                  (ek_color_t){ 102u, 230u, 230u, 255u }, dd->ctx);
                  }
                }
              } break;
              case EK_PHYS2D_SHAPE_POLYGON: {
                if (dd->draw_solid_polygon) {
                  dd->draw_solid_polygon(xf, s->polygon.vertices, s->polygon.count, s->polygon.radius, col, dd->ctx);
                } else if (dd->draw_polygon) {
                  ek_vec2_t wv[EK_PHYS2D_MAX_POLY_VERTS];
                  for (u32 k = 0u; k < s->polygon.count; k++) wv[k] = ek_phys2d_xform_point(xf, s->polygon.vertices[k]);
                  dd->draw_polygon(wv, s->polygon.count, col, dd->ctx);
                }
              } break;
              default: break;
            }
          }
          if ((flags & EK_PHYS_DRAW_BOUNDS) && dd->draw_polygon) {
            ek_phys2d_aabb_t a = w->fat_aabbs[sid];
            ek_vec2_t vs[4] = { a.lower, { a.upper.x, a.lower.y }, a.upper, { a.lower.x, a.upper.y } };
            dd->draw_polygon(vs, 4u, (ek_color_t){ 218u, 112u, 214u, 160u }, dd->ctx);
          }
        }
        sid = s->next_shape_id;
      }

      if ((flags & EK_PHYS_DRAW_MASS) && b->type == EK_PHYS_DYNAMIC) {
        if (dd->draw_line) dd->draw_line(sim->center0, sim->center, (ek_color_t){ 245u, 245u, 245u, 255u }, dd->ctx);
        if (dd->draw_transform) {
          ek_phys2d_transform_t com_xf = { sim->center, xf.q };
          dd->draw_transform(com_xf, dd->ctx);
        }
      }
      if ((flags & EK_PHYS_DRAW_BODY_NAMES) && dd->draw_string && b->name[0]) {
        ek_vec2_t offset = { 0.05f * w->length_units_per_meter, 0.05f * w->length_units_per_meter };
        dd->draw_string(ek_vec2_add(sim->center, offset), b->name, (ek_color_t){ 245u, 245u, 245u, 255u }, dd->ctx);
      }
    }
  }

  if ((flags & EK_PHYS_DRAW_ISLANDS) && dd->draw_polygon) {
    for (u32 ii = 0u; ii < w->island_pool.used_slots; ii++) {
      const ek_phys2d_island_t *isl = &w->islands[ii];
      if (isl->set_index == EK_PHYS2D_NULL_INDEX || isl->set_index == EK_PHYS2D_SET_DISABLED || isl->bodies.count == 0u) continue;
      ek_phys2d_aabb_t aabb = { { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
      u32 scount = 0u;
      for (u32 bi = 0u; bi < isl->bodies.count; bi++) {
        const ek_phys2d_body_t *ib = &w->bodies[isl->bodies.data[bi]];
        s32 sid = ib->head_shape_id;
        while (sid != EK_PHYS2D_NULL_INDEX) {
          aabb = ek_phys2d_aabb_union(aabb, w->fat_aabbs[sid]);
          scount++;
          sid = w->shapes[sid].next_shape_id;
        }
      }
      if (scount > 0u && (!dd->use_bounds || ek_phys2d_aabb_overlaps(dd->bounds, aabb))) {
        ek_color_t icol = isl->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING
                            ? (ek_color_t){ 120u, 140u, 170u, 150u }
                            : (ek_color_t){ 255u,  80u,  32u, 190u };
        ek_vec2_t vs[4] = { aabb.lower, { aabb.upper.x, aabb.lower.y }, aabb.upper, { aabb.lower.x, aabb.upper.y } };
        dd->draw_polygon(vs, 4u, icol, dd->ctx);
      }
    }
  }

  if (flags & EK_PHYS_DRAW_JOINTS) {
    for (u32 i = 0u; i < w->joint_pool.used_slots; i++) {
      const ek_phys2d_joint_t *j = &w->joints[i];
      if (j->set_index == EK_PHYS2D_NULL_INDEX || j->set_index == EK_PHYS2D_SET_DISABLED || j->handle.v == 0u) continue;
      const ek_phys2d_joint_sim_t *js = ek_phys2d_joint_get_sim_const(w, j);
      ek_phys2d_joint_draw(w, dd, j, js);
    }
  }

  if (flags & (EK_PHYS_DRAW_CONTACTS | EK_PHYS_DRAW_CONTACT_NORMALS | EK_PHYS_DRAW_CONTACT_FORCES |
               EK_PHYS_DRAW_FRICTION_FORCES | EK_PHYS_DRAW_CONTACT_FEATURES | EK_PHYS_DRAW_GRAPH_COLORS)) {
    f32 fscale = dd->force_scale > 0.0f ? dd->force_scale : 0.005f;
    f32 axis_len = 0.3f * w->length_units_per_meter;
    bool use_anchor_a = (flags & EK_PHYS_DRAW_ANCHOR_A) != 0u;
    ek_color_t col_spec    = { 211u, 211u, 211u, 190u }; // Gainsboro (speculative)
    ek_color_t col_add     = {  50u, 225u,  90u, 255u }; // Green (newly added)
    ek_color_t col_persist = {  65u, 145u, 255u, 255u }; // DodgerBlue (persisted)
    ek_color_t col_normal  = { 154u, 205u,  50u, 255u }; // YellowGreen
    ek_color_t col_impulse = { 255u, 215u,   0u, 255u }; // Gold
    ek_color_t col_fric    = { 240u, 128u, 220u, 255u }; // Orchid/Khaki

    for (u32 cid = 0u; cid < w->contact_pool.used_slots; cid++) {
      const ek_phys2d_contact_t *c = &w->contacts[cid];
      if (c->set_index == EK_PHYS2D_NULL_INDEX || c->set_index == EK_PHYS2D_SET_DISABLED) continue;
      const ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim_const(w, c);
      if (!cs || cs->manifold.point_count == 0u) continue;

      if (dd->use_bounds &&
          !ek_phys2d_aabb_overlaps(dd->bounds, w->fat_aabbs[c->shape_id_a]) &&
          !ek_phys2d_aabb_overlaps(dd->bounds, w->fat_aabbs[c->shape_id_b])) {
        continue;
      }

      const ek_phys2d_body_t *ba = &w->bodies[c->edges[0].body_id];
      const ek_phys2d_body_t *bb = &w->bodies[c->edges[1].body_id];
      if (ba->type != EK_PHYS_DYNAMIC && bb->type != EK_PHYS_DYNAMIC) continue;
      const ek_phys2d_body_sim_t *sima = ek_phys2d_get_body_sim_const(w, ba);
      const ek_phys2d_body_sim_t *simb = ek_phys2d_get_body_sim_const(w, bb);

      for (u32 p = 0u; p < cs->manifold.point_count; p++) {
        const ek_phys2d_manifold_point_t *mp = &cs->manifold.points[p];
        // Reconstruct world contact position from live COM + COM-relative anchor (never stale mp->point).
        ek_vec2_t wp = use_anchor_a ? ek_vec2_add(sima->center, mp->anchor_a)
                                    : ek_vec2_add(simb->center, mp->anchor_b);

        if ((flags & (EK_PHYS_DRAW_CONTACTS | EK_PHYS_DRAW_GRAPH_COLORS)) && dd->draw_point) {
          if ((flags & EK_PHYS_DRAW_GRAPH_COLORS) && c->color_index != EK_PHYS2D_NULL_INDEX) {
            f32 sz = (u32)c->color_index == EK_PHYS_OVERFLOW_COLOR ? 7.5f : 5.0f;
            dd->draw_point(wp, sz, ek_phys2d_graph_color_palette((u32)c->color_index), dd->ctx);
          } else if (mp->separation > w->linear_slop) {
            dd->draw_point(wp, 5.0f, col_spec, dd->ctx);
          } else if (!mp->persisted) {
            dd->draw_point(wp, 10.0f, col_add, dd->ctx);
          } else {
            dd->draw_point(wp, 5.0f, col_persist, dd->ctx);
          }
        }

        if ((flags & EK_PHYS_DRAW_CONTACT_NORMALS) && dd->draw_line) {
          dd->draw_line(wp, ek_phys2d_mul_add(wp, axis_len, cs->manifold.normal), col_normal, dd->ctx);
        }
        if ((flags & EK_PHYS_DRAW_CONTACT_FORCES) && dd->draw_line && mp->total_normal_impulse > 0.0f) {
          f32 force = 0.5f * mp->total_normal_impulse * w->inv_dt0;
          dd->draw_line(wp, ek_phys2d_mul_add(wp, fscale * force, cs->manifold.normal), col_impulse, dd->ctx);
        }
        if ((flags & EK_PHYS_DRAW_FRICTION_FORCES) && dd->draw_line && ek_absf(mp->tangent_impulse) > 0.0f) {
          ek_vec2_t tang = ek_phys2d_right_perp(cs->manifold.normal);
          f32 force = 0.5f * mp->tangent_impulse * w->inv_h0;
          dd->draw_line(wp, ek_phys2d_mul_add(wp, fscale * force, tang), col_fric, dd->ctx);
        }
        if ((flags & EK_PHYS_DRAW_CONTACT_FEATURES) && dd->draw_string) {
          c8 id_buf[16];
          ek_phys2d_u32_to_str((u32)mp->id, id_buf);
          dd->draw_string(wp, id_buf, (ek_color_t){ 255u, 165u, 0u, 255u }, dd->ctx);
        }
      }
    }
  }
}
