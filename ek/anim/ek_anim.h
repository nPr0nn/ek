#ifndef EK_ANIM_H
#define EK_ANIM_H

#include "base/ek_math.h"

// Animation, the L2 service: easing curves, tweens and timelines, pure
// functions of time (docs/plans/math.md, phase A). Nothing here
// keeps a clock: a timeline is rebuilt every frame from the same calls at
// the frame's time (ek_time, or a scrubbed one), so a sequence is
// deterministic, replayable, scrubbable and capturable to video frame by
// frame. Shape morphs and outlines that draw themselves in are the vector
// module's (ek_morph_*, ek_shape_partial): this one says when, that one what.

typedef enum {
  EK_EASE_LINEAR = 0,
  EK_EASE_SMOOTH,        // manim's default: slow in and out, a softer S than IN_OUT_CUBIC
  EK_EASE_IN_QUAD, EK_EASE_OUT_QUAD, EK_EASE_IN_OUT_QUAD,
  EK_EASE_IN_CUBIC, EK_EASE_OUT_CUBIC, EK_EASE_IN_OUT_CUBIC,
  EK_EASE_IN_QUART, EK_EASE_OUT_QUART, EK_EASE_IN_OUT_QUART,
  EK_EASE_IN_SINE, EK_EASE_OUT_SINE, EK_EASE_IN_OUT_SINE,
  EK_EASE_IN_EXPO, EK_EASE_OUT_EXPO, EK_EASE_IN_OUT_EXPO,
  EK_EASE_IN_BACK, EK_EASE_OUT_BACK, EK_EASE_IN_OUT_BACK,       // overshoot a little
  EK_EASE_OUT_ELASTIC,                                         // a spring settling
  EK_EASE_OUT_BOUNCE,                                          // a ball landing
  EK_EASE_THERE_AND_BACK,                                      // 0 to 1 and back to 0 (smoothly)
  EK_EASE_COUNT,
} ek_ease_t;

// t clamped to 0..1, eased: 0 at 0 and 1 at 1 (THERE_AND_BACK: 0 at both).
f32 ek_ease(ek_ease_t ease, f32 t);
const char *ek_ease_name(ek_ease_t ease); // "out_back"

// Tweens: from a to b at t (0..1, eased already or not).
static inline f32 ek_tween(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
static inline ek_vec2_t ek_tween2(ek_vec2_t a, ek_vec2_t b, f32 t) { return (ek_vec2_t){ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t }; }
// Colours blend in linear light (sRGB in and out), alpha straight.
ek_color_t ek_tween_color(ek_color_t a, ek_color_t b, f32 t);
// Along an arc instead of a line (manim's path_arc): degrees it bends, + to the left of a to b.
ek_vec2_t ek_tween_arc(ek_vec2_t a, ek_vec2_t b, f32 t, f32 degrees);

// Timelines: steps one after another from a cursor, each step's progress at
// the timeline's time. Rebuild it every frame with the same calls:
//
//   ek_timeline_t tl = ek_timeline(t);
//   f32 grow = ek_timeline_play(&tl, 1.0f, EK_EASE_SMOOTH);  // 0..1 over the first second
//   ek_timeline_wait(&tl, 0.5f);
//   ek_timeline_together(&tl);                                // these two at once...
//   f32 move = ek_timeline_play(&tl, 2.0f, EK_EASE_IN_OUT_CUBIC);
//   f32 fade = ek_timeline_play(&tl, 1.0f, EK_EASE_LINEAR);
//   ek_timeline_then(&tl);                                    // ...then on, after the longer
//   f32 total = ek_timeline_end(&tl);                         // 3.5 s: loop with fmod
typedef struct {
  f32 time;     // the time being looked at, seconds
  f32 at;       // where the next step starts
  f32 group;    // a together group's start
  f32 group_end;
  bool together;
} ek_timeline_t;

ek_timeline_t ek_timeline(f32 time);
// The next step, duration seconds long: its eased progress at the timeline's time (0 before, 1 after).
f32  ek_timeline_play(ek_timeline_t *tl, f32 duration, ek_ease_t ease);
void ek_timeline_wait(ek_timeline_t *tl, f32 seconds);
void ek_timeline_together(ek_timeline_t *tl); // the steps until ek_timeline_then start together
void ek_timeline_then(ek_timeline_t *tl);     // the next step starts when the group's longest ends
// Part index of count in one staggered step (manim's lag_ratio): each part
// runs `each` seconds and starts lag of `each` after the one before (0: all
// at once, 1: one after another). Call it for every part, then
// ek_timeline_lag_end; the step takes each * (1 + lag * (count - 1)).
f32  ek_timeline_lagged(const ek_timeline_t *tl, f32 each, f32 lag, u32 index, u32 count, ek_ease_t ease);
void ek_timeline_lag_end(ek_timeline_t *tl, f32 each, f32 lag, u32 count);
f32  ek_timeline_end(const ek_timeline_t *tl); // the time the steps so far take

#endif
