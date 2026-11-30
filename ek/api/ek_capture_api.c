// ek.h's video capture (docs/plans/video.md, phases 1–3): every frame
// ek_draw_end shows, read back, turned into YUV 4:2:0 across lanes, encoded
// (H.264, video/ek_h264.c) and kept with its sound until the end writes the
// movie (video/ek_mp4.c, faststart):
//   - .mp4: H.264 + AAC-LC sound (video/ek_aac.c), plays in browsers & Discord
//   - .mov: H.264 + uncompressed 16-bit PCM sound ('sowt')
//   - .y4m: raw BT.709 I420 frames
//
// Two modes:
//   - Offline (EK_CAPTURE / EK_REPLAY): synchronous readback, wide YUV
//     conversion across lanes, offline frame-exact audio mix -> bit-identical
//     output on any lane count.
//   - Live (ek_capture_start during interactive play): 4-slot async GPU
//     readback ring (zero GPU stalls), wide YUV conversion on lanes directly
//     from mapped readback memory, a dedicated encoder thread fed through a
//     4-slot SPSC ring, live audio tapped from the mixer's output ring, and
//     variable frame timing (dropped frames carry their dt forward so A/V
//     never drifts).
//
// Unity fragment after ek_audio_api.c.

#define EK_CAPTURE_RING 4u

typedef struct {
  u8 *y, *u, *v;
  f64 dt;
} ek_capture_slot_t;

typedef struct {
  const u8 *src;
  u32 stride;
  u32 width, height;
  u8 *y, *u, *v;
  bool bgra;
  bool active;
} ek_capture_conv_t;

struct ek_capture_state {
  ek_arena_t *arena; // the encoders' memory and the plane ring
  ek_mp4_t *mp4;
  ek_h264_t *h264;
  ek_gpu_video_enc_t *hw_enc; // Vulkan Video H.264 hardware encoder (live mode when available)
  ek_aac_t *aac;
  ek_file_t raw; // .y4m: frames go straight to the file
  bool y4m, raw_open, mov;
  bool offline;      // from EK_CAPTURE or replay: synchronous + offline audio mix
  bool live;         // interactive async mode: readback ring + encoder thread + audio tap
  bool platform_rec; // browser MediaRecorder (ek_platform_capture_start/stop)
  bool hw_encode;    // true: Vulkan Video hardware H.264 encoder active
  // Offline planes (when !live) or live SPSC ring of I420 frames
  ek_capture_slot_t ring[EK_CAPTURE_RING];
  u32 width, height;           // the movie's: the first frame's, made even
  u32 forced_w, forced_h;      // EK_CAPTURE_SIZE=WxH (headless offline replays)
  c8 path[512];
  u32 path_len;
  ek_capture_t opts;
  // Wide YUV conversion job shared across lanes between two ek_lane_sync()s
  ek_capture_conv_t conv;
  // Offline state (lane 0 only)
  u64 frames;
  f64 seconds;
  bool audio_started;
  u64 audio_taken; // offline mix frames given to the movie
  s16 aac_buf[EK_AAC_FRAME_SAMPLES * 2u];
  u32 aac_fill;
  // Live mode: encoder thread, SPSC ring, audio tap link, telemetry atomics
  ek_thread_t thread;
  bool thread_started;
  f64 dropped_dt;
  ek_audio_api_t *audio_api;
  sp_atomic_u32_t audio_has_api;
  sp_atomic_u32_t ring_write;
  sp_atomic_u32_t ring_read;
  sp_atomic_u32_t signal;
  sp_atomic_u32_t stop_req;
  sp_atomic_u32_t write_failed;
  sp_atomic_u64_t stat_frames;
  sp_atomic_u64_t stat_dropped;
  sp_atomic_u64_t stat_audio_frames;
  sp_atomic_u64_t stat_seconds_bits;
};

static sp_str_t ek_capture_path(const ek_capture_state_t *c) {
  return (sp_str_t){ c->path, c->path_len };
}

static bool ek_capture_ends_with(sp_str_t s, const char *suffix) {
  sp_str_t x = sp_cstr_as_str(suffix);
  if (s.len < x.len) return false;
  for (u32 i = 0; i < x.len; i++) {
    c8 a = s.data[s.len - x.len + i];
    if ((a >= 'A' && a <= 'Z' ? (c8)(a + 32) : a) != x.data[i]) return false;
  }
  return true;
}

