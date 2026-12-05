// 2D 3-Tree Wide Broad-Phase:
// - Separate static / kinematic / dynamic trees
// - Cross-tree 64-seed BFS + parallel ek_lane_assist workers
// - Self-tree moved-sibling linear gather + parallel ek_lane_assist workers (zero duplicates)
// - 32-pair candidate batching with software prefetch into pair_set & shapes[]
// - Lock-free atomic append into scratch pair buffer + deterministic ek_sort_u64 radix sort
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

#define EK_PHYS2D_PROXY_KEY(id, type) (((id) << 2) | (s32)(type))
#define EK_PHYS2D_PROXY_TYPE(key)     ((ek_phys_body_type_t)((key) & 3))
#define EK_PHYS2D_PROXY_ID(key)       ((key) >> 2)

void ek_phys2d_bp_create_proxy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s, ek_phys_body_type_t type, ek_phys2d_transform_t xf, bool mark_moved) {
  // Box2D's b2UpdateShapeAABBs: the shape box carries the speculative distance, the fat box adds the margin
  // (the speculative distance for static shapes: smaller, but not zero because of the TOI tolerance).
  f32 spec = w->speculative_distance;
  ek_phys2d_aabb_t aabb = ek_phys2d_shape_compute_fat_aabb(s, xf, spec);
  s->aabb = aabb;
  f32 margin = (type == EK_PHYS_STATIC) ? spec : s->aabb_margin;
  ek_phys2d_aabb_t fat = {
    { aabb.lower.x - margin, aabb.lower.y - margin },
    { aabb.upper.x + margin, aabb.upper.y + margin },
  };
  w->fat_aabbs[s->id] = fat;

  bool mark = (type != EK_PHYS_STATIC) || mark_moved;
  s32 pid = ek_phys2d_tree_create_proxy_internal(w->trees[type], fat, s->filter.category_bits, (u64)(u32)s->id, mark);
  s->proxy_key = pid != EK_PHYS2D_NULL_INDEX ? EK_PHYS2D_PROXY_KEY(pid, type) : EK_PHYS2D_NULL_INDEX;
}

void ek_phys2d_bp_destroy_proxy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s) {
  if (s->proxy_key == EK_PHYS2D_NULL_INDEX) return;
  ek_phys_body_type_t type = EK_PHYS2D_PROXY_TYPE(s->proxy_key);
  s32 pid = EK_PHYS2D_PROXY_ID(s->proxy_key);
  ek_phys2d_tree_destroy_proxy(w->trees[type], pid);
  s->proxy_key = EK_PHYS2D_NULL_INDEX;
}

// ---------------------------------------------------------------------------
// Tree-vs-Tree Pair Discovery with 32-pair Prefetch Batching

typedef struct { s32 a, b; } ek_phys2d_cand_pair_t;
typedef struct { ek_phys2d_tree_node_t a, b; } ek_phys2d_node_pair_t;
typedef struct { s32 a, b; } ek_phys2d_idx_pair_t;

typedef struct {
  ek_phys2d_world_t *world;
  u64 *out_keys;
  u32 out_cap;
  sp_atomic_u32_t *out_count;
  ek_phys2d_cand_pair_t batch[EK_PHYS2D_CANDIDATE_BATCH];
  u32 batch_count;
} ek_phys2d_pair_ctx_t;

