// Charts for the UI (ek_ui.h): line and area, grouped bars, a sparkline, a
// donut, a progress ring and a spinner. Each is a box whose draw callback
// paints a copy of the data kept in the UI's frame arena (draws run at
// ek_draw_end, on any lane), with shapes; the box takes the mouse, so hovering
// marks the nearest point and a tooltip box shows its values. Host side (it
// draws with ek.h). Unity fragment after ek_ui_files.c.

#define EK_UI_CHART_TICKS 8u

// The dataviz palette: distinct in hue and lightness, on dark and light.
ek_color_t ek_ui_chart_color(u32 index) {
  const ek_color_t palette[8] = {
    EK_COLOR(0x3b, 0x82, 0xf6, 255), EK_COLOR(0xf9, 0x73, 0x16, 255), EK_COLOR(0x10, 0xb9, 0x81, 255),
    EK_COLOR(0x8b, 0x5c, 0xf6, 255), EK_COLOR(0xec, 0x48, 0x99, 255), EK_COLOR(0xea, 0xb3, 0x08, 255),
    EK_COLOR(0x06, 0xb6, 0xd4, 255), EK_COLOR(0x84, 0xcc, 0x16, 255),
  };
  return palette[index % 8u];
}

typedef struct {
  u32 series, count;
  f32 *values;          // series * count
  ek_color_t *colors;
  sp_str_t *labels;     // count, or NULL
  f32 lo, hi, step;     // the y axis
  u32 ticks;
  sp_str_t tick_text[EK_UI_CHART_TICKS + 1u];
  f32 gutter;           // pixels left of the plot (the y labels)
  bool bars, area, smooth;
  s32 hover;            // the point (or group) under the mouse; -1 none
  f32 alpha_area;
} ek_ui_chart_data_t;

// A round step for about four ticks over [lo, hi]: 1, 2, 2.5 or 5 times a power of ten.
static f32 ek_ui_nice_step(f32 range) {
  if (range <= 0.0f) return 1.0f;
  f32 raw = range / 4.0f, mag = 1.0f;
  while (mag * 10.0f <= raw) mag *= 10.0f;
  while (mag > raw) mag *= 0.1f;
  f32 f = raw / mag;
  f32 nice = f <= 1.0f ? 1.0f : f <= 2.0f ? 2.0f : f <= 2.5f ? 2.5f : f <= 5.0f ? 5.0f : 10.0f;
  return nice * mag;
}

// "$40k", "2.5", "600": thousands and millions shortened when the step allows.
static sp_str_t ek_ui_tick_text(ek_arena_t *arena, f32 v, f32 step, const char *prefix, const char *suffix) {
  c8 buf[48];
  const char *unit = "";
  f64 x = (f64)v;
  if (v == 0.0f) step = 1.0f; // "$0", not "$0k"
  if (ek_absf(step) >= 1000000.0f) x /= 1000000.0, unit = "M";
  else if (ek_absf(step) >= 1000.0f) x /= 1000.0, unit = "k";
  f64 r = (f64)(s64)(x < 0 ? x - 0.5 : x + 0.5);
  bool whole = ek_absf((f32)(x - r)) < 0.001f;
  sp_str_r s = whole ? sp_fmt_buf(buf, sizeof(buf), "{}{}{}{}", sp_fmt_cstr(prefix ? prefix : ""), sp_fmt_int((s64)r),
                                  sp_fmt_cstr(unit), sp_fmt_cstr(suffix ? suffix : ""))
                     : sp_fmt_buf(buf, sizeof(buf), "{}{}{}{}", sp_fmt_cstr(prefix ? prefix : ""), sp_fmt_float(x),
                                  sp_fmt_cstr(unit), sp_fmt_cstr(suffix ? suffix : ""));
  if (s.err) return (sp_str_t){0};
  // Floats print long: keep one decimal.
  sp_str_t t = s.value;
  for (u32 i = 0; i < t.len; i++) {
    if (t.data[i] == '.') {
      u32 end = EK_MIN(t.len, i + 2u), rest = i + 1u;
      while (rest < t.len && t.data[rest] >= '0' && t.data[rest] <= '9') rest++;
      // ".5k": the digits kept, then what followed them (unit, suffix).
      u32 n = end;
      for (u32 j = rest; j < t.len; j++) buf[n++] = t.data[j];
      t.len = n;
      break;
    }
  }
  return (sp_str_t){ ek_arena_cstr(arena, t), t.len };
}

