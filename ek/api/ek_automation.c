// Automation: runs without a person at the keyboard. Developer overrides
// (desktop; the web has no files yet):
//
//   EK_RECORD=path        write every frame's input and dt as an input script
//   EK_REPLAY=path        play an input script instead of the keyboard and mouse;
//                         the game quits after its last frame
//   EK_REPLAY_THEN=live   ...or hand over to the real keyboard and mouse there
//   EK_SCREENSHOT=60:a.png,120:b.png   PNGs after those frames render
//   EK_HEADLESS=1         hidden window, offscreen rendering, no vsync (as fast
//                         as the machine goes): CI
//
// Input scripts are described in input/ek_input_script.h. A replay is exact
// when the game reads time only through ek_frame_dt and input only through
// ek.h: the snapshot, dt and window size are the recorded ones, frame for
// frame. Real close requests still stop a replay.
//
// All of it runs on lane 0: building the frame's events in Begin, screenshots
// after Render.

// Events for one frame: the platform's queue, plus what a script or a
// hand-over adds.
#define EK_AUTOMATION_EVENTS (EK_EVENT_CAPACITY * 2u)
#define EK_AUTOMATION_INJECT ((u32)EK_KEY_COUNT + (u32)EK_MOUSE_BUTTON_COUNT + 2u)
#define EK_AUTOMATION_RECORD_BYTES EK_KB(256) // one frame's text: far more than 1024 events need
#define EK_AUTOMATION_SHOT_RETRIES 30u        // frames to wait for something to be drawn

typedef struct {
  ek_event_t events[EK_AUTOMATION_EVENTS];
  u32 event_count;
  u32 dropped; // events past capacity this frame
  ek_event_queue_t strings; // the frame's event strings (only its string part is used)

  // Replay
  bool replaying;
  bool live_after; // EK_REPLAY_THEN=live
  bool replay_done;
  ek_script_t script;
  u64 next;
  f32 dt;
  ek_event_t inject[EK_AUTOMATION_INJECT]; // the hand-over to live input, next frame
  u32 inject_count;

  // EK_SCREENSHOT, as a script of screenshot lines
  ek_script_t shots;
  u64 shots_next;

  // Recording
  bool recording;
  ek_file_t record;
  ek_script_text_t text;
  f32 record_dt;
  u64 recorded_frames;
  sp_str_t record_path;

  // The screenshot waiting for its frame to render
  bool shot_pending;
  u32 shot_tries;
  u32 shot_read; // where nothing can wait for the pixels: the copy on its way
  u64 shot_frame;
  c8 shot_path[512];
  u32 shot_path_len;

  bool headless;
} ek_automation_t;

static sp_str_t ek_automation_shot_path(ek_automation_t *a) {
  return (sp_str_t){ .data = a->shot_path, .len = a->shot_path_len };
}

// Asks for a screenshot of the frame in progress.
static void ek_automation_screenshot(ek_automation_t *a, ek_gpu_t *gpu, sp_str_t path, u64 frame) {
  if (!path.len || path.len >= sizeof(a->shot_path)) {
    EK_LOG(EK_LOG_WARN, "automation", "screenshot: path empty or longer than {} bytes", sp_fmt_uint(sizeof(a->shot_path) - 1));
    return;
  }
  if (a->shot_pending) {
    EK_LOG(EK_LOG_WARN, "automation", "screenshot {} replaces {} (one per frame)", sp_fmt_str(path),
           sp_fmt_str(ek_automation_shot_path(a)));
  }
  EK_MEM_COPY(a->shot_path, path.data, path.len);
  a->shot_path_len = path.len;
  a->shot_pending = true;
  a->shot_tries = 0;
  a->shot_frame = frame;
  if (gpu) ek_gpu_screenshot_request(gpu);
}

