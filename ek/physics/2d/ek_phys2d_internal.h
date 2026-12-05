#ifndef EK_PHYS2D_INTERNAL_H
#define EK_PHYS2D_INTERNAL_H

#include "physics/ek_physics_common.h"
#include "physics/2d/ek_phys2d.h"

#define EK_PHYS2D_NULL_INDEX (-1)
#define EK_PHYS2D_TREE_STACK_SIZE 512u
#define EK_PHYS2D_CANDIDATE_BATCH 32u
#define EK_PHYS2D_CROSS_SEED_COUNT 64u

// Scale-dependent constants derived from world->length_units_per_meter (L).
#define EK_PHYS2D_SLOP(L)                (0.005f * (L))
#define EK_PHYS2D_SPECULATIVE_DIST(L)    (4.0f * EK_PHYS2D_SLOP(L))
#define EK_PHYS2D_RECYCLE_DIST(L)        (10.0f * EK_PHYS2D_SLOP(L))
#define EK_PHYS2D_RECYCLE_COS_ANGLE      0.98f
#define EK_PHYS2D_MAX_AABB_MARGIN(L)     (0.05f * (L))
#define EK_PHYS2D_AABB_MARGIN_FRACTION   0.125f
#define EK_PHYS2D_MAX_ROTATION           (0.25f * EK_PI)
#define EK_PHYS2D_TIME_TO_SLEEP          0.5f
#define EK_PHYS2D_HUGE(L)                (100000.0f * (L))
#define EK_PHYS2D_CORE_FRACTION          0.25f
#define EK_PHYS2D_TOI_RIGID_SEP(L)       (0.01f * EK_PHYS2D_SLOP(L))
#define EK_PHYS2D_TOI_RIGID_SEP_LIMIT(L) (-EK_PHYS2D_SLOP(L))

// Feature ID packing for 2D contact manifolds.
#define EK_PHYS2D_MAKE_ID(a, b) ((u16)(((u32)(a) << 8u) | (u32)(b)))

// ---------------------------------------------------------------------------
// Slab-backed contiguous bucket arrays (zero malloc, 100% arena-resident)

#define EK_PHYS2D_BUCKET(T) struct { T *data; u32 count; u32 cap; }

static inline void ek_phys2d_bucket_grow(ek_phys_slab_t *slab, void **data, u32 *cap, u32 elem_size, u32 needed) {
  if (needed <= *cap) return;
  u32 new_cap = *cap ? *cap * 2u : 8u;
  while (new_cap < needed) new_cap *= 2u;
  u64 old_bytes = 0, new_bytes = 0;
  bool ok1 = ek_mul_ok((u64)(*cap), (u64)elem_size, &old_bytes);
  bool ok2 = ek_mul_ok((u64)new_cap, (u64)elem_size, &new_bytes);
  EK_ASSERT(ok1 && ok2);
  (void)ok1;
  (void)ok2;
  u32 cls = ek_phys_slab_class(new_bytes);
  u64 block_bytes = 1ull << (cls + EK_PHYS_SLAB_MIN_SHIFT);
  *data = ek_phys_slab_realloc(slab, *data, old_bytes, block_bytes);
  *cap = (u32)(block_bytes / (u64)elem_size);
}

#define EK_PHYS2D_BUCKET_RESERVE(slab, b, n) \
  ek_phys2d_bucket_grow((slab), (void **)&(b).data, &(b).cap, (u32)sizeof((b).data[0]), (n))

#define EK_PHYS2D_BUCKET_PUSH(slab, b, val)                                                                 \
  do {                                                                                                  \
    if ((b).count >= (b).cap) {                                                                         \
      ek_phys2d_bucket_grow((slab), (void **)&(b).data, &(b).cap, (u32)sizeof((b).data[0]), (b).count + 1u);\
    }                                                                                                   \
    (b).data[(b).count++] = (val);                                                                      \
  } while (0)

#define EK_PHYS2D_BUCKET_FREE(slab, b)                                                                      \
  do {                                                                                                  \
    if ((b).data) {                                                                                     \
      ek_phys_slab_free((slab), (b).data, (u64)(b).cap * sizeof((b).data[0]));                          \
      (b).data = NULL;                                                                                  \
      (b).count = 0u;                                                                                   \
      (b).cap = 0u;                                                                                     \
    }                                                                                                   \
  } while (0)

// ---------------------------------------------------------------------------
// 32B Sibling-Pair Dynamic Tree (2 siblings = 1 exact 64B cache line)

#define EK_PHYS2D_MOVED_NODE      (1u << 30u)
#define EK_PHYS2D_LEAF_NODE       (1u << 31u)
#define EK_PHYS2D_NODE_INDEX_MASK (0xFFFFFFFFu & ~(EK_PHYS2D_MOVED_NODE | EK_PHYS2D_LEAF_NODE))
#define EK_PHYS2D_EMPTY_NODE      (EK_PHYS2D_NODE_INDEX_MASK | EK_PHYS2D_LEAF_NODE)
#define EK_PHYS2D_ROOT_NODE       0

typedef struct {
  ek_phys2d_aabb_t aabb;        // 16 B
  u64 padding;              //  8 B
  sp_atomic_u32_t flag_idx; //  4 B: bit 31=leaf, bit 30=moved, bits 0..29=left_pair or proxy_id
  union {
    s32 height;             // internal node height (leaf == 0)
    s32 shape_index;        // leaf shape index
  };                        //  4 B
} ek_phys2d_tree_node_t;

_Static_assert(sizeof(ek_phys2d_tree_node_t) == 32u, "ek_phys2d_tree_node_t must be 32B (2 siblings / 64B cache line)");

typedef struct {
  u64 user_data;
  u64 category_bits;
  s32 node;
  s32 next;
} ek_phys2d_tree_proxy_t;

_Static_assert(sizeof(ek_phys2d_tree_proxy_t) == 24u, "ek_phys2d_tree_proxy_t must be 24B");

struct ek_phys2d_tree {
  ek_phys2d_tree_node_t *nodes;
  ek_phys2d_tree_node_t *swap_nodes;
  s32 *parents;
  ek_phys2d_tree_proxy_t *proxies;
  // Rebuild scratch arrays (allocated once in world/tree arena)
  s32 *leaf_indices;
  ek_phys2d_tree_node_t *leaf_nodes;
  ek_phys2d_aabb_t *leaf_boxes;
  ek_vec2_t *leaf_centers;
  s32 *bin_indices;
  s32 node_end;
  s32 node_capacity;
  s32 pair_free_list;
  s32 proxy_count;
  s32 proxy_capacity;
  s32 proxy_free_list;
  bool dfs_ordered;
};

