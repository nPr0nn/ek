// ek.h's video playback (docs/plans/video.md, phase 4): MPEG-1 video
// and MP2 audio (.mpg) via video/ek_mpeg1.c (pl_mpeg).
//
// Each video keeps its own arena (file copy + RGBA8 staging buffer), an
// RGBA8_SRGB GPU texture uploaded in-frame via ek_render_texture_upload (no
// GPU stalls), and an ek_stream_t + ek_voice_t when the clip carries MP2
// audio. I420 -> RGBA8 runs wide across lanes via ek_lane_assist; playback
// syncs smoothly to the mixer's audio clock (ek_voice_time) once active and
// falls back seamlessly to game dt on audio EOF, underrun, or silent backends.
// Replays without the offline mixer use game dt only (the same pixels each run).
//
// Unity fragment after ek_capture_api.c.

#define EK_VIDEO_MAX_SLOTS  32u
#define EK_VIDEO_AUDIO_RING 32768u // ~0.68 s at 48 kHz (survives resize/swapchain stalls)

typedef struct {
  u32 handle; // 0: free
  ek_arena_t *arena;
  ek_mpeg1_t *dec;
  ek_mpeg1_info_t info;
  ek_gpu_texture_h tex;
  u8 *rgba;
  bool dirty; // rgba updated and waiting for ek_render_texture_upload
  ek_stream_t stream;
  ek_voice_t voice;
  f32 volume;
  bool playing, paused, looping, ended;
  bool audio_active, audio_eof;
  u32 voice_play_seq; // mixer command seq when voice started (avoids reading stale recycled slot cursor)
  f64 time;           // current playback position (seconds)
  f64 frame_pts;      // pts of the frame currently in rgba
  f64 next_pts;       // expected pts of the next frame to decode
  f64 sync_base_sec;  // video time when audio voice sync started
  f64 voice_base_sec; // voice cursor at sync_base_sec
  f64 last_voice_time;
} ek_video_slot_t;

struct ek_video_api {
  ek_arena_t *arena;
  ek_pool_t pool;
  ek_video_slot_t slots[EK_VIDEO_MAX_SLOTS];
};

typedef struct {
  const ek_mpeg1_frame_t *frame;
  u8 *rgba;
  u32 chunk_rows;
} ek_video_conv_job_t;

static void ek_video_conv_item(void *ctx, u64 index) {
  ek_video_conv_job_t *j = ctx;
  u32 r0 = (u32)index * j->chunk_rows;
  u32 r1 = EK_MIN(r0 + j->chunk_rows, j->frame->height);
  if (r0 < r1) {
    ek_video_i420_to_rgba(j->frame->y, j->frame->y_stride, j->frame->cb, j->frame->cb_stride, j->frame->cr,
                          j->frame->cr_stride, j->frame->width, j->frame->height, j->rgba, r0, r1);
  }
}

static void ek_video_convert_frame(ek_video_slot_t *s, const ek_mpeg1_frame_t *f, bool wide) {
  u32 w = EK_MIN(f->width, s->info.width);
  u32 h = EK_MIN(f->height, s->info.height);
  if (!w || !h) return;
  ek_mpeg1_frame_t clipped = *f;
  clipped.width = w;
  clipped.height = h;
  if (wide && ek_lane_count() > 1u && h >= 64u) {
    u32 chunk = 32u;
    u64 items = (h + chunk - 1u) / chunk;
    ek_video_conv_job_t job = { .frame = &clipped, .rgba = s->rgba, .chunk_rows = chunk };
    ek_lane_assist(ek_video_conv_item, &job, items);
  } else {
    ek_video_i420_to_rgba(clipped.y, clipped.y_stride, clipped.cb, clipped.cb_stride, clipped.cr, clipped.cr_stride, w, h,
                          s->rgba, 0, h);
  }
  s->dirty = true;
}

static ek_video_api_t *ek_video_state(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0 && "video control calls are lane 0");
  if (e->video) return e->video;
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  if (!arena) return NULL;
  ek_video_api_t *v = EK_PUSH(arena, ek_video_api_t);
  v->arena = arena;
  ek_pool_init(&v->pool, arena, EK_VIDEO_MAX_SLOTS);
  e->video = v;
  return v;
}

