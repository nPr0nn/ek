// The engine context and the ek.h functions. The platform drives the engine
// through ek_engine_init/frame/shutdown; the engine drives the game through
// ek_game_init/frame/shutdown.
//
// Lanes: the platform's thread is lane 0. ek_engine_init starts lanes
// 1..N-1, and each runs ek_engine_frame in a loop, so every frame runs on
// every lane:
//
//   Begin     lane 0: time, OS events, input snapshot | sync
//   Simulate  lane 0: ek_game_frame                   | sync   (others wait or assist)
//   Render    lane 0: place                           | sync
//             wide:   order and batch                 | sync
//             lane 0: acquire, record, submit, present  (ek_render_frame)
//
// Game init, frame and shutdown run on lane 0 while the other lanes wait at
// a barrier, where ek_lane_assist can hand them work. Lane count: one per
// logical core minus one for the IO thread; EK_LANES=n overrides.

// A glyph atlas and its pages' textures (ek_text_api.c).
typedef struct {
  ek_glyph_atlas_t *atlas;
  ek_gpu_texture_h pages[EK_ATLAS_MAX_PAGES];
  u32 page_count;
} ek_text_atlas_t;

typedef struct ek_audio_api ek_audio_api_t; // ek_audio_api.c
typedef struct ek_svg_api ek_svg_api_t;     // ek_svg_api.c
typedef struct ek_3d_api ek_3d_api_t;       // ek_3d_api.c
typedef struct ek_model_api ek_model_api_t; // ek_model_api.c
typedef struct ek_capture_state ek_capture_state_t; // ek_capture_api.c
typedef struct ek_video_api ek_video_api_t;         // ek_video_api.c
typedef struct ek_net_api ek_net_api_t;             // ek_net_api.c
typedef struct ek_reload_assets ek_reload_assets_t; // ek_reload_assets.c
typedef struct ek_live_loop ek_live_loop_t;         // ek_reload_assets.c

struct ek {
  ek_platform_t *platform;
  ek_arena_t *arena;      // engine's permanent arena: lives as long as the process
  ek_arena_t *game_arena; // game's persistent arena (returned by ek_arena(e)): survives hot reload, reset on soft restart
  ek_lane_group_t *lanes;
  ek_gpu_loader_t *gpu_loader; // opened once, closed after the GPU shuts down
  ek_gpu_t *gpu;
  ek_render_t *render;
  // Text (ek_text_api.c): fonts, shaping, the glyph atlas and its page textures.
  ek_text_t *text;
  ek_text_atlas_t atlases[3]; // by ek_atlas_kind_t: coverage, SDF, MTSDF
  ek_slug_store_t *slug;      // NULL: no GPU buffer for it (all text through the atlas)
  ek_font_t builtin_fonts[EK_FONT_BUILTIN_COUNT];
  ek_font_t math_font;        // Latin Modern Math, loaded on demand by ek_font_math(e)
  // Monitors (read at open and on changes), waiting, text input, key labels.
  ek_monitor_t monitors[EK_MONITOR_MAX];
  u32 monitor_count;
  f32 wait_seconds;   // ek_frame_wait_events; 0: never wait
  bool text_input_off;
  bool mouse_relative; // ek_mouse_set_relative: deltas are device motion, left unscaled
  ek_window_rect_t input_region[EK_INPUT_REGION_MAX]; // ek_window_set_input_region's, as last sent (window pixels)
  u32 input_region_count;
  u32 open_width, open_height; // the window's size as asked for, logical: a canvas's default size
  c8 key_labels[EK_KEY_COUNT][24];
  // Request handles over the platform's IO slots (ek_files_api.c).
  u32 io_gen[EK_IO_SLOTS];
  bool io_live[EK_IO_SLOTS];   // a request holds the slot
  bool io_forget[EK_IO_SLOTS]; // freed while pending: give the slot back when it finishes
  bool saves_started;          // a save request ran: ek_save_set_app is too late
  ek_err_t io_start_err;       // why the last request couldn't start (the null request's error)
  ek_audio_api_t *audio;       // NULL until the first audio call (ek_audio_api.c)
  ek_svg_api_t *svg;           // NULL until the first SVG load (ek_svg_api.c)
  ek_3d_api_t *api3d;          // NULL until the first 3D call on lane 0 (ek_3d_api.c)
  ek_model_api_t *models;      // NULL until the first model loads (ek_model_api.c)
  ek_capture_state_t *capture; // a movie being recorded (ek_capture_api.c); NULL: none
  ek_video_api_t *video;       // video playback clips (ek_video_api.c); NULL until first load
  ek_net_api_t *net;           // connections (ek_net_api.c); NULL until the first host or join
  bool audio_tap_wanted;       // live capture wants audio tap once audio opens
  ek_ui_t *ui;                 // NULL until the first ek_ui call (ui/ek_ui_engine.c)
  u64 ui_frame;                // frame_index + 1 of the frame the UI began in
  u32 ui_pad_dir;              // the UI's gamepad navigation: the held direction...
  f32 ui_pad_repeat;           // ...and seconds to its next repeat
  ek_rect_t ui_ime_rect;       // the IME rect last given to the platform
  ek_cursor_t ui_cursor;       // the cursor the UI last set
  ek_stats_t stats, stats_next; // ek_stats: the last finished frame's, and this one's so far
  ek_gpu_texture_h pixel_font; // EK_FONT_PIXEL's glyphs: 16 x 6 cells, R8
  void *game;
  u64 frame_start_ns;
  u64 frame_time_ns;    // the same by the display's clock (ek_platform_frame_time_ns)
  bool frame_smoothing; // ek_frame_set_smoothing
  f32 frame_owed;       // seconds smoothing has yet to give back (ek_frame_time)
  // From a frame's input to the screen (EK_PERF): when each present's frame read its input, by present (8 kept).
  u64 present_input_ns[8], present_input_id[8];
  u64 presented_seen, shown_seen;
  f32 pace_late, pace_light; // ek_engine_pace_learn: the share of late frames, seconds of light ones
  u32 perf_late;              // EK_PERF: frames that took over one and a half refreshes, and the longest
  f32 perf_longest;
  f32 pace_since;             // seconds since pace_more last changed
  u32 pace_more;              // frames that may wait for the display, past one
  u64 perf_latency_ns, perf_latency_n, perf_pace_ns;
  f32 frame_dt;
  u64 frame_index;
  u64 quit_after; // EK_QUIT_AFTER=n: quit after n frames (smoke tests); 0: never
  // This frame's events and the snapshot built from them: written by lane 0
  // in Begin, read-only after the sync. The events come from the platform, or
  // from a replay (ek_automation.c).
  ek_events_t events;
  ek_input_t input;
  ek_automation_t automation;
  bool quit_taken; // the game called ek_quit_requested this frame
  f32 pad_rumble_left[EK_PAD_SLOTS]; // seconds of rumble left; 0: none timed
  // Time
  f64 time;              // game seconds: the sum of frame times
  f32 fps_dt[64];        // the last frame times, for ek_fps
  f64 fps_sum;
  u32 fps_count;
  u32 fps_next;          // the ring's next slot (frames that waited for input are left out)
  u64 target_ns;         // frame pacing; 0: none
  f32 target_hz;         // as asked for
  ek_rng_t rng;
  c8 pad_names[EK_PAD_SLOTS][64];     // what ek_pad_name returns
  // EK_PERF=1: lane 0 sums its time per phase and logs averages every 2 s.
  bool perf;
  u64 perf_start_ns;
  u64 ran_ns; // lane 0's time on a core when the frame began (ek_stats_t.ran_ms)
  u64 perf_frames;
  u64 perf_game_ns;
  f64 perf_gpu_ms;     // the GPU's frame times summed (0 where it can't time them)
  f64 perf_copy_ms; // frame memory to the GPU (ek_gpu_copy_time)
  u64 perf_sync_ns; // when lane 0 reached the sync that ends Begin
  // How late each lane left it: lanes asleep since the last frame wake there.
  struct { u64 sum, max; } perf_wake[EK_LANE_MAX];
  ek_render_stats_t perf_render;
  bool running;   // lane 0 sets it in Begin; every lane reads it after the sync
  bool drawing;   // between ek_draw_begin and ek_draw_end
  u32 view_depth; // views begun and not ended (ek_view_begin)
  bool drew;      // ek_draw_begin ran this frame: render it
  bool quit;
  bool failed;  // exit with an error status
  // Hot reload host hooks (NULL / 0 in static builds; ek_hot_host.c registers them).
  ek_hot_tick_fn *hot_tick;
  void *hot_user;
  bool hot_reloaded;
  u32 hot_reload_count;
  bool restarting; // soft restart in progress: ek_window_open_pro reuses the open window
  ek_reload_assets_t *reload_assets; // dev shader/asset hot reload (ek_reload_assets.c)
  ek_arena_t *replay_clip_arena;     // a replay's own clipboard: repeatable, and the user's stays as it was
  sp_str_t replay_clip;
  ek_live_loop_t *live_loop;         // F9 arena snapshot + replay loop in -hot builds
  u64 reload_last_poll_ns;
};