// A value in a tooltip: whole with thousands separators from 100 up ("$1,692"), else one decimal.
static sp_str_t ek_ui_value_text(ek_arena_t *arena, f32 v, const char *prefix, const char *suffix) {
  if (ek_absf(v) < 100.0f) return ek_ui_tick_text(arena, v, 1.0f, prefix, suffix);
  s64 n = (s64)(v < 0.0f ? v - 0.5f : v + 0.5f);
  u64 m = (u64)(n < 0 ? -n : n);
  c8 digits[32], out[64];
  u32 nd = 0, len = 0;
  do {
    digits[nd++] = (c8)('0' + m % 10u);
    m /= 10u;
  } while (m && nd < sizeof(digits));
  if (n < 0) out[len++] = '-';
  for (const char *p = prefix ? prefix : ""; *p && len < 16u; p++) out[len++] = *p;
  for (u32 i = nd; i-- > 0;) {
    out[len++] = digits[i];
    if (i && i % 3u == 0) out[len++] = ',';
  }
  for (const char *p = suffix ? suffix : ""; *p && len < sizeof(out) - 1u; p++) out[len++] = *p;
  return (sp_str_t){ ek_arena_cstr(arena, (sp_str_t){ out, len }), len };
}

typedef struct {
  ek_rect_t plot;     // pixels
  f32 bottom;         // the x labels' line
} ek_ui_chart_frame_t;

static ek_ui_chart_frame_t ek_ui_chart_frame(const ek_ui_chart_data_t *d, ek_rect_t r, f32 scale, f32 line_h) {
  f32 top = line_h * 0.5f, bottom = d->labels ? line_h + 6.0f * scale : line_h * 0.5f;
  ek_rect_t plot = { r.x + d->gutter, r.y + top, r.width - d->gutter - 6.0f * scale, r.height - top - bottom };
  return (ek_ui_chart_frame_t){ plot, r.y + r.height - line_h };
}

static f32 ek_ui_chart_x(const ek_ui_chart_data_t *d, ek_rect_t plot, u32 i) {
  if (d->bars) return plot.x + plot.width * ((f32)i + 0.5f) / (f32)EK_MAX(d->count, 1u);
  return d->count > 1 ? plot.x + plot.width * (f32)i / (f32)(d->count - 1u) : plot.x + plot.width * 0.5f;
}

static f32 ek_ui_chart_y(const ek_ui_chart_data_t *d, ek_rect_t plot, f32 v) {
  f32 t = d->hi > d->lo ? (v - d->lo) / (d->hi - d->lo) : 0.0f;
  return plot.y + plot.height * (1.0f - t);
}

