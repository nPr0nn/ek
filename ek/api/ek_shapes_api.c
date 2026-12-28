// ek.h's shapes: geometry and styles into the renderer's vector records
// (render/ek_render.h), splines and shapes' curves flattened into polylines,
// polygons and shapes built into Slug records (text/ek_slug.c) in scratch.
// SVG documents are ek_svg_api.c's. Unity fragment after ek_api.c and
// ek_text_api.c. Draws: any lane, between ek_draw_begin and ek_draw_end.

#define EK_SHAPE_DEG 0.0174532925f
#define EK_SHAPE_FLAT_PX 0.25f // polylines from curves stay this close to them (target pixels)

// An all-zero colour is "unset": white (a texture's tint, a style given only a
// texture). In a gradient every colour is meant: transparent stays transparent.
static ek_color_t ek_style_color(const ek_shape_style_t *s) {
  ek_color_t c = s->color;
  return (c.r | c.g | c.b | c.a) || s->gradient != EK_GRADIENT_NONE ? c : EK_WHITE;
}

// Plain calls draw their colour as given: transparent draws nothing.
static bool ek_style_plain(ek_t *e, ek_color_t color, ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render || !color.a) return false;
  *style = (ek_shape_style_t){ .color = color };
  return true;
}

static f32 ek_style_zoom(ek_t *e) {
  f32 scale, rotation;
  ek_render_view_transform(e->render, &scale, &rotation);
  return EK_MAX(ek_absf(scale), 1e-3f);
}

// Room past the edge for the antialiasing ramp and the blur, in draw units.
static f32 ek_style_margin(ek_t *e, const ek_shape_style_t *s) {
  return (1.5f + EK_MAX(s->softness, 0.0f)) / ek_style_zoom(e);
}

static u32 ek_color_bits(ek_color_t c) {
  u32 v;
  EK_MEM_COPY(&v, &c, sizeof(v));
  return v;
}

static ek_color_t ek_color_mul(ek_color_t a, ek_color_t b) {
  return (ek_color_t){ (u8)((a.r * b.r + 127u) / 255u), (u8)((a.g * b.g + 127u) / 255u), (u8)((a.b * b.b + 127u) / 255u),
                       (u8)((a.a * b.a + 127u) / 255u) };
}

// The texture's uv for src (texture pixels; zero: all), as u0 v0 du dv. False: no texture.
static bool ek_style_texture(ek_t *e, const ek_shape_style_t *s, f32 out[4]) {
  if (!s->texture.v) return false;
  u32 w = 0, h = 0;
  ek_render_texture_size(e->render, ek_tex(s->texture), &w, &h);
  if (!w || !h) return false;
  ek_rect_t src = s->src;
  if (src.width == 0.0f && src.height == 0.0f) src = (ek_rect_t){ 0.0f, 0.0f, (f32)w, (f32)h };
  out[0] = src.x / (f32)w;
  out[1] = src.y / (f32)h;
  out[2] = src.width / (f32)w;
  out[3] = src.height / (f32)h;
  return true;
}

// The gradient's fields (or the texture's mapping), for a shape centred at c
// (local units) with half extents h.
static void ek_style_paint(ek_t *e, ek_render_shape_t *p, const ek_shape_style_t *s, ek_vec2_t c, ek_vec2_t h) {
  f32 t[4];
  if (ek_style_texture(e, s, t)) {
    f32 kx = t[2] / EK_MAX(2.0f * h.x, 1e-6f), ky = t[3] / EK_MAX(2.0f * h.y, 1e-6f);
    p->g[0] = kx;
    p->g[1] = ky;
    p->g[2] = t[0] - (c.x - h.x) * kx;
    p->g[3] = t[1] - (c.y - h.y) * ky;
    p->type_flags |= EK_RENDER_TEXTURED << 8;
    return;
  }
  p->color2 = ek_color_bits(s->color2);
  switch (s->gradient) {
    case EK_GRADIENT_LINEAR: {
      f32 a = s->angle * EK_SHAPE_DEG, dx = ek_cosf(a), dy = ek_sinf(a);
      f32 span = 2.0f * EK_MAX(ek_absf(h.x * dx) + ek_absf(h.y * dy), 1e-6f);
      p->g[0] = dx / span;
      p->g[1] = dy / span;
      p->g[2] = 0.5f - (p->g[0] * c.x + p->g[1] * c.y);
      p->type_flags |= EK_RENDER_GRADIENT_LINEAR << 8;
      break;
    }
    case EK_GRADIENT_RADIAL:
      p->g[0] = c.x;
      p->g[1] = c.y;
      p->g[2] = 1.0f / EK_MAX(EK_MAX(h.x, h.y), 1e-6f);
      p->type_flags |= EK_RENDER_GRADIENT_RADIAL << 8;
      break;
    case EK_GRADIENT_CORNERS:
      p->colors[0] = ek_color_bits(s->corner_colors[0]);
      p->colors[1] = ek_color_bits(s->corner_colors[1]);
      p->type_flags |= EK_RENDER_GRADIENT_CORNERS << 8;
      break;
    case EK_GRADIENT_NONE:
      break;
  }
}