static void ek_capture_aac_feed(ek_capture_state_t *c, const s16 *pcm, u64 frames) {
  if (!c->aac || !c->mp4 || !frames) return;
  while (frames) {
    u32 take = (u32)EK_MIN(frames, (u64)(EK_AAC_FRAME_SAMPLES - c->aac_fill));
    EK_MEM_COPY(c->aac_buf + (u64)c->aac_fill * 2u, pcm, (u64)take * 2u * sizeof(s16));
    c->aac_fill += take;
    pcm += (u64)take * 2u;
    frames -= take;
    if (c->aac_fill == EK_AAC_FRAME_SAMPLES) {
      sp_mem_slice_t coded = {0};
      if (ek_aac_encode(c->aac, c->aac_buf, &coded)) {
        ek_mp4_audio_aac(c->mp4, coded, EK_AAC_FRAME_SAMPLES);
      }
      c->aac_fill = 0;
    }
  }
}

static void ek_capture_aac_flush(ek_capture_state_t *c) {
  if (!c->aac || !c->mp4 || !c->audio_started) return;
  if (c->aac_fill > 0) {
    EK_MEM_ZERO(c->aac_buf + (u64)c->aac_fill * 2u, (u64)(EK_AAC_FRAME_SAMPLES - c->aac_fill) * 2u * sizeof(s16));
    sp_mem_slice_t coded = {0};
    if (ek_aac_encode(c->aac, c->aac_buf, &coded)) ek_mp4_audio_aac(c->mp4, coded, EK_AAC_FRAME_SAMPLES);
    c->aac_fill = 0;
  }
  EK_MEM_ZERO(c->aac_buf, sizeof(c->aac_buf));
  sp_mem_slice_t coded = {0};
  if (ek_aac_encode(c->aac, c->aac_buf, &coded)) ek_mp4_audio_aac(c->mp4, coded, EK_AAC_FRAME_SAMPLES);
}

static void ek_capture_sound_push(ek_capture_state_t *c, const s16 *pcm, u64 frames) {
  if (!frames) return;
  c->audio_started = true;
  if (c->aac) ek_capture_aac_feed(c, pcm, frames);
  else ek_mp4_audio(c->mp4, pcm, frames);
  sp_atomic_u64_add(&c->stat_audio_frames, frames, SP_ATOMIC_RELAXED);
}

// Drains live mixed audio from the audio device's tap ring (called on the encoder thread).
static void ek_capture_drain_tap(ek_capture_state_t *c) {
  if (!c->mp4 || c->opts.no_audio) return;
  if (!sp_atomic_u32_load(&c->audio_has_api, SP_ATOMIC_ACQUIRE)) return;
  ek_audio_api_t *a = c->audio_api;
  if (!a || a->offline) return;
  s16 tmp[2048 * 2];
  for (;;) {
    u32 n = ek_audio_tap_read(a, tmp, 2048u);
    if (!n) break;
    ek_capture_sound_push(c, tmp, n);
  }
}

// Encodes one I420 frame (runs on encoder thread in live mode, or lane 0 in offline mode).
static bool ek_capture_encode_slot(ek_capture_state_t *c, u8 *y, u8 *u, u8 *v, f64 dt) {
  c->seconds += dt;
  c->frames++;
  u64 sbits = 0;
  EK_MEM_COPY(&sbits, &c->seconds, sizeof(sbits));
  sp_atomic_u64_store(&c->stat_seconds_bits, sbits, SP_ATOMIC_RELAXED);
  sp_atomic_u64_store(&c->stat_frames, c->frames, SP_ATOMIC_RELAXED);

  if (c->y4m) {
    u64 luma = (u64)c->width * c->height, chroma = luma / 4u;
    bool ok = ek_platform_file_write(&c->raw, (sp_mem_slice_t){ (u8 *)"FRAME\n", 6 }) == EK_OK &&
              ek_platform_file_write(&c->raw, (sp_mem_slice_t){ y, luma }) == EK_OK &&
              ek_platform_file_write(&c->raw, (sp_mem_slice_t){ u, chroma }) == EK_OK &&
              ek_platform_file_write(&c->raw, (sp_mem_slice_t){ v, chroma }) == EK_OK;
    if (!ok) sp_atomic_u32_store(&c->write_failed, 1u, SP_ATOMIC_RELEASE);
    return ok;
  }
  sp_mem_slice_t coded = {0};
  bool key = false, ok = false;
  if (c->hw_enc) {
    ok = ek_gpu_video_enc_encode(c->hw_enc, y, u, v, &coded, &key);
  }
#if defined(EK_VIDEO_H264)
  else if (c->h264) {
    ok = ek_h264_encode(c->h264, y, u, v, &coded, &key);
  }
#endif
  if (!ok || !ek_mp4_video(c->mp4, coded, dt, key)) {
    EK_LOG(EK_LOG_ERROR, "capture", "{}: frame {} didn't encode", sp_fmt_str(ek_capture_path(c)), sp_fmt_uint(c->frames));
    return false;
  }
  return true;
}