// Monotone cubic (Fritsch and Carlson) through the points: smooth, and never
// above or below its neighbours (no false peaks), flattened to pts.
static u32 ek_ui_chart_smooth(const ek_vec2_t *p, u32 n, ek_vec2_t *out, u32 per) {
  if (n < 3) {
    for (u32 i = 0; i < n; i++) out[i] = p[i];
    return n;
  }
  f32 m[256], dl[256];
  n = EK_MIN(n, 256u);
  for (u32 i = 0; i + 1u < n; i++) {
    f32 dx = p[i + 1u].x - p[i].x;
    dl[i] = dx != 0.0f ? (p[i + 1u].y - p[i].y) / dx : 0.0f;
  }
  m[0] = dl[0];
  m[n - 1u] = dl[n - 2u];
  for (u32 i = 1; i + 1u < n; i++) m[i] = dl[i - 1u] * dl[i] <= 0.0f ? 0.0f : (dl[i - 1u] + dl[i]) * 0.5f;
  for (u32 i = 0; i + 1u < n; i++) {
    if (dl[i] == 0.0f) {
      m[i] = m[i + 1u] = 0.0f;
      continue;
    }
    f32 a = m[i] / dl[i], b = m[i + 1u] / dl[i], h = a * a + b * b;
    if (h > 9.0f) {
      f32 k = 3.0f / ek_sqrtf(h);
      m[i] = k * a * dl[i];
      m[i + 1u] = k * b * dl[i];
    }
  }
  u32 c = 0;
  for (u32 i = 0; i + 1u < n; i++) {
    f32 dx = p[i + 1u].x - p[i].x;
    for (u32 s = 0; s < per; s++) {
      f32 t = (f32)s / (f32)per, t2 = t * t, t3 = t2 * t;
      f32 h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
      out[c++] = (ek_vec2_t){ p[i].x + dx * t, h00 * p[i].y + h10 * dx * m[i] + h01 * p[i + 1u].y + h11 * dx * m[i + 1u] };
    }
  }
  out[c++] = p[n - 1u];
  return c;
}

static void ek_ui_chart_text(ek_t *e, sp_str_t text, ek_vec2_t at, f32 align_x, const ek_text_style_t *st) {
  if (!text.len) return;
  ek_vec2_t sz = ek_measure_text(e, text, st);
  ek_draw_text_pro(e, text, (ek_vec2_t){ ek_floorf(at.x - sz.x * align_x + 0.5f), ek_floorf(at.y - sz.y * 0.5f + 0.5f) }, st);
}

