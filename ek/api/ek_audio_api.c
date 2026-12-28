// ek.h's audio: handles, sound memory, decoding across lanes, and the wiring
// between lane 0, the mixer (audio/ek_mixer.c) and the device
// (platform/ek_platform_audio.c). Unity fragment after ek_api.c.
//
// Lane 0 owns every handle. A voice's slot comes back when the mixer reports
// its handle ended; a sound's or stream's memory comes back once the mixer
// has applied the RELEASE that stopped everything using it.

#define EK_AUDIO_SOUNDS  1024u
#define EK_AUDIO_RATE    48000u
#define EK_AUDIO_TAP_CAP 65536u // stereo s16 frames (~1.36 s at 48 kHz) for live capture audio tap

typedef struct {
  u32 handle;             // the pool's; 0: free
  ek_arena_t *arena;      // the sound's own: its samples or its file
  ek_audio_sound_t sound; // what the mixer reads
  u32 release_at;         // pushed count of its RELEASE; 0: alive
  bool dying;
} ek_audio_sound_slot_t;

typedef struct {
  u32 handle;
  ek_arena_t *arena;
  f32 *data;
  u32 capacity, channels, rate;
  u32 release_at;
  bool dying;
} ek_audio_stream_slot_t;

typedef struct {
  u32 handle;  // the pool's; 0: free
  u32 sound;   // index, for its rate (UINT32_MAX: a generator or stream)
  u32 rate;
  s32 decoder; // -1: none
  bool paused;
  s32 priority;
  u64 started; // counts plays
  bool going;  // told to stop to make room: no longer anybody's
  bool spatial;
  ek_spatial_t place;     // positional voices: where it is
  ek_spatial_mix_t heard; // what the mixer was last told
} ek_audio_voice_slot_t;

#define EK_AUDIO_RESERVE 16u // voice slots kept for the fades of those that make room

// The microphone: the input thread writes what it hears into a ring, lane 0
// takes it with ek_mic_read. Frames count up and wrap; write - read is what waits.
#define EK_MIC_RING 262144u // frames, a power of two: 5.4 s at 48 kHz

typedef struct {
  f32 *ring;                // EK_MIC_RING frames of up to 2 channels; made on the first start
  u32 channels;             // this run's
  sp_atomic_u32_t write;    // the input thread's
  sp_atomic_u32_t read;     // lane 0's
  sp_atomic_u32_t dropped;  // frames the ring had no room for
  sp_atomic_u32_t peak;     // f32 bits: the loudest sample of the latest period
  ek_audio_format_t format;
  bool open;
  u64 frames;               // read since the start
} ek_mic_t;

struct ek_audio_api {
  ek_arena_t *arena;
  ek_mixer_t *mixer;
  ek_audio_format_t format;
  bool device;   // a platform device is open
  bool offline;  // EK_AUDIO_DUMP: lane 0 mixes after each frame
  ek_pool_t sound_pool, voice_pool, bus_pool, stream_pool;
  ek_audio_sound_slot_t sounds[EK_AUDIO_SOUNDS];
  ek_audio_voice_slot_t voices[EK_MIXER_VOICES];
  ek_audio_stream_slot_t streams[EK_MIXER_STREAMS];
  ek_audio_decoder_t decoders[EK_MIXER_DECODERS];
  bool decoder_busy[EK_MIXER_DECODERS];
  f32 master_volume;
  ek_listener_t listener;
  u64 clock;       // as of this frame's start
  ek_vec2_t peak;
  u64 warned_frame;
  u64 plays;
  u32 voice_count, going_count;
  // EK_AUDIO_DUMP
  sp_str_t dump_path;
  ek_arena_t *dump;  // s16 stereo frames, appended: one reservation, so contiguous from dump_base
  s16 *dump_base;
  u64 dump_frames;
  f64 dump_carry;
  // Live capture audio tap (SPSC ring: audio thread writes, capture thread reads)
  s16 *tap_buf;
  sp_atomic_u32_t tap_active;
  sp_atomic_u32_t tap_write;
  sp_atomic_u32_t tap_read;
  ek_mic_t mic;
};

static void ek_audio_device_callback(void *user, f32 *frames, u32 count) {
  ek_audio_api_t *a = user;
  ek_mixer_render(a->mixer, frames, count);
  if (sp_atomic_u32_load(&a->tap_active, SP_ATOMIC_ACQUIRE) && a->tap_buf) {
    u32 w = sp_atomic_u32_load(&a->tap_write, SP_ATOMIC_RELAXED);
    u32 r = sp_atomic_u32_load(&a->tap_read, SP_ATOMIC_ACQUIRE);
    u32 space = EK_AUDIO_TAP_CAP - EK_MIN(w - r, EK_AUDIO_TAP_CAP);
    u32 n = EK_MIN(count, space);
    for (u32 i = 0; i < n; i++) {
      u32 idx = (w + i) & (EK_AUDIO_TAP_CAP - 1u);
      a->tap_buf[idx * 2u] = ek_audio_to_s16(frames[i * 2u]);
      a->tap_buf[idx * 2u + 1u] = ek_audio_to_s16(frames[i * 2u + 1u]);
    }
    sp_atomic_u32_store(&a->tap_write, w + n, SP_ATOMIC_RELEASE);
  }
}

// The audio state, made (and the device opened) on first use. NULL when
// there is no memory for it.
static ek_audio_api_t *ek_audio(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0 && "audio calls are lane 0");
  if (e->audio) return e->audio;
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  if (!arena) return NULL;
  ek_audio_api_t *a = EK_PUSH(arena, ek_audio_api_t);
  a->arena = arena;
  a->master_volume = 1.0f;
  a->mixer = ek_mixer_create(arena, EK_AUDIO_RATE);
  ek_pool_init(&a->sound_pool, arena, EK_AUDIO_SOUNDS);
  ek_pool_init(&a->voice_pool, arena, EK_MIXER_VOICES);
  ek_pool_init(&a->bus_pool, arena, EK_MIXER_BUSES);
  ek_pool_init(&a->stream_pool, arena, EK_MIXER_STREAMS);
  ek_pool_alloc(&a->bus_pool); // slot 0: the master
  for (u32 i = 0; i < EK_MIXER_DECODERS; i++) {
    a->decoders[i].mem = ek_arena_push(arena, EK_AUDIO_DECODER_MEMORY, 16);
    a->decoders[i].qoa_samples = ek_arena_push(arena, EK_QOA_FRAME * 2 * sizeof(s16), 16);
  }
  a->tap_buf = EK_PUSH_ARRAY(arena, s16, EK_AUDIO_TAP_CAP * 2u);
  if (e->audio_tap_wanted) sp_atomic_u32_store(&a->tap_active, 1u, SP_ATOMIC_RELEASE);
  e->audio = a;

  a->dump_path = ek_platform_env(e->platform, "EK_AUDIO_DUMP");
  // A capture from EK_CAPTURE mixes offline too: its sound track is the frames' exact share.
  bool capture = ek_platform_env(e->platform, "EK_CAPTURE").len > 0;
  if (a->dump_path.len || capture) {
    a->offline = true;
    a->dump = ek_arena_create(EK_GB(1));
    a->format = (ek_audio_format_t){ .rate = EK_AUDIO_RATE, .period_frames = 0, .backend = "dump" };
    if (a->dump_path.len) EK_LOG(EK_LOG_INFO, "audio", "mixing offline into {}", sp_fmt_str(a->dump_path));
    else EK_LOG(EK_LOG_INFO, "audio", "mixing offline for the capture");
    return a;
  }
  sp_str_t backend = ek_platform_env(e->platform, "EK_AUDIO");
  if (!backend.len && e->automation.headless) backend = sp_str_lit("null");
  ek_audio_desc_t desc = {
    .rate = EK_AUDIO_RATE,
    .period_frames = 480, // 10 ms
    .callback = ek_audio_device_callback,
    .user = a,
    .backend = backend,
  };
  a->device = ek_platform_audio_open(e->platform, &desc, &a->format);
  if (!a->device) EK_LOG(EK_LOG_INFO, "audio", "no audio device: sounds won't play");
  return a;
}

