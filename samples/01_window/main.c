// Sample 01: window stress test. Every window request has a key, every window
// event is logged, and the title shows the state the window manager reports
// back.
//
//   F      fullscreen on/off             M  maximize
//   N      minimize (comes back by itself after 2 s)
//   R      restore                       L  size limits on/off (min 480x270, max 1600x900 pixels)
//   1/2/3  resize to 320x180, 1280x720, 1920x1080 pixels (1 and 3 fall outside the limits)
//   T      next title (some with non-ASCII text)
//   C      copy a line to the clipboard  V  paste: log what the clipboard holds
//   Esc    quit
//
// Creation options come from the command line:
//   --resizable  --centered  --at X,Y  --size WxH  --undecorated  --transparent
//   --on-top  --maximized  --fullscreen
// Without --resizable the window has a fixed size (the default), so the size
// limits (L) do nothing; 1/2/3 still resize it.
// e.g. out/linux/01_window --centered --undecorated --transparent
//
// Samples 01 to 04 exercise the layers under ek.h, so each is its own unity
// root and sees engine internals.
#include "ek_engine.c"

typedef struct {
  bool transparent;
  f32 time;
  f32 restore_at; // 0: no restore pending
  u32 title_index;
  u32 copies;
  bool limits;
  bool title_dirty;
} window_sample_t;

static const c8 *const titles[] = { "ek 01 window", "ünïcødé tïtlé ✓", "日本語のタイトル", "emoji 🪟🚀" };

static void update_title(ek_t *e, window_sample_t *s) {
  ek_window_state_t w = ek_platform_window_state(e->platform);
  c8 buf[256];
  sp_str_r title = sp_fmt_buf(buf, sizeof(buf), "{} | {}x{} @{} |{}{}{}{}",
                              sp_fmt_cstr(titles[s->title_index]), sp_fmt_uint(w.width), sp_fmt_uint(w.height),
                              sp_fmt_float(w.scale), sp_fmt_cstr(w.focused ? " focused" : ""),
                              sp_fmt_cstr(w.maximized ? " maximized" : ""),
                              sp_fmt_cstr(w.fullscreen ? " fullscreen" : ""),
                              sp_fmt_cstr(w.minimized ? " minimized" : ""));
  if (!title.err) ek_platform_window_set_title(e->platform, title.value);
  s->title_dirty = false;
}

static void log_state(ek_t *e) {
  ek_window_state_t w = ek_platform_window_state(e->platform);
  EK_LOG(EK_LOG_INFO, "window", "state: {}x{} scale {} focused={} mouse_inside={} minimized={} maximized={} fullscreen={}",
         sp_fmt_uint(w.width), sp_fmt_uint(w.height), sp_fmt_float(w.scale), sp_fmt_int(w.focused),
         sp_fmt_int(w.mouse_inside), sp_fmt_int(w.minimized), sp_fmt_int(w.maximized), sp_fmt_int(w.fullscreen));
}

