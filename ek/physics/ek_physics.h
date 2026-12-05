#ifndef EK_PHYSICS_H
#define EK_PHYSICS_H

// Shared public L2 types for 2D (ek/physics/2d/ek_phys2d.h) and 3D (ek/physics/3d/ek_phys3d.h).
// Pure L2: includes ek/base/ only, zero OS or GPU dependencies.

#include "base/ek_base.h"
#include "base/ek_math.h"

typedef enum {
  EK_PHYS_STATIC = 0,    // zero mass, zero velocity, moved manually
  EK_PHYS_KINEMATIC = 1, // zero mass, velocity set by user, moved by solver
  EK_PHYS_DYNAMIC = 2,   // positive mass, velocity driven by forces & solver
  EK_PHYS_BODY_TYPE_COUNT = 3,
} ek_phys_body_type_t;

// Collision filter: 64-bit category & mask bitfields plus signed group override.
// Same non-zero group_index overrides bits: > 0 always collides, < 0 never collides.
typedef struct {
  u64 category_bits;
  u64 mask_bits;
  s32 group_index;
} ek_phys_filter_t;

static inline ek_phys_filter_t ek_phys_filter_default(void) {
  return (ek_phys_filter_t){
    .category_bits = 1ull,
    .mask_bits = UINT64_MAX,
    .group_index = 0,
  };
}

// Spatial query filter (ray casts, shape casts, AABB/shape overlaps).
typedef struct {
  u64 category_bits;
  u64 mask_bits;
} ek_phys_query_filter_t;

static inline ek_phys_query_filter_t ek_phys_query_filter_default(void) {
  return (ek_phys_query_filter_t){
    .category_bits = 1ull,
    .mask_bits = UINT64_MAX,
  };
}

static inline bool ek_phys_filter_match(ek_phys_filter_t a, ek_phys_filter_t b) {
  if (a.group_index == b.group_index && a.group_index != 0) {
    return a.group_index > 0;
  }
  return (a.mask_bits & b.category_bits) != 0ull && (a.category_bits & b.mask_bits) != 0ull;
}

static inline bool ek_phys_query_match(ek_phys_query_filter_t q, ek_phys_filter_t s) {
  return (q.mask_bits & s.category_bits) != 0ull && (q.category_bits & s.mask_bits) != 0ull;
}

// Surface material shared by shapes, chain segments, meshes, and heightfields.
// Zero-initialized material in shape defs is replaced by sensible defaults (friction = 0.6f).
typedef struct {
  f32 friction;
  f32 restitution;
  f32 rolling_resistance;
  f32 tangent_speed; // 2D conveyor speed along contact tangent
  u32 user_material_id;
  ek_color_t custom_color;
} ek_phys_material_t;

static inline ek_phys_material_t ek_phys_material_default(void) {
  return (ek_phys_material_t){
    .friction = 0.6f,
    .restitution = 0.0f,
    .rolling_resistance = 0.0f,
    .tangent_speed = 0.0f,
    .user_material_id = 0u,
    .custom_color = EK_BLANK,
  };
}

// Default mixing callbacks (friction = sqrt(a * b), restitution = max(a, b)).
typedef f32 ek_phys_mix_fn_t(f32 a, u32 material_a, f32 b, u32 material_b);

static inline f32 ek_phys_mix_friction_default(f32 a, u32 material_a, f32 b, u32 material_b) {
  (void)material_a;
  (void)material_b;
  return ek_sqrtf(a * b);
}

static inline f32 ek_phys_mix_restitution_default(f32 a, u32 material_a, f32 b, u32 material_b) {
  (void)material_a;
  (void)material_b;
  return a > b ? a : b;
}

// Debug visualization bitmask shared by 2D and 3D worlds.
typedef enum {
  EK_PHYS_DRAW_SHAPES           = 1u << 0,
  EK_PHYS_DRAW_JOINTS           = 1u << 1,
  EK_PHYS_DRAW_JOINT_EXTRAS     = 1u << 2,
  EK_PHYS_DRAW_BOUNDS           = 1u << 3,
  EK_PHYS_DRAW_MASS             = 1u << 4,
  EK_PHYS_DRAW_BODY_NAMES       = 1u << 5,
  EK_PHYS_DRAW_CONTACTS         = 1u << 6,
  EK_PHYS_DRAW_ANCHOR_A         = 1u << 7,
  EK_PHYS_DRAW_GRAPH_COLORS     = 1u << 8,
  EK_PHYS_DRAW_CONTACT_FEATURES = 1u << 9,
  EK_PHYS_DRAW_CONTACT_NORMALS  = 1u << 10,
  EK_PHYS_DRAW_CONTACT_FORCES   = 1u << 11,
  EK_PHYS_DRAW_FRICTION_FORCES  = 1u << 12,
  EK_PHYS_DRAW_ISLANDS          = 1u << 13,
  EK_PHYS_DRAW_SURFACE_NORMALS  = 1u << 14, // chain normals (2D) or mesh normals (3D)
  EK_PHYS_DRAW_SLEEP            = 1u << 15,
} ek_phys_debug_flags_t;

// Step timing breakdown (milliseconds) & counters.
typedef struct {
  f32 step_ms;
  f32 pairs_ms;
  f32 collide_ms;
  f32 solve_ms;
  f32 constraints_ms;
  f32 transforms_ms;
  f32 bullets_ms;
  f32 sensors_ms;
} ek_phys_profile_t;

typedef struct {
  u32 body_count;
  u32 shape_count;
  u32 contact_count;
  u32 joint_count;
  u32 island_count;
  u32 awake_body_count;
  u32 static_tree_height;
  u32 dynamic_tree_height;
  u32 byte_count;
  u32 task_count;
  u32 color_counts[24];
} ek_phys_counters_t;

#endif