// Dev asset/shader reload & live loop (ek_reload_assets.c, after all API fragments).
static void ek_reload_watch_texture(ek_t *e, u32 h, sp_str_t p, const ek_texture_config_t *c);
static void ek_reload_unwatch_texture(ek_t *e, u32 h);
static void ek_reload_watch_model(ek_t *e, u32 h, sp_str_t p);
static void ek_reload_unwatch_model(ek_t *e, u32 h);
static void ek_reload_watch_svg(ek_t *e, u32 h, sp_str_t p);
static void ek_reload_unwatch_svg(ek_t *e, u32 h);
static void ek_reload_watch_sound(ek_t *e, u32 h, sp_str_t p, const ek_sound_desc_t *d);
static void ek_reload_unwatch_sound(ek_t *e, u32 h);
static void ek_reload_assets_tick(ek_t *e);
static void ek_live_loop_begin(ek_t *e);
static void ek_live_loop_shutdown(ek_t *e);
static void ek_live_loop_stop(ek_t *e);

// Audio (ek_audio_api.c, after this file).
static void ek_audio_begin(ek_t *e);
static void ek_audio_end(ek_t *e);
static void ek_audio_detach_game_callbacks(ek_t *e);
static void ek_audio_shutdown(ek_t *e);
// Video capture (ek_capture_api.c, after this file).
static void ek_capture_init(ek_t *e);
static void ek_capture_apply_size(ek_t *e);
static void ek_capture_frame_begin(ek_t *e);
static void ek_capture_frame_end(ek_t *e);
// Video playback (ek_video_api.c, after this file).
static void ek_video_api_tick(ek_t *e);
static void ek_net_update(ek_t *e);
static void ek_net_api_shutdown(ek_t *e);
static void ek_video_api_upload(ek_t *e);
static void ek_video_api_shutdown(ek_t *e);
// Text glue (ek_text_api.c, after this file).
static void ek_text_api_init(ek_t *e);
// Files (ek_files_api.c, after this file).
static void ek_files_init(ek_t *e);
static void ek_files_begin(ek_t *e);
static void ek_text_api_shutdown(ek_t *e);
static void ek_svg_api_shutdown(ek_t *e);
static void ek_ui_engine_end(ek_t *e);
static void ek_text_api_frame_begin(ek_t *e);
static void ek_text_api_upload(ek_t *e);

// Stops timed rumble once its game time runs out.
static void ek_engine_pad_rumble_tick(ek_t *e) {
  for (u32 slot = 0; slot < EK_PAD_SLOTS; slot++) {
    if (e->pad_rumble_left[slot] <= 0.0f) continue;
    e->pad_rumble_left[slot] -= e->frame_dt;
    if (e->pad_rumble_left[slot] <= 0.0f || !e->input.pads[slot].connected) {
      e->pad_rumble_left[slot] = 0.0f;
      ek_platform_pad_rumble(e->platform, slot, 0.0f, 0.0f);
    }
  }
}

#define EK_FRAME_DT_MAX 0.25f

// Frame pacing, before the frame starts: sleeps until it is due, or (where
// the platform drives frames and the main thread may not sleep) says to
// skip this display frame. A couple of milliseconds of slack keeps a
// display that is nearly on time from skipping.
static bool ek_engine_pace(ek_t *e) {
  if (!e->target_ns || !e->frame_index) return true;
  // By the display's clock, which is even: the moment the browser calls is up to milliseconds off.
  if (ek_platform_frame_driven()) return ek_platform_frame_time_ns(e->platform) + 2000000ull >= e->frame_time_ns + e->target_ns;
  u64 deadline = e->frame_start_ns + e->target_ns;
  u64 now = ek_platform_time_ns();
  // Sleep to a millisecond short, then spin: sleeps overshoot by up to that.
  if (now + 1000000ull < deadline) ek_platform_sleep_ns(deadline - now - 1000000ull);
  while (ek_platform_time_ns() < deadline) {}
  return true;
}

static u32 ek_engine_lane_count(ek_platform_t *platform) {
  u32 cores = ek_platform_core_count();
  u32 count = cores > 1 ? cores - 1 : 1;
  sp_str_t forced = ek_platform_env(platform, "EK_LANES");
  u32 n = 0;
  if (forced.len) {
    if (sp_parse_u32_ex(forced, &n) && n >= 1 && n <= EK_LANE_MAX) {
      count = n;
    } else {
      EK_LOG(EK_LOG_WARN, "engine", "EK_LANES={}: want 1 to {}; using {}", sp_fmt_str(forced),
             sp_fmt_uint(EK_LANE_MAX), sp_fmt_uint(count));
    }
  }
  return count;
}

// Lanes 1..N-1 run this: every frame, then wait at the shutdown barrier so
// game shutdown on lane 0 can still assist.
static void ek_engine_lane_main(void *arg) {
  ek_t *e = arg;
  while (ek_engine_frame(e)) {}
  ek_lane_sync();
}

// Average milliseconds per frame.
static f64 ek_engine_perf_ms(u64 ns, u64 frames) {
  return (f64)ns / (f64)frames * 1e-6;
}

static void ek_engine_perf(ek_t *e) {
  u64 now = ek_platform_time_ns();
  if (!e->perf_start_ns) e->perf_start_ns = now;
  e->perf_frames++;
  u64 elapsed = now - e->perf_start_ns;
  if (elapsed < 2000000000ull) return;
  u64 n = e->perf_frames;
  ek_render_stats_t *r = &e->perf_render;
  // Straight to ek_log_write: EK_PERF is asked for at runtime, so release builds log it too.
  ek_log_write(EK_LOG_INFO, "perf",
         "{} fps | game {} ms | gpu {} ms, copy {} | render: acquire {} place {} order {} record {} submit {} ms | {} quads {} batches | {} lanes | {} late frames, longest {} ms",
         sp_fmt_float((f64)n / ((f64)elapsed * 1e-9)), sp_fmt_float(ek_engine_perf_ms(e->perf_game_ns, n)),
         sp_fmt_float(e->perf_gpu_ms / (f64)n), sp_fmt_float(e->perf_copy_ms / (f64)n),
         sp_fmt_float(ek_engine_perf_ms(r->acquire_ns, n)), sp_fmt_float(ek_engine_perf_ms(r->place_ns, n)),
         sp_fmt_float(ek_engine_perf_ms(r->copy_ns, n)), sp_fmt_float(ek_engine_perf_ms(r->record_ns, n)),
         sp_fmt_float(ek_engine_perf_ms(r->submit_ns, n)), sp_fmt_uint(r->quads / n), sp_fmt_uint(r->batches / n),
         sp_fmt_uint(ek_lane_count()), sp_fmt_uint(e->perf_late), sp_fmt_float((f64)e->perf_longest * 1e3));
  e->perf_late = 0, e->perf_longest = 0.0f;
  if (e->perf_latency_n) {
    ek_log_write(EK_LOG_INFO, "perf", "input to screen {} ms (waiting for the display before input {} ms)",
                 sp_fmt_float(ek_engine_perf_ms(e->perf_latency_ns, e->perf_latency_n)), sp_fmt_float(ek_engine_perf_ms(e->perf_pace_ns, n)));
  }
  e->perf_latency_ns = e->perf_latency_n = e->perf_pace_ns = 0;
  if (r->meshes) {
    ek_log_write(EK_LOG_INFO, "perf", "3D: prepare {} ms | {} meshes, {} drawn | {} draw calls | scale {}",
                 sp_fmt_float(ek_engine_perf_ms(r->prepare3d_ns, n)), sp_fmt_uint(r->meshes / n),
                 sp_fmt_uint(r->meshes_drawn / n), sp_fmt_uint(r->draws3d / n), sp_fmt_float((f64)e->stats_next.scale3d));
  }
  if (ek_lane_count() > 1) {
    u64 sum = 0, worst = 0, max = 0;
    for (u32 i = 1; i < ek_lane_count(); i++) {
      sum += e->perf_wake[i].sum;
      worst = EK_MAX(worst, e->perf_wake[i].sum);
      max = EK_MAX(max, e->perf_wake[i].max);
    }
    ek_log_write(EK_LOG_INFO, "perf", "lanes wake: {} us on average, the slowest lane {}, worst {}",
                 sp_fmt_uint(sum / (n * (ek_lane_count() - 1u)) / 1000u), sp_fmt_uint(worst / n / 1000u), sp_fmt_uint(max / 1000u));
    EK_MEM_ZERO(e->perf_wake, sizeof(e->perf_wake));
  }
  e->perf_start_ns = now;
  e->perf_frames = 0;
  e->perf_game_ns = 0;
  e->perf_gpu_ms = e->perf_copy_ms = 0;
  *r = (ek_render_stats_t){0};
}