static void on_key(ek_t *e, window_sample_t *s, ek_key_t key) {
  ek_platform_t *p = e->platform;
  ek_window_state_t w = ek_platform_window_state(p);
  switch (key) {
    case EK_KEY_ESCAPE: ek_quit(e); break;
    case EK_KEY_F:
      EK_LOG(EK_LOG_INFO, "window", "request: fullscreen {}", sp_fmt_cstr(w.fullscreen ? "off" : "on"));
      ek_platform_window_set_mode(p, w.fullscreen ? EK_WINDOW_WINDOWED : EK_WINDOW_FULLSCREEN);
      break;
    case EK_KEY_M:
      EK_LOG(EK_LOG_INFO, "window", "request: maximize");
      ek_platform_window_maximize(p);
      break;
    case EK_KEY_N:
      EK_LOG(EK_LOG_INFO, "window", "request: minimize, restoring in 2 s");
      ek_platform_window_minimize(p);
      s->restore_at = s->time + 2.0f;
      break;
    case EK_KEY_R:
      EK_LOG(EK_LOG_INFO, "window", "request: restore");
      ek_platform_window_restore(p);
      break;
    case EK_KEY_1:
    case EK_KEY_2:
    case EK_KEY_3: {
      const u32 sizes[3][2] = { { 320, 180 }, { 1280, 720 }, { 1920, 1080 } };
      const u32 *size = sizes[key - EK_KEY_1];
      EK_LOG(EK_LOG_INFO, "window", "request: size {}x{}", sp_fmt_uint(size[0]), sp_fmt_uint(size[1]));
      ek_platform_window_set_size(p, size[0], size[1]);
    } break;
    case EK_KEY_L:
      s->limits = !s->limits;
      EK_LOG(EK_LOG_INFO, "window", "request: size limits {}", sp_fmt_cstr(s->limits ? "480x270 to 1600x900" : "off"));
      if (s->limits) ek_platform_window_set_size_limits(p, 480, 270, 1600, 900);
      else ek_platform_window_set_size_limits(p, 0, 0, 0, 0);
      break;
    case EK_KEY_T:
      s->title_index = (s->title_index + 1) % (u32)EK_ARRAY_COUNT(titles);
      s->title_dirty = true;
      break;
    case EK_KEY_C: {
      c8 buf[128];
      sp_str_r text = sp_fmt_buf(buf, sizeof(buf), "ek clipboard ✓ ünïcødé #{}", sp_fmt_uint(++s->copies));
      if (!text.err) {
        ek_platform_clipboard_set(p, text.value);
        EK_LOG(EK_LOG_INFO, "clipboard", "copied '{}'", sp_fmt_str(text.value));
      }
    } break;
    case EK_KEY_V: {
      ek_temp_t temp = ek_scratch_begin(NULL);
      sp_str_t text = ek_platform_clipboard_get(p, temp.arena);
      EK_LOG(EK_LOG_INFO, "clipboard", "pasted {} bytes: '{}'", sp_fmt_uint(text.len), sp_fmt_str(text));
      ek_temp_end(temp);
    } break;
    default: break;
  }
}

// Parses "A<sep>B" into two integers.
static bool parse_pair(sp_str_t text, c8 sep, s32 *a, s32 *b) {
  s32 at = sp_str_find_c8(text, sep);
  if (at <= 0) return false;
  return sp_parse_s32_ex(sp_str_sub(text, 0, at), a) &&
         sp_parse_s32_ex(sp_str_sub(text, at + 1, (s32)text.len - at - 1), b);
}

static ek_window_config_t parse_options(ek_t *e) {
  ek_window_config_t config = { .title = titles[0], .width = 1280, .height = 720 };
  u32 count = ek_platform_arg_count(e->platform);
  for (u32 i = 0; i < count; i++) {
    sp_str_t arg = ek_platform_arg(e->platform, i);
    sp_str_t next = ek_platform_arg(e->platform, i + 1);
    s32 a = 0, b = 0;
    if (sp_str_equal_cstr(arg, "--resizable")) config.resizable = true;
    else if (sp_str_equal_cstr(arg, "--centered")) config.centered = true;
    else if (sp_str_equal_cstr(arg, "--undecorated")) config.undecorated = true;
    else if (sp_str_equal_cstr(arg, "--transparent")) config.transparent = true;
    else if (sp_str_equal_cstr(arg, "--on-top")) config.always_on_top = true;
    else if (sp_str_equal_cstr(arg, "--maximized")) config.maximized = true;
    else if (sp_str_equal_cstr(arg, "--fullscreen")) config.fullscreen = true;
    else if (sp_str_equal_cstr(arg, "--at") && parse_pair(next, ',', &a, &b)) {
      config.positioned = true;
      config.x = a;
      config.y = b;
      i++;
    } else if (sp_str_equal_cstr(arg, "--size") && parse_pair(next, 'x', &a, &b) && a > 0 && b > 0) {
      config.width = (u32)a;
      config.height = (u32)b;
      i++;
    } else {
      EK_LOG(EK_LOG_WARN, "window", "unknown option '{}' (see the top of samples/01_window/main.c)", sp_fmt_str(arg));
    }
  }
  return config;
}