// Reads EK_* overrides. False when one is unusable (a script that doesn't
// parse, a file that can't be opened): automated runs fail loudly.
static bool ek_automation_init(ek_automation_t *a, ek_platform_t *p, ek_arena_t *arena) {
  *a = (ek_automation_t){ .dt = EK_SCRIPT_DEFAULT_DT, .record_dt = EK_SCRIPT_DEFAULT_DT };
  a->headless = ek_platform_env(p, "EK_HEADLESS").len > 0 && !sp_str_equal_cstr(ek_platform_env(p, "EK_HEADLESS"), "0");
  ek_temp_t scratch = ek_scratch_begin(arena);

  sp_str_t replay = ek_platform_env(p, "EK_REPLAY");
  if (replay.len) {
    sp_mem_slice_t file;
    ek_err_t err = ek_platform_file_read(p, arena, replay, &file);
    if (err != EK_OK) {
      EK_LOG(EK_LOG_ERROR, "automation", "EK_REPLAY={}: can't read it ({})", sp_fmt_str(replay), sp_fmt_cstr(ek_err_name(err)));
      ek_temp_end(scratch);
      return false;
    }
    ek_script_error_t perr;
    sp_str_t text = { .data = (const c8 *)file.data, .len = (u32)file.len };
    if (ek_script_parse(arena, scratch.arena, text, &a->script, &perr) != EK_OK) {
      EK_LOG(EK_LOG_ERROR, "automation", "EK_REPLAY={}: {}", sp_fmt_str(replay), sp_fmt_cstr(perr.message));
      ek_temp_end(scratch);
      return false;
    }
    a->replaying = true;
    a->live_after = sp_str_equal_cstr(ek_platform_env(p, "EK_REPLAY_THEN"), "live");
    u64 last = a->script.count ? a->script.items[a->script.count - 1].frame : 0;
    EK_LOG(EK_LOG_INFO, "automation", "replaying {}: {} lines over {} frames", sp_fmt_str(replay),
           sp_fmt_uint(a->script.count), sp_fmt_uint(last + 1));
  }

  // EK_SCREENSHOT=60:a.png,120:b.png becomes '60 screenshot "a.png"' lines:
  // entries split at commas, each at its first colon (so C:\ paths work).
  sp_str_t shots = ek_platform_env(p, "EK_SCREENSHOT");
  if (shots.len) {
    c8 *text = ek_arena_push(arena, (u64)shots.len * 16u + 64u, 1); // "1:a" grows to 18 bytes
    u32 len = 0;
    bool in_path = false;
    for (u32 i = 0; i < shots.len; i++) {
      c8 c = shots.data[i];
      if (!in_path && c == ':') {
        EK_MEM_COPY(text + len, " screenshot \"", 13);
        len += 13;
        in_path = true;
      } else if (c == ',') {
        if (in_path) text[len++] = '"';
        text[len++] = '\n';
        in_path = false;
      } else {
        text[len++] = c;
      }
    }
    if (in_path) text[len++] = '"';
    ek_script_error_t perr;
    if (ek_script_parse(arena, scratch.arena, (sp_str_t){ .data = text, .len = len }, &a->shots, &perr) != EK_OK) {
      EK_LOG(EK_LOG_ERROR, "automation", "EK_SCREENSHOT={}: want frame:path[,frame:path] ({})", sp_fmt_str(shots),
             sp_fmt_cstr(perr.message));
      ek_temp_end(scratch);
      return false;
    }
  }
  ek_temp_end(scratch);

  sp_str_t record = ek_platform_env(p, "EK_RECORD");
  if (record.len) {
    ek_err_t err = ek_platform_file_create(p, &a->record, record);
    if (err != EK_OK) {
      EK_LOG(EK_LOG_ERROR, "automation", "EK_RECORD={}: can't create it ({})", sp_fmt_str(record), sp_fmt_cstr(ek_err_name(err)));
      return false;
    }
    a->recording = true;
    a->record_path = record;
    a->text = (ek_script_text_t){ .data = ek_arena_push(arena, EK_AUTOMATION_RECORD_BYTES, 1), .cap = EK_AUTOMATION_RECORD_BYTES };
    EK_LOG(EK_LOG_INFO, "automation", "recording input to {}", sp_fmt_str(record));
  }
  return true;
}

static void ek_automation_push(ek_automation_t *a, ek_event_t ev) {
  if (a->event_count == EK_AUTOMATION_EVENTS) {
    a->dropped++;
    return;
  }
  a->events[a->event_count++] = ev;
}

// An event that names a string: the string goes into this frame's table.
static void ek_automation_push_named(ek_automation_t *a, ek_event_t ev, sp_str_t s) {
  u32 index = ek_event_push_string(&a->strings, s);
  if (index == UINT32_MAX) {
    a->dropped++;
    return;
  }
  ev.drop.path = index;
  ek_automation_push(a, ev);
}