static void ek_capture_thread_main(void *arg) {
  ek_capture_state_t *c = arg;
  for (;;) {
    u32 sig = sp_atomic_u32_load(&c->signal, SP_ATOMIC_ACQUIRE);
    u32 r = sp_atomic_u32_load(&c->ring_read, SP_ATOMIC_RELAXED);
    u32 w = sp_atomic_u32_load(&c->ring_write, SP_ATOMIC_ACQUIRE);
    if (r != w) {
      ek_capture_slot_t *s = &c->ring[r & (EK_CAPTURE_RING - 1u)];
      ek_capture_encode_slot(c, s->y, s->u, s->v, s->dt);
      ek_capture_drain_tap(c);
      sp_atomic_u32_store(&c->ring_read, r + 1u, SP_ATOMIC_RELEASE);
      ek_platform_wake_all(&c->ring_read);
      continue;
    }
    ek_capture_drain_tap(c);
    if (sp_atomic_u32_load(&c->stop_req, SP_ATOMIC_ACQUIRE)) break;
    ek_platform_wait(&c->signal, sig);
  }
  ek_capture_drain_tap(c);
}

// Wide RGBX -> I420 conversion for this lane's even-aligned row range.
static void ek_capture_conv_lane(const ek_capture_conv_t *j) {
  u32 pairs = j->height / 2u;
  ek_range_t r = ek_lane_range(pairs);
  if (r.min >= r.max) return;
  if (j->bgra) {
    ek_video_bgra_to_i420(j->src, j->stride, j->width, j->height, j->y, j->u, j->v, (u32)r.min * 2u, (u32)r.max * 2u);
  } else {
    ek_video_rgba_to_i420(j->src, j->stride, j->width, j->height, j->y, j->u, j->v, (u32)r.min * 2u, (u32)r.max * 2u);
  }
}

bool ek_capture_start(ek_t *e, const char *path, const ek_capture_t *opts) {
  EK_ASSERT(ek_lane_idx() == 0 && "ek_capture_start: lane 0");
  if (e->capture) ek_capture_stop(e);
  sp_str_t p = sp_cstr_as_str(path ? path : "");
  bool mov = ek_capture_ends_with(p, ".mov"), mp4 = ek_capture_ends_with(p, ".mp4"), y4m = ek_capture_ends_with(p, ".y4m");
  if (!p.len || p.len >= 512 || !(mov || mp4 || y4m)) {
    EK_LOG(EK_LOG_ERROR, "capture", "{}: want a .mov, .mp4 or .y4m path", sp_fmt_str(p));
    return false;
  }
#if !defined(EK_VIDEO_H264)
  if (!y4m) {
    // Web builds delegate capture to the browser's MediaRecorder (canvas.captureStream + AudioWorklet).
    ek_capture_t copts = opts ? *opts : (ek_capture_t){0};
    if (ek_platform_capture_start(e->platform, p, !copts.no_audio, copts.quality)) {
      ek_arena_t *arena = ek_arena_create(EK_KB(64));
      if (!arena) {
        ek_platform_capture_stop(e->platform);
        return false;
      }
      ek_capture_state_t *c = EK_PUSH(arena, ek_capture_state_t);
      c->arena = arena;
      c->opts = copts;
      c->live = true;
      c->platform_rec = true;
      c->width = e->input.window_width;
      c->height = e->input.window_height;
      EK_MEM_COPY(c->path, p.data, p.len);
      c->path_len = p.len;
      e->capture = c;
      EK_LOG(EK_LOG_INFO, "capture", "{}: recording via browser MediaRecorder", sp_fmt_str(p));
      return true;
    }
    EK_LOG(EK_LOG_ERROR, "capture", "{}: this build has no H.264 encoder (desktop builds do); .y4m works", sp_fmt_str(p));
    return false;
  }
#endif
  ek_arena_t *arena = ek_arena_create(EK_GB(1));
  if (!arena) return false;
  ek_capture_state_t *c = EK_PUSH(arena, ek_capture_state_t);
  c->arena = arena;
  c->y4m = y4m;
  c->mov = mov;
  c->opts = opts ? *opts : (ek_capture_t){0};
  EK_MEM_COPY(c->path, p.data, p.len);
  c->path_len = p.len;
  c->audio_taken = e->audio ? e->audio->dump_frames : 0u;
  // Interactive calls run live (async readback ring + encoder thread + audio tap);
  // replays and EK_CAPTURE stay synchronous & bit-exact.
  c->live = !e->automation.replaying && !e->automation.headless;
  if (!y4m) {
    ek_mp4_desc_t md = {
      .quicktime = mov,
      .audio_rate = c->opts.no_audio ? 0u : EK_AUDIO_RATE,
      .audio_channels = 2,
      .audio_codec = c->opts.no_audio ? EK_MP4_AUDIO_NONE : (mov ? EK_MP4_AUDIO_PCM : EK_MP4_AUDIO_AAC),
    };
    if (md.audio_codec == EK_MP4_AUDIO_AAC) {
      c->aac = ek_aac_create(arena, &(ek_aac_desc_t){ .sample_rate = EK_AUDIO_RATE, .channels = 2 });
      if (c->aac) {
        md.aac_config_len = ek_aac_config(c->aac, md.aac_config);
        md.aac_delay = EK_AAC_FRAME_SAMPLES;
      } else {
        md.audio_rate = 0;
        md.audio_codec = EK_MP4_AUDIO_NONE;
      }
    }
    c->mp4 = ek_mp4_create(&md);
    if (!c->mp4) {
      ek_arena_destroy(arena);
      return false;
    }
  }
  if (c->live && !c->opts.no_audio && !c->y4m) {
    ek_audio_tap_start(e);
    if (e->audio && !e->audio->offline) {
      c->audio_api = e->audio;
      sp_atomic_u32_store(&c->audio_has_api, 1u, SP_ATOMIC_RELEASE);
    }
  }
  if (c->live && e->gpu) ek_gpu_readback_discard(e->gpu);
  e->capture = c;
  return true;
}

