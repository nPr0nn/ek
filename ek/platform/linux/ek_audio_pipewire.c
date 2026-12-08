// PipeWire audio output and input (ek_platform_audio.h). libpipewire is loaded at
// runtime and the calls, structs and the one format we ask for are declared
// here: no PipeWire or SPA header is needed to build (0.3's binary interface,
// stable since 2020; structs only grow at their ends).
//
// One pw_stream on a pw_main_loop that our audio thread runs. Without
// PW_STREAM_FLAG_RT_PROCESS PipeWire calls process() from that loop, so the
// mixer runs on our thread; libpipewire keeps one data thread of its own (as
// a GPU driver would). We ask for float stereo at the desc's rate and
// PipeWire converts to the sink's format and rate, and moves the stream when
// the default sink changes. An input is the same with the stream's
// direction turned: the default source (or the one the desc names, by node
// name), converted to float at our rate, in one or two channels.
//
// Listing the sources (ek_pw_inputs) talks to the registry: a context and a
// core on a loop of the caller's, the Audio/Source nodes, and the "default"
// metadata for which one is the default; two round trips. The core's,
// registry's and metadata's methods are inline functions in PipeWire's
// headers, calls through the proxy's method table: so they are here.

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
#define EK_PW_DIRECTION_INPUT 0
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
  X(const c8 *, pw_stream_state_as_string, (int state))                                                             \
  X(struct pw_context *, pw_context_new, (struct pw_loop *loop, struct pw_properties *props, size_t user_data_size)) \
  X(struct pw_core *, pw_context_connect, (struct pw_context *context, struct pw_properties *props, size_t size))     \
  X(void, pw_context_destroy, (struct pw_context *context))                                                         \
  X(int, pw_core_disconnect, (struct pw_core *core))                                                                \
  X(void, pw_proxy_destroy, (struct pw_proxy *proxy))

// The registry's side of the protocol: what spa/utils/hook.h, spa/utils/dict.h, pipewire/core.h and
// extensions/metadata.h declare, as far as we call it (each table's first members, in their order).
struct pw_context;
struct pw_core;
struct pw_proxy;
struct spa_list { struct spa_list *next, *prev; };
struct spa_callbacks { const void *funcs; void *data; };
struct spa_interface { const c8 *type; u32 version; struct spa_callbacks cb; };
struct spa_hook { struct spa_list link; struct spa_callbacks cb; void (*removed)(struct spa_hook *hook); void *priv; };
struct spa_dict_item { const c8 *key, *value; };
struct spa_dict { u32 flags, n_items; const struct spa_dict_item *items; };
struct pw_core_events {
  u32 version; // 0
  void (*info)(void *data, const void *info);
  void (*done)(void *data, u32 id, int seq);
  void (*ping)(void *data, u32 id, int seq);
  void (*error)(void *data, u32 id, int seq, int res, const c8 *message);
};
struct pw_core_methods {
  u32 version;
  int (*add_listener)(void *object, struct spa_hook *listener, const struct pw_core_events *events, void *data);
  int (*hello)(void *object, u32 version);
  int (*sync)(void *object, u32 id, int seq);
  int (*pong)(void *object, u32 id, int seq);
  int (*error)(void *object, u32 id, int seq, int res, const c8 *message);
  struct pw_proxy *(*get_registry)(void *object, u32 version, size_t user_data_size);
};
struct pw_registry_events {
  u32 version; // 0
  void (*global)(void *data, u32 id, u32 permissions, const c8 *type, u32 version, const struct spa_dict *props);
  void (*global_remove)(void *data, u32 id);
};
struct pw_registry_methods {
  u32 version;
  int (*add_listener)(void *object, struct spa_hook *listener, const struct pw_registry_events *events, void *data);
  struct pw_proxy *(*bind)(void *object, u32 id, const c8 *type, u32 version, size_t user_data_size);
};
struct pw_metadata_events {
  u32 version; // 0
  int (*property)(void *data, u32 subject, const c8 *key, const c8 *type, const c8 *value);
};
struct pw_metadata_methods {
  u32 version;
  int (*add_listener)(void *object, struct spa_hook *listener, const struct pw_metadata_events *events, void *data);
};
#define EK_PW_METHODS(object, type) ((const struct type *)((struct spa_interface *)(void *)(object))->cb.funcs)
#define EK_PW_OBJECT(object) (((struct spa_interface *)(void *)(object))->cb.data)