static void ek_ui_chart_draw(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  const ek_ui_chart_data_t *d = user;
  const ek_ui_theme_t *t = it->theme;
  f32 a = it->alpha, sc = it->scale;
  ek_text_style_t st = { .font = t->font, .size = t->font_size * 0.88f * sc, .color = ek_ui_alpha(t->text_weak, a) };
  f32 lh = st.size * 1.3f;
  ek_ui_chart_frame_t f = ek_ui_chart_frame(d, it->rect, sc, lh);
  ek_rect_t pl = f.plot;
  if (pl.width <= 1.0f || pl.height <= 1.0f || !d->count) return;
  // Grid and the y axis's numbers.
  for (u32 k = 0; k <= d->ticks; k++) {
    f32 v = d->lo + d->step * (f32)k, y = ek_floorf(ek_ui_chart_y(d, pl, v)) + 0.5f;
    ek_draw_line(e, (ek_vec2_t){ pl.x, y }, (ek_vec2_t){ pl.x + pl.width, y }, sc, ek_ui_alpha(t->border, a * (k ? 0.55f : 1.0f)));
    ek_ui_chart_text(e, d->tick_text[k], (ek_vec2_t){ pl.x - 8.0f * sc, y }, 1.0f, &st);
  }
  // The x labels: as many as fit.
  if (d->labels) {
    f32 widest = 1.0f;
    for (u32 i = 0; i < d->count; i++) widest = EK_MAX(widest, ek_measure_text(e, d->labels[i], &st).x);
    f32 each = pl.width / (f32)EK_MAX(d->count, 1u);
    u32 every = (u32)((widest + 10.0f * sc) / EK_MAX(each, 1.0f)) + 1u;
    for (u32 i = 0; i < d->count; i += every) {
      ek_ui_chart_text(e, d->labels[i], (ek_vec2_t){ ek_ui_chart_x(d, pl, i), f.bottom + lh * 0.5f }, 0.5f, &st);
    }
  }
  if (d->bars) {
    f32 slot = pl.width / (f32)d->count, group = slot * 0.62f, gap = EK_MAX(2.0f * sc, group * 0.06f);
    f32 bw = (group - gap * (f32)(d->series - 1u)) / (f32)d->series;
    if (d->hover >= 0) {
      ek_draw_rect_pro(e, (ek_rect_t){ pl.x + slot * (f32)d->hover, pl.y, slot, pl.height },
                       &(ek_shape_style_t){ .color = ek_ui_alpha(t->hover, 0.04f * a), .radius = 4.0f * sc });
    }
    f32 zero = ek_ui_chart_y(d, pl, EK_CLAMP(0.0f, d->lo, d->hi));
    for (u32 i = 0; i < d->count; i++) {
      f32 x0 = ek_ui_chart_x(d, pl, i) - group * 0.5f;
      for (u32 sidx = 0; sidx < d->series; sidx++) {
        f32 y = ek_ui_chart_y(d, pl, d->values[sidx * d->count + i]);
        f32 top = EK_MIN(y, zero), h = ek_absf(zero - y);
        if (h < 0.5f) continue;
        f32 rad = EK_MIN(3.0f * sc, bw * 0.4f);
        ek_draw_rect_pro(e, (ek_rect_t){ x0 + (bw + gap) * (f32)sidx, top, bw, h },
                         &(ek_shape_style_t){ .color = ek_ui_alpha(d->colors[sidx], a), .radii = { rad, rad, 0, 0 } });
      }
    }
    return;
  }
  // The first series' area, then the lines over it, then the hover's guide and dots.
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_vec2_t *pts = EK_PUSH_ARRAY(scratch.arena, ek_vec2_t, d->count + 2u);
  ek_vec2_t *flat = EK_PUSH_ARRAY(scratch.arena, ek_vec2_t, d->count * 12u + 4u);
  for (u32 pass = 0; pass < 2; pass++) {
    for (u32 sidx = d->series; sidx-- > 0;) {
      if (pass == 0 && (!d->area || sidx != 0)) continue;
      for (u32 i = 0; i < d->count; i++) pts[i] = (ek_vec2_t){ ek_ui_chart_x(d, pl, i), ek_ui_chart_y(d, pl, d->values[sidx * d->count + i]) };
      u32 n = d->smooth ? ek_ui_chart_smooth(pts, EK_MIN(d->count, 256u), flat, 10u) : d->count;
      ek_vec2_t *line = d->smooth ? flat : pts;
      if (n < 2) continue;
      if (pass == 0) {
        line[n] = (ek_vec2_t){ line[n - 1u].x, pl.y + pl.height };
        line[n + 1u] = (ek_vec2_t){ line[0].x, pl.y + pl.height };
        ek_draw_polygon_pro(e, line, n + 2u, &(ek_shape_style_t){
          .gradient = EK_GRADIENT_LINEAR, .angle = 90.0f, .color = ek_ui_alpha(d->colors[0], 0.2f * a),
          .color2 = ek_ui_alpha(d->colors[0], 0.0f) });
      } else {
        ek_draw_lines_pro(e, line, n, 2.0f * sc, false,
                          &(ek_shape_style_t){ .color = ek_ui_alpha(d->colors[sidx], a), .join = EK_JOIN_ROUND, .cap = EK_CAP_ROUND });
      }
    }
  }
  if (d->hover >= 0) {
    f32 x = ek_floorf(ek_ui_chart_x(d, pl, (u32)d->hover)) + 0.5f;
    ek_draw_line(e, (ek_vec2_t){ x, pl.y }, (ek_vec2_t){ x, pl.y + pl.height }, sc, ek_ui_alpha(t->text_weak, 0.5f * a));
    for (u32 sidx = 0; sidx < d->series; sidx++) {
      ek_vec2_t c = { x, ek_ui_chart_y(d, pl, d->values[sidx * d->count + (u32)d->hover]) };
      ek_draw_circle(e, c, 5.0f * sc, ek_ui_alpha(t->background, a));
      ek_draw_circle(e, c, 3.5f * sc, ek_ui_alpha(d->colors[sidx], a));
    }
  }
  ek_temp_end(scratch);
}

