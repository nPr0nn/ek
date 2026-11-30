// Radix sorts (ek_sort.h).
//
// Sorting is memory bound, and an LSD pass that scatters into thousands of
// buckets keeps more write streams open than L1 holds. So: one MSD pass on
// the top 8 bits of the range scatters into 256 buckets (256 streams fit),
// then each bucket, a few KB for most frames, sorts on the remaining bits
// with LSD passes that stay in cache. Buckets are independent: lanes take
// them one by one. Both steps are stable, so the sort is.
//
// Wide, the MSD pass: every lane counts its share's digits, then works out
// where its items go (all lanes' smaller digits first, then earlier lanes'
// equal ones), then scatters. When one bucket would hold over a quarter of
// the keys, the lane that takes it would sort them alone while the others
// wait (3D: 100k meshes of one mesh and material): then LSD passes instead,
// each one wide the same way.

#define EK_SORT_MSD_BITS 8u // measured: 10 bits is 4% faster at 800k keys, 11 slower
#define EK_SORT_MSD_BUCKETS (1u << EK_SORT_MSD_BITS)
#define EK_SORT_LSD_BITS 8u

static inline u32 ek_sort_digit(u64 key, u32 shift, u32 mask) {
  return (u32)(key >> shift) & mask;
}

#define EK_SORT_LOCAL 16384u // keys a bucket may hold and still sort in cache (128 KB)

// Stable LSD of n keys by bits [lo, hi), 8-bit digits, every pass's counts
// from one read. A pass whose digit is the same for every key is skipped
// (common: equal depths). The keys start in (sk, sv) and end in (dk, dv); the
// two alternate, so an odd number of passes needs no copy.
static void ek_sort_lsd(u64 *sk, u32 *sv, u64 *dk, u32 *dv, u64 n, u32 lo, u32 hi) {
  u32 passes = lo < hi ? (hi - lo + EK_SORT_LSD_BITS - 1u) / EK_SORT_LSD_BITS : 0u;
  u32 offsets[(64u + EK_SORT_LSD_BITS - 1u) / EK_SORT_LSD_BITS][1u << EK_SORT_LSD_BITS];
  if (n >= 2 && passes) {
    EK_MEM_ZERO(offsets, (u64)passes * sizeof(offsets[0]));
    for (u64 i = 0; i < n; i++) {
      u64 key = sk[i] >> lo;
      for (u32 p = 0; p < passes; p++) offsets[p][(u32)(key >> (p * EK_SORT_LSD_BITS)) & 0xFFu]++;
    }
  }
  u64 *src_k = sk, *dst_k = dk;
  u32 *src_v = sv, *dst_v = dv;
  for (u32 p = 0; p < passes && n >= 2; p++) {
    u32 *offset = offsets[p];
    u32 base = 0;
    bool trivial = false;
    for (u32 d = 0; d < 256u; d++) {
      u32 c = offset[d];
      trivial = trivial || c == n;
      offset[d] = base;
      base += c;
    }
    if (trivial) continue;
    u32 shift = lo + p * EK_SORT_LSD_BITS;
    if (src_v) {
      for (u64 i = 0; i < n; i++) {
        u32 at = offset[ek_sort_digit(src_k[i], shift, 0xFFu)]++;
        dst_k[at] = src_k[i];
        dst_v[at] = src_v[i];
      }
    } else {
      for (u64 i = 0; i < n; i++) dst_k[offset[ek_sort_digit(src_k[i], shift, 0xFFu)]++] = src_k[i];
    }
    u64 *t = src_k;
    src_k = dst_k;
    dst_k = t;
    u32 *tv = src_v;
    src_v = dst_v;
    dst_v = tv;
  }
  if (src_k != dk) {
    EK_MEM_COPY(dk, src_k, n * sizeof(u64));
    if (sv) EK_MEM_COPY(dv, src_v, n * sizeof(u32));
  }
}

