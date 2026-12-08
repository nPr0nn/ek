// ALSA audio output and input (ek_platform_audio.h). libasound is loaded at runtime, and
// the few calls we make are declared here: no ALSA header is needed to build
// (its binary interface has been stable since 1.0, 2004).
//
// The "default" device: on desktops that is the PipeWire or PulseAudio
// plugin (which follow the default sink), on bare systems the first card
// through the plug layer, which converts rate and format for us. Our thread
// mixes a period and writes it, blocking while the device's buffer is full;
// underruns are recovered and logged. An input reads a period at a time,
// blocking until the device has it, and hands it on.

typedef struct snd_pcm snd_pcm_t;
typedef long snd_pcm_sframes_t;
typedef unsigned long snd_pcm_uframes_t;
#define EK_SND_PCM_STREAM_PLAYBACK 0
#define EK_SND_PCM_STREAM_CAPTURE 1
#define EK_SND_PCM_FORMAT_S16_LE 2
#define EK_SND_PCM_FORMAT_FLOAT_LE 14
#define EK_SND_PCM_ACCESS_RW_INTERLEAVED 3

#define EK_ALSA_FUNCTIONS(X)                                                                                        \
  X(int, snd_pcm_open, (snd_pcm_t **pcm, const c8 *name, int stream, int mode))                                     \
  X(int, snd_pcm_set_params, (snd_pcm_t *pcm, int format, int access, unsigned channels, unsigned rate,             \
                              int soft_resample, unsigned latency_us))                                              \
  X(int, snd_pcm_get_params, (snd_pcm_t *pcm, snd_pcm_uframes_t *buffer_size, snd_pcm_uframes_t *period_size))      \
  X(snd_pcm_sframes_t, snd_pcm_writei, (snd_pcm_t *pcm, const void *buffer, snd_pcm_uframes_t size))                \
  X(snd_pcm_sframes_t, snd_pcm_readi, (snd_pcm_t *pcm, void *buffer, snd_pcm_uframes_t size))                       \
  X(int, snd_pcm_recover, (snd_pcm_t *pcm, int err, int silent))                                                    \
  X(int, snd_pcm_close, (snd_pcm_t *pcm))                                                                           \
  X(int, snd_pcm_drop, (snd_pcm_t *pcm))                                                                            \
  X(const c8 *, snd_strerror, (int err))

#define EK_ALSA_MAX_PERIOD 4096u

typedef struct {
#define EK_ALSA_MEMBER(ret, name, params) ret (*name) params;
  EK_ALSA_FUNCTIONS(EK_ALSA_MEMBER)
#undef EK_ALSA_MEMBER
  void *lib;
  snd_pcm_t *pcm;
  bool s16; // the device took 16-bit, not float
  u32 underruns;
  f32 mix[EK_ALSA_MAX_PERIOD * 2];
  s16 pcm16[EK_ALSA_MAX_PERIOD * 2];
} ek_alsa_t;

// An input: a period from the device (as float), then to the callback.
static void ek_alsa_capture(ek_audio_device_t *d, ek_alsa_t *s) {
  u32 period = d->format.period_frames, channels = d->desc.channels;
  while (!sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) {
    void *at = s->s16 ? (void *)s->pcm16 : (void *)s->mix;
    snd_pcm_sframes_t n = s->snd_pcm_readi(s->pcm, at, period);
    if (n > 0) {
      if (s->s16) {
        for (u32 i = 0; i < (u32)n * channels; i++) s->mix[i] = (f32)s->pcm16[i] * (1.0f / 32768.0f);
      }
      ek_audio_device_push(d, s->mix, (u32)n);
      continue;
    }
    if (n == -EPIPE && (s->underruns++ & 63u) == 0) {
      EK_LOG(EK_LOG_WARN, "audio", "alsa: input overrun ({} so far)", sp_fmt_uint(s->underruns));
    }
    if (n < 0 && s->snd_pcm_recover(s->pcm, (int)n, 1) < 0) {
      EK_LOG(EK_LOG_ERROR, "audio", "alsa: {}; recording stops", sp_fmt_cstr(s->snd_strerror((int)n)));
      return;
    }
  }
}