static void ek_phys2d_flush_candidates(ek_phys2d_pair_ctx_t *ctx) {
  u32 c1 = ctx->batch_count;
  if (c1 == 0u) return;
  ctx->batch_count = 0u;

  ek_phys2d_world_t *w = ctx->world;
  u64 keys[EK_PHYS2D_CANDIDATE_BATCH];
  u64 hashes[EK_PHYS2D_CANDIDATE_BATCH];
  for (u32 i = 0u; i < c1; i++) {
    keys[i] = ek_phys_pair_key_2d((u32)ctx->batch[i].a, (u32)ctx->batch[i].b);
    hashes[i] = ek_phys_hash64(keys[i]);
    ek_phys_pair_set_prefetch(&w->pair_set, hashes[i]);
  }

  ek_phys2d_cand_pair_t cands[EK_PHYS2D_CANDIDATE_BATCH];
  u64 cand_keys[EK_PHYS2D_CANDIDATE_BATCH];
  u32 c2 = 0u;
  for (u32 i = 0u; i < c1; i++) {
    if (!ek_phys_pair_set_contains_hashed(&w->pair_set, keys[i], hashes[i])) {
      cands[c2] = ctx->batch[i];
      cand_keys[c2] = keys[i];
      c2++;
    }
  }
  if (c2 == 0u) return;

  const ek_phys2d_shape_t *shapes = w->shapes;
  for (u32 i = 0u; i < c2; i++) {
    EK_PREFETCH(shapes + cands[i].a);
    EK_PREFETCH(shapes + cands[i].b);
  }

  u64 accepted[EK_PHYS2D_CANDIDATE_BATCH];
  u32 acc_count = 0u;
  for (u32 i = 0u; i < c2; i++) {
    const ek_phys2d_shape_t *sa = shapes + cands[i].a;
    const ek_phys2d_shape_t *sb = shapes + cands[i].b;
    if (sa->body_id == sb->body_id) continue;
    if (sa->sensor_index != EK_PHYS2D_NULL_INDEX || sb->sensor_index != EK_PHYS2D_NULL_INDEX) continue;
    if (!ek_phys_filter_match(sa->filter, sb->filter)) continue;
    if (!ek_phys2d_can_collide(sa->type, sb->type)) continue;
    if (!ek_phys2d_should_bodies_collide(w, &w->bodies[sa->body_id], &w->bodies[sb->body_id])) continue;
    if ((sa->enable_custom_filtering || sb->enable_custom_filtering) && w->custom_filter_fn) {
      if (!w->custom_filter_fn(sa->handle, sb->handle, w->custom_filter_ctx)) continue;
    }
    accepted[acc_count++] = cand_keys[i];
  }

  if (acc_count > 0u) {
    u32 dst = sp_atomic_u32_add(ctx->out_count, acc_count, SP_ATOMIC_RELAXED);
    if (dst + acc_count <= ctx->out_cap) {
      EK_MEM_COPY(ctx->out_keys + dst, accepted, (u64)acc_count * sizeof(u64));
    }
  }
}

EK_PHYS_INLINE void ek_phys2d_add_candidate(s32 a, s32 b, ek_phys2d_pair_ctx_t *ctx) {
  ctx->batch[ctx->batch_count++] = (ek_phys2d_cand_pair_t){ a < b ? a : b, a < b ? b : a };
  if (ctx->batch_count == EK_PHYS2D_CANDIDATE_BATCH) ek_phys2d_flush_candidates(ctx);
}

EK_PHYS_INLINE bool ek_phys2d_test_node_pair(const ek_phys2d_tree_node_t *a, const ek_phys2d_tree_node_t *b) {
  if (((a->flag_idx | b->flag_idx) & EK_PHYS2D_MOVED_NODE) == 0u) return false;
  return ek_phys2d_aabb_overlaps(a->aabb, b->aabb);
}

static void ek_phys2d_collide_proxy_subtree(const ek_phys2d_tree_node_t *proxy, const ek_phys2d_tree_node_t *nodes, s32 pair, ek_phys2d_pair_ctx_t *ctx) {
  u32 pmark = proxy->flag_idx & EK_PHYS2D_MOVED_NODE;
  ek_phys2d_aabbv_t boxv = ek_phys2d_load_aabbv(&proxy->aabb);
  s32 shape_id = proxy->shape_index;

  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = pair;
  while (sp > 0u) {
    pair = stack[--sp];
    const ek_phys2d_tree_node_t *ch = nodes + pair;
    s32 moved_mask = pmark ? 3 : ((ek_phys2d_node_is_moved(ch + 0) ? 1 : 0) | (ek_phys2d_node_is_moved(ch + 1) ? 2 : 0));
    s32 mask = ek_phys2d_overlap_node_pair_mask(boxv, ch) & moved_mask;
    while (mask != 0) {
      u32 i = ek_phys_ctz32((u32)mask);
      mask &= mask - 1;
      const ek_phys2d_tree_node_t *n = ch + i;
      if (ek_phys2d_node_is_leaf(n)) {
        ek_phys2d_add_candidate(shape_id, n->shape_index, ctx);
      } else if (sp < EK_PHYS2D_TREE_STACK_SIZE) {
        stack[sp++] = ek_phys2d_node_child(n);
      }
    }
  }
}