static bool ek_audio_send(ek_audio_api_t *a, const ek_mix_cmd_t *cmd) {
  if (ek_mixer_push(a->mixer, cmd)) return true;
  EK_LOG(EK_LOG_WARN, "audio", "{} commands queued in one frame: dropping more", sp_fmt_uint(EK_MIXER_COMMANDS));
  return false;
}

// Begin, lane 0: voices that ended, memory the mixer let go of, the clock.
static void ek_audio_begin(ek_t *e) {
  ek_audio_api_t *a = e->audio;
  if (!a) return;
  for (u32 i = 0; i < EK_MIXER_VOICES; i++) {
    ek_audio_voice_slot_t *v = &a->voices[i];
    if (!v->handle || ek_mixer_voice_ended(a->mixer, i) != v->handle) continue;
    if (v->decoder >= 0) a->decoder_busy[v->decoder] = false;
    ek_pool_free(&a->voice_pool, v->handle);
    a->voice_count--;
    a->going_count -= v->going;
    *v = (ek_audio_voice_slot_t){ .decoder = -1 };
  }
  u32 applied = ek_mixer_applied(a->mixer);
  bool live = a->device || a->offline;
  for (u32 i = 0; i < EK_AUDIO_SOUNDS; i++) {
    ek_audio_sound_slot_t *s = &a->sounds[i];
    if (!s->dying || (live && (s32)(applied - s->release_at) < 0)) continue;
    ek_arena_destroy(s->arena);
    ek_pool_free(&a->sound_pool, s->handle);
    *s = (ek_audio_sound_slot_t){0};
  }
  for (u32 i = 0; i < EK_MIXER_STREAMS; i++) {
    ek_audio_stream_slot_t *s = &a->streams[i];
    if (!s->dying || (live && (s32)(applied - s->release_at) < 0)) continue;
    ek_arena_destroy(s->arena);
    ek_pool_free(&a->stream_pool, s->handle);
    *s = (ek_audio_stream_slot_t){0};
  }
  a->clock = ek_mixer_clock(a->mixer);
  a->peak = (ek_vec2_t){ ek_mixer_peak(a->mixer, 0), ek_mixer_peak(a->mixer, 1) };
}

// After the game's frame, lane 0: the frame's commands go out together;
// offline, the frame's share of audio is mixed now.
static void ek_audio_end(ek_t *e) {
  ek_audio_api_t *a = e->audio;
  if (!a) return;
  for (u32 i = 0; i < EK_MIXER_VOICES; i++) { // positional voices: from where the listener ended the frame
    ek_audio_voice_slot_t *v = &a->voices[i];
    if (!v->handle || !v->spatial || v->going) continue;
    ek_spatial_mix_t mix = ek_spatial_mix(&a->listener, &v->place);
    if (EK_MEM_EQ(&mix, &v->heard, sizeof(mix))) continue;
    ek_mix_cmd_t c = { .op = EK_MIX_SPACE, .slot = (u16)i, .handle = v->handle,
                       .play = { .params = { .space_gain = mix.gain, .space_pan = mix.pan, .space_pitch = mix.pitch } } };
    if (ek_audio_send(a, &c)) v->heard = mix;
  }
  ek_mixer_publish(a->mixer);
  if (!a->offline) return;
  a->dump_carry += (f64)e->frame_dt * (f64)EK_AUDIO_RATE;
  u64 frames = (u64)a->dump_carry;
  a->dump_carry -= (f64)frames;
  f32 block[EK_MIXER_BLOCK * 2];
  while (frames) {
    u32 n = (u32)EK_MIN(frames, (u64)EK_MIXER_BLOCK);
    ek_mixer_render(a->mixer, block, n);
    s16 *out = ek_arena_push(a->dump, (u64)n * 2 * sizeof(s16), 2);
    if (!out) break;
    if (!a->dump_base) a->dump_base = out;
    for (u32 i = 0; i < n * 2; i++) out[i] = ek_audio_to_s16(block[i]);
    a->dump_frames += n;
    frames -= n;
  }
}

static void ek_audio_detach_game_callbacks(ek_t *e) {
  ek_audio_api_t *a = e->audio;
  if (!a) return;
  ek_audio_send(a, &(ek_mix_cmd_t){ .op = EK_MIX_DETACH_GAME_CBS });
  u32 target = ek_mixer_pushed(a->mixer);
  ek_mixer_publish(a->mixer);
  if (!a->device) {
    // Offline or no audio device: apply immediately if offline, nothing async running.
    return;
  }
  u64 deadline = ek_platform_time_ns() + 200000000ull;
  while ((s32)(ek_mixer_applied(a->mixer) - target) < 0 && ek_platform_time_ns() < deadline) {
    ek_platform_sleep_ns(1000000ull);
  }
}

static void ek_audio_shutdown(ek_t *e) {
  ek_audio_api_t *a = e->audio;
  if (!a) return;
  if (a->mic.open) ek_platform_audio_input_close(e->platform);
  if (a->device) ek_platform_audio_close(e->platform);
  if (a->offline && a->dump) {
    if (a->dump_path.len) {
      ek_temp_t scratch = ek_scratch_begin(NULL);
      ek_audio_encode_t how = { .format = ek_path_has_ext(a->dump_path, sp_str_lit(".mp3"))   ? EK_AUDIO_FORMAT_MP3
                                          : ek_path_has_ext(a->dump_path, sp_str_lit(".qoa")) ? EK_AUDIO_FORMAT_QOA
                                                                                               : EK_AUDIO_FORMAT_WAV };
      ek_temp_t work = ek_scratch_begin(scratch.arena);
      sp_mem_slice_t wav = ek_pcm_encode(scratch.arena, work.arena, a->dump_base, a->dump_frames, 2, EK_AUDIO_RATE, &how);
      ek_temp_end(work);
      ek_err_t err = wav.len ? ek_platform_file_write_atomic(e->platform, scratch.arena, a->dump_path, wav) : EK_ERR_OUT_OF_MEMORY;
      EK_LOG(err == EK_OK ? EK_LOG_INFO : EK_LOG_ERROR, "audio", "dump {}: {} frames, {}", sp_fmt_str(a->dump_path),
             sp_fmt_uint(a->dump_frames), sp_fmt_cstr(ek_err_name(err)));
      ek_temp_end(scratch);
    }
    ek_arena_destroy(a->dump);
  }
  for (u32 i = 0; i < EK_AUDIO_SOUNDS; i++) {
    if (a->sounds[i].arena) ek_arena_destroy(a->sounds[i].arena);
  }
  for (u32 i = 0; i < EK_MIXER_STREAMS; i++) {
    if (a->streams[i].arena) ek_arena_destroy(a->streams[i].arena);
  }
  ek_arena_destroy(a->arena);
  e->audio = NULL;
}

// ---------------------------------------------------------------------------
// Sounds

enum { EK_AUDIO_FILE_UNKNOWN = 0, EK_AUDIO_FILE_WAV, EK_AUDIO_FILE_QOA, EK_AUDIO_FILE_OGG, EK_AUDIO_FILE_MP3 };

static u32 ek_audio_file_kind(sp_mem_slice_t f) {
  if (f.len >= 12 && EK_MEM_EQ(f.data, "RIFF", 4) && EK_MEM_EQ(f.data + 8, "WAVE", 4)) return EK_AUDIO_FILE_WAV;
  if (f.len >= 8 && EK_MEM_EQ(f.data, "qoaf", 4)) return EK_AUDIO_FILE_QOA;
  if (f.len >= 4 && EK_MEM_EQ(f.data, "OggS", 4)) return EK_AUDIO_FILE_OGG;
  if (ek_mp3_is(f)) return EK_AUDIO_FILE_MP3; // last: without a tag it is only a guess from frame headers
  return EK_AUDIO_FILE_UNKNOWN;
}