// The format we ask for: SPA's POD for raw audio (what spa_format_audio_raw_build makes): an object of type Format,
// id EnumFormat, with media type audio, subtype raw, format F32, the rate, 2 channels, positions FL and FR (1 channel:
// MONO). Words are little-endian u32s; each property is key, flags, then a pod (size, type, value padded to 8 bytes).
static u32 ek_pw_format(u32 out[42], u32 rate, u32 channels) {
  u32 pod[42] = {
    0xA0, 0x0F, 0x40003, 3,           // object pod: size, type Object; object type Format, id EnumFormat
    1, 0, 4, 3, 1, 0,                 // mediaType: Id audio
    2, 0, 4, 3, 1, 0,                 // mediaSubtype: Id raw
    0x10001, 0, 4, 3, 0x11B, 0,       // audio format: Id F32 (little-endian)
    0x10003, 0, 4, 4, rate, 0,        // rate: Int
    0x10004, 0, 4, 4, 2, 0,           // channels: Int
    0x10005, 0, 16, 13, 4, 3, 3, 4,   // position: Array of Id: FL, FR
  };
  if (channels == 1u) {
    pod[32] = 1;                      // channels
    pod[36] = 12;                     // position: one Id, MONO
    pod[40] = 2;
    pod[41] = 0;
  }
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

// On our audio thread: one buffer of frames for the graph, or (an input) from it.
static void ek_pw_process(void *data) {
  ek_pw_t *s = data;
  struct pw_buffer *b = s->pw_stream_dequeue_buffer(s->stream);
  if (!b) return;
  struct spa_data *sd = &b->buffer->datas[0];
  if (s->d->input) {
    u32 stride = s->d->desc.channels * (u32)sizeof(f32);
    if (sd->data && sd->chunk && sd->chunk->offset < sd->maxsize) {
      u32 offset = sd->chunk->offset, size = EK_MIN(sd->chunk->size, sd->maxsize - offset);
      u32 frames = size / stride;
      if (frames) ek_audio_device_push(s->d, (f32 *)(void *)((u8 *)sd->data + offset), frames);
    }
    s->pw_stream_queue_buffer(s->stream, b);
    return;
  }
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

// Opens libpipewire and finds our functions; false (and nothing open) without it.
static bool ek_pw_load(ek_pw_t *s) {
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
  return true;
}

static bool ek_pw_open(ek_audio_device_t *d) {
  ek_pw_t *s = EK_PUSH(d->arena, ek_pw_t);
  if (!s) return false;
  d->state = s;
  s->d = d;
  if (!ek_pw_load(s)) return false;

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
  // target.object (PipeWire 0.3.64 and later) names the source to record; the list's ids are node names.
  c8 target[128] = {0};
  if (d->input && d->desc.device.len && d->desc.device.len < sizeof(target)) {
    EK_MEM_COPY(target, d->desc.device.data, d->desc.device.len);
  }
  struct pw_properties *props =
    d->input ? s->pw_properties_new("media.type", "Audio", "media.category", "Capture", "media.role", "Production",
                                    "node.latency", latency, "application.name", "ek",
                                    target[0] ? "target.object" : NULL, target, NULL)
             : s->pw_properties_new("media.type", "Audio", "media.category", "Playback", "media.role", "Game",
                                    "node.latency", latency, "application.name", "ek", NULL);
  s->stream = s->pw_stream_new_simple(s->pw_main_loop_get_loop(s->loop), "ek", props, &s->events, s);
  if (!s->stream) { // no PipeWire daemon
    ek_pw_destroy(s);
    return false;
  }

  u32 pod[42];
  ek_pw_format(pod, d->desc.rate, d->desc.channels);
  const struct spa_pod *params[1] = { (const struct spa_pod *)pod };
  u32 flags = EK_PW_STREAM_FLAG_AUTOCONNECT | EK_PW_STREAM_FLAG_MAP_BUFFERS;
  int direction = d->input ? EK_PW_DIRECTION_INPUT : EK_PW_DIRECTION_OUTPUT;
  if (s->pw_stream_connect(s->stream, direction, EK_PW_ID_ANY, flags, params, 1) < 0) {
    ek_pw_destroy(s);
    return false;
  }
  d->format = (ek_audio_format_t){ .rate = d->desc.rate, .period_frames = d->desc.period_frames };
  if (!ek_platform_thread_start(&d->thread, ek_pw_main, d, d->input ? "ek audio in" : "ek audio")) {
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

// ---------------------------------------------------------------------------
// Listing the sources.

typedef struct {
  ek_pw_t *pw;
  struct pw_main_loop *loop;
  struct pw_core *core;
  struct pw_proxy *registry, *metadata;
  struct spa_hook core_hook, registry_hook, metadata_hook;
  struct pw_core_events core_events;
  struct pw_registry_events registry_events;
  struct pw_metadata_events metadata_events;
  ek_audio_input_t *out;
  u32 max, count;
  int seq;
  u32 syncs;          // round trips done: the second sees the metadata's properties
  c8 default_name[128];
} ek_pw_list_t;

static const c8 *ek_pw_dict(const struct spa_dict *d, const c8 *key) {
  for (u32 i = 0; d && i < d->n_items; i++) {
    if (d->items[i].key && sp_cstr_equal(d->items[i].key, key)) return d->items[i].value;
  }
  return NULL;
}

static void ek_pw_copy(c8 *dst, u32 size, const c8 *src) {
  u32 n = 0;
  while (src && src[n] && n + 1 < size) {
    dst[n] = src[n];
    n++;
  }
  dst[n] = 0;
}

static int ek_pw_list_property(void *data, u32 subject, const c8 *key, const c8 *type, const c8 *value) {
  ek_pw_list_t *l = data;
  (void)type;
  // default.audio.source is JSON: {"name":"alsa_input...."}
  if (subject != 0 || !key || !value || !sp_cstr_equal(key, "default.audio.source")) return 0;
  const c8 *at = value;
  const c8 *field = "\"name\"";
  while (*at) {
    u32 i = 0;
    while (field[i] && at[i] == field[i]) i++;
    if (!field[i]) break;
    at++;
  }
  if (!*at) return 0;
  at += 6;
  while (*at == ' ' || *at == ':') at++;
  if (*at != '"') return 0;
  at++;
  u32 n = 0;
  while (at[n] && at[n] != '"' && n + 1 < sizeof(l->default_name)) {
    l->default_name[n] = at[n];
    n++;
  }
  l->default_name[n] = 0;
  return 0;
}

static void ek_pw_list_global(void *data, u32 id, u32 permissions, const c8 *type, u32 version,
                              const struct spa_dict *props) {
  ek_pw_list_t *l = data;
  (void)permissions, (void)version;
  if (!type) return;
  if (sp_cstr_equal(type, "PipeWire:Interface:Metadata") && !l->metadata) {
    const c8 *name = ek_pw_dict(props, "metadata.name");
    if (!name || !sp_cstr_equal(name, "default")) return;
    l->metadata = EK_PW_METHODS(l->registry, pw_registry_methods)->bind(EK_PW_OBJECT(l->registry), id, type, 3, 0);
    if (l->metadata) {
      EK_PW_METHODS(l->metadata, pw_metadata_methods)->add_listener(EK_PW_OBJECT(l->metadata), &l->metadata_hook,
                                                                    &l->metadata_events, l);
    }
    return;
  }
  if (!sp_cstr_equal(type, "PipeWire:Interface:Node") || l->count >= l->max) return;
  const c8 *klass = ek_pw_dict(props, "media.class");
  const c8 *name = ek_pw_dict(props, "node.name");
  const c8 *source = "Audio/Source"; // and Audio/Source/Virtual
  u32 i = 0;
  while (klass && source[i] && klass[i] == source[i]) i++;
  if (!klass || !name || source[i]) return;
  const c8 *label = ek_pw_dict(props, "node.description");
  if (!label) label = ek_pw_dict(props, "node.nick");
  ek_audio_input_t *in = &l->out[l->count++];
  *in = (ek_audio_input_t){0};
  ek_pw_copy(in->id, sizeof(in->id), name);
  ek_pw_copy(in->name, sizeof(in->name), label ? label : name);
}

static void ek_pw_list_done(void *data, u32 id, int seq) {
  ek_pw_list_t *l = data;
  if (id != 0 || seq != l->seq) return;
  l->syncs++;
  if (l->syncs == 1 && l->metadata) { // the metadata was bound in this round: one more for its properties
    l->seq = EK_PW_METHODS(l->core, pw_core_methods)->sync(EK_PW_OBJECT(l->core), 0, 0);
    return;
  }
  l->pw->pw_main_loop_quit(l->loop);
}

static void ek_pw_list_error(void *data, u32 id, int seq, int res, const c8 *message) {
  ek_pw_list_t *l = data;
  (void)seq, (void)res;
  if (id != 0) return; // an object's error, not the connection's
  EK_LOG(EK_LOG_INFO, "audio", "pipewire: listing the sources: {}", sp_fmt_cstr(message ? message : "?"));
  l->pw->pw_main_loop_quit(l->loop);
}

static s32 ek_pw_inputs(ek_audio_input_t *out, u32 max) {
  ek_pw_t pw = {0};
  if (!ek_pw_load(&pw)) return -1;
  ek_pw_list_t l = { .pw = &pw, .out = out, .max = max };
  l.core_events = (struct pw_core_events){ .version = 0, .done = ek_pw_list_done, .error = ek_pw_list_error };
  l.registry_events = (struct pw_registry_events){ .version = 0, .global = ek_pw_list_global };
  l.metadata_events = (struct pw_metadata_events){ .version = 0, .property = ek_pw_list_property };
  s32 result = -1;
  struct pw_context *context = NULL;
  l.loop = pw.pw_main_loop_new(NULL);
  if (l.loop) context = pw.pw_context_new(pw.pw_main_loop_get_loop(l.loop), NULL, 0);
  if (context) l.core = pw.pw_context_connect(context, NULL, 0); // NULL: no daemon
  if (l.core) {
    EK_PW_METHODS(l.core, pw_core_methods)->add_listener(EK_PW_OBJECT(l.core), &l.core_hook, &l.core_events, &l);
    l.registry = EK_PW_METHODS(l.core, pw_core_methods)->get_registry(EK_PW_OBJECT(l.core), 3, 0);
  }
  if (l.registry) {
    EK_PW_METHODS(l.registry, pw_registry_methods)->add_listener(EK_PW_OBJECT(l.registry), &l.registry_hook,
                                                                 &l.registry_events, &l);
    l.seq = EK_PW_METHODS(l.core, pw_core_methods)->sync(EK_PW_OBJECT(l.core), 0, 0);
    pw.pw_main_loop_run(l.loop); // until the last round trip is done, or the connection fails
    if (l.syncs) {
      for (u32 i = 0; i < l.count; i++) out[i].is_default = l.default_name[0] && sp_cstr_equal(out[i].id, l.default_name);
      result = (s32)l.count;
    }
  }
  if (l.metadata) pw.pw_proxy_destroy(l.metadata);
  if (l.registry) pw.pw_proxy_destroy(l.registry);
  if (l.core) pw.pw_core_disconnect(l.core);
  if (context) pw.pw_context_destroy(context);
  if (l.loop) pw.pw_main_loop_destroy(l.loop);
  ek_platform_library_close(pw.lib);
  return result;
}

static const ek_audio_backend_t ek_audio_pipewire = { "pipewire", ek_pw_open, ek_pw_close, ek_pw_inputs };