// A Slug fill's paint for the style over bounds b (the record's units).
// False: the plain colour does.
static bool ek_style_fill_paint(ek_t *e, const ek_shape_style_t *s, ek_rect_t b, ek_render_paint_t *out,
                                ek_gpu_texture_h *texture) {
  *out = (ek_render_paint_t){0};
  f32 t[4];
  f32 hx = 0.5f * EK_MAX(b.width, 1e-6f), hy = 0.5f * EK_MAX(b.height, 1e-6f);
  f32 cx = b.x + hx, cy = b.y + hy;
  if (ek_style_texture(e, s, t)) {
    f32 kx = t[2] / (2.0f * hx), ky = t[3] / (2.0f * hy);
    out->flags = EK_RENDER_PAINT_TEXTURE;
    f32 m[6] = { kx, 0.0f, t[0] - b.x * kx, 0.0f, ky, t[1] - b.y * ky };
    EK_MEM_COPY(out->m, m, sizeof(m));
    *texture = ek_tex(s->texture);
    return true;
  }
  if (s->gradient == EK_GRADIENT_LINEAR) {
    f32 a = s->angle * EK_SHAPE_DEG, dx = ek_cosf(a), dy = ek_sinf(a);
    f32 span = 2.0f * EK_MAX(ek_absf(hx * dx) + ek_absf(hy * dy), 1e-6f);
    out->flags = EK_RENDER_PAINT_LINEAR;
    out->m[0] = dx / span;
    out->m[1] = dy / span;
    out->m[2] = 0.5f - (out->m[0] * cx + out->m[1] * cy);
  } else if (s->gradient == EK_GRADIENT_RADIAL) {
    f32 r = EK_MAX(hx, hy);
    out->flags = EK_RENDER_PAINT_RADIAL;
    f32 m[6] = { 1.0f / r, 0.0f, -cx / r, 0.0f, 1.0f / r, -cy / r };
    EK_MEM_COPY(out->m, m, sizeof(m));
  } else {
    return false;
  }
  out->flags |= 2u << EK_RENDER_PAINT_STOPS_SHIFT;
  out->colors[0] = ek_color_bits(ek_style_color(s));
  out->colors[1] = ek_color_bits(s->color2);
  out->stops = 0xFFu << 8;
  return true;
}

// A shape centred at center (local (0, 0)), its box ex by ey each side, turned rotation degrees.
static void ek_style_centred(ek_t *e, const ek_shape_style_t *s, ek_vec2_t center, f32 ex, f32 ey, f32 rotation,
                             ek_render_shape_t *p) {
  f32 a = rotation * EK_SHAPE_DEG, c = rotation != 0.0f ? ek_cosf(a) : 1.0f, sn = rotation != 0.0f ? ek_sinf(a) : 0.0f;
  ek_vec2_t local[4] = { { -ex, -ey }, { ex, -ey }, { ex, ey }, { -ex, ey } };
  ek_vec2_t corners[4];
  for (u32 i = 0; i < 4; i++) {
    corners[i] = (ek_vec2_t){ center.x + c * local[i].x - sn * local[i].y, center.y + sn * local[i].x + c * local[i].y };
  }
  p->origin[0] = -ex;
  p->origin[1] = -ey;
  p->extent[0] = 2.0f * ex;
  p->extent[1] = 2.0f * ey;
  ek_render_shape(e->render, ek_tex(s->texture), corners, ek_style_color(s), p);
}

void ek_draw_pixel(ek_t *e, ek_vec2_t position, ek_color_t color) {
  EK_ASSERT(e->drawing);
  if (e->render) ek_render_rect(e->render, (ek_rect_t){ ek_floorf(position.x), ek_floorf(position.y), 1.0f, 1.0f }, color);
}

bool ek_draw_antialias(ek_t *e, bool on) {
  return e->render ? ek_render_set_antialias(e->render, on) : true;
}

void ek_draw_blur_pro(ek_t *e, ek_rect_t rect, f32 radius, const f32 radii[4]) {
  EK_ASSERT(e->drawing);
  if (!e->render) return;
  ek_render_blur(e->render, rect, radius, radii);
}

void ek_draw_blur(ek_t *e, ek_rect_t rect, f32 radius, f32 corner_radius) {
  const f32 radii[4] = { corner_radius, corner_radius, corner_radius, corner_radius };
  ek_draw_blur_pro(e, rect, radius, radii);
}

#define EK_SHAPE_HOLE_PX 48.0f // a hole at least this wide and high (target pixels) is worth four quads

