// Web audio output (ek_platform_audio.h): an AudioWorklet fed from shared
// memory. Threaded pages only; the single-threaded build runs silent.
//
// The audio thread is a pool worker running the mixer into a ring of stereo
// floats in wasm memory; js/ek_audio_worklet.js copies 128 frames out of it
// per process() call and advances the read index. Nothing is posted between
// them: both sides see the same memory, and the indices are atomics. The
// worker keeps the ring EK_WEB_AUDIO_AHEAD frames ahead and sleeps for as
// long as the worklet takes to drain what's above that. Before the
// AudioContext may start (autoplay rules: the first click or key), the ring
// stays full and the worker still applies the game's commands every few
// milliseconds, with a zero-frame mix.

#define EK_WEB_AUDIO_RING  4096u // frames; a power of two
#define EK_WEB_AUDIO_AHEAD 1024u // about 21 ms at 48 kHz
#define EK_WEB_AUDIO_QUANTUM 128u // what the worklet takes per call

EK_WEB_IMPORT(ek_js_audio_open) u32 ek_js_audio_open(const f32 *ring, u32 frames, const u32 *read, const u32 *write, u32 rate);
EK_WEB_IMPORT(ek_js_audio_close) void ek_js_audio_close(void);

#if defined(EK_WEB_THREADS)

typedef struct {
  f32 ring[EK_WEB_AUDIO_RING * 2];
  sp_atomic_u32_t read;  // frames the worklet took (it writes this)
  sp_atomic_u32_t write; // frames we made
} ek_audio_web_t;

static void ek_audio_web_main(void *arg) {
  ek_audio_device_t *d = arg;
  ek_audio_web_t *s = d->state;
  u64 frame_ns = 1000000000ull / d->format.rate;
  while (!sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) {
    u32 read = sp_atomic_u32_load(&s->read, SP_ATOMIC_ACQUIRE);
    u32 write = sp_atomic_u32_load(&s->write, SP_ATOMIC_RELAXED);
    u32 have = write - read;
    if (have + EK_WEB_AUDIO_QUANTUM <= EK_WEB_AUDIO_AHEAD) {
      u32 n = (EK_WEB_AUDIO_AHEAD - have) & ~(EK_WEB_AUDIO_QUANTUM - 1u);
      u32 at = write & (EK_WEB_AUDIO_RING - 1u);
      u32 first = EK_MIN(n, EK_WEB_AUDIO_RING - at);
      ek_audio_device_pull(d, s->ring + (u64)at * 2, first);
      if (n > first) ek_audio_device_pull(d, s->ring, n - first);
      sp_atomic_u32_store(&s->write, write + n, SP_ATOMIC_RELEASE);
      continue;
    }
    ek_audio_device_pull(d, s->ring, 0); // commands only: no frames have room
    // Until a quantum's worth has drained (the context may be suspended: then this repeats).
    u32 over = have + EK_WEB_AUDIO_QUANTUM - EK_WEB_AUDIO_AHEAD;
    ek_platform_sleep_ns(EK_MAX((u64)over * frame_ns, 1000000ull));
  }
}

static bool ek_audio_web_open(ek_audio_device_t *d) {
  if (d->input) return false; // getUserMedia: not yet (the null input stands in)
  ek_audio_web_t *s = EK_PUSH(d->arena, ek_audio_web_t);
  if (!s) return false;
  d->state = s;
  // Lane 0 is the page's main thread: the AudioContext is made here.
  u32 rate = ek_js_audio_open(s->ring, EK_WEB_AUDIO_RING, (const u32 *)&s->read, (const u32 *)&s->write, d->desc.rate);
  if (!rate) return false;
  if (rate != d->desc.rate) {
    EK_LOG(EK_LOG_WARN, "audio", "web: the browser runs audio at {} Hz, not {}: pitch will be off", sp_fmt_uint(rate),
           sp_fmt_uint(d->desc.rate));
  }
  d->format = (ek_audio_format_t){ .rate = d->desc.rate, .period_frames = EK_WEB_AUDIO_QUANTUM,
                                   .latency_frames = EK_WEB_AUDIO_AHEAD };
  if (!ek_platform_thread_start(&d->thread, ek_audio_web_main, d, "ek audio")) {
    ek_js_audio_close();
    return false;
  }
  return true;
}

static void ek_audio_web_close(ek_audio_device_t *d) {
  ek_platform_thread_join(&d->thread); // it sleeps a few milliseconds at most
  ek_js_audio_close();
}

#else

static bool ek_audio_web_open(ek_audio_device_t *d) {
  if (d->input) return false;
  EK_LOG(EK_LOG_WARN, "audio", "web: audio needs a cross-origin isolated page (the threaded build); this one runs silent");
  return false;
}

static void ek_audio_web_close(ek_audio_device_t *d) {
  (void)d;
}

#endif

static const ek_audio_backend_t ek_audio_web = { "web", ek_audio_web_open, ek_audio_web_close, NULL };
