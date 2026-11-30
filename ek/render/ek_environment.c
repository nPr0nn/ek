// Environments for image-based lighting (ek_environment.h). Pure.

void ek_env_init(ek_env_t *env, ek_arena_t *arena, u32 width) {
  EK_ASSERT(width >= 16u && width <= 4096u && (width & (width - 1u)) == 0u && "environment width: a power of two, 16 to 4096");
  *env = (ek_env_t){ .width = width, .height = width / 2u };
  u32 levels = 1;
  while (levels < EK_ENV_MAX_LEVELS && (env->height >> levels) >= 8u) levels++;
  env->levels = levels;
  for (u32 k = 0; k < levels; k++) {
    u64 texels = (u64)ek_env_level_width(env, k) * ek_env_level_height(env, k);
    env->level[k] = EK_PUSH_ARRAY(arena, f32, texels * 4u);
    env->source[k] = EK_PUSH_ARRAY(arena, f32, texels * 4u);
  }
}

u32 ek_env_level_width(const ek_env_t *env, u32 level) {
  return EK_MAX(env->width >> level, 1u);
}

u32 ek_env_level_height(const ek_env_t *env, u32 level) {
  return EK_MAX(env->height >> level, 1u);
}

ek_vec3_t ek_env_dir(f32 u, f32 v) {
  f32 phi = (u - 0.5f) * 2.0f * EK_PI, theta = v * EK_PI;
  f32 st = ek_sinf(theta);
  return (ek_vec3_t){ st * ek_sinf(phi), ek_cosf(theta), -st * ek_cosf(phi) };
}

void ek_env_uv(ek_vec3_t d, f32 *u, f32 *v) {
  *u = ek_atan2f(d.x, -d.z) / (2.0f * EK_PI) + 0.5f;
  *v = ek_acosf(ek_clampf(d.y, -1.0f, 1.0f)) / EK_PI;
}

