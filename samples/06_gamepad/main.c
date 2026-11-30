// Sample 06: gamepad tester. One panel per connected pad: both sticks (raw
// dot, and the deadzoned value as a line), the buttons lit while held,
// triggers, motion and touchpad fingers, each labelled with its values; the
// buttons carry the labels printed on that pad. Presses are also logged,
// connections as they happen, and motion every two seconds (a pad at rest
// shows gravity, about 9.8 m/s^2, on one axis).
//
//   South (A, Cross)   rumble for a third of a second
//   left stick         lightbar colour, where the pad has one
//   Esc, or Start+Back quit
//
// Draws through ek.h only.
#include "ek.h"

typedef struct {
  f32 motion_timer;
} gamepad_t;

static const ek_color_t panel_color = { 40, 44, 54, 255 };
static const ek_color_t idle_color = { 70, 76, 90, 255 };

static ek_color_t gamepad_hue(f32 angle, u8 alpha) {
  f32 r = 0.5f + 0.5f * ek_cosf(angle);
  f32 g = 0.5f + 0.5f * ek_cosf(angle - 2.094f);
  f32 b = 0.5f + 0.5f * ek_cosf(angle + 2.094f);
  return EK_COLOR((u8)(r * 255.0f), (u8)(g * 255.0f), (u8)(b * 255.0f), alpha);
}

static void gamepad_log_events(ek_t *e) {
  ek_events_t events = ek_events(e);
  for (u32 i = 0; i < events.count; i++) {
    const ek_event_t *ev = &events.items[i];
    u32 slot = ev->pad.slot;
    if (ev->type == EK_EVENT_PAD_CONNECTED) {
      EK_LOG(EK_LOG_INFO, "gamepad", "slot {}: {} ({}{}{}{}{})", sp_fmt_uint(slot), sp_fmt_cstr(ek_pad_name(e, slot)),
             sp_fmt_cstr(ek_pad_kind_name(ev->pad.kind)), sp_fmt_cstr(ev->pad.caps & EK_PAD_CAP_RUMBLE ? ", rumble" : ""),
             sp_fmt_cstr(ev->pad.caps & EK_PAD_CAP_LIGHT ? ", light" : ""),
             sp_fmt_cstr(ev->pad.caps & EK_PAD_CAP_MOTION ? ", motion" : ""),
             sp_fmt_cstr(ev->pad.caps & EK_PAD_CAP_TOUCHPAD ? ", touchpad" : ""));
    } else if (ev->type == EK_EVENT_PAD_DISCONNECTED) {
      EK_LOG(EK_LOG_INFO, "gamepad", "slot {}: disconnected", sp_fmt_uint(slot));
    } else if (ev->type == EK_EVENT_PAD_DOWN || ev->type == EK_EVENT_PAD_UP) {
      ek_pad_button_t b = (ek_pad_button_t)ev->pad.index;
      EK_LOG(EK_LOG_INFO, "gamepad", "slot {}: {} {} ({})", sp_fmt_uint(slot),
             sp_fmt_cstr(ek_pad_button_label(ek_pad_kind(e, slot), b)), sp_fmt_cstr(ev->type == EK_EVENT_PAD_DOWN ? "down" : "up"),
             sp_fmt_cstr(ek_pad_button_name(b)));
    }
  }
}

// A stick: its square, the raw position as a dot, the deadzoned one as a bar to it.
static void gamepad_stick(ek_t *e, u32 slot, ek_pad_stick_t stick, f32 cx, f32 cy) {
  f32 size = 60.0f;
  u32 ax = stick == EK_PAD_STICK_LEFT ? EK_PAD_AXIS_LEFT_X : EK_PAD_AXIS_RIGHT_X;
  ek_draw_rect(e, (ek_rect_t){ cx - size, cy - size, size * 2.0f, size * 2.0f }, idle_color);
  f32 x = ek_pad_axis(e, slot, (ek_pad_axis_t)ax), y = ek_pad_axis(e, slot, (ek_pad_axis_t)(ax + 1));
  ek_vec2_t v = ek_pad_stick(e, slot, stick);
  ek_color_t live = v.x != 0.0f || v.y != 0.0f ? EK_YELLOW : EK_LIGHTGRAY;
  ek_draw_quad(e, (ek_vec2_t){ cx - 1.5f, cy }, (ek_vec2_t){ cx + 1.5f, cy },
               (ek_vec2_t){ cx + v.x * size + 1.5f, cy + v.y * size }, (ek_vec2_t){ cx + v.x * size - 1.5f, cy + v.y * size },
               EK_SKYBLUE);
  ek_draw_rect(e, (ek_rect_t){ cx + x * size - 5.0f, cy + y * size - 5.0f, 10.0f, 10.0f }, live);
}