static ek_video_slot_t *ek_video_slot(ek_t *e, ek_video_t handle) {
  ek_video_api_t *v = e->video;
  if (!v || !handle.v || !ek_pool_alive(&v->pool, handle.v)) return NULL;
  return &v->slots[ek_handle_index(handle.v)];
}

static void ek_video_audio_stop(ek_t *e, ek_video_slot_t *s) {
  if (s->voice.v) {
    ek_voice_stop(e, s->voice);
    s->voice = (ek_voice_t){0};
  }
  if (s->stream.v) {
    ek_stream_destroy(e, s->stream);
    s->stream = (ek_stream_t){0};
  }
  s->audio_active = false;
  s->audio_eof = false;
}

static void ek_video_audio_feed(ek_t *e, ek_video_slot_t *s) {
  if (!s->info.has_audio || !s->stream.v || s->audio_eof) return;
  // Keep ~320 ms buffered ahead so window resizes / swapchain rebuilds never underrun.
  u32 target = EK_MIN((u32)((u64)s->info.audio_rate * 32u / 100u), EK_VIDEO_AUDIO_RING - EK_MPEG1_AUDIO_SAMPLES);
  u32 buffered = EK_VIDEO_AUDIO_RING - ek_stream_space(e, s->stream);
  while (buffered < target) {
    ek_mpeg1_audio_t au = {0};
    if (!ek_mpeg1_decode_audio(s->dec, &au) || !au.count) {
      s->audio_eof = true;
      break;
    }
    u32 wrote = ek_stream_write(e, s->stream, au.interleaved, au.count);
    buffered += wrote;
    if (wrote < au.count) break;
  }
}

static void ek_video_audio_start(ek_t *e, ek_video_slot_t *s) {
  ek_video_audio_stop(e, s);
  if (!s->info.has_audio || !s->info.audio_rate) return;
  s->stream = ek_stream_create(e, 2u, s->info.audio_rate, EK_VIDEO_AUDIO_RING);
  if (!s->stream.v) return;
  s->audio_eof = false;
  ek_video_audio_feed(e, s);
  s->voice = ek_stream_play(e, s->stream, &(ek_play_t){ .volume = s->volume > 0.0f ? s->volume : 1.0f, .paused = s->paused });
  s->audio_active = s->voice.v != 0 && ek_audio_ready(e);
  s->voice_play_seq = e->audio ? ek_mixer_pushed(e->audio->mixer) : 0u;
  s->sync_base_sec = s->time;
  s->voice_base_sec = 0.0;
  s->last_voice_time = 0.0;
}

