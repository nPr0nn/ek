// Effect chains for buses (ek_dsp.h). Parameters travel in a triple buffer:
// lane 0 fills its copy and swaps it with the one in the middle, the audio
// thread swaps the middle for its own when it is new; neither ever waits.
// Values then glide, worked out every EK_FX_STEP frames.

#define EK_FX_STEP 32u
#define EK_FX_FRESH 4u // in the middle's index: not taken yet

typedef struct { ek_fx_params_t p[EK_FX_MAX]; } ek_fx_set_t;

typedef struct {
  ek_biquad_t eq[3];
  f32 tone[2];
  ek_delay_line_t line[2];
  f32 damp[2], phase;
  // Reverb: diffusers, eight lines in a loop.
  ek_delay_line_t pre, spread[4], loop[8];
  f32 low[8];
  f32 level; // compressor: the detector, dB
} ek_fx_state_t;

struct ek_fx {
  u32 count;
  f32 rate;
  ek_fx_params_t set[EK_FX_MAX]; // lane 0's: what was set last
  ek_fx_set_t shared[3];
  sp_atomic_u32_t middle;
  u32 mine, theirs;              // lane 0's copy, the audio thread's
  f32 value[EK_FX_MAX][8];       // the audio thread's: gliding values (7: the mix)
  bool started;
  ek_fx_state_t state[EK_FX_MAX];
};

static const u16 ek_fx_loop_frames[8] = { 1031, 1327, 1523, 1759, 1993, 2267, 2521, 2833 }; // at 48 kHz; primes
static const u16 ek_fx_spread_frames[4] = { 113, 162, 241, 399 };

// A set's values in a row, defaults filled in, so they glide alike.
static void ek_fx_values(const ek_fx_params_t *p, f32 *v) {
  for (u32 i = 0; i < 8u; i++) v[i] = 0.0f;
  f32 mix = 1.0f;
  switch (p->kind) {
    case EK_FX_FILTER:
      v[0] = p->filter.hz > 0.0f ? p->filter.hz : 1000.0f;
      v[1] = p->filter.q > 0.0f ? p->filter.q : 0.70710678f;
      v[2] = p->filter.gain_db;
      break;
    case EK_FX_EQ:
      v[0] = p->eq.low_db;
      v[1] = p->eq.mid_db;
      v[2] = p->eq.high_db;
      v[3] = p->eq.low_hz > 0.0f ? p->eq.low_hz : 200.0f;
      v[4] = p->eq.mid_hz > 0.0f ? p->eq.mid_hz : 1000.0f;
      v[5] = p->eq.high_hz > 0.0f ? p->eq.high_hz : 5000.0f;
      break;
    case EK_FX_DRIVE:
      v[0] = p->drive.gain_db != 0.0f ? p->drive.gain_db : 12.0f;
      v[1] = p->drive.tone_hz > 0.0f ? p->drive.tone_hz : 12000.0f;
      break;
    case EK_FX_CHORUS:
      v[0] = p->chorus.hz > 0.0f ? p->chorus.hz : 0.8f;
      v[1] = p->chorus.depth > 0.0f ? p->chorus.depth : 0.003f;
      v[2] = p->chorus.seconds > 0.0f ? p->chorus.seconds : 0.015f;
      v[3] = EK_CLAMP(p->chorus.feedback, -0.95f, 0.95f);
      mix = 0.5f;
      break;
    case EK_FX_DELAY:
      v[0] = EK_CLAMP(p->delay.seconds > 0.0f ? p->delay.seconds : 0.35f, 0.001f, 2.0f);
      v[1] = EK_CLAMP(p->delay.feedback > 0.0f ? p->delay.feedback : 0.4f, 0.0f, 0.98f);
      v[2] = EK_CLAMP(p->delay.damp > 0.0f ? p->delay.damp : 0.3f, 0.0f, 0.99f);
      v[3] = p->delay.ping_pong ? 1.0f : 0.0f;
      mix = 0.3f;
      break;
    case EK_FX_REVERB:
      v[0] = EK_CLAMP(p->reverb.seconds > 0.0f ? p->reverb.seconds : 2.0f, 0.1f, 60.0f);
      v[1] = EK_CLAMP(p->reverb.size > 0.0f ? p->reverb.size : 1.0f, 0.2f, 2.0f);
      v[2] = EK_CLAMP(p->reverb.damp > 0.0f ? p->reverb.damp : 0.4f, 0.0f, 0.98f);
      v[3] = EK_CLAMP(p->reverb.predelay > 0.0f ? p->reverb.predelay : 0.02f, 0.0f, 0.25f);
      v[4] = EK_CLAMP(p->reverb.width > 0.0f ? p->reverb.width : 1.0f, 0.0f, 1.0f);
      mix = 0.3f;
      break;
    case EK_FX_COMPRESSOR:
      v[0] = p->compressor.threshold_db != 0.0f ? p->compressor.threshold_db : -18.0f;
      v[1] = p->compressor.ratio > 0.0f ? EK_MAX(p->compressor.ratio, 1.0f) : 4.0f;
      v[2] = p->compressor.attack > 0.0f ? p->compressor.attack : 0.005f;
      v[3] = p->compressor.release > 0.0f ? p->compressor.release : 0.12f;
      v[4] = p->compressor.makeup_db;
      break;
    case EK_FX_NONE:
    default: break;
  }
  v[7] = p->off ? 0.0f : p->mix > 0.0f ? EK_MIN(p->mix, 1.0f) : mix;
}