static void ek_automation_run_item(ek_automation_t *a, ek_gpu_t *gpu, const ek_script_item_t *it, u64 frame) {
  switch (it->kind) {
    case EK_SCRIPT_EVENT:      ek_automation_push(a, it->event); break;
    case EK_SCRIPT_DROP:       ek_automation_push_named(a, it->event, it->path); break;
    case EK_SCRIPT_DT:         a->dt = it->dt; break;
    case EK_SCRIPT_SCREENSHOT: ek_automation_screenshot(a, gpu, it->path, frame); break;
  }
}

// Begin, lane 0, after the platform's poll: this frame's events and dt.
static void ek_automation_begin(ek_automation_t *a, ek_platform_t *p, ek_gpu_t *gpu, const ek_input_t *in, u64 frame,
                                f32 live_dt, ek_events_t *events, f32 *dt) {
  a->event_count = 0;
  a->dropped = 0;
  ek_event_queue_clear(&a->strings);
  for (u32 i = 0; i < a->inject_count; i++) ek_automation_push(a, a->inject[i]);
  a->inject_count = 0;

  ek_events_t live = ek_platform_events(p);
  for (u32 i = 0; i < live.count; i++) {
    // A replay ignores the real keyboard and mouse, not a real close.
    const ek_event_t *ev = &live.items[i];
    if (a->replaying && ev->type != EK_EVENT_QUIT_REQUESTED) continue;
    if (ev->type == EK_EVENT_FILE_DROPPED) {
      if (ev->drop.path < live.string_count) ek_automation_push_named(a, *ev, live.strings[ev->drop.path]);
    } else {
      ek_automation_push(a, *ev);
    }
  }
  if (a->replaying) {
    while (a->next < a->script.count && a->script.items[a->next].frame <= frame) {
      ek_automation_run_item(a, gpu, &a->script.items[a->next++], frame);
    }
    if (a->next == a->script.count) a->replay_done = true;
  }
  while (a->shots_next < a->shots.count && a->shots.items[a->shots_next].frame <= frame) {
    ek_automation_run_item(a, gpu, &a->shots.items[a->shots_next++], frame);
  }
  if (a->shot_pending && a->shot_frame != frame && gpu) ek_gpu_screenshot_request(gpu); // still waiting to draw
  if (a->dropped) {
    EK_LOG(EK_LOG_WARN, "automation", "frame {}: {} events past the {} a frame holds were dropped", sp_fmt_uint(frame),
           sp_fmt_uint(a->dropped), sp_fmt_uint(EK_AUTOMATION_EVENTS));
  }

  *events = (ek_events_t){ .items = a->events, .count = a->event_count, .strings = a->strings.strings,
                           .string_count = a->strings.string_count };
  *dt = a->replaying ? a->dt : live_dt;

  if (a->recording) {
    a->text.len = 0;
    a->text.full = false;
    if (frame == 0) ek_script_write_header(&a->text, in->window_width, in->window_height, in->window_scale);
    ek_script_write_frame(&a->text, frame, *dt, a->record_dt, *events);
    a->record_dt = *dt;
    if (a->text.full) EK_LOG(EK_LOG_WARN, "automation", "frame {}: too much input to record; cut short", sp_fmt_uint(frame));
    if (ek_platform_file_write(&a->record, (sp_mem_slice_t){ .data = (u8 *)a->text.data, .len = a->text.len }) != EK_OK) {
      EK_LOG(EK_LOG_ERROR, "automation", "EK_RECORD: write failed; recording stopped");
      ek_platform_file_close(&a->record);
      a->recording = false;
    }
    a->recorded_frames = frame + 1;
  }
}

