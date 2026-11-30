#ifndef EK_ENVIRONMENT_H
#define EK_ENVIRONMENT_H

#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_math.h"

// Environments for image-based lighting, baked on the CPU: the light arriving
// from every direction, as a lat-long (equirect) map whose mips are
// prefiltered for rougher and rougher reflections (GGX), and 9 spherical
// harmonics for diffuse light. Pure: no GPU, no files (the renderer uploads
// the levels; tests bake small ones). Linear light, RGB.
//
// Lat-long layout, the same in mesh.slang: u = atan2(x, -z) / 2pi + 0.5
// (so -Z, the camera's default forward, is the map's middle), v = acos(y) / pi
// (up at the top row). A texel's direction is its centre's.
//
// Baking is split into row ranges so callers can spread it across lanes:
//   ek_env_init                     sizes and memory
//   ek_env_fill_sky / _image        level 0, any rows, any order (a sky: ek_env_set_sun)
//   ek_env_source_mips              once: the unfiltered chain prefiltering samples
//   ek_env_prefilter                levels 1.., any rows, any order
//   ek_env_irradiance               once: the harmonics
// Every texel depends only on the source, so the result is the same however
// the rows are shared.

#define EK_ENV_MAX_LEVELS 8u

// A procedural sky, all linear: a gradient from the zenith to the horizon,
// the ground below, and a sun disc.
typedef struct {
  ek_vec3_t sun_direction; // where sunlight goes (like a directional light); zero: no sun
  f32 sun_size;            // radians across the disc
  f32 sun[3];              // the disc's radiance
  f32 zenith[3], horizon[3], ground[3];
} ek_env_sky_t;

typedef struct {
  u32 width, height, levels; // level 0 (height = width / 2)
  f32 *level[EK_ENV_MAX_LEVELS];  // RGBA (a = 1) per texel; level k is max(1, w >> k) by max(1, h >> k): prefiltered
  f32 *source[EK_ENV_MAX_LEVELS]; // the unfiltered chain (source[0] is level 0 with a sky's sun disc)
  f32 sh[9][3];              // irradiance / pi: diffuse = albedo * sum(sh[i] * basis_i(n))
  // A sky's sun, which level 0 leaves out: a few texels across it would be a
  // blob, so the renderer draws it (ek_env_sun_disc). sun all 0: none.
  ek_vec3_t sun_to;          // towards its centre
  f32 sun_radius;            // radians
  f32 sun[3];                // radiance at the centre
} ek_env_t;

// width: a power of two from 16 to 4096. Levels go down to 8 texels high
// (at most EK_ENV_MAX_LEVELS); level k is for roughness k / (levels - 1).
void ek_env_init(ek_env_t *env, ek_arena_t *arena, u32 width);
u32  ek_env_level_width(const ek_env_t *env, u32 level);
u32  ek_env_level_height(const ek_env_t *env, u32 level);

ek_vec3_t ek_env_dir(f32 u, f32 v);
void      ek_env_uv(ek_vec3_t dir, f32 *u, f32 *v);
// The sky without its sun's disc (the gradients and the glow around the sun).
ek_vec3_t ek_env_sky_radiance(const ek_env_sky_t *sky, ek_vec3_t dir);
// The disc alone, its rim edge radii wide.
ek_vec3_t ek_env_sky_sun(const ek_env_sky_t *sky, ek_vec3_t dir, f32 edge);
// The disc's profile x radii from its centre: limb-darkened (0.4 at the rim),
// the rim smoothed over edge radii. The same in mesh.slang.
f32 ek_env_sun_disc(f32 x, f32 edge);

// Level 0, rows [first, last): the sky in level 0, sky and sun in the source.
void ek_env_fill_sky(ek_env_t *env, const ek_env_sky_t *sky, u32 first, u32 last);
// Once, for a sky: the sun the renderer draws (env->sun_*).
void ek_env_set_sun(ek_env_t *env, const ek_env_sky_t *sky);
// From an equirect RGB image (any size, same layout), sampled bilinearly.
void ek_env_fill_image(ek_env_t *env, const f32 *rgb, u32 width, u32 height, u32 first, u32 last);
void ek_env_source_mips(ek_env_t *env);
// Level >= 1, rows [first, last): GGX with samples directions a texel,
// each read from the source mip whose texels match its share of the lobe
// (filtered importance sampling: no fireflies from small bright spots).
void ek_env_prefilter(ek_env_t *env, u32 level, u32 first, u32 last, u32 samples);
void ek_env_irradiance(ek_env_t *env);
// The 9 basis functions at a unit direction (the same in mesh.slang).
void ek_env_sh_basis(ek_vec3_t n, f32 out[9]);

// f32 to IEEE half (round to nearest even; past 65504: 65504).
u16 ek_env_half(f32 v);

#endif