ek_t *ek_engine_init(ek_platform_t *platform) {
  ek_arena_t *arena = ek_arena_create(EK_GB(4));
  if (!arena) return NULL;

  ek_t *e = EK_PUSH(arena, ek_t);
  e->platform = platform;
  e->arena = arena;
  e->game_arena = ek_arena_create(EK_GB(1));
  if (!e->game_arena) {
    ek_arena_destroy(arena);
    return NULL;
  }
  e->lanes = ek_lane_group_create(arena, ek_engine_lane_count(platform));
  if (!e->lanes) {
    ek_arena_destroy(e->game_arena);
    ek_arena_destroy(arena);
    return NULL;
  }
  sp_str_t quit_after = ek_platform_env(platform, "EK_QUIT_AFTER");
  if (quit_after.len && !sp_parse_u64_ex(quit_after, &e->quit_after)) {
    EK_LOG(EK_LOG_WARN, "engine", "EK_QUIT_AFTER={}: want a frame count; ignoring", sp_fmt_str(quit_after));
  }

  e->perf = ek_platform_env(platform, "EK_PERF").len > 0;
  u64 seed = 0;
  sp_str_t seed_text = ek_platform_env(platform, "EK_SEED");
  if (seed_text.len && !sp_parse_u64_ex(seed_text, &seed)) {
    EK_LOG(EK_LOG_WARN, "engine", "EK_SEED={}: want a number; using 0", sp_fmt_str(seed_text));
  }
  e->rng = ek_rng_seed(seed, 0);
  ek_files_init(e);
  sp_str_t fps = ek_platform_env(platform, "EK_FPS");
  u32 target = 0;
  if (fps.len && sp_parse_u32_ex(fps, &target)) ek_frame_set_target(e, (f32)target);

  u32 lanes = ek_lane_group_start(e->lanes, ek_engine_lane_main, e);
  EK_LOG(EK_LOG_INFO, "engine", "{} lanes on {} cores", sp_fmt_uint(lanes), sp_fmt_uint(ek_platform_core_count()));

  // An unusable EK_REPLAY, EK_RECORD or EK_SCREENSHOT stops the run before
  // the game starts: automated runs fail loudly.
  if (!ek_automation_init(&e->automation, platform, arena)) {
    e->quit = true;
    e->failed = true;
    return e;
  }
  ek_capture_init(e);
  e->game = ek_game_init(e);
  ek_audio_end(e); // sounds started in init go out with the first frame's
  e->frame_start_ns = ek_platform_time_ns(); // init time does not count as the first frame
  e->frame_time_ns = ek_platform_frame_time_ns(platform);
  return e;
}

// How many frames may wait for the display (ek_gpu_frame_pace). One, for the least delay, while frames are ready in
// time. When they come late and their own work is why (over half a refresh: the compositor and its notice of what is on
// screen take the rest), two: a frame then has two refreshes for its work, and 60 fps stay 60. Still late with that, as
// many as the driver takes. Back to one after two seconds of light frames.
static void ek_engine_pace_learn(ek_t *e, f32 live_dt) {
  f32 hz = 0.0f;
  for (u32 i = 0; i < e->monitor_count; i++) hz = EK_MAX(hz, e->monitors[i].refresh);
  f32 refresh = 1.0f / (hz > 1.0f ? hz : 60.0f);
  f32 work = (e->stats.game_ms + e->stats.render_ms + e->stats.gpu_ms) * 1e-3f;
  e->pace_late += ((live_dt > refresh * 1.5f ? 1.0f : 0.0f) - e->pace_late) / 32.0f; // the share of late frames
  e->pace_light = work < refresh * 0.4f ? e->pace_light + live_dt : 0.0f;
  e->pace_since += live_dt;
  e->perf_late += live_dt > refresh * 1.5f ? 1u : 0u;
  e->perf_longest = EK_MAX(e->perf_longest, live_dt);
  u32 more = e->pace_more;
  if (work > refresh * 0.5f && e->pace_late > 0.05f && e->pace_since > 1.0f) more = EK_MIN(more + 1u, 2u);
  if (e->pace_light > 2.0f) more = 0;
  if (more != e->pace_more) e->pace_more = more, e->pace_since = 0.0f;
}

// Seconds between two frames by the display's clock, evened out by the refresh period that fits best (ek_frame_time.h).
static f32 ek_engine_smooth_dt(ek_t *e, u64 last, u64 now) {
  f32 seconds = now > last ? EK_MIN((f32)((f64)(now - last) * 1e-9), EK_FRAME_DT_MAX) : 0.0f, period = 0.0f, best = 1.0f;
  for (u32 i = 0; i < e->monitor_count; i++) {
    f32 hz = e->monitors[i].refresh, periods = seconds * hz, off = ek_absf(periods - (f32)(u32)(periods + 0.5f));
    if (hz <= 0.0f || off >= best) continue;
    best = off;
    period = 1.0f / hz;
  }
  return ek_frame_time(seconds, period, &e->frame_owed);
}

bool ek_engine_frame(ek_t *e) {
  // Begin (narrow)
  if (ek_lane_idx() == 0) {
    // The other lanes wait at the sync below; skipping returns before it.
    if (!ek_engine_pace(e)) return true;
    bool waited = e->wait_seconds > 0.0f && !e->automation.replaying;
    if (waited) {
      // Pads don't wake the wait everywhere (XInput is polled): stay brief while one is in.
      bool pads = false;
      for (u32 i = 0; i < EK_PAD_SLOTS; i++) pads = pads || e->input.pads[i].connected;
      f32 wait = pads ? EK_MIN(e->wait_seconds, 0.05f) : e->wait_seconds;
      ek_platform_wait_events(e->platform, (u64)((f64)wait * 1e9));
    }
    ek_lane_wake(ek_platform_frame_driven());
    // Input as late as the display allows: the frame before the last one on screen first (ek_gpu_frame_pace).
    if (e->gpu) {
      u64 pace_start = ek_platform_time_ns();
      u64 shown = ek_gpu_frame_pace(e->gpu, 1u + e->pace_more);
      u64 seen = ek_platform_time_ns();
      e->perf_pace_ns += seen - pace_start;
      if (shown > e->shown_seen && e->present_input_id[shown % 8u] == shown) { // an upper bound: known when we look
        e->perf_latency_ns += seen - e->present_input_ns[shown % 8u];
        e->perf_latency_n++;
      }
      e->shown_seen = EK_MAX(e->shown_seen, shown);
    }
    u64 now = ek_platform_time_ns();
    f32 live_dt = EK_MIN((f32)((f64)(now - e->frame_start_ns) * 1e-9), EK_FRAME_DT_MAX);
    e->frame_start_ns = now;
    ek_engine_pace_learn(e, live_dt);
    u64 display_ns = ek_platform_frame_time_ns(e->platform);
    if (e->frame_smoothing) live_dt = ek_engine_smooth_dt(e, e->frame_time_ns, display_ns);
    e->frame_time_ns = display_ns;
    e->ran_ns = ek_platform_thread_ran_ns();

    ek_platform_poll_events(e->platform);
    ek_automation_begin(&e->automation, e->platform, e->gpu, &e->input, e->frame_index, live_dt, &e->events,
                        &e->frame_dt);
    ek_live_loop_begin(e);
    ek_input_update(&e->input, e->events);
    ek_capture_apply_size(e);
    if (e->input.monitors_changed) e->monitor_count = ek_platform_monitors(e->platform, e->monitors);
    ek_engine_pad_rumble_tick(e);
    ek_files_begin(e);
    ek_audio_begin(e);
    ek_capture_frame_begin(e);
    if (e->hot_tick) e->hot_tick(e, e->hot_user);
    ek_reload_assets_tick(e);
    e->time += (f64)e->frame_dt;
    // ek_fps is the rate frames are made at: a frame that slept waiting for
    // input (ek_frame_wait_events) is a pause, not a slow frame; counting it
    // read as a drop for a second after every idle moment.
    if (!waited) {
      u32 ring = e->fps_next;
      e->fps_next = (e->fps_next + 1u) % EK_ARRAY_COUNT(e->fps_dt);
      if (e->fps_count == EK_ARRAY_COUNT(e->fps_dt)) e->fps_sum -= (f64)e->fps_dt[ring];
      else e->fps_count++;
      e->fps_dt[ring] = e->frame_dt;
      e->fps_sum += (f64)e->frame_dt;
    }
    e->quit_taken = false;
    if (e->quit_after && e->frame_index >= e->quit_after) e->quit = true;
    e->frame_index++;
    e->running = !e->quit;
    if (e->perf) e->perf_sync_ns = ek_platform_time_ns();
  }
  ek_lane_sync();
  if (e->perf && ek_lane_idx()) {
    u64 late = ek_platform_time_ns(), since = e->perf_sync_ns;
    late = late > since ? late - since : 0;
    e->perf_wake[ek_lane_idx()].sum += late;
    e->perf_wake[ek_lane_idx()].max = EK_MAX(e->perf_wake[ek_lane_idx()].max, late);
  }
  if (!e->running) return false;

  // Simulate: the game on lane 0; the other lanes wait here and assist.
  if (ek_lane_idx() == 0) {
    e->drew = false;
    u64 game_start = ek_platform_time_ns();
    ek_video_api_tick(e);
    ek_net_update(e);
    ek_game_frame(e, e->game);
    ek_audio_end(e);
    e->perf_game_ns += ek_platform_time_ns() - game_start;
    e->stats_next.game_ms = (f32)((f64)(ek_platform_time_ns() - game_start) * 1e-6);
    if (e->input.quit_requested && !e->quit_taken) e->quit = true;
    EK_ASSERT(!e->drawing && "ek_draw_begin without ek_draw_end");
    // shortcut: a minimized window presents without waiting for vsync, so the
    // loop would spin; nap instead until frame pacing exists.
    if (ek_platform_window_state(e->platform).minimized) ek_platform_sleep_ns(16000000ull);
  }
  ek_lane_sync();

  // Render: games that draw through ek.h. Samples that drive ek_gpu directly
  // never call ek_draw_begin, so the renderer leaves the swapchain to them.
  if (e->render && e->drew) {
    // The size the game sees (a replay's), which a headless run renders at.
    bool minimized = ek_platform_window_state(e->platform).minimized;
    if (ek_lane_idx() == 0) {
      ek_text_api_upload(e); // the other lanes wait in ek_render_frame
      ek_video_api_upload(e);
    }
    ek_render_frame(e->render, minimized ? 0 : e->input.window_width, minimized ? 0 : e->input.window_height);
    if (ek_lane_idx() == 0) {
      ek_render_stats_t r = ek_render_stats(e->render);
      ek_stats_t *st = &e->stats_next;
      st->game_ms = EK_MAX(st->game_ms - (f32)((f64)r.wait_ns * 1e-6), 0.0f);
      st->sprites = r.quads;
      st->batches = r.batches;
      st->meshes = r.meshes;
      st->meshes_drawn = r.meshes_drawn;
      st->splats = r.splats;
      st->draws3d = r.draws3d;
      st->render_ms = (f32)((f64)(r.place_ns + r.copy_ns + r.record_ns + r.submit_ns) * 1e-6);
      st->acquire_ms = (f32)((f64)r.acquire_ns * 1e-6);
      st->prepare3d_ms = (f32)((f64)r.prepare3d_ns * 1e-6);
    }
    if (ek_lane_idx() == 0 && e->perf) {
      ek_render_stats_t r = ek_render_stats(e->render);
      e->perf_render.acquire_ns += r.acquire_ns;
      e->perf_game_ns -= EK_MIN(r.wait_ns, e->perf_game_ns); // ek_draw_begin's wait for a frame slot is acquire time
      e->perf_render.place_ns += r.place_ns;
      e->perf_render.copy_ns += r.copy_ns;
      e->perf_render.record_ns += r.record_ns;
      e->perf_render.submit_ns += r.submit_ns;
      e->perf_render.quads += r.quads;
      e->perf_render.batches += r.batches;
      e->perf_render.prepare3d_ns += r.prepare3d_ns;
      e->perf_render.meshes += r.meshes;
      e->perf_render.meshes_drawn += r.meshes_drawn;
      e->perf_render.draws3d += r.draws3d;
    }
  }
  ek_capture_frame_end(e); // wide: all lanes convert RGBX -> I420 when capturing
  if (ek_lane_idx() == 0) {
    // frame_index already counts this frame
    if (ek_automation_end(&e->automation, e->platform, e->gpu, &e->input, e->frame_index - 1)) e->quit = true;
    u64 presented = e->gpu ? ek_gpu_frame_presented(e->gpu) : 0;
    if (presented && presented != e->presented_seen) {
      e->present_input_ns[presented % 8u] = e->frame_start_ns; // when this frame read its input
      e->present_input_id[presented % 8u] = presented;
      if (presented < e->presented_seen) e->shown_seen = 0; // a new swapchain counts again
      e->presented_seen = presented;
    }
    e->stats_next.gpu_ms = e->gpu ? ek_gpu_frame_time(e->gpu) : 0.0f;
    e->perf_gpu_ms += (f64)e->stats_next.gpu_ms;
    if (e->perf && e->gpu) e->perf_copy_ms += (f64)ek_gpu_copy_time(e->gpu);
    if (e->perf) ek_engine_perf(e);
    e->stats_next.ran_ms = (f32)((f64)(ek_platform_thread_ran_ns() - e->ran_ns) * 1e-6);
    e->stats = e->stats_next;
    e->stats.lanes = ek_lane_count();
    e->stats_next = (ek_stats_t){0};
  }

  ek_lane_check_scratch();
  return true;
}

