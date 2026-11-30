// Sample 05: shapes through the ek.h drawing API. A grid of rects,
// overlapping translucent rects (premultiplied blending), a spinning quad,
// and a field of particles recorded on every lane through ek_lane_assist,
// each part labelled, and the frame's numbers in a corner. Esc quits.
//
// It uses ek.h only, linked to the engine (samples 01 to 04 include its source).
#include "ek.h"

#define SHAPES_PARTICLES 20000u
#define SHAPES_PARTICLES_PER_TASK 1000u

typedef struct {
  f32 time;
  f32 width, height;
} shapes_t;

static ek_color_t shapes_hue(f32 t, u8 alpha) {
  f32 r = 0.5f + 0.5f * ek_cosf(t);
  f32 g = 0.5f + 0.5f * ek_cosf(t - 2.094f);
  f32 b = 0.5f + 0.5f * ek_cosf(t + 2.094f);
  return EK_COLOR((u8)(r * 255.0f), (u8)(g * 255.0f), (u8)(b * 255.0f), alpha);
}

// A square of half-size s centered at c, turned by angle.
static void shapes_spin(ek_t *e, ek_vec2_t c, f32 s, f32 angle, ek_color_t color) {
  ek_vec2_t p[4];
  for (u32 i = 0; i < 4; i++) {
    f32 a = angle + (f32)i * (EK_PI * 0.5f);
    p[i] = (ek_vec2_t){ c.x + ek_cosf(a) * s, c.y + ek_sinf(a) * s };
  }
  ek_draw_quad(e, p[0], p[1], p[2], p[3], color);
}

typedef struct {
  ek_t *e;
  const shapes_t *s;
} shapes_task_t;

// One block of particles; runs on whichever lane picks it up.
static void shapes_particles(void *ctx, u64 block) {
  shapes_task_t *task = ctx;
  const shapes_t *s = task->s;
  for (u64 i = block * SHAPES_PARTICLES_PER_TASK; i < (block + 1) * SHAPES_PARTICLES_PER_TASK; i++) {
    f32 k = (f32)i / (f32)SHAPES_PARTICLES;
    f32 a = k * 37.0f * EK_PI + s->time * (0.2f + k);
    f32 radius = (0.15f + 0.33f * k) * EK_MIN(s->width, s->height);
    f32 x = s->width * 0.5f + ek_cosf(a) * radius;
    f32 y = s->height * 0.5f + ek_sinf(a * 1.01f) * radius * 0.8f;
    ek_draw_rect(task->e, (ek_rect_t){ x - 1.5f, y - 1.5f, 3.0f, 3.0f }, shapes_hue(k * 6.0f + s->time, 200));
  }
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 720, "ek 05 shapes")) return NULL;
  return EK_PUSH(ek_arena(e), shapes_t);
}

void ek_game_frame(ek_t *e, void *state) {
  shapes_t *s = state;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  s->time += ek_frame_dt(e);
  s->width = (f32)ek_screen_width(e);
  s->height = (f32)ek_screen_height(e);

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(24, 26, 32, 255));

  // A grid of rects along the top.
  for (u32 i = 0; i < 16; i++) {
    ek_draw_rect(e, (ek_rect_t){ 20.0f + (f32)i * 40.0f, 20.0f, 32.0f, 32.0f }, shapes_hue((f32)i * 0.4f, 255));
  }

  // Translucent rects overlapping: the middle shows both.
  ek_draw_rect(e, (ek_rect_t){ 20.0f, 80.0f, 160.0f, 100.0f }, EK_COLOR(230, 41, 55, 160));
  ek_draw_rect(e, (ek_rect_t){ 100.0f, 120.0f, 160.0f, 100.0f }, EK_COLOR(0, 121, 241, 160));

  // Particles: every lane records a share.
  shapes_task_t task = { e, s };
  ek_lane_assist(shapes_particles, &task, SHAPES_PARTICLES / SHAPES_PARTICLES_PER_TASK);

  // A spinning quad on top of them, and a trapezoid.
  shapes_spin(e, (ek_vec2_t){ s->width * 0.5f, s->height * 0.5f }, 60.0f, s->time, EK_WHITE);
  ek_draw_quad(e, (ek_vec2_t){ s->width - 260.0f, s->height - 40.0f }, (ek_vec2_t){ s->width - 20.0f, s->height - 40.0f },
               (ek_vec2_t){ s->width - 80.0f, s->height - 140.0f }, (ek_vec2_t){ s->width - 200.0f, s->height - 140.0f },
               EK_ORANGE);

  // Labels, and the frame's numbers.
  const ek_color_t label = EK_COLOR(200, 204, 214, 255);
  ek_draw_text(e, "rects: one draw call for all of them", (ek_vec2_t){ 670, 26 }, 14, label);
  ek_draw_text(e, "translucent, blended premultiplied", (ek_vec2_t){ 270, 150 }, 14, label);
  ek_draw_text(e, "a quad: any four corners", (ek_vec2_t){ s->width - 260.0f, s->height - 166.0f }, 14, label);
  ek_draw_rect(e, (ek_rect_t){ 12, s->height - 58.0f, 420, 46 }, EK_COLOR(0, 0, 0, 150));
  // Not the lane count: replays must give the same picture on any (tests/automation).
  ek_draw_textf(e, (ek_vec2_t){ 20, s->height - 54.0f }, 15, EK_WHITE, "{} particles, recorded on every lane",
                sp_fmt_uint(SHAPES_PARTICLES));
  ek_draw_textf(e, (ek_vec2_t){ 20, s->height - 32.0f }, 15, EK_COLOR(170, 175, 185, 255), "{} fps, frame {}   Esc quits",
                sp_fmt_uint((u64)(ek_fps(e) + 0.5f)), sp_fmt_uint(ek_frame_index(e)));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
