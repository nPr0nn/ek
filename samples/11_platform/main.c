// Sample 11: the platform's pieces through ek.h: monitors and where the
// window is, the window's icon, opacity, position and focus, key labels in
// the current keyboard layout, a text field (text input on only while it is
// being edited, with the IME placed under it), files dropped on the window,
// opening a link, and waiting for events instead of spinning.
//
//   click the field   edit it (Enter or Esc leaves)      I    set or clear the icon
//   O                 opacity 100 / 70 / 40 %            M    move to the next monitor's middle
//   F                 ask for focus                      U    open the engine's page in a browser
//   W                 wait for events (idle: no CPU)     Esc  quit (outside the field)
//   drop files on the window: listed with their sizes
#include "ek.h"

#define PLATFORM_DROPS 8u

typedef struct {
  bool icon_set;
  u32 opacity_step;
  bool waiting;
  bool editing;
  c8 field[256];
  u32 field_len;
  u32 drop_count;
  c8 drops[PLATFORM_DROPS][160];
  u64 drop_sizes[PLATFORM_DROPS];
  u64 frames;
} platform_t;

static const ek_rect_t platform_field = { 40, 470, 520, 40 };
// Everything is laid out in a page this big, fitted to the window (any size, any content scale).
#define PAGE_W 1280.0f
#define PAGE_H 720.0f

// A 64x64 icon: a disc with a ring, made here.
static void platform_icon(ek_t *e, bool on) {
  if (!on) {
    ek_window_set_icon(e, NULL, 0, 0);
    return;
  }
  u8 px[64 * 64 * 4];
  for (u32 y = 0; y < 64; y++) {
    for (u32 x = 0; x < 64; x++) {
      f32 dx = (f32)x + 0.5f - 32.0f, dy = (f32)y + 0.5f - 32.0f, d = ek_sqrtf(dx * dx + dy * dy);
      u8 *p = &px[(y * 64u + x) * 4u];
      bool ring = d > 22.0f && d < 30.0f, core = d < 14.0f;
      p[0] = ring ? 255 : 90;
      p[1] = ring ? 170 : 200;
      p[2] = ring ? 60 : 255;
      p[3] = ring || core ? 255 : 0;
    }
  }
  ek_window_set_icon(e, px, 64, 64);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 11 platform", .width = 1280, .height = 720,
                                                    .resizable = true })) {
    return NULL;
  }
  platform_t *s = EK_PUSH(ek_arena(e), platform_t);
  ek_text_input_stop(e); // nothing takes text until the field is clicked
  return s;
}

static void platform_text(ek_t *e, f32 x, f32 y, f32 size, ek_color_t c, sp_str_t text) {
  ek_draw_text_pro(e, text, (ek_vec2_t){ x, y }, &(ek_text_style_t){ .size = size, .color = c });
}

