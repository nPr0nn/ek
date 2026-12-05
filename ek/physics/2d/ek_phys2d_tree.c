// 2D 32B Sibling-Pair Dynamic SAH BVH:
// - Siblings at (2k, 2k+1) share one exact 64B cache line
// - Cold leaf payload split into 24B ek_phys2d_tree_proxy_t + parents[]
// - Greedy SAH insertion + 4-way grandparent/grandchild rotations
// - Thread-safe atomic MOVED flag propagation
// - DFS-ordered branchless SIMD linear refit
// - Double-buffered partial rebuild keeping unmoved subtrees intact (median split)
// - SAT ray cast & Minkowski box/shape cast with closest-child-first ordering
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

static inline ek_phys2d_tree_node_t ek_phys2d_make_empty_node(void) {
  return (ek_phys2d_tree_node_t){
    .aabb = { { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } },
    .flag_idx = EK_PHYS2D_EMPTY_NODE,
    .height = 0,
  };
}

static inline s32 ek_phys2d_node_height(const ek_phys2d_tree_node_t *n) {
  return ek_phys2d_node_is_leaf(n) ? 0 : n->height;
}

static inline s32 ek_phys2d_root_pair(const ek_phys2d_tree_node_t *nodes) {
  const ek_phys2d_tree_node_t *r = nodes + EK_PHYS2D_ROOT_NODE;
  return ek_phys2d_node_is_leaf(r) ? EK_PHYS2D_ROOT_NODE : ek_phys2d_node_child(r);
}

static inline ek_phys2d_tree_node_t ek_phys2d_make_internal_node(const ek_phys2d_tree_node_t *nodes, s32 pair) {
  const ek_phys2d_tree_node_t *c1 = nodes + pair;
  const ek_phys2d_tree_node_t *c2 = nodes + pair + 1;
  ek_phys2d_tree_node_t n = { 0 };
  n.aabb = ek_phys2d_aabb_union(c1->aabb, c2->aabb);
  n.flag_idx = (u32)pair | ((c1->flag_idx | c2->flag_idx) & EK_PHYS2D_MOVED_NODE);
  s32 h1 = ek_phys2d_node_height(c1);
  s32 h2 = ek_phys2d_node_height(c2);
  n.height = 1 + (h1 > h2 ? h1 : h2);
  return n;
}

static inline ek_phys2d_tree_node_t ek_phys2d_make_leaf_node(ek_phys2d_aabb_t aabb, s32 proxy_id, u64 user_data, bool moved) {
  ek_phys2d_tree_node_t n = { 0 };
  n.aabb = aabb;
  n.flag_idx = (u32)proxy_id | EK_PHYS2D_LEAF_NODE | (moved ? EK_PHYS2D_MOVED_NODE : 0u);
  n.shape_index = (s32)user_data;
  return n;
}

static inline void ek_phys2d_link_children(ek_phys2d_tree_t *tree, s32 node_idx) {
  const ek_phys2d_tree_node_t *n = tree->nodes + node_idx;
  if (ek_phys2d_node_is_leaf(n)) {
    tree->proxies[ek_phys2d_node_proxy(n)].node = node_idx;
  } else {
    s32 pair = ek_phys2d_node_child(n);
    tree->parents[pair] = node_idx;
    tree->parents[pair + 1] = node_idx;
  }
}

static inline bool ek_phys2d_node_ordered(const ek_phys2d_tree_node_t *nodes, s32 idx) {
  const ek_phys2d_tree_node_t *n = nodes + idx;
  return ek_phys2d_node_is_leaf(n) || idx < ek_phys2d_node_child(n);
}

static inline bool ek_phys2d_enlarge_aabb(ek_phys2d_aabb_t *a, ek_phys2d_aabb_t b) {
  bool changed = false;
  if (b.lower.x < a->lower.x) { a->lower.x = b.lower.x; changed = true; }
  if (b.lower.y < a->lower.y) { a->lower.y = b.lower.y; changed = true; }
  if (b.upper.x > a->upper.x) { a->upper.x = b.upper.x; changed = true; }
  if (b.upper.y > a->upper.y) { a->upper.y = b.upper.y; changed = true; }
  return changed;
}

ek_phys2d_tree_t *ek_phys2d_tree_create(ek_arena_t *arena, u32 max_proxies) {
  u32 cap = max_proxies < 16u ? 16u : max_proxies;
  u32 node_cap = cap * 2u + 4u;
  ek_phys2d_tree_t *tree = EK_PUSH(arena, ek_phys2d_tree_t);
  tree->nodes        = (ek_phys2d_tree_node_t *)ek_arena_push(arena, (u64)node_cap * sizeof(ek_phys2d_tree_node_t), 64u);
  tree->swap_nodes   = (ek_phys2d_tree_node_t *)ek_arena_push(arena, (u64)node_cap * sizeof(ek_phys2d_tree_node_t), 64u);
  tree->parents      = EK_PUSH_ARRAY(arena, s32, node_cap);
  tree->proxies      = EK_PUSH_ARRAY(arena, ek_phys2d_tree_proxy_t, cap);
  tree->leaf_indices = EK_PUSH_ARRAY(arena, s32, cap);
  tree->leaf_nodes   = EK_PUSH_ARRAY(arena, ek_phys2d_tree_node_t, cap);
  tree->leaf_centers = EK_PUSH_ARRAY(arena, ek_vec2_t, cap);
  tree->node_capacity  = (s32)node_cap;
  tree->proxy_capacity = (s32)cap;
  tree->pair_free_list = EK_PHYS2D_NULL_INDEX;

  tree->nodes[EK_PHYS2D_ROOT_NODE]     = ek_phys2d_make_empty_node();
  tree->nodes[EK_PHYS2D_ROOT_NODE + 1] = ek_phys2d_make_empty_node();
  tree->parents[EK_PHYS2D_ROOT_NODE]     = EK_PHYS2D_NULL_INDEX;
  tree->parents[EK_PHYS2D_ROOT_NODE + 1] = EK_PHYS2D_NULL_INDEX;
  tree->node_end = 2;
  tree->dfs_ordered = true;

  for (s32 i = 0; i < (s32)cap - 1; i++) {
    tree->proxies[i].node = EK_PHYS2D_NULL_INDEX;
    tree->proxies[i].next = i + 1;
  }
  tree->proxies[cap - 1u].node = EK_PHYS2D_NULL_INDEX;
  tree->proxies[cap - 1u].next = EK_PHYS2D_NULL_INDEX;
  tree->proxy_free_list = 0;
  return tree;
}

