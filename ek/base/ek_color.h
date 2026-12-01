#ifndef EK_COLOR_H
#define EK_COLOR_H

#include "base/ek_base.h"
#include "base/ek_math.h"
#include "base/ek_srgb_tables.h"

// Colours: ek_color_t (sRGB bytes, straight alpha) to and from linear light,
// HSV and OKLab. Light adds up in linear light; OKLab is even to the eye: mix
// there for gradients that don't go grey or dark halfway. The same bits on
// every platform.

static inline f32 ek_srgb_to_linear(u8 c) { return ek_srgb_linear[c]; }

// 0..255, not rounded.
static inline f32 ek_srgb_from_linear_f(f32 l) {
  if (!(l > 0.0001220703125f)) return l > 0.0f ? l * 3294.6f : 0.0f;
  if (l >= 1.0f) return 255.0f;
  u32 bits;
  __builtin_memcpy(&bits, &l, 4);
  const f32 *line = ek_srgb_lines[(bits - 0x39000000u) >> 18]; // 2^-13's bits; 32 buckets an octave
  return line[0] + line[1] * l;
}
static inline u8 ek_srgb_from_linear(f32 l) { return (u8)(ek_srgb_from_linear_f(l) + 0.5f); }

ek_color_t ek_color_hex(u32 rgba);            // 0xRRGGBBAA
u32        ek_color_to_hex(ek_color_t c);
ek_color_t ek_color_hsv(f32 hue, f32 saturation, f32 value, f32 alpha); // hue in degrees (any), the rest 0..1
ek_vec3_t  ek_color_to_hsv(ek_color_t c);     // a grey's hue is 0
ek_vec4_t  ek_color_to_linear(ek_color_t c);  // straight alpha
ek_color_t ek_color_from_linear(ek_vec4_t c); // clamped
ek_vec3_t  ek_oklab_from_linear(ek_vec3_t rgb);   // x: lightness 0..1; y: green to red; z: blue to yellow
ek_vec3_t  ek_oklab_to_linear(ek_vec3_t lab);
ek_vec3_t  ek_color_to_oklab(ek_color_t c);
ek_color_t ek_color_oklab(ek_vec3_t lab, f32 alpha);
ek_color_t ek_color_oklch(f32 lightness, f32 chroma, f32 hue, f32 alpha); // hue in degrees; chroma to about 0.3
ek_color_t ek_color_mix(ek_color_t a, ek_color_t b, f32 t);   // in OKLab
ek_color_t ek_color_fade(ek_color_t c, f32 alpha);            // alpha times this
ek_color_t ek_color_lighten(ek_color_t c, f32 amount);        // -1 (black) .. 1 (white), in OKLab
ek_color_t ek_color_over(ek_color_t under, ek_color_t over);  // what's seen, in linear light
f32        ek_color_luminance(ek_color_t c);                  // linear, 0..1
f32        ek_color_contrast(ek_color_t a, ek_color_t b);     // WCAG's ratio, 1..21 (4.5 and up reads well)

#endif