EK_PHYS_INLINE void ek_phys2d_expand_pair(const ek_phys2d_tree_node_t *arr_a, const ek_phys2d_tree_node_t *arr_b,
                                      const ek_phys2d_tree_node_t *na, const ek_phys2d_tree_node_t *nb,
                                      ek_phys2d_idx_pair_t *stack, u32 *sp, ek_phys2d_pair_ctx_t *ctx) {
  bool la = ek_phys2d_node_is_leaf(na);
  bool lb = ek_phys2d_node_is_leaf(nb);
  if (la && lb) {
    ek_phys2d_add_candidate(na->shape_index, nb->shape_index, ctx);
  } else if (la) {
    ek_phys2d_collide_proxy_subtree(na, arr_b, ek_phys2d_node_child(nb), ctx);
  } else if (lb) {
    ek_phys2d_collide_proxy_subtree(nb, arr_a, ek_phys2d_node_child(na), ctx);
  } else if (*sp < EK_PHYS2D_TREE_STACK_SIZE) {
    stack[(*sp)++] = (ek_phys2d_idx_pair_t){ ek_phys2d_node_child(na), ek_phys2d_node_child(nb) };
  }
}

static void ek_phys2d_collide_cross_pairs(const ek_phys2d_tree_node_t *arr_a, const ek_phys2d_tree_node_t *arr_b,
                                      const ek_phys2d_tree_node_t *sub_a, const ek_phys2d_tree_node_t *sub_b,
                                      ek_phys2d_pair_ctx_t *ctx) {
  ek_phys2d_idx_pair_t stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  if (ek_phys2d_test_node_pair(sub_a, sub_b)) {
    ek_phys2d_expand_pair(arr_a, arr_b, sub_a, sub_b, stack, &sp, ctx);
  }
  while (sp > 0u) {
    ek_phys2d_idx_pair_t pair = stack[--sp];
    const ek_phys2d_tree_node_t *pa = arr_a + pair.a;
    const ek_phys2d_tree_node_t *pb = arr_b + pair.b;
    s32 ma = (ek_phys2d_node_is_moved(pa + 0) ? 0x3 : 0) | (ek_phys2d_node_is_moved(pa + 1) ? 0xC : 0);
    s32 mb = (ek_phys2d_node_is_moved(pb + 0) ? 0x5 : 0) | (ek_phys2d_node_is_moved(pb + 1) ? 0xA : 0);
    s32 mask = ek_phys2d_overlap_pair_mask(pa, pb) & (ma | mb);
    while (mask != 0) {
      u32 lane = ek_phys_ctz32((u32)mask);
      mask &= mask - 1;
      ek_phys2d_expand_pair(arr_a, arr_b, pa + (lane >> 1u), pb + (lane & 1u), stack, &sp, ctx);
    }
  }
}

