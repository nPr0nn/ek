// Sample 07: time, pacing and random numbers.
//
// Two boxes bounce on a 20 Hz fixed timestep: the left one draws the last
// simulated state (it steps visibly), the right one draws between the last
// two (smooth at any frame rate). A star field comes from ek_hash_rand (no
// state, the same every run); Space bursts sparks from the engine's
// generator. A dev UI panel (ek_ui's default skin) shows fps, frame times,
// game time and the engine's numbers, and sets the frame target, the present
// mode, the simulation's step rate and fullscreen; the title repeats the
// first three numbers.
//
//   1 2 3 0   frame target 30, 60, 144, none
//   V         present mode: vsync, low latency, immediate
//   F         fullscreen
//   H         hide the panel (replays do: its numbers are wall-clock time)
//   Esc       quit
//
// Draws through ek.h only.
#include "ek.h"

#define TIMING_SPARKS 256u
static const char *const timing_presents[] = { "vsync", "low latency", "immediate" };

typedef struct {
  f32 y, vy, prev_y; // one bouncing box, simulated in steps
} timing_box_t;

typedef struct {
  ek_vec2_t pos, vel;
  f32 life;
  ek_color_t color;
} timing_spark_t;

typedef struct {
  ek_fixed_clock_t clock;
  timing_box_t box;
  timing_spark_t sparks[TIMING_SPARKS];
  u32 next_spark;
  f32 title_timer;
  u32 present; // ek_present_t
  bool fullscreen;
  bool smoothing;
  f32 step_hz; // the simulation's fixed step rate
  u32 target;  // the panel's choice: 30, 60, 144, none, or the slider's
  f32 target_hz;
  bool hide_panel;
} timing_t;

static void timing_step(timing_box_t *b, f32 dt, f32 floor_y) {
  b->prev_y = b->y;
  b->vy += 1800.0f * dt;
  b->y += b->vy * dt;
  if (b->y > floor_y) {
    b->y = floor_y;
    b->vy = -1100.0f;
  }
}

static void timing_burst(ek_t *e, timing_t *t, ek_vec2_t at) {
  for (u32 i = 0; i < 64; i++) {
    timing_spark_t *s = &t->sparks[t->next_spark++ % TIMING_SPARKS];
    f32 angle = ek_rng_range_f32(ek_rng(e), 0.0f, 2.0f * EK_PI);
    f32 speed = ek_rng_range_f32(ek_rng(e), 80.0f, 420.0f);
    *s = (timing_spark_t){
      .pos = at,
      .vel = { ek_cosf(angle) * speed, ek_sinf(angle) * speed },
      .life = ek_rng_range_f32(ek_rng(e), 0.4f, 1.2f),
      .color = EK_COLOR((u8)ek_random(e, 180, 255), (u8)ek_random(e, 80, 200), (u8)ek_random(e, 0, 80), 255),
    };
  }
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 07 timing", .width = 1280, .height = 720, .resizable = true })) {
    return NULL;
  }
  timing_t *t = EK_PUSH(ek_arena(e), timing_t);
  t->box.y = t->box.prev_y = 100.0f;
  t->step_hz = 20.0f;
  t->target = 3; // none
  t->target_hz = 90.0f;
  EK_LOG(EK_LOG_INFO, "timing", "1/2/3/0: target 30/60/144/none, V: present mode, F: fullscreen, Space: sparks, Esc: quit");
  return t;
}