// Decoding spread over the lanes: QOA by groups of frames (each frame
// decodes on its own), Vorbis and MP3 by ranges (each item opens its own
// decoder and seeks). Vorbis seeks go by the file's granule positions, and some files' don't
// match their audio (ffmpeg's -stream_loop makes such files), so every item
// after the first also decodes the EK_AUDIO_SEAM frames before its start:
// when they equal the end of the item before, every item sits where it
// should (the first starts at 0, which is always exact); when one doesn't,
// the file decodes again on one lane.
#define EK_AUDIO_QOA_FRAMES_PER_ITEM 8u
#define EK_AUDIO_SEAM 256u

typedef struct {
  sp_mem_slice_t file;
  ek_audio_info_t info;
  s16 *out;
  bool mp3;        // else Vorbis, for the fields below
  u64 chunk;       // frames per item
  u32 memory;      // a decoder's memory
  ek_mp3_table_t table;
  u64 last_frames; // what the last item really decoded (the length is an estimate)
  s16 *seams;      // EK_AUDIO_SEAM frames per item, decoded just before its start
  sp_atomic_u32_t failed;
} ek_audio_decode_job_t;

static void ek_audio_qoa_item(void *ctx, u64 index) {
  ek_audio_decode_job_t *job = ctx;
  u32 first = (u32)index * EK_AUDIO_QOA_FRAMES_PER_ITEM;
  u32 count = EK_MIN(EK_AUDIO_QOA_FRAMES_PER_ITEM, ek_qoa_frame_count(&job->info) - first);
  s16 *out = job->out + (u64)first * EK_QOA_FRAME * job->info.channels;
  if (ek_qoa_decode_frames(job->file, &job->info, first, count, out) != EK_OK) {
    sp_atomic_u32_store(&job->failed, 1, SP_ATOMIC_RELAXED);
  }
}

static void *ek_audio_job_open(const ek_audio_decode_job_t *job, ek_arena_t *arena) {
  void *mem = ek_arena_push(arena, job->memory, 16);
  return job->mp3 ? ek_mp3_open(job->file, &job->table, mem) : ek_vorbis_open(job->file, mem, job->memory);
}

static u32 ek_audio_job_read(const ek_audio_decode_job_t *job, void *decoder, s16 *out, u64 frames) {
  return job->mp3 ? ek_mp3_read(decoder, out, (u32)frames) : ek_vorbis_read(decoder, out, (u32)frames, job->info.channels);
}

static void ek_audio_range_item(void *ctx, u64 index) {
  ek_audio_decode_job_t *job = ctx;
  u64 start = index * job->chunk;
  u64 count = EK_MIN(job->chunk, job->info.frames - start);
  ek_temp_t t = ek_scratch_begin(NULL);
  void *v = ek_audio_job_open(job, t.arena);
  u32 got = 0;
  u32 ch = job->info.channels;
  u64 seam = index ? EK_AUDIO_SEAM : 0;
  if (v && (job->mp3 ? ek_mp3_seek(v, start - seam) : ek_vorbis_seek(v, start - seam)) &&
      ek_audio_job_read(job, v, job->seams + index * EK_AUDIO_SEAM * ch, seam) == seam) {
    got = ek_audio_job_read(job, v, job->out + start * ch, count);
  }
  ek_temp_end(t);
  bool last = start + count >= job->info.frames;
  if (last) job->last_frames = start + got;
  if (!got || (!last && got != count)) sp_atomic_u32_store(&job->failed, 1, SP_ATOMIC_RELAXED);
}

// A new sound slot with an arena of reserve bytes. NULL when full.
static ek_audio_sound_slot_t *ek_audio_sound_new(ek_audio_api_t *a, u64 reserve) {
  u32 handle = ek_pool_alloc(&a->sound_pool);
  if (!handle) {
    EK_LOG(EK_LOG_WARN, "audio", "all {} sound slots are in use", sp_fmt_uint(EK_AUDIO_SOUNDS));
    return NULL;
  }
  ek_audio_sound_slot_t *s = &a->sounds[ek_handle_index(handle)];
  *s = (ek_audio_sound_slot_t){ .handle = handle, .arena = ek_arena_create(reserve + EK_KB(64)) };
  if (!s->arena) {
    ek_pool_free(&a->sound_pool, handle);
    *s = (ek_audio_sound_slot_t){0};
    return NULL;
  }
  return s;
}

static void ek_audio_sound_drop(ek_audio_api_t *a, ek_audio_sound_slot_t *s) {
  ek_arena_destroy(s->arena);
  ek_pool_free(&a->sound_pool, s->handle);
  *s = (ek_audio_sound_slot_t){0};
}

// A sound from a whole file (name: for logs).
static ek_sound_t ek_audio_sound_from_file(ek_t *e, sp_mem_slice_t file, const ek_sound_desc_t *desc, sp_str_t name) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a) return (ek_sound_t){0};
  u32 kind = ek_audio_file_kind(file);
  if (!kind) {
    EK_LOG(EK_LOG_WARN, "audio", "{}: not WAV, QOA, Ogg Vorbis or MP3", sp_fmt_str(name));
    return (ek_sound_t){0};
  }
  u64 start_ns = ek_platform_time_ns();
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_audio_info_t info = {0};
  u32 memory = 0;
  ek_err_t err = EK_OK;
  if (kind == EK_AUDIO_FILE_QOA) err = ek_qoa_info(file, &info);
  if (kind == EK_AUDIO_FILE_OGG) err = ek_vorbis_info(file, scratch.arena, &info, &memory);
  if (kind == EK_AUDIO_FILE_MP3) {
    memory = EK_MP3_MEMORY;
    err = ek_mp3_info(scratch.arena, file, &info);
  }
  bool stream = desc && desc->stream && kind != EK_AUDIO_FILE_WAV && err == EK_OK;
  if (stream && memory > EK_AUDIO_DECODER_MEMORY) {
    EK_LOG(EK_LOG_WARN, "audio", "{}: its decoder needs {} KB, more than a streamed voice has; decoding it now",
           sp_fmt_str(name), sp_fmt_uint(memory / 1024));
    stream = false;
  }
  ek_audio_sound_slot_t *s = NULL;
  u32 lanes = 1;
  if (err != EK_OK) {
    // reported below
  } else if (stream) {
    u32 points = (u32)EK_CLAMP(info.frames * 2u / info.rate, 16u, 8192u); // one each half second
    s = ek_audio_sound_new(a, file.len + (kind == EK_AUDIO_FILE_MP3 ? (u64)points * sizeof(ek_mp3_seek_t) : 0u));
    u8 *copy = s ? ek_arena_push(s->arena, file.len, 16) : NULL;
    if (copy) {
      EK_MEM_COPY(copy, file.data, file.len);
      s->sound = (ek_audio_sound_t){ .codec = kind == EK_AUDIO_FILE_QOA ? EK_AUDIO_QOA : kind == EK_AUDIO_FILE_MP3 ? EK_AUDIO_MP3 : EK_AUDIO_VORBIS,
                                     .info = info, .file = { .data = copy, .len = file.len } };
      if (kind == EK_AUDIO_FILE_MP3) s->sound.table = ek_mp3_seek_table(s->arena, scratch.arena, s->sound.file, points);
    } else {
      err = EK_ERR_OUT_OF_MEMORY;
    }
  } else if (kind == EK_AUDIO_FILE_WAV) {
    s = ek_audio_sound_new(a, file.len * 2); // 8-bit WAV doubles; more channels than 2 shrink
    s16 *pcm = NULL;
    err = s ? ek_wav_decode(s->arena, scratch.arena, file, &info, &pcm) : EK_ERR_OUT_OF_MEMORY;
    if (err == EK_OK) s->sound = (ek_audio_sound_t){ .codec = EK_AUDIO_PCM16, .info = info, .pcm = pcm };
  } else {
    // QOA decodes whole frames, so it may write up to a frame past the end.
    u64 frames = kind == EK_AUDIO_FILE_QOA ? (u64)ek_qoa_frame_count(&info) * EK_QOA_FRAME : info.frames;
    u64 bytes = 0;
    if (!ek_mul_ok(frames, (u64)info.channels * sizeof(s16), &bytes)) err = EK_ERR_INVALID_DATA;
    if (err == EK_OK) s = ek_audio_sound_new(a, bytes);
    ek_audio_decode_job_t job = { .file = file, .info = info, .memory = memory, .mp3 = kind == EK_AUDIO_FILE_MP3 };
    job.out = s ? ek_arena_push(s->arena, bytes, 16) : NULL;
    if (err == EK_OK && !job.out) err = EK_ERR_OUT_OF_MEMORY;
    if (err == EK_OK) {
      lanes = ek_lane_count();
      u64 items;
      if (kind == EK_AUDIO_FILE_QOA) {
        items = (ek_qoa_frame_count(&info) + EK_AUDIO_QOA_FRAMES_PER_ITEM - 1) / EK_AUDIO_QOA_FRAMES_PER_ITEM;
        ek_lane_assist(ek_audio_qoa_item, &job, items);
      } else {
        // Two items per lane, each at least two seconds: a decoder's setup isn't free.
        job.chunk = EK_MAX(info.frames / ((u64)lanes * 2u) + 1u, (u64)info.rate * 2u);
        items = (info.frames + job.chunk - 1) / job.chunk;
        if (job.mp3 && items > 1) job.table = ek_mp3_seek_table(scratch.arena, scratch.arena, file, (u32)EK_MIN(items * 8u, 4096u));
        job.seams = ek_arena_push(scratch.arena, items * EK_AUDIO_SEAM * info.channels * sizeof(s16), 16);
        if (job.seams) ek_lane_assist(ek_audio_range_item, &job, items);
        bool seamless = job.seams && !sp_atomic_u32_load(&job.failed, SP_ATOMIC_RELAXED);
        for (u64 k = 1; k < items && seamless; k++) {
          const s16 *before = job.out + (k * job.chunk - EK_AUDIO_SEAM) * info.channels;
          seamless = EK_MEM_EQ(job.seams + k * EK_AUDIO_SEAM * info.channels, before,
                                       EK_AUDIO_SEAM * info.channels * sizeof(s16));
        }
        if (seamless) {
          info.frames = job.last_frames;
        } else { // seek points that don't match the audio: one decoder, start to end
          EK_LOG(EK_LOG_INFO, "audio", "{}: its seek points don't match its audio; decoding on one lane", sp_fmt_str(name));
          void *v = ek_audio_job_open(&job, scratch.arena);
          info.frames = v ? ek_audio_job_read(&job, v, job.out, info.frames) : 0;
          sp_atomic_u32_store(&job.failed, info.frames ? 0u : 1u, SP_ATOMIC_RELAXED);
          items = 1;
        }
      }
      lanes = (u32)EK_MIN((u64)lanes, items);
      if (sp_atomic_u32_load(&job.failed, SP_ATOMIC_RELAXED)) err = EK_ERR_INVALID_DATA;
    }
    if (err == EK_OK) s->sound = (ek_audio_sound_t){ .codec = EK_AUDIO_PCM16, .info = info, .pcm = job.out };
  }
  ek_temp_end(scratch);
  if (err != EK_OK) {
    EK_LOG(EK_LOG_WARN, "audio", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
    if (s) ek_audio_sound_drop(a, s);
    return (ek_sound_t){0};
  }
  EK_LOG(EK_LOG_DEBUG, "audio", "{}: {} s, {} Hz, {} channels, {} in {} ms ({} lanes)", sp_fmt_str(name),
         sp_fmt_float((f64)info.frames / (f64)info.rate), sp_fmt_uint(info.rate), sp_fmt_uint(info.channels),
         sp_fmt_cstr(stream ? "streamed" : "decoded"), sp_fmt_float((f64)(ek_platform_time_ns() - start_ns) * 1e-6),
         sp_fmt_uint(lanes));
  return (ek_sound_t){ s->handle };
}