EK_PHYS_INLINE bool ek_phys2d_node_is_leaf(const ek_phys2d_tree_node_t *n)  { return (n->flag_idx & EK_PHYS2D_LEAF_NODE) == EK_PHYS2D_LEAF_NODE; }
EK_PHYS_INLINE bool ek_phys2d_node_is_moved(const ek_phys2d_tree_node_t *n) { return (n->flag_idx & EK_PHYS2D_MOVED_NODE) == EK_PHYS2D_MOVED_NODE; }
EK_PHYS_INLINE bool ek_phys2d_node_is_empty(const ek_phys2d_tree_node_t *n) { return n->flag_idx == EK_PHYS2D_EMPTY_NODE; }
EK_PHYS_INLINE s32  ek_phys2d_node_child(const ek_phys2d_tree_node_t *n)    { return (s32)(n->flag_idx & EK_PHYS2D_NODE_INDEX_MASK); }
EK_PHYS_INLINE s32  ek_phys2d_node_proxy(const ek_phys2d_tree_node_t *n)    { return (s32)(n->flag_idx & EK_PHYS2D_NODE_INDEX_MASK); }

// 2D AABB SIMD helpers matching Box2D's simd.h
#if defined(EK_PHYS_SIMD_SSE2)
typedef __m128 ek_phys2d_aabbv_t;
EK_PHYS_INLINE ek_phys2d_aabbv_t ek_phys2d_load_aabbv(const ek_phys2d_aabb_t *a) { return _mm_loadu_ps(&a->lower.x); }
EK_PHYS_INLINE bool ek_phys2d_overlap_node_v(ek_phys2d_aabbv_t av, const ek_phys2d_tree_node_t *n) {
  __m128 bv = _mm_loadu_ps(&n->aabb.lower.x);
  __m128 t1 = _mm_movelh_ps(av, bv);
  __m128 t2 = _mm_movehl_ps(av, bv);
  return _mm_movemask_ps(_mm_cmple_ps(t1, t2)) == 0xF;
}
EK_PHYS_INLINE ek_phys2d_aabbv_t ek_phys2d_union_pair_v(const ek_phys2d_tree_node_t *pair) {
  __m128 b1 = _mm_loadu_ps(&pair[0].aabb.lower.x);
  __m128 b2 = _mm_loadu_ps(&pair[1].aabb.lower.x);
  return _mm_shuffle_ps(_mm_min_ps(b1, b2), _mm_max_ps(b1, b2), _MM_SHUFFLE(3, 2, 1, 0));
}
EK_PHYS_INLINE void ek_phys2d_store_aabbv(ek_phys2d_aabb_t *dst, ek_phys2d_aabbv_t val, bool cond) {
  __m128 mask = _mm_castsi128_ps(_mm_set1_epi32(cond ? -1 : 0));
  __m128 old = _mm_loadu_ps(&dst->lower.x);
  _mm_storeu_ps(&dst->lower.x, _mm_or_ps(_mm_and_ps(mask, val), _mm_andnot_ps(mask, old)));
}
EK_PHYS_INLINE s32 ek_phys2d_overlap_pair_mask(const ek_phys2d_tree_node_t *pair_a, const ek_phys2d_tree_node_t *pair_b) {
  __m128 a0 = _mm_loadu_ps(&pair_a[0].aabb.lower.x);
  __m128 a1 = _mm_loadu_ps(&pair_a[1].aabb.lower.x);
  __m128 b0 = _mm_loadu_ps(&pair_b[0].aabb.lower.x);
  __m128 b1 = _mm_loadu_ps(&pair_b[1].aabb.lower.x);
  __m128 b_lo = _mm_unpacklo_ps(b0, b1);
  __m128 b_hi = _mm_unpackhi_ps(b0, b1);
  __m128 blx = _mm_movelh_ps(b_lo, b_lo);
  __m128 bly = _mm_movehl_ps(b_lo, b_lo);
  __m128 bux = _mm_movelh_ps(b_hi, b_hi);
  __m128 buy = _mm_movehl_ps(b_hi, b_hi);
  __m128 alx = _mm_shuffle_ps(a0, a1, _MM_SHUFFLE(0, 0, 0, 0));
  __m128 aly = _mm_shuffle_ps(a0, a1, _MM_SHUFFLE(1, 1, 1, 1));
  __m128 aux = _mm_shuffle_ps(a0, a1, _MM_SHUFFLE(2, 2, 2, 2));
  __m128 auy = _mm_shuffle_ps(a0, a1, _MM_SHUFFLE(3, 3, 3, 3));
  __m128 x = _mm_and_ps(_mm_cmple_ps(alx, bux), _mm_cmple_ps(blx, aux));
  __m128 y = _mm_and_ps(_mm_cmple_ps(aly, buy), _mm_cmple_ps(bly, auy));
  return _mm_movemask_ps(_mm_and_ps(x, y));
}
EK_PHYS_INLINE s32 ek_phys2d_overlap_node_pair_mask(ek_phys2d_aabbv_t av, const ek_phys2d_tree_node_t *pair) {
  __m128 b0 = _mm_loadu_ps(&pair[0].aabb.lower.x);
  __m128 b1 = _mm_loadu_ps(&pair[1].aabb.lower.x);
  __m128 b_lo = _mm_unpacklo_ps(b0, b1);
  __m128 b_hi = _mm_unpackhi_ps(b0, b1);
  __m128 a_lo = _mm_unpacklo_ps(av, av);
  __m128 a_hi = _mm_unpackhi_ps(av, av);
  s32 mask = _mm_movemask_ps(_mm_and_ps(_mm_cmple_ps(a_lo, b_hi), _mm_cmple_ps(b_lo, a_hi)));
  return mask & (mask >> 2) & 3;
}
#else
typedef ek_phys2d_aabb_t ek_phys2d_aabbv_t;
EK_PHYS_INLINE ek_phys2d_aabbv_t ek_phys2d_load_aabbv(const ek_phys2d_aabb_t *a) { return *a; }
EK_PHYS_INLINE bool ek_phys2d_overlap_node_v(ek_phys2d_aabbv_t av, const ek_phys2d_tree_node_t *n) {
  return ek_phys2d_aabb_overlaps(av, n->aabb);
}
EK_PHYS_INLINE ek_phys2d_aabbv_t ek_phys2d_union_pair_v(const ek_phys2d_tree_node_t *pair) {
  return ek_phys2d_aabb_union(pair[0].aabb, pair[1].aabb);
}
EK_PHYS_INLINE void ek_phys2d_store_aabbv(ek_phys2d_aabb_t *dst, ek_phys2d_aabbv_t val, bool cond) {
  if (cond) *dst = val;
}
EK_PHYS_INLINE s32 ek_phys2d_overlap_pair_mask(const ek_phys2d_tree_node_t *pair_a, const ek_phys2d_tree_node_t *pair_b) {
  s32 mask = 0;
  mask |= ek_phys2d_aabb_overlaps(pair_a[0].aabb, pair_b[0].aabb) ? 1 : 0;
  mask |= ek_phys2d_aabb_overlaps(pair_a[0].aabb, pair_b[1].aabb) ? 2 : 0;
  mask |= ek_phys2d_aabb_overlaps(pair_a[1].aabb, pair_b[0].aabb) ? 4 : 0;
  mask |= ek_phys2d_aabb_overlaps(pair_a[1].aabb, pair_b[1].aabb) ? 8 : 0;
  return mask;
}
EK_PHYS_INLINE s32 ek_phys2d_overlap_node_pair_mask(ek_phys2d_aabbv_t av, const ek_phys2d_tree_node_t *pair) {
  s32 mask = 0;
  mask |= ek_phys2d_aabb_overlaps(av, pair[0].aabb) ? 1 : 0;
  mask |= ek_phys2d_aabb_overlaps(av, pair[1].aabb) ? 2 : 0;
  return mask;
}
#endif

