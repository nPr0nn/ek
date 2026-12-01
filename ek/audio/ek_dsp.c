// The kit's parts (ek_dsp.h): numbers, sources, filters, delays, the FFT.

f32 ek_note_hz(f32 note) { return 440.0f * ek_exp2f((note - 69.0f) / 12.0f); }
f32 ek_db_gain(f32 db) { return ek_exp2f(db * 0.166096405f); }
f32 ek_gain_db(f32 gain) { return gain > 1e-6f ? 6.02059991f * ek_log2f(gain) : -120.0f; }

// 1 - 2^-x: small x by its series, where the subtraction would leave few digits.
static f32 ek_dsp_fall(f32 x) {
  if (x > 0.1f) return 1.0f - ek_exp2f(-x);
  f32 y = x * 0.693147181f;
  return y * (1.0f - y * (0.5f - y * (1.0f / 6.0f - y * (1.0f / 24.0f))));
}

f32 ek_glide(f32 seconds, f32 rate) {
  f32 n = seconds * rate;
  return n > 1.0f ? ek_dsp_fall(1.44269504f / n) : 1.0f;
}

f32 ek_soft_clip(f32 x) {
  x = EK_CLAMP(x, -4.0f, 4.0f); // a rational tanh, 1 (to a part in a thousand) there
  f32 x2 = x * x, y = x * (10395.0f + x2 * (1260.0f + x2 * 21.0f)) / (10395.0f + x2 * (4725.0f + x2 * (210.0f + x2)));
  return EK_CLAMP(y, -1.0f, 1.0f);
}

// --- sources ---

// What rounds a step of 2 at phase 0 (over a sample each side).
static f32 ek_osc_blep(f32 t, f32 step) {
  if (t < step) {
    t /= step;
    return t + t - t * t - 1.0f;
  }
  if (t > 1.0f - step) {
    t = (t - 1.0f) / step;
    return t * t + t + t + 1.0f;
  }
  return 0.0f;
}

// What rounds a corner (a slope changing by 2 a sample's step) at phase 0.
static f32 ek_osc_blamp(f32 t, f32 step) {
  if (t < step) {
    t = t / step - 1.0f;
    return -1.0f / 3.0f * t * t * t;
  }
  if (t > 1.0f - step) {
    t = (t - 1.0f) / step + 1.0f;
    return 1.0f / 3.0f * t * t * t;
  }
  return 0.0f;
}

static f32 ek_osc_wrap(f32 p) { return p - ek_floorf(p); }

f32 ek_osc_next(ek_osc_t *o, ek_osc_wave_t wave, f32 step, f32 width) {
  step = EK_CLAMP(step, 0.0f, 0.49f);
  f32 p = o->phase, v;
  switch (wave) {
    case EK_OSC_SAW: v = 2.0f * p - 1.0f - ek_osc_blep(p, step); break;
    case EK_OSC_PULSE: {
      f32 w = width > 0.0f ? EK_CLAMP(width, 0.02f, 0.98f) : 0.5f;
      v = (p < w ? 1.0f : -1.0f) + ek_osc_blep(p, step) - ek_osc_blep(ek_osc_wrap(p - w), step);
      v -= 2.0f * w - 1.0f; // no DC
      break;
    }
    case EK_OSC_TRIANGLE: {
      v = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
      v += 4.0f * step * (ek_osc_blamp(p, step) - ek_osc_blamp(ek_osc_wrap(p + 0.5f), step));
      break;
    }
    case EK_OSC_SINE:
    case EK_OSC_WAVES:
    default: v = ek_sinf(p * (2.0f * EK_PI)); break;
  }
  p += step;
  o->phase = p >= 1.0f ? p - 1.0f : p;
  return v;
}

f32 ek_noise_white(ek_noise_t *n) {
  u32 x = n->state ? n->state : 0x9E3779B9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  n->state = x;
  return (f32)(s32)x * (1.0f / 2147483648.0f);
}

// Paul Kellet's filter: white noise through seven leaky sums, 3 dB an octave to 0.05 dB.
f32 ek_noise_pink(ek_noise_t *n) {
  f32 w = ek_noise_white(n), *b = n->pink;
  b[0] = 0.99886f * b[0] + w * 0.0555179f;
  b[1] = 0.99332f * b[1] + w * 0.0750759f;
  b[2] = 0.96900f * b[2] + w * 0.1538520f;
  b[3] = 0.86650f * b[3] + w * 0.3104856f;
  b[4] = 0.55000f * b[4] + w * 0.5329522f;
  b[5] = -0.7616f * b[5] - w * 0.0168980f;
  f32 v = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362f;
  b[6] = w * 0.115926f;
  return v * 0.11f;
}