ek_sound_t ek_sound_load(ek_t *e, const char *path) {
  return ek_sound_load_pro(e, path, NULL);
}

static ek_sound_t ek_sound_load_raw(ek_t *e, const char *path, const ek_sound_desc_t *desc) {
  EK_ASSERT(ek_lane_idx() == 0);
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  ek_temp_t file_scope = ek_scratch_begin(NULL);
  sp_mem_slice_t file;
  ek_err_t err = ek_platform_read_data(e->platform, file_scope.arena, name, &file);
  ek_sound_t sound = {0};
  if (err == EK_OK) {
    sound = ek_audio_sound_from_file(e, file, desc, name);
  } else {
    EK_LOG(EK_LOG_WARN, "audio", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
  }
  ek_temp_end(file_scope);
  return sound;
}

ek_sound_t ek_sound_load_pro(ek_t *e, const char *path, const ek_sound_desc_t *desc) {
  ek_sound_t sound = ek_sound_load_raw(e, path, desc);
  if (sound.v && path) ek_reload_watch_sound(e, sound.v, sp_cstr_as_str(path), desc);
  return sound;
}

ek_sound_t ek_sound_load_memory(ek_t *e, const void *data, u64 size, const ek_sound_desc_t *desc) {
  return ek_audio_sound_from_file(e, (sp_mem_slice_t){ .data = (u8 *)data, .len = size }, desc, sp_str_lit("(memory)"));
}

ek_sound_t ek_sound_create(ek_t *e, const f32 *frames, u64 count, u32 channels, u32 rate) {
  ek_audio_api_t *a = ek_audio(e);
  u64 bytes = 0;
  if (!a || !frames || !count || !rate || (channels != 1 && channels != 2) ||
      !ek_mul_ok(count, (u64)channels * sizeof(s16), &bytes)) {
    return (ek_sound_t){0};
  }
  ek_audio_sound_slot_t *s = ek_audio_sound_new(a, bytes);
  s16 *pcm = s ? ek_arena_push(s->arena, bytes, 16) : NULL;
  if (!pcm) {
    if (s) ek_audio_sound_drop(a, s);
    return (ek_sound_t){0};
  }
  for (u64 i = 0; i < count * channels; i++) pcm[i] = ek_audio_to_s16(frames[i]);
  s->sound = (ek_audio_sound_t){ .codec = EK_AUDIO_PCM16, .info = { channels, rate, count }, .pcm = pcm };
  return (ek_sound_t){ s->handle };
}

sp_mem_slice_t ek_audio_encode(ek_t *e, ek_arena_t *arena, const f32 *frames, u64 count, u32 channels, u32 rate,
                               const ek_audio_encode_t *how) {
  (void)e;
  u64 bytes = 0;
  if (!frames || !count || (channels != 1 && channels != 2) || !ek_mul_ok(count, (u64)channels * sizeof(s16), &bytes)) return (sp_mem_slice_t){0};
  ek_temp_t scratch = ek_scratch_begin(arena);
  // Written in full below. A long take may not fit the lane's scratch: say so rather than stop.
  s16 *pcm = ek_arena_try_push(scratch.arena, bytes, 16, false);
  if (!pcm) {
    EK_LOG(EK_LOG_WARN, "audio", "{} frames are too many to encode at once", sp_fmt_uint(count));
    ek_temp_end(scratch);
    return (sp_mem_slice_t){0};
  }
  for (u64 i = 0; i < count * channels; i++) pcm[i] = ek_audio_to_s16(frames[i]);
  sp_mem_slice_t out = ek_pcm_encode(arena, scratch.arena, pcm, count, channels, rate, how);
  if (!out.len) EK_LOG(EK_LOG_WARN, "audio", "can't encode {} frames at {} Hz", sp_fmt_uint(count), sp_fmt_uint(rate));
  ek_temp_end(scratch);
  return out;
}

static ek_audio_sound_slot_t *ek_audio_sound(ek_audio_api_t *a, ek_sound_t sound) {
  if (!sound.v || !ek_pool_alive(&a->sound_pool, sound.v)) return NULL;
  ek_audio_sound_slot_t *s = &a->sounds[ek_handle_index(sound.v)];
  return s->dying ? NULL : s;
}

sp_mem_slice_t ek_sound_encode(ek_t *e, ek_arena_t *arena, ek_sound_t sound, const ek_audio_encode_t *how) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_sound_slot_t *s = a ? ek_audio_sound(a, sound) : NULL;
  if (!s) return (sp_mem_slice_t){0};
  ek_audio_info_t info = s->sound.info;
  ek_temp_t scratch = ek_scratch_begin(arena);
  const s16 *pcm = s->sound.pcm;
  if (!pcm) { // streamed: decoded now
    ek_audio_decoder_t d = { .mem = ek_arena_push(scratch.arena, EK_AUDIO_DECODER_MEMORY, 16),
                             .qoa_samples = ek_arena_push(scratch.arena, EK_QOA_FRAME * 2 * sizeof(s16), 16) };
    s16 *all = ek_arena_push(scratch.arena, info.frames * info.channels * sizeof(s16), 16);
    u64 got = 0;
    for (u32 n = 1; all && n && got < info.frames && (got || ek_audio_decoder_start(&d, &s->sound)); got += n) {
      n = ek_audio_decoder_read(&d, all + got * info.channels, (u32)EK_MIN(info.frames - got, (u64)65536));
    }
    info.frames = got;
    pcm = all;
  }
  sp_mem_slice_t out = ek_pcm_encode(arena, scratch.arena, pcm, info.frames, info.channels, info.rate, how);
  if (!out.len) EK_LOG(EK_LOG_WARN, "audio", "can't encode a sound of {} frames at {} Hz", sp_fmt_uint(info.frames), sp_fmt_uint(info.rate));
  ek_temp_end(scratch);
  return out;
}