// ---------------------------------------------------------------------------
// Bodies: hot/cold split (ek_phys2d_body_state_t = 32B, ek_phys2d_body_sim_t = 96B)

enum {
  EK_PHYS2D_BODY_FIXED_ROTATION        = 1u << 0,
  EK_PHYS2D_BODY_IS_FAST               = 1u << 3,
  EK_PHYS2D_BODY_IS_BULLET             = 1u << 4,
  EK_PHYS2D_BODY_IS_SPEED_CAPPED       = 1u << 5,
  EK_PHYS2D_BODY_HAD_TOI               = 1u << 6,
  EK_PHYS2D_BODY_ALLOW_FAST_ROTATION   = 1u << 7,
  EK_PHYS2D_BODY_ENLARGE_BULLET_BOUNDS = 1u << 8,
  EK_PHYS2D_BODY_DYNAMIC_FLAG          = 1u << 9,
  EK_PHYS2D_BODY_DIRTY_MASS            = 1u << 10,
  EK_PHYS2D_BODY_ENABLE_SLEEP          = 1u << 11,
  EK_PHYS2D_BODY_ENABLE_RECYCLING      = 1u << 12,
  // Dynamic continuous, set in the step's snapshot of awake sims only: fast and not jointed to a dynamic body, so it
  // sweeps against moving bodies (and its own motion may yet stop short).
  EK_PHYS2D_BODY_SWEEPS_MOVING         = 1u << 13,
  EK_PHYS2D_BODY_TRANSIENT_FLAGS       = EK_PHYS2D_BODY_IS_SPEED_CAPPED | EK_PHYS2D_BODY_HAD_TOI,
};

// 32 bytes: 2 body states per 64B cache line! Solver inner loop touches ONLY this.
typedef struct {
  ek_vec2_t linear_velocity; // 8
  f32 angular_velocity;      // 4
  u32 flags;                 // 4
  ek_vec2_t delta_position;  // 8
  ek_phys2d_rot_t delta_rotation;// 8
} ek_phys2d_body_state_t;

_Static_assert(sizeof(ek_phys2d_body_state_t) == 32u, "ek_phys2d_body_state_t must be 32B (2 states / cache line)");

static const ek_phys2d_body_state_t ek_phys2d_identity_body_state = {
  { 0.0f, 0.0f }, 0.0f, 0u, { 0.0f, 0.0f }, { 1.0f, 0.0f },
};

// Per-step/prepare hot simulation record (~96B).
typedef struct {
  ek_phys2d_transform_t transform;
  ek_vec2_t center;
  ek_phys2d_rot_t rotation0;
  ek_vec2_t center0;
  ek_vec2_t local_center;
  ek_vec2_t force;
  f32 torque;
  f32 inv_mass;
  f32 inv_inertia;
  f32 min_extent;
  f32 max_extent;
  f32 linear_damping;
  f32 angular_damping;
  f32 gravity_scale;
  s32 body_id;
  u32 flags;
} ek_phys2d_body_sim_t;

// Cold API/organizational metadata.
typedef struct {
  void *user_data;
  s32 set_index;
  s32 local_index;
  s32 head_contact_key; // (contact_id << 1) | edge_index
  s32 contact_count;
  s32 head_shape_id;
  s32 shape_count;
  s32 head_chain_id;
  s32 head_joint_key;   // (joint_id << 1) | edge_index
  s32 joint_count;
  s32 island_id;
  s32 island_index;
  f32 mass;
  f32 inertia;
  f32 sleep_threshold;
  f32 sleep_time;
  f32 safety_factor;
  s32 body_move_index;
  s32 id;
  u32 flags;
  ek_phys_body_type_t type;
  ek_phys2d_body_h handle;
  c8 name[EK_PHYS2D_BODY_NAME_LEN];
} ek_phys2d_body_t;

// ---------------------------------------------------------------------------
// Shapes & Chains

typedef struct {
  s32 id;
  s32 body_id;
  s32 prev_shape_id;
  s32 next_shape_id;
  s32 sensor_index;
  ek_phys2d_shape_type_t type;
  ek_phys_material_t material;
  f32 density;
  f32 aabb_margin;
  ek_phys2d_aabb_t aabb;
  ek_vec2_t local_centroid;
  s32 proxy_key; // (proxy_id << 2) | body_type; -1 if disabled
  ek_phys_filter_t filter;
  void *user_data;
  union {
    ek_phys2d_circle_t circle;
    ek_phys2d_capsule_t capsule;
    ek_phys2d_segment_t segment;
    ek_phys2d_polygon_t polygon;
    ek_phys2d_chain_segment_t chain_segment;
  };
  ek_phys2d_shape_h handle;
  bool enable_sensor_events;
  bool enable_contact_events;
  bool enable_custom_filtering;
  bool enable_hit_events;
  bool enable_pre_solve_events;
} ek_phys2d_shape_t;

