// Sample 22: motion, the 3Blue1Brown feel without the math (math.md's phase
// A). One timeline, rebuilt every frame from the same calls at the time shown:
//   Write       text whose outlines draw themselves in, then fill (manim's Write)
//   Transform   a circle into a square into a star and back (shape morphs)
//   Morph       one word into another (their glyphs' outlines)
//   Lag         dots arriving one after another, swapping places along arcs, a colour wave
//   Easing      every curve of ek_ease, a dot riding each
// The scene is a pure function of time: scrub it with the bar, slow it down,
// replays and screenshots repeat it exactly.
//
//   Space play/pause   Left/Right a second back/on   Home the start   H the bar
#include "ek.h"

#define STAGE_W 1280.0f
#define STAGE_H 720.0f
#define DOTS 12u

typedef struct {
  ek_shape_t write;            // "ek moves"
  ek_shape_t circle, square, star;
  ek_shape_t word_a, word_b;   // "shape", "morph"
  ek_morph_t circle_square, square_star, star_circle, words;
  f32 t;                       // the time shown
  bool paused, hide;
  u32 speed;                   // 0.5x, 1x, 2x
} motion_t;

static const ek_color_t BG = { 0x14, 0x16, 0x1e, 255 };
static const ek_color_t INK = { 0xf2, 0xf0, 0xe8, 255 };
static const ek_color_t BLUE = { 0x58, 0xc4, 0xdd, 255 };
static const ek_color_t YELLOW = { 0xf5, 0xc5, 0x42, 255 };
static const ek_color_t PINK = { 0xfc, 0x62, 0x8b, 255 };
static const ek_color_t GREEN = { 0x83, 0xc1, 0x67, 255 };

static ek_color_t fade(ek_color_t c, f32 a) {
  return (ek_color_t){ c.r, c.g, c.b, (u8)(ek_clampf(a, 0.0f, 1.0f) * (f32)c.a + 0.5f) };
}

// Text's outlines, centred on the stage at y.
static ek_shape_t motion_text(ek_t *e, const char *text, f32 size, f32 y) {
  ek_text_style_t st = { .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = size };
  ek_vec2_t m = ek_measure_text(e, sp_cstr_as_str(text), &st);
  ek_shape_t s = ek_shape_make(ek_arena(e), 4096);
  ek_shape_add_text(e, &s, sp_cstr_as_str(text), (ek_vec2_t){ (STAGE_W - m.x) * 0.5f, y - m.y * 0.5f }, &st);
  return s;
}

// A shape for this frame from scratch memory.
static ek_shape_t motion_frame_shape(ek_arena_t *arena, u32 capacity) {
  return ek_shape_make(arena, capacity + 64u);
}

static void motion_fill(ek_t *e, const ek_shape_t *s, ek_color_t c) {
  if (c.a) ek_draw_shape_pro(e, s, (ek_vec2_t){0}, 1.0f, &(ek_shape_style_t){ .color = c });
}

static void motion_stroke(ek_t *e, const ek_shape_t *s, ek_color_t c, f32 width) {
  if (c.a) ek_draw_shape_pro(e, s, (ek_vec2_t){0}, 1.0f, &(ek_shape_style_t){ .color = c, .outline = width, .join = EK_JOIN_ROUND, .cap = EK_CAP_ROUND });
}

// A caption under the stage's middle.
static void motion_caption(ek_t *e, const char *text, f32 alpha) {
  ek_text_style_t st = { .size = 26, .color = fade(EK_COLOR(0x9a, 0x9c, 0xa8, 255), alpha) };
  ek_vec2_t m = ek_measure_text(e, sp_cstr_as_str(text), &st);
  ek_draw_text_pro(e, sp_cstr_as_str(text), (ek_vec2_t){ (STAGE_W - m.x) * 0.5f, STAGE_H - 120.0f }, &st);
}