void ek_sound_unload(ek_t *e, ek_sound_t sound) {
  ek_reload_unwatch_sound(e, sound.v);
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_sound_slot_t *s = a ? ek_audio_sound(a, sound) : NULL;
  if (!s) return;
  ek_mix_cmd_t c = { .op = EK_MIX_RELEASE, .source = EK_MIX_SOURCE_SOUND, .release = &s->sound };
  while (!ek_audio_send(a, &c)) { // the release must go out: its memory waits on it
    ek_mixer_publish(a->mixer);
    ek_platform_sleep_ns(1000000);
  }
  s->dying = true;
  s->release_at = ek_mixer_pushed(a->mixer);
}

ek_sound_info_t ek_sound_info(ek_t *e, ek_sound_t sound) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_sound_slot_t *s = a ? ek_audio_sound(a, sound) : NULL;
  if (!s) return (ek_sound_info_t){0};
  const ek_audio_info_t *i = &s->sound.info;
  return (ek_sound_info_t){ .frames = i->frames, .rate = i->rate, .channels = i->channels,
                            .seconds = (f32)((f64)i->frames / (f64)i->rate), .streamed = s->sound.codec != EK_AUDIO_PCM16 };
}

// ---------------------------------------------------------------------------
// Voices

static u16 ek_audio_bus_slot(ek_audio_api_t *a, ek_bus_t bus) {
  return bus.v && ek_pool_alive(&a->bus_pool, bus.v) ? (u16)ek_handle_index(bus.v) : 0;
}

static ek_mix_play_t ek_audio_params(ek_audio_api_t *a, const ek_play_t *play, u32 rate) {
  ek_play_t p = play ? *play : (ek_play_t){0};
  ek_spatial_mix_t space = p.spatial ? ek_spatial_mix(&a->listener, p.spatial) : (ek_spatial_mix_t){ 1.0f, 0.0f, 1.0f };
  return (ek_mix_play_t){
    .gain = p.volume == 0.0f ? 1.0f : p.volume,
    .pan = p.pan,
    .pitch = p.pitch == 0.0f ? 1.0f : p.pitch,
    .loop = p.loop,
    .paused = p.paused,
    .bus = ek_audio_bus_slot(a, p.bus),
    .start = (u64)((f64)EK_MAX(p.start, 0.0f) * (f64)rate),
    .loop_start = (u64)((f64)EK_MAX(p.loop_start, 0.0f) * (f64)rate),
    .loop_end = (u64)((f64)EK_MAX(p.loop_end, 0.0f) * (f64)rate),
    .at = p.at,
    .fade_in = (u32)((f64)EK_MAX(p.fade_in, 0.0f) * EK_AUDIO_RATE),
    .priority = p.priority,
    .spatial = p.spatial != NULL,
    .space_gain = space.gain,
    .space_pan = space.pan,
    .space_pitch = space.pitch,
  };
}

// Stops the voice that matters least, to make room for one of this priority. False: none matters as little.
static bool ek_audio_make_room(ek_audio_api_t *a, s32 priority) {
  ek_audio_voice_slot_t *least = NULL;
  for (u32 i = 0; i < EK_MIXER_VOICES; i++) {
    ek_audio_voice_slot_t *v = &a->voices[i];
    if (!v->handle || v->going || v->priority > priority) continue;
    if (!least || v->priority < least->priority || (v->priority == least->priority && v->started < least->started)) least = v;
  }
  if (!least) return false;
  ek_mix_cmd_t c = { .op = EK_MIX_STOP, .slot = (u16)ek_handle_index(least->handle), .handle = least->handle };
  if (!ek_audio_send(a, &c)) return false;
  least->going = true;
  a->going_count++;
  return true;
}

// Takes a voice slot and sends the play; 0 when it can't.
static ek_voice_t ek_audio_voice_start(ek_t *e, ek_audio_api_t *a, ek_mix_cmd_t cmd, u32 sound, u32 rate, s32 decoder,
                                       const ek_play_t *play) {
  bool room = a->voice_count < EK_MIXER_VOICES; // a slot that a fade isn't still using
  if (room) room = a->voice_count - a->going_count < EK_MIXER_VOICES - EK_AUDIO_RESERVE || ek_audio_make_room(a, cmd.play.params.priority);
  u32 handle = room ? ek_pool_alloc(&a->voice_pool) : 0u;
  if (!handle) {
    if (a->warned_frame != e->frame_index) {
      EK_LOG(EK_LOG_WARN, "audio", "{} voices are playing and none can give way; not starting another", sp_fmt_uint(a->voice_count));
      a->warned_frame = e->frame_index;
    }
    if (decoder >= 0) a->decoder_busy[decoder] = false;
    return (ek_voice_t){0};
  }
  u32 slot = ek_handle_index(handle);
  cmd.op = EK_MIX_PLAY;
  cmd.slot = (u16)slot;
  cmd.handle = handle;
  if (!ek_audio_send(a, &cmd)) {
    ek_pool_free(&a->voice_pool, handle);
    if (decoder >= 0) a->decoder_busy[decoder] = false;
    return (ek_voice_t){0};
  }
  a->voices[slot] = (ek_audio_voice_slot_t){ .handle = handle, .sound = sound, .rate = rate, .decoder = decoder,
                                             .paused = cmd.play.params.paused, .priority = cmd.play.params.priority,
                                             .started = ++a->plays };
  if (play && play->spatial) {
    const ek_mix_play_t *p = &cmd.play.params;
    a->voices[slot].spatial = true;
    a->voices[slot].place = *play->spatial;
    a->voices[slot].heard = (ek_spatial_mix_t){ p->space_gain, p->space_pan, p->space_pitch };
  }
  a->voice_count++;
  return (ek_voice_t){ handle };
}

void ek_listener_set(ek_t *e, const ek_listener_t *listener) {
  ek_audio_api_t *a = ek_audio(e);
  if (a) a->listener = listener ? *listener : (ek_listener_t){0};
}

ek_voice_t ek_sound_play_at(ek_t *e, ek_sound_t sound, ek_vec3_t position) {
  return ek_sound_play_pro(e, sound, &(ek_play_t){ .spatial = &(ek_spatial_t){ .position = position } });
}

ek_voice_t ek_sound_play(ek_t *e, ek_sound_t sound) {
  return ek_sound_play_pro(e, sound, NULL);
}