static s32 ek_phys2d_alloc_pair(ek_phys2d_tree_t *tree) {
  if (tree->pair_free_list != EK_PHYS2D_NULL_INDEX) {
    s32 pair = tree->pair_free_list;
    tree->pair_free_list = tree->parents[pair];
    return pair;
  }
  EK_ASSERT(tree->node_end + 2 <= tree->node_capacity);
  s32 pair = tree->node_end;
  tree->node_end += 2;
  return pair;
}

static void ek_phys2d_free_pair(ek_phys2d_tree_t *tree, s32 pair) {
  EK_ASSERT((pair & 1) == 0 && pair >= 2 && pair < tree->node_end);
  tree->nodes[pair]     = ek_phys2d_make_empty_node();
  tree->nodes[pair + 1] = ek_phys2d_make_empty_node();
  tree->parents[pair]     = tree->pair_free_list;
  tree->parents[pair + 1] = EK_PHYS2D_NULL_INDEX;
  tree->pair_free_list = pair;
}

static s32 ek_phys2d_alloc_proxy(ek_phys2d_tree_t *tree) {
  if (tree->proxy_free_list == EK_PHYS2D_NULL_INDEX) return EK_PHYS2D_NULL_INDEX;
  s32 id = tree->proxy_free_list;
  tree->proxy_free_list = tree->proxies[id].next;
  EK_MEM_ZERO(&tree->proxies[id], sizeof(ek_phys2d_tree_proxy_t));
  tree->proxies[id].node = EK_PHYS2D_NULL_INDEX;
  tree->proxies[id].next = EK_PHYS2D_NULL_INDEX;
  tree->proxy_count++;
  return id;
}

static void ek_phys2d_free_proxy(ek_phys2d_tree_t *tree, s32 proxy_id) {
  EK_ASSERT(proxy_id >= 0 && proxy_id < tree->proxy_capacity);
  EK_ASSERT(tree->proxy_count > 0);
  tree->proxies[proxy_id].node = EK_PHYS2D_NULL_INDEX;
  tree->proxies[proxy_id].next = tree->proxy_free_list;
  tree->proxy_free_list = proxy_id;
  tree->proxy_count--;
}

static s32 ek_phys2d_find_best_sibling(const ek_phys2d_tree_t *tree, ek_phys2d_aabb_t box_d) {
  ek_vec2_t center_d = ek_phys2d_aabb_center(box_d);
  f32 area_d = ek_phys2d_aabb_perimeter(box_d);
  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 idx = EK_PHYS2D_ROOT_NODE;
  if (ek_phys2d_node_is_leaf(nodes + idx)) return idx;

  ek_phys2d_aabb_t root_box = nodes[idx].aabb;
  f32 area_base = ek_phys2d_aabb_perimeter(root_box);
  f32 direct_cost = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(root_box, box_d));
  f32 inherited = 0.0f;
  s32 best_sib = idx;
  f32 best_cost = direct_cost;

  for (;;) {
    s32 c1 = ek_phys2d_node_child(nodes + idx);
    s32 c2 = c1 + 1;
    f32 cost = direct_cost + inherited;
    if (cost < best_cost) { best_sib = idx; best_cost = cost; }
    inherited += direct_cost - area_base;

    bool leaf1 = ek_phys2d_node_is_leaf(nodes + c1);
    bool leaf2 = ek_phys2d_node_is_leaf(nodes + c2);

    f32 lo1 = FLT_MAX, area1 = 0.0f;
    ek_phys2d_aabb_t box1 = nodes[c1].aabb;
    f32 dc1 = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(box1, box_d));
    if (leaf1) {
      f32 cost1 = dc1 + inherited;
      if (cost1 < best_cost) { best_sib = c1; best_cost = cost1; }
    } else {
      area1 = ek_phys2d_aabb_perimeter(box1);
      lo1 = inherited + dc1 + ek_phys_minf(area_d - area1, 0.0f);
    }

    f32 lo2 = FLT_MAX, area2 = 0.0f;
    ek_phys2d_aabb_t box2 = nodes[c2].aabb;
    f32 dc2 = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(box2, box_d));
    if (leaf2) {
      f32 cost2 = dc2 + inherited;
      if (cost2 < best_cost) { best_sib = c2; best_cost = cost2; }
    } else {
      area2 = ek_phys2d_aabb_perimeter(box2);
      lo2 = inherited + dc2 + ek_phys_minf(area_d - area2, 0.0f);
    }

    if (leaf1 && leaf2) break;
    if (best_cost <= lo1 && best_cost <= lo2) break;

    if (lo1 == lo2 && !leaf1) {
      lo1 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(box1), center_d);
      lo2 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(box2), center_d);
    }

    if (lo1 < lo2 && !leaf1) {
      idx = c1; area_base = area1; direct_cost = dc1;
    } else {
      idx = c2; area_base = area2; direct_cost = dc2;
    }
  }
  return best_sib;
}

static void ek_phys2d_swap_nodes(ek_phys2d_tree_t *tree, s32 i_down, s32 i_up) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  ek_phys2d_tree_node_t tmp = nodes[i_down];
  nodes[i_down] = nodes[i_up];
  nodes[i_up] = tmp;
  ek_phys2d_link_children(tree, i_down);
  ek_phys2d_link_children(tree, i_up);
  if (!ek_phys2d_node_ordered(nodes, i_down) || !ek_phys2d_node_ordered(nodes, i_up)) {
    tree->dfs_ordered = false;
  }
  s32 i_c = i_down ^ 1;
  nodes[i_c] = ek_phys2d_make_internal_node(nodes, ek_phys2d_node_child(nodes + i_c));
}

static void ek_phys2d_rotate_nodes(ek_phys2d_tree_t *tree, s32 i_a) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 i_b = ek_phys2d_node_child(nodes + i_a);
  s32 i_c = i_b + 1;
  const ek_phys2d_tree_node_t *nb = nodes + i_b;
  const ek_phys2d_tree_node_t *nc = nodes + i_c;
  bool leaf_b = ek_phys2d_node_is_leaf(nb);
  bool leaf_c = ek_phys2d_node_is_leaf(nc);
  if (leaf_b && leaf_c) return;

  s32 best_down = EK_PHYS2D_NULL_INDEX, best_up = EK_PHYS2D_NULL_INDEX;
  f32 best_delta = 0.0f;

  if (!leaf_c) {
    s32 i_f = ek_phys2d_node_child(nc), i_g = i_f + 1;
    f32 area_c = ek_phys2d_aabb_perimeter(nc->aabb);
    f32 d_bf = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(nb->aabb, nodes[i_g].aabb)) - area_c;
    if (d_bf < best_delta) { best_down = i_b; best_up = i_f; best_delta = d_bf; }
    f32 d_bg = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(nb->aabb, nodes[i_f].aabb)) - area_c;
    if (d_bg < best_delta) { best_down = i_b; best_up = i_g; best_delta = d_bg; }
  }
  if (!leaf_b) {
    s32 i_d = ek_phys2d_node_child(nb), i_e = i_d + 1;
    f32 area_b = ek_phys2d_aabb_perimeter(nb->aabb);
    f32 d_cd = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(nc->aabb, nodes[i_e].aabb)) - area_b;
    if (d_cd < best_delta) { best_down = i_c; best_up = i_d; best_delta = d_cd; }
    f32 d_ce = ek_phys2d_aabb_perimeter(ek_phys2d_aabb_union(nc->aabb, nodes[i_d].aabb)) - area_b;
    if (d_ce < best_delta) { best_down = i_c; best_up = i_e; best_delta = d_ce; }
  }
  if (best_down != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_swap_nodes(tree, best_down, best_up);
  }
}

