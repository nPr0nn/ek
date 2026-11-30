// Sample 04: mouse tester. The screen colour follows the pointer (red: x,
// green: y) and turns blue while a button is down. The title shows position,
// motion, buttons, wheel, cursor shape and mode; buttons, wheel and
// enter/leave are logged too.
//
//   Tab / Shift+Tab  next / previous cursor shape
//   H                hide / show the cursor
//   R                relative mode on/off (the title adds up the raw motion)
//   Esc              leave relative mode, or quit
//
// The log comes from the raw events (ek_events); the title and colours read
// the input snapshot (ek_mouse_pos, ek_mouse_delta, ek_mouse_down, ...). Its
// own unity root, like the other platform samples.
#include "ek_engine.c"

typedef struct {
  f32 dx, dy;             // motion in the last title period
  f32 total_dx, total_dy; // raw motion since relative mode started
  f32 wheel_x, wheel_y;   // wheel since start
  ek_cursor_t cursor;
  bool hidden;
  bool relative;
  f32 title_timer;
} mouse_t;

static const c8 *const button_names[EK_MOUSE_BUTTON_COUNT] = { "left", "right", "middle", "back", "forward" };

static void update_title(ek_t *e, mouse_t *m) {
  c8 buf[512];
  ek_vec2_t pos = ek_mouse_pos(e);
  sp_str_r title = sp_fmt_buf(
    buf, sizeof(buf), "ek 04 mouse | {},{} d {},{} | {}{}{}{}{} | wheel {},{} | {}{}{}",
    sp_fmt_int((s64)pos.x), sp_fmt_int((s64)pos.y), sp_fmt_int((s64)m->dx), sp_fmt_int((s64)m->dy),
    sp_fmt_cstr(ek_mouse_down(e, EK_MOUSE_LEFT) ? "L" : "-"), sp_fmt_cstr(ek_mouse_down(e, EK_MOUSE_MIDDLE) ? "M" : "-"),
    sp_fmt_cstr(ek_mouse_down(e, EK_MOUSE_RIGHT) ? "R" : "-"), sp_fmt_cstr(ek_mouse_down(e, EK_MOUSE_BACK) ? "B" : "-"),
    sp_fmt_cstr(ek_mouse_down(e, EK_MOUSE_FORWARD) ? "F" : "-"), sp_fmt_float(m->wheel_x), sp_fmt_float(m->wheel_y),
    sp_fmt_cstr(ek_cursor_name(m->cursor)), sp_fmt_cstr(m->hidden ? " hidden" : ""),
    sp_fmt_cstr(m->relative ? " | relative" : ""));
  if (!title.err) ek_platform_window_set_title(e->platform, title.value);
  m->dx = m->dy = 0.0f;
}

static void set_relative(ek_t *e, mouse_t *m, bool relative) {
  m->relative = relative;
  if (relative) {
    m->total_dx = m->total_dy = 0.0f;
  } else {
    EK_LOG(EK_LOG_INFO, "mouse", "relative motion total: {} {}", sp_fmt_float(m->total_dx), sp_fmt_float(m->total_dy));
  }
  EK_LOG(EK_LOG_INFO, "mouse", "relative mode {}", sp_fmt_cstr(relative ? "on" : "off"));
  ek_mouse_set_relative(e, relative);
}

