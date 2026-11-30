// Random numbers (ek_random.h).

#define EK_PCG_MULT 6364136223846793005ull

ek_rng_t ek_rng_seed(u64 seed, u64 stream) {
  // pcg32_srandom_r: step once, add the seed, step again.
  ek_rng_t rng = { .state = 0, .inc = (stream << 1u) | 1u };
  ek_rng_u32(&rng);
  rng.state += seed;
  ek_rng_u32(&rng);
  return rng;
}

u32 ek_rng_u32(ek_rng_t *rng) {
  u64 old = rng->state;
  rng->state = old * EK_PCG_MULT + rng->inc;
  u32 xorshifted = (u32)(((old >> 18u) ^ old) >> 27u);
  u32 rot = (u32)(old >> 59u);
  return (xorshifted >> rot) | (xorshifted << ((-rot) & 31u));
}

u64 ek_rng_u64(ek_rng_t *rng) {
  u64 hi = ek_rng_u32(rng);
  return hi << 32 | ek_rng_u32(rng);
}

f32 ek_rng_f32(ek_rng_t *rng) {
  return (f32)(ek_rng_u32(rng) >> 8) * (1.0f / 16777216.0f);
}

f64 ek_rng_f64(ek_rng_t *rng) {
  return (f64)(ek_rng_u64(rng) >> 11) * (1.0 / 9007199254740992.0);
}

// Lemire's multiply-and-reject: no division in the common case, no bias.
u32 ek_rng_below(ek_rng_t *rng, u32 bound) {
  if (!bound) return 0;
  u64 m = (u64)ek_rng_u32(rng) * bound;
  u32 low = (u32)m;
  if (low < bound) {
    u32 threshold = (0u - bound) % bound;
    while (low < threshold) {
      m = (u64)ek_rng_u32(rng) * bound;
      low = (u32)m;
    }
  }
  return (u32)(m >> 32);
}

s32 ek_rng_range(ek_rng_t *rng, s32 lo, s32 hi) {
  if (hi < lo) {
    s32 t = lo;
    lo = hi;
    hi = t;
  }
  u64 span = (u64)((s64)hi - (s64)lo) + 1u;
  u32 r = span > 0xFFFFFFFFull ? ek_rng_u32(rng) : ek_rng_below(rng, (u32)span); // the whole s32 range
  return (s32)((s64)lo + (s64)r);
}

f32 ek_rng_range_f32(ek_rng_t *rng, f32 lo, f32 hi) {
  return lo + (hi - lo) * ek_rng_f32(rng);
}

bool ek_rng_chance(ek_rng_t *rng, f32 probability) {
  return ek_rng_f32(rng) < probability;
}

void ek_rng_shuffle(ek_rng_t *rng, void *items, u64 count, u64 size) {
  u8 *p = items;
  u8 tmp[256];
  for (u64 i = count; i > 1; i--) {
    u64 j = i - 1u <= 0xFFFFFFFFu ? ek_rng_below(rng, (u32)i) : ek_rng_u64(rng) % i;
    if (j == i - 1u) continue;
    u8 *a = p + (i - 1u) * size, *b = p + j * size;
    for (u64 off = 0; off < size; off += sizeof(tmp)) { // swap through a small buffer
      u64 n = EK_MIN(size - off, (u64)sizeof(tmp));
      EK_MEM_COPY(tmp, a + off, n);
      EK_MEM_COPY(a + off, b + off, n);
      EK_MEM_COPY(b + off, tmp, n);
    }
  }
}

// Floyd's algorithm: count distinct values with one random draw each, and a
// small hash set of what has been taken.
s32 *ek_rng_sample(ek_rng_t *rng, ek_arena_t *arena, ek_arena_t *scratch, u32 count, s32 lo, s32 hi) {
  if (hi < lo) {
    s32 t = lo;
    lo = hi;
    hi = t;
  }
  u64 span = (u64)((s64)hi - (s64)lo) + 1u;
  if (count > span) return NULL;
  s32 *out = EK_PUSH_ARRAY(arena, s32, EK_MAX(count, 1u));
  ek_temp_t temp = ek_temp_begin(scratch);
  u64 cap = 16;
  while (cap < (u64)count * 2u) cap <<= 1;
  u64 *set = EK_PUSH_ARRAY(scratch, u64, cap); // value - lo + 1; 0 is empty
  for (u64 j = span - count; j < span; j++) {
    u64 t = j < 0xFFFFFFFFu ? ek_rng_below(rng, (u32)(j + 1u)) : ek_rng_u64(rng) % (j + 1u);
    // Take t, or j when t is already taken.
    u64 pick = t;
    for (u64 h = (t * 0x9E3779B97F4A7C15ull) & (cap - 1u); set[h]; h = (h + 1u) & (cap - 1u)) {
      if (set[h] == t + 1u) {
        pick = j;
        break;
      }
    }
    u64 h = (pick * 0x9E3779B97F4A7C15ull) & (cap - 1u);
    while (set[h]) h = (h + 1u) & (cap - 1u);
    set[h] = pick + 1u;
    out[j - (span - count)] = (s32)((s64)lo + (s64)pick);
  }
  ek_temp_end(temp);
  // Floyd's order is biased towards sorted: shuffle it.
  ek_rng_shuffle(rng, out, count, sizeof(s32));
  return out;
}

// SplitMix64's finalizer over seed and index: every input bit reaches every
// output bit.
static u64 ek_hash_rand_mix(u64 x) {
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}

u32 ek_hash_rand(u64 seed, u64 index) {
  return (u32)(ek_hash_rand_mix(ek_hash_rand_mix(seed + 0x9E3779B97F4A7C15ull) ^ index) >> 32);
}

f32 ek_hash_rand_f32(u64 seed, u64 index) {
  return (f32)(ek_hash_rand(seed, index) >> 8) * (1.0f / 16777216.0f);
}