ek_voice_t ek_sound_play_pro(ek_t *e, ek_sound_t sound, const ek_play_t *play) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_sound_slot_t *s = a ? ek_audio_sound(a, sound) : NULL;
  if (!s) return (ek_voice_t){0};
  ek_mix_cmd_t cmd = { .source = EK_MIX_SOURCE_SOUND,
                       .play = { .sound = &s->sound, .params = ek_audio_params(a, play, s->sound.info.rate) } };
  s32 decoder = -1;
  if (s->sound.codec != EK_AUDIO_PCM16) {
    for (u32 i = 0; i < EK_MIXER_DECODERS && decoder < 0; i++) {
      if (!a->decoder_busy[i]) decoder = (s32)i;
    }
    if (decoder < 0) {
      EK_LOG(EK_LOG_WARN, "audio", "all {} streamed voices are playing; not starting another",
             sp_fmt_uint(EK_MIXER_DECODERS));
      return (ek_voice_t){0};
    }
    // Vorbis's setup is the slow part of a stream: it runs here, not on the audio thread.
    if (!ek_audio_decoder_start(&a->decoders[decoder], &s->sound)) return (ek_voice_t){0};
    a->decoder_busy[decoder] = true;
    cmd.play.decoder = &a->decoders[decoder];
  }
  return ek_audio_voice_start(e, a, cmd, ek_handle_index(sound.v), s->sound.info.rate, decoder, play);
}

static ek_audio_voice_slot_t *ek_audio_voice(ek_audio_api_t *a, ek_voice_t voice) {
  if (!a || !voice.v) return NULL;
  u32 slot = ek_handle_index(voice.v);
  if (slot >= EK_MIXER_VOICES || a->voices[slot].handle != voice.v || a->voices[slot].going) return NULL;
  if (ek_mixer_voice_ended(a->mixer, slot) == voice.v) return NULL; // ended since the frame began
  return &a->voices[slot];
}

static void ek_audio_voice_cmd(ek_t *e, ek_voice_t voice, ek_mix_op_t op, f32 value, u32 ramp, u64 frame) {
  ek_audio_api_t *a = ek_audio(e);
  if (!ek_audio_voice(a, voice)) return;
  ek_mix_cmd_t c = { .op = (u8)op, .slot = (u16)ek_handle_index(voice.v), .handle = voice.v, .value = value,
                     .ramp = ramp, .frame = frame };
  ek_audio_send(a, &c);
}

static u32 ek_audio_frames(f32 seconds) {
  return (u32)((f64)EK_MAX(seconds, 0.0f) * EK_AUDIO_RATE);
}

void ek_voice_stop(ek_t *e, ek_voice_t voice) {
  ek_audio_voice_cmd(e, voice, EK_MIX_STOP, 0.0f, 0, 0);
}

void ek_voice_pause(ek_t *e, ek_voice_t voice) {
  ek_audio_voice_slot_t *v = ek_audio_voice(ek_audio(e), voice);
  if (v) v->paused = true;
  ek_audio_voice_cmd(e, voice, EK_MIX_PAUSE, 0.0f, 0, 0);
}

void ek_voice_resume(ek_t *e, ek_voice_t voice) {
  ek_audio_voice_slot_t *v = ek_audio_voice(ek_audio(e), voice);
  if (v) v->paused = false;
  ek_audio_voice_cmd(e, voice, EK_MIX_RESUME, 0.0f, 0, 0);
}

void ek_voice_set_volume(ek_t *e, ek_voice_t voice, f32 volume) {
  ek_audio_voice_cmd(e, voice, EK_MIX_GAIN, volume, 0, 0);
}

void ek_voice_fade(ek_t *e, ek_voice_t voice, f32 volume, f32 seconds) {
  ek_audio_voice_cmd(e, voice, EK_MIX_GAIN, volume, EK_MAX(ek_audio_frames(seconds), 1u), 0);
}

void ek_voice_fade_out(ek_t *e, ek_voice_t voice, f32 seconds) {
  ek_audio_voice_cmd(e, voice, EK_MIX_STOP, 0.0f, EK_MAX(ek_audio_frames(seconds), 1u), 0);
}

void ek_voice_set_pan(ek_t *e, ek_voice_t voice, f32 pan) {
  ek_audio_voice_cmd(e, voice, EK_MIX_PAN, pan, 0, 0);
}

void ek_voice_set_pitch(ek_t *e, ek_voice_t voice, f32 pitch) {
  ek_audio_voice_cmd(e, voice, EK_MIX_PITCH, pitch > 0.0f ? pitch : 1.0f, 0, 0);
}

void ek_voice_set_spatial(ek_t *e, ek_voice_t voice, const ek_spatial_t *spatial) {
  ek_audio_voice_slot_t *v = ek_audio_voice(ek_audio(e), voice);
  if (!v) return;
  v->spatial = true; // the mixer hears of it as the frame ends (ek_audio_end)
  v->place = *spatial;
}

void ek_voice_set_loop(ek_t *e, ek_voice_t voice, bool loop) {
  ek_audio_voice_cmd(e, voice, EK_MIX_LOOP, loop ? 1.0f : 0.0f, 0, 0);
}

void ek_voice_seek(ek_t *e, ek_voice_t voice, f32 seconds) {
  ek_audio_voice_slot_t *v = ek_audio_voice(ek_audio(e), voice);
  if (v) ek_audio_voice_cmd(e, voice, EK_MIX_SEEK, 0.0f, 0, (u64)((f64)EK_MAX(seconds, 0.0f) * (f64)v->rate));
}

bool ek_voice_playing(ek_t *e, ek_voice_t voice) {
  ek_audio_voice_slot_t *v = ek_audio_voice(ek_audio(e), voice);
  return v && !v->paused;
}

bool ek_voice_paused(ek_t *e, ek_voice_t voice) {
  ek_audio_voice_slot_t *v = ek_audio_voice(ek_audio(e), voice);
  return v && v->paused;
}

f32 ek_voice_time(ek_t *e, ek_voice_t voice) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_voice_slot_t *v = ek_audio_voice(a, voice);
  if (!v || !v->rate) return 0.0f;
  return (f32)((f64)ek_mixer_voice_frame(a->mixer, ek_handle_index(voice.v)) / (f64)v->rate);
}

// ---------------------------------------------------------------------------
// Buses and the master

static void ek_audio_bus_cmd(ek_t *e, ek_bus_t bus, ek_mix_cmd_t c) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || (bus.v && !ek_pool_alive(&a->bus_pool, bus.v))) return;
  c.slot = (u16)(bus.v ? ek_handle_index(bus.v) : 0);
  ek_audio_send(a, &c);
}

ek_bus_t ek_bus_create(ek_t *e, ek_bus_t parent) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a) return (ek_bus_t){0};
  u32 handle = ek_pool_alloc(&a->bus_pool);
  if (!handle) {
    EK_LOG(EK_LOG_WARN, "audio", "all {} buses are in use", sp_fmt_uint(EK_MIXER_BUSES - 1u));
    return (ek_bus_t){0};
  }
  ek_mix_cmd_t c = { .op = EK_MIX_BUS, .slot = (u16)ek_handle_index(handle), .handle = ek_audio_bus_slot(a, parent) };
  if (!ek_audio_send(a, &c)) {
    ek_pool_free(&a->bus_pool, handle);
    return (ek_bus_t){0};
  }
  return (ek_bus_t){ handle };
}

void ek_bus_destroy(ek_t *e, ek_bus_t bus) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !bus.v || !ek_pool_alive(&a->bus_pool, bus.v)) return;
  ek_audio_bus_cmd(e, bus, (ek_mix_cmd_t){ .op = EK_MIX_BUS_REMOVE });
  ek_pool_free(&a->bus_pool, bus.v); // commands stay in order: a new bus in this slot comes after the removal
}

void ek_bus_set_volume(ek_t *e, ek_bus_t bus, f32 volume) {
  ek_audio_bus_cmd(e, bus, (ek_mix_cmd_t){ .op = EK_MIX_BUS_GAIN, .value = volume });
}

void ek_bus_fade(ek_t *e, ek_bus_t bus, f32 volume, f32 seconds) {
  ek_audio_bus_cmd(e, bus, (ek_mix_cmd_t){ .op = EK_MIX_BUS_GAIN, .value = volume,
                                           .ramp = EK_MAX(ek_audio_frames(seconds), 1u) });
}

void ek_bus_set_mute(ek_t *e, ek_bus_t bus, bool mute) {
  ek_audio_bus_cmd(e, bus, (ek_mix_cmd_t){ .op = EK_MIX_BUS_MUTE, .value = mute ? 1.0f : 0.0f });
}

