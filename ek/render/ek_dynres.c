// Dynamic resolution (ek_dynres.h).

f32 ek_dynres_update(ek_dynres_t *d, f32 gpu_ms, f32 budget_ms, f32 dt, f32 min_scale, f32 max_scale) {
  if (max_scale < min_scale) max_scale = min_scale;
  if (d->scale <= 0.0f) {
    d->scale = max_scale;
    d->settle = 1.0f; // the first frames bake, compile and upload: their GPU times say nothing
  }
  d->scale = ek_clampf(d->scale, min_scale, max_scale);
  if (gpu_ms <= 0.0f || budget_ms <= 0.0f) return d->scale;
  if (d->settle > 0.0f) { // the times still come from frames at the old scale
    d->settle -= dt;
    d->gpu_ms = gpu_ms;
    return d->scale;
  }
  d->gpu_ms = d->gpu_ms > 0.0f ? d->gpu_ms + (gpu_ms - d->gpu_ms) * 0.2f : gpu_ms;
  f32 g = d->gpu_ms;
  if (g > budget_ms * 0.9f) {
    f32 want = d->scale * ek_sqrtf(budget_ms * 0.8f / g);
    want = ek_clampf(ek_floorf(want / EK_DYNRES_STEP) * EK_DYNRES_STEP, min_scale, max_scale);
    if (want < d->scale) {
      d->scale = want;
      d->settle = 0.25f;
    }
    d->calm = 0.0f;
  } else if (g < budget_ms * 0.75f && d->scale < max_scale) {
    d->calm += dt;
    if (d->calm >= 1.0f) { // up to the scale that should fit 70%, at least a step if that one fits 80%
      f32 want = ek_floorf(d->scale * ek_sqrtf(budget_ms * 0.7f / g) / EK_DYNRES_STEP) * EK_DYNRES_STEP;
      f32 next = EK_MIN(EK_MAX(want, d->scale + EK_DYNRES_STEP), max_scale);
      if (g * (next * next) / (d->scale * d->scale) < budget_ms * 0.8f) {
        d->scale = next;
        d->settle = 0.25f;
      }
      d->calm = 0.0f;
    }
  } else {
    d->calm = 0.0f;
  }
  return d->scale;
}