// The legend: a dot and a name per series.
static void ek_ui_chart_legend(ek_ui_t *ui, const ek_ui_series_t *series, u32 n, const ek_color_t *colors) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 16, .align_y = EK_UI_ALIGN_CENTER });
  for (u32 s = 0; s < n; s++) {
    if (!series[s].name) continue;
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 6, .align_y = EK_UI_ALIGN_CENTER });
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(9), .height = EK_UI_FIXED(9), .radius = 2, .background = colors[s] });
    ek_ui_box_end(ui);
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(series[s].name), &(ek_ui_text_style_t){ .color = t->text_weak },
                   &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
}

static void ek_ui_chart_impl(ek_ui_t *ui, sp_str_t key, const ek_ui_series_t *series, u32 n, const ek_ui_chart_t *opts, bool bars) {
  ek_ui_chart_t o = opts ? *opts : (ek_ui_chart_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_chart_data_t *d = EK_PUSH(ui->frame, ek_ui_chart_data_t);
  d->series = n;
  d->count = o.count;
  d->bars = bars;
  d->area = o.area;
  d->smooth = o.smooth;
  d->hover = -1;
  d->values = EK_PUSH_ARRAY(ui->frame, f32, (u64)n * o.count + 1u);
  d->colors = EK_PUSH_ARRAY(ui->frame, ek_color_t, n + 1u);
  f32 lo = 0.0f, hi = 0.0f;
  for (u32 s = 0; s < n; s++) {
    d->colors[s] = ek_ui_color_set(series[s].color) ? series[s].color : ek_ui_chart_color(s);
    for (u32 i = 0; i < o.count; i++) {
      f32 v = series[s].values ? series[s].values[i] : 0.0f;
      d->values[s * o.count + i] = v;
      lo = EK_MIN(lo, v);
      hi = EK_MAX(hi, v);
    }
  }
  if (o.y_min != 0.0f || o.y_max != 0.0f) {
    lo = o.y_min;
    hi = o.y_max;
  }
  d->step = ek_ui_nice_step(hi - lo);
  d->lo = ek_floorf(lo / d->step) * d->step;
  d->hi = ek_ceilf(hi / d->step) * d->step;
  if (d->hi <= d->lo) d->hi = d->lo + d->step;
  d->ticks = EK_MIN((u32)((d->hi - d->lo) / d->step + 0.5f), EK_UI_CHART_TICKS);
  f32 widest = 0.0f, size = t->font_size * 0.88f * ui->in.scale;
  for (u32 k = 0; k <= d->ticks; k++) {
    d->tick_text[k] = ek_ui_tick_text(ui->frame, d->lo + d->step * (f32)k, d->step, o.prefix, o.suffix);
    widest = EK_MAX(widest, ek_ui_measure(ui, d->tick_text[k], t->font, size, 0.0f).x);
  }
  d->gutter = widest + 12.0f * ui->in.scale;
  if (o.labels) {
    d->labels = EK_PUSH_ARRAY(ui->frame, sp_str_t, o.count + 1u);
    for (u32 i = 0; i < o.count; i++) {
      sp_str_t l = sp_cstr_as_str(o.labels[i]);
      d->labels[i] = (sp_str_t){ ek_arena_cstr(ui->frame, l), l.len };
    }
  }
  ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 10 });
  if (!o.no_legend && n) ek_ui_chart_legend(ui, series, n, d->colors);
  ek_ui_box_t *b = ek_ui_box_begin(ui, sp_str_lit("##plot"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(o.height > 0.0f ? o.height : 220.0f), .flags = EK_UI_CLICKABLE,
    .kind = EK_UI_KIND_CHART, .draw = ek_ui_chart_draw, .user = d });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  // The point under the mouse (last frame's place: interaction runs a frame behind).
  if (s.hovered && o.count && b->rect.width > 0.0f) {
    f32 lh = size * 1.3f;
    ek_ui_chart_frame_t f = ek_ui_chart_frame(d, b->rect, ui->in.scale, lh);
    f32 mx = ui->in.mouse.x;
    f32 u = f.plot.width > 0.0f ? (mx - f.plot.x) / f.plot.width : 0.0f;
    s32 i = bars ? (s32)ek_floorf(u * (f32)o.count) : (s32)ek_floorf(u * (f32)(o.count - 1u) + 0.5f);
    if (u >= -0.02f && u <= 1.02f) d->hover = EK_CLAMP(i, 0, (s32)o.count - 1);
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  // The tooltip: the label, then each series' value.
  if (d->hover >= 0) {
    f32 k = 1.0f / ui->in.scale;
    bool left = ui->in.mouse.x > ui->in.size.x * 0.7f;
    ek_ui_box_begin_key(ui, ek_ui_key_global(sp_str_lit("##ek_chart_tip")), sp_str_lit("##tip"), &(ek_ui_box_desc_t){
      .direction = EK_UI_COLUMN, .padding = EK_UI_PAD_XY(10, 8), .gap = 4, .radius = t->radius + 2.0f,
      .background = t->floating_background, .blur = t->blur, .border = t->floating_border, .border_width = 1, .shadow = 8,
      .kind = EK_UI_KIND_TOOLTIP, .flags = EK_UI_NO_HIT,
      .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = left ? EK_UI_RIGHT_TOP : EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP,
                    .offset = { ui->in.mouse.x * k + (left ? -14.0f : 14.0f), ui->in.mouse.y * k + 10.0f }, .z = EK_UI_TIP_Z } });
    if (d->labels) ek_ui_label_pro(ui, d->labels[d->hover], &(ek_ui_label_t){ .bold = true, .no_wrap = true });
    for (u32 sidx = 0; sidx < n; sidx++) {
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 7, .align_y = EK_UI_ALIGN_CENTER });
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(8), .height = EK_UI_FIXED(8), .radius = 2, .background = d->colors[sidx] });
      ek_ui_box_end(ui);
      if (series[sidx].name) ek_ui_label_pro(ui, sp_cstr_as_str(series[sidx].name), &(ek_ui_label_t){ .weak = true, .no_wrap = true });
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(.min = 12) });
      ek_ui_box_end(ui);
      sp_str_t v = ek_ui_value_text(ui->frame, d->values[sidx * o.count + (u32)d->hover], o.prefix, o.suffix);
      ek_ui_label_pro(ui, v, &(ek_ui_label_t){ .bold = true, .no_wrap = true });
      ek_ui_box_end(ui);
    }
    ek_ui_box_end(ui);
  }
}