static f32 ek_env_smooth(f32 a, f32 b, f32 x) {
  f32 t = ek_clampf((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

ek_vec3_t ek_env_sky_radiance(const ek_env_sky_t *sky, ek_vec3_t d) {
  f32 c[3];
  if (d.y >= 0.0f) {
    // Brighter and paler towards the horizon.
    f32 t = 1.0f - d.y, h = t * t * t;
    for (u32 i = 0; i < 3; i++) c[i] = ek_lerpf(sky->zenith[i], sky->horizon[i], h);
  } else {
    f32 g = ek_env_smooth(0.0f, 0.12f, -d.y); // a soft edge, then the ground
    for (u32 i = 0; i < 3; i++) c[i] = ek_lerpf(sky->horizon[i], sky->ground[i], g);
  }
  if (ek_vec3_length_sq(sky->sun_direction) > 0.0f && d.y >= 0.0f) {
    // A faint glow around the sun (wide and smooth: the map holds it).
    f32 cos_a = ek_vec3_dot(d, ek_vec3_negate(ek_vec3_normalize(sky->sun_direction)));
    f32 glow = cos_a > 0.0f ? ek_powf(cos_a, 300.0f) * 0.02f : 0.0f;
    for (u32 i = 0; i < 3; i++) c[i] += sky->sun[i] * glow;
  }
  return (ek_vec3_t){ c[0], c[1], c[2] };
}

f32 ek_env_sun_disc(f32 x, f32 edge) {
  f32 cover = ek_clampf((1.0f - x) / EK_MAX(edge, 1e-4f) + 0.5f, 0.0f, 1.0f);
  f32 mu = ek_sqrtf(ek_clampf(1.0f - x * x, 0.0f, 1.0f));
  return cover * (1.0f - 0.6f * (1.0f - mu));
}

ek_vec3_t ek_env_sky_sun(const ek_env_sky_t *sky, ek_vec3_t d, f32 edge) {
  if (ek_vec3_length_sq(sky->sun_direction) <= 0.0f || d.y < 0.0f) return (ek_vec3_t){0}; // the ground hides it
  ek_vec3_t to_sun = ek_vec3_negate(ek_vec3_normalize(sky->sun_direction));
  if (ek_vec3_dot(d, to_sun) <= 0.0f) return (ek_vec3_t){0};
  // The angle from the sine (precise near the centre, where acos of the dot is not).
  f32 x = ek_asinf(EK_MIN(ek_vec3_length(ek_vec3_cross(d, to_sun)), 1.0f)) / (0.5f * EK_MAX(sky->sun_size, 1e-3f));
  f32 k = ek_env_sun_disc(x, edge);
  return (ek_vec3_t){ sky->sun[0] * k, sky->sun[1] * k, sky->sun[2] * k };
}

void ek_env_set_sun(ek_env_t *env, const ek_env_sky_t *sky) {
  if (ek_vec3_length_sq(sky->sun_direction) <= 0.0f) return;
  env->sun_to = ek_vec3_negate(ek_vec3_normalize(sky->sun_direction));
  env->sun_radius = 0.5f * EK_MAX(sky->sun_size, 1e-3f);
  for (u32 i = 0; i < 3; i++) env->sun[i] = sky->sun[i];
}

void ek_env_fill_sky(ek_env_t *env, const ek_env_sky_t *sky, u32 first, u32 last) {
  u32 w = env->width, h = env->height;
  // The source's disc gets a rim a texel wide; level 0 (the background and
  // mirror reflections) leaves it out: the renderer draws it sharp.
  f32 edge = EK_PI / (f32)h / (0.5f * EK_MAX(sky->sun_size, 1e-3f));
  for (u32 y = first; y < EK_MIN(last, h); y++) {
    for (u32 x = 0; x < w; x++) {
      ek_vec3_t d = ek_env_dir(((f32)x + 0.5f) / (f32)w, ((f32)y + 0.5f) / (f32)h);
      ek_vec3_t c = ek_env_sky_radiance(sky, d), sun = ek_env_sky_sun(sky, d, edge);
      f32 *o = env->level[0] + ((u64)y * w + x) * 4u, *src = env->source[0] + ((u64)y * w + x) * 4u;
      o[0] = c.x, o[1] = c.y, o[2] = c.z, o[3] = 1.0f;
      src[0] = c.x + sun.x, src[1] = c.y + sun.y, src[2] = c.z + sun.z, src[3] = 1.0f;
    }
  }
}

// Bilinear in a lat-long image: u wraps, v clamps. RGB(A) with stride channels.
static void ek_env_bilinear(const f32 *px, u32 w, u32 h, u32 stride, f32 u, f32 v, f32 out[3]) {
  f32 fx = u * (f32)w - 0.5f, fy = ek_clampf(v * (f32)h - 0.5f, 0.0f, (f32)h - 1.0f);
  f32 x0f = ek_floorf(fx), y0f = ek_floorf(fy);
  f32 tx = fx - x0f, ty = fy - y0f;
  s32 x0 = (s32)x0f, y0 = (s32)y0f;
  u32 xa = (u32)(((x0 % (s32)w) + (s32)w) % (s32)w), xb = (xa + 1u) % w;
  u32 ya = (u32)y0, yb = EK_MIN(ya + 1u, h - 1u);
  const f32 *a = px + ((u64)ya * w + xa) * stride, *b = px + ((u64)ya * w + xb) * stride;
  const f32 *c = px + ((u64)yb * w + xa) * stride, *d = px + ((u64)yb * w + xb) * stride;
  for (u32 i = 0; i < 3; i++) {
    f32 top = a[i] + (b[i] - a[i]) * tx, bottom = c[i] + (d[i] - c[i]) * tx;
    out[i] = top + (bottom - top) * ty;
  }
}

void ek_env_fill_image(ek_env_t *env, const f32 *rgb, u32 width, u32 height, u32 first, u32 last) {
  u32 w = env->width, h = env->height;
  for (u32 y = first; y < EK_MIN(last, h); y++) {
    for (u32 x = 0; x < w; x++) {
      f32 *o = env->level[0] + ((u64)y * w + x) * 4u;
      ek_env_bilinear(rgb, width, height, 3, ((f32)x + 0.5f) / (f32)w, ((f32)y + 0.5f) / (f32)h, o);
      for (u32 i = 0; i < 3; i++) o[i] = EK_MAX(o[i], 0.0f); // no negatives (or NaNs) from the file
      o[3] = 1.0f;
      EK_MEM_COPY(env->source[0] + ((u64)y * w + x) * 4u, o, 16);
    }
  }
}

void ek_env_source_mips(ek_env_t *env) {
  for (u32 k = 1; k < env->levels; k++) {
    u32 w = ek_env_level_width(env, k), h = ek_env_level_height(env, k), pw = ek_env_level_width(env, k - 1u);
    const f32 *src = env->source[k - 1u];
    for (u32 y = 0; y < h; y++) {
      for (u32 x = 0; x < w; x++) {
        f32 *o = env->source[k] + ((u64)y * w + x) * 4u;
        for (u32 i = 0; i < 4; i++) {
          const f32 *r0 = src + ((u64)(2u * y) * pw + 2u * x) * 4u, *r1 = r0 + (u64)pw * 4u;
          o[i] = 0.25f * (r0[i] + r0[4u + i] + r1[i] + r1[4u + i]);
        }
      }
    }
  }
}

// log2 to about 1e-3: the exponent's bits and a fit for the mantissa.
static f32 ek_env_log2(f32 x) {
  u32 bits;
  EK_MEM_COPY(&bits, &x, 4);
  f32 e = (f32)(s32)((bits >> 23) & 255u) - 127.0f;
  bits = (bits & 0x007FFFFFu) | 0x3F800000u;
  f32 m;
  EK_MEM_COPY(&m, &bits, 4);
  f32 t = m - 1.0f;
  return e + t * (1.4425449f + t * (-0.7181452f + t * (0.4575485f + t * (-0.2779042f + t * (0.1217970f - t * 0.0258411f)))));
}

// The i-th point of n in the Hammersley set: (i / n, radical inverse of i).
static void ek_env_hammersley(u32 i, u32 n, f32 *a, f32 *b) {
  u32 r = i;
  r = (r << 16) | (r >> 16);
  r = ((r & 0x55555555u) << 1) | ((r & 0xAAAAAAAAu) >> 1);
  r = ((r & 0x33333333u) << 2) | ((r & 0xCCCCCCCCu) >> 2);
  r = ((r & 0x0F0F0F0Fu) << 4) | ((r & 0xF0F0F0F0u) >> 4);
  r = ((r & 0x00FF00FFu) << 8) | ((r & 0xFF00FF00u) >> 8);
  *a = (f32)i / (f32)n;
  *b = (f32)r * 2.3283064e-10f;
}

// The source at a fractional mip level, in direction d.
static void ek_env_sample(const ek_env_t *env, ek_vec3_t d, f32 lod, f32 out[3]) {
  f32 u, v;
  ek_env_uv(d, &u, &v);
  lod = ek_clampf(lod, 0.0f, (f32)(env->levels - 1u));
  u32 k = (u32)lod;
  f32 t = lod - (f32)k;
  ek_env_bilinear(env->source[k], ek_env_level_width(env, k), ek_env_level_height(env, k), 4, u, v, out);
  if (t > 0.0f && k + 1u < env->levels) {
    f32 next[3];
    ek_env_bilinear(env->source[k + 1u], ek_env_level_width(env, k + 1u), ek_env_level_height(env, k + 1u), 4, u, v, next);
    for (u32 i = 0; i < 3; i++) out[i] += (next[i] - out[i]) * t;
  }
}

void ek_env_prefilter(ek_env_t *env, u32 level, u32 first, u32 last, u32 samples) {
  EK_ASSERT(level >= 1u && level < env->levels);
  u32 w = ek_env_level_width(env, level), h = ek_env_level_height(env, level);
  f32 roughness = (f32)level / (f32)(env->levels - 1u), a = roughness * roughness, a2 = a * a;
  f32 texel_angle = 4.0f * EK_PI / ((f32)env->width * (f32)env->height); // level 0's, on average
  samples = EK_MAX(samples, 1u);
  for (u32 y = first; y < EK_MIN(last, h); y++) {
    for (u32 x = 0; x < w; x++) {
      ek_vec3_t n = ek_env_dir(((f32)x + 0.5f) / (f32)w, ((f32)y + 0.5f) / (f32)h);
      ek_vec3_t up = ek_absf(n.y) < 0.999f ? (ek_vec3_t){ 0, 1, 0 } : (ek_vec3_t){ 1, 0, 0 };
      ek_vec3_t tx = ek_vec3_normalize(ek_vec3_cross(up, n)), ty = ek_vec3_cross(n, tx);
      f32 sum[3] = { 0, 0, 0 }, weight = 0.0f;
      // Each texel turns the pattern by its own angle (a hash of where it is):
      // the same pattern everywhere lines a bright spot's leftovers up into
      // rays around the poles; turned, they are fine noise.
      u32 hash = (x * 0x9E3779B1u) ^ (y * 0x85EBCA77u) ^ (level * 0xC2B2AE3Du);
      hash ^= hash >> 15;
      hash *= 0x2C1B3C6Du;
      hash ^= hash >> 12;
      f32 turn = (f32)(hash >> 8) * (1.0f / 16777216.0f);
      for (u32 s = 0; s < samples; s++) {
        f32 e1, e2;
        ek_env_hammersley(s, samples, &e1, &e2);
        // A GGX half vector about n (the view is n: split-sum's assumption).
        f32 phi = 2.0f * EK_PI * (e1 + turn);
        f32 cos_t = ek_sqrtf((1.0f - e2) / (1.0f + (a2 - 1.0f) * e2)), sin_t = ek_sqrtf(EK_MAX(1.0f - cos_t * cos_t, 0.0f));
        ek_vec3_t hv = ek_vec3_add(ek_vec3_add(ek_vec3_scale(tx, sin_t * ek_cosf(phi)), ek_vec3_scale(ty, sin_t * ek_sinf(phi))),
                                   ek_vec3_scale(n, cos_t));
        ek_vec3_t l = ek_vec3_sub(ek_vec3_scale(hv, 2.0f * cos_t), n);
        f32 nl = ek_vec3_dot(n, l);
        if (nl <= 0.0f) continue;
        // pdf = D(h) / 4 when the view is n; its share of the sphere picks the source mip.
        f32 q = cos_t * cos_t * (a2 - 1.0f) + 1.0f, dist = a2 / (EK_PI * q * q);
        f32 sample_angle = 4.0f / ((f32)samples * dist + 1e-6f);
        f32 lod = 0.5f * ek_env_log2(sample_angle / texel_angle) + 1.0f;
        f32 c[3];
        ek_env_sample(env, l, lod, c);
        for (u32 i = 0; i < 3; i++) sum[i] += c[i] * nl;
        weight += nl;
      }
      f32 *o = env->level[level] + ((u64)y * w + x) * 4u;
      for (u32 i = 0; i < 3; i++) o[i] = weight > 0.0f ? sum[i] / weight : 0.0f;
      o[3] = 1.0f;
    }
  }
}

void ek_env_sh_basis(ek_vec3_t n, f32 out[9]) {
  out[0] = 0.282095f;
  out[1] = 0.488603f * n.y;
  out[2] = 0.488603f * n.z;
  out[3] = 0.488603f * n.x;
  out[4] = 1.092548f * n.x * n.y;
  out[5] = 1.092548f * n.y * n.z;
  out[6] = 0.315392f * (3.0f * n.z * n.z - 1.0f);
  out[7] = 1.092548f * n.x * n.z;
  out[8] = 0.546274f * (n.x * n.x - n.y * n.y);
}

void ek_env_irradiance(ek_env_t *env) {
  // Projected from the first source level 32 texels high or less (smooth
  // enough for 9 terms), each texel weighted by its solid angle.
  u32 k = 0;
  while (k + 1u < env->levels && ek_env_level_height(env, k) > 32u) k++;
  u32 w = ek_env_level_width(env, k), h = ek_env_level_height(env, k);
  f64 acc[9][3] = { { 0 } };
  for (u32 y = 0; y < h; y++) {
    f32 v = ((f32)y + 0.5f) / (f32)h;
    f32 d_omega = (2.0f * EK_PI / (f32)w) * (EK_PI / (f32)h) * ek_sinf(v * EK_PI);
    for (u32 x = 0; x < w; x++) {
      const f32 *c = env->source[k] + ((u64)y * w + x) * 4u;
      f32 basis[9];
      ek_env_sh_basis(ek_env_dir(((f32)x + 0.5f) / (f32)w, v), basis);
      for (u32 i = 0; i < 9; i++) {
        for (u32 j = 0; j < 3; j++) acc[i][j] += (f64)(c[j] * basis[i] * d_omega);
      }
    }
  }
  // Convolved with the cosine lobe (Ramamoorthi and Hanrahan: pi, 2pi/3,
  // pi/4 by band), then over pi so the shader multiplies by the albedo.
  const f32 band[9] = { 1.0f, 2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f };
  for (u32 i = 0; i < 9; i++) {
    for (u32 j = 0; j < 3; j++) env->sh[i][j] = (f32)acc[i][j] * band[i];
  }
}

u16 ek_env_half(f32 v) {
  u32 bits;
  EK_MEM_COPY(&bits, &v, 4);
  u32 sign = (bits >> 16) & 0x8000u;
  bits &= 0x7FFFFFFFu;
  if (bits > 0x7F800000u) return (u16)(sign | 0x7E00u);   // NaN
  if (bits >= 0x477FF000u) return (u16)(sign | 0x7BFFu);  // past the largest half: 65504
  if (bits < 0x38800000u) {                               // subnormal or zero
    if (bits < 0x33000000u) return (u16)sign;
    // value = m * 2^(e - 150) = half * 2^-24: half = m >> (126 - e).
    u32 m = (bits & 0x007FFFFFu) | 0x00800000u, shift = 126u - (bits >> 23);
    u32 h = m >> shift, rest = m & ((1u << shift) - 1u), mid = 1u << (shift - 1u);
    if (rest > mid || (rest == mid && (h & 1u))) h++;
    return (u16)(sign | h);
  }
  u32 h = ((bits - 0x38000000u) >> 13), rest = bits & 0x1FFFu;
  if (rest > 0x1000u || (rest == 0x1000u && (h & 1u))) h++;
  return (u16)(sign | h);
}