typedef struct {
  s32 id;
  s32 body_id;
  s32 next_chain_id;
  u32 segment_count;
  ek_phys2d_chain_h handle;
  EK_PHYS2D_BUCKET(s32) shape_indices;
} ek_phys2d_chain_t;

// ---------------------------------------------------------------------------
// Contacts (cold ek_phys2d_contact_t + hot ek_phys2d_contact_sim_t + W4 SoA)

enum {
  EK_PHYS2D_CONTACT_TOUCHING          = 1u << 0,
  EK_PHYS2D_CONTACT_HIT_EVENT         = 1u << 1,
  EK_PHYS2D_CONTACT_ENABLE_EVENTS     = 1u << 2,
  EK_PHYS2D_CONTACT_RECYCLE           = 1u << 3,
  EK_PHYS2D_SIM_TOUCHING              = 1u << 16,
  EK_PHYS2D_SIM_DISJOINT              = 1u << 17,
  EK_PHYS2D_SIM_STARTED_TOUCHING      = 1u << 18,
  EK_PHYS2D_SIM_STOPPED_TOUCHING      = 1u << 19,
  EK_PHYS2D_SIM_ENABLE_HIT_EVENT      = 1u << 20,
  EK_PHYS2D_SIM_ENABLE_PRE_SOLVE      = 1u << 21,
  EK_PHYS2D_SIM_REL_TRANSFORM_VALID   = 1u << 22,
  EK_PHYS2D_SIM_HAD_TOI               = 1u << 23,
  EK_PHYS2D_SIM_RECYCLE               = 1u << 24, // both bodies allow recycling and neither shape has pre-solve events
};

typedef struct {
  s32 body_id;
  s32 prev_key;
  s32 next_key;
} ek_phys2d_contact_edge_t;

typedef struct {
  ek_phys2d_contact_edge_t edges[2];
  s32 island_id;
  s32 island_index;
  s32 set_index;
  s32 color_index;
  s32 local_index;
  s32 shape_id_a;
  s32 shape_id_b;
  s32 contact_id;
  u32 flags;
  ek_phys2d_contact_h handle;
} ek_phys2d_contact_t;

_Static_assert(sizeof(ek_phys2d_contact_t) == 64u, "ek_phys2d_contact_t must be 64B (1 cache line)");

typedef struct {
  s32 contact_id;
  ek_phys2d_rot_t cached_rot_a;
  ek_phys2d_rot_t cached_rot_b;
  ek_phys2d_transform_t cached_rel_pose;
  s32 body_id_a;
  s32 body_id_b;
  s32 encoded_body_sim_a; // >=0: awake index; <=-2: -(static_idx + 2); -1: null/sleeping
  s32 encoded_body_sim_b;
  u32 sim_flags;
  s32 shape_id_a;
  s32 shape_id_b;
  f32 inv_mass_a;
  f32 inv_ia;
  f32 inv_mass_b;
  f32 inv_ib;
  ek_phys2d_manifold_t manifold;
  f32 friction;
  f32 restitution;
  f32 rolling_resistance;
  f32 tangent_speed;
  ek_phys2d_simplex_cache_t cache;
} ek_phys2d_contact_sim_t;

// Scalar overflow contact constraint point & constraint
typedef struct {
  ek_vec2_t anchor_a;
  ek_vec2_t anchor_b;
  f32 base_separation;
  f32 relative_velocity;
  f32 normal_impulse;
  f32 tangent_impulse;
  f32 total_normal_impulse;
  f32 normal_mass;
  f32 tangent_mass;
  f32 restitution_impulse;
} ek_phys2d_contact_point_constraint_t;

typedef struct {
  s32 index_a;
  s32 index_b;
  ek_phys2d_contact_point_constraint_t points[2];
  ek_vec2_t normal;
  f32 inv_mass_a, inv_mass_b;
  f32 inv_ia, inv_ib;
  f32 friction;
  f32 restitution;
  f32 tangent_speed;
  f32 rolling_resistance;
  f32 rolling_mass;
  f32 rolling_impulse;
  ek_phys_softness_t softness;
  u32 point_count;
} ek_phys2d_contact_constraint_t;

// Width-parametric SoA contact constraint block (4-wide SSE2/NEON/WASM/scalar or 8-wide AVX2)
typedef struct {
  s32 index_a[EK_PHYS_SIMD_WIDTH];
  s32 index_b[EK_PHYS_SIMD_WIDTH];
  ek_fw_t inv_mass_a, inv_mass_b;
  ek_fw_t inv_ia, inv_ib;
  ek_fw_t normal_x, normal_y;
  ek_fw_t friction;
  ek_fw_t tangent_speed;
  ek_fw_t rolling_resistance;
  ek_fw_t rolling_impulse;
  ek_fw_t bias_rate;
  ek_fw_t mass_scale;
  ek_fw_t impulse_scale;
  ek_fw_t anchor_a1_x, anchor_a1_y;
  ek_fw_t anchor_b1_x, anchor_b1_y;
  ek_fw_t normal_mass1, tangent_mass1;
  ek_fw_t base_sep1;
  ek_fw_t normal_impulse1, total_normal_impulse1, tangent_impulse1;
  ek_fw_t anchor_a2_x, anchor_a2_y;
  ek_fw_t anchor_b2_x, anchor_b2_y;
  ek_fw_t normal_mass2, tangent_mass2;
  ek_fw_t base_sep2;
  ek_fw_t normal_impulse2, total_normal_impulse2, tangent_impulse2;
  ek_fw_t restitution;
  ek_fw_t rel_vel1, rel_vel2;
  ek_fw_t rest_impulse1, rest_impulse2;
} ek_phys2d_contact_w4_t;

// ---------------------------------------------------------------------------
// Joints (all 10 types)

typedef struct {
  s32 body_id;
  s32 prev_key;
  s32 next_key;
} ek_phys2d_joint_edge_t;

