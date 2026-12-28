// Positional sound (ek_audio.h): a listener, a source, and what the source
// sounds like from there. Pure; ek_audio_api.c gives the result to the mixer
// once a frame.

static f32 ek_spatial_or(f32 v, f32 fallback) { return v > 0.0f ? v : fallback; }

ek_spatial_mix_t ek_spatial_mix(const ek_listener_t *listener, const ek_spatial_t *source) {
  ek_vec3_t to = ek_vec3_sub(source->position, listener->position);
  f32 distance = ek_vec3_length(to);
  f32 full = ek_spatial_or(source->full_distance, 1.0f);
  f32 range = EK_MAX(ek_spatial_or(source->range, 50.0f), full * 1.001f);
  ek_spatial_mix_t mix = { .gain = 1.0f, .pitch = 1.0f };

  if (distance > full) {
    f32 t = EK_MIN((distance - full) / (range - full), 1.0f); // 0 at full, 1 at range
    if (source->falloff == EK_FALLOFF_LINEAR) {
      mix.gain = 1.0f - t;
    } else { // halves with every doubling, brought down to silence at range
      f32 edge = 1.0f - t * t;
      mix.gain = full / distance * edge * edge;
    }
  }

  ek_vec3_t forward = ek_vec3_length_sq(listener->forward) > 0.0f ? ek_vec3_normalize(listener->forward) : (ek_vec3_t){ 0, 0, -1 };
  ek_vec3_t up = ek_vec3_length_sq(listener->up) > 0.0f ? listener->up : (ek_vec3_t){ 0, 1, 0 };
  ek_vec3_t right = ek_vec3_cross(forward, up);
  right = ek_vec3_length_sq(right) > 1e-12f ? ek_vec3_normalize(right) : (ek_vec3_t){ 1, 0, 0 };
  if (distance > 1e-6f) {
    // Inside the full distance the direction fades out: a source passing through the head doesn't jump sides.
    mix.pan = ek_vec3_dot(to, right) / EK_MAX(distance, full) * 0.9f; // never all in one ear
  }

  f32 doppler = source->doppler;
  if (doppler > 0.0f && distance > 1e-6f) {
    const f32 sound = ek_spatial_or(listener->speed_of_sound, 343.0f);
    ek_vec3_t line = ek_vec3_scale(to, 1.0f / distance);
    f32 limit = sound * 0.5f; // past half the speed of sound the shift stops growing
    f32 hear = EK_CLAMP(ek_vec3_dot(listener->velocity, line) * doppler, -limit, limit);  // + towards the source
    f32 away = EK_CLAMP(ek_vec3_dot(source->velocity, line) * doppler, -limit, limit);    // + away from the listener
    mix.pitch = (sound + hear) / (sound + away);
  }
  return mix;
}
