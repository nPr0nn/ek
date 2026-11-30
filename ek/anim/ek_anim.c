// Easing curves, tweens and timelines (ek_anim.h). Pure. Unity fragment.
// The curves are the usual ones (Penner's, as easings.net lists them) and
// manim's smooth.

static f32 ek_anim_exp(f32 x) {
  return ek_exp2f(x * 1.44269504f); // e^x
}

// manim's smooth: a logistic curve of steepness 10, stretched to meet 0 and 1.
static f32 ek_anim_smooth(f32 t) {
  const f32 k = 10.0f;
  f32 lo = 1.0f / (1.0f + ek_anim_exp(k * 0.5f)); // the logistic at t = 0
  f32 s = 1.0f / (1.0f + ek_anim_exp(-k * (t - 0.5f)));
  return ek_clampf((s - lo) / (1.0f - 2.0f * lo), 0.0f, 1.0f);
}

static f32 ek_anim_bounce(f32 t) {
  const f32 n = 7.5625f, d = 2.75f;
  if (t < 1.0f / d) return n * t * t;
  if (t < 2.0f / d) {
    t -= 1.5f / d;
    return n * t * t + 0.75f;
  }
  if (t < 2.5f / d) {
    t -= 2.25f / d;
    return n * t * t + 0.9375f;
  }
  t -= 2.625f / d;
  return n * t * t + 0.984375f;
}

f32 ek_ease(ek_ease_t ease, f32 t) {
  t = ek_clampf(t, 0.0f, 1.0f);
  f32 u = 1.0f - t, h = t < 0.5f ? 2.0f * t : 2.0f - 2.0f * t; // u: what's left; h: up then down
  const f32 c1 = 1.70158f, c2 = c1 * 1.525f, c3 = c1 + 1.0f;
  switch (ease) {
    case EK_EASE_LINEAR: return t;
    case EK_EASE_SMOOTH: return ek_anim_smooth(t);
    case EK_EASE_IN_QUAD: return t * t;
    case EK_EASE_OUT_QUAD: return 1.0f - u * u;
    case EK_EASE_IN_OUT_QUAD: return t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * u * u;
    case EK_EASE_IN_CUBIC: return t * t * t;
    case EK_EASE_OUT_CUBIC: return 1.0f - u * u * u;
    case EK_EASE_IN_OUT_CUBIC: return t < 0.5f ? 4.0f * t * t * t : 1.0f - 4.0f * u * u * u;
    case EK_EASE_IN_QUART: return t * t * t * t;
    case EK_EASE_OUT_QUART: return 1.0f - u * u * u * u;
    case EK_EASE_IN_OUT_QUART: return t < 0.5f ? 8.0f * t * t * t * t : 1.0f - 8.0f * u * u * u * u;
    case EK_EASE_IN_SINE: return 1.0f - ek_cosf(t * EK_PI * 0.5f);
    case EK_EASE_OUT_SINE: return ek_sinf(t * EK_PI * 0.5f);
    case EK_EASE_IN_OUT_SINE: return 0.5f - 0.5f * ek_cosf(t * EK_PI);
    case EK_EASE_IN_EXPO: return t <= 0.0f ? 0.0f : ek_exp2f(10.0f * t - 10.0f);
    case EK_EASE_OUT_EXPO: return t >= 1.0f ? 1.0f : 1.0f - ek_exp2f(-10.0f * t);
    case EK_EASE_IN_OUT_EXPO:
      if (t <= 0.0f || t >= 1.0f) return t;
      return t < 0.5f ? 0.5f * ek_exp2f(20.0f * t - 10.0f) : 1.0f - 0.5f * ek_exp2f(-20.0f * t + 10.0f);
    case EK_EASE_IN_BACK: return c3 * t * t * t - c1 * t * t;
    case EK_EASE_OUT_BACK: return 1.0f + c3 * (t - 1.0f) * (t - 1.0f) * (t - 1.0f) + c1 * (t - 1.0f) * (t - 1.0f);
    case EK_EASE_IN_OUT_BACK:
      return t < 0.5f ? (2.0f * t) * (2.0f * t) * ((c2 + 1.0f) * 2.0f * t - c2) * 0.5f
                      : ((2.0f * t - 2.0f) * (2.0f * t - 2.0f) * ((c2 + 1.0f) * (t * 2.0f - 2.0f) + c2) + 2.0f) * 0.5f;
    case EK_EASE_OUT_ELASTIC:
      if (t <= 0.0f || t >= 1.0f) return t;
      return ek_exp2f(-10.0f * t) * ek_sinf((t * 10.0f - 0.75f) * (2.0f * EK_PI / 3.0f)) + 1.0f;
    case EK_EASE_OUT_BOUNCE: return ek_anim_bounce(t);
    case EK_EASE_THERE_AND_BACK: return ek_anim_smooth(h);
    case EK_EASE_COUNT: break;
  }
  return t;
}

const char *ek_ease_name(ek_ease_t ease) {
  const char *const names[EK_EASE_COUNT] = {
    "linear", "smooth", "in_quad", "out_quad", "in_out_quad", "in_cubic", "out_cubic", "in_out_cubic",
    "in_quart", "out_quart", "in_out_quart", "in_sine", "out_sine", "in_out_sine", "in_expo", "out_expo",
    "in_out_expo", "in_back", "out_back", "in_out_back", "out_elastic", "out_bounce", "there_and_back",
  };
  return (u32)ease < EK_EASE_COUNT ? names[ease] : "?";
}