// A horizontal bar for a value in lo..hi (0 marked when lo < 0).
static void gamepad_bar(ek_t *e, f32 x, f32 y, f32 w, f32 v, f32 lo, f32 hi, ek_color_t color) {
  ek_draw_rect(e, (ek_rect_t){ x, y, w, 8.0f }, idle_color);
  f32 zero = lo < 0.0f ? x + w * (-lo / (hi - lo)) : x;
  f32 at = x + w * (EK_CLAMP(v, lo, hi) - lo) / (hi - lo);
  ek_draw_rect(e, (ek_rect_t){ EK_MIN(zero, at), y, EK_MAX(zero, at) - EK_MIN(zero, at) + 1.0f, 8.0f }, color);
}

static void gamepad_panel(ek_t *e, u32 slot, f32 x0, f32 y0) {
  const ek_color_t text = EK_COLOR(210, 214, 222, 255), dim = EK_COLOR(150, 155, 168, 255);
  ek_draw_rect(e, (ek_rect_t){ x0, y0, 600.0f, 330.0f }, panel_color);
  ek_pad_kind_t kind = ek_pad_kind(e, slot);
  ek_draw_textf(e, (ek_vec2_t){ x0 + 12.0f, y0 + 6.0f }, 14, text, "slot {}: {} ({})", sp_fmt_uint(slot),
                sp_fmt_cstr(ek_pad_name(e, slot)), sp_fmt_cstr(ek_pad_kind_name(kind)));
  for (u32 st = 0; st < 2; st++) {
    ek_vec2_t v = ek_pad_stick(e, slot, st ? EK_PAD_STICK_RIGHT : EK_PAD_STICK_LEFT);
    ek_draw_textf(e, (ek_vec2_t){ x0 + 20.0f + (f32)st * 140.0f, y0 + 154.0f }, 12, dim, "{} {:.2} {:.2}",
                  sp_fmt_cstr(st ? "R" : "L"), sp_fmt_float((f64)v.x), sp_fmt_float((f64)v.y));
  }
  gamepad_stick(e, slot, EK_PAD_STICK_LEFT, x0 + 80.0f, y0 + 90.0f);
  gamepad_stick(e, slot, EK_PAD_STICK_RIGHT, x0 + 220.0f, y0 + 90.0f);
  // Buttons: one square each, in enum order, lit while held.
  for (u32 b = 0; b < EK_PAD_BUTTON_COUNT; b++) {
    f32 bx = x0 + 300.0f + (f32)(b % 9) * 32.0f, by = y0 + 30.0f + (f32)(b / 9) * 32.0f;
    bool down = ek_pad_down(e, slot, (ek_pad_button_t)b);
    ek_draw_rect(e, (ek_rect_t){ bx, by, 26.0f, 26.0f }, down ? gamepad_hue((f32)b * 0.7f, 255) : idle_color);
    // The label printed on this pad, centred and squeezed to fit.
    sp_str_t label = sp_cstr_as_str(ek_pad_button_label(kind, (ek_pad_button_t)b));
    ek_text_style_t ls = { .size = 10, .color = down ? EK_BLACK : text };
    ek_vec2_t m = ek_measure_text(e, label, &ls);
    if (m.x > 24.0f) {
      ls.size = 10.0f * 24.0f / m.x;
      m = ek_measure_text(e, label, &ls);
    }
    ek_draw_text_pro(e, label, (ek_vec2_t){ bx + 13.0f - m.x * 0.5f, by + 13.0f - m.y * 0.5f }, &ls);
  }
  ek_draw_textf(e, (ek_vec2_t){ x0 + 300.0f, y0 + 122.0f }, 12, dim, "triggers {:.2} {:.2}",
                sp_fmt_float((f64)ek_pad_axis(e, slot, EK_PAD_AXIS_LEFT_TRIGGER)),
                sp_fmt_float((f64)ek_pad_axis(e, slot, EK_PAD_AXIS_RIGHT_TRIGGER)));
  ek_draw_text(e, "gyro, rad/s", (ek_vec2_t){ x0 + 20.0f, y0 + 166.0f }, 11, dim);
  ek_draw_text(e, "accelerometer, m/s^2", (ek_vec2_t){ x0 + 20.0f, y0 + 216.0f }, 11, dim);
  ek_draw_text(e, "touchpad", (ek_vec2_t){ x0 + 306.0f, y0 + 184.0f }, 11, dim);
  gamepad_bar(e, x0 + 300.0f, y0 + 140.0f, 280.0f, ek_pad_axis(e, slot, EK_PAD_AXIS_LEFT_TRIGGER), 0.0f, 1.0f, EK_ORANGE);
  gamepad_bar(e, x0 + 300.0f, y0 + 154.0f, 280.0f, ek_pad_axis(e, slot, EK_PAD_AXIS_RIGHT_TRIGGER), 0.0f, 1.0f, EK_ORANGE);
  // Motion: gyro (+-10 rad/s) and accelerometer (+-2 g).
  for (u32 i = 0; i < 3; i++) {
    gamepad_bar(e, x0 + 20.0f, y0 + 180.0f + (f32)i * 14.0f, 260.0f, ek_pad_axis(e, slot, (ek_pad_axis_t)(EK_PAD_AXIS_GYRO_X + i)),
                -10.0f, 10.0f, EK_GREEN);
    gamepad_bar(e, x0 + 20.0f, y0 + 230.0f + (f32)i * 14.0f, 260.0f, ek_pad_axis(e, slot, (ek_pad_axis_t)(EK_PAD_AXIS_ACCEL_X + i)),
                -19.6f, 19.6f, EK_PURPLE);
  }
  // Touchpad: its outline and a dot per finger.
  f32 tx = x0 + 300.0f, ty = y0 + 180.0f, tw = 280.0f, th = 130.0f;
  ek_draw_rect(e, (ek_rect_t){ tx, ty, tw, th }, idle_color);
  for (u32 f = 0; f < 2; f++) {
    if (!ek_pad_down(e, slot, f ? EK_PAD_TOUCH2 : EK_PAD_TOUCH1)) continue;
    f32 fx = ek_pad_axis(e, slot, f ? EK_PAD_AXIS_TOUCH2_X : EK_PAD_AXIS_TOUCH1_X);
    f32 fy = ek_pad_axis(e, slot, f ? EK_PAD_AXIS_TOUCH2_Y : EK_PAD_AXIS_TOUCH1_Y);
    ek_draw_rect(e, (ek_rect_t){ tx + fx * tw - 6.0f, ty + fy * th - 6.0f, 12.0f, 12.0f }, f ? EK_MAGENTA : EK_WHITE);
  }
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 06 gamepad", .width = 1280, .height = 720, .resizable = true })) {
    return NULL;
  }
  EK_LOG(EK_LOG_INFO, "gamepad", "connect a pad; South rumbles, the left stick colours the light, Esc quits");
  return EK_PUSH(ek_arena(e), gamepad_t);
}