static void ek_phys2d_insert_leaf(ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, s32 proxy_id, bool moved, bool should_rotate) {
  ek_phys2d_tree_proxy_t *proxy = tree->proxies + proxy_id;
  ek_phys2d_tree_node_t leaf = ek_phys2d_make_leaf_node(aabb, proxy_id, proxy->user_data, moved);

  if (ek_phys2d_node_is_empty(tree->nodes + EK_PHYS2D_ROOT_NODE)) {
    tree->nodes[EK_PHYS2D_ROOT_NODE] = leaf;
    proxy->node = EK_PHYS2D_ROOT_NODE;
    return;
  }

  s32 sibling = ek_phys2d_find_best_sibling(tree, aabb);
  s32 pair = ek_phys2d_alloc_pair(tree);
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 *parents = tree->parents;

  nodes[pair]     = nodes[sibling];
  nodes[pair + 1] = leaf;
  parents[pair]     = sibling;
  parents[pair + 1] = sibling;
  ek_phys2d_link_children(tree, pair);
  proxy->node = pair + 1;

  nodes[sibling] = ek_phys2d_make_internal_node(nodes, pair);
  if (!ek_phys2d_node_ordered(nodes, sibling) || !ek_phys2d_node_ordered(nodes, pair)) {
    tree->dfs_ordered = false;
  }

  s32 idx = sibling;
  while (idx != EK_PHYS2D_NULL_INDEX) {
    if (should_rotate) ek_phys2d_rotate_nodes(tree, idx);
    nodes[idx] = ek_phys2d_make_internal_node(nodes, ek_phys2d_node_child(nodes + idx));
    idx = parents[idx];
  }
}

static void ek_phys2d_remove_leaf(ek_phys2d_tree_t *tree, s32 proxy_id) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 *parents = tree->parents;
  s32 leaf = tree->proxies[proxy_id].node;
  EK_ASSERT(leaf >= 0 && leaf < tree->node_end);
  EK_ASSERT(ek_phys2d_node_is_leaf(nodes + leaf) && ek_phys2d_node_proxy(nodes + leaf) == proxy_id);

  if (leaf == EK_PHYS2D_ROOT_NODE) {
    nodes[EK_PHYS2D_ROOT_NODE] = ek_phys2d_make_empty_node();
    return;
  }

  s32 parent = parents[leaf];
  nodes[parent] = nodes[leaf ^ 1];
  ek_phys2d_link_children(tree, parent);
  ek_phys2d_free_pair(tree, leaf & ~1);

  s32 idx = parents[parent];
  while (idx != EK_PHYS2D_NULL_INDEX) {
    nodes[idx] = ek_phys2d_make_internal_node(nodes, ek_phys2d_node_child(nodes + idx));
    idx = parents[idx];
  }
}

s32 ek_phys2d_tree_create_proxy_internal(ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, u64 category_bits, u64 user_data, bool mark_moved) {
  s32 id = ek_phys2d_alloc_proxy(tree);
  if (id == EK_PHYS2D_NULL_INDEX) return EK_PHYS2D_NULL_INDEX;
  tree->proxies[id].category_bits = category_bits;
  tree->proxies[id].user_data = user_data;
  ek_phys2d_insert_leaf(tree, aabb, id, mark_moved, true);
  return id;
}

s32 ek_phys2d_tree_create_proxy(ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, u64 category_bits, u64 user_data) {
  return ek_phys2d_tree_create_proxy_internal(tree, aabb, category_bits, user_data, false);
}

void ek_phys2d_tree_destroy_proxy(ek_phys2d_tree_t *tree, s32 proxy_id) {
  ek_phys2d_remove_leaf(tree, proxy_id);
  ek_phys2d_free_proxy(tree, proxy_id);
}

void ek_phys2d_tree_move_proxy_internal(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb, bool mark_moved) {
  ek_phys2d_remove_leaf(tree, proxy_id);
  ek_phys2d_insert_leaf(tree, aabb, proxy_id, mark_moved, false);
}

void ek_phys2d_tree_move_proxy(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb) {
  ek_phys2d_tree_move_proxy_internal(tree, proxy_id, aabb, false);
}

void ek_phys2d_tree_enlarge_proxy(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  const s32 *parents = tree->parents;
  s32 idx = tree->proxies[proxy_id].node;
  ek_phys2d_tree_node_t *node = nodes + idx;
  node->aabb = aabb;
  node->flag_idx |= EK_PHYS2D_MOVED_NODE;

  idx = parents[idx];
  while (idx != EK_PHYS2D_NULL_INDEX) {
    node = nodes + idx;
    bool changed = ek_phys2d_enlarge_aabb(&node->aabb, aabb);
    node->flag_idx |= EK_PHYS2D_MOVED_NODE;
    idx = parents[idx];
    if (!changed) break;
  }
  while (idx != EK_PHYS2D_NULL_INDEX) {
    node = nodes + idx;
    if (node->flag_idx & EK_PHYS2D_MOVED_NODE) break;
    node->flag_idx |= EK_PHYS2D_MOVED_NODE;
    idx = parents[idx];
  }
}

void ek_phys2d_tree_set_category_bits(ek_phys2d_tree_t *tree, s32 proxy_id, u64 category_bits) {
  tree->proxies[proxy_id].category_bits = category_bits;
}

u64 ek_phys2d_tree_get_category_bits(const ek_phys2d_tree_t *tree, s32 proxy_id) {
  return tree->proxies[proxy_id].category_bits;
}

ek_phys2d_aabb_t ek_phys2d_tree_get_aabb(const ek_phys2d_tree_t *tree, s32 proxy_id) {
  return tree->nodes[tree->proxies[proxy_id].node].aabb;
}

ek_phys2d_aabb_t ek_phys2d_tree_get_root_bounds(const ek_phys2d_tree_t *tree) {
  if (!tree || tree->proxy_count == 0) return (ek_phys2d_aabb_t){ 0 };
  return tree->nodes[EK_PHYS2D_ROOT_NODE].aabb;
}

