// Samples into a file, by format (ek_audio.h). Unity fragment after the encoders.

// Cubic (Hermite) resampling, for the rates MP3 doesn't have.
static s16 *ek_audio_resample(ek_arena_t *arena, const s16 *in, u64 count, u32 channels, u32 from, u32 to, u64 *out_count) {
  u64 n = count * to / from, bytes = 0;
  *out_count = n;
  if (!n || !ek_mul_ok(n, (u64)channels * sizeof(s16), &bytes)) return NULL;
  s16 *out = ek_arena_push(arena, bytes, 16);
  for (u64 i = 0; out && i < n; i++) {
    u64 pos = i * from, at = pos / to;
    f32 t = (f32)(pos % to) / (f32)to;
    for (u32 ch = 0; ch < channels; ch++) {
      f32 p[4];
      for (u32 k = 0; k < 4u; k++) {
        u64 j = EK_MIN(at + k, count); // one sample before
        p[k] = (f32)in[(j ? EK_MIN(j - 1u, count - 1u) : 0u) * channels + ch];
      }
      f32 c1 = 0.5f * (p[2] - p[0]), c2 = p[0] - 2.5f * p[1] + 2.0f * p[2] - 0.5f * p[3], c3 = 0.5f * (p[3] - p[0]) + 1.5f * (p[1] - p[2]);
      f32 v = ((c3 * t + c2) * t + c1) * t + p[1];
      out[i * channels + ch] = (s16)ek_floorf(EK_CLAMP(v, -32768.0f, 32767.0f) + 0.5f);
    }
  }
  return out;
}

sp_mem_slice_t ek_pcm_encode(ek_arena_t *arena, ek_arena_t *scratch, const s16 *frames, u64 count, u32 channels, u32 rate,
                             const ek_audio_encode_t *how) {
  const ek_audio_encode_t none = {0};
  if (!how) how = &none;
  if (!frames || !count || !rate || (channels != 1 && channels != 2)) return (sp_mem_slice_t){0};
  switch (how->format) {
    case EK_AUDIO_FORMAT_QOA: return ek_qoa_encode(arena, frames, count, channels, rate);
    case EK_AUDIO_FORMAT_MP3: {
      u32 best = 0; // the rate itself, or the next one up, or the highest
      for (u32 i = 0; i < EK_ARRAY_COUNT(ek_mp3_rates); i++) {
        u32 r = ek_mp3_rates[i];
        if (!best || (r >= rate ? best < rate || r < best : best < rate && r > best)) best = r;
      }
      ek_temp_t temp = ek_temp_begin(scratch);
      if (best != rate) frames = ek_audio_resample(scratch, frames, count, channels, rate, best, &count);
      sp_mem_slice_t out = ek_mp3_encode(arena, scratch, frames, count, channels, best, &(ek_mp3_desc_t){ .kbps = how->kbps, .vbr = how->vbr });
      ek_temp_end(temp);
      return out;
    }
    case EK_AUDIO_FORMAT_WAV:
    default: return ek_wav_encode(arena, frames, count, channels, rate);
  }
}