ek_fx_t *ek_fx_create(ek_arena_t *arena, const ek_fx_params_t *params, u32 count, u32 rate) {
  ek_fx_t *fx = EK_PUSH(arena, ek_fx_t);
  if (!fx || !rate) return NULL;
  fx->count = EK_MIN(count, EK_FX_MAX);
  fx->rate = (f32)rate;
  f32 scale = (f32)rate / 48000.0f;
  for (u32 i = 0; i < fx->count; i++) {
    fx->set[i] = params[i];
    ek_fx_state_t *s = &fx->state[i];
    if (params[i].kind == EK_FX_CHORUS || params[i].kind == EK_FX_DELAY) {
      for (u32 c = 0; c < 2u; c++) ek_delay_line_init(&s->line[c], arena, params[i].kind == EK_FX_DELAY ? rate * 2u + 16u : rate / 4u);
    }
    if (params[i].kind == EK_FX_REVERB) {
      ek_delay_line_init(&s->pre, arena, rate / 4u + 16u);
      for (u32 k = 0; k < 4u; k++) ek_delay_line_init(&s->spread[k], arena, (u32)((f32)ek_fx_spread_frames[k] * scale) + 16u);
      for (u32 k = 0; k < 8u; k++) ek_delay_line_init(&s->loop[k], arena, (u32)((f32)ek_fx_loop_frames[k] * scale * 2.0f) + 64u);
    }
  }
  for (u32 k = 0; k < 3u; k++) EK_MEM_COPY(fx->shared[k].p, fx->set, sizeof(fx->set));
  fx->mine = 0;
  sp_atomic_u32_store(&fx->middle, 1u, SP_ATOMIC_RELAXED);
  fx->theirs = 2;
  return fx;
}

void ek_fx_set(ek_fx_t *fx, u32 index, const ek_fx_params_t *params) {
  if (index >= fx->count) return;
  ek_fx_kind_t kind = fx->set[index].kind;
  fx->set[index] = *params;
  fx->set[index].kind = kind;
  EK_MEM_COPY(fx->shared[fx->mine].p, fx->set, sizeof(fx->set));
  fx->mine = sp_atomic_u32_exchange(&fx->middle, fx->mine | EK_FX_FRESH, SP_ATOMIC_ACQ_REL) & 3u;
}

void ek_fx_get(const ek_fx_t *fx, u32 index, ek_fx_params_t *params) {
  *params = index < fx->count ? fx->set[index] : (ek_fx_params_t){0};
}