// Sorts (ik, iv)[0..n) by bits [lo, hi) into (ok, ov); the input is scratch
// afterwards. Small enough, or few bits left: LSD in cache. Else one more
// MSD split by the top 8 bits, each bucket sorted the same way: recursion at
// most (hi - lo) / 8 deep.
static void ek_sort_range(u64 *ik, u32 *iv, u64 *ok, u32 *ov, u64 n, u32 lo, u32 hi) {
  for (;;) {
    if (n <= EK_SORT_LOCAL || hi - lo <= 2u * EK_SORT_LSD_BITS) {
      ek_sort_lsd(ik, iv, ok, ov, n, lo, hi);
      return;
    }
    u32 msd_lo = hi - EK_SORT_MSD_BITS;
    u64 offset[EK_SORT_MSD_BUCKETS] = {0};
    for (u64 i = 0; i < n; i++) offset[ek_sort_digit(ik[i], msd_lo, 0xFFu)]++;
    bool trivial = false;
    u64 starts[EK_SORT_MSD_BUCKETS + 1];
    u64 base = 0;
    for (u32 d = 0; d < EK_SORT_MSD_BUCKETS; d++) {
      trivial = trivial || offset[d] == n;
      starts[d] = base;
      base += offset[d];
      offset[d] = starts[d];
    }
    starts[EK_SORT_MSD_BUCKETS] = base;
    if (trivial) { // every key has the same top digit: on to the next bits
      hi = msd_lo;
      continue;
    }
    if (iv) {
      for (u64 i = 0; i < n; i++) {
        u64 at = offset[ek_sort_digit(ik[i], msd_lo, 0xFFu)]++;
        ok[at] = ik[i];
        ov[at] = iv[i];
      }
    } else {
      for (u64 i = 0; i < n; i++) ok[offset[ek_sort_digit(ik[i], msd_lo, 0xFFu)]++] = ik[i];
    }
    for (u32 d = 0; d < EK_SORT_MSD_BUCKETS; d++) {
      u64 s = starts[d], c = starts[d + 1u] - s;
      if (c < 2) continue;
      // The bucket is in out: sort it into in's place, then home.
      ek_sort_range(ok + s, ov ? ov + s : NULL, ik + s, iv ? iv + s : NULL, c, lo, msd_lo);
      EK_MEM_COPY(ok + s, ik + s, c * sizeof(u64));
      if (ov) EK_MEM_COPY(ov + s, iv + s, c * sizeof(u32));
    }
    return;
  }
}

// After the first MSD pass the buckets are in tmp; each sorts by the
// remaining bits and lands back in keys at the same place.
static void ek_sort_bucket(u64 *keys, u32 *values, u64 *tmp_keys, u32 *tmp_values, u64 start, u64 end, u32 lo,
                           u32 hi) {
  u64 n = end - start;
  if (!n) return;
  ek_sort_range(tmp_keys + start, values ? tmp_values + start : NULL, keys + start, values ? values + start : NULL, n,
                lo, hi);
}

// Wide LSD, for keys that crowd into one MSD bucket (a frame where most
// meshes are one mesh and material): every pass, each lane counts its share's
// digits, then scatters them after all lanes' smaller digits and earlier
// lanes' equal ones, so it stays stable.
static void ek_sort_lsd_wide(u64 *keys, u32 *values, u64 *tmp_keys, u32 *tmp_values, u64 count, u32 lo, u32 hi,
                             ek_sort_hist_t *hist) {
  u32 lane = ek_lane_idx(), lanes = ek_lane_count();
  ek_range_t range = ek_lane_range(count);
  u64 *sk = keys, *dk = tmp_keys;
  u32 *sv = values, *dv = tmp_values;
  for (u32 shift = lo; shift < hi; shift += EK_SORT_LSD_BITS) {
    u32 mask = (1u << EK_MIN(EK_SORT_LSD_BITS, hi - shift)) - 1u;
    u32 *mine = hist->counts[lane];
    EK_MEM_ZERO(mine, (mask + 1u) * sizeof(u32));
    for (u64 i = range.min; i < range.max; i++) mine[ek_sort_digit(sk[i], shift, mask)]++;
    ek_lane_sync();
    u64 offset[1u << EK_SORT_LSD_BITS], base = 0;
    bool trivial = false;
    for (u32 d = 0; d <= mask; d++) {
      u64 before = base, start = base;
      for (u32 l = 0; l < lanes; l++) {
        if (l == lane) before = base;
        base += hist->counts[l][d];
      }
      offset[d] = before;
      trivial = trivial || base - start == count;
    }
    if (!trivial) { // (every key with one digit: nothing moves)
      if (sv) {
        for (u64 i = range.min; i < range.max; i++) {
          u64 at = offset[ek_sort_digit(sk[i], shift, mask)]++;
          dk[at] = sk[i];
          dv[at] = sv[i];
        }
      } else {
        for (u64 i = range.min; i < range.max; i++) dk[offset[ek_sort_digit(sk[i], shift, mask)]++] = sk[i];
      }
      u64 *t = sk;
      sk = dk;
      dk = t;
      u32 *tv = sv;
      sv = dv;
      dv = tv;
    }
    ek_lane_sync(); // the pass is written, and its counts read, before the next counts
  }
  if (sk != keys) {
    EK_MEM_COPY(keys + range.min, sk + range.min, (range.max - range.min) * sizeof(u64));
    if (values) EK_MEM_COPY(values + range.min, sv + range.min, (range.max - range.min) * sizeof(u32));
    ek_lane_sync();
  }
}

