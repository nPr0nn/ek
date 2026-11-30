#ifndef EK_RANDOM_H
#define EK_RANDOM_H

#include "base/ek_arena.h"

// Random numbers without global state. A generator is a value the game keeps
// in its own state (so replays and saves carry it), seeded explicitly: the
// same seed gives the same sequence on every platform.
//
// PCG32 (O'Neill, pcg-random.org): 64-bit state, 32-bit output, and a stream
// selector, so lanes or systems seeded with one seed and different streams
// never share a sequence.
//
// For wide code (particle i on whichever lane), ek_hash_rand needs no state at
// all: the same (seed, index) always gives the same number.
//
// Not for secrets: PCG is predictable from its output.

typedef struct {
  u64 state;
  u64 inc; // odd: which stream
} ek_rng_t;

ek_rng_t ek_rng_seed(u64 seed, u64 stream);

u32  ek_rng_u32(ek_rng_t *rng);
u64  ek_rng_u64(ek_rng_t *rng);
f32  ek_rng_f32(ek_rng_t *rng);                    // [0, 1), 24 bits
f64  ek_rng_f64(ek_rng_t *rng);                    // [0, 1), 53 bits
u32  ek_rng_below(ek_rng_t *rng, u32 bound);       // [0, bound), unbiased; 0 when bound is 0
s32  ek_rng_range(ek_rng_t *rng, s32 lo, s32 hi);  // [lo, hi], both included (raylib's GetRandomValue)
f32  ek_rng_range_f32(ek_rng_t *rng, f32 lo, f32 hi); // [lo, hi)
bool ek_rng_chance(ek_rng_t *rng, f32 probability);

// Fisher-Yates over count items of size bytes each.
void ek_rng_shuffle(ek_rng_t *rng, void *items, u64 count, u64 size);
// count distinct values from [lo, hi] in random order, in arena (raylib's
// LoadRandomSequence). scratch only during the call. NULL when count is more
// than the range holds.
s32 *ek_rng_sample(ek_rng_t *rng, ek_arena_t *arena, ek_arena_t *scratch, u32 count, s32 lo, s32 hi);

// Stateless: a well-mixed 32 bits from (seed, index); _f32 in [0, 1).
u32 ek_hash_rand(u64 seed, u64 index);
f32 ek_hash_rand_f32(u64 seed, u64 index);

#endif