// ek_draw_rect_pro, but the pixels inside hole (draw units; NULL: none) need not be drawn: something opaque covers them.
// An outline's own inside is such a hole. Around a big one the quad is cut into four strips: a window's border and
// shadow would otherwise shade every pixel of the window, each as much as its fill does.
static void ek_style_rect(ek_t *e, ek_rect_t rect, const ek_shape_style_t *s, const ek_rect_t *hole) {
  EK_ASSERT(e->drawing);
  if (!e->render) return;
  f32 hx = 0.5f * ek_absf(rect.width), hy = 0.5f * ek_absf(rect.height);
  bool per_corner = s->radii[0] != 0.0f || s->radii[1] != 0.0f || s->radii[2] != 0.0f || s->radii[3] != 0.0f;
  ek_render_shape_t p = {
    .type_flags = EK_RENDER_SHAPE_BOX,
    .thickness = EK_MAX(s->outline, 0.0f),
    .softness = EK_MAX(s->softness, 0.0f),
    .p = { hx, hy },
  };
  for (u32 i = 0; i < 4; i++) p.p[2 + i] = EK_MAX(per_corner ? s->radii[i] : s->radius, 0.0f);
  ek_style_paint(e, &p, s, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ hx, hy });
  // The rect's own point origin lands at (rect.x, rect.y); it turns about it.
  f32 a = s->rotation * EK_SHAPE_DEG, c = s->rotation != 0.0f ? ek_cosf(a) : 1.0f, sn = s->rotation != 0.0f ? ek_sinf(a) : 0.0f;
  f32 ox = hx - s->origin.x, oy = hy - s->origin.y;
  if (rect.width < 0.0f) ox -= rect.width; // a negative size grows the other way
  if (rect.height < 0.0f) oy -= rect.height;
  ek_vec2_t center = { rect.x + c * ox - sn * oy, rect.y + sn * ox + c * oy };
  f32 m = ek_style_margin(e, s);
  f32 scale, turned;
  ek_render_view_transform(e->render, &scale, &turned);
  if (s->rotation == 0.0f && turned == 0.0f && (hole || p.thickness > 0.0f)) {
    // The hole, from the centre. Round corners reach 1 - 1/sqrt(2) of their radius into an outline's inside.
    f32 x0, y0, x1, y1;
    if (hole) {
      x0 = hole->x - center.x, y0 = hole->y - center.y;
      x1 = x0 + hole->width, y1 = y0 + hole->height;
    } else {
      f32 in = p.thickness + m + 0.3f * EK_MAX(EK_MAX(p.p[2], p.p[3]), EK_MAX(p.p[4], p.p[5]));
      x0 = in - hx, y0 = in - hy, x1 = -x0, y1 = -y0;
    }
    f32 ex = hx + m, ey = hy + m;
    x0 = EK_MAX(x0, -ex), y0 = EK_MAX(y0, -ey), x1 = EK_MIN(x1, ex), y1 = EK_MIN(y1, ey);
    if (EK_MIN(x1 - x0, y1 - y0) * ek_absf(scale) >= EK_SHAPE_HOLE_PX) {
      const f32 strips[4][4] = { { -ex, -ey, ex, y0 }, { -ex, y0, x0, y1 }, { x1, y0, ex, y1 }, { -ex, y1, ex, ey } };
      for (u32 k = 0; k < 4; k++) {
        const f32 *b = strips[k];
        if (b[2] <= b[0] || b[3] <= b[1]) continue;
        p.origin[0] = b[0], p.origin[1] = b[1];
        p.extent[0] = b[2] - b[0], p.extent[1] = b[3] - b[1];
        const ek_vec2_t corners[4] = { { center.x + b[0], center.y + b[1] }, { center.x + b[2], center.y + b[1] },
                                       { center.x + b[2], center.y + b[3] }, { center.x + b[0], center.y + b[3] } };
        ek_render_shape(e->render, ek_tex(s->texture), corners, ek_style_color(s), &p);
      }
      return;
    }
  }
  ek_style_centred(e, s, center, hx + m, hy + m, s->rotation, &p);
}

void ek_draw_rect_pro(ek_t *e, ek_rect_t rect, const ek_shape_style_t *style) { ek_style_rect(e, rect, style, NULL); }

void ek_draw_ellipse_pro(ek_t *e, ek_vec2_t center, ek_vec2_t radii, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render) return;
  const ek_shape_style_t *s = style;
  f32 rx = ek_absf(radii.x), ry = ek_absf(radii.y);
  ek_render_shape_t p = {
    .type_flags = EK_RENDER_SHAPE_ELLIPSE,
    .thickness = EK_MAX(s->outline, 0.0f),
    .softness = EK_MAX(s->softness, 0.0f),
    .p = { rx, ry },
  };
  ek_style_paint(e, &p, s, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ rx, ry });
  f32 m = ek_style_margin(e, s);
  ek_style_centred(e, s, center, rx + m, ry + m, s->rotation, &p);
}

void ek_draw_ellipse(ek_t *e, ek_vec2_t center, ek_vec2_t radii, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_ellipse_pro(e, center, radii, &s);
}

void ek_draw_circle_pro(ek_t *e, ek_vec2_t center, f32 radius, const ek_shape_style_t *style) {
  ek_draw_ellipse_pro(e, center, (ek_vec2_t){ radius, radius }, style);
}

void ek_draw_circle(ek_t *e, ek_vec2_t center, f32 radius, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_ellipse_pro(e, center, (ek_vec2_t){ radius, radius }, &s);
}

void ek_draw_ring_pro(ek_t *e, ek_vec2_t center, f32 inner, f32 outer, f32 start, f32 end, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render) return;
  const ek_shape_style_t *s = style;
  inner = EK_MAX(inner, 0.0f);
  outer = EK_MAX(outer, inner);
  if (end < start) {
    f32 t = start;
    start = end;
    end = t;
  }
  bool whole = end - start >= 360.0f;
  ek_render_shape_t p = {
    .type_flags = EK_RENDER_SHAPE_RING,
    .thickness = EK_MAX(s->outline, 0.0f),
    .softness = EK_MAX(s->softness, 0.0f),
    .p = { inner, outer, whole ? 0.0f : (start + s->rotation) * EK_SHAPE_DEG,
           whole ? 7.0f : (end + s->rotation) * EK_SHAPE_DEG },
  };
  ek_style_paint(e, &p, s, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ outer, outer });
  f32 m = ek_style_margin(e, s);
  ek_style_centred(e, s, center, outer + m, outer + m, 0.0f, &p);
}