void ek_ui_line_chart(ek_ui_t *ui, sp_str_t key, const ek_ui_series_t *series, u32 series_count, const ek_ui_chart_t *opts) {
  ek_ui_chart_impl(ui, key, series, series_count, opts, false);
}

void ek_ui_bar_chart(ek_ui_t *ui, sp_str_t key, const ek_ui_series_t *series, u32 series_count, const ek_ui_chart_t *opts) {
  ek_ui_chart_impl(ui, key, series, series_count, opts, true);
}

// ---------------------------------------------------------------------------
// Sparklines, donuts, rings, spinners

typedef struct {
  f32 *values;
  u32 count;
  ek_color_t color;
  f32 lo, hi;
} ek_ui_spark_data_t;

static void ek_ui_spark_draw(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  const ek_ui_spark_data_t *d = user;
  ek_rect_t r = it->rect;
  f32 sc = it->scale, pad = 4.0f * sc;
  if (d->count < 2 || r.width <= pad * 2.0f) return;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_vec2_t *pts = EK_PUSH_ARRAY(scratch.arena, ek_vec2_t, d->count);
  for (u32 i = 0; i < d->count; i++) {
    f32 u = (f32)i / (f32)(d->count - 1u), v = d->hi > d->lo ? (d->values[i] - d->lo) / (d->hi - d->lo) : 0.5f;
    pts[i] = (ek_vec2_t){ r.x + pad + (r.width - pad * 2.0f) * u, r.y + pad + (r.height - pad * 2.0f) * (1.0f - v) };
  }
  ek_color_t c = ek_ui_alpha(d->color, it->alpha);
  ek_draw_lines_pro(e, pts, d->count, 2.0f * sc, false, &(ek_shape_style_t){ .color = c, .join = EK_JOIN_ROUND, .cap = EK_CAP_ROUND });
  ek_draw_circle(e, pts[d->count - 1u], 3.5f * sc, c);
  ek_temp_end(scratch);
}