typedef struct {
  void *user_data;
  s32 set_index;
  s32 color_index;
  s32 local_index;
  ek_phys2d_joint_edge_t edges[2];
  s32 joint_id;
  s32 island_id;
  s32 island_index;
  f32 draw_scale;
  ek_phys2d_joint_type_t type;
  ek_phys2d_joint_h handle;
  bool collide_connected;
} ek_phys2d_joint_t;

typedef struct {
  f32 length, hertz, damping_ratio;
  f32 lower_spring_force, upper_spring_force;
  f32 min_length, max_length;
  f32 max_motor_force, motor_speed;
  f32 impulse, lower_impulse, upper_impulse, motor_impulse;
  s32 index_a, index_b;
  ek_vec2_t anchor_a, anchor_b, delta_center;
  ek_phys_softness_t distance_softness;
  f32 axial_mass;
  bool enable_spring, enable_limit, enable_motor;
} ek_phys2d_distance_joint_t;

typedef struct {
  ek_vec2_t linear_velocity;
  f32 max_velocity_force, angular_velocity, max_velocity_torque;
  f32 linear_hertz, linear_damping_ratio, max_spring_force;
  f32 angular_hertz, angular_damping_ratio, max_spring_torque;
  ek_vec2_t linear_vel_impulse, linear_spring_impulse;
  f32 angular_vel_impulse, angular_spring_impulse;
  ek_phys_softness_t linear_spring, angular_spring;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t delta_center;
  ek_phys2d_mat2_t linear_mass;
  f32 angular_mass;
} ek_phys2d_motor_joint_t;

typedef struct {
  ek_vec2_t linear_velocity;
  ek_vec2_t max_velocity_force;
  ek_vec2_t linear_vel_impulse;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  f32 linear_mass;
} ek_phys2d_mover_joint_t;

typedef struct {
  ek_vec2_t normal;
  f32 rest_length, hertz, damping_ratio;
  f32 max_tension_force, max_compression_force;
  f32 impulse, velocity;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t delta_center;
  f32 linear_mass;
} ek_phys2d_pogo_joint_t;

typedef struct {
  ek_vec2_t impulse;
  f32 spring_impulse, motor_impulse, lower_impulse, upper_impulse;
  f32 hertz, damping_ratio, target_translation;
  f32 max_motor_force, motor_speed;
  f32 lower_translation, upper_translation;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t delta_center;
  ek_phys_softness_t spring_softness;
  bool enable_spring, enable_limit, enable_motor;
} ek_phys2d_prismatic_joint_t;

typedef struct {
  ek_vec2_t linear_impulse;
  f32 spring_impulse, motor_impulse, lower_impulse, upper_impulse;
  f32 hertz, damping_ratio, target_angle;
  f32 max_motor_torque, motor_speed;
  f32 lower_angle, upper_angle;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t delta_center;
  f32 axial_mass;
  ek_phys_softness_t spring_softness;
  bool enable_spring, enable_motor, enable_limit;
} ek_phys2d_revolute_joint_t;

typedef struct {
  f32 linear_hertz, linear_damping_ratio;
  f32 angular_hertz, angular_damping_ratio;
  ek_phys_softness_t linear_spring, angular_spring;
  ek_vec2_t linear_impulse;
  f32 angular_impulse;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t delta_center;
  f32 axial_mass;
} ek_phys2d_weld_joint_t;

typedef struct {
  f32 perp_impulse, motor_impulse, spring_impulse, lower_impulse, upper_impulse;
  f32 max_motor_torque, motor_speed;
  f32 lower_translation, upper_translation;
  f32 hertz, damping_ratio;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t delta_center;
  f32 perp_mass, motor_mass, axial_mass;
  ek_phys_softness_t spring_softness;
  bool enable_spring, enable_motor, enable_limit;
} ek_phys2d_wheel_joint_t;

typedef struct {
  ek_vec2_t impulse;
  s32 index_a, index_b;
  ek_phys2d_transform_t frame_a, frame_b;
  ek_vec2_t separation;
  bool lock_linear_x, lock_linear_y;
  bool diagonal;
} ek_phys2d_motion_lock_joint_t;

typedef struct {
  s32 joint_id;
  s32 body_id_a;
  s32 body_id_b;
  ek_phys2d_joint_type_t type;
  ek_phys2d_transform_t local_frame_a;
  ek_phys2d_transform_t local_frame_b;
  f32 inv_mass_a, inv_mass_b;
  f32 inv_ia, inv_ib;
  f32 constraint_hertz;
  f32 constraint_damping_ratio;
  ek_phys_softness_t constraint_softness;
  f32 force_threshold;
  f32 torque_threshold;
  union {
    ek_phys2d_distance_joint_t distance;
    ek_phys2d_motor_joint_t motor;
    ek_phys2d_mover_joint_t mover;
    ek_phys2d_pogo_joint_t pogo;
    ek_phys2d_prismatic_joint_t prismatic;
    ek_phys2d_revolute_joint_t revolute;
    ek_phys2d_weld_joint_t weld;
    ek_phys2d_wheel_joint_t wheel;
    ek_phys2d_motion_lock_joint_t motion_lock;
  };
} ek_phys2d_joint_sim_t;

// ---------------------------------------------------------------------------
// Persistent Islands, Solver Sets, Constraint Graph, Sensors

typedef struct {
  s32 contact_id;
  s32 body_id_a;
  s32 body_id_b;
} ek_phys2d_contact_link_t;

typedef struct {
  s32 joint_id;
  s32 body_id_a;
  s32 body_id_b;
} ek_phys2d_joint_link_t;

typedef struct {
  s32 set_index;
  s32 local_index;
  s32 island_id;
  u32 constraint_remove_count;
  EK_PHYS2D_BUCKET(s32) bodies;
  EK_PHYS2D_BUCKET(ek_phys2d_contact_link_t) contacts;
  EK_PHYS2D_BUCKET(ek_phys2d_joint_link_t) joints;
} ek_phys2d_island_t;

enum {
  EK_PHYS2D_SET_STATIC = 0,
  EK_PHYS2D_SET_DISABLED = 1,
  EK_PHYS2D_SET_AWAKE = 2,
  EK_PHYS2D_SET_FIRST_SLEEPING = 3,
};

