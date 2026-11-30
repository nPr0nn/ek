// PipeWire audio output (ek_platform_audio.h). libpipewire is loaded at
// runtime; its headers are used for types and SPA's header-only POD
// builder, and every library call goes through the table below.
//
// One pw_stream on a pw_main_loop that our audio thread runs. Without
// PW_STREAM_FLAG_RT_PROCESS PipeWire calls process() from that loop, so the
// mixer runs on our thread; libpipewire keeps one data thread of its own (as
// a GPU driver would). We ask for float stereo at the desc's rate and
// PipeWire converts to the sink's format and rate, and moves the stream when
// the default sink changes.

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#define EK_PW_FUNCTIONS(X)                                                                         \
  X(pw_init) X(pw_main_loop_new) X(pw_main_loop_get_loop) X(pw_main_loop_run) X(pw_main_loop_quit) \
  X(pw_main_loop_destroy) X(pw_properties_new) X(pw_stream_new_simple) X(pw_stream_connect)        \
  X(pw_stream_dequeue_buffer) X(pw_stream_queue_buffer) X(pw_stream_destroy) X(pw_stream_state_as_string)

enum { EK_PW_CONNECTING = 0, EK_PW_READY, EK_PW_FAILED };

typedef struct {
#define EK_PW_MEMBER(name) EK_TYPEOF(name) *name;
  EK_PW_FUNCTIONS(EK_PW_MEMBER)
#undef EK_PW_MEMBER
  void *lib;
  ek_audio_device_t *d;
  struct pw_main_loop *loop;
  struct pw_stream *stream;
  struct pw_stream_events events;
  sp_atomic_u32_t state; // EK_PW_*
} ek_pw_t;

static void ek_pw_state_changed(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error) {
  ek_pw_t *s = data;
  (void)old;
  if (state == PW_STREAM_STATE_PAUSED || state == PW_STREAM_STATE_STREAMING) {
    sp_atomic_u32_store(&s->state, EK_PW_READY, SP_ATOMIC_RELEASE);
  } else if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
    if (state == PW_STREAM_STATE_ERROR) {
      EK_LOG(EK_LOG_WARN, "audio", "pipewire: stream error: {}", sp_fmt_cstr(error ? error : "?"));
    }
    sp_atomic_u32_store(&s->state, EK_PW_FAILED, SP_ATOMIC_RELEASE);
  }
}

// On our audio thread: one buffer of frames for the graph.
static void ek_pw_process(void *data) {
  ek_pw_t *s = data;
  struct pw_buffer *b = s->pw_stream_dequeue_buffer(s->stream);
  if (!b) return;
  struct spa_data *sd = &b->buffer->datas[0];
  u32 frames = 0;
  if (sd->data) {
    u32 max = sd->maxsize / (2u * sizeof(f32));
    frames = b->requested ? (u32)EK_MIN(b->requested, (u64)max) : EK_MIN(s->d->format.period_frames, max);
    ek_audio_device_pull(s->d, sd->data, frames);
  }
  sd->chunk->offset = 0;
  sd->chunk->stride = (s32)(2u * sizeof(f32));
  sd->chunk->size = frames * 2u * (u32)sizeof(f32);
  s->pw_stream_queue_buffer(s->stream, b);
}

static void ek_pw_main(void *arg) {
  ek_audio_device_t *d = arg;
  ek_pw_t *s = d->state;
  s->pw_main_loop_run(s->loop); // until ek_pw_close's quit
}

static void ek_pw_destroy(ek_pw_t *s) {
  if (s->stream) s->pw_stream_destroy(s->stream);
  if (s->loop) s->pw_main_loop_destroy(s->loop);
  if (s->lib) ek_platform_library_close(s->lib);
  s->stream = NULL;
  s->loop = NULL;
  s->lib = NULL;
}

static bool ek_pw_open(ek_audio_device_t *d) {
  ek_pw_t *s = EK_PUSH(d->arena, ek_pw_t);
  if (!s) return false;
  d->state = s;
  s->d = d;
  s->lib = ek_platform_library_open("libpipewire-0.3.so.0");
  if (!s->lib) return false;
  bool ok = true;
#define EK_PW_LOAD(name)                                                    \
  s->name = (EK_TYPEOF(name) *)ek_platform_library_symbol(s->lib, #name); \
  ok = ok && s->name;
  EK_PW_FUNCTIONS(EK_PW_LOAD)
#undef EK_PW_LOAD
  if (!ok) {
    EK_LOG(EK_LOG_WARN, "audio", "pipewire: libpipewire-0.3 lacks a function we call");
    ek_pw_destroy(s);
    return false;
  }
  s->pw_init(NULL, NULL);

  // node.latency asks the graph for a quantum near our period.
  c8 latency[32];
  sp_str_r lat = sp_fmt_buf(latency, sizeof(latency) - 1, "{}/{}", sp_fmt_uint(d->desc.period_frames),
                            sp_fmt_uint(d->desc.rate));
  latency[lat.err ? 0 : lat.value.len] = 0;

  s->loop = s->pw_main_loop_new(NULL);
  if (!s->loop) {
    ek_pw_destroy(s);
    return false;
  }
  s->events = (struct pw_stream_events){
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = ek_pw_state_changed,
    .process = ek_pw_process,
  };
  struct pw_properties *props = s->pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                                                     PW_KEY_MEDIA_ROLE, "Game", PW_KEY_NODE_LATENCY, latency,
                                                     PW_KEY_APP_NAME, "ek", NULL);
  s->stream = s->pw_stream_new_simple(s->pw_main_loop_get_loop(s->loop), "ek", props, &s->events, s);
  if (!s->stream) { // no PipeWire daemon
    ek_pw_destroy(s);
    return false;
  }

  u8 pod[1024];
  struct spa_pod_builder builder = { .data = pod, .size = sizeof(pod) };
  struct spa_audio_info_raw info = {
    .format = SPA_AUDIO_FORMAT_F32,
    .rate = d->desc.rate,
    .channels = 2,
    .position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR },
  };
  const struct spa_pod *params[1] = { spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info) };
  enum pw_stream_flags flags = (enum pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS);
  if (s->pw_stream_connect(s->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) < 0) {
    ek_pw_destroy(s);
    return false;
  }
  d->format = (ek_audio_format_t){ .rate = d->desc.rate, .period_frames = d->desc.period_frames };
  if (!ek_platform_thread_start(&d->thread, ek_pw_main, d, "ek audio")) {
    ek_pw_destroy(s);
    return false;
  }
  // Wait (at most 2 s) for the server to take the stream.
  u64 start = ek_platform_time_ns();
  u32 state;
  while ((state = sp_atomic_u32_load(&s->state, SP_ATOMIC_ACQUIRE)) == EK_PW_CONNECTING &&
         ek_platform_time_ns() - start < 2000000000ull) {
    ek_platform_sleep_ns(1000000);
  }
  if (state != EK_PW_READY) {
    EK_LOG(EK_LOG_INFO, "audio", "pipewire: the stream didn't connect");
    s->pw_main_loop_quit(s->loop);
    ek_platform_thread_join(&d->thread);
    ek_pw_destroy(s);
    return false;
  }
  return true;
}

static void ek_pw_close(ek_audio_device_t *d) {
  ek_pw_t *s = d->state;
  s->pw_main_loop_quit(s->loop); // thread-safe: it signals the loop's event
  ek_platform_thread_join(&d->thread);
  ek_pw_destroy(s);
}

static const ek_audio_backend_t ek_audio_pipewire = { "pipewire", ek_pw_open, ek_pw_close };