void ek_ui_sparkline(ek_ui_t *ui, const f32 *values, u32 count, ek_vec2_t size, ek_color_t color) {
  ek_ui_spark_data_t *d = EK_PUSH(ui->frame, ek_ui_spark_data_t);
  d->values = EK_PUSH_ARRAY(ui->frame, f32, count + 1u);
  d->count = count;
  d->color = ek_ui_color_set(color) ? color : ek_ui_chart_color(0);
  d->lo = count ? values[0] : 0.0f;
  d->hi = d->lo;
  for (u32 i = 0; i < count; i++) {
    d->values[i] = values[i];
    d->lo = EK_MIN(d->lo, values[i]);
    d->hi = EK_MAX(d->hi, values[i]);
  }
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = size.x > 0.0f ? EK_UI_FIXED(size.x) : EK_UI_GROW(), .height = EK_UI_FIXED(size.y > 0.0f ? size.y : 48.0f),
    .kind = EK_UI_KIND_CHART, .draw = ek_ui_spark_draw, .user = d });
  ek_ui_box_end(ui);
}

typedef struct {
  f32 *values;          // shares
  ek_color_t *colors;
  u32 count;
  f32 total;
  f32 inner;            // of the radius
  s32 hover;
  f32 turn;             // a spinner's angle, degrees
  bool ring;            // a progress ring: values[0] of 1, over a track
} ek_ui_round_data_t;

static void ek_ui_round_draw(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  const ek_ui_round_data_t *d = user;
  const ek_ui_theme_t *t = it->theme;
  ek_rect_t r = it->rect;
  f32 sc = it->scale, a = it->alpha;
  ek_vec2_t c = { r.x + r.width * 0.5f, r.y + r.height * 0.5f };
  f32 outer = EK_MIN(r.width, r.height) * 0.5f - 4.0f * sc, inner = outer * d->inner;
  if (d->ring) {
    ek_draw_ring(e, c, inner, outer, 0, 360, ek_ui_alpha(t->border, a));
    f32 frac = EK_CLAMP(d->values[0], 0.0f, 1.0f);
    if (frac > 0.0f) {
      ek_color_t col = ek_ui_alpha(d->colors[0], a);
      f32 w = outer - inner, mid = (outer + inner) * 0.5f, end = -90.0f + 360.0f * frac;
      ek_draw_ring(e, c, inner, outer, -90.0f, end, col);
      // Round ends.
      ek_draw_circle(e, (ek_vec2_t){ c.x, c.y - mid }, w * 0.5f, col);
      f32 ea = end * (EK_PI / 180.0f);
      ek_draw_circle(e, (ek_vec2_t){ c.x + ek_cosf(ea) * mid, c.y + ek_sinf(ea) * mid }, w * 0.5f, col);
    }
    return;
  }
  if (d->turn != 0.0f || !d->count) { // a spinner
    ek_draw_ring(e, c, inner, outer, 0, 360, ek_ui_alpha(t->border, a * 0.6f));
    ek_draw_ring(e, c, inner, outer, d->turn, d->turn + 90.0f, ek_ui_alpha(t->text, a));
    return;
  }
  f32 at = -90.0f, gap = d->count > 1 ? 1.5f : 0.0f;
  for (u32 i = 0; i < d->count; i++) {
    f32 sweep = d->total > 0.0f ? 360.0f * d->values[i] / d->total : 0.0f;
    if (sweep > gap) {
      f32 grow = (s32)i == d->hover ? 4.0f * sc : 0.0f;
      ek_draw_ring(e, c, inner, outer + grow, at + gap * 0.5f, at + sweep - gap * 0.5f, ek_ui_alpha(d->colors[i], a));
    }
    at += sweep;
  }
}