// The attack aims past 1 so it arrives; decay and release reach a thousandth of the way in their time.
#define EK_ADSR_OVER 1.2f

void ek_adsr_set(ek_adsr_t *a, const ek_adsr_params_t *p, f32 rate) {
  a->k[0] = p->attack * rate > 1.0f ? ek_dsp_fall(2.58496250f / (p->attack * rate)) : 1.0f; // log2(1.2 / 0.2)
  a->k[1] = p->decay * rate > 1.0f ? ek_dsp_fall(9.96578428f / (p->decay * rate)) : 1.0f;
  a->k[2] = p->release * rate > 1.0f ? ek_dsp_fall(9.96578428f / (p->release * rate)) : 1.0f;
  a->sustain = EK_CLAMP(p->sustain, 0.0f, 1.0f);
}

void ek_adsr_gate(ek_adsr_t *a, bool open) {
  if (open) a->stage = 1;
  else if (a->stage) a->stage = 3;
}

f32 ek_adsr_next(ek_adsr_t *a) {
  switch (a->stage) {
    case 1:
      a->level += (EK_ADSR_OVER - a->level) * a->k[0];
      if (a->k[0] >= 1.0f || a->level >= 1.0f) {
        a->level = 1.0f;
        a->stage = 2;
      }
      break;
    case 2:
      ek_glide_next(&a->level, a->sustain, a->k[1]);
      if (a->sustain <= 0.0f && a->level < 1e-4f) { // a pluck: over, let go or not
        a->level = 0.0f;
        a->stage = 0;
      }
      break;
    case 3:
      a->level -= a->level * a->k[2];
      if (a->level < 1e-4f) {
        a->level = 0.0f;
        a->stage = 0;
      }
      break;
    default: a->level = 0.0f; break;
  }
  return a->level;
}

// --- filters ---

void ek_biquad_set(ek_biquad_t *f, ek_pass_t kind, f32 hz, f32 q, f32 gain_db, f32 rate) {
  f32 w = 2.0f * EK_PI * EK_CLAMP(hz, 10.0f, rate * 0.49f) / rate, s = ek_sinf(w), c = ek_cosf(w);
  f32 alpha = s / (2.0f * (q > 0.0f ? q : 0.70710678f)), g = ek_exp2f(gain_db * 0.0830482024f); // half the dB
  f32 b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a0 = 1.0f + alpha, a1 = -2.0f * c, a2 = 1.0f - alpha, r = 2.0f * ek_sqrtf(g) * alpha;
  switch (kind) {
    case EK_PASS_LOW: b1 = 1.0f - c; b0 = b2 = b1 * 0.5f; break;
    case EK_PASS_HIGH: b1 = -(1.0f + c); b0 = b2 = -b1 * 0.5f; break;
    case EK_PASS_BAND: b0 = alpha; b2 = -alpha; break;
    case EK_PASS_NOTCH: b1 = -2.0f * c; b2 = 1.0f; break;
    case EK_PASS_PEAK:
      b0 = 1.0f + alpha * g;
      b1 = -2.0f * c;
      b2 = 1.0f - alpha * g;
      a0 = 1.0f + alpha / g;
      a2 = 1.0f - alpha / g;
      break;
    case EK_PASS_LOW_SHELF:
      b0 = g * (g + 1.0f - (g - 1.0f) * c + r);
      b1 = 2.0f * g * (g - 1.0f - (g + 1.0f) * c);
      b2 = g * (g + 1.0f - (g - 1.0f) * c - r);
      a0 = g + 1.0f + (g - 1.0f) * c + r;
      a1 = -2.0f * (g - 1.0f + (g + 1.0f) * c);
      a2 = g + 1.0f + (g - 1.0f) * c - r;
      break;
    case EK_PASS_HIGH_SHELF:
      b0 = g * (g + 1.0f + (g - 1.0f) * c + r);
      b1 = -2.0f * g * (g - 1.0f + (g + 1.0f) * c);
      b2 = g * (g + 1.0f + (g - 1.0f) * c - r);
      a0 = g + 1.0f - (g - 1.0f) * c + r;
      a1 = 2.0f * (g - 1.0f - (g + 1.0f) * c);
      a2 = g + 1.0f - (g - 1.0f) * c - r;
      break;
  }
  f->b0 = b0 / a0;
  f->b1 = b1 / a0;
  f->b2 = b2 / a0;
  f->a1 = a1 / a0;
  f->a2 = a2 / a0;
}

