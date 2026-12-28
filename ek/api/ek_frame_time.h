#ifndef EK_FRAME_TIME_H
#define EK_FRAME_TIME_H

#include "base/ek_base.h"

// ek_frame_set_smoothing: how long a frame lasts, from how long it measured. A time within a fifth of a refresh period
// (seconds; 0: unknown) of a whole number of them, up to 8, counts as that number. The rest is kept in *owed and paid
// back 2% a frame, so the sum stays true to the clock.
static inline f32 ek_frame_time(f32 measured, f32 period, f32 *owed) {
  f32 real = measured + *owed;
  f32 periods = period > 0.0f ? (f32)(u32)(real / period + 0.5f) : 0.0f, off = real - periods * period;
  if (periods < 1.0f || periods > 8.0f || off > period * 0.2f || off < period * -0.2f) {
    *owed = 0.0f;
    return EK_MAX(real, 0.0f);
  }
  f32 pays = off * 0.02f;
  *owed = off - pays;
  return periods * period + pays;
}

#endif