void ek_game_frame(ek_t *e, void *state) {
  timing_t *t = state;
  ek_window_t win = ek_window(e);
  f32 w = (f32)win.width, h = (f32)win.height;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  const struct { ek_key_t key; f32 hz; } targets[] = { { EK_KEY_1, 30 }, { EK_KEY_2, 60 }, { EK_KEY_3, 144 }, { EK_KEY_0, 0 } };
  for (u32 i = 0; i < EK_ARRAY_COUNT(targets); i++) {
    if (!ek_key_pressed(e, targets[i].key)) continue;
    t->target = i;
    ek_frame_set_target(e, targets[i].hz);
    EK_LOG(EK_LOG_INFO, "timing", "frame target {}", sp_fmt_float(targets[i].hz));
  }
  if (ek_key_pressed(e, EK_KEY_V)) {
    t->present = (t->present + 1u) % 3u;
    ek_window_set_present(e, (ek_present_t)t->present);
    EK_LOG(EK_LOG_INFO, "timing", "present: {}", sp_fmt_cstr(timing_presents[t->present]));
  }
  if (ek_key_pressed(e, EK_KEY_H)) t->hide_panel = !t->hide_panel;
  if (ek_key_pressed(e, EK_KEY_F)) {
    t->fullscreen = !t->fullscreen;
    ek_window_set_fullscreen(e, t->fullscreen);
  }
  if (ek_key_pressed(e, EK_KEY_SPACE) || ek_frame_index(e) % 90 == 0) {
    timing_burst(e, t, (ek_vec2_t){ w * 0.5f, h * 0.4f });
  }

  // The simulation runs in fixed steps, however fast frames come.
  f32 floor_y = h - 140.0f;
  for (u32 n = ek_fixed_steps(e, &t->clock, t->step_hz); n; n--) timing_step(&t->box, t->clock.step, floor_y);
  f32 dt = ek_frame_dt(e);
  for (u32 i = 0; i < TIMING_SPARKS; i++) {
    timing_spark_t *s = &t->sparks[i];
    if (s->life <= 0.0f) continue;
    s->life -= dt;
    s->vel.y += 400.0f * dt;
    s->pos.x += s->vel.x * dt;
    s->pos.y += s->vel.y * dt;
  }

  t->title_timer -= dt;
  if (t->title_timer <= 0.0f) {
    t->title_timer = 0.5f;
    c8 title[128];
    sp_str_r r = sp_fmt_buf(title, sizeof(title) - 1, "ek 07 timing | {} fps | {} s | frame {}", sp_fmt_int((s64)(ek_fps(e) + 0.5f)),
                            sp_fmt_int((s64)ek_time(e)), sp_fmt_uint(ek_frame_index(e)));
    if (!r.err) {
      title[r.value.len] = '\0';
      ek_window_set_title(e, title);
    }
  }

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(14, 16, 24, 255));
  // Stars: position and brightness from (seed, index) alone.
  for (u32 i = 0; i < 400; i++) {
    f32 x = ek_hash_rand_f32(7, i * 3u) * w, y = ek_hash_rand_f32(7, i * 3u + 1u) * h;
    f32 twinkle = 0.6f + 0.4f * ek_sinf((f32)ek_time(e) * (1.0f + ek_hash_rand_f32(7, i * 3u + 2u) * 3.0f) + (f32)i);
    u8 v = (u8)(twinkle * 200.0f);
    ek_draw_rect(e, (ek_rect_t){ x, y, 2.0f, 2.0f }, EK_COLOR(v, v, v, 255));
  }
  // The floor, then the two boxes: stepped and interpolated.
  ek_draw_rect(e, (ek_rect_t){ 0.0f, floor_y + 60.0f, w, 4.0f }, EK_DARKGRAY);
  f32 smooth = t->box.prev_y + (t->box.y - t->box.prev_y) * t->clock.alpha;
  ek_draw_rect(e, (ek_rect_t){ w * 0.42f - 30.0f, t->box.y, 60.0f, 60.0f }, EK_RED);
  ek_draw_rect(e, (ek_rect_t){ w * 0.7f - 30.0f, smooth, 60.0f, 60.0f }, EK_GREEN);
  for (u32 i = 0; i < TIMING_SPARKS; i++) {
    const timing_spark_t *s = &t->sparks[i];
    if (s->life <= 0.0f) continue;
    ek_color_t c = s->color;
    c.a = (u8)(EK_MIN(s->life, 1.0f) * 255.0f);
    ek_draw_rect(e, (ek_rect_t){ s->pos.x - 2.0f, s->pos.y - 2.0f, 4.0f, 4.0f }, c);
  }

  // What each part shows, and the numbers.
  const ek_color_t label = EK_COLOR(200, 204, 214, 255);
  ek_text_style_t centred = { .size = 15, .color = label, .align = EK_ALIGN_CENTER, .wrap = 280 };
  c8 caption[64];
  sp_str_r cr = sp_fmt_buf(caption, sizeof(caption), "the last {:.0} Hz step: moves in jumps", sp_fmt_float((f64)t->step_hz));
  if (!cr.err) ek_draw_text_pro(e, cr.value, (ek_vec2_t){ w * 0.42f - 140.0f, floor_y + 76.0f }, &centred);
  ek_draw_text_pro(e, sp_str_lit("between the last two steps: smooth"), (ek_vec2_t){ w * 0.7f - 140.0f, floor_y + 76.0f },
                  &centred);
  // The dev panel: the numbers and the knobs.
  ek_ui_t *ui = ek_ui(e);
  if (!t->hide_panel) EK_UI_WINDOW(ui, "Timing", .pos = { 12, 12 }, .width = 330, .icon = EK_UI_ICON_GEAR) {
    ek_stats_t st = ek_stats(e);
    ek_ui_labelf(ui, "{:.1} fps   frame {:.2} ms", sp_fmt_float((f64)ek_fps(e)), sp_fmt_float((f64)dt * 1000.0));
    ek_ui_labelf(ui, "game {:.2} ms   render {:.2} ms", sp_fmt_float((f64)st.game_ms), sp_fmt_float((f64)st.render_ms));
    ek_ui_labelf(ui, "game time {:.2} s   frame {}", sp_fmt_float(ek_time(e)), sp_fmt_uint(ek_frame_index(e)));
    ek_ui_labelf(ui, "step alpha {:.2}", sp_fmt_float((f64)t->clock.alpha));
    ek_ui_separator(ui);
    ek_ui_label(ui, sp_str_lit("Frame target (1 2 3 0)"));
    EK_UI_ROW(ui) {
      const char *names[] = { "30", "60", "144", "none", "slider" };
      for (u32 i = 0; i < EK_ARRAY_COUNT(names); i++) {
        if (ek_ui_radio(ui, sp_cstr_as_str(names[i]), &t->target, i).changed) {
          ek_frame_set_target(e, i < EK_ARRAY_COUNT(targets) ? targets[i].hz : t->target_hz);
        }
      }
    }
    EK_UI_FORM(ui, "timing") {
      ek_ui_disabled_push(ui, t->target != 4u);
      if (ek_ui_slider(ui, sp_str_lit("Target (Hz)"), &t->target_hz, 10.0f, 240.0f).changed) ek_frame_set_target(e, t->target_hz);
      ek_ui_disabled_pop(ui);
      if (ek_ui_dropdown(ui, sp_str_lit("Present (V)"), timing_presents, 3, &t->present).changed) {
        ek_window_set_present(e, (ek_present_t)t->present);
      }
      ek_ui_slider(ui, sp_str_lit("Step rate (Hz)"), &t->step_hz, 5.0f, 120.0f);
      EK_UI_FORM_ROW(ui, "Fullscreen (F)") {
        if (ek_ui_checkbox(ui, sp_str_lit("##fullscreen"), &t->fullscreen).changed) ek_window_set_fullscreen(e, t->fullscreen);
      }
      EK_UI_FORM_ROW(ui, "Even out frame times") {
        if (ek_ui_checkbox(ui, sp_str_lit("##smoothing"), &t->smoothing).changed) ek_frame_set_smoothing(e, t->smoothing);
      }
    }
    if (ek_ui_button(ui, sp_str_lit("Sparks (Space)")).clicked) timing_burst(e, t, (ek_vec2_t){ w * 0.5f, h * 0.4f });
  }
  ek_draw_text(e, "Space: sparks from the engine's generator   F: fullscreen   H: panel   Esc: quit", (ek_vec2_t){ 22, h - 30.0f }, 14,
               EK_COLOR(150, 155, 168, 255));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