bool ek_capturing(ek_t *e) {
  return e->capture != NULL;
}

ek_capture_stats_t ek_capture_stats(ek_t *e) {
  ek_capture_state_t *c = e->capture;
  if (!c) return (ek_capture_stats_t){0};
  u64 sbits = sp_atomic_u64_load(&c->stat_seconds_bits, SP_ATOMIC_RELAXED);
  f64 sec = 0.0;
  EK_MEM_COPY(&sec, &sbits, sizeof(sec));
  return (ek_capture_stats_t){
    .frames = sp_atomic_u64_load(&c->stat_frames, SP_ATOMIC_RELAXED),
    .dropped = sp_atomic_u64_load(&c->stat_dropped, SP_ATOMIC_RELAXED),
    .audio_frames = sp_atomic_u64_load(&c->stat_audio_frames, SP_ATOMIC_RELAXED),
    .seconds = sec,
    .width = c->width,
    .height = c->height,
    .live = c->live,
    .hw_encode = c->hw_encode,
    .active = true,
  };
}

// The first frame decides the size (even: 4:2:0 halves it); later frames are cut or padded to it.
static bool ek_capture_open(ek_t *e, ek_capture_state_t *c, u32 w, u32 h) {
  c->width = w & ~1u;
  c->height = h & ~1u;
  if (!c->width || !c->height) return false;
  u64 luma = (u64)c->width * c->height, chroma = (u64)(c->width / 2u) * (c->height / 2u);
  u32 slots = c->live ? EK_CAPTURE_RING : 1u;
  for (u32 i = 0; i < slots; i++) {
    c->ring[i].y = ek_arena_push(c->arena, luma, 64);
    c->ring[i].u = ek_arena_push(c->arena, chroma, 64);
    c->ring[i].v = ek_arena_push(c->arena, chroma, 64);
  }
  if (c->y4m) {
    if (ek_platform_file_create(e->platform, &c->raw, ek_capture_path(c)) != EK_OK) return false;
    c->raw_open = true;
    f32 dt = e->frame_dt > 0.0f ? e->frame_dt : 1.0f / 60.0f;
    u32 num = (u32)(1.0f / dt + 0.5f), den = 1;
    if (!num || ek_absf(1.0f / (f32)num - dt) > 1e-5f) {
      num = 1000000u;
      den = EK_MAX((u32)(dt * 1e6f + 0.5f), 1u);
    }
    c8 head[128];
    sp_str_r hr = sp_fmt_buf(head, sizeof(head), "YUV4MPEG2 W{} H{} F{}:{} Ip A1:1 C420mpeg2 XCOLORRANGE=LIMITED\n",
                             sp_fmt_uint(c->width), sp_fmt_uint(c->height), sp_fmt_uint(num), sp_fmt_uint(den));
    if (hr.err || ek_platform_file_write(&c->raw, (sp_mem_slice_t){ (u8 *)hr.value.data, hr.value.len }) != EK_OK) return false;
  } else {
    f32 fps = e->frame_dt > 0.0f ? 1.0f / e->frame_dt : 60.0f;
    // Live mode prefers GPU hardware H.264 encode (Vulkan Video) when available,
    // unless EK_VIDEO_HW=0 forces software. Offline/replays stay software for bit-exactness.
    sp_str_t hw_env = ek_platform_env(e->platform, "EK_VIDEO_HW");
    bool allow_hw = c->live && !sp_str_equal_cstr(hw_env, "0");
    if (allow_hw && e->gpu && ek_gpu_video_encode_supported(e->gpu)) {
      c->hw_enc = ek_gpu_video_enc_create(e->gpu, c->arena, &(ek_gpu_video_enc_desc_t){
        .width = c->width, .height = c->height, .quality = c->opts.quality, .gop = 60u, .fps = fps });
      if (c->hw_enc) c->hw_encode = true;
    }
    if (!c->hw_enc) {
#if defined(EK_VIDEO_H264)
      c->h264 = ek_h264_create(c->arena, &(ek_h264_desc_t){
        .width = c->width, .height = c->height, .quality = c->opts.quality, .speed = c->opts.speed, .fps = fps });
#endif
    }
    if (!c->hw_enc && !c->h264) return false;
    c->mp4->d.width = c->width;
    c->mp4->d.height = c->height;
  }
  if (c->live) {
    c->thread_started = ek_platform_thread_start(&c->thread, ek_capture_thread_main, c, "ek capture");
    if (!c->thread_started) c->live = false;
  }
  return true;
}