static void ek_fx_reverb(ek_fx_state_t *s, const f32 *v, f32 rate, f32 *frames, u32 count, f32 mix) {
  f32 scale = rate / 48000.0f, back[8], keep[8];
  for (u32 k = 0; k < 8u; k++) {
    back[k] = (f32)ek_fx_loop_frames[k] * scale * v[1];
    keep[k] = ek_exp2f(-9.96578428f * back[k] / (v[0] * rate)); // -60 dB in v[0] seconds
  }
  f32 damp = v[2] * 0.9f, pre = v[3] * rate, wide = v[4];
  for (u32 i = 0; i < count; i++) {
    f32 *f = frames + i * 2u;
    ek_delay_line_write(&s->pre, (f[0] + f[1]) * 0.5f);
    f32 x = ek_delay_line_read(&s->pre, pre);
    for (u32 k = 0; k < 4u; k++) { // all-passes smear it
      f32 d = ek_delay_line_read(&s->spread[k], (f32)ek_fx_spread_frames[k] * scale), g = k < 2u ? 0.75f : 0.625f, y = x - g * d;
      ek_delay_line_write(&s->spread[k], y);
      x = d + g * y;
    }
    // Two of the lines' lengths wander a little, so the tail doesn't ring.
    s->phase += 0.7f / rate;
    if (s->phase >= 1.0f) s->phase -= 1.0f;
    f32 wander = 6.0f * scale * (1.0f + (s->phase < 0.5f ? 4.0f * s->phase - 1.0f : 3.0f - 4.0f * s->phase)); // 0..12 frames
    f32 a[8];
    for (u32 k = 0; k < 8u; k++) {
      f32 d = ek_delay_line_read(&s->loop[k], back[k] - 1.0f + (k == 2u ? wander : k == 5u ? 12.0f * scale - wander : 0.0f));
      s->low[k] = d + (s->low[k] - d) * damp;
      if (ek_absf(s->low[k]) < 1e-15f) s->low[k] = 0.0f;
      a[k] = s->low[k] * keep[k];
    }
    f32 l = a[0] - a[2] + a[4] - a[6], r = a[1] - a[3] + a[5] - a[7];
    // A Hadamard matrix: every line feeds every line, nothing gained or lost.
    for (u32 h = 1; h < 8u; h *= 2u) {
      for (u32 k = 0; k < 8u; k++) {
        if (k & h) continue;
        f32 p = a[k], q = a[k + h];
        a[k] = p + q;
        a[k + h] = p - q;
      }
    }
    for (u32 k = 0; k < 8u; k++) ek_delay_line_write(&s->loop[k], a[k] * 0.353553391f + (k & 1u ? -x : x));
    f32 mid = (l + r) * 0.5f, side = (l - r) * 0.5f * wide;
    f[0] += (0.4f * (mid + side) - f[0]) * mix;
    f[1] += (0.4f * (mid - side) - f[1]) * mix;
  }
}