static ek_ui_round_data_t *ek_ui_round_data(ek_ui_t *ui, const f32 *values, const ek_color_t *colors, u32 count) {
  ek_ui_round_data_t *d = EK_PUSH(ui->frame, ek_ui_round_data_t);
  d->values = EK_PUSH_ARRAY(ui->frame, f32, count + 1u);
  d->colors = EK_PUSH_ARRAY(ui->frame, ek_color_t, count + 1u);
  d->count = count;
  d->hover = -1;
  for (u32 i = 0; i < count; i++) {
    d->values[i] = EK_MAX(values[i], 0.0f);
    d->colors[i] = colors && ek_ui_color_set(colors[i]) ? colors[i] : ek_ui_chart_color(i);
    d->total += d->values[i];
  }
  return d;
}

void ek_ui_donut(ek_ui_t *ui, sp_str_t key, const f32 *values, const ek_color_t *colors, u32 count, f32 size,
                 sp_str_t center, sp_str_t caption) {
  ek_ui_round_data_t *d = ek_ui_round_data(ui, values, colors, count);
  d->inner = 0.72f;
  if (size <= 0.0f) size = 200.0f;
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .direction = EK_UI_COLUMN, .gap = 2, .align_x = EK_UI_ALIGN_CENTER,
    .align_y = EK_UI_ALIGN_CENTER, .flags = EK_UI_CLICKABLE, .kind = EK_UI_KIND_CHART, .draw = ek_ui_round_draw, .user = d });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  if (s.hovered && b->rect.width > 0.0f && d->total > 0.0f) { // the share under the mouse
    f32 dx = s.mouse.x - b->rect.width * 0.5f, dy = s.mouse.y - b->rect.height * 0.5f;
    f32 rr = ek_sqrtf(dx * dx + dy * dy), outer = b->rect.width * 0.5f;
    if (rr >= outer * d->inner * 0.9f && rr <= outer) {
      f32 ang = ek_atan2f(dy, dx) * (180.0f / EK_PI) + 90.0f;
      if (ang < 0.0f) ang += 360.0f;
      f32 at = 0.0f;
      for (u32 i = 0; i < count; i++) {
        at += 360.0f * d->values[i] / d->total;
        if (ang < at) {
          d->hover = (s32)i;
          break;
        }
      }
    }
  }
  if (center.len) ek_ui_label_pro(ui, center, &(ek_ui_label_t){ .scale = size / 90.0f, .bold = true, .no_wrap = true });
  if (caption.len) ek_ui_label_pro(ui, caption, &(ek_ui_label_t){ .weak = true, .no_wrap = true });
  ek_ui_box_end(ui);
}

void ek_ui_progress_ring(ek_ui_t *ui, f32 fraction, f32 size, sp_str_t text) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_color_t c = t->text;
  ek_ui_round_data_t *d = ek_ui_round_data(ui, &fraction, &c, 1);
  d->ring = true;
  d->inner = 0.86f;
  if (size <= 0.0f) size = 96.0f;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
    .kind = EK_UI_KIND_CHART, .draw = ek_ui_round_draw, .user = d });
  if (text.len) ek_ui_label_pro(ui, text, &(ek_ui_label_t){ .scale = size / 70.0f, .no_wrap = true });
  ek_ui_box_end(ui);
}

void ek_ui_spinner(ek_ui_t *ui, f32 size) {
  ek_ui_round_data_t *d = ek_ui_round_data(ui, NULL, NULL, 0);
  d->inner = 0.78f;
  f64 turn = ui->time * 300.0; // degrees; game time: replays repeat it
  d->turn = (f32)(turn - (f64)(s64)(turn / 360.0) * 360.0) + 0.001f;
  if (size <= 0.0f) size = ek_ui_row_h(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .kind = EK_UI_KIND_CHART, .draw = ek_ui_round_draw, .user = d });
  ek_ui_box_end(ui);
}