void *ek_game_init(ek_t *e) {
  ek_window_config_t config = parse_options(e);
  if (!ek_window_open_pro(e, &config)) return NULL;
  window_sample_t *s = EK_PUSH(e->arena, window_sample_t);
  s->transparent = config.transparent;
  s->title_dirty = true;
  log_state(e);
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  window_sample_t *s = state;
  s->time += ek_frame_dt(e);

  ek_events_t events = ek_platform_events(e->platform);
  for (u32 i = 0; i < events.count; i++) {
    const ek_event_t *ev = &events.items[i];
    switch (ev->type) {
      case EK_EVENT_WINDOW_RESIZED:
        EK_LOG(EK_LOG_INFO, "event", "resized to {}x{}", sp_fmt_uint(ev->resize.width), sp_fmt_uint(ev->resize.height));
        s->title_dirty = true;
        break;
      case EK_EVENT_WINDOW_SCALE_CHANGED:
        EK_LOG(EK_LOG_INFO, "event", "scale changed to {}", sp_fmt_float(ev->scale.scale));
        s->title_dirty = true;
        break;
      case EK_EVENT_WINDOW_STATE_CHANGED:
      case EK_EVENT_FOCUS_GAINED:
      case EK_EVENT_FOCUS_LOST:
        EK_LOG(EK_LOG_INFO, "event", "{}", sp_fmt_cstr(ev->type == EK_EVENT_WINDOW_STATE_CHANGED ? "state changed"
                                                     : ev->type == EK_EVENT_FOCUS_GAINED       ? "focus gained"
                                                                                               : "focus lost"));
        log_state(e);
        s->title_dirty = true;
        break;
      case EK_EVENT_KEY_DOWN:
        EK_LOG(EK_LOG_DEBUG, "event", "key {}{}", sp_fmt_cstr(ek_key_name(ev->key.key)),
               sp_fmt_cstr(ev->key.repeat ? " (repeat)" : ""));
        if (!ev->key.repeat) on_key(e, s, ev->key.key);
        break;
      default:
        break;
    }
  }

  if (s->restore_at > 0.0f && s->time >= s->restore_at) {
    EK_LOG(EK_LOG_INFO, "window", "request: restore (2 s after minimize)");
    ek_platform_window_restore(e->platform);
    s->restore_at = 0.0f;
  }
  if (s->title_dirty) update_title(e, s);

  ek_window_state_t w = ek_platform_window_state(e->platform);
  if (w.minimized) return;
  ek_gpu_cmd_t *cmd = ek_gpu_frame_begin(e->gpu);
  if (!cmd) return;
  if (!ek_gpu_frame_acquire(e->gpu, cmd, w.width, w.height)) {
    ek_gpu_frame_end(e->gpu, cmd); // nothing to draw into this frame
    return;
  }
  f32 t = s->time * 0.5f;
  // Premultiplied: a transparent window scales the colour by its alpha.
  f32 alpha = s->transparent ? 0.35f : 1.0f;
  ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
    .colors[0] = {
      .texture = ek_gpu_swapchain_texture(e->gpu),
      .load = EK_GPU_LOAD_CLEAR,
      .clear = { alpha * (0.5f + 0.5f * ek_sinf(t)), alpha * (0.5f + 0.5f * ek_sinf(t + 2.094f)),
                 alpha * (0.5f + 0.5f * ek_sinf(t + 4.189f)), alpha },
    },
    .color_count = 1,
  });
  ek_gpu_pass_end(cmd);
  ek_gpu_frame_end(e->gpu, cmd);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
