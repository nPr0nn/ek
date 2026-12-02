// PipeWire audio output (ek_platform_audio.h). libpipewire is loaded at
// runtime and the calls, structs and the one format we ask for are declared
// here: no PipeWire or SPA header is needed to build (0.3's binary interface,
// stable since 2020; structs only grow at their ends).
//
// One pw_stream on a pw_main_loop that our audio thread runs. Without
// PW_STREAM_FLAG_RT_PROCESS PipeWire calls process() from that loop, so the
// mixer runs on our thread; libpipewire keeps one data thread of its own (as
// a GPU driver would). We ask for float stereo at the desc's rate and
// PipeWire converts to the sink's format and rate, and moves the stream when
// the default sink changes.

struct pw_main_loop;
struct pw_loop;
struct pw_properties;
struct pw_stream;
struct spa_pod;
struct spa_chunk { u32 offset, size; s32 stride, flags; };
struct spa_data { u32 type, flags; s64 fd; u32 mapoffset, maxsize; void *data; struct spa_chunk *chunk; };
struct spa_buffer { u32 n_metas, n_datas; void *metas; struct spa_data *datas; };
struct pw_buffer { struct spa_buffer *buffer; void *user_data; u64 size; u64 requested; };
enum { EK_PW_STATE_ERROR = -1, EK_PW_STATE_UNCONNECTED = 0, EK_PW_STATE_PAUSED = 2, EK_PW_STATE_STREAMING = 3 };
struct pw_stream_events {
  u32 version; // 2
  void (*destroy)(void *data);
  void (*state_changed)(void *data, int old, int state, const c8 *error);
  void (*control_info)(void *data, u32 id, const void *control);
  void (*io_changed)(void *data, u32 id, void *area, u32 size);
  void (*param_changed)(void *data, u32 id, const struct spa_pod *param);
  void (*add_buffer)(void *data, struct pw_buffer *buffer);
  void (*remove_buffer)(void *data, struct pw_buffer *buffer);
  void (*process)(void *data);
  void (*drained)(void *data);
  void (*command)(void *data, const void *command);
  void (*trigger_done)(void *data);
};
#define EK_PW_STREAM_FLAG_AUTOCONNECT (1u << 0)
#define EK_PW_STREAM_FLAG_MAP_BUFFERS (1u << 2)
#define EK_PW_DIRECTION_OUTPUT 1
#define EK_PW_ID_ANY 0xFFFFFFFFu

#define EK_PW_FUNCTIONS(X)                                                                                          \
  X(void, pw_init, (int *argc, c8 ***argv))                                                                         \
  X(struct pw_main_loop *, pw_main_loop_new, (const void *props))                                                   \
  X(struct pw_loop *, pw_main_loop_get_loop, (struct pw_main_loop *loop))                                           \
  X(int, pw_main_loop_run, (struct pw_main_loop *loop))                                                             \
  X(int, pw_main_loop_quit, (struct pw_main_loop *loop))                                                            \
  X(void, pw_main_loop_destroy, (struct pw_main_loop *loop))                                                        \
  X(struct pw_properties *, pw_properties_new, (const c8 *key, ...))                                                \
  X(struct pw_stream *, pw_stream_new_simple, (struct pw_loop *loop, const c8 *name, struct pw_properties *props,  \
                                               const struct pw_stream_events *events, void *data))                  \
  X(int, pw_stream_connect, (struct pw_stream *stream, int direction, u32 target_id, u32 flags,                    \
                             const struct spa_pod **params, u32 n_params))                                          \
  X(struct pw_buffer *, pw_stream_dequeue_buffer, (struct pw_stream *stream))                                       \
  X(int, pw_stream_queue_buffer, (struct pw_stream *stream, struct pw_buffer *buffer))                              \
  X(void, pw_stream_destroy, (struct pw_stream *stream))                                                            \
  X(const c8 *, pw_stream_state_as_string, (int state))

// The format we ask for: SPA's POD for raw audio (what spa_format_audio_raw_build makes): an object of type Format,
// id EnumFormat, with media type audio, subtype raw, format F32, the rate, 2 channels, positions FL and FR. Words are
// little-endian u32s; each property is key, flags, then a pod (size, type, value padded to 8 bytes).
static u32 ek_pw_format(u32 out[42], u32 rate) {
  const u32 pod[42] = {
    0xA0, 0x0F, 0x40003, 3,           // object pod: size, type Object; object type Format, id EnumFormat
    1, 0, 4, 3, 1, 0,                 // mediaType: Id audio
    2, 0, 4, 3, 1, 0,                 // mediaSubtype: Id raw
    0x10001, 0, 4, 3, 0x11B, 0,       // audio format: Id F32 (little-endian)
    0x10003, 0, 4, 4, rate, 0,        // rate: Int
    0x10004, 0, 4, 4, 2, 0,           // channels: Int
    0x10005, 0, 16, 13, 4, 3, 3, 4,   // position: Array of Id: FL, FR
  };
  EK_MEM_COPY(out, pod, sizeof(pod));
  return (u32)sizeof(pod);
}

enum { EK_PW_CONNECTING = 0, EK_PW_READY, EK_PW_FAILED };

typedef struct {
#define EK_PW_MEMBER(ret, name, params) ret (*name) params;
  EK_PW_FUNCTIONS(EK_PW_MEMBER)
#undef EK_PW_MEMBER
  void *lib;
  ek_audio_device_t *d;
  struct pw_main_loop *loop;
  struct pw_stream *stream;
  struct pw_stream_events events;
  sp_atomic_u32_t state; // EK_PW_*
} ek_pw_t;

static void ek_pw_state_changed(void *data, int old, int state, const c8 *error) {
  ek_pw_t *s = data;
  (void)old;
  if (state == EK_PW_STATE_PAUSED || state == EK_PW_STATE_STREAMING) {
    sp_atomic_u32_store(&s->state, EK_PW_READY, SP_ATOMIC_RELEASE);
  } else if (state == EK_PW_STATE_ERROR || state == EK_PW_STATE_UNCONNECTED) {
    if (state == EK_PW_STATE_ERROR) {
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
#define EK_PW_LOAD(ret, name, params)                                   \
  *(void **)&s->name = ek_platform_library_symbol(s->lib, #name); \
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
    .version = 2,
    .state_changed = ek_pw_state_changed,
    .process = ek_pw_process,
  };
  struct pw_properties *props = s->pw_properties_new("media.type", "Audio", "media.category", "Playback",
                                                     "media.role", "Game", "node.latency", latency,
                                                     "application.name", "ek", NULL);
  s->stream = s->pw_stream_new_simple(s->pw_main_loop_get_loop(s->loop), "ek", props, &s->events, s);
  if (!s->stream) { // no PipeWire daemon
    ek_pw_destroy(s);
    return false;
  }

  u32 pod[42];
  ek_pw_format(pod, d->desc.rate);
  const struct spa_pod *params[1] = { (const struct spa_pod *)pod };
  u32 flags = EK_PW_STREAM_FLAG_AUTOCONNECT | EK_PW_STREAM_FLAG_MAP_BUFFERS;
  if (s->pw_stream_connect(s->stream, EK_PW_DIRECTION_OUTPUT, EK_PW_ID_ANY, flags, params, 1) < 0) {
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