void ek_sort_u64_wide(u64 *keys, u32 *values, u64 *tmp_keys, u32 *tmp_values, u64 count, u32 lo, u32 hi,
                      ek_sort_hist_t *hist) {
  if (lo >= hi || count < 2) return;
  u32 lane = ek_lane_idx(), lanes = ek_lane_count();
  ek_range_t range = ek_lane_range(count);
  u32 msd_lo = hi > lo + EK_SORT_MSD_BITS ? hi - EK_SORT_MSD_BITS : lo;
  u32 mask = (1u << (hi - msd_lo)) - 1u;
  u32 *mine = hist->counts[lane];
  EK_MEM_ZERO(mine, EK_SORT_MSD_BUCKETS * sizeof(u32));
  for (u64 i = range.min; i < range.max; i++) mine[ek_sort_digit(keys[i], msd_lo, mask)]++;
  ek_lane_sync();
  u64 offset[EK_SORT_MSD_BUCKETS], starts[EK_SORT_MSD_BUCKETS + 1];
  u64 base = 0;
  for (u32 d = 0; d <= mask; d++) {
    u64 before = 0;
    starts[d] = base;
    for (u32 l = 0; l < lanes; l++) {
      if (l == lane) before = base;
      base += hist->counts[l][d];
    }
    offset[d] = before;
  }
  starts[mask + 1u] = base;
  if (msd_lo > lo) {
    u64 biggest = 0;
    for (u32 d = 0; d <= mask; d++) biggest = EK_MAX(biggest, starts[d + 1u] - starts[d]);
    if (biggest > count / 4u) { // one lane would sort most of the keys alone: LSD passes, wide
      ek_lane_sync();          // every lane has read the counts
      ek_sort_lsd_wide(keys, values, tmp_keys, tmp_values, count, lo, hi, hist);
      return;
    }
  }
  if (values) {
    for (u64 i = range.min; i < range.max; i++) {
      u64 at = offset[ek_sort_digit(keys[i], msd_lo, mask)]++;
      tmp_keys[at] = keys[i];
      tmp_values[at] = values[i];
    }
  } else {
    for (u64 i = range.min; i < range.max; i++) tmp_keys[offset[ek_sort_digit(keys[i], msd_lo, mask)]++] = keys[i];
  }
  ek_lane_sync(); // the buckets are in tmp; the counts say where
  // Buckets, claimed one at a time: their sizes vary.
  u64 *next = &hist->next;
  if (lane == 0) *next = 0; // nobody claims before the sync below
  ek_lane_sync();
  u64 b;
  while ((b = ek_lane_take(next)) <= mask) {
    ek_sort_bucket(keys, values, tmp_keys, tmp_values, starts[b], starts[b + 1u], lo, msd_lo);
  }
  ek_lane_sync();
}

void ek_sort_u64(u64 *keys, u32 *values, u64 *tmp_keys, u32 *tmp_values, u64 count, u32 lo, u32 hi) {
  if (lo >= hi || count < 2) return;
  u32 msd_lo = hi > lo + EK_SORT_MSD_BITS ? hi - EK_SORT_MSD_BITS : lo;
  u32 mask = (1u << (hi - msd_lo)) - 1u;
  u64 offset[EK_SORT_MSD_BUCKETS] = {0};
  for (u64 i = 0; i < count; i++) offset[ek_sort_digit(keys[i], msd_lo, mask)]++;
  u64 starts[EK_SORT_MSD_BUCKETS + 1];
  u64 base = 0;
  for (u32 d = 0; d <= mask; d++) {
    starts[d] = base;
    base += offset[d];
    offset[d] = starts[d];
  }
  starts[mask + 1u] = base;
  if (values) {
    for (u64 i = 0; i < count; i++) {
      u64 at = offset[ek_sort_digit(keys[i], msd_lo, mask)]++;
      tmp_keys[at] = keys[i];
      tmp_values[at] = values[i];
    }
  } else {
    for (u64 i = 0; i < count; i++) tmp_keys[offset[ek_sort_digit(keys[i], msd_lo, mask)]++] = keys[i];
  }
  for (u32 d = 0; d <= mask; d++) ek_sort_bucket(keys, values, tmp_keys, tmp_values, starts[d], starts[d + 1u], lo, msd_lo);
}