static void log_events(ek_t *e) {
  ek_events_t events = ek_events(e);
  for (u32 i = 0; i < events.count; i++) {
    const ek_event_t *ev = &events.items[i];
    switch (ev->type) {
      case EK_EVENT_MOUSE_DOWN:
      case EK_EVENT_MOUSE_UP:
        EK_LOG(EK_LOG_INFO, "mouse", "{} {} at {},{} mods {}", sp_fmt_cstr(button_names[ev->mouse.button]),
               sp_fmt_cstr(ev->type == EK_EVENT_MOUSE_DOWN ? "down" : "up"), sp_fmt_float(ev->mouse.x),
               sp_fmt_float(ev->mouse.y), sp_fmt_uint(ev->mouse.mods));
        break;
      case EK_EVENT_MOUSE_WHEEL:
        EK_LOG(EK_LOG_INFO, "mouse", "wheel {},{}", sp_fmt_float(ev->wheel.x), sp_fmt_float(ev->wheel.y));
        break;
      case EK_EVENT_MOUSE_ENTERED:
      case EK_EVENT_MOUSE_LEFT:
        EK_LOG(EK_LOG_INFO, "mouse", "{} at {},{}", sp_fmt_cstr(ev->type == EK_EVENT_MOUSE_ENTERED ? "entered" : "left"),
               sp_fmt_float(ev->mouse.x), sp_fmt_float(ev->mouse.y));
        break;
      default:
        break;
    }
  }
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 960, 540, "ek 04 mouse")) return NULL;
  mouse_t *m = EK_PUSH(e->arena, mouse_t);
  EK_LOG(EK_LOG_INFO, "mouse", "Tab: cursor shape, H: hide, R: relative mode, Esc: quit");
  return m;
}

void ek_game_frame(ek_t *e, void *state) {
  mouse_t *m = state;
  log_events(e);

  ek_vec2_t delta = ek_mouse_delta(e);
  ek_vec2_t wheel = ek_mouse_wheel(e);
  m->dx += delta.x;
  m->dy += delta.y;
  m->wheel_x += wheel.x;
  m->wheel_y += wheel.y;
  if (m->relative) {
    m->total_dx += delta.x;
    m->total_dy += delta.y;
  }

  if (ek_key_pressed(e, EK_KEY_TAB)) {
    u32 step = (ek_mods(e) & EK_MOD_SHIFT) ? EK_CURSOR_COUNT - 1 : 1;
    m->cursor = (ek_cursor_t)(((u32)m->cursor + step) % EK_CURSOR_COUNT);
    EK_LOG(EK_LOG_INFO, "mouse", "cursor {}", sp_fmt_cstr(ek_cursor_name(m->cursor)));
    ek_cursor_set(e, m->cursor);
  }
  if (ek_key_pressed(e, EK_KEY_H)) {
    m->hidden = !m->hidden;
    EK_LOG(EK_LOG_INFO, "mouse", "cursor {}", sp_fmt_cstr(m->hidden ? "hidden" : "shown"));
    ek_cursor_show(e, !m->hidden);
  }
  if (ek_key_pressed(e, EK_KEY_R)) set_relative(e, m, !m->relative);
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) {
    if (m->relative) set_relative(e, m, false);
    else ek_quit(e);
  }

  // Ten title updates a second: enough to read, little window manager traffic.
  m->title_timer -= ek_frame_dt(e);
  if (m->title_timer <= 0.0f) {
    update_title(e, m);
    m->title_timer = 0.1f;
  }

  ek_window_state_t w = ek_platform_window_state(e->platform);
  if (w.minimized) return;
  ek_gpu_cmd_t *cmd = ek_gpu_frame_begin(e->gpu);
  if (!cmd) return;
  if (!ek_gpu_frame_acquire(e->gpu, cmd, ek_screen_width(e), ek_screen_height(e))) {
    ek_gpu_frame_end(e->gpu, cmd); // nothing to draw into this frame
    return;
  }
  bool any_button = false;
  for (u32 b = 0; b < EK_MOUSE_BUTTON_COUNT; b++) any_button |= ek_mouse_down(e, (ek_mouse_button_t)b);
  ek_vec2_t pos = ek_mouse_pos(e);
  ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
    .colors[0] = {
      .texture = ek_gpu_swapchain_texture(e->gpu),
      .load = EK_GPU_LOAD_CLEAR,
      .clear = { EK_CLAMP(pos.x / (f32)EK_MAX(w.width, 1u), 0.0f, 1.0f) * 0.6f,
                 EK_CLAMP(pos.y / (f32)EK_MAX(w.height, 1u), 0.0f, 1.0f) * 0.6f, any_button ? 0.6f : 0.05f, 1.0f },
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