// Offline sound: from the offline mix, after silence for the video before it started.
static void ek_capture_sound_offline(ek_t *e, ek_capture_state_t *c, f64 frame_start) {
  ek_audio_api_t *a = e->audio;
  if (!c->mp4 || c->opts.no_audio || !a || !a->offline || !a->dump_base) return;
  if (!c->audio_started) {
    c->audio_started = true;
    u64 silence = (u64)(frame_start * (f64)EK_AUDIO_RATE + 0.5);
    ek_temp_t scratch = ek_scratch_begin(NULL);
    s16 *zeros = EK_PUSH_ARRAY(scratch.arena, s16, EK_AUDIO_RATE * 2u);
    while (silence) {
      u64 n = EK_MIN(silence, (u64)EK_AUDIO_RATE);
      ek_capture_sound_push(c, zeros, n);
      silence -= n;
    }
    ek_temp_end(scratch);
  }
  if (a->dump_frames > c->audio_taken) {
    ek_capture_sound_push(c, a->dump_base + c->audio_taken * 2u, a->dump_frames - c->audio_taken);
    c->audio_taken = a->dump_frames;
  }
}

// Headless EK_CAPTURE_SIZE=WxH overrides the render/window size before the game runs.
static void ek_capture_apply_size(ek_t *e) {
  ek_capture_state_t *c = e->capture;
  if (c && c->forced_w && c->forced_h && e->automation.headless) {
    e->input.window_width = c->forced_w;
    e->input.window_height = c->forced_h;
  }
}

// Begin (lane 0): request this frame's GPU readback (async ring when live, blocking shot when offline).
static void ek_capture_frame_begin(ek_t *e) {
  ek_capture_state_t *c = e->capture;
  if (!c || !e->gpu) return;
  if (c->platform_rec) {
    c->frames++;
    c->seconds += (f64)(e->frame_dt > 0.0f ? e->frame_dt : 1.0f / 60.0f);
    c->width = e->input.window_width;
    c->height = e->input.window_height;
    u64 sbits = 0;
    EK_MEM_COPY(&sbits, &c->seconds, sizeof(sbits));
    sp_atomic_u64_store(&c->stat_frames, c->frames, SP_ATOMIC_RELAXED);
    sp_atomic_u64_store(&c->stat_seconds_bits, sbits, SP_ATOMIC_RELAXED);
    return;
  }
  if (c->live) {
    // Late audio init: publish audio_api to encoder thread if the game opened audio after ek_capture_start.
    if (!c->opts.no_audio && !c->y4m && !c->audio_api && e->audio && !e->audio->offline) {
      c->audio_api = e->audio;
      sp_atomic_u32_store(&c->audio_has_api, 1u, SP_ATOMIC_RELEASE);
    }
    f64 dt = (f64)(e->frame_dt > 0.0f ? e->frame_dt : 1.0f / 60.0f);
    u64 tag = 0;
    EK_MEM_COPY(&tag, &dt, sizeof(tag));
    if (!ek_gpu_readback_request(e->gpu, tag)) {
      c->dropped_dt += dt;
      sp_atomic_u64_add(&c->stat_dropped, 1u, SP_ATOMIC_RELAXED);
    }
  } else {
    ek_gpu_screenshot_request(e->gpu);
  }
}