int ek_engine_shutdown(ek_t *e) {
  ek_game_shutdown(e, e->game);
  ek_video_api_shutdown(e);           // before audio & render go
  ek_capture_stop(e);                 // before the audio goes: it holds the sound
  ek_audio_shutdown(e);               // the device stops before the memory it reads goes
  ek_platform_io_finish(e->platform); // the game's last saves land before the process ends
  ek_automation_shutdown(&e->automation);
  ek_svg_api_shutdown(e);
  ek_net_api_shutdown(e);
  ek_text_api_shutdown(e); // still lane 0: page textures go through the renderer
  ek_lane_sync(); // releases lanes 1..N-1 from their shutdown barrier
  ek_lane_group_join(e->lanes);
  int status = e->failed ? 1 : 0;
  if (e->render) ek_render_shutdown(e->render);
  if (e->gpu) ek_gpu_shutdown(e->gpu);
  ek_gpu_loader_close(e->gpu_loader);
  ek_lane_group_destroy(e->lanes);
  if (e->replay_clip_arena) ek_arena_destroy(e->replay_clip_arena);
  ek_live_loop_shutdown(e);
  if (e->game_arena) ek_arena_destroy(e->game_arena);
  ek_arena_destroy(e->arena); // e lives in here: touch nothing after
  return status;
}

bool ek_window_open(ek_t *e, u32 width, u32 height, const char *title) {
  return ek_window_open_pro(e, &(ek_window_config_t){ .title = title, .width = width, .height = height });
}

// The canvas a window config or ek_canvas_set asks for, by ek.h's rules:
// a size or a scale makes one; a missing side follows the window's aspect.
// False: no canvas.
static bool ek_canvas_resolve(ek_t *e, u32 *width, u32 *height, ek_canvas_scale_t scale,
                              ek_render_canvas_scale_t *out) {
  u32 w = *width, h = *height;
  u32 ow = e->open_width ? e->open_width : 1280, oh = e->open_height ? e->open_height : 720;
  if (!w && !h) {
    if (scale == EK_CANVAS_DEFAULT) return false;
    w = ow;
    h = oh;
  } else if (!w) {
    w = (u32)(((u64)h * ow + oh / 2) / oh);
  } else if (!h) {
    h = (u32)(((u64)w * oh + ow / 2) / ow);
  }
  *width = EK_MAX(w, 1u);
  *height = EK_MAX(h, 1u);
  switch (scale) {
  case EK_CANVAS_FIT: *out = EK_RENDER_CANVAS_FIT; break;
  case EK_CANVAS_STRETCH: *out = EK_RENDER_CANVAS_STRETCH; break;
  case EK_CANVAS_DEFAULT:
  case EK_CANVAS_INTEGER:
  default: *out = EK_RENDER_CANVAS_INTEGER; break;
  }
  return true;
}

bool ek_window_open_pro(ek_t *e, const ek_window_config_t *config) {
  if (e->restarting && e->gpu && e->render) {
    if (config->title) ek_window_set_title(e, config->title);
    return true;
  }
  EK_ASSERT(!e->gpu);
  // Options that contradict each other: say so, and keep the one that wins.
  bool positioned = config->positioned || config->x || config->y;
  if (config->centered && positioned) {
    EK_LOG(EK_LOG_WARN, "engine", "window: centered and positioned; centering");
  }
  if (!config->resizable && (config->min_width || config->min_height || config->max_width || config->max_height)) {
    EK_LOG(EK_LOG_WARN, "engine", "window: size limits need a resizable window; ignoring them");
  }
  e->open_width = config->width ? config->width : 1280;
  e->open_height = config->height ? config->height : 720;
  ek_window_desc_t window = {
    .title = sp_cstr_as_str(config->title ? config->title : "ek"),
    .width = e->open_width,
    .height = e->open_height,
    .resizable = config->resizable,
    .min_width = config->min_width,
    .min_height = config->min_height,
    .max_width = config->max_width,
    .max_height = config->max_height,
    .mode = config->fullscreen ? EK_WINDOW_FULLSCREEN : EK_WINDOW_WINDOWED,
    .centered = config->centered,
    .positioned = positioned && !config->centered,
    .x = config->x,
    .y = config->y,
    .maximized = config->maximized,
    .undecorated = config->undecorated,
    .transparent = config->transparent,
    .always_on_top = config->always_on_top,
    .hidden = e->automation.headless,
  };
  if (!e->gpu_loader) e->gpu_loader = ek_gpu_loader_open(e->arena);
  if (!window.hidden) { // a window system the GPU can draw to (headless runs draw to no window)
    ek_temp_t scratch = ek_scratch_begin(e->arena);
    window.native_kinds = ek_gpu_window_kinds(e->gpu_loader, scratch.arena);
    ek_temp_end(scratch);
  }
  sp_str_t vsync = ek_platform_env(e->platform, "EK_VSYNC");
  ek_gpu_present_t present = sp_str_equal_cstr(vsync, "0") ? EK_GPU_PRESENT_IMMEDIATE : (ek_gpu_present_t)config->present;
  if (ek_platform_window_open(e->platform, &window)) {
    ek_window_state_t opened = ek_platform_window_state(e->platform);
    e->input.window_width = opened.width;
    e->input.window_height = opened.height;
    e->input.window_scale = opened.scale;
    e->input.focused = opened.focused;
    e->monitor_count = ek_platform_monitors(e->platform, e->monitors);
    u32 gpu_most = 0;
    sp_parse_u32_ex(ek_platform_env(e->platform, "EK_GPU_MOST"), &gpu_most);
    ek_gpu_desc_t gpu = {
      .loader = e->gpu_loader,
      .window = ek_platform_native_window(e->platform),
      .device = ek_platform_env(e->platform, "EK_GPU"),
      // Only ask the GPU for alpha when the window system can show it.
      .transparent = config->transparent && (ek_platform_window_caps(e->platform) & EK_WINDOW_CAP_TRANSPARENT),
      .headless = e->automation.headless,
      .present = present,
      .no_pacing = sp_str_equal_cstr(ek_platform_env(e->platform, "EK_PRESENT_WAIT"), "0"),
      .no_bindless = sp_str_equal_cstr(ek_platform_env(e->platform, "EK_BINDLESS"), "0"),
      .most = EK_MB((u64)gpu_most),
      .shader_stats = sp_str_equal_cstr(ek_platform_env(e->platform, "EK_SHADER_STATS"), "1"),
#if defined(EK_DEV)
      .validation = true,
#endif
    };
    ek_temp_t scratch = ek_scratch_begin(e->arena);
    e->gpu = ek_gpu_init(e->arena, scratch.arena, &gpu);
    ek_temp_end(scratch);
    if (e->gpu) e->render = ek_render_init(e->arena, e->platform, e->gpu);
    if (e->render) ek_text_api_init(e);
    u32 cw = config->canvas_width, ch = config->canvas_height;
    ek_render_canvas_scale_t scale;
    if (e->render && ek_canvas_resolve(e, &cw, &ch, config->canvas_scale, &scale)) {
      ek_color_t bars = config->canvas_bars;
      if (!bars.a) bars = EK_BLACK;
      if (!ek_render_set_canvas(e->render, cw, ch, scale, bars)) {
        EK_LOG(EK_LOG_WARN, "engine", "canvas {}x{}: could not make it; drawing at window pixels",
               sp_fmt_uint(cw), sp_fmt_uint(ch));
      }
    }
  }
  if (!e->gpu || !e->render) {
    e->quit = true;
    e->failed = true;
    return false;
  }
  return true;
}