static f32 ek_anim_to_linear(u8 c) {
  f32 s = (f32)c / 255.0f;
  return s <= 0.04045f ? s / 12.92f : ek_powf((s + 0.055f) / 1.055f, 2.4f);
}

static u8 ek_anim_to_srgb(f32 l) {
  l = ek_clampf(l, 0.0f, 1.0f);
  f32 s = l <= 0.0031308f ? l * 12.92f : 1.055f * ek_powf(l, 1.0f / 2.4f) - 0.055f;
  return (u8)(s * 255.0f + 0.5f);
}

ek_color_t ek_tween_color(ek_color_t a, ek_color_t b, f32 t) {
  if (t <= 0.0f) return a;
  if (t >= 1.0f) return b;
  return (ek_color_t){
    ek_anim_to_srgb(ek_tween(ek_anim_to_linear(a.r), ek_anim_to_linear(b.r), t)),
    ek_anim_to_srgb(ek_tween(ek_anim_to_linear(a.g), ek_anim_to_linear(b.g), t)),
    ek_anim_to_srgb(ek_tween(ek_anim_to_linear(a.b), ek_anim_to_linear(b.b), t)),
    (u8)(ek_tween((f32)a.a, (f32)b.a, t) + 0.5f),
  };
}

// On the circle through a and b whose arc between them turns `degrees`: the
// centre sits off the chord's middle, along its normal, by half the chord
// over tan(half the angle).
ek_vec2_t ek_tween_arc(ek_vec2_t a, ek_vec2_t b, f32 t, f32 degrees) {
  f32 theta = degrees * (EK_PI / 180.0f);
  ek_vec2_t d = { b.x - a.x, b.y - a.y };
  f32 len = ek_sqrtf(d.x * d.x + d.y * d.y);
  if (ek_absf(theta) < 1e-4f || len < 1e-9f) return ek_tween2(a, b, t);
  f32 half = theta * 0.5f;
  f32 sh = ek_sinf(half);
  if (ek_absf(sh) < 1e-5f) return ek_tween2(a, b, t);
  f32 off = 0.5f * len * ek_cosf(half) / sh;
  ek_vec2_t n = { -d.y / len, d.x / len };
  ek_vec2_t c = { (a.x + b.x) * 0.5f + n.x * off, (a.y + b.y) * 0.5f + n.y * off };
  f32 ang = theta * t, cs = ek_cosf(ang), sn = ek_sinf(ang);
  ek_vec2_t r = { a.x - c.x, a.y - c.y };
  return (ek_vec2_t){ c.x + r.x * cs - r.y * sn, c.y + r.x * sn + r.y * cs };
}

// ---------------------------------------------------------------------------
// Timelines

ek_timeline_t ek_timeline(f32 time) {
  return (ek_timeline_t){ .time = time };
}

static f32 ek_timeline_progress(f32 time, f32 start, f32 duration, ek_ease_t ease) {
  if (duration <= 0.0f) return time >= start ? ek_ease(ease, 1.0f) : ek_ease(ease, 0.0f);
  return ek_ease(ease, (time - start) / duration);
}

// Where a step starts, and the cursor moved past one of duration.
static f32 ek_timeline_step(ek_timeline_t *tl, f32 duration) {
  f32 start = tl->together ? tl->group : tl->at;
  duration = EK_MAX(duration, 0.0f);
  if (tl->together) tl->group_end = EK_MAX(tl->group_end, start + duration);
  else tl->at = start + duration;
  return start;
}

f32 ek_timeline_play(ek_timeline_t *tl, f32 duration, ek_ease_t ease) {
  f32 start = ek_timeline_step(tl, duration);
  return ek_timeline_progress(tl->time, start, duration, ease);
}

void ek_timeline_wait(ek_timeline_t *tl, f32 seconds) {
  ek_timeline_step(tl, seconds);
}

void ek_timeline_together(ek_timeline_t *tl) {
  if (tl->together) ek_timeline_then(tl);
  tl->together = true;
  tl->group = tl->group_end = tl->at;
}

void ek_timeline_then(ek_timeline_t *tl) {
  if (!tl->together) return;
  tl->together = false;
  tl->at = EK_MAX(tl->at, tl->group_end);
}

f32 ek_timeline_lagged(const ek_timeline_t *tl, f32 each, f32 lag, u32 index, u32 count, ek_ease_t ease) {
  f32 base = tl->together ? tl->group : tl->at;
  f32 start = base + (f32)EK_MIN(index, count ? count - 1u : 0u) * lag * each;
  return ek_timeline_progress(tl->time, start, each, ease);
}

void ek_timeline_lag_end(ek_timeline_t *tl, f32 each, f32 lag, u32 count) {
  ek_timeline_step(tl, each * (1.0f + lag * (f32)(count ? count - 1u : 0u)));
}

f32 ek_timeline_end(const ek_timeline_t *tl) {
  return tl->together ? EK_MAX(tl->at, tl->group_end) : tl->at;
}