typedef struct {
  s32 set_index;
  EK_PHYS2D_BUCKET(ek_phys2d_body_sim_t) body_sims;
  EK_PHYS2D_BUCKET(ek_phys2d_body_state_t) body_states; // awake set only
  EK_PHYS2D_BUCKET(ek_phys2d_joint_sim_t) joint_sims;   // sleeping / disabled / static only
  EK_PHYS2D_BUCKET(ek_phys2d_contact_sim_t) contact_sims; // sleeping / disabled / awake non-touching
  EK_PHYS2D_BUCKET(s32) island_ids;
} ek_phys2d_solver_set_t;

typedef struct {
  ek_phys_bitset_t body_set;
  EK_PHYS2D_BUCKET(ek_phys2d_contact_sim_t) contact_sims;
  EK_PHYS2D_BUCKET(ek_phys2d_joint_sim_t) joint_sims;
  // Transient per-step pointers (live in step scratch arena)
  ek_phys2d_contact_w4_t *wide_constraints;
  ek_phys2d_contact_constraint_t *overflow_constraints;
  u32 wide_count;
} ek_phys2d_graph_color_t;

typedef struct {
  ek_phys2d_graph_color_t colors[EK_PHYS_GRAPH_COLORS];
} ek_phys2d_constraint_graph_t;

typedef struct {
  s32 shape_id;
  ek_phys2d_shape_h handle;
} ek_phys2d_visitor_t;

typedef struct {
  s32 shape_id;
  EK_PHYS2D_BUCKET(ek_phys2d_visitor_t) hits;
  EK_PHYS2D_BUCKET(ek_phys2d_visitor_t) overlaps1;
  EK_PHYS2D_BUCKET(ek_phys2d_visitor_t) overlaps2;
} ek_phys2d_sensor_t;

typedef struct {
  s32 sensor_shape_id;
  s32 visitor_shape_id;
} ek_phys2d_sensor_hit_t;

// ---------------------------------------------------------------------------
// Per-Worker Task Context (allocated once per world for max_workers)

typedef struct {
  ek_phys_bitset_t contact_state_bits;
  ek_phys_bitset_t joint_state_bits;
  ek_phys_bitset_t hit_event_bits;
  ek_phys_bitset_t awake_island_bits;
  ek_phys_bitset_t sensor_event_bits;
  EK_PHYS2D_BUCKET(u64) pair_keys;
  EK_PHYS2D_BUCKET(ek_phys2d_sensor_hit_t) sensor_hits;
  f32 split_sleep_time;
  s32 split_island_id;
  bool has_hit_events;
  bool has_joint_events;
} ek_phys2d_worker_ctx_t;

// ---------------------------------------------------------------------------
// World

struct ek_phys2d_world {
  ek_arena_t *arena;
  ek_phys_slab_t slab;

  // Settings
  ek_vec2_t gravity;
  f32 length_units_per_meter;
  f32 linear_slop;
  f32 speculative_distance;
  f32 recycle_distance;
  f32 max_aabb_margin;
  f32 restitution_threshold;
  u32 restitution_iterations;
  bool enable_restitution_propagation;
  f32 hit_event_threshold;
  f32 contact_hertz;
  f32 contact_damping_ratio;
  f32 contact_speed;
  f32 max_linear_speed;
  bool enable_sleep;
  bool enable_continuous;
  bool enable_dynamic_continuous;
  bool enable_warm_starting;
  void *user_data;

  // Callbacks
  ek_phys2d_custom_filter_fn_t *custom_filter_fn;
  void *custom_filter_ctx;
  ek_phys2d_pre_solve_fn_t *pre_solve_fn;
  void *pre_solve_ctx;
  ek_phys2d_pre_continuous_fn_t *pre_continuous_fn;
  void *pre_continuous_ctx;
  ek_phys_mix_fn_t *friction_mix_fn;
  ek_phys_mix_fn_t *restitution_mix_fn;
  u64 (*clock_ns)(void);

  // Fixed-capacity generational pools & parallel dense arrays
  ek_pool_t body_pool;
  ek_phys2d_body_t *bodies;

  ek_pool_t shape_pool;
  ek_phys2d_shape_t *shapes;
  ek_phys2d_aabb_t *fat_aabbs; // parallel 16B/shape array for hot broad-phase/narrow-phase

  ek_pool_t chain_pool;
  ek_phys2d_chain_t *chains;

  ek_pool_t contact_pool;
  ek_phys2d_contact_t *contacts;

  ek_pool_t joint_pool;
  ek_phys2d_joint_t *joints;

  ek_pool_t island_pool;
  ek_phys2d_island_t *islands;

  ek_pool_t set_pool;
  ek_phys2d_solver_set_t *solver_sets;
  u32 solver_set_cap;

  // 3-tree broad-phase & open-addressed deterministic pair set
  ek_phys2d_tree_t *trees[EK_PHYS_BODY_TYPE_COUNT];
  ek_phys_pair_set_t pair_set;

  // 24-color constraint graph
  ek_phys2d_constraint_graph_t graph;

  // Sensors
  EK_PHYS2D_BUCKET(ek_phys2d_sensor_t) sensors;
  u32 max_sensors;

  // Events (end events double-buffered so destroys between steps still emit end events)
  u32 end_event_idx;
  EK_PHYS2D_BUCKET(ek_phys2d_body_move_event_t) body_move_events;
  EK_PHYS2D_BUCKET(ek_phys2d_contact_begin_event_t) contact_begin_events;
  EK_PHYS2D_BUCKET(ek_phys2d_contact_end_event_t) contact_end_events[2];
  EK_PHYS2D_BUCKET(ek_phys2d_contact_hit_event_t) contact_hit_events;
  EK_PHYS2D_BUCKET(ek_phys2d_sensor_touch_event_t) sensor_begin_events;
  EK_PHYS2D_BUCKET(ek_phys2d_sensor_touch_event_t) sensor_end_events[2];
  EK_PHYS2D_BUCKET(ek_phys2d_joint_event_t) joint_events;

  // Per-worker scratch state
  ek_phys2d_worker_ctx_t *workers;
  u32 max_workers;

  // Island splitting candidate for next step
  s32 split_island_id;
  f32 inv_dt0; // the last step's inv_dt: total normal impulses to forces (Box2D's world->inv_dt)
  f32 inv_h0;  // the last step's sub-step inv_h: tangent/joint impulses to forces (Box2D's world->inv_h)