ek_arena_t *ek_arena(ek_t *e) {
  return e->game_arena;
}

bool ek_hot_reloaded(ek_t *e) {
  return e->hot_reloaded;
}

u32 ek_hot_reload_count(ek_t *e) {
  return e->hot_reload_count;
}

void ek_hot_host_set_tick(ek_t *e, ek_hot_tick_fn *fn, void *user) {
  e->hot_tick = fn;
  e->hot_user = user;
}

void ek_hot_host_prepare_unload(ek_t *e) {
  ek_audio_detach_game_callbacks(e);
  ek_ui_clear_base_skin(e->ui);
}

void ek_hot_host_mark_reloaded(ek_t *e, bool reloaded, u32 count) {
  e->hot_reloaded = reloaded;
  e->hot_reload_count = count;
}

void *ek_hot_host_soft_restart(ek_t *e, void *old_state, ek_hot_init_fn *init_fn, ek_hot_shutdown_fn *shutdown_fn) {
  if (shutdown_fn) shutdown_fn(e, old_state);
  ek_audio_detach_game_callbacks(e);
  ek_ui_clear_base_skin(e->ui);
  ek_arena_clear(e->game_arena);
  e->restarting = true;
  void *state = init_fn ? init_fn(e) : NULL;
  e->restarting = false;
  ek_audio_end(e);
  return state;
}

ek_platform_t *ek_hot_host_platform(ek_t *e) { return e->platform; }
ek_arena_t    *ek_hot_host_arena(ek_t *e)    { return e->arena; }
bool           ek_hot_host_is_headless(ek_t *e)  { return e->automation.headless; }
bool           ek_hot_host_is_replaying(ek_t *e) { return e->automation.replaying; }
void           ek_hot_host_fail(ek_t *e)         { e->quit = true; e->failed = true; }
void           ek_hot_host_stop_loop(ek_t *e)    { ek_live_loop_stop(e); }

f32 ek_frame_dt(ek_t *e) {
  return e->frame_dt;
}

f64 ek_time(ek_t *e) {
  return e->time;
}

u64 ek_frame_index(ek_t *e) {
  return e->frame_index ? e->frame_index - 1u : 0u;
}

f32 ek_fps(ek_t *e) {
  return e->fps_sum > 0.0 ? (f32)((f64)e->fps_count / e->fps_sum) : 0.0f;
}

void ek_frame_set_target(ek_t *e, f32 hz) {
  e->target_ns = hz > 0.0f ? (u64)(1e9 / (f64)hz) : 0u;
  e->target_hz = e->target_ns ? hz : 0.0f;
}

void ek_frame_set_smoothing(ek_t *e, bool on) {
  e->frame_smoothing = on;
  e->frame_owed = 0.0f;
}

f32 ek_frame_target(ek_t *e) {
  return e->target_hz;
}

#define EK_FIXED_MAX_STEPS 8u

u32 ek_fixed_steps(ek_t *e, ek_fixed_clock_t *clock, f32 hz) {
  if (!(hz > 0.0f)) return 0;
  f64 step = 1.0 / (f64)hz;
  clock->step = (f32)step;
  clock->accumulator += (f64)e->frame_dt;
  u32 steps = 0;
  while (clock->accumulator >= step && steps < EK_FIXED_MAX_STEPS) {
    clock->accumulator -= step;
    steps++;
  }
  if (steps == EK_FIXED_MAX_STEPS && clock->accumulator >= step) clock->accumulator = 0.0; // too far behind: drop it
  clock->alpha = (f32)(clock->accumulator / step);
  return steps;
}

ek_rng_t *ek_rng(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  return &e->rng;
}

s32 ek_random(ek_t *e, s32 lo, s32 hi) {
  return ek_rng_range(ek_rng(e), lo, hi);
}

void ek_quit(ek_t *e) {
  e->quit = true;
}

bool ek_quit_requested(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  e->quit_taken = true;
  return e->input.quit_requested;
}

static bool ek_key_valid(ek_key_t key) {
  return (u32)key < EK_KEY_COUNT;
}

bool ek_key_down(ek_t *e, ek_key_t key) {
  return ek_key_valid(key) && e->input.keys[key].down;
}

bool ek_key_pressed(ek_t *e, ek_key_t key) {
  return ek_key_valid(key) && ek_button_pressed(e->input.keys[key]);
}

bool ek_key_released(ek_t *e, ek_key_t key) {
  return ek_key_valid(key) && ek_button_released(e->input.keys[key]);
}

bool ek_key_repeated(ek_t *e, ek_key_t key) {
  return ek_key_valid(key) && (ek_button_pressed(e->input.keys[key]) || e->input.keys[key].repeats > 0);
}

u32 ek_key_presses(ek_t *e, ek_key_t key) {
  return ek_key_valid(key) ? ek_button_presses(e->input.keys[key]) : 0;
}

u32 ek_mods(ek_t *e) {
  return e->input.mods;
}

sp_str_t ek_text_input(ek_t *e) {
  return (sp_str_t){ .data = e->input.text, .len = e->input.text_len };
}

sp_str_t ek_clipboard_get(ek_t *e, ek_arena_t *arena) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->automation.replaying) {
    c8 *copy = ek_arena_push(arena, e->replay_clip.len + 1u, 1);
    if (e->replay_clip.len) EK_MEM_COPY(copy, e->replay_clip.data, e->replay_clip.len);
    return (sp_str_t){ .data = copy, .len = e->replay_clip.len };
  }
  return e->platform ? ek_platform_clipboard_get(e->platform, arena) : (sp_str_t){0};
}

void ek_clipboard_set(ek_t *e, sp_str_t text) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->automation.replaying) {
    ek_arena_t *old = e->replay_clip_arena; // text may be what the last call kept
    e->replay_clip_arena = ek_arena_create(EK_MAX(EK_KB(64), (u64)text.len + EK_KB(64)));
    c8 *copy = ek_arena_push(e->replay_clip_arena, text.len + 1u, 1);
    if (text.len) EK_MEM_COPY(copy, text.data, text.len);
    e->replay_clip = (sp_str_t){ .data = copy, .len = text.len };
    if (old) ek_arena_destroy(old);
    return;
  }
  if (e->platform) ek_platform_clipboard_set(e->platform, text);
}

static bool ek_mouse_valid(ek_mouse_button_t button) {
  return (u32)button < EK_MOUSE_BUTTON_COUNT;
}

bool ek_mouse_down(ek_t *e, ek_mouse_button_t button) {
  return ek_mouse_valid(button) && e->input.mouse[button].down;
}

bool ek_mouse_pressed(ek_t *e, ek_mouse_button_t button) {
  return ek_mouse_valid(button) && ek_button_pressed(e->input.mouse[button]);
}

bool ek_mouse_released(ek_t *e, ek_mouse_button_t button) {
  return ek_mouse_valid(button) && ek_button_released(e->input.mouse[button]);
}

// Window pixels to draw coordinates: through the canvas's letterbox (from
// this frame's window size, so the first frame and resizes are right).
static bool ek_canvas_box(ek_t *e, f32 box[4]) {
  return e->render && ek_render_canvas_box(e->render, e->input.window_width, e->input.window_height, box);
}

static ek_vec2_t ek_window_to_draw(ek_t *e, ek_vec2_t p) {
  f32 box[4];
  if (!ek_canvas_box(e, box)) return p;
  u32 cw = ek_canvas_width(e), ch = ek_canvas_height(e);
  return (ek_vec2_t){ (p.x - box[0]) * (f32)cw / box[2], (p.y - box[1]) * (f32)ch / box[3] };
}

ek_vec2_t ek_mouse_pos(ek_t *e) {
  return ek_window_to_draw(e, e->input.mouse_pos);
}

ek_vec2_t ek_mouse_screen(ek_t *e) {
  return e->input.mouse_pos;
}

ek_vec2_t ek_mouse_delta(ek_t *e) {
  ek_vec2_t d = e->input.mouse_delta;
  f32 box[4];
  if (e->mouse_relative || !ek_canvas_box(e, box)) return d;
  return (ek_vec2_t){ d.x * (f32)ek_canvas_width(e) / box[2], d.y * (f32)ek_canvas_height(e) / box[3] };
}