void ek_bus_set_lowpass(ek_t *e, ek_bus_t bus, f32 hz) {
  ek_audio_bus_cmd(e, bus, (ek_mix_cmd_t){ .op = EK_MIX_BUS_LOWPASS, .value = hz });
}

void ek_bus_set_effect(ek_t *e, ek_bus_t bus, ek_audio_fn_t *fn, void *user) {
  bool game_cb = fn != NULL && fn != ek_fx_process;
  ek_audio_bus_cmd(e, bus, (ek_mix_cmd_t){ .op = EK_MIX_BUS_EFFECT, .effect = { fn, user, game_cb } });
}

void ek_bus_set_fx(ek_t *e, ek_bus_t bus, ek_fx_t *fx) {
  ek_bus_set_effect(e, bus, fx ? ek_fx_process : NULL, fx);
}

void ek_audio_set_volume(ek_t *e, f32 volume) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a) return;
  a->master_volume = volume;
  ek_bus_set_volume(e, (ek_bus_t){0}, volume);
}

f32 ek_audio_volume(ek_t *e) {
  ek_audio_api_t *a = ek_audio(e);
  return a ? a->master_volume : 0.0f;
}

// ---------------------------------------------------------------------------
// Generators and streams

ek_voice_t ek_audio_play_fn(ek_t *e, ek_audio_fn_t *fn, void *user, const ek_play_t *play) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !fn) return (ek_voice_t){0};
  bool game_cb = fn != ek_synth_process;
  ek_mix_cmd_t cmd = { .source = EK_MIX_SOURCE_FN,
                       .play = { .fn = fn, .user = user, .game_cb = game_cb, .params = ek_audio_params(a, play, EK_AUDIO_RATE) } };
  return ek_audio_voice_start(e, a, cmd, UINT32_MAX, EK_AUDIO_RATE, -1, play);
}

ek_voice_t ek_synth_play(ek_t *e, ek_synth_t *synth, const ek_play_t *play) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !synth) return (ek_voice_t){0};
  ek_play_t p = play ? *play : (ek_play_t){0};
  // Far enough ahead that the mixer can't be past it: the status is a frame old, and a period may be mixed already.
  p.at = EK_MAX(p.at, ek_mixer_clock(a->mixer) + 4096u);
  ek_synth_start_at(synth, p.at);
  return ek_audio_play_fn(e, ek_synth_process, synth, &p);
}

static ek_audio_stream_slot_t *ek_audio_stream(ek_audio_api_t *a, ek_stream_t stream) {
  if (!a || !stream.v || !ek_pool_alive(&a->stream_pool, stream.v)) return NULL;
  ek_audio_stream_slot_t *s = &a->streams[ek_handle_index(stream.v)];
  return s->dying ? NULL : s;
}

ek_stream_t ek_stream_create(ek_t *e, u32 channels, u32 rate, u32 frames) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || (channels != 1 && channels != 2) || !rate || !frames || frames > (1u << 24)) return (ek_stream_t){0};
  u32 handle = ek_pool_alloc(&a->stream_pool);
  if (!handle) {
    EK_LOG(EK_LOG_WARN, "audio", "all {} streams are in use", sp_fmt_uint(EK_MIXER_STREAMS));
    return (ek_stream_t){0};
  }
  u32 slot = ek_handle_index(handle);
  u32 capacity = 256;
  while (capacity < frames) capacity *= 2;
  ek_audio_stream_slot_t *s = &a->streams[slot];
  u64 bytes = (u64)capacity * channels * sizeof(f32);
  *s = (ek_audio_stream_slot_t){ .handle = handle, .arena = ek_arena_create(bytes + EK_KB(64)), .capacity = capacity,
                                 .channels = channels, .rate = rate };
  s->data = s->arena ? ek_arena_push(s->arena, bytes, 16) : NULL;
  // Nothing reads this ring now (a released one is done): start it empty.
  ek_mix_stream_t *ring = ek_mixer_stream(a->mixer, slot);
  sp_atomic_u32_store(&ring->write, sp_atomic_u32_load(&ring->read, SP_ATOMIC_ACQUIRE), SP_ATOMIC_RELEASE);
  ek_mix_cmd_t c = { .op = EK_MIX_STREAM, .slot = (u16)slot,
                     .stream = { .data = s->data, .capacity = capacity, .channels = channels, .rate = rate } };
  if (!s->data || !ek_audio_send(a, &c)) {
    if (s->arena) ek_arena_destroy(s->arena);
    ek_pool_free(&a->stream_pool, handle);
    *s = (ek_audio_stream_slot_t){0};
    return (ek_stream_t){0};
  }
  return (ek_stream_t){ handle };
}

u32 ek_stream_space(ek_t *e, ek_stream_t stream) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_stream_slot_t *s = ek_audio_stream(a, stream);
  if (!s) return 0;
  ek_mix_stream_t *ring = ek_mixer_stream(a->mixer, ek_handle_index(stream.v));
  u32 used = sp_atomic_u32_load(&ring->write, SP_ATOMIC_RELAXED) - sp_atomic_u32_load(&ring->read, SP_ATOMIC_ACQUIRE);
  return s->capacity - EK_MIN(used, s->capacity);
}

u32 ek_stream_write(ek_t *e, ek_stream_t stream, const f32 *frames, u32 count) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_stream_slot_t *s = ek_audio_stream(a, stream);
  if (!s || !frames) return 0;
  u32 n = EK_MIN(count, ek_stream_space(e, stream));
  ek_mix_stream_t *ring = ek_mixer_stream(a->mixer, ek_handle_index(stream.v));
  u32 write = sp_atomic_u32_load(&ring->write, SP_ATOMIC_RELAXED);
  for (u32 i = 0; i < n; i++) {
    f32 *dst = s->data + (u64)((write + i) & (s->capacity - 1u)) * s->channels;
    dst[0] = frames[(u64)i * s->channels];
    if (s->channels == 2) dst[1] = frames[(u64)i * 2 + 1];
  }
  sp_atomic_u32_store(&ring->write, write + n, SP_ATOMIC_RELEASE);
  return n;
}

ek_voice_t ek_stream_play(ek_t *e, ek_stream_t stream, const ek_play_t *play) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_stream_slot_t *s = ek_audio_stream(a, stream);
  if (!s) return (ek_voice_t){0};
  ek_mix_cmd_t cmd = { .source = EK_MIX_SOURCE_STREAM,
                       .play = { .stream = ek_handle_index(stream.v), .params = ek_audio_params(a, play, s->rate) } };
  return ek_audio_voice_start(e, a, cmd, UINT32_MAX, s->rate, -1, play);
}

void ek_stream_destroy(ek_t *e, ek_stream_t stream) {
  ek_audio_api_t *a = ek_audio(e);
  ek_audio_stream_slot_t *s = ek_audio_stream(a, stream);
  if (!s) return;
  ek_mix_cmd_t c = { .op = EK_MIX_RELEASE, .source = EK_MIX_SOURCE_STREAM, .release = s->data };
  while (!ek_audio_send(a, &c)) {
    ek_mixer_publish(a->mixer);
    ek_platform_sleep_ns(1000000);
  }
  s->dying = true;
  s->release_at = ek_mixer_pushed(a->mixer);
}

// ---------------------------------------------------------------------------
// The device

bool ek_audio_ready(ek_t *e) {
  ek_audio_api_t *a = ek_audio(e);
  return a && (a->device || a->offline);
}

u32 ek_audio_rate(ek_t *e) {
  (void)e;
  return EK_AUDIO_RATE;
}

u64 ek_audio_clock(ek_t *e) {
  ek_audio_api_t *a = ek_audio(e);
  return a ? a->clock : 0;
}

ek_vec2_t ek_audio_peak(ek_t *e) {
  ek_audio_api_t *a = ek_audio(e);
  return a ? a->peak : (ek_vec2_t){0};
}