static ek_video_t ek_video_open_bytes(ek_t *e, sp_mem_slice_t bytes, sp_str_t name) {
  ek_video_api_t *v = ek_video_state(e);
  if (!v || !e->render || !bytes.data || !bytes.len) return (ek_video_t){0};
  u32 handle = ek_pool_alloc(&v->pool);
  if (!handle) {
    EK_LOG(EK_LOG_WARN, "video", "all {} video slots are in use", sp_fmt_uint(EK_VIDEO_MAX_SLOTS));
    return (ek_video_t){0};
  }
  ek_arena_t *arena = ek_arena_create(bytes.len + EK_MB(16));
  if (!arena) {
    ek_pool_free(&v->pool, handle);
    return (ek_video_t){0};
  }
  u8 *copy = ek_arena_push(arena, bytes.len, 16);
  EK_MEM_COPY(copy, bytes.data, bytes.len);
  ek_mpeg1_t *dec = ek_mpeg1_open((sp_mem_slice_t){ copy, bytes.len });
  if (!dec) {
    EK_LOG(EK_LOG_WARN, "video", "{}: not a valid MPEG-1 (.mpg) stream", sp_fmt_str(name));
    ek_arena_destroy(arena);
    ek_pool_free(&v->pool, handle);
    return (ek_video_t){0};
  }
  ek_mpeg1_info_t info = ek_mpeg1_info(dec);
  u64 rgba_bytes = (u64)info.width * info.height * 4u;
  u8 *rgba = ek_arena_push(arena, rgba_bytes, 16);
  // Decode frame 0 immediately so the poster frame is ready before play is called.
  ek_mpeg1_frame_t first = {0};
  bool got_first = ek_mpeg1_decode_video(dec, &first);
  if (got_first) {
    ek_video_i420_to_rgba(first.y, first.y_stride, first.cb, first.cb_stride, first.cr, first.cr_stride,
                          EK_MIN(first.width, info.width), EK_MIN(first.height, info.height), rgba, 0,
                          EK_MIN(first.height, info.height));
  }
  ek_gpu_texture_h tex = ek_render_texture_create_pro(e->render, info.width, info.height, rgba, 0u);
  if (!tex.v) {
    ek_mpeg1_destroy(dec);
    ek_arena_destroy(arena);
    ek_pool_free(&v->pool, handle);
    return (ek_video_t){0};
  }
  ek_video_slot_t *s = &v->slots[ek_handle_index(handle)];
  *s = (ek_video_slot_t){
    .handle = handle,
    .arena = arena,
    .dec = dec,
    .info = info,
    .tex = tex,
    .rgba = rgba,
    .volume = 1.0f,
    .frame_pts = got_first ? first.pts : 0.0,
    .next_pts = (got_first ? first.pts : 0.0) + 1.0 / info.fps,
  };
  EK_LOG(EK_LOG_DEBUG, "video", "{}: {}x{}, {} fps, {} s, audio {} Hz", sp_fmt_str(name), sp_fmt_uint(info.width),
         sp_fmt_uint(info.height), sp_fmt_float(info.fps), sp_fmt_float(info.duration), sp_fmt_uint(info.audio_rate));
  return (ek_video_t){ handle };
}

ek_video_t ek_video_load(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0);
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t file = {0};
  ek_err_t err = ek_platform_read_data(e->platform, scratch.arena, name, &file);
  ek_video_t out = {0};
  if (err == EK_OK) out = ek_video_open_bytes(e, file, name);
  else EK_LOG(EK_LOG_WARN, "video", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
  ek_temp_end(scratch);
  return out;
}

ek_video_t ek_video_load_memory(ek_t *e, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0);
  return ek_video_open_bytes(e, (sp_mem_slice_t){ (u8 *)data, size }, sp_str_lit("(memory)"));
}

void ek_video_unload(ek_t *e, ek_video_t video) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s) return;
  ek_video_audio_stop(e, s);
  if (s->tex.v && e->render) ek_render_texture_destroy(e->render, s->tex);
  if (s->dec) ek_mpeg1_destroy(s->dec);
  if (s->arena) ek_arena_destroy(s->arena);
  ek_pool_free(&e->video->pool, s->handle);
  *s = (ek_video_slot_t){0};
}

void ek_video_play(ek_t *e, ek_video_t video, bool loop) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s) return;
  s->looping = loop;
  // Already playing: only update loop flag (and resume if paused) without restarting audio.
  if (s->playing && !s->ended) {
    if (s->paused) ek_video_resume(e, video);
    return;
  }
  if (s->ended) {
    ek_mpeg1_rewind(s->dec);
    s->time = 0.0;
    s->frame_pts = 0.0;
    s->next_pts = 0.0;
    s->ended = false;
    ek_mpeg1_frame_t f = {0};
    if (ek_mpeg1_decode_video(s->dec, &f)) {
      ek_video_convert_frame(s, &f, false);
      s->frame_pts = f.pts;
      s->next_pts = f.pts + 1.0 / s->info.fps;
    }
  }
  s->playing = true;
  s->paused = false;
  ek_video_audio_start(e, s);
}

void ek_video_pause(ek_t *e, ek_video_t video) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s || !s->playing || s->paused) return;
  s->paused = true;
  if (s->voice.v) ek_voice_pause(e, s->voice);
}

