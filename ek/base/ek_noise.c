// Noise over space (ek_noise.h).

static u32 ek_noise_hash(s32 x, s32 y, s32 z, u32 seed) {
  u32 h = seed ^ ((u32)x * 0x8DA6B343u) ^ ((u32)y * 0xD8163841u) ^ ((u32)z * 0xCB1AB31Fu);
  h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
  h = (h ^ (h >> 12)) * 0x297A2D39u;
  return h ^ (h >> 15);
}

static s32 ek_noise_wrap(s32 i, s32 period) {
  if (!period) return i;
  i %= period;
  return i < 0 ? i + period : i;
}

static f32 ek_noise_fade(f32 t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

// The gradient's dot product with the way to the corner: 8 directions, or a cube's 12 edges.
static f32 ek_noise_grad(u32 h, f32 x, f32 y, f32 z, bool flat) {
  if (flat) {
    const f32 d = 0.707106781f;
    switch (h >> 29) {
      case 0: return x;
      case 1: return -x;
      case 2: return y;
      case 3: return -y;
      case 4: return (x + y) * d;
      case 5: return (x - y) * d;
      case 6: return (y - x) * d;
      default: return -(x + y) * d;
    }
  }
  h >>= 28;
  f32 u = h < 8u ? x : y, v = h < 4u ? y : h == 12u || h == 14u ? x : z;
  return ((h & 1u) ? -u : u) + ((h & 2u) ? -v : v);
}

static f32 ek_noise_one(ek_noise_kind_t kind, u32 seed, s32 period, f32 x, f32 y, f32 z, bool flat) {
  f32 fx = ek_floorf(x), fy = ek_floorf(y), fz = ek_floorf(z);
  s32 ix = (s32)fx, iy = (s32)fy, iz = (s32)fz;
  x -= fx;
  y -= fy;
  z -= fz;
  if (kind == EK_NOISE_CELLULAR || kind == EK_NOISE_CELL_EDGES) {
    f32 first = 1e9f, second = 1e9f;
    for (s32 c = flat ? 0 : -1; c <= (flat ? 0 : 1); c++) {
      for (s32 b = -1; b <= 1; b++) {
        for (s32 a = -1; a <= 1; a++) {
          u32 h = ek_noise_hash(ek_noise_wrap(ix + a, period), ek_noise_wrap(iy + b, period), flat ? 0 : ek_noise_wrap(iz + c, period), seed);
          f32 dx = (f32)a + (f32)(h & 1023u) / 1023.0f - x, dy = (f32)b + (f32)(h >> 10 & 1023u) / 1023.0f - y;
          f32 dz = flat ? 0.0f : (f32)c + (f32)(h >> 20 & 1023u) / 1023.0f - z, d = dx * dx + dy * dy + dz * dz;
          if (d < first) second = first, first = d;
          else if (d < second) second = d;
        }
      }
    }
    f32 v = kind == EK_NOISE_CELLULAR ? ek_sqrtf(first) : ek_sqrtf(second) - ek_sqrtf(first);
    return EK_MIN(v, 1.0f) * 2.0f - 1.0f;
  }
  f32 u = ek_noise_fade(x), v = ek_noise_fade(y), w = flat ? 0.0f : ek_noise_fade(z), plane[2] = { 0, 0 };
  for (s32 c = 0; c < (flat ? 1 : 2); c++) {
    f32 n[4];
    for (s32 k = 0; k < 4; k++) {
      s32 a = k & 1, b = k >> 1;
      u32 h = ek_noise_hash(ek_noise_wrap(ix + a, period), ek_noise_wrap(iy + b, period), flat ? 0 : ek_noise_wrap(iz + c, period), seed);
      n[k] = kind == EK_NOISE_VALUE ? (f32)(h >> 8) * (2.0f / 16777215.0f) - 1.0f : ek_noise_grad(h, x - (f32)a, y - (f32)b, z - (f32)c, flat);
    }
    f32 top = n[0] + (n[1] - n[0]) * u, bottom = n[2] + (n[3] - n[2]) * u;
    plane[c] = top + (bottom - top) * v;
  }
  f32 r = plane[0] + (plane[1] - plane[0]) * w;
  return kind == EK_NOISE_VALUE ? r : r * (flat ? 1.41421356f : 1.0f);
}

static f32 ek_noise_sum(const ek_noise_pattern_t *p, f32 x, f32 y, f32 z, bool flat) {
  u32 octaves = EK_CLAMP(p->octaves, 1u, 12u);
  f32 lacunarity = p->lacunarity > 0.0f ? p->lacunarity : 2.0f, gain = p->gain > 0.0f ? p->gain : 0.5f;
  f32 size = 1.0f, level = 1.0f, sum = 0.0f, total = 0.0f;
  for (u32 i = 0; i < octaves; i++) {
    s32 period = p->period ? EK_MAX((s32)((f32)p->period * size + 0.5f), 1) : 0;
    f32 n = ek_noise_one(p->kind, p->seed + i * 0x9E3779B9u, period, x * size, y * size, z * size, flat);
    if (p->ridged) n = 1.0f - 2.0f * ek_absf(n);
    sum += n * level;
    total += level;
    size *= lacunarity;
    level *= gain;
  }
  return sum / total;
}

f32 ek_noise_2d(const ek_noise_pattern_t *p, f32 x, f32 y) { return ek_noise_sum(p, x, y, 0.0f, true); }
f32 ek_noise_3d(const ek_noise_pattern_t *p, f32 x, f32 y, f32 z) { return ek_noise_sum(p, x, y, z, false); }