void ek_game_frame(ek_t *e, void *state) {
  platform_t *s = state;
  s->frames++;
  ek_camera2d_t page = ek_camera2d_fit((ek_vec2_t){ PAGE_W, PAGE_H }, (ek_vec2_t){ (f32)ek_screen_width(e), (f32)ek_screen_height(e) });
  ek_vec2_t mouse = ek_camera2d_to_world(&page, ek_mouse_pos(e));
  bool over_field = mouse.x >= platform_field.x && mouse.x < platform_field.x + platform_field.width &&
                    mouse.y >= platform_field.y && mouse.y < platform_field.y + platform_field.height;

  // The text field: text input on only while it is being edited.
  if (ek_mouse_pressed(e, EK_MOUSE_LEFT)) {
    if (over_field && !s->editing) { // the field where it shows, for the input method's window
      ek_vec2_t a = ek_camera2d_to_screen(&page, (ek_vec2_t){ platform_field.x, platform_field.y });
      ek_text_input_start(e, (ek_rect_t){ a.x, a.y, platform_field.width * page.zoom, platform_field.height * page.zoom });
    }
    if (!over_field && s->editing) ek_text_input_stop(e);
    s->editing = over_field;
  }
  if (s->editing) {
    sp_str_t typed = ek_text_input(e);
    u32 n = EK_MIN(typed.len, (u32)sizeof(s->field) - 1u - s->field_len);
    EK_MEM_COPY(s->field + s->field_len, typed.data, n);
    s->field_len += n;
    if (ek_key_pressed(e, EK_KEY_BACKSPACE) || ek_key_repeated(e, EK_KEY_BACKSPACE)) {
      while (s->field_len && ((u8)s->field[s->field_len - 1] & 0xC0u) == 0x80u) s->field_len--; // UTF-8 continuation
      if (s->field_len) s->field_len--;
    }
    if (ek_key_pressed(e, EK_KEY_ENTER) || ek_key_pressed(e, EK_KEY_ESCAPE)) {
      s->editing = false;
      ek_text_input_stop(e);
    }
  } else {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_I)) platform_icon(e, s->icon_set = !s->icon_set);
    if (ek_key_pressed(e, EK_KEY_O)) {
      s->opacity_step = (s->opacity_step + 1u) % 3u;
      ek_window_set_opacity(e, 1.0f - 0.3f * (f32)s->opacity_step);
    }
    if (ek_key_pressed(e, EK_KEY_M) && ek_monitor_count(e)) {
      ek_monitor_t m = ek_monitor(e, (ek_window_monitor(e) + 1u) % ek_monitor_count(e));
      ek_window_t w = ek_window(e); // pixels; monitors and positions are logical
      s32 lw = (s32)((f32)w.width / w.scale), lh = (s32)((f32)w.height / w.scale);
      ek_window_set_position(e, m.work_x + ((s32)m.work_width - lw) / 2, m.work_y + ((s32)m.work_height - lh) / 2);
    }
    if (ek_key_pressed(e, EK_KEY_F)) ek_window_focus(e);
    if (ek_key_pressed(e, EK_KEY_U)) ek_open_url(e, "https://github.com/");
    if (ek_key_pressed(e, EK_KEY_W)) {
      s->waiting = !s->waiting;
      ek_frame_wait_events(e, s->waiting ? 10.0f : 0.0f);
    }
  }
  // Drops: name, size, read now (they're gone next frame).
  for (u32 i = 0; i < ek_dropped_count(e); i++) {
    sp_str_t path = ek_dropped_path(e, i);
    u32 slot = s->drop_count % PLATFORM_DROPS;
    u32 n = EK_MIN(path.len, (u32)sizeof(s->drops[0]) - 1u);
    EK_MEM_COPY(s->drops[slot], path.data, n);
    s->drops[slot][n] = '\0';
    ek_temp_t scratch = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes;
    s->drop_sizes[slot] = ek_dropped_read(e, i, scratch.arena, &bytes) ? bytes.len : UINT64_MAX;
    ek_temp_end(scratch);
    EK_LOG(EK_LOG_INFO, "platform", "dropped {} ({} bytes) at {}, {}", sp_fmt_str(path), sp_fmt_uint(s->drop_sizes[slot]),
           sp_fmt_float((f64)ek_dropped_pos(e, i).x), sp_fmt_float((f64)ek_dropped_pos(e, i).y));
    s->drop_count++;
  }

  const ek_color_t head = EK_COLOR(255, 200, 120, 255), text = EK_COLOR(215, 220, 230, 255),
                   dim = EK_COLOR(150, 155, 170, 255);
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(22, 24, 30, 255));
  ek_view_begin(e, &(ek_view_t){ .camera = &page });
  ek_draw_text_pro(e, sp_str_lit("Platform"), (ek_vec2_t){ 40, 24 },
                   &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = 32 });

  // Monitors, and the window among them.
  ek_window_t w = ek_window(e);
  ek_vec2_t at = ek_window_position(e);
  u32 here = ek_window_monitor(e);
  f32 y = 80;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 18, head, "Monitors ({}){}", sp_fmt_uint(ek_monitor_count(e)),
                sp_fmt_cstr(ek_monitors_changed(e) ? ": changed this frame" : ""));
  y += 28;
  for (u32 i = 0; i < ek_monitor_count(e); i++) {
    ek_monitor_t m = ek_monitor(e, i);
    ek_draw_textf(e, (ek_vec2_t){ 40, y }, 15, i == here ? EK_COLOR(140, 230, 150, 255) : text,
                  "{} {}: {}x{} at {}, {}   work {}x{} at {}, {}   scale {:.2}   {:.1} Hz{}", sp_fmt_cstr(i == here ? ">" : " "),
                  sp_fmt_cstr(m.name), sp_fmt_uint(m.width), sp_fmt_uint(m.height), sp_fmt_int(m.x), sp_fmt_int(m.y),
                  sp_fmt_uint(m.work_width), sp_fmt_uint(m.work_height), sp_fmt_int(m.work_x), sp_fmt_int(m.work_y),
                  sp_fmt_float((f64)m.scale), sp_fmt_float((f64)m.refresh), sp_fmt_cstr(m.primary ? "   primary" : ""));
    y += 22;
  }
  ek_draw_textf(e, (ek_vec2_t){ 40, y + 6 }, 15, text, "window {}x{} at {}, {}   scale {:.2}   opacity {}%   {}",
                sp_fmt_uint(w.width), sp_fmt_uint(w.height), sp_fmt_int((s64)at.x), sp_fmt_int((s64)at.y),
                sp_fmt_float((f64)w.scale), sp_fmt_uint(100u - 30u * s->opacity_step),
                sp_fmt_cstr(s->waiting ? "waiting for events" : "running every frame"));

  // Key labels: the keys by position, labelled by the layout.
  y = 270;
  ek_draw_text(e, "Keys by position, labelled in your layout", (ek_vec2_t){ 40, y }, 18, head);
  y += 30;
  const ek_key_t keys[] = { EK_KEY_Q, EK_KEY_W, EK_KEY_E, EK_KEY_A, EK_KEY_S, EK_KEY_D, EK_KEY_Z, EK_KEY_Y,
                            EK_KEY_M, EK_KEY_SEMICOLON, EK_KEY_LEFT_BRACKET, EK_KEY_1, EK_KEY_SPACE, EK_KEY_F1 };
  f32 x = 40;
  for (u32 i = 0; i < EK_ARRAY_COUNT(keys); i++) {
    const char *label = ek_key_label(e, keys[i]);
    ek_vec2_t size = ek_measure_text(e, sp_cstr_as_str(label), &(ek_text_style_t){ .size = 18 });
    ek_vec2_t name = ek_measure_text(e, sp_cstr_as_str(ek_key_name(keys[i])), &(ek_text_style_t){ .size = 10 });
    f32 bw = EK_MAX(EK_MAX(size.x + 16.0f, name.x + 4.0f), 40.0f);
    ek_draw_rect(e, (ek_rect_t){ x, y, bw, 40 }, ek_key_down(e, keys[i]) ? EK_COLOR(90, 140, 220, 255) : EK_COLOR(44, 48, 60, 255));
    platform_text(e, x + (bw - size.x) * 0.5f, y + 9, 18, EK_WHITE, sp_cstr_as_str(label));
    ek_draw_text(e, ek_key_name(keys[i]), (ek_vec2_t){ x, y + 44 }, 10, dim);
    x += bw + 8.0f;
  }

  // The text field.
  y = 440;
  ek_draw_text(e, "Text input: on only while editing", (ek_vec2_t){ 40, y }, 18, head);
  ek_draw_rect(e, platform_field, s->editing ? EK_COLOR(56, 62, 80, 255) : EK_COLOR(40, 44, 54, 255));
  sp_str_t field = { .data = s->field, .len = s->field_len };
  ek_text_style_t fs = { .size = 18, .color = EK_WHITE };
  platform_text(e, platform_field.x + 10, platform_field.y + 9, 18, field.len ? EK_WHITE : dim,
                field.len ? field : sp_str_lit("click to type"));
  if (s->editing && (s->frames / 30u) % 2u == 0) {
    f32 cx = platform_field.x + 10 + (field.len ? ek_measure_text(e, field, &fs).x : 0.0f);
    ek_draw_rect(e, (ek_rect_t){ cx + 1, platform_field.y + 8, 2, 24 }, EK_WHITE);
  }
  ek_draw_textf(e, (ek_vec2_t){ 40, platform_field.y + 48 }, 13, dim, "text input {}",
                sp_fmt_cstr(ek_text_input_active(e) ? "on" : "off"));

  // Drops.
  ek_draw_text(e, "Dropped files (drop some on the window)", (ek_vec2_t){ 660, 440 }, 18, head);
  for (u32 i = 0; i < EK_MIN(s->drop_count, PLATFORM_DROPS); i++) {
    u32 slot = (s->drop_count - 1u - i) % PLATFORM_DROPS;
    ek_draw_textf(e, (ek_vec2_t){ 660, 472 + (f32)i * 20 }, 14, text, "{}  ({} bytes)", sp_fmt_cstr(s->drops[slot]),
                  sp_fmt_uint(s->drop_sizes[slot]));
  }

  ek_draw_text(e, "I icon   O opacity   M next monitor   F focus   U open a link   W wait for events   Esc quit",
               (ek_vec2_t){ 40, PAGE_H - 34 }, 15, dim);
  ek_view_end(e);
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