  // Stats & diagnostics
  ek_phys_profile_t profile;
  u32 step_index;
  bool locked;
};

// ---------------------------------------------------------------------------
// Internal helper functions shared across 2D unity fragments

static inline s32 ek_phys2d_encode_body_sim_idx(const ek_phys2d_body_t *b) {
  if (b->set_index == EK_PHYS2D_SET_AWAKE) return b->local_index;
  if (b->set_index == EK_PHYS2D_SET_STATIC) return -(b->local_index + 2);
  return EK_PHYS2D_NULL_INDEX;
}

static inline s32 ek_phys2d_decode_awake_idx(s32 encoded) {
  return encoded >= 0 ? encoded : EK_PHYS2D_NULL_INDEX;
}

static inline ek_phys2d_body_sim_t *ek_phys2d_get_body_sim(ek_phys2d_world_t *w, const ek_phys2d_body_t *b) {
  return &w->solver_sets[b->set_index].body_sims.data[b->local_index];
}

static inline const ek_phys2d_body_sim_t *ek_phys2d_get_body_sim_const(const ek_phys2d_world_t *w, const ek_phys2d_body_t *b) {
  return &w->solver_sets[b->set_index].body_sims.data[b->local_index];
}

static inline ek_phys2d_body_state_t *ek_phys2d_get_body_state(ek_phys2d_world_t *w, const ek_phys2d_body_t *b) {
  if (b->set_index == EK_PHYS2D_SET_AWAKE) {
    return &w->solver_sets[EK_PHYS2D_SET_AWAKE].body_states.data[b->local_index];
  }
  return NULL;
}

static inline const ek_phys2d_body_state_t *ek_phys2d_get_body_state_const(const ek_phys2d_world_t *w, const ek_phys2d_body_t *b) {
  return b->set_index == EK_PHYS2D_SET_AWAKE ? &w->solver_sets[EK_PHYS2D_SET_AWAKE].body_states.data[b->local_index] : NULL;
}

static inline f32 ek_phys2d_shape_radius(const ek_phys2d_shape_t *s) {
  switch (s->type) {
    case EK_PHYS2D_SHAPE_CIRCLE:  return s->circle.radius;
    case EK_PHYS2D_SHAPE_CAPSULE: return s->capsule.radius;
    case EK_PHYS2D_SHAPE_POLYGON: return s->polygon.radius;
    default: return 0.0f;
  }
}

// Box2D v3.2's contact registry: a pair is created with its primary shape first. Same types are primary; otherwise the
// later type in the enum (circle, capsule, segment, polygon, chain segment) goes first, except that a segment goes
// before a polygon.
static inline bool ek_phys2d_contact_is_primary(ek_phys2d_shape_type_t a, ek_phys2d_shape_type_t b) {
  if (a == b) return true;
  if (a == EK_PHYS2D_SHAPE_SEGMENT && b == EK_PHYS2D_SHAPE_POLYGON) return true;
  if (a == EK_PHYS2D_SHAPE_POLYGON && b == EK_PHYS2D_SHAPE_SEGMENT) return false;
  return a > b;
}

static inline bool ek_phys2d_can_collide(ek_phys2d_shape_type_t a, ek_phys2d_shape_type_t b) {
  if ((a == EK_PHYS2D_SHAPE_SEGMENT || a == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) &&
      (b == EK_PHYS2D_SHAPE_SEGMENT || b == EK_PHYS2D_SHAPE_CHAIN_SEGMENT)) {
    return false;
  }
  return true;
}

// Cross-fragment internal prototypes
ek_phys2d_aabb_t         ek_phys2d_shape_compute_aabb(const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf);
ek_phys2d_aabb_t         ek_phys2d_shape_compute_fat_aabb(const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 extra);
f32                  ek_phys2d_shape_compute_margin(const ek_phys2d_shape_t *s, f32 max_margin);
ek_phys2d_mass_data_t    ek_phys2d_shape_compute_mass(const ek_phys2d_shape_t *s);
void                 ek_phys2d_shape_compute_extent(const ek_phys2d_shape_t *s, ek_vec2_t local_center, f32 *min_ext, f32 *max_ext);
f32                  ek_phys2d_shape_rolling_radius(const ek_phys2d_shape_t *s);
f32                  ek_phys2d_shape_projected_perimeter(const ek_phys2d_shape_t *s, ek_vec2_t line);
ek_phys2d_shape_proxy_t  ek_phys2d_shape_make_proxy(const ek_phys2d_shape_t *s);
ek_phys2d_cast_output_t  ek_phys2d_shape_ray_cast_local(const ek_phys2d_ray_input_t *in, const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 linear_slop);
ek_phys2d_cast_output_t  ek_phys2d_shape_cast_local(const ek_phys2d_shape_cast_input_t *in, const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 linear_slop);
ek_phys2d_plane_result_t ek_phys2d_collide_mover_shape(const ek_phys2d_capsule_t *mover, const ek_phys2d_shape_t *s, ek_phys2d_transform_t xf, f32 linear_slop);

typedef struct {
  ek_vec2_t point; // in frame A
  f32 separation;
  u16 id;
} ek_phys2d_local_mp_t;

typedef struct {
  ek_vec2_t normal; // in frame A, from A to B
  ek_phys2d_local_mp_t points[2];
  u32 point_count;
} ek_phys2d_local_manifold_t;

ek_phys2d_local_manifold_t ek_phys2d_collide_shapes_local(const ek_phys2d_shape_t *sa, const ek_phys2d_shape_t *sb,
                                                  ek_phys2d_transform_t xf, ek_phys2d_simplex_cache_t *cache,
                                                  f32 spec_dist, f32 linear_slop);

// Tree internal
s32  ek_phys2d_tree_create_proxy_internal(ek_phys2d_tree_t *tree, ek_phys2d_aabb_t aabb, u64 category_bits, u64 user_data, bool mark_moved);
void ek_phys2d_tree_move_proxy_internal(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb, bool mark_moved);
void ek_phys2d_tree_mark_moved_atomic(ek_phys2d_tree_t *tree, s32 proxy_id, ek_phys2d_aabb_t aabb);
void ek_phys2d_tree_mark_moved_serial(ek_phys2d_tree_t *tree, s32 proxy_id);
u32  ek_phys2d_tree_gather_moved(const ek_phys2d_tree_t *tree, s32 *out_proxies);
void ek_phys2d_tree_clear_moved(ek_phys2d_tree_t *tree);
bool ek_phys2d_tree_has_moved(const ek_phys2d_tree_t *tree);
bool ek_phys2d_tree_needs_rebuild(const ek_phys2d_tree_t *tree);