static u32 ek_phys2d_gather_cross_seeds(const ek_phys2d_tree_t *tree_a, const ek_phys2d_tree_t *tree_b, ek_phys2d_node_pair_t *seeds) {
  const ek_phys2d_tree_node_t *na = tree_a->nodes;
  const ek_phys2d_tree_node_t *nb = tree_b->nodes;
  ek_phys2d_node_pair_t q[2u * EK_PHYS2D_CROSS_SEED_COUNT];
  u32 mask = 2u * EK_PHYS2D_CROSS_SEED_COUNT - 1u;
  u32 head = 0u, tail = 0u;

  if (ek_phys2d_test_node_pair(na + EK_PHYS2D_ROOT_NODE, nb + EK_PHYS2D_ROOT_NODE)) {
    q[tail++ & mask] = (ek_phys2d_node_pair_t){ na[EK_PHYS2D_ROOT_NODE], nb[EK_PHYS2D_ROOT_NODE] };
  }

  u32 count = 0u;
  while (head < tail && count + (tail - head) + 3u < EK_PHYS2D_CROSS_SEED_COUNT) {
    ek_phys2d_node_pair_t p = q[head++ & mask];
    if (ek_phys2d_node_is_leaf(&p.a) || ek_phys2d_node_is_leaf(&p.b)) {
      seeds[count++] = p;
      continue;
    }
    const ek_phys2d_tree_node_t *ca = na + ek_phys2d_node_child(&p.a);
    const ek_phys2d_tree_node_t *cb = nb + ek_phys2d_node_child(&p.b);
    for (s32 i = 0; i < 2; i++) {
      for (s32 j = 0; j < 2; j++) {
        if (ek_phys2d_test_node_pair(ca + i, cb + j)) {
          q[tail++ & mask] = (ek_phys2d_node_pair_t){ ca[i], cb[j] };
        }
      }
    }
  }
  while (head < tail) seeds[count++] = q[head++ & mask];
  return count;
}

typedef struct {
  ek_phys2d_world_t *world;
  ek_phys2d_node_pair_t seeds[2u * EK_PHYS2D_CROSS_SEED_COUNT];
  u32 static_seed_count;
  u32 total_seeds;
  s32 *moved_siblings;
  u32 moved_sibling_count;
  u64 *out_keys;
  u32 out_cap;
  sp_atomic_u32_t out_count;
} ek_phys2d_bp_task_t;

static void ek_phys2d_bp_cross_worker(void *vctx, u64 idx) {
  ek_phys2d_bp_task_t *t = (ek_phys2d_bp_task_t *)vctx;
  ek_phys2d_world_t *w = t->world;
  ek_phys2d_pair_ctx_t pctx = { .world = w, .out_keys = t->out_keys, .out_cap = t->out_cap, .out_count = &t->out_count };
  const ek_phys2d_tree_node_t *dyn = w->trees[EK_PHYS_DYNAMIC]->nodes;
  const ek_phys2d_tree_node_t *other = idx < t->static_seed_count ? w->trees[EK_PHYS_STATIC]->nodes : w->trees[EK_PHYS_KINEMATIC]->nodes;
  ek_phys2d_collide_cross_pairs(dyn, other, &t->seeds[idx].a, &t->seeds[idx].b, &pctx);
  ek_phys2d_flush_candidates(&pctx);
}

static void ek_phys2d_bp_self_worker(void *vctx, u64 chunk_idx) {
  ek_phys2d_bp_task_t *t = (ek_phys2d_bp_task_t *)vctx;
  ek_phys2d_world_t *w = t->world;
  const ek_phys2d_tree_node_t *dyn = w->trees[EK_PHYS_DYNAMIC]->nodes;
  u32 start = (u32)(chunk_idx * 64u);
  u32 end = start + 64u;
  if (end > t->moved_sibling_count) end = t->moved_sibling_count;

  ek_phys2d_pair_ctx_t pctx = { .world = w, .out_keys = t->out_keys, .out_cap = t->out_cap, .out_count = &t->out_count };
  for (u32 i = start; i < end; i++) {
    s32 pair = t->moved_siblings[i];
    ek_phys2d_collide_cross_pairs(dyn, dyn, dyn + pair, dyn + pair + 1, &pctx);
  }
  ek_phys2d_flush_candidates(&pctx);
}