u64 ek_phys2d_tree_get_byte_count(const ek_phys2d_tree_t *tree) {
  if (!tree) return 0u;
  return sizeof(ek_phys2d_tree_t) +
         2ull * (u64)tree->node_capacity * sizeof(ek_phys2d_tree_node_t) +
         (u64)tree->node_capacity * sizeof(s32) +
         (u64)tree->proxy_capacity * (sizeof(ek_phys2d_tree_proxy_t) + sizeof(s32) + sizeof(ek_phys2d_tree_node_t) + sizeof(ek_vec2_t));
}

u64 ek_phys2d_tree_get_user_data(const ek_phys2d_tree_t *tree, s32 proxy_id) {
  return tree->proxies[proxy_id].user_data;
}

u32 ek_phys2d_tree_get_height(const ek_phys2d_tree_t *tree) {
  return (u32)ek_phys2d_node_height(tree->nodes + EK_PHYS2D_ROOT_NODE);
}

u32 ek_phys2d_tree_get_proxy_count(const ek_phys2d_tree_t *tree) {
  return (u32)tree->proxy_count;
}

f32 ek_phys2d_tree_get_area_ratio(const ek_phys2d_tree_t *tree) {
  if (tree->proxy_count == 0) return 0.0f;
  f32 root_area = ek_phys2d_aabb_perimeter(tree->nodes[EK_PHYS2D_ROOT_NODE].aabb);
  if (root_area <= 0.0f) return 0.0f;
  f32 internal = 0.0f;
  for (s32 i = 2; i < tree->node_end; i++) {
    if (!ek_phys2d_node_is_leaf(tree->nodes + i)) {
      internal += ek_phys2d_aabb_perimeter(tree->nodes[i].aabb);
    }
  }
  return internal / root_area;
}

bool ek_phys2d_tree_has_moved(const ek_phys2d_tree_t *tree) {
  return ek_phys2d_node_is_moved(tree->nodes + EK_PHYS2D_ROOT_NODE);
}

bool ek_phys2d_tree_needs_rebuild(const ek_phys2d_tree_t *tree) {
  return ek_phys2d_node_is_moved(tree->nodes + EK_PHYS2D_ROOT_NODE) || !tree->dfs_ordered;
}

void ek_phys2d_tree_mark_moved_serial(ek_phys2d_tree_t *tree, s32 proxy_id) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  const s32 *parents = tree->parents;
  s32 idx = tree->proxies[proxy_id].node;
  while (idx != EK_PHYS2D_NULL_INDEX) {
    nodes[idx].flag_idx |= EK_PHYS2D_MOVED_NODE;
    idx = parents[idx];
  }
}

u32 ek_phys2d_tree_gather_moved(const ek_phys2d_tree_t *tree, s32 *out_proxies) {
  if (!tree || tree->proxy_count == 0) return 0u;
  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  const ek_phys2d_tree_node_t *root = nodes + EK_PHYS2D_ROOT_NODE;
  if (!ek_phys2d_node_is_moved(root)) return 0u;
  if (ek_phys2d_node_is_leaf(root)) {
    out_proxies[0] = ek_phys2d_node_proxy(root);
    return 1u;
  }
  u32 count = 0u;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ek_phys2d_node_child(root);
  while (sp > 0u) {
    s32 pair = stack[--sp];
    for (s32 i = 0; i < 2; i++) {
      const ek_phys2d_tree_node_t *n = nodes + pair + i;
      if (!ek_phys2d_node_is_moved(n)) continue;
      if (ek_phys2d_node_is_leaf(n)) out_proxies[count++] = ek_phys2d_node_proxy(n);
      else if (sp < EK_PHYS2D_TREE_STACK_SIZE) stack[sp++] = ek_phys2d_node_child(n);
    }
  }
  return count;
}

void ek_phys2d_tree_validate(const ek_phys2d_tree_t *tree) {
  if (!tree || tree->proxy_count == 0) return;
  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  const ek_phys2d_tree_node_t *root = nodes + EK_PHYS2D_ROOT_NODE;
  EK_ASSERT(tree->parents[EK_PHYS2D_ROOT_NODE] == EK_PHYS2D_NULL_INDEX);
  if (ek_phys2d_node_is_leaf(root)) {
    s32 pid = ek_phys2d_node_proxy(root);
    EK_ASSERT(pid >= 0 && pid < tree->proxy_capacity && tree->proxies[pid].node == EK_PHYS2D_ROOT_NODE);
    return;
  }
  u32 leaves = 0u;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = EK_PHYS2D_ROOT_NODE;
  while (sp > 0u) {
    s32 idx = stack[--sp];
    const ek_phys2d_tree_node_t *n = nodes + idx;
    if (ek_phys2d_node_is_leaf(n)) {
      s32 pid = ek_phys2d_node_proxy(n);
      EK_ASSERT(pid >= 0 && pid < tree->proxy_capacity && tree->proxies[pid].node == idx);
      leaves++;
    } else {
      s32 pair = ek_phys2d_node_child(n);
      EK_ASSERT((pair & 1) == 0 && pair >= 2 && pair + 1 < tree->node_end);
      EK_ASSERT(tree->parents[pair] == idx && tree->parents[pair + 1] == idx);
      EK_ASSERT(ek_phys2d_aabb_contains(n->aabb, nodes[pair].aabb));
      EK_ASSERT(ek_phys2d_aabb_contains(n->aabb, nodes[pair + 1].aabb));
      if (sp + 2u <= EK_PHYS2D_TREE_STACK_SIZE) {
        stack[sp++] = pair;
        stack[sp++] = pair + 1;
      }
    }
  }
  EK_ASSERT((s32)leaves == tree->proxy_count);
}

void ek_phys2d_tree_mark_moved_atomic(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  const s32 *parents = tree->parents;
  s32 idx = tree->proxies[proxy_id].node;
  nodes[idx].aabb = aabb;
  sp_atomic_u32_store(&nodes[idx].flag_idx, nodes[idx].flag_idx | EK_PHYS2D_MOVED_NODE, SP_ATOMIC_RELEASE);

  idx = parents[idx];
  while (idx != EK_PHYS2D_NULL_INDEX) {
    sp_atomic_u32_t *fi = &nodes[idx].flag_idx;
    if (sp_atomic_u32_load(fi, SP_ATOMIC_RELAXED) & EK_PHYS2D_MOVED_NODE) break;
    u32 prev = ek_phys_atomic_u32_or(fi, EK_PHYS2D_MOVED_NODE);
    if (prev & EK_PHYS2D_MOVED_NODE) break;
    idx = parents[idx];
  }
}

