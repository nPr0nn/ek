#ifndef EK_NOISE_H
#define EK_NOISE_H

#include "base/ek_base.h"
#include "base/ek_math.h"

// Noise over space: terrain, clouds, textures, shake. A pure function of
// position and seed, from any lane, the same on every platform. (Noise as a
// sound is audio/ek_dsp.h's.)
typedef enum {
  EK_NOISE_GRADIENT = 0, // Perlin's: smooth, 0 at whole coordinates
  EK_NOISE_VALUE,        // softer, blockier
  EK_NOISE_CELLULAR,     // the distance to the nearest of one point a cell (Worley's): -1 at it
  EK_NOISE_CELL_EDGES,   // how far from the border between two cells: -1 on it (cracks, scales)
} ek_noise_kind_t;

typedef struct {
  ek_noise_kind_t kind;
  u32 seed;
  u32 octaves;    // 0: 1. Finer and fainter copies added (up to 12)
  f32 lacunarity; // 0: 2. How much finer each is
  f32 gain;       // 0: 0.5. How much fainter
  u32 period;     // 0: none. Repeats after this many units in every axis (seamless tiles; a whole lacunarity)
  bool ridged;    // sharp crests: mountains, veins
} ek_noise_pattern_t;

// About -1..1. Features are about a unit in size: scale the coordinates.
f32 ek_noise_2d(const ek_noise_pattern_t *p, f32 x, f32 y);
f32 ek_noise_3d(const ek_noise_pattern_t *p, f32 x, f32 y, f32 z);

#endif