// Broad-phase internal
void ek_phys2d_bp_create_proxy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s, ek_phys_body_type_t type, ek_phys2d_transform_t xf, bool mark_moved);
void ek_phys2d_bp_destroy_proxy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s);
void ek_phys2d_bp_find_new_pairs(ek_phys2d_world_t *w, ek_arena_t *scratch, u32 worker_count);

// Island & Solver Sets internal
s32  ek_phys2d_island_create(ek_phys2d_world_t *w, s32 set_index);
void ek_phys2d_island_destroy(ek_phys2d_world_t *w, s32 island_id);
void ek_phys2d_island_link_contact(ek_phys2d_world_t *w, ek_phys2d_contact_t *c);
void ek_phys2d_island_unlink_contact(ek_phys2d_world_t *w, ek_phys2d_contact_t *c);
void ek_phys2d_island_link_joint(ek_phys2d_world_t *w, ek_phys2d_joint_t *j);
void ek_phys2d_island_unlink_joint(ek_phys2d_world_t *w, ek_phys2d_joint_t *j);
void ek_phys2d_island_split(ek_phys2d_world_t *w, s32 base_id, ek_arena_t *scratch);
void ek_phys2d_island_create_for_body(ek_phys2d_world_t *w, s32 set_index, ek_phys2d_body_t *b);
void ek_phys2d_island_remove_body(ek_phys2d_world_t *w, ek_phys2d_body_t *b);
void ek_phys2d_transfer_joint(ek_phys2d_world_t *w, s32 target_set, ek_phys2d_joint_t *j);
void ek_phys2d_refresh_body_contact_indices(ek_phys2d_world_t *w, const ek_phys2d_body_t *b);
void ek_phys2d_free_solver_set(ek_phys2d_world_t *w, s32 idx);
void ek_phys2d_merge_solver_sets(ek_phys2d_world_t *w, s32 set1, s32 set2);
bool ek_phys2d_wake_body(ek_phys2d_world_t *w, ek_phys2d_body_t *b);
void ek_phys2d_wake_solver_set(ek_phys2d_world_t *w, s32 set_index);
void ek_phys2d_try_sleep_island(ek_phys2d_world_t *w, s32 island_id);
void ek_phys2d_transfer_body(ek_phys2d_world_t *w, s32 target_set, s32 src_set, ek_phys2d_body_t *b);
void ek_phys2d_update_body_mass(ek_phys2d_world_t *w, ek_phys2d_body_t *b);
bool ek_phys2d_should_bodies_collide(const ek_phys2d_world_t *w, const ek_phys2d_body_t *a, const ek_phys2d_body_t *b);

// Graph internal
void ek_phys2d_graph_init(ek_phys2d_world_t *w, u32 max_bodies);
void ek_phys2d_graph_add_contact(ek_phys2d_world_t *w, ek_phys2d_contact_sim_t *sim, ek_phys2d_contact_t *c);
void ek_phys2d_graph_remove_contact(ek_phys2d_world_t *w, s32 body_a, s32 body_b, s32 color_idx, s32 local_idx);
ek_phys2d_joint_sim_t *ek_phys2d_graph_add_joint(ek_phys2d_world_t *w, const ek_phys2d_joint_sim_t *sim, ek_phys2d_joint_t *j);
void ek_phys2d_graph_remove_joint(ek_phys2d_world_t *w, s32 body_a, s32 body_b, s32 color_idx, s32 local_idx);

// Contact internal
void ek_phys2d_contact_create(ek_phys2d_world_t *w, ek_phys2d_shape_t *sa, ek_phys2d_shape_t *sb);
void ek_phys2d_contact_destroy(ek_phys2d_world_t *w, ek_phys2d_contact_t *c);
ek_phys2d_contact_sim_t *ek_phys2d_contact_get_sim(ek_phys2d_world_t *w, const ek_phys2d_contact_t *c);
const ek_phys2d_contact_sim_t *ek_phys2d_contact_get_sim_const(const ek_phys2d_world_t *w, const ek_phys2d_contact_t *c);
ek_color_t ek_phys2d_graph_color_palette(u32 idx);
bool ek_phys2d_contact_update(ek_phys2d_world_t *w, ek_phys2d_contact_sim_t *sim, const ek_phys2d_shape_t *sa,
                          ek_phys2d_transform_t xfa, ek_vec2_t center_offset_a,
                          const ek_phys2d_shape_t *sb, ek_phys2d_transform_t xfb, ek_vec2_t center_offset_b);

// Joints internal
void ek_phys2d_joint_prepare(ek_phys2d_world_t *w, ek_phys2d_joint_sim_t *j, f32 h, f32 inv_h);
void ek_phys2d_joint_warm_start(ek_phys2d_joint_sim_t *j, ek_phys2d_body_state_t *states);
bool ek_phys2d_joint_solve(const ek_phys2d_world_t *w, ek_phys2d_joint_sim_t *j, ek_phys2d_body_state_t *states, f32 h, f32 inv_h, bool use_bias,
                       ek_phys_bitset_t *joint_event_bits);
void ek_phys2d_joint_draw(const ek_phys2d_world_t *w, const ek_phys2d_debug_draw_t *dd, const ek_phys2d_joint_t *j, const ek_phys2d_joint_sim_t *js);
ek_phys2d_joint_sim_t *ek_phys2d_joint_get_sim(ek_phys2d_world_t *w, const ek_phys2d_joint_t *j);
const ek_phys2d_joint_sim_t *ek_phys2d_joint_get_sim_const(const ek_phys2d_world_t *w, const ek_phys2d_joint_t *j);

// Sensors internal
void ek_phys2d_sensor_create(ek_phys2d_world_t *w, ek_phys2d_shape_t *s);
void ek_phys2d_sensor_destroy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s);
void ek_phys2d_sensors_update(ek_phys2d_world_t *w, u32 worker_count);

// Step orchestrator internal
void ek_phys2d_step_solve_and_finalize(ek_phys2d_world_t *w, f32 dt, u32 sub_steps, ek_arena_t *scratch, u32 worker_count);

#endif
