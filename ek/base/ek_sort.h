#ifndef EK_SORT_H
#define EK_SORT_H

#include "base/ek_lane.h"

// Stable radix sorts of 64-bit keys, by the bits [lo, hi) only (the
// others are carried along: a payload can live in the low bits), optionally
// moving a 32-bit value with each key. Stable: equal keys keep their input
// order, on any lane count.
//
// One pass over memory scatters by the range's top 8 bits; each bucket then
// sorts in cache on the rest (ek_sort.c). Sorting is memory bound: pass the
// narrowest range that orders the keys (ek_sort_bits finds it from the OR
// and the AND of all keys), and pack payload into the key when it fits
// rather than passing values.
//
// keys (and values) sort in place; tmp_keys and tmp_values are the same
// size, scratch. values and tmp_values may be NULL.

// The wide sort's shared state: per-lane counts and the bucket counter.
typedef struct {
  u32 counts[EK_LANE_MAX][256];
  u64 next;
} ek_sort_hist_t;

// Every lane calls it together (it syncs); each sorts its share of every pass.
void ek_sort_u64_wide(u64 *keys, u32 *values, u64 *tmp_keys, u32 *tmp_values, u64 count, u32 lo, u32 hi,
                      ek_sort_hist_t *hist);

// The same on the calling thread alone (no syncs): for counts too small to
// be worth waking lanes.
void ek_sort_u64(u64 *keys, u32 *values, u64 *tmp_keys, u32 *tmp_values, u64 count, u32 lo, u32 hi);

// The bits where keys differ, from the OR and the AND of all of them: [lo, hi).
// Equal keys give lo == hi (nothing to sort).
static inline void ek_sort_bits(u64 keys_or, u64 keys_and, u32 *lo, u32 *hi) {
  u64 differ = keys_or ^ keys_and;
  *lo = differ ? EK_CTZ64(differ) : 0u;
  *hi = differ ? 64u - EK_CLZ64(differ) : 0u;
}

// Sortable bits of an f32: unsigned order matches float order (-0 before +0).
static inline u32 ek_sort_f32_key(f32 v) {
  u32 bits;
  EK_MEM_COPY(&bits, &v, 4);
  return bits & 0x80000000u ? ~bits : bits | 0x80000000u;
}

#endif
