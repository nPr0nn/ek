#ifndef EK_PHYSICS_COMMON_H
#define EK_PHYSICS_COMMON_H

// Internal shared DOD infrastructure for 2D and 3D physics:
// - Checked slice indexing
// - Arena-backed fixed bitsets
// - Deterministic fixed-capacity open-addressed 64-bit pair hash set
// - Soft Step constraint math & implicit spring-damper
// - Deterministic FNV-1a state hashing
// - Bepu2-style 64B cache-line padded SyncBlock
// - No-FMA 4-wide and 8-wide SIMD abstraction (scalar, SSE2, AVX2, NEON, wasm_simd128)

#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_handle.h"
#include "base/ek_lane.h"
#include "base/ek_math.h"
#include "base/ek_sort.h"
#include "physics/ek_physics.h"

#include <float.h>

// Checked array indexing in dev builds.
#if defined(EK_DEV)
  #define EK_PHYS_AT(ptr, len, idx) (*((EK_ASSERT((u64)(idx) < (u64)(len))), &(ptr)[(idx)]))
#else
  #define EK_PHYS_AT(ptr, len, idx) ((ptr)[(idx)])
#endif

// Force-inline hint for inner solver loops (standard C11 static inline fallback).
#if defined(__clang__) || defined(__GNUC__)
  #define EK_PHYS_INLINE static inline __attribute__((always_inline))
#else
  #define EK_PHYS_INLINE static inline
#endif

// Shared constraint graph & solver constants.
#define EK_PHYS_GRAPH_COLORS   24u
#define EK_PHYS_OVERFLOW_COLOR 23u
#define EK_PHYS_DYNAMIC_COLORS 20u
#define EK_PHYS_MAX_RESTITUTION_ITERS 63u

// ---------------------------------------------------------------------------
// Utility math helpers

static inline u32 ek_phys_next_pow2(u32 v) {
  if (v <= 1u) return 1u;
  v--;
  v |= v >> 1;
  v |= v >> 2;
  v |= v >> 4;
  v |= v >> 8;
  v |= v >> 16;
  return v + 1u;
}

static inline bool ek_phys_f32_valid(f32 x) {
  // NaN != NaN; infinity has exponent 0xFF.
  u32 bits;
  EK_MEM_COPY(&bits, &x, 4);
  return (bits & 0x7F800000u) != 0x7F800000u;
}

static inline u32 ek_phys_ctz32(u32 x) {
  return (u32)__builtin_ctz(x);
}

static inline u32 ek_phys_popcount64(u64 x) {
  return (u32)__builtin_popcountll((unsigned long long)x);
}

// Atomic bitwise OR using sp_atomic_u32_cas (check-before-CAS fast path for BVH moved flags).
EK_PHYS_INLINE u32 ek_phys_atomic_u32_or(sp_atomic_u32_t *val, u32 mask) {
  u32 cur = sp_atomic_u32_load(val, SP_ATOMIC_RELAXED);
  for (;;) {
    if ((cur & mask) == mask) return cur;
    if (sp_atomic_u32_cas(val, cur, cur | mask, SP_ATOMIC_ACQ_REL)) return cur;
    cur = sp_atomic_u32_load(val, SP_ATOMIC_RELAXED);
  }
}

// ---------------------------------------------------------------------------
// Arena-backed power-of-2 slab recycler (zero malloc/free, 100% arena-resident).
// Used strictly for variable-distribution internal bucket arrays (graph color
// slices, persistent island link lists, sleeping solver sets, sensor overlaps)
// whose sum across buckets is bounded by fixed world pool capacities.
// All bytes live in the caller's ek_arena_t, so arena snapshot/restore works verbatim.

#define EK_PHYS_SLAB_MIN_SHIFT 6u   // 64 bytes minimum block
#define EK_PHYS_SLAB_CLASSES   22u  // 64 B .. 128 MB

typedef struct ek_phys_slab_node {
  struct ek_phys_slab_node *next;
} ek_phys_slab_node_t;

typedef struct {
  ek_arena_t *arena;
  ek_phys_slab_node_t *free_lists[EK_PHYS_SLAB_CLASSES];
  u64 live_bytes;
  u64 allocated_bytes;
} ek_phys_slab_t;

static inline void ek_phys_slab_init(ek_phys_slab_t *slab, ek_arena_t *arena) {
  EK_MEM_ZERO(slab, sizeof(*slab));
  slab->arena = arena;
}

