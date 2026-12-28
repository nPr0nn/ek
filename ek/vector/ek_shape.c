// Shapes (ek_vector.h): building contours of lines and quadratics, SVG path
// data, polylines for strokes, hit tests.

ek_shape_t ek_shape_make(ek_arena_t *arena, u32 capacity) {
  ek_shape_t s = {0};
  s.capacity = capacity;
  s.curves = capacity ? EK_PUSH_ARRAY(arena, ek_curve_t, capacity) : NULL;
  s.ends = capacity ? EK_PUSH_ARRAY(arena, u32, capacity) : NULL;
  s.tolerance = EK_SHAPE_TOLERANCE;
  return s;
}

void ek_shape_reset(ek_shape_t *s) {
  s->curve_count = 0;
  s->contour_count = 0;
  s->start = s->pen = (ek_vec2_t){0};
  s->overflow = false;
  s->bounds = (ek_rect_t){0};
}

static u32 ek_shape_open_first(const ek_shape_t *s) {
  return s->contour_count ? s->ends[s->contour_count - 1u] & ~EK_SHAPE_CLOSED : 0u;
}

static f32 ek_shape_tol(const ek_shape_t *s) {
  return s->tolerance > 0.0f ? s->tolerance : EK_SHAPE_TOLERANCE;
}

// Ends the open contour (if any), closed or not.
static void ek_shape_finish(ek_shape_t *s, bool closed) {
  if (s->curve_count > ek_shape_open_first(s)) s->ends[s->contour_count++] = s->curve_count | (closed ? EK_SHAPE_CLOSED : 0u);
}