void ek_video_resume(ek_t *e, ek_video_t video) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s || !s->playing || !s->paused) return;
  s->paused = false;
  if (s->voice.v) {
    ek_voice_resume(e, s->voice);
    s->sync_base_sec = s->time;
    bool applied = e->audio && (s32)(ek_mixer_applied(e->audio->mixer) - s->voice_play_seq) >= 0;
    s->voice_base_sec = applied ? (f64)ek_voice_time(e, s->voice) : 0.0;
    s->last_voice_time = s->voice_base_sec;
  }
}

void ek_video_stop(ek_t *e, ek_video_t video) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s) return;
  ek_video_audio_stop(e, s);
  ek_mpeg1_rewind(s->dec);
  s->playing = false;
  s->paused = false;
  s->ended = false;
  s->time = 0.0;
  ek_mpeg1_frame_t f = {0};
  if (ek_mpeg1_decode_video(s->dec, &f)) {
    ek_video_convert_frame(s, &f, false);
    s->frame_pts = f.pts;
    s->next_pts = f.pts + 1.0 / s->info.fps;
  }
}

void ek_video_seek(ek_t *e, ek_video_t video, f32 seconds) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s) return;
  f64 target = EK_MAX((f64)seconds, 0.0);
  if (s->info.duration > 0.0 && target > s->info.duration) target = s->info.duration;
  bool ok = target <= 0.01 ? (ek_mpeg1_rewind(s->dec), true) : ek_mpeg1_seek(s->dec, target, true);
  if (!ok) return;
  s->ended = false;
  s->audio_eof = false;
  s->time = target;
  ek_mpeg1_frame_t f = {0};
  if (ek_mpeg1_decode_video(s->dec, &f)) {
    ek_video_convert_frame(s, &f, false);
    s->frame_pts = f.pts;
    s->next_pts = f.pts + 1.0 / s->info.fps;
    s->time = f.pts;
  }
  if (s->playing) ek_video_audio_start(e, s);
}

void ek_video_set_volume(ek_t *e, ek_video_t video, f32 volume) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s) return;
  s->volume = EK_MAX(volume, 0.0f);
  if (s->voice.v) ek_voice_set_volume(e, s->voice, s->volume);
}

ek_video_info_t ek_video_info(ek_t *e, ek_video_t video) {
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s) return (ek_video_info_t){0};
  return (ek_video_info_t){
    .width = s->info.width,
    .height = s->info.height,
    .fps = (f32)s->info.fps,
    .duration = (f32)s->info.duration,
    .time = (f32)s->time,
    .audio_rate = s->info.audio_rate,
    .playing = s->playing,
    .paused = s->paused,
    .looping = s->looping,
    .ended = s->ended,
    .has_audio = s->info.has_audio,
  };
}

ek_texture_t ek_video_texture(ek_t *e, ek_video_t video) {
  ek_video_slot_t *s = ek_video_slot(e, video);
  return s ? (ek_texture_t){ s->tex.v } : (ek_texture_t){0};
}

void ek_draw_video(ek_t *e, ek_video_t video, ek_rect_t dst, ek_color_t tint) {
  ek_video_slot_t *s = ek_video_slot(e, video);
  if (!s || !s->tex.v) return;
  if (!tint.r && !tint.g && !tint.b && !tint.a) tint = EK_WHITE;
  ek_rect_t src = { 0, 0, (f32)s->info.width, (f32)s->info.height };
  ek_draw_texture_rect(e, (ek_texture_t){ s->tex.v }, src, dst, tint);
}