// Prepares source pointer + stride (pads with black only if smaller than the movie's size).
static const u8 *ek_capture_fit_pixels(ek_arena_t *scratch, const u8 *pixels, u32 iw, u32 ih, u32 cw, u32 ch, u32 *out_stride) {
  if (iw >= cw && ih >= ch) {
    *out_stride = iw * 4u;
    return pixels;
  }
  u8 *fit = ek_arena_push(scratch, (u64)cw * ch * 4u, 16);
  for (u32 y = 0; y < ch && y < ih; y++) {
    EK_MEM_COPY(fit + (u64)y * cw * 4u, pixels + (u64)y * iw * 4u, (u64)EK_MIN(cw, iw) * 4u);
  }
  *out_stride = cw * 4u;
  return fit;
}

// End (WIDE: called by every lane after ek_render_frame):
//   - Fast return with zero sync when not capturing.
//   - Lane 0 acquires pixels (non-blocking ring in live mode; blocking read in offline mode),
//     sets up c->conv, then ALL lanes convert RGBA/BGRA -> I420 in parallel,
//     then lane 0 pushes the converted frame to the encoder thread (live) or encodes it (offline).
static void ek_capture_frame_end(ek_t *e) {
  ek_capture_state_t *c = e->capture;
  if (!c || !e->gpu || c->platform_rec) return;

  ek_temp_t scratch = {0};
  u32 live_w = 0;
  f64 live_dt = 0.0;
  bool live_acquired = false;
  bool stop_on_error = false;

  if (ek_lane_idx() == 0) {
    c->conv.active = false;
    if (sp_atomic_u32_load(&c->write_failed, SP_ATOMIC_ACQUIRE)) {
      stop_on_error = true;
    } else if (c->live) {
      ek_gpu_readback_t rb;
      if (ek_gpu_readback_acquire(e->gpu, &rb, false)) {
        live_acquired = true;
        EK_MEM_COPY(&live_dt, &rb.tag, sizeof(live_dt));
        if (!c->width && !ek_capture_open(e, c, rb.width, rb.height)) {
          EK_LOG(EK_LOG_ERROR, "capture", "{}: can't start ({}x{})", sp_fmt_str(ek_capture_path(c)), sp_fmt_uint(rb.width),
                 sp_fmt_uint(rb.height));
          ek_gpu_readback_release(e->gpu);
          live_acquired = false;
          stop_on_error = true;
        } else {
          live_w = sp_atomic_u32_load(&c->ring_write, SP_ATOMIC_RELAXED);
          u32 r = sp_atomic_u32_load(&c->ring_read, SP_ATOMIC_ACQUIRE);
          if (live_w - r >= EK_CAPTURE_RING) {
            // Encoder thread is behind: drop cleanly and fold dt into the next encoded frame.
            c->dropped_dt += live_dt;
            sp_atomic_u64_add(&c->stat_dropped, 1u, SP_ATOMIC_RELAXED);
            ek_gpu_readback_release(e->gpu);
            live_acquired = false;
          } else {
            live_dt += c->dropped_dt;
            c->dropped_dt = 0.0;
            ek_capture_slot_t *slot = &c->ring[live_w & (EK_CAPTURE_RING - 1u)];
            slot->dt = live_dt;
            scratch = ek_scratch_begin(NULL);
            u32 stride = 0;
            const u8 *src = ek_capture_fit_pixels(scratch.arena, rb.pixels, rb.width, rb.height, c->width, c->height, &stride);
            c->conv = (ek_capture_conv_t){
              .src = src, .stride = stride, .width = c->width, .height = c->height,
              .y = slot->y, .u = slot->u, .v = slot->v, .bgra = rb.bgra, .active = true,
            };
          }
        }
      }
    } else {
      scratch = ek_scratch_begin(NULL);
      ek_gpu_image_t image;
      if (ek_gpu_screenshot_read(e->gpu, scratch.arena, &image)) {
        if (!c->width && !ek_capture_open(e, c, image.width, image.height)) {
          EK_LOG(EK_LOG_ERROR, "capture", "{}: can't start ({}x{})", sp_fmt_str(ek_capture_path(c)), sp_fmt_uint(image.width),
                 sp_fmt_uint(image.height));
          ek_temp_end(scratch);
          scratch = (ek_temp_t){0};
          stop_on_error = true;
        } else {
          u32 stride = 0;
          const u8 *src = ek_capture_fit_pixels(scratch.arena, image.rgba, image.width, image.height, c->width, c->height, &stride);
          c->conv = (ek_capture_conv_t){
            .src = src, .stride = stride, .width = c->width, .height = c->height,
            .y = c->ring[0].y, .u = c->ring[0].u, .v = c->ring[0].v, .bgra = false, .active = true,
          };
        }
      } else {
        ek_temp_end(scratch);
        scratch = (ek_temp_t){0};
      }
    }
  }

  ek_lane_sync();
  if (c->conv.active) ek_capture_conv_lane(&c->conv);
  ek_lane_sync();

  if (ek_lane_idx() == 0) {
    if (c->conv.active) {
      if (scratch.arena) ek_temp_end(scratch);
      if (c->live) {
        if (live_acquired) ek_gpu_readback_release(e->gpu);
        sp_atomic_u32_store(&c->ring_write, live_w + 1u, SP_ATOMIC_RELEASE);
        sp_atomic_u32_add(&c->signal, 1u, SP_ATOMIC_RELEASE);
        ek_platform_wake_all(&c->signal);
      } else {
        f64 start = c->seconds, dt = (f64)(e->frame_dt > 0.0f ? e->frame_dt : 1.0f / 60.0f);
        if (!ek_capture_encode_slot(c, c->ring[0].y, c->ring[0].u, c->ring[0].v, dt)) {
          if (c->y4m) stop_on_error = true;
        } else if (!c->y4m) {
          ek_capture_sound_offline(e, c, start);
        }
      }
      c->conv.active = false;
    }
    if (stop_on_error) {
      EK_LOG(EK_LOG_ERROR, "capture", "{}: write failed; capture stopped", sp_fmt_str(ek_capture_path(c)));
      ek_capture_stop(e);
    }
  }
}