static void ek_shape_bound(ek_shape_t *s, ek_vec2_t p) {
  ek_rect_t *b = &s->bounds;
  if (!s->curve_count) {
    *b = (ek_rect_t){ p.x, p.y, 0.0f, 0.0f };
    return;
  }
  f32 x0 = EK_MIN(b->x, p.x), y0 = EK_MIN(b->y, p.y);
  f32 x1 = EK_MAX(b->x + b->width, p.x), y1 = EK_MAX(b->y + b->height, p.y);
  *b = (ek_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

static void ek_shape_push(ek_shape_t *s, ek_vec2_t p1, ek_vec2_t p2, bool line) {
  ek_vec2_t p0 = s->pen;
  s->pen = p2;
  if (p0.x == p2.x && p0.y == p2.y && (line || (p1.x == p0.x && p1.y == p0.y))) return; // a point
  if (s->curve_count == s->capacity) {
    s->overflow = true;
    return;
  }
  if (s->curve_count == ek_shape_open_first(s)) s->start = p0; // a new contour starts at the pen
  if (line) p1 = (ek_vec2_t){ 0.5f * (p0.x + p2.x), 0.5f * (p0.y + p2.y) };
  ek_shape_bound(s, p0);
  s->curve_count++; // after the first bound, so it starts the box
  ek_shape_bound(s, p1);
  ek_shape_bound(s, p2);
  s->curves[s->curve_count - 1u] = (ek_curve_t){ p0, p1, p2, line };
}

void ek_shape_move(ek_shape_t *s, ek_vec2_t p) {
  ek_shape_finish(s, false);
  s->start = s->pen = p;
}

void ek_shape_line(ek_shape_t *s, ek_vec2_t p) {
  ek_shape_push(s, (ek_vec2_t){0}, p, true);
}

void ek_shape_quad(ek_shape_t *s, ek_vec2_t control, ek_vec2_t p) {
  ek_shape_push(s, control, p, false);
}

void ek_shape_cubic(ek_shape_t *s, ek_vec2_t c1, ek_vec2_t c2, ek_vec2_t p) {
  ek_curve_t q[64];
  u32 n = ek_cubic_quads(s->pen, c1, c2, p, ek_shape_tol(s), q);
  for (u32 i = 0; i < n; i++) ek_shape_push(s, q[i].p1, q[i].p2, false);
  s->pen = p; // exactly, whatever the pieces' rounding
}

void ek_shape_close(ek_shape_t *s) {
  if (s->curve_count > ek_shape_open_first(s) && (s->pen.x != s->start.x || s->pen.y != s->start.y)) {
    // A pen a hair from the start (an arc's rounding): the last curve ends there exactly.
    f32 eps = 1e-5f * (ek_absf(s->bounds.width) + ek_absf(s->bounds.height) + 1.0f);
    ek_curve_t *last = &s->curves[s->curve_count - 1u];
    if (ek_absf(s->pen.x - s->start.x) <= eps && ek_absf(s->pen.y - s->start.y) <= eps && last->p2.x == s->pen.x &&
        last->p2.y == s->pen.y) {
      last->p2 = s->start;
      if (last->line) last->p1 = (ek_vec2_t){ 0.5f * (last->p0.x + last->p2.x), 0.5f * (last->p0.y + last->p2.y) };
    } else {
      ek_shape_line(s, s->start);
    }
  }
  ek_shape_finish(s, true);
  s->pen = s->start;
}

// Arc pieces from angle a0 over span radians (the pen at its start) on an
// ellipse turned by (c, sn): quadratics whose controls are where the ends'
// tangents meet (an affine image of the circle's), each short enough to stay
// within tolerance (a quadratic's error on a unit circle is about
// 0.127 (half its angle)^4).
static void ek_shape_arc_pieces(ek_shape_t *s, ek_vec2_t center, f32 rx, f32 ry, f32 c, f32 sn, f32 a0, f32 span) {
  f32 r = EK_MAX(EK_MAX(rx, ry), 1e-6f);
  f32 half = ek_sqrtf(ek_sqrtf(ek_shape_tol(s) / (0.127f * r)));
  half = EK_CLAMP(half, EK_PI / 128.0f, EK_PI / 8.0f);
  u32 n = (u32)EK_CLAMP(ek_ceilf(ek_absf(span) / (2.0f * half)), 1.0f, 256.0f);
  f32 step = span / (f32)n, k = 1.0f / ek_cosf(0.5f * step);
  for (u32 i = 0; i < n; i++) {
    f32 a = a0 + step * (f32)(i + 1u), m = a - 0.5f * step;
    f32 ex = rx * ek_cosf(a), ey = ry * ek_sinf(a), mx = rx * ek_cosf(m) * k, my = ry * ek_sinf(m) * k;
    ek_vec2_t p = { center.x + c * ex - sn * ey, center.y + sn * ex + c * ey };
    ek_vec2_t q = { center.x + c * mx - sn * my, center.y + sn * mx + c * my };
    ek_shape_push(s, q, p, false);
  }
}

void ek_shape_arc(ek_shape_t *s, ek_vec2_t center, ek_vec2_t radii, f32 start, f32 end) {
  f32 a0 = start * (EK_PI / 180.0f), span = (end - start) * (EK_PI / 180.0f);
  span = EK_CLAMP(span, -2.0f * EK_PI, 2.0f * EK_PI);
  f32 rx = ek_absf(radii.x), ry = ek_absf(radii.y);
  ek_vec2_t first = { center.x + rx * ek_cosf(a0), center.y + ry * ek_sinf(a0) };
  if (s->curve_count > ek_shape_open_first(s)) ek_shape_line(s, first);
  else ek_shape_move(s, first);
  ek_shape_arc_pieces(s, center, rx, ry, 1.0f, 0.0f, a0, span);
}

// SVG 1.1, appendix F.6.5: endpoints to centre.
void ek_shape_arc_to(ek_shape_t *s, ek_vec2_t radii, f32 rotation, bool large, bool sweep, ek_vec2_t p) {
  ek_vec2_t p0 = s->pen;
  f32 rx = ek_absf(radii.x), ry = ek_absf(radii.y);
  if (rx == 0.0f || ry == 0.0f || (p0.x == p.x && p0.y == p.y)) {
    ek_shape_line(s, p);
    return;
  }
  f32 phi = rotation * (EK_PI / 180.0f), c = ek_cosf(phi), sn = ek_sinf(phi);
  f32 dx = 0.5f * (p0.x - p.x), dy = 0.5f * (p0.y - p.y);
  f32 x1 = c * dx + sn * dy, y1 = -sn * dx + c * dy;
  f32 lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
  if (lambda > 1.0f) { // radii too small: scale them up until the arc fits
    f32 k = ek_sqrtf(lambda);
    rx *= k;
    ry *= k;
  }
  f32 num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
  f32 den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
  f32 coef = den > 0.0f ? ek_sqrtf(EK_MAX(num / den, 0.0f)) : 0.0f;
  if (large == sweep) coef = -coef;
  f32 cx1 = coef * rx * y1 / ry, cy1 = -coef * ry * x1 / rx;
  ek_vec2_t center = { c * cx1 - sn * cy1 + 0.5f * (p0.x + p.x), sn * cx1 + c * cy1 + 0.5f * (p0.y + p.y) };
  f32 ux = (x1 - cx1) / rx, uy = (y1 - cy1) / ry, vx = (-x1 - cx1) / rx, vy = (-y1 - cy1) / ry;
  f32 a0 = ek_atan2f(uy, ux);
  f32 span = ek_atan2f(vy, vx) - a0;
  if (sweep && span < 0.0f) span += 2.0f * EK_PI;
  if (!sweep && span > 0.0f) span -= 2.0f * EK_PI;
  ek_shape_arc_pieces(s, center, rx, ry, c, sn, a0, span);
  s->pen = p;
}

void ek_shape_rect(ek_shape_t *s, ek_rect_t r, f32 radius) {
  f32 x0 = EK_MIN(r.x, r.x + r.width), y0 = EK_MIN(r.y, r.y + r.height);
  f32 w = ek_absf(r.width), h = ek_absf(r.height);
  f32 rad = EK_CLAMP(radius, 0.0f, 0.5f * EK_MIN(w, h));
  ek_shape_finish(s, false);
  if (rad <= 0.0f) {
    ek_vec2_t p[4] = { { x0, y0 }, { x0 + w, y0 }, { x0 + w, y0 + h }, { x0, y0 + h } };
    ek_shape_polygon(s, p, 4, true);
    return;
  }
  ek_shape_move(s, (ek_vec2_t){ x0 + rad, y0 });
  ek_shape_arc(s, (ek_vec2_t){ x0 + w - rad, y0 + rad }, (ek_vec2_t){ rad, rad }, -90.0f, 0.0f);
  ek_shape_arc(s, (ek_vec2_t){ x0 + w - rad, y0 + h - rad }, (ek_vec2_t){ rad, rad }, 0.0f, 90.0f);
  ek_shape_arc(s, (ek_vec2_t){ x0 + rad, y0 + h - rad }, (ek_vec2_t){ rad, rad }, 90.0f, 180.0f);
  ek_shape_arc(s, (ek_vec2_t){ x0 + rad, y0 + rad }, (ek_vec2_t){ rad, rad }, 180.0f, 270.0f);
  ek_shape_close(s);
}

void ek_shape_ellipse(ek_shape_t *s, ek_vec2_t center, ek_vec2_t radii) {
  ek_shape_finish(s, false);
  ek_shape_arc(s, center, radii, 0.0f, 360.0f);
  ek_shape_close(s);
}

void ek_shape_circle(ek_shape_t *s, ek_vec2_t center, f32 radius) {
  ek_shape_ellipse(s, center, (ek_vec2_t){ radius, radius });
}

void ek_shape_polygon(ek_shape_t *s, const ek_vec2_t *points, u32 count, bool closed) {
  if (!points || !count) return;
  ek_shape_move(s, points[0]);
  for (u32 i = 1; i < count; i++) ek_shape_line(s, points[i]);
  if (closed) ek_shape_close(s);
  else ek_shape_finish(s, false);
}

void ek_shape_transform(ek_shape_t *s, const ek_affine_t *m) {
  u32 n = s->curve_count;
  s->curve_count = 0; // bounds start over
  for (u32 i = 0; i < n; i++) {
    ek_curve_t *c = &s->curves[i];
    c->p0 = ek_affine_apply(m, c->p0);
    c->p1 = ek_affine_apply(m, c->p1);
    c->p2 = ek_affine_apply(m, c->p2);
    ek_shape_bound(s, c->p0);
    s->curve_count = i + 1u;
    ek_shape_bound(s, c->p1);
    ek_shape_bound(s, c->p2);
  }
  s->start = ek_affine_apply(m, s->start);
  s->pen = ek_affine_apply(m, s->pen);
}

u32 ek_shape_contours(const ek_shape_t *s) {
  return s->contour_count + (s->curve_count > ek_shape_open_first(s) ? 1u : 0u);
}

void ek_shape_contour(const ek_shape_t *s, u32 i, u32 *first, u32 *count, bool *closed) {
  u32 a = i ? s->ends[i - 1u] & ~EK_SHAPE_CLOSED : 0u;
  u32 b = i < s->contour_count ? s->ends[i] & ~EK_SHAPE_CLOSED : s->curve_count;
  *first = a;
  *count = b - a;
  *closed = i < s->contour_count && (s->ends[i] & EK_SHAPE_CLOSED);
}

// Pieces a quadratic needs to stay within tol of its chords: its deviation
// over a parameter step h is |p0 - 2 p1 + p2| h^2 / 4.
static u32 ek_curve_pieces(const ek_curve_t *c, f32 tol) {
  if (c->line) return 1;
  f32 dx = c->p0.x - 2.0f * c->p1.x + c->p2.x, dy = c->p0.y - 2.0f * c->p1.y + c->p2.y;
  f32 d = ek_sqrtf(dx * dx + dy * dy);
  return (u32)EK_CLAMP(ek_ceilf(ek_sqrtf(d / (4.0f * EK_MAX(tol, 1e-6f)))), 1.0f, 128.0f);
}

u32 ek_shape_flatten(const ek_shape_t *s, u32 contour, f32 tolerance, ek_vec2_t *out, u32 cap) {
  u32 first, count;
  bool closed;
  ek_shape_contour(s, contour, &first, &count, &closed);
  if (!count) return 0;
  u32 n = 0;
  if (out && n < cap) out[n] = s->curves[first].p0;
  n++;
  for (u32 i = first; i < first + count; i++) {
    const ek_curve_t *c = &s->curves[i];
    u32 pieces = ek_curve_pieces(c, tolerance);
    // A closed contour's last point is its first: left out.
    bool last = closed && i + 1u == first + count;
    for (u32 k = 1; k <= pieces; k++) {
      if (last && k == pieces) break;
      if (out && n < cap) out[n] = k == pieces ? c->p2 : ek_bezier_quadratic(c->p0, c->p1, c->p2, (f32)k / (f32)pieces);
      n++;
    }
  }
  return n;
}

u32 ek_shape_fill_curves(const ek_shape_t *s, ek_curve_t *out, u32 cap) {
  u32 n = 0, contours = ek_shape_contours(s);
  for (u32 i = 0; i < contours; i++) {
    u32 first, count;
    bool closed;
    ek_shape_contour(s, i, &first, &count, &closed);
    if (!count) continue;
    for (u32 k = 0; k < count && n < cap; k++) out[n++] = s->curves[first + k];
    ek_vec2_t a = s->curves[first + count - 1u].p2, b = s->curves[first].p0;
    if ((a.x != b.x || a.y != b.y) && n < cap) {
      out[n++] = (ek_curve_t){ a, { 0.5f * (a.x + b.x), 0.5f * (a.y + b.y) }, b, true };
    }
  }
  return n;
}

// The winding of a line about p (a ray along +x), half-open in y so shared
// ends count once.
static s32 ek_shape_winding_line(ek_vec2_t a, ek_vec2_t b, ek_vec2_t p) {
  if ((a.y <= p.y) == (b.y <= p.y)) return 0;
  f32 x = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
  if (x <= p.x) return 0;
  return b.y > a.y ? 1 : -1;
}

bool ek_shape_contains(const ek_shape_t *s, ek_vec2_t p, bool even_odd) {
  if (!s->curve_count || p.x < s->bounds.x || p.y < s->bounds.y || p.x > s->bounds.x + s->bounds.width ||
      p.y > s->bounds.y + s->bounds.height) {
    return false;
  }
  s32 w = 0;
  u32 contours = ek_shape_contours(s);
  for (u32 i = 0; i < contours; i++) {
    u32 first, count;
    bool closed;
    ek_shape_contour(s, i, &first, &count, &closed);
    if (!count) continue;
    for (u32 k = first; k < first + count; k++) {
      const ek_curve_t *c = &s->curves[k];
      u32 pieces = ek_curve_pieces(c, ek_shape_tol(s));
      ek_vec2_t a = c->p0;
      for (u32 j = 1; j <= pieces; j++) {
        ek_vec2_t b = j == pieces ? c->p2 : ek_bezier_quadratic(c->p0, c->p1, c->p2, (f32)j / (f32)pieces);
        w += ek_shape_winding_line(a, b, p);
        a = b;
      }
    }
    w += ek_shape_winding_line(s->curves[first + count - 1u].p2, s->curves[first].p0, p); // the fill's closing line
  }
  return even_odd ? (w & 1) != 0 : w != 0;
}

// ---------------------------------------------------------------------------
// SVG path data (SVG 1.1, 8.3): commands with implicit repeats, numbers
// separated by spaces, commas or nothing ("1-2", "1.5.5"), arc flags as
// single digits.

typedef struct {
  const c8 *at, *end;
} ek_svg_lex_t;
static ek_svg_lex_t ek_svg_lex(sp_str_t s) {
  if (!s.len) s.data = ""; // the empty string may have no pointer, and C11 doesn't add even 0 to a null one
  return (ek_svg_lex_t){ s.data, s.data + s.len };
}

static void ek_svg_lex_space(ek_svg_lex_t *l) {
  while (l->at < l->end && (*l->at == ' ' || *l->at == '\t' || *l->at == '\n' || *l->at == '\r' || *l->at == ',')) l->at++;
}

// A number (SVG's grammar, which C's strtod also takes); false and nothing
// read when there isn't one.
static bool ek_svg_lex_number(ek_svg_lex_t *l, f32 *out) {
  ek_svg_lex_space(l);
  const c8 *p = l->at;
  f64 sign = 1.0, v = 0.0;
  if (p < l->end && (*p == '+' || *p == '-')) {
    if (*p == '-') sign = -1.0;
    p++;
  }
  bool digits = false;
  while (p < l->end && *p >= '0' && *p <= '9') {
    v = v * 10.0 + (f64)(*p++ - '0');
    digits = true;
  }
  if (p < l->end && *p == '.') {
    p++;
    f64 scale = 0.1;
    while (p < l->end && *p >= '0' && *p <= '9') {
      v += (f64)(*p++ - '0') * scale;
      scale *= 0.1;
      digits = true;
    }
  }
  if (!digits) return false;
  if (p < l->end && (*p == 'e' || *p == 'E') && p + 1 < l->end &&
      ((p[1] >= '0' && p[1] <= '9') || ((p[1] == '-' || p[1] == '+') && p + 2 < l->end && p[2] >= '0' && p[2] <= '9'))) {
    p++;
    s32 es = 1, e = 0;
    if (*p == '-' || *p == '+') es = *p++ == '-' ? -1 : 1;
    for (; p < l->end && *p >= '0' && *p <= '9'; p++) e = EK_MIN(e * 10 + (*p - '0'), 400);
    for (s32 i = 0; i < e; i++) v = es > 0 ? v * 10.0 : v / 10.0;
  }
  l->at = p;
  *out = (f32)(sign * v);
  return true;
}

static bool ek_svg_lex_flag(ek_svg_lex_t *l, bool *out) {
  ek_svg_lex_space(l);
  if (l->at < l->end && (*l->at == '0' || *l->at == '1')) {
    *out = *l->at++ == '1';
    return true;
  }
  return false;
}

static bool ek_svg_lex_numbers(ek_svg_lex_t *l, f32 *out, u32 n) {
  for (u32 i = 0; i < n; i++) {
    if (!ek_svg_lex_number(l, &out[i])) return false;
  }
  return true;
}

bool ek_shape_svg_path(ek_shape_t *s, sp_str_t d) {
  ek_svg_lex_t l = ek_svg_lex(d);
  c8 cmd = 0;
  ek_vec2_t ctrl = s->pen; // the last curve's control point, for S and T
  c8 last = 0;
  for (;;) {
    ek_svg_lex_space(&l);
    if (l.at >= l.end) return true;
    c8 ch = *l.at;
    bool is_cmd = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
    if (is_cmd) {
      cmd = ch;
      l.at++;
    } else if (!cmd) {
      return false; // numbers before any command
    }
    bool rel = cmd >= 'a';
    c8 up = rel ? (c8)(cmd - 32) : cmd;
    ek_vec2_t o = rel ? s->pen : (ek_vec2_t){0};
    f32 v[7];
    switch (up) {
      case 'Z':
        ek_shape_close(s);
        ctrl = s->pen;
        last = 'Z';
        if (!is_cmd) return false; // Z takes no numbers
        cmd = 0;
        continue;
      case 'M':
        if (!ek_svg_lex_numbers(&l, v, 2)) return false;
        ek_shape_move(s, (ek_vec2_t){ o.x + v[0], o.y + v[1] });
        cmd = rel ? 'l' : 'L'; // more pairs are lines
        break;
      case 'L':
        if (!ek_svg_lex_numbers(&l, v, 2)) return false;
        ek_shape_line(s, (ek_vec2_t){ o.x + v[0], o.y + v[1] });
        break;
      case 'H':
        if (!ek_svg_lex_numbers(&l, v, 1)) return false;
        ek_shape_line(s, (ek_vec2_t){ o.x + v[0], s->pen.y });
        break;
      case 'V':
        if (!ek_svg_lex_numbers(&l, v, 1)) return false;
        ek_shape_line(s, (ek_vec2_t){ s->pen.x, o.y + v[0] });
        break;
      case 'C': {
        if (!ek_svg_lex_numbers(&l, v, 6)) return false;
        ek_vec2_t c1 = { o.x + v[0], o.y + v[1] }, c2 = { o.x + v[2], o.y + v[3] };
        ek_shape_cubic(s, c1, c2, (ek_vec2_t){ o.x + v[4], o.y + v[5] });
        ctrl = c2;
        last = 'C';
        continue;
      }
      case 'S': {
        if (!ek_svg_lex_numbers(&l, v, 4)) return false;
        ek_vec2_t c1 = last == 'C' ? (ek_vec2_t){ 2.0f * s->pen.x - ctrl.x, 2.0f * s->pen.y - ctrl.y } : s->pen;
        ek_vec2_t c2 = { o.x + v[0], o.y + v[1] };
        ek_shape_cubic(s, c1, c2, (ek_vec2_t){ o.x + v[2], o.y + v[3] });
        ctrl = c2;
        last = 'C';
        continue;
      }
      case 'Q': {
        if (!ek_svg_lex_numbers(&l, v, 4)) return false;
        ek_vec2_t c = { o.x + v[0], o.y + v[1] };
        ek_shape_quad(s, c, (ek_vec2_t){ o.x + v[2], o.y + v[3] });
        ctrl = c;
        last = 'Q';
        continue;
      }
      case 'T': {
        if (!ek_svg_lex_numbers(&l, v, 2)) return false;
        ek_vec2_t c = last == 'Q' ? (ek_vec2_t){ 2.0f * s->pen.x - ctrl.x, 2.0f * s->pen.y - ctrl.y } : s->pen;
        ek_shape_quad(s, c, (ek_vec2_t){ o.x + v[0], o.y + v[1] });
        ctrl = c;
        last = 'Q';
        continue;
      }
      case 'A': {
        bool large, sweep;
        if (!ek_svg_lex_numbers(&l, v, 3) || !ek_svg_lex_flag(&l, &large) || !ek_svg_lex_flag(&l, &sweep) ||
            !ek_svg_lex_numbers(&l, v + 3, 2)) {
          return false;
        }
        ek_shape_arc_to(s, (ek_vec2_t){ v[0], v[1] }, v[2], large, sweep, (ek_vec2_t){ o.x + v[3], o.y + v[4] });
        break;
      }
      default:
        return false;
    }
    ctrl = s->pen;
    last = up;
  }
}