void ek_game_frame(ek_t *e, void *state) {
  gamepad_t *g = state;
  gamepad_log_events(e);
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);

  g->motion_timer -= ek_frame_dt(e);
  bool log_motion = g->motion_timer <= 0.0f;
  if (log_motion) g->motion_timer = 2.0f;

  for (u32 slot = 0; slot < EK_PAD_SLOTS; slot++) {
    if (!ek_pad_connected(e, slot)) continue;
    if (ek_pad_down(e, slot, EK_PAD_START) && ek_pad_down(e, slot, EK_PAD_BACK)) ek_quit(e);
    if (ek_pad_pressed(e, slot, EK_PAD_SOUTH)) ek_pad_rumble(e, slot, 0.6f, 0.3f, 0.35f);
    ek_vec2_t v = ek_pad_stick(e, slot, EK_PAD_STICK_LEFT);
    if (v.x != 0.0f || v.y != 0.0f) { // red right, green down, blue left and up
      ek_pad_light(e, slot, EK_COLOR((u8)(127.5f + 127.5f * v.x), (u8)(127.5f + 127.5f * v.y),
                                     (u8)(127.5f - 63.75f * (v.x + v.y)), 255));
    }
    if (log_motion && ek_input(e)->pads[slot].caps & EK_PAD_CAP_MOTION) {
      const f32 *a = ek_input(e)->pads[slot].axes;
      EK_LOG(EK_LOG_INFO, "gamepad", "slot {}: gyro {} {} {} rad/s, accel {} {} {} m/s^2", sp_fmt_uint(slot),
             sp_fmt_float(a[EK_PAD_AXIS_GYRO_X]), sp_fmt_float(a[EK_PAD_AXIS_GYRO_Y]), sp_fmt_float(a[EK_PAD_AXIS_GYRO_Z]),
             sp_fmt_float(a[EK_PAD_AXIS_ACCEL_X]), sp_fmt_float(a[EK_PAD_AXIS_ACCEL_Y]),
             sp_fmt_float(a[EK_PAD_AXIS_ACCEL_Z]));
    }
  }

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  u32 shown = 0;
  for (u32 slot = 0; slot < EK_PAD_SLOTS; slot++) {
    if (!ek_pad_connected(e, slot)) continue;
    gamepad_panel(e, slot, 20.0f + (f32)(shown % 2) * 620.0f, 20.0f + (f32)(shown / 2) * 350.0f);
    shown++;
  }
  if (!shown) {
    ek_draw_rect(e, (ek_rect_t){ 20.0f, 20.0f, 600.0f, 330.0f }, panel_color);
    ek_draw_text(e, "Connect a gamepad.", (ek_vec2_t){ 40, 40 }, 22, EK_WHITE);
    ek_draw_text_pro(e, sp_str_lit("South (A, Cross) rumbles, the left stick colours the light bar, Start + Back or Esc "
                                  "quits. Xbox, PlayStation, Switch and generic pads; Sony pads through ek's own HID driver."),
                    (ek_vec2_t){ 40, 80 }, &(ek_text_style_t){ .size = 15, .wrap = 560, .color = EK_COLOR(180, 185, 196, 255) });
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
