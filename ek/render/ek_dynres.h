#ifndef EK_DYNRES_H
#define EK_DYNRES_H

#include "base/ek_base.h"
#include "base/ek_math.h"

// Dynamic resolution: the 3D image's scale picked each frame from the GPU's frame time against the frame's budget,
// so a scene too heavy for the GPU at full size (an integrated GPU at 1440p, a phone) keeps its frame rate with fewer
// pixels. Pure: the caller passes the GPU time (ek_gpu_frame_time) and the wall time since the last call.
//
// Down at once when the GPU time passes 90% of the budget, to the scale whose pixels (the cost goes with scale
// squared) fit 80%; up after a second under 75%, to the scale that should fit 70% (at least a step, if that one fits
// 80%). The first second's times don't count (bakes, compiles, uploads). Scales are whole sixteenths:
// each change remakes the scene's render targets, so they change seldom. After a change, measurements wait a moment
// (the GPU time comes back frames late).
typedef struct {
  f32 scale;    // the scale now; 0 before the first update (counts as max)
  f32 gpu_ms;   // the GPU time, smoothed
  f32 settle;   // seconds before measurements count again
  f32 calm;     // seconds the GPU has had room to spare
} ek_dynres_t;

#define EK_DYNRES_STEP (1.0f / 16.0f)

// The scale for this frame, between min_scale and max_scale. gpu_ms 0 (not measured) or budget_ms 0 keeps it.
f32 ek_dynres_update(ek_dynres_t *d, f32 gpu_ms, f32 budget_ms, f32 dt, f32 min_scale, f32 max_scale);

#endif