ek_vec2_t ek_mouse_wheel(ek_t *e) {
  return e->input.wheel;
}

static const ek_pad_state_t *ek_pad_state(ek_t *e, u32 slot) {
  return slot < EK_PAD_SLOTS && e->input.pads[slot].connected ? &e->input.pads[slot] : NULL;
}

bool ek_pad_connected(ek_t *e, u32 slot) {
  if (slot == EK_PAD_ANY) {
    for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
      if (e->input.pads[s].connected) return true;
    }
    return false;
  }
  return ek_pad_state(e, slot) != NULL;
}

ek_pad_kind_t ek_pad_kind(ek_t *e, u32 slot) {
  if (slot == EK_PAD_ANY) {
    for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
      if (e->input.pads[s].connected) return e->input.pads[s].kind;
    }
    return EK_PAD_KIND_UNKNOWN;
  }
  const ek_pad_state_t *pad = ek_pad_state(e, slot);
  return pad ? pad->kind : EK_PAD_KIND_UNKNOWN;
}

const char *ek_pad_name(ek_t *e, u32 slot) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!ek_pad_state(e, slot)) return "";
  // The device's own name, not part of the snapshot: a replay shows the
  // name of whatever is plugged in now, or a generic one.
  ek_pad_info_t info = ek_platform_pad_info(e->platform, slot);
  if (!info.connected) return ek_pad_kind_name(e->input.pads[slot].kind);
  c8 *copy = e->pad_names[slot];
  EK_MEM_COPY(copy, info.name, sizeof(e->pad_names[slot]));
  copy[sizeof(e->pad_names[slot]) - 1] = '\0';
  return copy;
}

// The button's state on slot, or (EK_PAD_ANY) whether any pad's passes test.
typedef bool ek_pad_test_t(ek_button_t b);

static bool ek_pad_test_down(ek_button_t b) { return b.down; }
static bool ek_pad_test_pressed(ek_button_t b) { return ek_button_pressed(b); }
static bool ek_pad_test_released(ek_button_t b) { return ek_button_released(b); }

static bool ek_pad_button_test(ek_t *e, u32 slot, ek_pad_button_t button, ek_pad_test_t *test) {
  if ((u32)button >= EK_PAD_BUTTON_COUNT) return false;
  if (slot == EK_PAD_ANY) {
    for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
      if (e->input.pads[s].connected && test(e->input.pads[s].buttons[button])) return true;
    }
    return false;
  }
  const ek_pad_state_t *pad = ek_pad_state(e, slot);
  return pad && test(pad->buttons[button]);
}

bool ek_pad_down(ek_t *e, u32 slot, ek_pad_button_t button) {
  return ek_pad_button_test(e, slot, button, ek_pad_test_down);
}

bool ek_pad_pressed(ek_t *e, u32 slot, ek_pad_button_t button) {
  return ek_pad_button_test(e, slot, button, ek_pad_test_pressed);
}

bool ek_pad_released(ek_t *e, u32 slot, ek_pad_button_t button) {
  return ek_pad_button_test(e, slot, button, ek_pad_test_released);
}

f32 ek_pad_axis(ek_t *e, u32 slot, ek_pad_axis_t axis) {
  if ((u32)axis >= EK_PAD_AXIS_COUNT) return 0.0f;
  if (slot == EK_PAD_ANY) { // the largest value any pad reports
    f32 best = 0.0f;
    for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
      f32 v = e->input.pads[s].connected ? e->input.pads[s].axes[axis] : 0.0f;
      if ((v < 0.0f ? -v : v) > (best < 0.0f ? -best : best)) best = v;
    }
    return best;
  }
  const ek_pad_state_t *pad = ek_pad_state(e, slot);
  return pad ? pad->axes[axis] : 0.0f;
}

#define EK_PAD_DEADZONE 0.15f

static ek_vec2_t ek_pad_stick_of(const ek_pad_state_t *pad, ek_pad_stick_t stick) {
  u32 x = stick == EK_PAD_STICK_RIGHT ? EK_PAD_AXIS_RIGHT_X : EK_PAD_AXIS_LEFT_X;
  ek_vec2_t v = { pad->axes[x], pad->axes[x + 1] };
  f32 len = ek_sqrtf(v.x * v.x + v.y * v.y);
  if (len <= EK_PAD_DEADZONE) return (ek_vec2_t){0};
  // Rescale so the edge of the deadzone is 0 and full travel is 1.
  f32 scaled = EK_MIN((len - EK_PAD_DEADZONE) / (1.0f - EK_PAD_DEADZONE), 1.0f);
  return (ek_vec2_t){ v.x / len * scaled, v.y / len * scaled };
}

ek_vec2_t ek_pad_stick(ek_t *e, u32 slot, ek_pad_stick_t stick) {
  if (slot == EK_PAD_ANY) {
    for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
      if (!e->input.pads[s].connected) continue;
      ek_vec2_t v = ek_pad_stick_of(&e->input.pads[s], stick);
      if (v.x != 0.0f || v.y != 0.0f) return v;
    }
    return (ek_vec2_t){0};
  }
  const ek_pad_state_t *pad = ek_pad_state(e, slot);
  return pad ? ek_pad_stick_of(pad, stick) : (ek_vec2_t){0};
}

void ek_pad_rumble(ek_t *e, u32 slot, f32 low, f32 high, f32 seconds) {
  EK_ASSERT(ek_lane_idx() == 0);
  for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
    if ((slot != EK_PAD_ANY && s != slot) || !e->input.pads[s].connected) continue;
    if (!(e->input.pads[s].caps & EK_PAD_CAP_RUMBLE)) continue;
    ek_platform_pad_rumble(e->platform, s, low, high);
    e->pad_rumble_left[s] = seconds > 0.0f && (low > 0.0f || high > 0.0f) ? seconds : 0.0f;
  }
}

void ek_pad_light(ek_t *e, u32 slot, ek_color_t color) {
  EK_ASSERT(ek_lane_idx() == 0);
  for (u32 s = 0; s < EK_PAD_SLOTS; s++) {
    if ((slot != EK_PAD_ANY && s != slot) || !e->input.pads[s].connected) continue;
    if (e->input.pads[s].caps & EK_PAD_CAP_LIGHT) ek_platform_pad_light(e->platform, s, color.r, color.g, color.b);
  }
}

const ek_input_t *ek_input(ek_t *e) {
  return &e->input;
}

// ---------------------------------------------------------------------------
// Window extras, monitors, waiting, URLs, text input, key labels, drops

// Logical units (ek.h) and the pixels platforms take: one divisor, the
// window's content scale, so positions, sizes and monitor rects add up.
static f32 ek_desktop_scale(ek_t *e) {
  return e->input.window_scale > 0.0f ? e->input.window_scale : 1.0f;
}

static u32 ek_to_pixels(ek_t *e, u32 logical) {
  return logical ? EK_MAX((u32)((f32)logical * ek_desktop_scale(e) + 0.5f), 1u) : 0;
}

static s32 ek_to_pixels_s(ek_t *e, s32 logical) {
  f32 v = (f32)logical * ek_desktop_scale(e);
  return (s32)(v + (v < 0.0f ? -0.5f : 0.5f));
}

static s32 ek_to_logical_s(ek_t *e, s32 pixels) {
  f32 v = (f32)pixels / ek_desktop_scale(e);
  return (s32)(v + (v < 0.0f ? -0.5f : 0.5f));
}

static u32 ek_to_logical(ek_t *e, u32 pixels) {
  return (u32)((f32)pixels / ek_desktop_scale(e) + 0.5f);
}

ek_vec2_t ek_window_position(ek_t *e) {
  s32 x = 0, y = 0;
  ek_platform_window_position(e->platform, &x, &y);
  return (ek_vec2_t){ (f32)x / ek_desktop_scale(e), (f32)y / ek_desktop_scale(e) };
}

void ek_window_set_position(ek_t *e, s32 x, s32 y) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_position(e->platform, ek_to_pixels_s(e, x), ek_to_pixels_s(e, y));
}

void ek_window_set_icon(ek_t *e, const void *rgba, u32 width, u32 height) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_icon(e->platform, rgba, width, height);
}

void ek_window_set_opacity(ek_t *e, f32 opacity) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_opacity(e->platform, opacity);
}

void ek_window_focus(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_focus(e->platform);
}

bool ek_window_drag(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  bool replaying = e->automation.replaying && !e->automation.replay_done; // the script's mouse isn't the pointer
  if (!(ek_platform_window_caps(e->platform) & EK_WINDOW_CAP_DRAG) || replaying) return false;
  return ek_platform_window_drag(e->platform);
}

