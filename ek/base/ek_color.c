// Colour conversions (ek_color.h).

ek_color_t ek_color_hex(u32 v) { return (ek_color_t){ (u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v }; }
u32 ek_color_to_hex(ek_color_t c) { return (u32)c.r << 24 | (u32)c.g << 16 | (u32)c.b << 8 | c.a; }

static u8 ek_color_byte(f32 v) { return (u8)(ek_clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

ek_color_t ek_color_hsv(f32 hue, f32 s, f32 v, f32 alpha) {
  f32 h = hue / 360.0f;
  h = (h - ek_floorf(h)) * 6.0f;
  s = ek_clampf(s, 0.0f, 1.0f);
  v = ek_clampf(v, 0.0f, 1.0f);
  f32 f = h - ek_floorf(h), p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f)), r, g, b;
  switch ((u32)h % 6u) {
    case 0: r = v, g = t, b = p; break;
    case 1: r = q, g = v, b = p; break;
    case 2: r = p, g = v, b = t; break;
    case 3: r = p, g = q, b = v; break;
    case 4: r = t, g = p, b = v; break;
    default: r = v, g = p, b = q; break;
  }
  return (ek_color_t){ ek_color_byte(r), ek_color_byte(g), ek_color_byte(b), ek_color_byte(alpha) };
}

ek_vec3_t ek_color_to_hsv(ek_color_t c) {
  f32 r = (f32)c.r / 255.0f, g = (f32)c.g / 255.0f, b = (f32)c.b / 255.0f;
  f32 top = EK_MAX(r, EK_MAX(g, b)), d = top - EK_MIN(r, EK_MIN(g, b));
  if (d <= 0.0f) return (ek_vec3_t){ 0, 0, top };
  f32 h = top == r ? (g - b) / d : top == g ? 2.0f + (b - r) / d : 4.0f + (r - g) / d;
  return (ek_vec3_t){ (h < 0.0f ? h + 6.0f : h) * 60.0f, d / top, top };
}

ek_vec4_t ek_color_to_linear(ek_color_t c) {
  return (ek_vec4_t){ ek_srgb_linear[c.r], ek_srgb_linear[c.g], ek_srgb_linear[c.b], (f32)c.a / 255.0f };
}

ek_color_t ek_color_from_linear(ek_vec4_t c) {
  return (ek_color_t){ ek_srgb_from_linear(c.x), ek_srgb_from_linear(c.y), ek_srgb_from_linear(c.z), ek_color_byte(c.w) };
}

// Bjorn Ottosson's matrices.
ek_vec3_t ek_oklab_from_linear(ek_vec3_t c) {
  f32 l = ek_cbrtf(0.4122214708f * c.x + 0.5363325363f * c.y + 0.0514459929f * c.z);
  f32 m = ek_cbrtf(0.2119034982f * c.x + 0.6806995451f * c.y + 0.1073969566f * c.z);
  f32 s = ek_cbrtf(0.0883024619f * c.x + 0.2817188376f * c.y + 0.6299787005f * c.z);
  return (ek_vec3_t){ 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
                      1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
                      0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s };
}

ek_vec3_t ek_oklab_to_linear(ek_vec3_t c) {
  f32 l = c.x + 0.3963377774f * c.y + 0.2158037573f * c.z, m = c.x - 0.1055613458f * c.y - 0.0638541728f * c.z,
      s = c.x - 0.0894841775f * c.y - 1.2914855480f * c.z;
  l = l * l * l;
  m = m * m * m;
  s = s * s * s;
  return (ek_vec3_t){ 4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
                      -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
                      -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s };
}

ek_vec3_t ek_color_to_oklab(ek_color_t c) {
  return ek_oklab_from_linear((ek_vec3_t){ ek_srgb_linear[c.r], ek_srgb_linear[c.g], ek_srgb_linear[c.b] });
}

ek_color_t ek_color_oklab(ek_vec3_t lab, f32 alpha) {
  ek_vec3_t c = ek_oklab_to_linear(lab);
  return ek_color_from_linear((ek_vec4_t){ c.x, c.y, c.z, alpha });
}

ek_color_t ek_color_oklch(f32 lightness, f32 chroma, f32 hue, f32 alpha) {
  f32 a = hue * (EK_PI / 180.0f);
  return ek_color_oklab((ek_vec3_t){ lightness, chroma * ek_cosf(a), chroma * ek_sinf(a) }, alpha);
}

ek_color_t ek_color_mix(ek_color_t a, ek_color_t b, f32 t) {
  if (t <= 0.0f) return a;
  if (t >= 1.0f) return b;
  // Weighted by alpha: a transparent end lends no colour.
  f32 wa = (f32)a.a * (1.0f - t), wb = (f32)b.a * t, w = wa + wb;
  if (w <= 0.0f) return (ek_color_t){0};
  ek_vec3_t x = ek_color_to_oklab(a), y = ek_color_to_oklab(b);
  f32 k = wb / w;
  return ek_color_oklab((ek_vec3_t){ ek_lerpf(x.x, y.x, k), ek_lerpf(x.y, y.y, k), ek_lerpf(x.z, y.z, k) }, w / 255.0f);
}

ek_color_t ek_color_fade(ek_color_t c, f32 alpha) {
  c.a = ek_color_byte((f32)c.a / 255.0f * alpha);
  return c;
}

ek_color_t ek_color_lighten(ek_color_t c, f32 amount) {
  ek_color_t to = amount < 0.0f ? (ek_color_t){ 0, 0, 0, c.a } : (ek_color_t){ 255, 255, 255, c.a };
  return ek_color_mix(c, to, ek_absf(ek_clampf(amount, -1.0f, 1.0f)));
}

ek_color_t ek_color_over(ek_color_t under, ek_color_t over) {
  ek_vec4_t u = ek_color_to_linear(under), o = ek_color_to_linear(over);
  f32 k = u.w * (1.0f - o.w), a = o.w + k;
  if (a <= 0.0f) return (ek_color_t){0};
  return ek_color_from_linear((ek_vec4_t){ (o.x * o.w + u.x * k) / a, (o.y * o.w + u.y * k) / a, (o.z * o.w + u.z * k) / a, a });
}

f32 ek_color_luminance(ek_color_t c) {
  return 0.2126f * ek_srgb_linear[c.r] + 0.7152f * ek_srgb_linear[c.g] + 0.0722f * ek_srgb_linear[c.b];
}

f32 ek_color_contrast(ek_color_t a, ek_color_t b) {
  f32 x = ek_color_luminance(a), y = ek_color_luminance(b);
  return (EK_MAX(x, y) + 0.05f) / (EK_MIN(x, y) + 0.05f);
}