static bool ek_capture_write(void *user, const void *data, u64 len) {
  return ek_platform_file_write((ek_file_t *)user, (sp_mem_slice_t){ (u8 *)data, len }) == EK_OK;
}

void ek_capture_stop(ek_t *e) {
  ek_capture_state_t *c = e->capture;
  if (!c) return;
  e->capture = NULL;

  if (c->platform_rec) {
    ek_platform_capture_stop(e->platform);
    EK_LOG(EK_LOG_INFO, "capture", "{}: stopped browser capture ({} frames, {} s)", sp_fmt_str(ek_capture_path(c)),
           sp_fmt_uint(c->frames), sp_fmt_float(c->seconds));
    ek_arena_destroy(c->arena);
    return;
  }

  // In live mode, drain the remaining 1-2 in-flight GPU readback frames before joining the encoder thread.
  if (c->live) {
    if (e->gpu) {
      ek_gpu_readback_t rb;
      while (ek_gpu_readback_acquire(e->gpu, &rb, true)) {
        f64 dt = 0.0;
        EK_MEM_COPY(&dt, &rb.tag, sizeof(dt));
        if (c->width || ek_capture_open(e, c, rb.width, rb.height)) {
          // Wait for a free encoder ring slot so the last frames aren't dropped on stop.
          u32 w = sp_atomic_u32_load(&c->ring_write, SP_ATOMIC_RELAXED);
          for (;;) {
            u32 r = sp_atomic_u32_load(&c->ring_read, SP_ATOMIC_ACQUIRE);
            if (w - r < EK_CAPTURE_RING || !c->thread_started) break;
            ek_platform_wait(&c->ring_read, r);
          }
          ek_capture_slot_t *slot = &c->ring[w & (EK_CAPTURE_RING - 1u)];
          slot->dt = dt + c->dropped_dt;
          c->dropped_dt = 0.0;
          ek_temp_t scratch = ek_scratch_begin(NULL);
          u32 stride = 0;
          const u8 *src = ek_capture_fit_pixels(scratch.arena, rb.pixels, rb.width, rb.height, c->width, c->height, &stride);
          if (rb.bgra) ek_video_bgra_to_i420(src, stride, c->width, c->height, slot->y, slot->u, slot->v, 0, c->height);
          else ek_video_rgba_to_i420(src, stride, c->width, c->height, slot->y, slot->u, slot->v, 0, c->height);
          ek_temp_end(scratch);
          if (c->thread_started) {
            sp_atomic_u32_store(&c->ring_write, w + 1u, SP_ATOMIC_RELEASE);
            sp_atomic_u32_add(&c->signal, 1u, SP_ATOMIC_RELEASE);
            ek_platform_wake_all(&c->signal);
          } else {
            ek_capture_encode_slot(c, slot->y, slot->u, slot->v, slot->dt);
          }
        }
        ek_gpu_readback_release(e->gpu);
      }
      ek_gpu_readback_discard(e->gpu);
    }
    ek_audio_tap_stop(e);
    if (c->thread_started) {
      sp_atomic_u32_store(&c->stop_req, 1u, SP_ATOMIC_RELEASE);
      sp_atomic_u32_add(&c->signal, 1u, SP_ATOMIC_RELEASE);
      ek_platform_wake_all(&c->signal);
      ek_platform_thread_join(&c->thread);
    }
  }

  if (c->hw_enc) {
    ek_gpu_video_enc_destroy(c->hw_enc);
    c->hw_enc = NULL;
  }
  sp_str_t path = ek_capture_path(c);
  u64 dropped = sp_atomic_u64_load(&c->stat_dropped, SP_ATOMIC_RELAXED);
  if (c->y4m) {
    if (c->raw_open) ek_platform_file_close(&c->raw);
    EK_LOG(EK_LOG_INFO, "capture", "{}: {} frames, {}x{}", sp_fmt_str(path), sp_fmt_uint(c->frames), sp_fmt_uint(c->width),
           sp_fmt_uint(c->height));
  } else if (c->mp4) {
    ek_capture_aac_flush(c);
    ek_file_t file;
    ek_err_t err = ek_mp4_video_frames(c->mp4) ? ek_platform_file_create(e->platform, &file, path) : EK_ERR_INVALID_DATA;
    if (err == EK_OK) {
      bool ok = ek_mp4_finish(c->mp4, ek_capture_write, &file);
      ek_platform_file_close(&file);
      if (!ok) err = EK_ERR_IO;
    }
    if (err == EK_OK) {
      const c8 *snd = !c->mp4->audio ? "" : (c->aac ? ", with AAC sound" : ", with PCM sound");
      const c8 *mode = c->live ? "live" : "offline";
      EK_LOG(EK_LOG_INFO, "capture", "{}: {} frames ({} dropped), {}x{}, {} s ({}){}", sp_fmt_str(path),
             sp_fmt_uint(c->frames), sp_fmt_uint(dropped), sp_fmt_uint(c->width), sp_fmt_uint(c->height),
             sp_fmt_float(c->seconds), sp_fmt_cstr(mode), sp_fmt_cstr(snd));
    } else {
      EK_LOG(EK_LOG_ERROR, "capture", "{}: not written ({})", sp_fmt_str(path), sp_fmt_cstr(ek_err_name(err)));
    }
    ek_mp4_destroy(c->mp4);
  }
  ek_arena_destroy(c->arena);
}