// Draw coordinates to window pixels (the other way from ek_window_to_draw), rounded outwards; only sent when changed.
bool ek_window_set_input_region(ek_t *e, const ek_rect_t *rects, u32 count) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!(ek_platform_window_caps(e->platform) & EK_WINDOW_CAP_INPUT_REGION)) return false;
  if (!rects) count = 0;
  if (count > EK_INPUT_REGION_MAX) {
    EK_LOG(EK_LOG_WARN, "window", "an input region of {} rects: only the first {} count", sp_fmt_uint(count),
           sp_fmt_uint(EK_INPUT_REGION_MAX));
    count = EK_INPUT_REGION_MAX;
  }
  f32 box[4] = { 0, 0, 1, 1 };
  f32 sx = 1, sy = 1;
  if (ek_canvas_box(e, box)) {
    sx = box[2] / (f32)ek_canvas_width(e);
    sy = box[3] / (f32)ek_canvas_height(e);
  } else {
    box[0] = box[1] = 0;
  }
  ek_window_rect_t out[EK_INPUT_REGION_MAX];
  for (u32 i = 0; i < count; i++) {
    ek_rect_t r = rects[i];
    f32 x0 = ek_floorf(box[0] + r.x * sx), y0 = ek_floorf(box[1] + r.y * sy);
    f32 x1 = ek_ceilf(box[0] + (r.x + EK_MAX(r.width, 0.0f)) * sx), y1 = ek_ceilf(box[1] + (r.y + EK_MAX(r.height, 0.0f)) * sy);
    out[i] = (ek_window_rect_t){ (s32)x0, (s32)y0, (u32)EK_MAX(x1 - x0, 0.0f), (u32)EK_MAX(y1 - y0, 0.0f) };
  }
  if (count == e->input_region_count && EK_MEM_EQ(out, e->input_region, count * sizeof(out[0]))) return true;
  EK_MEM_COPY(e->input_region, out, count * sizeof(out[0]));
  e->input_region_count = count;
  ek_platform_window_set_input_region(e->platform, out, count);
  return true;
}

u32 ek_monitor_count(ek_t *e) {
  return e->monitor_count;
}

ek_monitor_t ek_monitor(ek_t *e, u32 index) {
  if (index >= e->monitor_count) return (ek_monitor_t){0};
  ek_monitor_t m = e->monitors[index];
  m.x = ek_to_logical_s(e, m.x);
  m.y = ek_to_logical_s(e, m.y);
  m.width = ek_to_logical(e, m.width);
  m.height = ek_to_logical(e, m.height);
  m.work_x = ek_to_logical_s(e, m.work_x);
  m.work_y = ek_to_logical_s(e, m.work_y);
  m.work_width = ek_to_logical(e, m.work_width);
  m.work_height = ek_to_logical(e, m.work_height);
  return m;
}

bool ek_monitors_changed(ek_t *e) {
  return e->input.monitors_changed;
}

u32 ek_window_monitor(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  return ek_platform_window_monitor(e->platform);
}

void ek_frame_wait_events(ek_t *e, f32 timeout_seconds) {
  e->wait_seconds = timeout_seconds > 0.0f ? EK_MIN(timeout_seconds, 3600.0f) : 0.0f;
}

ek_date_t ek_date_now(ek_t *e) {
  (void)e;
  ek_date_t d;
  ek_platform_date_now(&d);
  return d;
}

bool ek_system(ek_t *e, ek_system_t *out) {
  ek_temp_t t = ek_scratch_begin(NULL);
  bool ok = ek_platform_system(e->platform, t.arena, out);
  ek_temp_end(t);
  return ok;
}

ek_stats_t ek_stats(ek_t *e) {
  return e->stats;
}

bool ek_open_url(ek_t *e, const char *url) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->automation.replaying) return false; // a replay opens nothing
  return ek_platform_open_url(e->platform, sp_cstr_as_str(url));
}

u32 ek_arg_count(ek_t *e) {
  return ek_platform_arg_count(e->platform);
}

sp_str_t ek_arg(ek_t *e, u32 index) {
  return ek_platform_arg(e->platform, index);
}

sp_str_t ek_env(ek_t *e, const char *name) {
  EK_ASSERT(ek_lane_idx() == 0); // the web copies the value into the permanent arena
  return ek_platform_env(e->platform, name);
}

void ek_text_input_start(ek_t *e, ek_rect_t field) {
  EK_ASSERT(ek_lane_idx() == 0);
  e->text_input_off = false;
  f32 box[4];
  if (ek_canvas_box(e, box)) { // draw coordinates to window pixels
    f32 sx = box[2] / (f32)ek_canvas_width(e), sy = box[3] / (f32)ek_canvas_height(e);
    field = (ek_rect_t){ box[0] + field.x * sx, box[1] + field.y * sy, field.width * sx, field.height * sy };
  }
  ek_platform_text_input_start(e->platform, (s32)field.x, (s32)field.y, (u32)EK_MAX(field.width, 0.0f),
                               (u32)EK_MAX(field.height, 0.0f));
}

void ek_text_input_stop(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  e->text_input_off = true;
  ek_platform_text_input_stop(e->platform);
}

bool ek_text_input_active(ek_t *e) {
  return !e->text_input_off;
}

const char *ek_key_label(ek_t *e, ek_key_t key) {
  EK_ASSERT(ek_lane_idx() == 0);
  if ((u32)key >= EK_KEY_COUNT) return "";
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_str_t label = ek_platform_key_label(e->platform, key, scratch.arena);
  c8 *out = e->key_labels[key];
  u32 n = EK_MIN(label.len, (u32)sizeof(e->key_labels[key]) - 1u);
  EK_MEM_COPY(out, label.data, n);
  out[n] = '\0';
  ek_temp_end(scratch);
  return out;
}

u32 ek_dropped_count(ek_t *e) {
  return e->input.drop_count;
}

sp_str_t ek_dropped_path(ek_t *e, u32 index) {
  if (index >= e->input.drop_count) return (sp_str_t){0};
  const ek_input_drop_t *d = &e->input.drops[index];
  return (sp_str_t){ .data = e->input.drop_text + d->offset, .len = d->len };
}

ek_vec2_t ek_dropped_pos(ek_t *e, u32 index) {
  return index < e->input.drop_count ? ek_window_to_draw(e, e->input.drops[index].pos) : (ek_vec2_t){0};
}

u64 ek_dropped_size(ek_t *e, u32 index) {
  return index < e->input.drop_count ? ek_platform_drop_size(e->platform, ek_dropped_path(e, index)) : 0u;
}

bool ek_dropped_read(ek_t *e, u32 index, ek_arena_t *arena, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  if (index >= e->input.drop_count) return false;
  return ek_platform_drop_read(e->platform, ek_dropped_path(e, index), arena, out) == EK_OK;
}

ek_events_t ek_events(ek_t *e) {
  return e->events;
}

void ek_cursor_set(ek_t *e, ek_cursor_t cursor) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_cursor_set(e->platform, cursor);
}

void ek_cursor_show(ek_t *e, bool visible) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_cursor_show(e->platform, visible);
}

void ek_mouse_set_relative(ek_t *e, bool relative) {
  EK_ASSERT(ek_lane_idx() == 0);
  e->mouse_relative = relative;
  ek_platform_mouse_set_relative(e->platform, relative);
}

u32 ek_screen_width(ek_t *e) {
  return e->input.window_width;
}

u32 ek_screen_height(ek_t *e) {
  return e->input.window_height;
}

ek_window_t ek_window(ek_t *e) {
  ek_window_state_t live = ek_platform_window_state(e->platform);
  return (ek_window_t){
    .width = e->input.window_width,
    .height = e->input.window_height,
    .scale = e->input.window_scale,
    .resized = e->input.window_resized,
    .focused = e->input.focused,
    .mouse_inside = live.mouse_inside,
    .minimized = live.minimized,
    .maximized = live.maximized,
    .fullscreen = live.fullscreen,
  };
}

void ek_window_set_title(ek_t *e, const char *title) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_title(e->platform, sp_cstr_as_str(title ? title : ""));
}

void ek_window_set_size(ek_t *e, u32 width, u32 height) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_size(e->platform, ek_to_pixels(e, width), ek_to_pixels(e, height));
}

void ek_window_set_size_limits(ek_t *e, u32 min_width, u32 min_height, u32 max_width, u32 max_height) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_size_limits(e->platform, ek_to_pixels(e, min_width), ek_to_pixels(e, min_height),
                                     ek_to_pixels(e, max_width), ek_to_pixels(e, max_height));
}

void ek_window_set_fullscreen(ek_t *e, bool fullscreen) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_set_mode(e->platform, fullscreen ? EK_WINDOW_FULLSCREEN : EK_WINDOW_WINDOWED);
}

void ek_window_maximize(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_maximize(e->platform);
}

void ek_window_minimize(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_minimize(e->platform);
}

void ek_window_restore(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_platform_window_restore(e->platform);
}

void ek_window_set_present(ek_t *e, ek_present_t present) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->gpu) ek_gpu_set_present(e->gpu, (ek_gpu_present_t)present);
}

void ek_screenshot(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_automation_screenshot(&e->automation, e->gpu, sp_cstr_as_str(path), e->frame_index ? e->frame_index - 1 : 0);
}

void ek_draw_begin(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  e->drawing = true;
  e->drew = true;
  if (e->render) {
    ek_render_begin(e->render);
    ek_text_api_frame_begin(e);
  }
}

void ek_draw_end(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0 && e->drawing);
  ek_ui_engine_end(e); // the UI, over everything
  e->drawing = false;
}

void ek_clear(ek_t *e, ek_color_t color) {
  EK_ASSERT(e->drawing);
  if (e->render) ek_render_clear(e->render, color);
}

void ek_draw_rect(ek_t *e, ek_rect_t rect, ek_color_t color) {
  EK_ASSERT(e->drawing);
  if (e->render) ek_render_rect(e->render, rect, color);
}

void ek_draw_quad(ek_t *e, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_vec2_t d, ek_color_t color) {
  EK_ASSERT(e->drawing);
  if (e->render) ek_render_quad(e->render, a, b, c, d, color);
}

// ---------------------------------------------------------------------------
// Textures