static void ek_alsa_main(void *arg) {
  ek_audio_device_t *d = arg;
  ek_alsa_t *s = d->state;
  if (d->input) {
    ek_alsa_capture(d, s);
    return;
  }
  u32 period = d->format.period_frames;
  while (!sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) {
    ek_audio_device_pull(d, s->mix, period);
    const void *data = s->mix;
    if (s->s16) {
      for (u32 i = 0; i < period * 2; i++) s->pcm16[i] = ek_audio_to_s16(s->mix[i]);
      data = s->pcm16;
    }
    u32 done = 0;
    while (done < period && !sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) {
      const u8 *at = (const u8 *)data + (u64)done * 2 * (s->s16 ? sizeof(s16) : sizeof(f32));
      snd_pcm_sframes_t n = s->snd_pcm_writei(s->pcm, at, period - done);
      if (n >= 0) {
        done += (u32)n;
        continue;
      }
      if (n == -EPIPE && (s->underruns++ & 63u) == 0) {
        EK_LOG(EK_LOG_WARN, "audio", "alsa: underrun ({} so far)", sp_fmt_uint(s->underruns));
      }
      if (s->snd_pcm_recover(s->pcm, (int)n, 1) < 0) {
        EK_LOG(EK_LOG_ERROR, "audio", "alsa: {}; audio stops", sp_fmt_cstr(s->snd_strerror((int)n)));
        return;
      }
    }
  }
}

static bool ek_alsa_open(ek_audio_device_t *d) {
  ek_alsa_t *s = EK_PUSH(d->arena, ek_alsa_t);
  if (!s) return false;
  d->state = s;
  s->lib = ek_platform_library_open("libasound.so.2");
  if (!s->lib) return false;
  bool ok = true;
#define EK_ALSA_LOAD(ret, name, params)                       \
  *(void **)&s->name = ek_platform_library_symbol(s->lib, #name); \
  ok = ok && s->name;
  EK_ALSA_FUNCTIONS(EK_ALSA_LOAD)
#undef EK_ALSA_LOAD
  if (!ok) {
    ek_platform_library_close(s->lib);
    return false;
  }

  int stream = d->input ? EK_SND_PCM_STREAM_CAPTURE : EK_SND_PCM_STREAM_PLAYBACK;
  u32 channels = d->desc.channels;
  if (s->snd_pcm_open(&s->pcm, "default", stream, 0) < 0) {
    ek_platform_library_close(s->lib);
    return false;
  }
  // About three periods of buffer: enough to ride out a busy moment without
  // adding much latency. soft_resample lets the plug layer convert the rate.
  u32 latency_us = (u32)((u64)d->desc.period_frames * 3u * 1000000u / d->desc.rate);
  int err = s->snd_pcm_set_params(s->pcm, EK_SND_PCM_FORMAT_FLOAT_LE, EK_SND_PCM_ACCESS_RW_INTERLEAVED, channels,
                                  d->desc.rate, 1, latency_us);
  if (err < 0) {
    s->s16 = true;
    err = s->snd_pcm_set_params(s->pcm, EK_SND_PCM_FORMAT_S16_LE, EK_SND_PCM_ACCESS_RW_INTERLEAVED, channels,
                                d->desc.rate, 1, latency_us);
  }
  snd_pcm_uframes_t buffer = 0, period = 0;
  if (err >= 0) err = s->snd_pcm_get_params(s->pcm, &buffer, &period);
  if (err < 0) {
    EK_LOG(EK_LOG_INFO, "audio", "alsa: {}", sp_fmt_cstr(s->snd_strerror(err)));
    s->snd_pcm_close(s->pcm);
    ek_platform_library_close(s->lib);
    return false;
  }
  d->format = (ek_audio_format_t){
    .rate = d->desc.rate,
    .period_frames = (u32)EK_CLAMP(period, (snd_pcm_uframes_t)64, (snd_pcm_uframes_t)EK_ALSA_MAX_PERIOD),
    .latency_frames = (u32)buffer,
  };
  if (!ek_platform_thread_start(&d->thread, ek_alsa_main, d, d->input ? "ek audio in" : "ek audio")) {
    s->snd_pcm_close(s->pcm);
    ek_platform_library_close(s->lib);
    return false;
  }
  return true;
}

static void ek_alsa_close(ek_audio_device_t *d) {
  ek_alsa_t *s = d->state;
  ek_platform_thread_join(&d->thread); // within a period: writes block at most that long
  s->snd_pcm_drop(s->pcm);
  s->snd_pcm_close(s->pcm);
  ek_platform_library_close(s->lib);
}

static const ek_audio_backend_t ek_audio_alsa = { "alsa", ek_alsa_open, ek_alsa_close, NULL };