void ek_draw_ring(ek_t *e, ek_vec2_t center, f32 inner, f32 outer, f32 start, f32 end, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_ring_pro(e, center, inner, outer, start, end, &s);
}

void ek_draw_ngon_pro(ek_t *e, ek_vec2_t center, u32 sides, f32 radius, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render || sides < 3) return;
  const ek_shape_style_t *s = style;
  radius = ek_absf(radius);
  ek_render_shape_t p = {
    .type_flags = EK_RENDER_SHAPE_NGON,
    .thickness = EK_MAX(s->outline, 0.0f),
    .softness = EK_MAX(s->softness, 0.0f),
    .p = { radius, (f32)sides },
  };
  ek_style_paint(e, &p, s, (ek_vec2_t){ 0.0f, 0.0f }, (ek_vec2_t){ radius, radius });
  f32 m = ek_style_margin(e, s);
  ek_style_centred(e, s, center, radius + m, radius + m, s->rotation, &p);
}

void ek_draw_ngon(ek_t *e, ek_vec2_t center, u32 sides, f32 radius, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_ngon_pro(e, center, sides, radius, &s);
}

void ek_draw_triangle_pro(ek_t *e, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render) return;
  const ek_shape_style_t *s = style;
  f32 m = ek_style_margin(e, s);
  f32 x0 = EK_MIN(a.x, EK_MIN(b.x, c.x)) - m, y0 = EK_MIN(a.y, EK_MIN(b.y, c.y)) - m;
  f32 x1 = EK_MAX(a.x, EK_MAX(b.x, c.x)) + m, y1 = EK_MAX(a.y, EK_MAX(b.y, c.y)) + m;
  ek_render_shape_t p = {
    .type_flags = EK_RENDER_SHAPE_TRIANGLE,
    .thickness = EK_MAX(s->outline, 0.0f),
    .softness = EK_MAX(s->softness, 0.0f),
    .origin = { x0, y0 },
    .extent = { x1 - x0, y1 - y0 },
    .p = { a.x, a.y, b.x, b.y, c.x, c.y },
  };
  ek_style_paint(e, &p, s, (ek_vec2_t){ 0.5f * (x0 + x1), 0.5f * (y0 + y1) },
                 (ek_vec2_t){ 0.5f * (x1 - x0) - m, 0.5f * (y1 - y0) - m });
  ek_vec2_t corners[4] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
  ek_render_shape(e->render, ek_tex(s->texture), corners, ek_style_color(s), &p);
}

void ek_draw_triangle(ek_t *e, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_triangle_pro(e, a, b, c, &s);
}

static u32 ek_style_cap(ek_cap_t cap) {
  switch (cap) {
    case EK_CAP_BUTT: return EK_RENDER_CAP_BUTT;
    case EK_CAP_SQUARE: return EK_RENDER_CAP_SQUARE;
    case EK_CAP_ROUND: break;
  }
  return EK_RENDER_CAP_ROUND;
}

static u32 ek_style_join(ek_join_t join, bool closed) {
  switch (join) {
    case EK_JOIN_ROUND: return EK_RENDER_JOIN_ROUND;
    case EK_JOIN_MITER: return EK_RENDER_JOIN_MITER;
    case EK_JOIN_BEVEL: return EK_RENDER_JOIN_BEVEL;
    case EK_JOIN_DEFAULT: break;
  }
  return closed ? EK_RENDER_JOIN_MITER : EK_RENDER_JOIN_ROUND;
}

void ek_draw_line_pro(ek_t *e, ek_vec2_t a, ek_vec2_t b, f32 thick, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render) return;
  const ek_shape_style_t *s = style;
  thick = ek_absf(thick);
  f32 dx = b.x - a.x, dy = b.y - a.y, len = ek_sqrtf(dx * dx + dy * dy);
  f32 cx = len > 0.0f ? dx / len : 1.0f, cy = len > 0.0f ? dy / len : 0.0f;
  // The line's own frame: a at (0, 0), b at (len, 0); its quad turns with it.
  f32 hw = 0.5f * thick, m = ek_style_margin(e, s);
  f32 reach = (s->cap == EK_CAP_BUTT ? 0.0f : hw) + m;
  ek_render_shape_t p = {
    .type_flags = EK_RENDER_SHAPE_SEGMENT | (ek_style_cap(s->cap) << 8),
    .thickness = thick,
    .softness = EK_MAX(s->softness, 0.0f),
    .origin = { -reach, -(hw + m) },
    .extent = { len + 2.0f * reach, thick + 2.0f * m },
    .p = { 0.0f, 0.0f, len, 0.0f, s->dash_offset },
  };
  if (s->dash > 0.0f) {
    p.type_flags |= EK_RENDER_DASHED << 8;
    p.dash = s->dash;
    p.gap = s->gap > 0.0f ? s->gap : s->dash;
  }
  // Gradients along the line (angle 0) or about its middle; no corners or textures.
  ek_shape_style_t paint = *s;
  paint.texture = (ek_texture_t){0};
  if (paint.gradient == EK_GRADIENT_CORNERS) paint.gradient = EK_GRADIENT_NONE;
  ek_style_paint(e, &p, &paint, (ek_vec2_t){ 0.5f * len, 0.0f }, (ek_vec2_t){ 0.5f * len, hw });
  ek_vec2_t local[4] = { { -reach, -(hw + m) }, { len + reach, -(hw + m) }, { len + reach, hw + m }, { -reach, hw + m } };
  ek_vec2_t corners[4];
  for (u32 i = 0; i < 4; i++) {
    corners[i] = (ek_vec2_t){ a.x + cx * local[i].x - cy * local[i].y, a.y + cy * local[i].x + cx * local[i].y };
  }
  ek_render_shape(e->render, (ek_gpu_texture_h){0}, corners, ek_style_color(s), &p);
}