void ek_phys2d_tree_clear_moved(ek_phys2d_tree_t *tree) {
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  ek_phys2d_tree_node_t *root = nodes + EK_PHYS2D_ROOT_NODE;
  if (!ek_phys2d_node_is_moved(root)) return;
  root->flag_idx &= ~EK_PHYS2D_MOVED_NODE;
  if (ek_phys2d_node_is_leaf(root)) return;

  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ek_phys2d_node_child(root);
  while (sp > 0u) {
    s32 pair = stack[--sp];
    for (s32 i = 0; i < 2; i++) {
      ek_phys2d_tree_node_t *n = nodes + pair + i;
      if (n->flag_idx & EK_PHYS2D_MOVED_NODE) {
        n->flag_idx &= ~EK_PHYS2D_MOVED_NODE;
        if (!ek_phys2d_node_is_leaf(n) && sp < EK_PHYS2D_TREE_STACK_SIZE) {
          stack[sp++] = ek_phys2d_node_child(n);
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// DFS-ordered branchless SIMD linear refit

static void ek_phys2d_refit_subtree(ek_phys2d_tree_node_t *nodes, s32 root_idx) {
  ek_phys2d_tree_node_t *root = nodes + root_idx;
  if (ek_phys2d_node_is_leaf(root) || !ek_phys2d_node_is_moved(root)) return;

  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ~root_idx;
  stack[sp++] = ek_phys2d_node_child(root);
  stack[sp++] = ek_phys2d_node_child(root) + 1;

  while (sp > 0u) {
    s32 item = stack[--sp];
    if (item < 0) {
      ek_phys2d_tree_node_t *n = nodes + ~item;
      s32 pair = ek_phys2d_node_child(n);
      n->aabb = ek_phys2d_aabb_union(nodes[pair].aabb, nodes[pair + 1].aabb);
      continue;
    }
    ek_phys2d_tree_node_t *n = nodes + item;
    if (ek_phys2d_node_is_leaf(n) || !ek_phys2d_node_is_moved(n)) continue;
    if (sp + 3u <= EK_PHYS2D_TREE_STACK_SIZE) {
      s32 pair = ek_phys2d_node_child(n);
      stack[sp++] = ~item;
      stack[sp++] = pair;
      stack[sp++] = pair + 1;
    }
  }
}

void ek_phys2d_tree_refit(ek_phys2d_tree_t *tree) {
  if (!ek_phys2d_tree_has_moved(tree)) return;
  ek_phys2d_tree_node_t *nodes = tree->nodes;
  if (!tree->dfs_ordered) {
    ek_phys2d_refit_subtree(nodes, EK_PHYS2D_ROOT_NODE);
    return;
  }

  for (s32 pair = tree->node_end - 2; pair >= 0; pair -= 2) {
    ek_phys2d_tree_node_t *n = nodes + pair;
    u32 f1 = n[0].flag_idx;
    u32 f2 = n[1].flag_idx;
    if (((f1 | f2) & EK_PHYS2D_MOVED_NODE) == 0u) continue;
    bool r1 = (f1 & (EK_PHYS2D_LEAF_NODE | EK_PHYS2D_MOVED_NODE)) == EK_PHYS2D_MOVED_NODE;
    bool r2 = (f2 & (EK_PHYS2D_LEAF_NODE | EK_PHYS2D_MOVED_NODE)) == EK_PHYS2D_MOVED_NODE;
    s32 c1 = r1 ? (s32)(f1 & EK_PHYS2D_NODE_INDEX_MASK) : pair;
    s32 c2 = r2 ? (s32)(f2 & EK_PHYS2D_NODE_INDEX_MASK) : pair;
    ek_phys2d_store_aabbv(&n[0].aabb, ek_phys2d_union_pair_v(nodes + c1), r1);
    ek_phys2d_store_aabbv(&n[1].aabb, ek_phys2d_union_pair_v(nodes + c2), r2);
  }
}

// ---------------------------------------------------------------------------
// Partial DFS Rebuild (Hoare median split on longest centroid axis)

static s32 ek_phys2d_partition_mid(s32 *indices, ek_vec2_t *centers, s32 count) {
  if (count <= 2) return count / 2;
  ek_vec2_t lo = centers[0], hi = centers[0];
  for (s32 i = 1; i < count; i++) {
    lo = ek_phys2d_vec2_min(lo, centers[i]);
    hi = ek_phys2d_vec2_max(hi, centers[i]);
  }
  f32 dx = hi.x - lo.x, dy = hi.y - lo.y;
  s32 i1 = 0, i2 = count;
  if (dx > dy) {
    f32 pivot = 0.5f * (lo.x + hi.x);
    while (i1 < i2) {
      while (i1 < i2 && centers[i1].x < pivot) i1++;
      while (i1 < i2 && centers[i2 - 1].x >= pivot) i2--;
      if (i1 < i2) {
        s32 ti = indices[i1]; indices[i1] = indices[i2 - 1]; indices[i2 - 1] = ti;
        ek_vec2_t tc = centers[i1]; centers[i1] = centers[i2 - 1]; centers[i2 - 1] = tc;
        i1++; i2--;
      }
    }
  } else {
    f32 pivot = 0.5f * (lo.y + hi.y);
    while (i1 < i2) {
      while (i1 < i2 && centers[i1].y < pivot) i1++;
      while (i1 < i2 && centers[i2 - 1].y >= pivot) i2--;
      if (i1 < i2) {
        s32 ti = indices[i1]; indices[i1] = indices[i2 - 1]; indices[i2 - 1] = ti;
        ek_vec2_t tc = centers[i1]; centers[i1] = centers[i2 - 1]; centers[i2 - 1] = tc;
        i1++; i2--;
      }
    }
  }
  return (i1 > 0 && i1 < count) ? i1 : count / 2;
}

typedef struct { s32 node_idx, pair, child_count, start_idx, split_idx, end_idx; } ek_phys2d_rebuild_item_t;
typedef struct { s32 old_pair, new_idx; } ek_phys2d_copy_item_t;

static inline s32 ek_phys2d_bump_pair(ek_phys2d_tree_t *tree, s32 parent) {
  s32 pair = tree->node_end;
  EK_ASSERT(pair + 2 <= tree->node_capacity);
  tree->node_end += 2;
  tree->parents[pair]     = parent;
  tree->parents[pair + 1] = parent;
  return pair;
}

static inline void ek_phys2d_set_child(ek_phys2d_tree_node_t *n, s32 pair) {
  n->flag_idx = (n->flag_idx & ~EK_PHYS2D_NODE_INDEX_MASK) | (u32)pair;
}

static void ek_phys2d_copy_subtree(ek_phys2d_tree_t *tree, ek_phys2d_tree_node_t node, s32 new_idx) {
  const ek_phys2d_tree_node_t *old_nodes = tree->nodes;
  ek_phys2d_tree_node_t *new_nodes = tree->swap_nodes;
  ek_phys2d_tree_proxy_t *proxies = tree->proxies;

  if (ek_phys2d_node_is_leaf(&node)) {
    new_nodes[new_idx] = node;
    proxies[ek_phys2d_node_proxy(&node)].node = new_idx;
    return;
  }

  ek_phys2d_copy_item_t stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  s32 old_pair = ek_phys2d_node_child(&node);
  s32 new_pair = ek_phys2d_bump_pair(tree, new_idx);
  ek_phys2d_set_child(&node, new_pair);
  new_nodes[new_idx] = node;

  for (;;) {
    ek_phys2d_tree_node_t *pair = new_nodes + new_pair;
    pair[0] = old_nodes[old_pair];
    pair[1] = old_nodes[old_pair + 1];

    if (ek_phys2d_node_is_leaf(pair + 1)) {
      proxies[ek_phys2d_node_proxy(pair + 1)].node = new_pair + 1;
    } else {
      EK_ASSERT(sp < EK_PHYS2D_TREE_STACK_SIZE);
      stack[sp++] = (ek_phys2d_copy_item_t){ ek_phys2d_node_child(pair + 1), new_pair + 1 };
    }

    if (!ek_phys2d_node_is_leaf(pair)) {
      s32 left_idx = new_pair;
      old_pair = ek_phys2d_node_child(pair);
      new_pair = ek_phys2d_bump_pair(tree, left_idx);
      ek_phys2d_set_child(new_nodes + left_idx, new_pair);
      continue;
    }

    proxies[ek_phys2d_node_proxy(pair)].node = new_pair;
    if (sp == 0u) break;
    ek_phys2d_copy_item_t item = stack[--sp];
    old_pair = item.old_pair;
    new_pair = ek_phys2d_bump_pair(tree, item.new_idx);
    ek_phys2d_set_child(new_nodes + item.new_idx, new_pair);
  }
}

u32 ek_phys2d_tree_rebuild(ek_phys2d_tree_t *tree, bool full_build) {
  if (tree->proxy_count == 0) return 0u;
  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  const ek_phys2d_tree_node_t *root = nodes + EK_PHYS2D_ROOT_NODE;
  if (!full_build && !ek_phys2d_node_is_moved(root) && tree->dfs_ordered) return 0u;

  s32 *leaf_indices = tree->leaf_indices;
  ek_phys2d_tree_node_t *leaves = tree->leaf_nodes;
  ek_vec2_t *leaf_centers = tree->leaf_centers;

  s32 leaf_count = 0;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  if (!ek_phys2d_node_is_leaf(root) && (full_build || ek_phys2d_node_is_moved(root))) {
    stack[sp++] = ek_phys2d_node_child(root);
  } else {
    ek_phys2d_tree_node_t n = *root;
    n.flag_idx &= ~EK_PHYS2D_MOVED_NODE;
    leaf_indices[0] = 0;
    leaves[0] = n;
    leaf_centers[0] = ek_phys2d_aabb_center(n.aabb);
    leaf_count = 1;
  }

  while (sp > 0u) {
    s32 pair = stack[--sp];
    for (s32 i = 0; i < 2; i++) {
      ek_phys2d_tree_node_t n = nodes[pair + i];
      if (!ek_phys2d_node_is_leaf(&n) && (full_build || ek_phys2d_node_is_moved(&n))) {
        EK_ASSERT(sp < EK_PHYS2D_TREE_STACK_SIZE);
        stack[sp++] = ek_phys2d_node_child(&n);
        continue;
      }
      n.flag_idx &= ~EK_PHYS2D_MOVED_NODE;
      leaf_indices[leaf_count] = leaf_count;
      leaves[leaf_count] = n;
      leaf_centers[leaf_count] = ek_phys2d_aabb_center(n.aabb);
      leaf_count++;
    }
  }

  // Build dense DFS tree in swap_nodes
  ek_phys2d_tree_node_t *dst = tree->swap_nodes;
  tree->node_end = 2;
  dst[EK_PHYS2D_ROOT_NODE + 1] = ek_phys2d_make_empty_node();
  tree->parents[EK_PHYS2D_ROOT_NODE]     = EK_PHYS2D_NULL_INDEX;
  tree->parents[EK_PHYS2D_ROOT_NODE + 1] = EK_PHYS2D_NULL_INDEX;

  if (leaf_count == 1) {
    ek_phys2d_copy_subtree(tree, leaves[leaf_indices[0]], EK_PHYS2D_ROOT_NODE);
  } else {
    ek_phys2d_rebuild_item_t rstack[EK_PHYS2D_TREE_STACK_SIZE];
    u32 top = 0u;
    rstack[0] = (ek_phys2d_rebuild_item_t){
      .node_idx = EK_PHYS2D_ROOT_NODE,
      .pair = ek_phys2d_bump_pair(tree, EK_PHYS2D_ROOT_NODE),
      .child_count = -1,
      .start_idx = 0,
      .split_idx = ek_phys2d_partition_mid(leaf_indices, leaf_centers, leaf_count),
      .end_idx = leaf_count,
    };

    for (;;) {
      ek_phys2d_rebuild_item_t *it = rstack + top;
      it->child_count++;
      if (it->child_count == 2) {
        dst[it->node_idx] = ek_phys2d_make_internal_node(dst, it->pair);
        if (top == 0u) break;
        top--;
        continue;
      }
      s32 slot = it->child_count;
      s32 start = slot == 0 ? it->start_idx : it->split_idx;
      s32 end   = slot == 0 ? it->split_idx : it->end_idx;
      s32 cnt   = end - start;
      s32 nidx  = it->pair + slot;
      if (cnt == 1) {
        ek_phys2d_copy_subtree(tree, leaves[leaf_indices[start]], nidx);
        continue;
      }
      EK_ASSERT(top + 1u < EK_PHYS2D_TREE_STACK_SIZE);
      top++;
      rstack[top] = (ek_phys2d_rebuild_item_t){
        .node_idx = nidx,
        .pair = ek_phys2d_bump_pair(tree, nidx),
        .child_count = -1,
        .start_idx = start,
        .split_idx = start + ek_phys2d_partition_mid(leaf_indices + start, leaf_centers + start, cnt),
        .end_idx = end,
      };
    }
  }

  ek_phys2d_tree_node_t *tmp = tree->nodes;
  tree->nodes = tree->swap_nodes;
  tree->swap_nodes = tmp;
  tree->pair_free_list = EK_PHYS2D_NULL_INDEX;
  tree->dfs_ordered = true;
  return (u32)leaf_count;
}

// ---------------------------------------------------------------------------
// Queries: AABB Overlap, SAT Ray Cast, SAT Shape/Box Cast

ek_phys2d_tree_stats_t ek_phys2d_tree_query(const ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, u64 mask_bits,
                                    ek_phys2d_tree_query_cb_t *cb, void *ctx) {
  ek_phys2d_tree_stats_t stats = { 0 };
  if (tree->proxy_count == 0) return stats;

  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ek_phys2d_root_pair(nodes);
  ek_phys2d_aabbv_t boxv = ek_phys2d_load_aabbv(&aabb);

  while (sp > 0u) {
    s32 pair = stack[--sp];
    stats.node_visits++;
    for (s32 i = 0; i < 2; i++) {
      const ek_phys2d_tree_node_t *n = nodes + pair + i;
      if (ek_phys2d_overlap_node_v(boxv, n)) {
        if (ek_phys2d_node_is_leaf(n)) {
          s32 pid = ek_phys2d_node_proxy(n);
          const ek_phys2d_tree_proxy_t *p = tree->proxies + pid;
          if (p->category_bits & mask_bits) {
            stats.leaf_visits++;
            if (!cb(pid, p->user_data, ctx)) return stats;
          }
        } else if (sp < EK_PHYS2D_TREE_STACK_SIZE) {
          stack[sp++] = ek_phys2d_node_child(n);
        }
      }
    }
  }
  return stats;
}

ek_phys2d_tree_stats_t ek_phys2d_tree_ray_cast(const ek_phys2d_tree_t *tree, const ek_phys2d_ray_input_t *input, u64 mask_bits,
                                       ek_phys2d_tree_ray_cb_t *cb, void *ctx) {
  ek_phys2d_tree_stats_t stats = { 0 };
  if (tree->proxy_count == 0) return stats;

  ek_vec2_t p1 = input->origin;
  ek_vec2_t d = input->translation;
  ek_vec2_t r = ek_phys2d_normalize(d);
  ek_vec2_t v = ek_phys2d_cross_sv(1.0f, r);
  ek_vec2_t abs_v = { ek_absf(v.x), ek_absf(v.y) };

  f32 max_frac = input->max_fraction;
  ek_vec2_t p2 = ek_phys2d_mul_add(p1, max_frac, d);
  ek_phys2d_aabb_t seg_aabb = { ek_phys2d_vec2_min(p1, p2), ek_phys2d_vec2_max(p1, p2) };
  ek_phys2d_aabbv_t boxv = ek_phys2d_load_aabbv(&seg_aabb);

  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ek_phys2d_root_pair(nodes);
  ek_phys2d_ray_input_t sub = *input;

  while (sp > 0u) {
    s32 pair = stack[--sp];
    stats.node_visits++;

    const ek_phys2d_tree_node_t *hits[2];
    bool is_leaf[2];
    u32 hit_count = 0u;
    for (s32 i = 0; i < 2; i++) {
      const ek_phys2d_tree_node_t *n = nodes + pair + i;
      if (!ek_phys2d_overlap_node_v(boxv, n)) continue;
      ek_vec2_t c = ek_phys2d_aabb_center(n->aabb);
      ek_vec2_t h = { 0.5f * (n->aabb.upper.x - n->aabb.lower.x), 0.5f * (n->aabb.upper.y - n->aabb.lower.y) };
      if (ek_vec2_dot(abs_v, h) < ek_absf(ek_vec2_dot(v, ek_vec2_sub(p1, c)))) continue;
      is_leaf[hit_count] = ek_phys2d_node_is_leaf(n);
      hits[hit_count++] = n;
    }

    if (hit_count == 2u && !is_leaf[0] && !is_leaf[1]) {
      f32 d1 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(hits[0]->aabb), p1);
      f32 d2 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(hits[1]->aabb), p1);
      if (d1 < d2) {
        const ek_phys2d_tree_node_t *tmp = hits[0]; hits[0] = hits[1]; hits[1] = tmp;
      }
    }

    for (u32 i = 0u; i < hit_count; i++) {
      if (is_leaf[i]) {
        s32 pid = ek_phys2d_node_proxy(hits[i]);
        const ek_phys2d_tree_proxy_t *p = tree->proxies + pid;
        if ((p->category_bits & mask_bits) == 0ull) continue;
        sub.max_fraction = max_frac;
        f32 val = cb(&sub, pid, p->user_data, ctx);
        stats.leaf_visits++;
        if (val == 0.0f) return stats;
        if (val > 0.0f && val <= max_frac) {
          max_frac = val;
          p2 = ek_phys2d_mul_add(p1, max_frac, d);
          seg_aabb = (ek_phys2d_aabb_t){ ek_phys2d_vec2_min(p1, p2), ek_phys2d_vec2_max(p1, p2) };
          boxv = ek_phys2d_load_aabbv(&seg_aabb);
        }
      } else if (sp < EK_PHYS2D_TREE_STACK_SIZE) {
        stack[sp++] = ek_phys2d_node_child(hits[i]);
      }
    }
  }
  return stats;
}

ek_phys2d_tree_stats_t ek_phys2d_tree_shape_cast(const ek_phys2d_tree_t *tree, const ek_phys2d_shape_cast_input_t *input, u64 mask_bits,
                                         ek_phys2d_tree_shape_cb_t *cb, void *ctx) {
  ek_phys2d_tree_stats_t stats = { 0 };
  if (tree->proxy_count == 0 || input->proxy.count == 0u) return stats;

  ek_phys2d_aabb_t orig = { input->proxy.points[0], input->proxy.points[0] };
  for (u32 i = 1u; i < input->proxy.count; i++) {
    orig.lower = ek_phys2d_vec2_min(orig.lower, input->proxy.points[i]);
    orig.upper = ek_phys2d_vec2_max(orig.upper, input->proxy.points[i]);
  }
  f32 rad = input->proxy.radius;
  orig.lower.x -= rad; orig.lower.y -= rad;
  orig.upper.x += rad; orig.upper.y += rad;

  ek_vec2_t p1 = ek_phys2d_aabb_center(orig);
  ek_vec2_t ext = { 0.5f * (orig.upper.x - orig.lower.x), 0.5f * (orig.upper.y - orig.lower.y) };
  ek_vec2_t v = ek_phys2d_cross_sv(1.0f, input->translation);
  ek_vec2_t abs_v = { ek_absf(v.x), ek_absf(v.y) };

  f32 max_frac = input->max_fraction;
  ek_vec2_t t = ek_vec2_scale(input->translation, max_frac);
  ek_phys2d_aabb_t total = {
    ek_phys2d_vec2_min(orig.lower, ek_vec2_add(orig.lower, t)),
    ek_phys2d_vec2_max(orig.upper, ek_vec2_add(orig.upper, t)),
  };
  ek_phys2d_aabbv_t boxv = ek_phys2d_load_aabbv(&total);

  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ek_phys2d_root_pair(nodes);
  ek_phys2d_shape_cast_input_t sub = *input;

  while (sp > 0u) {
    s32 pair = stack[--sp];
    stats.node_visits++;

    const ek_phys2d_tree_node_t *hits[2];
    bool is_leaf[2];
    u32 hit_count = 0u;
    for (s32 i = 0; i < 2; i++) {
      const ek_phys2d_tree_node_t *n = nodes + pair + i;
      if (!ek_phys2d_overlap_node_v(boxv, n)) continue;
      ek_vec2_t c = ek_phys2d_aabb_center(n->aabb);
      ek_vec2_t h = { 0.5f * (n->aabb.upper.x - n->aabb.lower.x) + ext.x,
                      0.5f * (n->aabb.upper.y - n->aabb.lower.y) + ext.y };
      if (ek_vec2_dot(abs_v, h) < ek_absf(ek_vec2_dot(v, ek_vec2_sub(p1, c)))) continue;
      is_leaf[hit_count] = ek_phys2d_node_is_leaf(n);
      hits[hit_count++] = n;
    }

    if (hit_count == 2u && !is_leaf[0] && !is_leaf[1]) {
      f32 d1 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(hits[0]->aabb), p1);
      f32 d2 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(hits[1]->aabb), p1);
      if (d1 < d2) {
        const ek_phys2d_tree_node_t *tmp = hits[0]; hits[0] = hits[1]; hits[1] = tmp;
      }
    }

    for (u32 i = 0u; i < hit_count; i++) {
      if (is_leaf[i]) {
        s32 pid = ek_phys2d_node_proxy(hits[i]);
        const ek_phys2d_tree_proxy_t *p = tree->proxies + pid;
        if ((p->category_bits & mask_bits) == 0ull) continue;
        sub.max_fraction = max_frac;
        f32 val = cb(&sub, pid, p->user_data, ctx);
        stats.leaf_visits++;
        if (val == 0.0f) return stats;
        if (val > 0.0f && val < max_frac) {
          max_frac = val;
          t = ek_vec2_scale(input->translation, max_frac);
          total.lower = ek_phys2d_vec2_min(orig.lower, ek_vec2_add(orig.lower, t));
          total.upper = ek_phys2d_vec2_max(orig.upper, ek_vec2_add(orig.upper, t));
          boxv = ek_phys2d_load_aabbv(&total);
        }
      } else if (sp < EK_PHYS2D_TREE_STACK_SIZE) {
        stack[sp++] = ek_phys2d_node_child(hits[i]);
      }
    }
  }
  return stats;
}

ek_phys2d_tree_stats_t ek_phys2d_tree_box_cast(const ek_phys2d_tree_t *tree, const ek_phys2d_box_cast_input_t *input, u64 mask_bits,
                                       ek_phys2d_tree_box_cb_t *cb, void *ctx) {
  ek_phys2d_tree_stats_t stats = { 0 };
  if (!tree || !input || !cb || tree->proxy_count == 0) return stats;

  ek_phys2d_aabb_t orig = input->box;
  ek_vec2_t p1 = ek_phys2d_aabb_center(orig);
  ek_vec2_t ext = { 0.5f * (orig.upper.x - orig.lower.x), 0.5f * (orig.upper.y - orig.lower.y) };
  ek_vec2_t v = ek_phys2d_cross_sv(1.0f, input->translation);
  ek_vec2_t abs_v = { ek_absf(v.x), ek_absf(v.y) };

  f32 max_frac = input->max_fraction;
  ek_vec2_t t = ek_vec2_scale(input->translation, max_frac);
  ek_phys2d_aabb_t total = {
    ek_phys2d_vec2_min(orig.lower, ek_vec2_add(orig.lower, t)),
    ek_phys2d_vec2_max(orig.upper, ek_vec2_add(orig.upper, t)),
  };
  ek_phys2d_aabbv_t boxv = ek_phys2d_load_aabbv(&total);

  const ek_phys2d_tree_node_t *nodes = tree->nodes;
  s32 stack[EK_PHYS2D_TREE_STACK_SIZE];
  u32 sp = 0u;
  stack[sp++] = ek_phys2d_root_pair(nodes);
  ek_phys2d_box_cast_input_t sub = *input;

  while (sp > 0u) {
    s32 pair = stack[--sp];
    stats.node_visits++;

    const ek_phys2d_tree_node_t *hits[2];
    bool is_leaf[2];
    u32 hit_count = 0u;
    for (s32 i = 0; i < 2; i++) {
      const ek_phys2d_tree_node_t *n = nodes + pair + i;
      if (!ek_phys2d_overlap_node_v(boxv, n)) continue;
      ek_vec2_t c = ek_phys2d_aabb_center(n->aabb);
      ek_vec2_t h = { 0.5f * (n->aabb.upper.x - n->aabb.lower.x) + ext.x,
                      0.5f * (n->aabb.upper.y - n->aabb.lower.y) + ext.y };
      if (ek_vec2_dot(abs_v, h) < ek_absf(ek_vec2_dot(v, ek_vec2_sub(p1, c)))) continue;
      is_leaf[hit_count] = ek_phys2d_node_is_leaf(n);
      hits[hit_count++] = n;
    }

    if (hit_count == 2u && !is_leaf[0] && !is_leaf[1]) {
      f32 d1 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(hits[0]->aabb), p1);
      f32 d2 = ek_phys2d_dist_sq(ek_phys2d_aabb_center(hits[1]->aabb), p1);
      if (d1 < d2) {
        const ek_phys2d_tree_node_t *tmp = hits[0]; hits[0] = hits[1]; hits[1] = tmp;
      }
    }

    for (u32 i = 0u; i < hit_count; i++) {
      if (is_leaf[i]) {
        s32 pid = ek_phys2d_node_proxy(hits[i]);
        const ek_phys2d_tree_proxy_t *p = tree->proxies + pid;
        if ((p->category_bits & mask_bits) == 0ull) continue;
        sub.max_fraction = max_frac;
        f32 val = cb(&sub, pid, p->user_data, ctx);
        stats.leaf_visits++;
        if (val == 0.0f) return stats;
        if (val > 0.0f && val < max_frac) {
          max_frac = val;
          t = ek_vec2_scale(input->translation, max_frac);
          total.lower = ek_phys2d_vec2_min(orig.lower, ek_vec2_add(orig.lower, t));
          total.upper = ek_phys2d_vec2_max(orig.upper, ek_vec2_add(orig.upper, t));
          boxv = ek_phys2d_load_aabbv(&total);
        }
      } else if (sp < EK_PHYS2D_TREE_STACK_SIZE) {
        stack[sp++] = ek_phys2d_node_child(hits[i]);
      }
    }
  }
  return stats;
}