static ek_gpu_texture_h ek_tex(ek_texture_t t) {
  return (ek_gpu_texture_h){ t.v };
}

static u32 ek_texture_flags(const ek_texture_config_t *c) {
  return (c->mipmaps ? EK_RENDER_TEXTURE_MIPMAPS : 0u) | (c->linear ? EK_RENDER_TEXTURE_LINEAR : 0u);
}

static ek_texture_t ek_texture_made(ek_t *e, ek_gpu_texture_h t, const ek_texture_config_t *c) {
  if (t.v) ek_render_texture_sampling_part(e->render, t, (s32)c->filter, (s32)c->wrap);
  return (ek_texture_t){ t.v };
}

ek_texture_t ek_texture_create_pro(ek_t *e, u32 width, u32 height, const void *rgba, const ek_texture_config_t *config) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  if (!e->render) return (ek_texture_t){0};
  return ek_texture_made(e, ek_render_texture_create_pro(e->render, width, height, rgba, ek_texture_flags(config)), config);
}

ek_texture_t ek_texture_create(ek_t *e, u32 width, u32 height, const void *rgba) {
  return ek_texture_create_pro(e, width, height, rgba, &(ek_texture_config_t){0});
}

ek_texture_t ek_render_target_create(ek_t *e, u32 width, u32 height) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  if (!e->render) return (ek_texture_t){0};
  return (ek_texture_t){ ek_render_texture_create(e->render, width, height, NULL, true).v };
}

ek_texture_t ek_texture_load(ek_t *e, const char *path) {
  return ek_texture_load_pro(e, path, &(ek_texture_config_t){0});
}

ek_texture_t ek_texture_load_pro(ek_t *e, const char *path, const ek_texture_config_t *config) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  if (!e->render) return (ek_texture_t){0};
  ek_temp_t file_scope = ek_scratch_begin(NULL);
  ek_temp_t work = ek_scratch_begin(file_scope.arena);
  ek_texture_t t = {0};
  sp_mem_slice_t file;
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  ek_err_t err = ek_platform_read_data(e->platform, file_scope.arena, name, &file);
  ek_image_t image;
  if (err == EK_OK) err = ek_image_decode(file_scope.arena, work.arena, file, &image);
  if (err == EK_OK) {
    t = ek_texture_made(e, ek_render_texture_create_pro(e->render, image.width, image.height, image.rgba,
                                                         ek_texture_flags(config)), config);
    if (t.v) ek_reload_watch_texture(e, t.v, name, config);
  } else {
    EK_LOG(EK_LOG_ERROR, "texture", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
  }
  ek_temp_end(work);
  ek_temp_end(file_scope);
  return t;
}

ek_image_t ek_image_load(ek_t *e, ek_arena_t *arena, const char *path) {
  ek_temp_t t = ek_scratch_begin(arena);
  ek_image_t image = {0};
  sp_mem_slice_t file;
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  ek_err_t err = ek_platform_read_data(e->platform, t.arena, name, &file);
  if (err == EK_OK) {
    err = ek_image_decode(arena, t.arena, file, &image);
  }
  if (err != EK_OK) EK_LOG(EK_LOG_ERROR, "image", "{}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
  ek_temp_end(t);
  return image;
}

ek_texture_t ek_texture_from_image(ek_t *e, ek_image_t image, const ek_texture_config_t *config) {
  if (!ek_image_valid(image)) return (ek_texture_t){0};
  return ek_texture_create_pro(e, image.width, image.height, image.rgba, config ? config : &(ek_texture_config_t){0});
}

bool ek_texture_update(ek_t *e, ek_texture_t texture, const void *rgba) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  return e->render && ek_render_texture_update(e->render, ek_tex(texture), rgba);
}

void ek_texture_set_filter(ek_t *e, ek_texture_t texture, ek_filter_t filter) {
  if (!e->render || !texture.v) return;
  ek_render_texture_sampling_part(e->render, ek_tex(texture), (s32)filter, -1);
}

void ek_texture_set_wrap(ek_t *e, ek_texture_t texture, ek_wrap_t wrap) {
  if (!e->render || !texture.v) return;
  ek_render_texture_sampling_part(e->render, ek_tex(texture), -1, (s32)wrap);
}

u32 ek_texture_width(ek_t *e, ek_texture_t texture) {
  u32 w = 0, h = 0;
  if (e->render && texture.v) ek_render_texture_size(e->render, ek_tex(texture), &w, &h);
  return w;
}

u32 ek_texture_height(ek_t *e, ek_texture_t texture) {
  u32 w = 0, h = 0;
  if (e->render && texture.v) ek_render_texture_size(e->render, ek_tex(texture), &w, &h);
  return h;
}

void ek_texture_unload(ek_t *e, ek_texture_t texture) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  ek_reload_unwatch_texture(e, texture.v);
  if (e->render) ek_render_texture_destroy(e->render, ek_tex(texture));
}

// ---------------------------------------------------------------------------
// Textured draws

void ek_draw_texture_rect(ek_t *e, ek_texture_t texture, ek_rect_t src, ek_rect_t dst, ek_color_t tint) {
  EK_ASSERT(e->drawing);
  if (e->render) ek_render_texture_rect(e->render, ek_tex(texture), src, dst, tint);
}

void ek_draw_texture(ek_t *e, ek_texture_t texture, ek_vec2_t position, ek_color_t tint) {
  f32 w = (f32)ek_texture_width(e, texture), h = (f32)ek_texture_height(e, texture);
  ek_draw_texture_rect(e, texture, (ek_rect_t){ 0, 0, w, h }, (ek_rect_t){ position.x, position.y, w, h }, tint);
}

void ek_draw_texture_pro(ek_t *e, ek_texture_t texture, ek_rect_t src, ek_rect_t dst, ek_vec2_t origin, f32 rotation,
                         ek_color_t tint) {
  EK_ASSERT(e->drawing);
  if (e->render) ek_render_texture_spun(e->render, ek_tex(texture), src, dst, origin, rotation * (EK_PI / 180.0f), tint);
}

// ---------------------------------------------------------------------------
// Draw state and views

s32 ek_draw_layer(ek_t *e, s32 layer) {
  return e->render ? ek_render_set_layer(e->render, layer) : 0;
}

f32 ek_draw_depth(ek_t *e, f32 depth) {
  return e->render ? ek_render_set_depth(e->render, depth) : 0.0f;
}

ek_blend_t ek_draw_blend(ek_t *e, ek_blend_t blend) {
  return e->render ? (ek_blend_t)ek_render_set_blend(e->render, (ek_render_blend_t)blend) : EK_BLEND_ALPHA;
}

ek_clip_t ek_draw_clip(ek_t *e, ek_clip_t clip) {
  if (!e->render) return (ek_clip_t){0};
  ek_render_clip_t before = ek_render_set_clip(e->render, (ek_render_clip_t){ clip.on, clip.rect });
  return (ek_clip_t){ before.on, before.rect };
}

// 3D views (ek_3d_api.c, after this file).
static void ek_3d_view_begin(ek_t *e, const ek_view_t *view);
static void ek_3d_view_end(ek_t *e);

void ek_view_begin(ek_t *e, const ek_view_t *view) {
  EK_ASSERT(e->drawing);
  EK_ASSERT(!(view->target.v && view->screen) && "a view draws to a render target or to the screen, not both");
  EK_ASSERT(!(view->camera && view->camera3d) && "a view has a 2D camera or a 3D one, not both");
  e->view_depth++;
  if (!e->render) return;
  ek_render_view_desc_t desc = {
    .target = ek_tex(view->target),
    .screen = view->screen,
    .has_camera = view->camera != NULL,
    .clear = view->clear,
    .clear_color = view->clear_color,
  };
  if (view->camera) desc.camera = *view->camera;
  ek_render_view_begin(e->render, &desc);
  if (view->camera3d) ek_3d_view_begin(e, view);
}

void ek_view_end(ek_t *e) {
  EK_ASSERT(e->view_depth > 0 && "ek_view_end without a begin");
  if (e->render) {
    ek_3d_view_end(e);
    ek_render_view_end(e->render);
  }
  e->view_depth--;
}

// ---------------------------------------------------------------------------
// Canvas

u32 ek_canvas_width(ek_t *e) {
  u32 w = e->input.window_width, h = e->input.window_height;
  if (e->render) ek_render_target_size(e->render, e->input.window_width, e->input.window_height, &w, &h);
  return w;
}

u32 ek_canvas_height(ek_t *e) {
  u32 w = e->input.window_width, h = e->input.window_height;
  if (e->render) ek_render_target_size(e->render, e->input.window_width, e->input.window_height, &w, &h);
  return h;
}

void ek_canvas_set(ek_t *e, u32 width, u32 height, ek_canvas_scale_t scale) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  if (!e->render) return;
  ek_render_canvas_scale_t rs = EK_RENDER_CANVAS_INTEGER;
  if (!ek_canvas_resolve(e, &width, &height, scale, &rs)) width = height = 0;
  if (!ek_render_set_canvas(e->render, width, height, rs, (ek_color_t){0})) {
    EK_LOG(EK_LOG_WARN, "engine", "canvas {}x{}: could not make it; drawing at window pixels", sp_fmt_uint(width),
           sp_fmt_uint(height));
  }
}

void ek_canvas_bars(ek_t *e, ek_color_t color) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!color.a) color = EK_BLACK;
  if (e->render) ek_render_canvas_bars(e->render, color);
}