void ek_draw_line(ek_t *e, ek_vec2_t a, ek_vec2_t b, f32 thick, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_line_pro(e, a, b, thick, &s);
}

void ek_draw_arrow(ek_t *e, ek_vec2_t from, ek_vec2_t to, f32 thick, ek_color_t color) {
  ek_shape_style_t s;
  if (!ek_style_plain(e, color, &s)) return;
  thick = ek_absf(thick);
  f32 dx = to.x - from.x, dy = to.y - from.y, len = ek_sqrtf(dx * dx + dy * dy);
  if (len <= 0.0f) return;
  dx /= len;
  dy /= len;
  f32 head = EK_MIN(EK_MAX(thick * 4.0f, 6.0f), len), half = head * 0.6f;
  ek_vec2_t base = { to.x - dx * head, to.y - dy * head };
  if (len > head) {
    // The shaft stops a little inside the head, so they meet without a seam.
    s.cap = EK_CAP_BUTT;
    ek_draw_line_pro(e, from, (ek_vec2_t){ base.x + dx * 0.5f, base.y + dy * 0.5f }, thick, &s);
  }
  ek_draw_triangle(e, to, (ek_vec2_t){ base.x - dy * half, base.y + dx * half }, (ek_vec2_t){ base.x + dy * half, base.y - dx * half },
                   color);
}

// A stroke from a style: width in draw units, a gradient over bounds b (draw units).
static ek_render_stroke_t ek_style_stroke(ek_t *e, const ek_shape_style_t *s, f32 width, bool closed, ek_rect_t b) {
  ek_render_stroke_t st = {
    .width = ek_absf(width),
    .softness = EK_MAX(s->softness, 0.0f),
    .flags = ek_style_cap(s->cap) | ek_style_join(s->join, closed) | (closed ? EK_RENDER_CLOSED : 0u),
    .dash = EK_MAX(s->dash, 0.0f),
    .gap = s->gap > 0.0f ? s->gap : s->dash,
    .phase = s->dash_offset,
    .miter_limit = s->miter_limit,
  };
  if (s->gradient == EK_GRADIENT_LINEAR || s->gradient == EK_GRADIENT_RADIAL) {
    ek_render_shape_t p = {0};
    ek_shape_style_t paint = *s;
    paint.texture = (ek_texture_t){0};
    f32 hx = 0.5f * b.width, hy = 0.5f * b.height;
    ek_style_paint(e, &p, &paint, (ek_vec2_t){ b.x + hx, b.y + hy }, (ek_vec2_t){ hx, hy });
    st.flags |= (p.type_flags >> 8) & EK_RENDER_GRADIENT_MASK;
    st.g[0] = p.g[0];
    st.g[1] = p.g[1];
    st.g[2] = p.g[2];
    st.color2 = p.color2;
  }
  return st;
}