#if !defined(EK_NO_VIDEO)
// Live capture audio tap helpers (called by ek_capture_api.c).
static void ek_audio_tap_start(ek_t *e) {
  e->audio_tap_wanted = true;
  ek_audio_api_t *a = e->audio;
  if (!a || a->offline) return;
  u32 w = sp_atomic_u32_load(&a->tap_write, SP_ATOMIC_ACQUIRE);
  sp_atomic_u32_store(&a->tap_read, w, SP_ATOMIC_RELEASE);
  sp_atomic_u32_store(&a->tap_active, 1u, SP_ATOMIC_RELEASE);
}

static void ek_audio_tap_stop(ek_t *e) {
  e->audio_tap_wanted = false;
  if (e->audio) sp_atomic_u32_store(&e->audio->tap_active, 0u, SP_ATOMIC_RELEASE);
}

static u32 ek_audio_tap_read(ek_audio_api_t *a, s16 *out, u32 max_frames) {
  if (!a || !a->tap_buf || !out || !max_frames) return 0;
  u32 w = sp_atomic_u32_load(&a->tap_write, SP_ATOMIC_ACQUIRE);
  u32 r = sp_atomic_u32_load(&a->tap_read, SP_ATOMIC_RELAXED);
  u32 avail = w - r;
  if (avail > EK_AUDIO_TAP_CAP) {
    r = w - EK_AUDIO_TAP_CAP;
    avail = EK_AUDIO_TAP_CAP;
  }
  u32 n = EK_MIN(avail, max_frames);
  for (u32 i = 0; i < n; i++) {
    u32 idx = (r + i) & (EK_AUDIO_TAP_CAP - 1u);
    out[i * 2u] = a->tap_buf[idx * 2u];
    out[i * 2u + 1u] = a->tap_buf[idx * 2u + 1u];
  }
  sp_atomic_u32_store(&a->tap_read, r + n, SP_ATOMIC_RELEASE);
  return n;
}
#endif

// ---------------------------------------------------------------------------
// The microphone

// On the input thread: as much as fits into the ring; the rest is counted as dropped.
static void ek_mic_callback(void *user, f32 *frames, u32 count) {
  ek_mic_t *m = user;
  u32 ch = m->channels;
  f32 peak = 0.0f;
  for (u32 i = 0; i < count * ch; i++) peak = EK_MAX(peak, frames[i] < 0.0f ? -frames[i] : frames[i]);
  u32 bits;
  EK_MEM_COPY(&bits, &peak, sizeof(bits));
  sp_atomic_u32_store(&m->peak, bits, SP_ATOMIC_RELAXED);
  u32 w = sp_atomic_u32_load(&m->write, SP_ATOMIC_RELAXED);
  u32 r = sp_atomic_u32_load(&m->read, SP_ATOMIC_ACQUIRE);
  u32 n = EK_MIN(count, EK_MIC_RING - (w - r));
  u32 at = w & (EK_MIC_RING - 1u), first = EK_MIN(n, EK_MIC_RING - at);
  EK_MEM_COPY(m->ring + (u64)at * ch, frames, (u64)first * ch * sizeof(f32));
  EK_MEM_COPY(m->ring, frames + (u64)first * ch, (u64)(n - first) * ch * sizeof(f32));
  sp_atomic_u32_store(&m->write, w + n, SP_ATOMIC_RELEASE);
  if (n < count) sp_atomic_u32_add(&m->dropped, count - n, SP_ATOMIC_RELAXED);
}

// Headless and offline runs hear silence: no microphone in CI, and nothing that differs between runs.
static sp_str_t ek_mic_backend(ek_t *e, ek_audio_api_t *a) {
  sp_str_t backend = ek_platform_env(e->platform, "EK_AUDIO");
  if ((!backend.len && e->automation.headless) || a->offline) backend = sp_str_lit("null");
  return backend;
}

u32 ek_mic_devices(ek_t *e, ek_mic_device_t *out, u32 max) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !out || !max) return 0;
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_audio_input_t *in = EK_PUSH_ARRAY(t.arena, ek_audio_input_t, max);
  s32 n = in ? ek_platform_audio_inputs(e->platform, ek_mic_backend(e, a), in, max) : -1;
  _Static_assert(sizeof(out->id) == sizeof(in->id) && sizeof(out->name) == sizeof(in->name), "same sizes");
  for (s32 i = 0; i < n; i++) {
    out[i] = (ek_mic_device_t){ .is_default = in[i].is_default };
    EK_MEM_COPY(out[i].id, in[i].id, sizeof(out[i].id));
    EK_MEM_COPY(out[i].name, in[i].name, sizeof(out[i].name));
  }
  ek_temp_end(t);
  return n > 0 ? (u32)n : 0;
}

bool ek_mic_start(ek_t *e, u32 channels) {
  return ek_mic_start_pro(e, &(ek_mic_desc_t){ .channels = channels });
}

bool ek_mic_start_pro(ek_t *e, const ek_mic_desc_t *mic) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !mic) return false;
  ek_mic_t *m = &a->mic;
  if (m->open) return true;
  if (!m->ring) m->ring = EK_PUSH_ARRAY(a->arena, f32, (u64)EK_MIC_RING * 2u);
  if (!m->ring) return false;
  m->channels = mic->channels == 1u ? 1u : 2u;
  sp_atomic_u32_store(&m->write, 0, SP_ATOMIC_RELEASE);
  sp_atomic_u32_store(&m->read, 0, SP_ATOMIC_RELEASE);
  sp_atomic_u32_store(&m->dropped, 0, SP_ATOMIC_RELEASE);
  sp_atomic_u32_store(&m->peak, 0, SP_ATOMIC_RELEASE);
  m->frames = 0;
  ek_audio_desc_t desc = {
    .rate = EK_AUDIO_RATE,
    .period_frames = 480,
    .channels = m->channels,
    .callback = ek_mic_callback,
    .user = m,
    .backend = ek_mic_backend(e, a),
    .device = mic->device ? (sp_str_t){ mic->device, sp_cstr_len(mic->device) } : (sp_str_t){0},
  };
  m->open = ek_platform_audio_input_open(e->platform, &desc, &m->format);
  if (!m->open) EK_LOG(EK_LOG_WARN, "audio", "no audio input could open");
  return m->open;
}

void ek_mic_stop(ek_t *e) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !a->mic.open) return;
  ek_platform_audio_input_close(e->platform);
  a->mic.open = false;
}

u32 ek_mic_read(ek_t *e, f32 *frames, u32 max) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !a->mic.ring) return 0;
  ek_mic_t *m = &a->mic;
  u32 r = sp_atomic_u32_load(&m->read, SP_ATOMIC_RELAXED);
  u32 w = sp_atomic_u32_load(&m->write, SP_ATOMIC_ACQUIRE);
  u32 n = EK_MIN(w - r, max), ch = m->channels;
  u32 at = r & (EK_MIC_RING - 1u), first = EK_MIN(n, EK_MIC_RING - at);
  EK_MEM_COPY(frames, m->ring + (u64)at * ch, (u64)first * ch * sizeof(f32));
  EK_MEM_COPY(frames + (u64)first * ch, m->ring, (u64)(n - first) * ch * sizeof(f32));
  sp_atomic_u32_store(&m->read, r + n, SP_ATOMIC_RELEASE);
  m->frames += n;
  return n;
}

ek_mic_info_t ek_mic_info(ek_t *e) {
  ek_audio_api_t *a = ek_audio(e);
  if (!a || !a->mic.ring) return (ek_mic_info_t){0};
  ek_mic_t *m = &a->mic;
  u32 bits = sp_atomic_u32_load(&m->peak, SP_ATOMIC_RELAXED);
  f32 peak;
  EK_MEM_COPY(&peak, &bits, sizeof(peak));
  return (ek_mic_info_t){
    .open = m->open,
    .backend = m->open ? m->format.backend : "",
    .rate = m->format.rate,
    .channels = m->channels,
    .frames = m->frames,
    .waiting = sp_atomic_u32_load(&m->write, SP_ATOMIC_ACQUIRE) - sp_atomic_u32_load(&m->read, SP_ATOMIC_RELAXED),
    .dropped = sp_atomic_u32_load(&m->dropped, SP_ATOMIC_RELAXED),
    .peak = m->open ? peak : 0.0f,
  };
}