void ek_phys2d_bp_find_new_pairs(ek_phys2d_world_t *w, ek_arena_t *scratch, u32 worker_count) {
  bool need = ek_phys2d_tree_has_moved(w->trees[EK_PHYS_STATIC]) ||
              ek_phys2d_tree_needs_rebuild(w->trees[EK_PHYS_KINEMATIC]) ||
              ek_phys2d_tree_needs_rebuild(w->trees[EK_PHYS_DYNAMIC]);
  if (!need) return;

  ek_temp_t tmp = ek_temp_begin(scratch);

  const ek_phys2d_tree_t *dyn_tree = w->trees[EK_PHYS_DYNAMIC];
  u32 pair_cap = (u32)(dyn_tree->node_end / 2) + 1u;
  s32 *moved_sibs = EK_PUSH_ARRAY_NO_ZERO(scratch, s32, pair_cap);
  u32 moved_count = 0u;
  const ek_phys2d_tree_node_t *dyn_nodes = dyn_tree->nodes;
  for (s32 pair = 2; pair < dyn_tree->node_end; pair += 2) {
    if ((dyn_nodes[pair].flag_idx | dyn_nodes[pair + 1].flag_idx) & EK_PHYS2D_MOVED_NODE) {
      moved_sibs[moved_count++] = pair;
    }
  }

  ek_phys2d_bp_task_t task = { 0 };
  task.world = w;
  task.static_seed_count = ek_phys2d_gather_cross_seeds(dyn_tree, w->trees[EK_PHYS_STATIC], task.seeds);
  u32 kin_seeds = ek_phys2d_gather_cross_seeds(dyn_tree, w->trees[EK_PHYS_KINEMATIC], task.seeds + task.static_seed_count);
  task.total_seeds = task.static_seed_count + kin_seeds;
  task.moved_siblings = moved_sibs;
  task.moved_sibling_count = moved_count;
  task.out_cap = w->contact_pool.capacity * 2u + 1024u;
  task.out_keys = EK_PUSH_ARRAY_NO_ZERO(scratch, u64, task.out_cap);

  if (worker_count > 1u && ek_lane_can_assist()) {
    if (task.total_seeds > 0u) ek_lane_assist(ek_phys2d_bp_cross_worker, &task, task.total_seeds);
    if (moved_count > 0u) ek_lane_assist(ek_phys2d_bp_self_worker, &task, (moved_count + 63u) / 64u);
  } else {
    for (u32 i = 0u; i < task.total_seeds; i++) ek_phys2d_bp_cross_worker(&task, i);
    u32 chunks = (moved_count + 63u) / 64u;
    for (u32 i = 0u; i < chunks; i++) ek_phys2d_bp_self_worker(&task, i);
  }

  ek_phys2d_tree_clear_moved(w->trees[EK_PHYS_STATIC]);

  u32 total = sp_atomic_u32_load(&task.out_count, SP_ATOMIC_RELAXED);
  if (total > task.out_cap) total = task.out_cap;
  if (total > 1u) {
    u64 *sort_tmp = EK_PUSH_ARRAY_NO_ZERO(scratch, u64, total);
    u64 keys_or = 0ull, keys_and = ~0ull;
    for (u32 i = 0u; i < total; i++) {
      keys_or |= task.out_keys[i];
      keys_and &= task.out_keys[i];
    }
    u32 lo = 0u, hi = 0u;
    ek_sort_bits(keys_or, keys_and, &lo, &hi);
    if (hi > lo) ek_sort_u64(task.out_keys, NULL, sort_tmp, NULL, total, lo, hi);
  }

  for (u32 i = 0u; i < total; i++) {
    u64 key = task.out_keys[i];
    if (i > 0u && key == task.out_keys[i - 1u]) continue; // deduplicate
    u32 sid_a = (u32)(key >> 32u) - 1u;
    u32 sid_b = (u32)(key & 0xFFFFFFFFu) - 1u;
    ek_phys2d_contact_create(w, &w->shapes[sid_a], &w->shapes[sid_b]);
  }

  ek_temp_end(tmp);
}