static ek_rect_t ek_points_bounds(const ek_vec2_t *points, u32 count) {
  f32 x0 = points[0].x, y0 = points[0].y, x1 = x0, y1 = y0;
  for (u32 i = 1; i < count; i++) {
    x0 = EK_MIN(x0, points[i].x);
    y0 = EK_MIN(y0, points[i].y);
    x1 = EK_MAX(x1, points[i].x);
    y1 = EK_MAX(y1, points[i].y);
  }
  return (ek_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

void ek_draw_lines_pro(ek_t *e, const ek_vec2_t *points, u32 count, f32 thick, bool closed, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render || !points || count < 2) return;
  ek_render_stroke_t stroke = ek_style_stroke(e, style, thick, closed, ek_points_bounds(points, count));
  ek_render_stroke(e->render, points, count, ek_style_color(style), &stroke);
}

void ek_draw_lines(ek_t *e, const ek_vec2_t *points, u32 count, f32 thick, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_lines_pro(e, points, count, thick, false, &s);
}

// A Slug record of curves (bounds: their box) built into words in arena:
// its length, 0 when it can't be (too big: logged).
static u32 ek_fill_build(ek_arena_t *arena, const ek_curve_t *curves, u32 count, ek_rect_t bounds, u32 **words) {
  ek_glyph_outline_t outline = { .curves = (ek_curve_t *)curves, .curve_count = count,
                                 .bounds = { bounds.x, bounds.y, EK_MAX(bounds.width, 1e-3f), EK_MAX(bounds.height, 1e-3f) } };
  // Room for the header, the band lists (a curve may sit in every band) and the curves.
  u32 cap = 64u + count * (6u + 2u * 16u);
  *words = EK_PUSH_ARRAY(arena, u32, cap);
  u32 n = ek_slug_build(&outline, *words, cap);
  if (n == UINT32_MAX || n >= 65536u) {
    EK_LOG(EK_LOG_WARN, "draw", "a fill of {} curves is too big for one record: not drawn", sp_fmt_uint(count));
    return 0;
  }
  return n;
}

// The quad over bounds (record units, grown by margin draw units) through xf.
static void ek_fill_quad(const ek_affine_t *xf, ek_rect_t bounds, f32 margin, ek_vec2_t corners[4], f32 uv[4]) {
  f32 m = margin / EK_MAX(ek_affine_scale(xf), 1e-6f);
  f32 x0 = bounds.x - m, y0 = bounds.y - m, x1 = bounds.x + bounds.width + m, y1 = bounds.y + bounds.height + m;
  corners[0] = ek_affine_apply(xf, (ek_vec2_t){ x0, y0 });
  corners[1] = ek_affine_apply(xf, (ek_vec2_t){ x1, y0 });
  corners[2] = ek_affine_apply(xf, (ek_vec2_t){ x1, y1 });
  corners[3] = ek_affine_apply(xf, (ek_vec2_t){ x0, y1 });
  uv[0] = x0;
  uv[1] = y0;
  uv[2] = x1;
  uv[3] = y1;
}

// The part over [x0, x1] x [y0, y1] (record units) through xf.
static ek_render_fill_part_t ek_fill_part(const ek_affine_t *xf, f32 x0, f32 y0, f32 x1, f32 y1, bool solid) {
  ek_render_fill_part_t p = { .uv = { x0, y0, x1, y1 }, .solid = solid };
  p.corners[0] = ek_affine_apply(xf, (ek_vec2_t){ x0, y0 });
  p.corners[1] = ek_affine_apply(xf, (ek_vec2_t){ x1, y0 });
  p.corners[2] = ek_affine_apply(xf, (ek_vec2_t){ x1, y1 });
  p.corners[3] = ek_affine_apply(xf, (ek_vec2_t){ x0, y1 });
  return p;
}

// Slug costs ~11x a plain shape per pixel, so a big fill is cut
// into cells of about EK_FILL_CELL screen pixels: cells a curve (grown by the
// edge's margin) may touch evaluate curves, the others are wholly in (solid)
// or out (skipped), one test per run; each row's runs of a kind are one quad.
#define EK_FILL_CELL 32.0f
#define EK_FILL_GRID 96u // cells a side at most
static u32 ek_fill_cut(ek_arena_t *arena, const ek_curve_t *curves, u32 count, const u32 *words, bool even_odd,
                       ek_rect_t bounds, f32 m, const ek_affine_t *xf, f32 px_per_unit, ek_render_fill_part_t **out) {
  f32 x0 = bounds.x - m, y0 = bounds.y - m, w = bounds.width + 2.0f * m, h = bounds.height + 2.0f * m;
  if (w * px_per_unit < 4.0f * EK_FILL_CELL || h * px_per_unit < 4.0f * EK_FILL_CELL) {
    *out = EK_PUSH(arena, ek_render_fill_part_t);
    **out = ek_fill_part(xf, x0, y0, x0 + w, y0 + h, false);
    return 1;
  }
  f32 cell = EK_FILL_CELL / px_per_unit;
  f32 cx = EK_MAX(cell, w / (f32)EK_FILL_GRID), cy = EK_MAX(cell, h / (f32)EK_FILL_GRID);
  u32 nx = EK_MIN((u32)ek_ceilf(w / cx), EK_FILL_GRID), ny = EK_MIN((u32)ek_ceilf(h / cy), EK_FILL_GRID);
  u8 *edge = EK_PUSH_ARRAY(arena, u8, (u64)nx * ny);
  for (u32 c = 0; c < count; c++) {
    const ek_curve_t *k = &curves[c];
    f32 bx0 = EK_MIN(k->p0.x, EK_MIN(k->p1.x, k->p2.x)) - m, bx1 = EK_MAX(k->p0.x, EK_MAX(k->p1.x, k->p2.x)) + m;
    f32 by0 = EK_MIN(k->p0.y, EK_MIN(k->p1.y, k->p2.y)) - m, by1 = EK_MAX(k->p0.y, EK_MAX(k->p1.y, k->p2.y)) + m;
    s32 i0 = (s32)ek_floorf((bx0 - x0) / cx), i1 = (s32)ek_floorf((bx1 - x0) / cx);
    s32 j0 = (s32)ek_floorf((by0 - y0) / cy), j1 = (s32)ek_floorf((by1 - y0) / cy);
    i0 = EK_CLAMP(i0, 0, (s32)nx - 1);
    i1 = EK_CLAMP(i1, 0, (s32)nx - 1);
    j0 = EK_CLAMP(j0, 0, (s32)ny - 1);
    j1 = EK_CLAMP(j1, 0, (s32)ny - 1);
    for (s32 j = j0; j <= j1; j++) EK_MEM_SET(&edge[(u32)j * nx + (u32)i0], 1, (u64)(i1 - i0 + 1));
  }
  // At most one part per cell; usually a few per row.
  ek_render_fill_part_t *parts = EK_PUSH_ARRAY(arena, ek_render_fill_part_t, (u64)nx * ny);
  u32 n = 0;
  for (u32 j = 0; j < ny; j++) {
    f32 ya = y0 + (f32)j * cy, yb = j + 1u == ny ? y0 + h : ya + cy;
    for (u32 i = 0; i < nx;) {
      u32 start = i;
      u8 kind = edge[j * nx + i];
      while (i < nx && edge[j * nx + i] == kind) i++;
      f32 xa = x0 + (f32)start * cx, xb = i == nx ? x0 + w : x0 + (f32)i * cx;
      // No curve near a run of plain cells: one point tells in or out for all of it.
      bool inside = !kind && ek_slug_coverage(words, 0, 0.5f * (xa + xb), 0.5f * (ya + yb), 1e6f, 1e6f, even_odd) >= 0.5f;
      if (kind || inside) parts[n++] = ek_fill_part(xf, xa, ya, xb, yb, !kind);
    }
  }
  *out = parts;
  return n;
}

// A fill through Slug: curves (in record units, which xf maps to draw units)
// built into frame memory, the style's paint over bounds.
static void ek_fill_curves(ek_t *e, const ek_curve_t *curves, u32 count, ek_rect_t bounds, const ek_affine_t *xf,
                           const ek_shape_style_t *s) {
  if (!count) return;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u32 *words;
  u32 n = ek_fill_build(scratch.arena, curves, count, bounds, &words);
  if (n) {
    f32 per_unit = EK_MAX(ek_affine_scale(xf), 1e-6f);
    ek_render_fill_part_t *parts;
    u32 part_count = ek_fill_cut(scratch.arena, curves, count, words, s->even_odd, bounds, ek_style_margin(e, s) / per_unit,
                                 xf, per_unit * ek_style_zoom(e), &parts);
    ek_render_paint_t paint;
    ek_render_fill_t fill = { .words = words, .count = n, .even_odd = s->even_odd };
    ek_color_t color = ek_style_color(s);
    if (ek_style_fill_paint(e, s, bounds, &paint, &fill.texture)) {
      fill.paint = &paint;
      if ((paint.flags & EK_RENDER_PAINT_KIND_MASK) != EK_RENDER_PAINT_TEXTURE) color = EK_WHITE; // the paint has the colours
    }
    ek_render_fill(e->render, parts, part_count, color, &fill);
  }
  ek_temp_end(scratch);
}

void ek_draw_polygon_pro(ek_t *e, const ek_vec2_t *points, u32 count, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render || !points || count < 3) return;
  const ek_shape_style_t *s = style;
  if (s->outline > 0.0f) {
    ek_render_stroke_t stroke = ek_style_stroke(e, s, s->outline, true, ek_points_bounds(points, count));
    ek_render_stroke(e->render, points, count, ek_style_color(s), &stroke);
    return;
  }
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_curve_t *curves = EK_PUSH_ARRAY(scratch.arena, ek_curve_t, count);
  for (u32 i = 0; i < count; i++) {
    ek_vec2_t a = points[i], b = points[(i + 1u) % count];
    curves[i] = (ek_curve_t){ a, { 0.5f * (a.x + b.x), 0.5f * (a.y + b.y) }, b, true };
  }
  ek_affine_t id = EK_AFFINE_IDENTITY;
  ek_fill_curves(e, curves, count, ek_points_bounds(points, count), &id, s);
  ek_temp_end(scratch);
}