// Parses "WxH" (e.g. "1920x1080", "2560x1440").
static bool ek_capture_parse_size(sp_str_t s, u32 *w, u32 *h) {
  u32 x = 0;
  while (x < s.len && s.data[x] != 'x' && s.data[x] != 'X') x++;
  if (!x || x + 1u >= s.len) return false;
  u32 pw = 0, ph = 0;
  if (!sp_parse_u32_ex((sp_str_t){ s.data, x }, &pw) || !sp_parse_u32_ex((sp_str_t){ s.data + x + 1u, s.len - x - 1u }, &ph)) {
    return false;
  }
  if (pw < 16 || ph < 16 || pw > 8192 || ph > 8192) return false;
  *w = pw & ~1u;
  *h = ph & ~1u;
  return true;
}

// EK_CAPTURE=path: a capture from the first frame (offline, synchronous, bit-exact with its sound).
static void ek_capture_init(ek_t *e) {
  sp_str_t path = ek_platform_env(e->platform, "EK_CAPTURE");
  if (!path.len) return;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  bool started = ek_capture_start(e, ek_arena_cstr(scratch.arena, path), NULL);
  ek_temp_end(scratch);
  if (!started) return;
  // EK_CAPTURE is always offline/frame-exact: cancel live mode & audio tap.
  if (e->capture->live) ek_audio_tap_stop(e);
  e->capture->live = false;
  e->capture->offline = true;
  sp_str_t size = ek_platform_env(e->platform, "EK_CAPTURE_SIZE");
  if (size.len) {
    u32 fw = 0, fh = 0;
    if (ek_capture_parse_size(size, &fw, &fh)) {
      e->capture->forced_w = fw;
      e->capture->forced_h = fh;
    } else {
      EK_LOG(EK_LOG_WARN, "capture", "EK_CAPTURE_SIZE={}: want WxH (e.g. 1920x1080); ignoring", sp_fmt_str(size));
    }
  }
}
