// The audio device calls every backend shares (ek_platform_audio.h), and the
// null device: a thread that asks for a period every period's worth of time
// and drops it (as an input: hands it a period of silence). It stands in
// where there is no device (headless runs, CI, machines without sound) so the
// game's audio code runs the same.

typedef struct {
  f32 buffer[4096 * 2];
} ek_audio_null_t;

static void ek_audio_null_main(void *arg) {
  ek_audio_device_t *d = arg;
  ek_audio_null_t *n = d->state;
  u32 period = EK_MIN(d->format.period_frames, 4096u);
  u64 period_ns = (u64)period * 1000000000ull / d->format.rate;
  u64 next = ek_platform_time_ns();
  while (!sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) {
    if (d->input) {
      EK_MEM_ZERO(n->buffer, sizeof(n->buffer));
      ek_audio_device_push(d, n->buffer, period);
    } else {
      ek_audio_device_pull(d, n->buffer, period);
    }
    next += period_ns;
    u64 now = ek_platform_time_ns();
    if (next > now) {
      ek_platform_sleep_ns(next - now);
    } else if (now - next > 100000000ull) {
      next = now; // stalled (a debugger): don't race to catch up
    }
  }
}

static bool ek_audio_null_open(ek_audio_device_t *d) {
  d->state = ek_arena_push(d->arena, sizeof(ek_audio_null_t), 16);
  if (!d->state) return false;
  d->format = (ek_audio_format_t){ .rate = d->desc.rate, .period_frames = d->desc.period_frames, .backend = "null" };
  return ek_platform_thread_start(&d->thread, ek_audio_null_main, d, d->input ? "ek audio in" : "ek audio");
}

static void ek_audio_null_close(ek_audio_device_t *d) {
  ek_platform_thread_join(&d->thread);
}

static const ek_audio_backend_t ek_audio_null = { "null", ek_audio_null_open, ek_audio_null_close, NULL };

static const ek_audio_backend_t *const ek_audio_backends[] = {
#if defined(EK_AUDIO_PIPEWIRE)
  &ek_audio_pipewire,
#endif
#if defined(EK_AUDIO_ALSA)
  &ek_audio_alsa,
#endif
#if defined(EK_AUDIO_WASAPI)
  &ek_audio_wasapi,
#endif
#if defined(EK_AUDIO_WEB)
  &ek_audio_web,
#endif
  &ek_audio_null,
};

static bool ek_audio_device_open(ek_platform_t *p, const ek_audio_desc_t *desc, ek_audio_format_t *out, bool input) {
  ek_audio_device_t *d = ek_platform_audio_device(p, input);
  const c8 *what = input ? "audio input" : "audio";
  EK_ASSERT(!d->backend && desc->callback);
  if (!d->arena) d->arena = ek_arena_create(EK_MB(4));
  if (!d->arena) return false;
  d->p = p;
  d->input = input;
  d->desc = *desc;
  if (!d->desc.rate) d->desc.rate = 48000;
  if (!d->desc.period_frames) d->desc.period_frames = d->desc.rate / 100u;
  d->desc.channels = input && d->desc.channels == 1u ? 1u : 2u;
  bool named = desc->backend.len > 0;
  bool known = false;
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_audio_backends); i++) {
    const ek_audio_backend_t *b = ek_audio_backends[i];
    if (named && !sp_str_equal_cstr(desc->backend, b->name)) continue;
    known = true;
    ek_arena_clear(d->arena);
    d->state = NULL;
    sp_atomic_u32_store(&d->quit, 0, SP_ATOMIC_RELEASE);
    if (!b->open(d)) {
      EK_LOG(EK_LOG_INFO, "audio", "{}: no {} device", sp_fmt_cstr(b->name), sp_fmt_cstr(input ? "input" : "output"));
      continue;
    }
    d->backend = b;
    d->format.backend = b->name;
    *out = d->format;
    EK_LOG(EK_LOG_INFO, "audio", "{} {}: {} Hz, {} frames a period, {} frames of latency", sp_fmt_cstr(what),
           sp_fmt_cstr(b->name), sp_fmt_uint(d->format.rate), sp_fmt_uint(d->format.period_frames),
           sp_fmt_uint(d->format.latency_frames));
    return true;
  }
  if (named && !known) {
    EK_LOG(EK_LOG_WARN, "audio", "no audio backend \"{}\" in this build", sp_fmt_str(desc->backend));
  }
  if (named && !sp_str_equal_cstr(desc->backend, "null")) { // what was asked for failed: still give the game a clock
    ek_audio_desc_t null = *desc;
    null.backend = sp_str_lit("null");
    return ek_audio_device_open(p, &null, out, input);
  }
  return false;
}

static void ek_audio_device_close(ek_platform_t *p, bool input) {
  ek_audio_device_t *d = ek_platform_audio_device(p, input);
  if (!d->backend) return;
  sp_atomic_u32_store(&d->quit, 1, SP_ATOMIC_RELEASE);
  d->backend->close(d);
  d->backend = NULL;
}

bool ek_platform_audio_open(ek_platform_t *p, const ek_audio_desc_t *desc, ek_audio_format_t *out) {
  return ek_audio_device_open(p, desc, out, false);
}

void ek_platform_audio_close(ek_platform_t *p) {
  ek_audio_device_close(p, false);
}

bool ek_platform_audio_input_open(ek_platform_t *p, const ek_audio_desc_t *desc, ek_audio_format_t *out) {
  return ek_audio_device_open(p, desc, out, true);
}

void ek_platform_audio_input_close(ek_platform_t *p) {
  ek_audio_device_close(p, true);
}

s32 ek_platform_audio_inputs(ek_platform_t *p, sp_str_t backend, ek_audio_input_t *out, u32 max) {
  (void)p;
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_audio_backends); i++) {
    const ek_audio_backend_t *b = ek_audio_backends[i];
    if (backend.len && !sp_str_equal_cstr(backend, b->name)) continue;
    s32 n = b->inputs ? b->inputs(out, max) : -1;
    if (n >= 0) return n;
  }
  return -1;
}