void ek_draw_polygon(ek_t *e, const ek_vec2_t *points, u32 count, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_polygon_pro(e, points, count, &s);
}

void ek_draw_spline_pro(ek_t *e, ek_spline_t kind, const ek_vec2_t *points, u32 count, f32 thick, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render || !points) return;
  u32 segments = ek_spline_segments(kind, count);
  if (!segments) return;
  if (kind == EK_SPLINE_LINEAR) {
    ek_draw_lines_pro(e, points, count, thick, false, style);
    return;
  }
  // Each segment in pieces short enough to stay within about a quarter
  // pixel of the curve: the control polygon's length bounds its bend.
  u32 per = kind == EK_SPLINE_BEZIER_QUADRATIC ? 2u : (kind == EK_SPLINE_BEZIER_CUBIC ? 3u : 1u);
  u32 span = kind == EK_SPLINE_BEZIER_QUADRATIC ? 2u : 3u;
  f32 zoom = ek_style_zoom(e);
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u32 cap = segments * 64u + 1u;
  ek_vec2_t *flat = EK_PUSH_ARRAY(scratch.arena, ek_vec2_t, cap);
  u32 n = 0;
  for (u32 seg = 0; seg < segments; seg++) {
    const ek_vec2_t *q = points + seg * per;
    f32 len = 0.0f;
    for (u32 k = 0; k < span; k++) {
      f32 dx = q[k + 1].x - q[k].x, dy = q[k + 1].y - q[k].y;
      len += ek_sqrtf(dx * dx + dy * dy);
    }
    u32 pieces = (u32)EK_CLAMP(ek_ceilf(ek_sqrtf(len * zoom * 2.0f)), 2.0f, 64.0f);
    for (u32 k = seg ? 1u : 0u; k <= pieces; k++) flat[n++] = ek_spline_point(kind, points, seg, (f32)k / (f32)pieces);
  }
  ek_draw_lines_pro(e, flat, n, thick, false, style);
  ek_temp_end(scratch);
}