// The whole scene at time t; returns its length (the timeline's end).
static f32 motion_scene(ek_t *e, motion_t *s, f32 t, ek_arena_t *frame, const char **section) {
  ek_timeline_t tl = ek_timeline(t);
  *section = "";

  // Write: the outlines draw themselves in, staggered; then the fill comes up and the outline goes.
  f32 start = ek_timeline_end(&tl);
  f32 write = ek_timeline_play(&tl, 2.4f, EK_EASE_LINEAR);
  f32 fill = ek_timeline_play(&tl, 0.8f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.8f);
  f32 gone = ek_timeline_play(&tl, 0.6f, EK_EASE_SMOOTH);
  if (t >= start && t < ek_timeline_end(&tl)) {
    *section = "Write";
    ek_shape_t part = motion_frame_shape(frame, s->write.curve_count + ek_shape_contours(&s->write));
    ek_shape_partial(&s->write, write, 0.35f, &part);
    motion_fill(e, &s->write, fade(INK, fill * (1.0f - gone)));
    motion_stroke(e, &part, fade(INK, (1.0f - fill * 0.85f) * (1.0f - gone)), 2.5f);
    motion_caption(e, "ek_shape_partial: outlines that write themselves in", 1.0f - gone);
  }

  // Transform: a circle grows in, becomes a square, a star, a circle again.
  start = ek_timeline_end(&tl);
  f32 grow = ek_timeline_play(&tl, 0.6f, EK_EASE_OUT_BACK);
  ek_timeline_wait(&tl, 0.3f);
  f32 a = ek_timeline_play(&tl, 1.3f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.4f);
  f32 b = ek_timeline_play(&tl, 1.3f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.4f);
  f32 c = ek_timeline_play(&tl, 1.3f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.3f);
  gone = ek_timeline_play(&tl, 0.5f, EK_EASE_SMOOTH);
  if (t >= start && t < ek_timeline_end(&tl)) {
    *section = "Transform";
    const ek_morph_t *m = c > 0.0f ? &s->star_circle : b > 0.0f ? &s->square_star : &s->circle_square;
    f32 k = c > 0.0f ? c : b > 0.0f ? b : a;
    ek_color_t from = c > 0.0f ? PINK : b > 0.0f ? YELLOW : BLUE, to = c > 0.0f ? BLUE : b > 0.0f ? PINK : YELLOW;
    ek_shape_t shape = motion_frame_shape(frame, ek_morph_capacity(m));
    ek_morph_shape(m, k, &shape);
    // Grown from the centre at first, shrunk into it at the end.
    f32 scale = grow * (1.0f - gone);
    ek_affine_t about = { { scale, 0, 640.0f * (1.0f - scale), 0, scale, 330.0f * (1.0f - scale) } };
    ek_shape_transform(&shape, &about);
    ek_color_t col = ek_tween_color(from, to, k);
    motion_fill(e, &shape, fade(col, 0.35f));
    motion_stroke(e, &shape, col, 4.0f);
    motion_caption(e, "ek_morph_shape: contours paired, resampled, blended", 1.0f - gone);
  }

  // Morph: one word into another, glyph outlines and all.
  start = ek_timeline_end(&tl);
  f32 in = ek_timeline_play(&tl, 0.5f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.5f);
  f32 there = ek_timeline_play(&tl, 1.6f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.7f);
  f32 back = ek_timeline_play(&tl, 1.6f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.4f);
  gone = ek_timeline_play(&tl, 0.5f, EK_EASE_SMOOTH);
  if (t >= start && t < ek_timeline_end(&tl)) {
    *section = "Morph";
    f32 k = there * (1.0f - back);
    ek_shape_t shape = motion_frame_shape(frame, ek_morph_capacity(&s->words));
    ek_morph_shape(&s->words, k, &shape);
    ek_color_t col = ek_tween_color(GREEN, YELLOW, k);
    motion_fill(e, &shape, fade(col, in * (1.0f - gone)));
    motion_caption(e, "the same morph on ek_shape_add_text's glyph outlines", in * (1.0f - gone));
  }

  // Lag: dots arrive one after another, swap places along arcs, and a colour wave runs through them.
  start = ek_timeline_end(&tl);
  f32 dots_in[DOTS], wave[DOTS];
  for (u32 i = 0; i < DOTS; i++) dots_in[i] = ek_timeline_lagged(&tl, 0.5f, 0.25f, i, DOTS, EK_EASE_OUT_BACK);
  ek_timeline_lag_end(&tl, 0.5f, 0.25f, DOTS);
  ek_timeline_wait(&tl, 0.3f);
  f32 swap = ek_timeline_play(&tl, 1.4f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 0.2f);
  for (u32 i = 0; i < DOTS; i++) wave[i] = ek_timeline_lagged(&tl, 0.6f, 0.15f, i, DOTS, EK_EASE_THERE_AND_BACK);
  ek_timeline_lag_end(&tl, 0.6f, 0.15f, DOTS);
  ek_timeline_wait(&tl, 0.4f);
  gone = ek_timeline_play(&tl, 0.5f, EK_EASE_SMOOTH);
  if (t >= start && t < ek_timeline_end(&tl)) {
    *section = "Lag";
    for (u32 i = 0; i < DOTS; i++) {
      // Pairs swap: 0 with 1, 2 with 3..., each along an arc (above, then below).
      u32 j = i ^ 1u;
      ek_vec2_t from = { 640.0f + ((f32)i - 5.5f) * 80.0f, 330.0f }, to = { 640.0f + ((f32)j - 5.5f) * 80.0f, 330.0f };
      ek_vec2_t p = ek_tween_arc(from, to, swap, i & 1u ? 180.0f : -180.0f);
      f32 r = 22.0f * dots_in[i] * (1.0f - gone) * (1.0f + 0.5f * wave[i]);
      ek_color_t col = ek_tween_color(BLUE, PINK, wave[i]);
      if (r > 0.1f) ek_draw_circle(e, p, r, col);
    }
    motion_caption(e, "ek_timeline_lagged and ek_tween_arc: staggered steps, curved paths", 1.0f - gone);
  }

  // Easing: every curve, a dot riding each, two seconds a pass.
  start = ek_timeline_end(&tl);
  f32 shown = ek_timeline_play(&tl, 0.5f, EK_EASE_SMOOTH);
  ek_timeline_wait(&tl, 6.0f);
  gone = ek_timeline_play(&tl, 0.5f, EK_EASE_SMOOTH);
  if (t >= start && t < ek_timeline_end(&tl)) {
    *section = "Easing";
    f32 alpha = shown * (1.0f - gone);
    f32 phase = ek_clampf(ek_fmodf(t - start, 2.0f) / 1.6f, 0.0f, 1.0f);
    u32 cols = 6;
    for (u32 k = 1; k < EK_EASE_COUNT; k++) {
      u32 i = k - 1u;
      f32 x = 110.0f + (f32)(i % cols) * 180.0f, y = 70.0f + (f32)(i / cols) * 150.0f, w = 120.0f, h = 80.0f;
      ek_vec2_t pts[48];
      for (u32 q = 0; q < 48; q++) {
        f32 u = (f32)q / 47.0f;
        pts[q] = (ek_vec2_t){ x + u * w, y + h - ek_ease((ek_ease_t)k, u) * h };
      }
      ek_draw_line(e, (ek_vec2_t){ x, y + h }, (ek_vec2_t){ x + w, y + h }, 1.0f, fade(EK_COLOR(0x40, 0x44, 0x52, 255), alpha));
      ek_draw_lines_pro(e, pts, 48, 2.0f, false, &(ek_shape_style_t){ .color = fade(BLUE, alpha), .join = EK_JOIN_ROUND });
      ek_draw_circle(e, (ek_vec2_t){ x + phase * w, y + h - ek_ease((ek_ease_t)k, phase) * h }, 5.0f, fade(YELLOW, alpha));
      ek_draw_text_pro(e, sp_cstr_as_str(ek_ease_name((ek_ease_t)k)), (ek_vec2_t){ x, y + h + 10.0f },
                       &(ek_text_style_t){ .size = 16, .color = fade(EK_COLOR(0x9a, 0x9c, 0xa8, 255), alpha) });
    }
  }
  return ek_timeline_end(&tl);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 22 motion", .width = 1280, .height = 720, .resizable = true })) return NULL;
  motion_t *s = EK_PUSH(ek_arena(e), motion_t);
  s->speed = 1;
  s->write = motion_text(e, "ek moves", 150.0f, 320.0f);
  s->circle = ek_shape_make(ek_arena(e), 64);
  ek_shape_circle(&s->circle, (ek_vec2_t){ 640, 330 }, 150.0f);
  s->square = ek_shape_make(ek_arena(e), 64);
  ek_shape_rect(&s->square, (ek_rect_t){ 640 - 135, 330 - 135, 270, 270 }, 0.0f);
  ek_vec2_t star[10];
  for (u32 i = 0; i < 10; i++) {
    f32 ang = (f32)i * (EK_PI / 5.0f) - EK_PI * 0.5f, r = (i & 1u) ? 75.0f : 175.0f;
    star[i] = (ek_vec2_t){ 640.0f + ek_cosf(ang) * r, 345.0f + ek_sinf(ang) * r };
  }
  s->star = ek_shape_make(ek_arena(e), 64);
  ek_shape_polygon(&s->star, star, 10, true);
  s->word_a = motion_text(e, "shape", 200.0f, 320.0f);
  s->word_b = motion_text(e, "morph", 200.0f, 320.0f);
  s->circle_square = ek_morph_make(ek_arena(e), &s->circle, &s->square, 0);
  s->square_star = ek_morph_make(ek_arena(e), &s->square, &s->star, 0);
  s->star_circle = ek_morph_make(ek_arena(e), &s->star, &s->circle, 0);
  s->words = ek_morph_make(ek_arena(e), &s->word_a, &s->word_b, 0);
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  motion_t *s = state;
  ek_draw_begin(e);
  ek_clear(e, BG);
  ek_ui_t *ui = ek_ui(e);
  ek_temp_t frame = ek_scratch_begin(NULL);
  const f32 speeds[3] = { 0.5f, 1.0f, 2.0f };
  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_SPACE)) s->paused = !s->paused;
    if (ek_key_repeated(e, EK_KEY_LEFT)) s->t = EK_MAX(s->t - 1.0f, 0.0f);
    if (ek_key_repeated(e, EK_KEY_RIGHT)) s->t += 1.0f;
    if (ek_key_pressed(e, EK_KEY_HOME)) s->t = 0.0f;
    if (ek_key_pressed(e, EK_KEY_H)) s->hide = !s->hide;
  }
  if (!s->paused) s->t += ek_frame_dt(e) * speeds[s->speed % 3u];
  // The stage: 1280x720 units, fitted to the window.
  ek_window_t w = ek_window(e);
  f32 zoom = EK_MIN((f32)w.width / STAGE_W, (f32)w.height / STAGE_H);
  ek_camera2d_t cam = { .offset = { ((f32)w.width - STAGE_W * zoom) * 0.5f, ((f32)w.height - STAGE_H * zoom) * 0.5f }, .zoom = zoom };
  const char *section = "";
  f32 total = 1.0f;
  EK_VIEW(e, .camera = &cam) {
    // The scene's length first (a dry run at time -1 draws nothing), then the loop's time.
    total = motion_scene(e, s, -1.0f, frame.arena, &section);
    if (s->t >= total) s->t = ek_fmodf(s->t, total);
    motion_scene(e, s, s->t, frame.arena, &section);
  }
  // The bar: play, the time, the speed.
  if (!s->hide) {
    EK_UI_BOX(ui, "bar", .width = EK_UI_PERCENT(1), .padding = EK_UI_PAD_XY(16, 10), .gap = 10, .align_y = EK_UI_ALIGN_CENTER,
              .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_LEFT_BOTTOM, .to = EK_UI_LEFT_BOTTOM }) {
      if (ek_ui_button_icon(ui, sp_str_lit("play"), s->paused ? EK_UI_ICON_PLAY : EK_UI_ICON_PAUSE, sp_str_lit("")).clicked) {
        s->paused = !s->paused;
      }
      c8 label[64];
      u32 tenths = (u32)(s->t * 10.0f);
      sp_str_r lr = sp_fmt_buf(label, sizeof(label), "{}.{} s  {}", sp_fmt_uint(tenths / 10u), sp_fmt_uint(tenths % 10u), sp_fmt_cstr(section));
      ek_ui_text_box(ui, (sp_str_t){0}, lr.err ? (sp_str_t){0} : lr.value, NULL,
                     &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(150), .flags = EK_UI_NO_WRAP });
      ek_ui_slider(ui, sp_str_lit("##time"), &s->t, 0.0f, total);
      const char *const names[3] = { "0.5x", "1x", "2x" };
      ek_ui_segmented(ui, sp_str_lit("speed"), names, 3, &s->speed);
    }
  }
  ek_draw_end(e);
  ek_temp_end(frame);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