static void ek_fx_step(ek_fx_t *fx, u32 index, const ek_fx_params_t *p, f32 *frames, u32 count) {
  ek_fx_state_t *s = &fx->state[index];
  const f32 *v = fx->value[index];
  f32 mix = v[7], rate = fx->rate;
  if (mix < 1e-4f && p->off) return;
  switch (p->kind) {
    case EK_FX_FILTER:
    case EK_FX_EQ: {
      u32 n = p->kind == EK_FX_EQ ? 3u : 1u;
      if (n == 1u) {
        ek_biquad_set(&s->eq[0], p->filter.kind, v[0], v[1], v[2], rate);
      } else {
        ek_biquad_set(&s->eq[0], EK_PASS_LOW_SHELF, v[3], 0.0f, v[0], rate);
        ek_biquad_set(&s->eq[1], EK_PASS_PEAK, v[4], 0.8f, v[1], rate);
        ek_biquad_set(&s->eq[2], EK_PASS_HIGH_SHELF, v[5], 0.0f, v[2], rate);
      }
      for (u32 i = 0; i < count * 2u; i++) {
        f32 y = frames[i];
        for (u32 k = 0; k < n; k++) y = ek_biquad_next(&s->eq[k], i, y);
        frames[i] += (y - frames[i]) * mix;
      }
      break;
    }
    case EK_FX_DRIVE: {
      f32 gain = ek_db_gain(v[0]), k = 1.0f - ek_exp2f(-9.06472028f * EK_MIN(v[1], rate * 0.45f) / rate); // 2 pi log2(e)
      f32 level = 1.0f / ek_sqrtf(EK_MAX(gain, 1.0f)); // about as loud as before
      for (u32 i = 0; i < count * 2u; i++) {
        ek_glide_next(&s->tone[i & 1u], ek_soft_clip(frames[i] * gain) * level, k);
        frames[i] += (s->tone[i & 1u] - frames[i]) * mix;
      }
      break;
    }
    case EK_FX_CHORUS: {
      for (u32 i = 0; i < count; i++) {
        s->phase += v[0] / rate;
        if (s->phase >= 1.0f) s->phase -= 1.0f;
        for (u32 c = 0; c < 2u; c++) {
          f32 swing = ek_sinf((s->phase + (c ? 0.25f : 0.0f)) * 2.0f * EK_PI);
          f32 back = EK_CLAMP((v[2] + v[1] * swing) * rate, 1.0f, (f32)s->line[c].mask - 2.0f);
          f32 wet = ek_delay_line_read(&s->line[c], back), x = frames[i * 2u + c];
          ek_delay_line_write(&s->line[c], x + wet * v[3]);
          frames[i * 2u + c] = x + (wet - x) * mix;
        }
      }
      break;
    }
    case EK_FX_DELAY: {
      f32 back = EK_CLAMP(v[0] * rate - 1.0f, 0.0f, (f32)s->line[0].mask - 2.0f);
      for (u32 i = 0; i < count; i++) {
        f32 *f = frames + i * 2u, wet[2];
        for (u32 c = 0; c < 2u; c++) {
          f32 d = ek_delay_line_read(&s->line[c], back);
          s->damp[c] = d + (s->damp[c] - d) * v[2];
          if (ek_absf(s->damp[c]) < 1e-15f) s->damp[c] = 0.0f;
          wet[c] = s->damp[c];
        }
        f32 mono = (f[0] + f[1]) * 0.5f, p1 = v[3]; // ping-pong: in on the left, across on every pass
        ek_delay_line_write(&s->line[0], f[0] + (mono - f[0]) * p1 + (wet[0] + (wet[1] - wet[0]) * p1) * v[1]);
        ek_delay_line_write(&s->line[1], f[1] * (1.0f - p1) + (wet[1] + (wet[0] - wet[1]) * p1) * v[1]);
        f[0] += wet[0] * mix;
        f[1] += wet[1] * mix;
      }
      break;
    }
    case EK_FX_REVERB: ek_fx_reverb(s, v, rate, frames, count, mix); break;
    case EK_FX_COMPRESSOR: {
      f32 up = ek_glide(v[2], rate), down = ek_glide(v[3], rate), knee = 6.0f;
      for (u32 i = 0; i < count; i++) {
        f32 *f = frames + i * 2u, peak = EK_MAX(ek_absf(f[0]), ek_absf(f[1]));
        f32 over = ek_gain_db(peak) - v[0], cut = 0.0f;
        if (over > knee * 0.5f) cut = over * (1.0f - 1.0f / v[1]);
        else if (over > -knee * 0.5f) cut = (over + knee * 0.5f) * (over + knee * 0.5f) / (2.0f * knee) * (1.0f - 1.0f / v[1]);
        ek_glide_next(&s->level, cut, cut > s->level ? up : down);
        f32 gain = ek_db_gain(v[4] - s->level);
        f[0] += f[0] * (gain - 1.0f) * mix;
        f[1] += f[1] * (gain - 1.0f) * mix;
      }
      break;
    }
    case EK_FX_NONE:
    default: break;
  }
}

void ek_fx_process(void *user, f32 *frames, u32 count, u32 rate) {
  ek_fx_t *fx = user;
  (void)rate; // the chain was made for it
  if (sp_atomic_u32_load(&fx->middle, SP_ATOMIC_RELAXED) & EK_FX_FRESH) {
    fx->theirs = sp_atomic_u32_exchange(&fx->middle, fx->theirs, SP_ATOMIC_ACQ_REL) & 3u;
  }
  const ek_fx_params_t *p = fx->shared[fx->theirs].p;
  f32 k = ek_glide(0.02f, fx->rate / (f32)EK_FX_STEP);
  for (u32 at = 0; at < count; at += EK_FX_STEP) {
    u32 n = EK_MIN(EK_FX_STEP, count - at);
    for (u32 i = 0; i < fx->count; i++) {
      f32 want[8];
      ek_fx_values(&p[i], want);
      for (u32 j = 0; j < 8u; j++) {
        if (!fx->started) fx->value[i][j] = want[j];
        else ek_glide_next(&fx->value[i][j], want[j], k);
      }
      ek_fx_step(fx, i, &p[i], frames + at * 2u, n);
    }
    fx->started = true;
  }
}