static inline u32 ek_phys_slab_class(u64 bytes) {
  u64 min_bytes = 1ull << EK_PHYS_SLAB_MIN_SHIFT;
  if (bytes <= min_bytes) return 0u;
  u64 v = bytes - 1ull;
  u32 bit = 63u - EK_CLZ64(v);
  u32 cls = (bit + 1u) - EK_PHYS_SLAB_MIN_SHIFT;
  EK_ASSERT(cls < EK_PHYS_SLAB_CLASSES);
  return cls;
}

static inline void *ek_phys_slab_alloc(ek_phys_slab_t *slab, u64 bytes) {
  if (bytes == 0ull) return NULL;
  u32 cls = ek_phys_slab_class(bytes);
  u64 block_bytes = 1ull << (cls + EK_PHYS_SLAB_MIN_SHIFT);
  ek_phys_slab_node_t *node = slab->free_lists[cls];
  if (node) {
    slab->free_lists[cls] = node->next;
    EK_MEM_ZERO(node, block_bytes);
    slab->live_bytes += block_bytes;
    return node;
  }
  void *mem = ek_arena_push(slab->arena, block_bytes, 64u);
  slab->allocated_bytes += block_bytes;
  slab->live_bytes += block_bytes;
  return mem;
}

static inline void ek_phys_slab_free(ek_phys_slab_t *slab, void *ptr, u64 bytes) {
  if (!ptr || bytes == 0ull) return;
  u32 cls = ek_phys_slab_class(bytes);
  u64 block_bytes = 1ull << (cls + EK_PHYS_SLAB_MIN_SHIFT);
  ek_phys_slab_node_t *node = (ek_phys_slab_node_t *)ptr;
  node->next = slab->free_lists[cls];
  slab->free_lists[cls] = node;
  EK_ASSERT(slab->live_bytes >= block_bytes);
  slab->live_bytes -= block_bytes;
}

static inline void *ek_phys_slab_realloc(ek_phys_slab_t *slab, void *old_ptr, u64 old_bytes, u64 new_bytes) {
  if (new_bytes == 0ull) {
    ek_phys_slab_free(slab, old_ptr, old_bytes);
    return NULL;
  }
  if (old_ptr && old_bytes > 0ull && ek_phys_slab_class(old_bytes) == ek_phys_slab_class(new_bytes)) {
    return old_ptr;
  }
  void *new_ptr = ek_phys_slab_alloc(slab, new_bytes);
  if (old_ptr && old_bytes > 0ull) {
    u64 copy_bytes = old_bytes < new_bytes ? old_bytes : new_bytes;
    EK_MEM_COPY(new_ptr, old_ptr, copy_bytes);
    ek_phys_slab_free(slab, old_ptr, old_bytes);
  }
  return new_ptr;
}