static void ek_automation_write_shot(ek_automation_t *a, ek_platform_t *p, ek_gpu_t *gpu, u64 frame) {
  ek_temp_t pixels = ek_scratch_begin(NULL);
  ek_temp_t work = ek_scratch_begin(pixels.arena);
  ek_gpu_image_t image = {0};
  bool got = false;
  if (ek_gpu_screenshot_waits(gpu)) {
    got = ek_gpu_screenshot_read(gpu, pixels.arena, &image);
  } else if (!a->shot_read) {
    a->shot_read = ek_gpu_texture_read(gpu, (ek_gpu_texture_h){0});
    a->shot_tries = 0;
  } else {
    ek_gpu_read_t state = ek_gpu_read_poll(gpu, a->shot_read, &image.width, &image.height);
    if (state == EK_GPU_READ_READY) {
      image.rgba = ek_arena_push_no_zero(pixels.arena, (u64)image.width * image.height * 4u, 16);
      got = ek_gpu_read_take(gpu, a->shot_read, image.rgba);
    }
    if (state != EK_GPU_READ_PENDING) a->shot_read = 0;
  }
  if (!got) {
    ek_temp_end(work);
    ek_temp_end(pixels);
    if (++a->shot_tries >= EK_AUTOMATION_SHOT_RETRIES) {
      EK_LOG(EK_LOG_WARN, "automation", "screenshot {}: nothing was drawn for {} frames; dropped",
             sp_fmt_str(ek_automation_shot_path(a)), sp_fmt_uint(a->shot_tries));
      a->shot_pending = false;
    }
    return;
  }
  a->shot_pending = false;
  sp_mem_slice_t png = ek_image_encode(pixels.arena, work.arena,
                                           (ek_image_t){ .rgba = image.rgba, .width = image.width, .height = image.height }, NULL);
  sp_str_t path = ek_automation_shot_path(a);
  ek_file_t file;
  if (png.len && ek_platform_offer_file(p, path, png)) { // a browser's download
    EK_LOG(EK_LOG_INFO, "automation", "screenshot {} ({}x{})", sp_fmt_str(path), sp_fmt_uint(image.width), sp_fmt_uint(image.height));
    ek_temp_end(work);
    ek_temp_end(pixels);
    return;
  }
  ek_err_t err = png.len ? ek_platform_file_create(p, &file, path) : EK_ERR_INVALID_DATA;
  if (err == EK_OK) {
    err = ek_platform_file_write(&file, png);
    ek_platform_file_close(&file);
  }
  if (err == EK_OK) {
    EK_LOG(EK_LOG_INFO, "automation", "screenshot {} ({}x{}, frame {})", sp_fmt_str(path), sp_fmt_uint(image.width),
           sp_fmt_uint(image.height), sp_fmt_uint(frame));
  } else {
    EK_LOG(EK_LOG_ERROR, "automation", "screenshot {}: can't write it ({})", sp_fmt_str(path), sp_fmt_cstr(ek_err_name(err)));
  }
  ek_temp_end(work);
  ek_temp_end(pixels);
}

// End of frame, lane 0, after rendering: screenshots, then the end of a
// replay. Returns true when the game should stop.
static bool ek_automation_end(ek_automation_t *a, ek_platform_t *p, ek_gpu_t *gpu, const ek_input_t *in, u64 frame) {
  if (a->shot_pending) {
    if (gpu) {
      ek_automation_write_shot(a, p, gpu, frame);
    } else {
      EK_LOG(EK_LOG_WARN, "automation", "screenshot {}: no window open", sp_fmt_str(ek_automation_shot_path(a)));
      a->shot_pending = false;
    }
  }
  if (!a->replaying || !a->replay_done || a->shot_pending) return false;
  a->replaying = false;
  if (!a->live_after) {
    EK_LOG(EK_LOG_INFO, "automation", "replay finished after frame {}", sp_fmt_uint(frame));
    return true;
  }
  // Hand over: let go of what the script held, and show the real window.
  for (u32 k = 0; k < EK_KEY_COUNT; k++) {
    if (in->keys[k].down) a->inject[a->inject_count++] = (ek_event_t){ .type = EK_EVENT_KEY_UP, .key.key = (ek_key_t)k };
  }
  for (u32 b = 0; b < EK_MOUSE_BUTTON_COUNT; b++) {
    if (in->mouse[b].down) {
      a->inject[a->inject_count++] = (ek_event_t){ .type = EK_EVENT_MOUSE_UP, .mouse = { .x = in->mouse_pos.x,
                                                   .y = in->mouse_pos.y, .button = (ek_mouse_button_t)b } };
    }
  }
  ek_window_state_t w = ek_platform_window_state(p);
  a->inject[a->inject_count++] = (ek_event_t){ .type = EK_EVENT_WINDOW_RESIZED, .resize = { w.width, w.height } };
  a->inject[a->inject_count++] = (ek_event_t){ .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = w.scale };
  EK_LOG(EK_LOG_INFO, "automation", "replay finished after frame {}: live input from here", sp_fmt_uint(frame));
  return false;
}

static void ek_automation_shutdown(ek_automation_t *a) {
  if (a->recording) {
    ek_platform_file_close(&a->record);
    EK_LOG(EK_LOG_INFO, "automation", "recorded {} frames to {}", sp_fmt_uint(a->recorded_frames), sp_fmt_str(a->record_path));
  }
}