f32 ek_biquad_next(ek_biquad_t *f, u32 channel, f32 x) {
  f32 *z = f->z[channel & 1u], y = f->b0 * x + z[0];
  z[0] = f->b1 * x - f->a1 * y + z[1];
  z[1] = f->b2 * x - f->a2 * y;
  if (ek_absf(z[0]) < 1e-15f) z[0] = 0.0f;
  if (ek_absf(z[1]) < 1e-15f) z[1] = 0.0f;
  return y;
}

void ek_biquad_process(ek_biquad_t *f, f32 *frames, u32 count) {
  for (u32 i = 0; i < count * 2u; i++) frames[i] = ek_biquad_next(f, i, frames[i]);
}

f32 ek_biquad_gain(const ek_biquad_t *f, f32 hz, f32 rate) {
  f32 w = 2.0f * EK_PI * hz / rate, c = ek_cosf(w), s = ek_sinf(w), c2 = ek_cosf(2.0f * w), s2 = ek_sinf(2.0f * w);
  f32 nr = f->b0 + f->b1 * c + f->b2 * c2, ni = f->b1 * s + f->b2 * s2, dr = 1.0f + f->a1 * c + f->a2 * c2, di = f->a1 * s + f->a2 * s2;
  return ek_sqrtf((nr * nr + ni * ni) / EK_MAX(dr * dr + di * di, 1e-20f));
}

ek_svf_set_t ek_svf_make(f32 hz, f32 resonance, f32 rate) {
  f32 g = ek_tanf(EK_PI * EK_CLAMP(hz, 10.0f, rate * 0.47f) / rate);
  f32 k = 2.0f - 1.96f * EK_CLAMP(resonance, 0.0f, 1.0f);
  return (ek_svf_set_t){ g, k, 1.0f / (1.0f + g * (g + k)) };
}

f32 ek_svf_next(ek_svf_t *f, ek_svf_set_t s, ek_pass_t kind, f32 x) {
  f32 v3 = x - f->b, v1 = s.a1 * (f->a + s.g * v3), v2 = f->b + s.g * v1;
  f->a = 2.0f * v1 - f->a;
  f->b = 2.0f * v2 - f->b;
  if (ek_absf(f->a) < 1e-15f) f->a = 0.0f;
  if (ek_absf(f->b) < 1e-15f) f->b = 0.0f;
  switch (kind) {
    case EK_PASS_HIGH: return x - s.k * v1 - v2;
    case EK_PASS_BAND: return s.k * v1;
    case EK_PASS_NOTCH: return x - s.k * v1;
    case EK_PASS_LOW:
    case EK_PASS_PEAK:
    case EK_PASS_LOW_SHELF:
    case EK_PASS_HIGH_SHELF:
    default: return v2;
  }
}

void ek_delay_line_init(ek_delay_line_t *d, ek_arena_t *arena, u32 frames) {
  u32 n = 16;
  while (n < frames + 2u) n *= 2u;
  *d = (ek_delay_line_t){ .data = EK_PUSH_ARRAY(arena, f32, n), .mask = n - 1u };
}

// --- the FFT: radix 2, in place ---

void ek_fft(f32 *v, u32 n) {
  EK_ASSERT(n && !(n & (n - 1u)));
  for (u32 i = 1, j = 0; i < n; i++) {
    u32 bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i >= j) continue;
    f32 re = v[i * 2u], im = v[i * 2u + 1u];
    v[i * 2u] = v[j * 2u];
    v[i * 2u + 1u] = v[j * 2u + 1u];
    v[j * 2u] = re;
    v[j * 2u + 1u] = im;
  }
  for (u32 len = 2; len <= n; len *= 2u) {
    for (u32 k = 0; k < len / 2u; k++) {
      f32 a = -2.0f * EK_PI * (f32)k / (f32)len, c = ek_cosf(a), s = ek_sinf(a);
      for (u32 i = k; i < n; i += len) {
        f32 *p = v + i * 2u, *q = p + len;
        f32 re = q[0] * c - q[1] * s, im = q[0] * s + q[1] * c;
        q[0] = p[0] - re;
        q[1] = p[1] - im;
        p[0] += re;
        p[1] += im;
      }
    }
  }
}

void ek_spectrum(const f32 *samples, u32 count, f32 *scratch, f32 *out) {
  for (u32 i = 0; i < count; i++) {
    f32 w = 0.5f - 0.5f * ek_cosf(2.0f * EK_PI * (f32)i / (f32)count);
    scratch[i * 2u] = samples[i] * w;
    scratch[i * 2u + 1u] = 0.0f;
  }
  ek_fft(scratch, count);
  for (u32 i = 0; i < count / 2u; i++) {
    f32 re = scratch[i * 2u], im = scratch[i * 2u + 1u];
    out[i] = ek_sqrtf(re * re + im * im) * 4.0f / (f32)count;
  }
}