static inline f32 ek_phys_minf(f32 a, f32 b) { return a < b ? a : b; }
static inline f32 ek_phys_maxf(f32 a, f32 b) { return a > b ? a : b; }
static inline f32 ek_phys_clampf(f32 x, f32 lo, f32 hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

// ---------------------------------------------------------------------------
// Soft Step constraint parameters & implicit spring-damper (Erin Catto, Box2D v3 / Box3D)

typedef struct {
  f32 bias_rate;
  f32 mass_scale;
  f32 impulse_scale;
} ek_phys_softness_t;

static inline ek_phys_softness_t ek_phys_make_soft(f32 hertz, f32 zeta, f32 h) {
  if (hertz <= 0.0f) {
    return (ek_phys_softness_t){ 0.0f, 0.0f, 0.0f };
  }
  f32 omega = 2.0f * EK_PI * hertz;
  f32 a1 = 2.0f * zeta + h * omega;
  f32 a2 = h * omega * a1;
  f32 a3 = 1.0f / (1.0f + a2);
  // Invariant: mass_scale + impulse_scale == 1.
  return (ek_phys_softness_t){
    .bias_rate = omega / a1,
    .mass_scale = a2 * a3,
    .impulse_scale = a3,
  };
}

// Implicit Euler spring-damper step (used by Pogo joints).
// Box2D's b2SpringDamper: the new velocity of a damped spring after one step h.
static inline f32 ek_phys_spring_damper(f32 hertz, f32 zeta, f32 position, f32 velocity, f32 h) {
  f32 omega = 2.0f * EK_PI * hertz;
  f32 omega_h = omega * h;
  return (velocity - omega * omega_h * position) / (1.0f + 2.0f * zeta * omega_h + omega_h * omega_h);
}

// ---------------------------------------------------------------------------
// Fixed-capacity arena-backed bitset

typedef struct {
  u64 *bits;
  u32 block_count;
  u32 bit_capacity;
} ek_phys_bitset_t;

static inline ek_phys_bitset_t ek_phys_bitset_create(ek_arena_t *arena, u32 bit_capacity) {
  u32 blocks = (bit_capacity + 63u) / 64u;
  if (blocks == 0u) blocks = 1u;
  u64 *bits = EK_PUSH_ARRAY(arena, u64, blocks);
  return (ek_phys_bitset_t){
    .bits = bits,
    .block_count = blocks,
    .bit_capacity = blocks * 64u,
  };
}

static inline void ek_phys_bitset_clear_all(ek_phys_bitset_t *bs) {
  EK_MEM_ZERO(bs->bits, (u64)bs->block_count * sizeof(u64));
}

static inline void ek_phys_bitset_clear_prefix(ek_phys_bitset_t *bs, u32 bit_count) {
  u32 blocks = (bit_count + 63u) / 64u;
  if (blocks > bs->block_count) blocks = bs->block_count;
  if (blocks > 0u) EK_MEM_ZERO(bs->bits, (u64)blocks * sizeof(u64));
}

static inline void ek_phys_bitset_set(ek_phys_bitset_t *bs, u32 bit_index) {
  u32 block = bit_index >> 6u;
  EK_ASSERT(block < bs->block_count);
  bs->bits[block] |= 1ull << (bit_index & 63u);
}

static inline void ek_phys_bitset_clear(ek_phys_bitset_t *bs, u32 bit_index) {
  u32 block = bit_index >> 6u;
  if (block >= bs->block_count) return;
  bs->bits[block] &= ~(1ull << (bit_index & 63u));
}

static inline bool ek_phys_bitset_get(const ek_phys_bitset_t *bs, u32 bit_index) {
  u32 block = bit_index >> 6u;
  if (block >= bs->block_count) return false;
  return (bs->bits[block] & (1ull << (bit_index & 63u))) != 0ull;
}

static inline void ek_phys_bitset_or_into(ek_phys_bitset_t *dst, const ek_phys_bitset_t *src, u32 bit_count) {
  u32 blocks = (bit_count + 63u) / 64u;
  if (blocks > dst->block_count) blocks = dst->block_count;
  if (blocks > src->block_count) blocks = src->block_count;
  for (u32 i = 0; i < blocks; i++) {
    dst->bits[i] |= src->bits[i];
  }
}

static inline u32 ek_phys_bitset_count(const ek_phys_bitset_t *bs) {
  u32 total = 0u;
  for (u32 i = 0; i < bs->block_count; i++) {
    total += ek_phys_popcount64(bs->bits[i]);
  }
  return total;
}

// ---------------------------------------------------------------------------
// Deterministic fixed-capacity open-addressed 64-bit pair hash set
// Keys MUST be non-zero (0 marks an empty slot).
// Load factor stays <= 0.5 when initialized with capacity >= next_pow2(max_items * 2).

static inline u64 ek_phys_pair_key_2d(u32 a, u32 b) {
  // Store 1-based indices so key is never 0 even for shape (0, 0).
  u64 k1 = (u64)a + 1ull;
  u64 k2 = (u64)b + 1ull;
  return k1 < k2 ? (k1 << 32u) | k2 : (k2 << 32u) | k1;
}

EK_PHYS_INLINE u64 ek_phys_hash64(u64 key) {
  u64 h = key;
  h ^= h >> 33u;
  h *= 0xff51afd7ed558ccdull;
  h ^= h >> 33u;
  h *= 0xc4ceb9fe1a85ec53ull;
  h ^= h >> 33u;
  return h;
}

typedef struct {
  u64 *keys;
  u32 capacity; // power of 2
  u32 mask;     // capacity - 1
  u32 count;
} ek_phys_pair_set_t;

static inline ek_phys_pair_set_t ek_phys_pair_set_create(ek_arena_t *arena, u32 max_items) {
  u32 cap = ek_phys_next_pow2(max_items < 8u ? 16u : max_items * 2u);
  u64 *keys = EK_PUSH_ARRAY(arena, u64, cap);
  return (ek_phys_pair_set_t){
    .keys = keys,
    .capacity = cap,
    .mask = cap - 1u,
    .count = 0u,
  };
}

static inline void ek_phys_pair_set_clear(ek_phys_pair_set_t *set) {
  EK_MEM_ZERO(set->keys, (u64)set->capacity * sizeof(u64));
  set->count = 0u;
}

EK_PHYS_INLINE void ek_phys_pair_set_prefetch(const ek_phys_pair_set_t *set, u64 hash) {
  u32 slot = (u32)hash & set->mask;
  EK_PREFETCH(&set->keys[slot]);
}

EK_PHYS_INLINE bool ek_phys_pair_set_contains_hashed(const ek_phys_pair_set_t *set, u64 key, u64 hash) {
  EK_ASSERT(key != 0ull);
  u32 mask = set->mask;
  u32 index = (u32)hash & mask;
  while (set->keys[index] != 0ull) {
    if (set->keys[index] == key) return true;
    index = (index + 1u) & mask;
  }
  return false;
}

EK_PHYS_INLINE bool ek_phys_pair_set_contains(const ek_phys_pair_set_t *set, u64 key) {
  return ek_phys_pair_set_contains_hashed(set, key, ek_phys_hash64(key));
}

// Returns true if key was already present; false if newly inserted.
// Note: caller ensures count < capacity - 1 (returns true if table is full to prevent infinite probe).
static inline bool ek_phys_pair_set_add(ek_phys_pair_set_t *set, u64 key) {
  EK_ASSERT(key != 0ull);
  u32 mask = set->mask;
  u32 index = (u32)ek_phys_hash64(key) & mask;
  while (set->keys[index] != 0ull) {
    if (set->keys[index] == key) return true;
    index = (index + 1u) & mask;
  }
  if (set->count + 1u >= set->capacity) return true;
  set->keys[index] = key;
  set->count++;
  return false;
}

// Backward-shift deletion (no tombstones!). Returns true if key was found and removed.
static inline bool ek_phys_pair_set_remove(ek_phys_pair_set_t *set, u64 key) {
  EK_ASSERT(key != 0ull);
  u32 mask = set->mask;
  u32 index = (u32)ek_phys_hash64(key) & mask;
  while (set->keys[index] != 0ull) {
    if (set->keys[index] == key) break;
    index = (index + 1u) & mask;
  }
  if (set->keys[index] == 0ull) return false;

  // Shift subsequent displaced items back into the hole.
  u32 remove_idx = index;
  u32 scan = (remove_idx + 1u) & mask;
  while (set->keys[scan] != 0ull) {
    u32 natural = (u32)ek_phys_hash64(set->keys[scan]) & mask;
    // Distance from natural to scan >= distance from natural to remove_idx means scan can move back.
    u32 dist_scan = (scan - natural) & mask;
    u32 dist_hole = (remove_idx - natural) & mask;
    if (dist_hole < dist_scan) {
      set->keys[remove_idx] = set->keys[scan];
      remove_idx = scan;
    }
    scan = (scan + 1u) & mask;
  }
  set->keys[remove_idx] = 0ull;
  set->count--;
  return true;
}

// ---------------------------------------------------------------------------
// Deterministic FNV-1a 64-bit state hash (normalizes -0.0f -> +0.0f)

static inline u64 ek_phys_state_hash_init(void) {
  return 14695981039346656037ull;
}

static inline u64 ek_phys_state_hash_bytes(u64 h, const void *data, u64 len) {
  const u8 *p = (const u8 *)data;
  for (u64 i = 0; i < len; i++) {
    h ^= (u64)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

static inline u64 ek_phys_state_hash_u32(u64 h, u32 v) {
  return ek_phys_state_hash_bytes(h, &v, sizeof(v));
}

static inline u64 ek_phys_state_hash_f32(u64 h, f32 v) {
  if (v == 0.0f) v = 0.0f; // normalize -0.0f to +0.0f
  u32 bits;
  EK_MEM_COPY(&bits, &v, 4);
  return ek_phys_state_hash_u32(h, bits);
}

// ---------------------------------------------------------------------------
// Bepu2-style 64B cache-line padded solver work block

typedef struct {
  u32 start_index;
  u16 count;
  u8  block_type;
  u8  color_index;
} ek_phys_solver_block_t;

typedef struct {
  ek_phys_solver_block_t block;
  sp_atomic_u32_t sync_index;
  u8 padding[64u - sizeof(ek_phys_solver_block_t) - sizeof(sp_atomic_u32_t)];
} ek_phys_sync_block_t;

_Static_assert(sizeof(ek_phys_sync_block_t) == 64u, "ek_phys_sync_block_t must be 1 cache line (64B)");

// ---------------------------------------------------------------------------
// Portable no-FMA 4-wide SIMD float abstraction (scalar, SSE2, NEON, wasm_simd128)
// Deliberately avoids FMA (mul then add) for cross-ISA bit-exact determinism.

#if !defined(EK_PHYS_SCALAR_SIMD)
  #if defined(__SSE2__)
    #define EK_PHYS_SIMD_SSE2 1
    #include <emmintrin.h>
  #elif defined(__ARM_NEON) || defined(__aarch64__)
    #define EK_PHYS_SIMD_NEON 1
    #include <arm_neon.h>
  #elif defined(__wasm_simd128__)
    #define EK_PHYS_SIMD_WASM 1
    #include <wasm_simd128.h>
  #endif
#endif

#if defined(EK_PHYS_SIMD_SSE2)

typedef __m128 ek_f4_t;

EK_PHYS_INLINE ek_f4_t ek_f4_zero(void) { return _mm_setzero_ps(); }
EK_PHYS_INLINE ek_f4_t ek_f4_splat(f32 x) { return _mm_set1_ps(x); }
EK_PHYS_INLINE ek_f4_t ek_f4_load(const f32 *p) { return _mm_loadu_ps(p); }
EK_PHYS_INLINE void    ek_f4_store(f32 *p, ek_f4_t v) { _mm_storeu_ps(p, v); }
EK_PHYS_INLINE ek_f4_t ek_f4_add(ek_f4_t a, ek_f4_t b) { return _mm_add_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_sub(ek_f4_t a, ek_f4_t b) { return _mm_sub_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul(ek_f4_t a, ek_f4_t b) { return _mm_mul_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_div(ek_f4_t a, ek_f4_t b) { return _mm_div_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_add(ek_f4_t a, ek_f4_t b, ek_f4_t c) { return _mm_add_ps(a, _mm_mul_ps(b, c)); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_sub(ek_f4_t a, ek_f4_t b, ek_f4_t c) { return _mm_sub_ps(a, _mm_mul_ps(b, c)); }
EK_PHYS_INLINE ek_f4_t ek_f4_min(ek_f4_t a, ek_f4_t b) { return _mm_min_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_max(ek_f4_t a, ek_f4_t b) { return _mm_max_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_neg(ek_f4_t a) { return _mm_sub_ps(_mm_setzero_ps(), a); }
EK_PHYS_INLINE ek_f4_t ek_f4_gt(ek_f4_t a, ek_f4_t b) { return _mm_cmpgt_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_lt(ek_f4_t a, ek_f4_t b) { return _mm_cmplt_ps(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_select(ek_f4_t mask, ek_f4_t a, ek_f4_t b) {
  return _mm_or_ps(_mm_and_ps(mask, a), _mm_andnot_ps(mask, b));
}

#elif defined(EK_PHYS_SIMD_NEON)

typedef float32x4_t ek_f4_t;

EK_PHYS_INLINE ek_f4_t ek_f4_zero(void) { return vdupq_n_f32(0.0f); }
EK_PHYS_INLINE ek_f4_t ek_f4_splat(f32 x) { return vdupq_n_f32(x); }
EK_PHYS_INLINE ek_f4_t ek_f4_load(const f32 *p) { return vld1q_f32(p); }
EK_PHYS_INLINE void    ek_f4_store(f32 *p, ek_f4_t v) { vst1q_f32(p, v); }
EK_PHYS_INLINE ek_f4_t ek_f4_add(ek_f4_t a, ek_f4_t b) { return vaddq_f32(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_sub(ek_f4_t a, ek_f4_t b) { return vsubq_f32(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul(ek_f4_t a, ek_f4_t b) { return vmulq_f32(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_div(ek_f4_t a, ek_f4_t b) { return vdivq_f32(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_add(ek_f4_t a, ek_f4_t b, ek_f4_t c) { return vaddq_f32(a, vmulq_f32(b, c)); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_sub(ek_f4_t a, ek_f4_t b, ek_f4_t c) { return vsubq_f32(a, vmulq_f32(b, c)); }
EK_PHYS_INLINE ek_f4_t ek_f4_min(ek_f4_t a, ek_f4_t b) { return vminq_f32(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_max(ek_f4_t a, ek_f4_t b) { return vmaxq_f32(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_neg(ek_f4_t a) { return vnegq_f32(a); }
EK_PHYS_INLINE ek_f4_t ek_f4_gt(ek_f4_t a, ek_f4_t b) { return vreinterpretq_f32_u32(vcgtq_f32(a, b)); }
EK_PHYS_INLINE ek_f4_t ek_f4_lt(ek_f4_t a, ek_f4_t b) { return vreinterpretq_f32_u32(vcltq_f32(a, b)); }
EK_PHYS_INLINE ek_f4_t ek_f4_select(ek_f4_t mask, ek_f4_t a, ek_f4_t b) {
  return vbslq_f32(vreinterpretq_u32_f32(mask), a, b);
}

#elif defined(EK_PHYS_SIMD_WASM)

typedef v128_t ek_f4_t;

EK_PHYS_INLINE ek_f4_t ek_f4_zero(void) { return wasm_f32x4_splat(0.0f); }
EK_PHYS_INLINE ek_f4_t ek_f4_splat(f32 x) { return wasm_f32x4_splat(x); }
EK_PHYS_INLINE ek_f4_t ek_f4_load(const f32 *p) { return wasm_v128_load(p); }
EK_PHYS_INLINE void    ek_f4_store(f32 *p, ek_f4_t v) { wasm_v128_store(p, v); }
EK_PHYS_INLINE ek_f4_t ek_f4_add(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_add(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_sub(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_sub(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_mul(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_div(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_div(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_add(ek_f4_t a, ek_f4_t b, ek_f4_t c) { return wasm_f32x4_add(a, wasm_f32x4_mul(b, c)); }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_sub(ek_f4_t a, ek_f4_t b, ek_f4_t c) { return wasm_f32x4_sub(a, wasm_f32x4_mul(b, c)); }
EK_PHYS_INLINE ek_f4_t ek_f4_min(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_min(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_max(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_max(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_neg(ek_f4_t a) { return wasm_f32x4_neg(a); }
EK_PHYS_INLINE ek_f4_t ek_f4_gt(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_gt(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_lt(ek_f4_t a, ek_f4_t b) { return wasm_f32x4_lt(a, b); }
EK_PHYS_INLINE ek_f4_t ek_f4_select(ek_f4_t mask, ek_f4_t a, ek_f4_t b) {
  return wasm_v128_bitselect(a, b, mask);
}

#else

typedef struct { f32 x, y, z, w; } ek_f4_t;

EK_PHYS_INLINE ek_f4_t ek_f4_zero(void) { return (ek_f4_t){ 0.0f, 0.0f, 0.0f, 0.0f }; }
EK_PHYS_INLINE ek_f4_t ek_f4_splat(f32 x) { return (ek_f4_t){ x, x, x, x }; }
EK_PHYS_INLINE ek_f4_t ek_f4_load(const f32 *p) { return (ek_f4_t){ p[0], p[1], p[2], p[3] }; }
EK_PHYS_INLINE void    ek_f4_store(f32 *p, ek_f4_t v) { p[0] = v.x; p[1] = v.y; p[2] = v.z; p[3] = v.w; }
EK_PHYS_INLINE ek_f4_t ek_f4_add(ek_f4_t a, ek_f4_t b) { return (ek_f4_t){ a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w }; }
EK_PHYS_INLINE ek_f4_t ek_f4_sub(ek_f4_t a, ek_f4_t b) { return (ek_f4_t){ a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w }; }
EK_PHYS_INLINE ek_f4_t ek_f4_mul(ek_f4_t a, ek_f4_t b) { return (ek_f4_t){ a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w }; }
EK_PHYS_INLINE ek_f4_t ek_f4_div(ek_f4_t a, ek_f4_t b) { return (ek_f4_t){ a.x / b.x, a.y / b.y, a.z / b.z, a.w / b.w }; }
EK_PHYS_INLINE ek_f4_t ek_f4_mul_add(ek_f4_t a, ek_f4_t b, ek_f4_t c) {
  return (ek_f4_t){ a.x + b.x * c.x, a.y + b.y * c.y, a.z + b.z * c.z, a.w + b.w * c.w };
}
EK_PHYS_INLINE ek_f4_t ek_f4_mul_sub(ek_f4_t a, ek_f4_t b, ek_f4_t c) {
  return (ek_f4_t){ a.x - b.x * c.x, a.y - b.y * c.y, a.z - b.z * c.z, a.w - b.w * c.w };
}
EK_PHYS_INLINE ek_f4_t ek_f4_min(ek_f4_t a, ek_f4_t b) {
  return (ek_f4_t){ ek_phys_minf(a.x, b.x), ek_phys_minf(a.y, b.y), ek_phys_minf(a.z, b.z), ek_phys_minf(a.w, b.w) };
}
EK_PHYS_INLINE ek_f4_t ek_f4_max(ek_f4_t a, ek_f4_t b) {
  return (ek_f4_t){ ek_phys_maxf(a.x, b.x), ek_phys_maxf(a.y, b.y), ek_phys_maxf(a.z, b.z), ek_phys_maxf(a.w, b.w) };
}
EK_PHYS_INLINE ek_f4_t ek_f4_neg(ek_f4_t a) { return (ek_f4_t){ -a.x, -a.y, -a.z, -a.w }; }
EK_PHYS_INLINE ek_f4_t ek_f4_gt(ek_f4_t a, ek_f4_t b) {
  return (ek_f4_t){ a.x > b.x ? 1.0f : 0.0f, a.y > b.y ? 1.0f : 0.0f, a.z > b.z ? 1.0f : 0.0f, a.w > b.w ? 1.0f : 0.0f };
}
EK_PHYS_INLINE ek_f4_t ek_f4_lt(ek_f4_t a, ek_f4_t b) {
  return (ek_f4_t){ a.x < b.x ? 1.0f : 0.0f, a.y < b.y ? 1.0f : 0.0f, a.z < b.z ? 1.0f : 0.0f, a.w < b.w ? 1.0f : 0.0f };
}
EK_PHYS_INLINE ek_f4_t ek_f4_select(ek_f4_t mask, ek_f4_t a, ek_f4_t b) {
  return (ek_f4_t){ mask.x != 0.0f ? a.x : b.x, mask.y != 0.0f ? a.y : b.y,
                    mask.z != 0.0f ? a.z : b.z, mask.w != 0.0f ? a.w : b.w };
}

#endif

EK_PHYS_INLINE ek_f4_t ek_f4_clamp(ek_f4_t v, ek_f4_t lo, ek_f4_t hi) {
  return ek_f4_min(ek_f4_max(v, lo), hi);
}

// ---------------------------------------------------------------------------
// Width-parametric solver SIMD float (8-wide AVX2 when __AVX2__, else 4-wide ek_f4_t)
// Deliberately no FMA (mul then add) -> bit-exact deterministic across Scalar/SSE2/NEON/WASM/AVX2.

#if !defined(EK_PHYS_SCALAR_SIMD) && defined(__AVX2__)
  #define EK_PHYS_SIMD_AVX2 1
  #define EK_PHYS_SIMD_WIDTH 8u
  #include <immintrin.h>

typedef __m256 ek_fw_t;

EK_PHYS_INLINE ek_fw_t ek_fw_zero(void) { return _mm256_setzero_ps(); }
EK_PHYS_INLINE ek_fw_t ek_fw_splat(f32 x) { return _mm256_set1_ps(x); }
EK_PHYS_INLINE ek_fw_t ek_fw_load(const f32 *p) { return _mm256_loadu_ps(p); }
EK_PHYS_INLINE void    ek_fw_store(f32 *p, ek_fw_t v) { _mm256_storeu_ps(p, v); }
EK_PHYS_INLINE ek_fw_t ek_fw_add(ek_fw_t a, ek_fw_t b) { return _mm256_add_ps(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_sub(ek_fw_t a, ek_fw_t b) { return _mm256_sub_ps(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_mul(ek_fw_t a, ek_fw_t b) { return _mm256_mul_ps(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_div(ek_fw_t a, ek_fw_t b) { return _mm256_div_ps(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_mul_add(ek_fw_t a, ek_fw_t b, ek_fw_t c) { return _mm256_add_ps(a, _mm256_mul_ps(b, c)); }
EK_PHYS_INLINE ek_fw_t ek_fw_mul_sub(ek_fw_t a, ek_fw_t b, ek_fw_t c) { return _mm256_sub_ps(a, _mm256_mul_ps(b, c)); }
EK_PHYS_INLINE ek_fw_t ek_fw_min(ek_fw_t a, ek_fw_t b) { return _mm256_min_ps(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_max(ek_fw_t a, ek_fw_t b) { return _mm256_max_ps(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_neg(ek_fw_t a) { return _mm256_xor_ps(a, _mm256_set1_ps(-0.0f)); }
EK_PHYS_INLINE ek_fw_t ek_fw_gt(ek_fw_t a, ek_fw_t b) { return _mm256_cmp_ps(a, b, _CMP_GT_OQ); }
EK_PHYS_INLINE ek_fw_t ek_fw_lt(ek_fw_t a, ek_fw_t b) { return _mm256_cmp_ps(a, b, _CMP_LT_OQ); }
EK_PHYS_INLINE ek_fw_t ek_fw_select(ek_fw_t mask, ek_fw_t a, ek_fw_t b) { return _mm256_blendv_ps(b, a, mask); }
EK_PHYS_INLINE bool    ek_fw_any_gt_zero(ek_fw_t v) { return _mm256_movemask_ps(_mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_GT_OQ)) != 0; }
EK_PHYS_INLINE bool    ek_fw_any_ne_zero(ek_fw_t v) { return _mm256_movemask_ps(_mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_NEQ_UQ)) != 0; }
EK_PHYS_INLINE ek_fw_t ek_fw_and(ek_fw_t a, ek_fw_t b) { return _mm256_and_ps(a, b); }

#else
  #define EK_PHYS_SIMD_WIDTH 4u

typedef ek_f4_t ek_fw_t;

EK_PHYS_INLINE ek_fw_t ek_fw_zero(void) { return ek_f4_zero(); }
EK_PHYS_INLINE ek_fw_t ek_fw_splat(f32 x) { return ek_f4_splat(x); }
EK_PHYS_INLINE ek_fw_t ek_fw_load(const f32 *p) { return ek_f4_load(p); }
EK_PHYS_INLINE void    ek_fw_store(f32 *p, ek_fw_t v) { ek_f4_store(p, v); }
EK_PHYS_INLINE ek_fw_t ek_fw_add(ek_fw_t a, ek_fw_t b) { return ek_f4_add(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_sub(ek_fw_t a, ek_fw_t b) { return ek_f4_sub(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_mul(ek_fw_t a, ek_fw_t b) { return ek_f4_mul(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_div(ek_fw_t a, ek_fw_t b) { return ek_f4_div(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_mul_add(ek_fw_t a, ek_fw_t b, ek_fw_t c) { return ek_f4_mul_add(a, b, c); }
EK_PHYS_INLINE ek_fw_t ek_fw_mul_sub(ek_fw_t a, ek_fw_t b, ek_fw_t c) { return ek_f4_mul_sub(a, b, c); }
EK_PHYS_INLINE ek_fw_t ek_fw_min(ek_fw_t a, ek_fw_t b) { return ek_f4_min(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_max(ek_fw_t a, ek_fw_t b) { return ek_f4_max(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_neg(ek_fw_t a) { return ek_f4_neg(a); }
EK_PHYS_INLINE ek_fw_t ek_fw_gt(ek_fw_t a, ek_fw_t b) { return ek_f4_gt(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_lt(ek_fw_t a, ek_fw_t b) { return ek_f4_lt(a, b); }
EK_PHYS_INLINE ek_fw_t ek_fw_select(ek_fw_t mask, ek_fw_t a, ek_fw_t b) { return ek_f4_select(mask, a, b); }
EK_PHYS_INLINE bool    ek_fw_any_gt_zero(ek_fw_t v) {
#if defined(EK_PHYS_SIMD_SSE2)
  return _mm_movemask_ps(_mm_cmpgt_ps(v, _mm_setzero_ps())) != 0;
#else
  f32 tmp[4]; ek_f4_store(tmp, v);
  return tmp[0] > 0.0f || tmp[1] > 0.0f || tmp[2] > 0.0f || tmp[3] > 0.0f;
#endif
}
EK_PHYS_INLINE bool    ek_fw_any_ne_zero(ek_fw_t v) {
  f32 tmp[4]; ek_f4_store(tmp, v);
  return tmp[0] != 0.0f || tmp[1] != 0.0f || tmp[2] != 0.0f || tmp[3] != 0.0f;
}
// Lane masks: all bits set or clear.
EK_PHYS_INLINE ek_fw_t ek_fw_and(ek_fw_t a, ek_fw_t b) { return ek_f4_select(a, b, ek_f4_zero()); }

#endif

#endif