void ek_draw_spline(ek_t *e, ek_spline_t kind, const ek_vec2_t *points, u32 count, f32 thick, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_spline_pro(e, kind, points, count, thick, &s);
}

// ---------------------------------------------------------------------------
// Shapes (vector/ek_vector.h)

// Each contour of shape as a polyline in draw units (through xf), stroked
// with base (its CLOSED flag set per contour; joins from join when it is
// EK_JOIN_DEFAULT's choice to make).
static void ek_stroke_shape(ek_t *e, const ek_shape_t *shape, const ek_affine_t *xf, ek_color_t color,
                            const ek_render_stroke_t *base, ek_join_t join) {
  f32 tol = EK_SHAPE_FLAT_PX / EK_MAX(ek_affine_scale(xf) * ek_style_zoom(e), 1e-6f);
  u32 contours = ek_shape_contours(shape);
  for (u32 i = 0; i < contours; i++) {
    u32 n = ek_shape_flatten(shape, i, tol, NULL, 0);
    if (n < 2) continue;
    u32 first, count;
    bool closed;
    ek_shape_contour(shape, i, &first, &count, &closed);
    ek_temp_t scratch = ek_scratch_begin(NULL);
    ek_vec2_t *pts = EK_PUSH_ARRAY(scratch.arena, ek_vec2_t, n);
    ek_shape_flatten(shape, i, tol, pts, n);
    for (u32 k = 0; k < n; k++) pts[k] = ek_affine_apply(xf, pts[k]);
    ek_render_stroke_t st = *base;
    st.flags &= ~(u32)(EK_RENDER_CLOSED | EK_RENDER_JOIN_MASK);
    st.flags |= (closed ? EK_RENDER_CLOSED : 0u) | ek_style_join(join, closed);
    ek_render_stroke(e->render, pts, n, color, &st);
    ek_temp_end(scratch);
  }
}

// The transform a shape draws through: its origin at position, scaled, turned.
static ek_affine_t ek_shape_xform(ek_vec2_t position, f32 scale, const ek_shape_style_t *s) {
  ek_affine_t to_origin = { { 1.0f, 0.0f, -s->origin.x, 0.0f, 1.0f, -s->origin.y } };
  ek_affine_t place = ek_affine_make(position.x, position.y, s->rotation, scale, scale);
  return ek_affine_then(&to_origin, &place);
}

void ek_draw_shape_pro(ek_t *e, const ek_shape_t *shape, ek_vec2_t position, f32 scale, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  EK_ASSERT((!shape || !shape->overflow) && "the shape ran out of room: give ek_shape_make a larger capacity");
  if (!e->render || !shape || !shape->curve_count) return;
  const ek_shape_style_t *s = style;
  if (scale == 0.0f) scale = 1.0f;
  ek_affine_t xf = ek_shape_xform(position, scale, s);
  if (s->outline > 0.0f) {
    ek_rect_t b = shape->bounds;
    ek_vec2_t c0 = ek_affine_apply(&xf, (ek_vec2_t){ b.x, b.y }), c1 = ek_affine_apply(&xf, (ek_vec2_t){ b.x + b.width, b.y + b.height });
    ek_rect_t db = { EK_MIN(c0.x, c1.x), EK_MIN(c0.y, c1.y), ek_absf(c1.x - c0.x), ek_absf(c1.y - c0.y) };
    ek_render_stroke_t st = ek_style_stroke(e, s, s->outline, false, db);
    ek_stroke_shape(e, shape, &xf, ek_style_color(s), &st, s->join);
    return;
  }
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u32 cap = shape->curve_count + ek_shape_contours(shape);
  ek_curve_t *curves = EK_PUSH_ARRAY(scratch.arena, ek_curve_t, cap);
  u32 n = ek_shape_fill_curves(shape, curves, cap);
  ek_fill_curves(e, curves, n, shape->bounds, &xf, s);
  ek_temp_end(scratch);
}

void ek_draw_shape(ek_t *e, const ek_shape_t *shape, ek_vec2_t position, ek_color_t color) {
  ek_shape_style_t s;
  if (ek_style_plain(e, color, &s)) ek_draw_shape_pro(e, shape, position, 1.0f, &s);
}

void ek_draw_shape_morph(ek_t *e, const ek_shape_t *from, const ek_shape_t *to, f32 t, const ek_shape_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!from || !to) return;
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_morph_t m = ek_morph_make(temp.arena, from, to, EK_MORPH_SAMPLES);
  ek_shape_t out = ek_shape_make(temp.arena, EK_MAX(ek_morph_capacity(&m), 16u));
  ek_morph_shape(&m, ek_clampf(t, 0.0f, 1.0f), &out);
  if (style) ek_draw_shape_pro(e, &out, (ek_vec2_t){0}, 1.0f, style);
  else ek_draw_shape(e, &out, (ek_vec2_t){0}, EK_WHITE);
  ek_temp_end(temp);
}