// Called at start of Simulate on lane 0 (while worker lanes wait for ek_lane_assist):
// advances playback clocks, feeds MP2 audio streams, decodes due video frames, and
// converts I420 -> RGBA8 wide across lanes.
static void ek_video_api_tick(ek_t *e) {
  ek_video_api_t *v = e->video;
  if (!v) return;
  f64 dt = EK_MIN((f64)e->frame_dt, 0.1);
  // A replay runs at any speed while a device (the null one too) plays in real
  // time: following its clock would change the pixels from run to run. The
  // offline mix advances with the frames, so it can be followed. The bases
  // keep moving so a replay that hands over to live input doesn't jump.
  bool real_time_audio = e->automation.replaying && !(e->audio && e->audio->offline);
  for (u32 i = 0; i < EK_VIDEO_MAX_SLOTS; i++) {
    ek_video_slot_t *s = &v->slots[i];
    if (!s->handle || !s->playing || s->paused) continue;

    // 1. Always advance the master clock by dt so video never freezes on audio EOF or underrun.
    s->time += dt;
    if (s->audio_active && s->voice.v && ek_voice_playing(e, s->voice)) {
      ek_video_audio_feed(e, s);
      // Only sync to ek_voice_time once the mixer has applied our EK_MIX_PLAY command
      // and the voice cursor has actively advanced since last frame.
      if (e->audio && (s32)(ek_mixer_applied(e->audio->mixer) - s->voice_play_seq) >= 0) {
        f64 vtime = (f64)ek_voice_time(e, s->voice);
        if (real_time_audio) {
          s->sync_base_sec = s->time;
          s->voice_base_sec = s->last_voice_time = vtime;
        } else if (vtime > s->last_voice_time) {
          f64 aclock = s->sync_base_sec + EK_MAX(vtime - s->voice_base_sec, 0.0);
          f64 err = aclock - s->time;
          if (err > 0.08 || err < -0.08) s->time = aclock;
          else s->time += err * 0.25;
          s->last_voice_time = vtime;
        }
      }
    }

    // 2. Decode video frames up to the current master clock (cap catch-up to 4 frames/tick).
    ek_mpeg1_frame_t latest = {0};
    bool got = false;
    u32 steps = 0;
    while (s->next_pts <= s->time && steps < 4u) {
      ek_mpeg1_frame_t f = {0};
      if (ek_mpeg1_decode_video(s->dec, &f)) {
        latest = f;
        got = true;
        s->frame_pts = f.pts;
        s->next_pts = f.pts + 1.0 / s->info.fps;
        steps++;
      } else {
        if (s->looping) {
          ek_mpeg1_rewind(s->dec);
          s->audio_eof = false;
          s->time = 0.0;
          s->frame_pts = 0.0;
          s->next_pts = 0.0;
          if (ek_mpeg1_decode_video(s->dec, &f)) {
            latest = f;
            got = true;
            s->frame_pts = f.pts;
            s->next_pts = f.pts + 1.0 / s->info.fps;
          }
          ek_video_audio_start(e, s);
        } else {
          s->time = s->info.duration > 0.0 ? s->info.duration : s->frame_pts;
          s->ended = true;
          s->playing = false;
          ek_video_audio_stop(e, s);
        }
        break;
      }
    }
    if (got) ek_video_convert_frame(s, &latest, true);
  }
}

// Called on lane 0 inside Render right before ek_render_frame (no GPU stalls).
static void ek_video_api_upload(ek_t *e) {
  ek_video_api_t *v = e->video;
  if (!v || !e->render) return;
  for (u32 i = 0; i < EK_VIDEO_MAX_SLOTS; i++) {
    ek_video_slot_t *s = &v->slots[i];
    if (!s->handle || !s->dirty) continue;
    if (ek_render_texture_upload(e->render, s->tex, 0, 0, s->info.width, s->info.height, s->rgba,
                                 (u64)s->info.width * 4u, 4u)) {
      s->dirty = false;
    }
  }
}

static void ek_video_api_shutdown(ek_t *e) {
  ek_video_api_t *v = e->video;
  if (!v) return;
  for (u32 i = 0; i < EK_VIDEO_MAX_SLOTS; i++) {
    ek_video_slot_t *s = &v->slots[i];
    if (!s->handle) continue;
    ek_video_audio_stop(e, s);
    if (s->tex.v && e->render) ek_render_texture_destroy(e->render, s->tex);
    if (s->dec) ek_mpeg1_destroy(s->dec);
    if (s->arena) ek_arena_destroy(s->arena);
  }
  ek_arena_destroy(v->arena);
  e->video = NULL;
}
