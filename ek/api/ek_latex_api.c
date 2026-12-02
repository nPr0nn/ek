// ek.h's math typesetting, formula morphing, ek_ui_latex, and 2D<->3D shape/mesh
// morphing glue.
//
// Wires the pure L2 math typesetter (ek/text/latex/) to ek/text/'s OpenType MATH
// table & Slug renderer, and bridges vector shapes (ek/vector/) with 3D meshes
// (ek/render/ek_mesh.c). Unity fragment after ek_3d_api.c.

typedef struct {
  ek_text_t *text;
  ek_font_h font;
} ek_latex_font_bridge_t;

static u32 ek_latex_bridge_glyph(void *user, u32 cp) {
  ek_latex_font_bridge_t *b = user;
  return ek_text_glyph_index(b->text, b->font, cp);
}

static bool ek_latex_bridge_metrics(void *user, u32 glyph, ek_latex_font_metrics_t *out) {
  ek_latex_font_bridge_t *b = user;
  ek_glyph_metrics_t m;
  if (!ek_text_glyph_metrics(b->text, b->font, glyph, &m)) { *out = (ek_latex_font_metrics_t){0}; return false; }
  *out = (ek_latex_font_metrics_t){ .advance = m.advance, .x0 = m.x0, .y0 = m.y0, .x1 = m.x1, .y1 = m.y1 };
  return true;
}

static f32 ek_latex_bridge_italic(void *user, u32 glyph) {
  ek_latex_font_bridge_t *b = user;
  return ek_text_math_italic_corr(b->text, b->font, glyph);
}

static bool ek_latex_bridge_accent(void *user, u32 glyph, f32 *out_x) {
  ek_latex_font_bridge_t *b = user;
  return ek_text_math_accent_x(b->text, b->font, glyph, out_x);
}

static u32 ek_latex_bridge_variants(void *user, u32 glyph, bool vertical, ek_latex_font_variant_t *out, u32 cap) {
  ek_latex_font_bridge_t *b = user;
  ek_latex_variant_t tmp[EK_LATEX_MAX_VARIANTS];
  u32 n = ek_text_math_variants(b->text, b->font, glyph, vertical, tmp, EK_MIN(cap, (u32)EK_LATEX_MAX_VARIANTS));
  for (u32 i = 0; i < n && i < cap; i++) out[i] = (ek_latex_font_variant_t){ tmp[i].glyph, tmp[i].advance };
  return n;
}

static bool ek_latex_bridge_assembly(void *user, u32 glyph, bool vertical, ek_latex_font_assembly_t *out) {
  ek_latex_font_bridge_t *b = user;
  ek_latex_assembly_t a;
  if (!ek_text_math_assembly(b->text, b->font, glyph, vertical, &a)) return false;
  out->italics_correction = a.italics_correction;
  out->part_count = EK_MIN(a.part_count, (u32)EK_LATEX_TS_MAX_PARTS);
  for (u32 i = 0; i < out->part_count; i++) {
    out->parts[i] = (ek_latex_font_part_t){
      .glyph = a.parts[i].glyph, .start_connector = a.parts[i].start_connector,
      .end_connector = a.parts[i].end_connector, .full_advance = a.parts[i].full_advance,
      .extender = a.parts[i].extender,
    };
  }
  return true;
}

static ek_latex_font_constants_t ek_latex_consts_from_text(const ek_latex_constants_t *c) {
  if (!c->present) return ek_latex_default_constants();
  return (ek_latex_font_constants_t){
    .script_scale                      = c->script_scale,
    .script_script_scale               = c->script_script_scale,
    .display_operator_min_height       = c->display_operator_min_height,
    .axis_height                       = c->axis_height,
    .accent_base_height                = c->accent_base_height,
    .subscript_shift_down              = c->subscript_shift_down,
    .subscript_top_max                 = c->subscript_top_max,
    .subscript_baseline_drop_min       = c->subscript_baseline_drop_min,
    .superscript_shift_up              = c->superscript_shift_up,
    .superscript_shift_up_cramped      = c->superscript_shift_up_cramped,
    .superscript_bottom_min            = c->superscript_bottom_min,
    .superscript_baseline_drop_max     = c->superscript_baseline_drop_max,
    .sub_superscript_gap_min           = c->sub_superscript_gap_min,
    .superscript_bottom_max_with_sub   = c->superscript_bottom_max_with_sub,
    .space_after_script                = c->space_after_script,
    .upper_limit_gap_min               = c->upper_limit_gap_min,
    .upper_limit_baseline_rise_min     = c->upper_limit_baseline_rise_min,
    .lower_limit_gap_min               = c->lower_limit_gap_min,
    .lower_limit_baseline_drop_min     = c->lower_limit_baseline_drop_min,
    .stack_top_shift_up                = c->stack_top_shift_up,
    .stack_top_display_shift_up        = c->stack_top_display_shift_up,
    .stack_bottom_shift_down           = c->stack_bottom_shift_down,
    .stack_bottom_display_shift_down   = c->stack_bottom_display_shift_down,
    .stack_gap_min                     = c->stack_gap_min,
    .stack_display_gap_min             = c->stack_display_gap_min,
    .fraction_num_shift_up             = c->fraction_num_shift_up,
    .fraction_num_display_shift_up     = c->fraction_num_display_shift_up,
    .fraction_denom_shift_down         = c->fraction_denom_shift_down,
    .fraction_denom_display_shift_down = c->fraction_denom_display_shift_down,
    .fraction_num_gap_min              = c->fraction_num_gap_min,
    .fraction_num_display_gap_min      = c->fraction_num_display_gap_min,
    .fraction_rule_thickness           = c->fraction_rule_thickness,
    .fraction_denom_gap_min            = c->fraction_denom_gap_min,
    .fraction_denom_display_gap_min    = c->fraction_denom_display_gap_min,
    .overbar_vertical_gap              = c->overbar_vertical_gap,
    .overbar_rule_thickness            = c->overbar_rule_thickness,
    .overbar_extra_ascender            = c->overbar_extra_ascender,
    .underbar_vertical_gap             = c->underbar_vertical_gap,
    .underbar_rule_thickness           = c->underbar_rule_thickness,
    .underbar_extra_descender          = c->underbar_extra_descender,
    .radical_vertical_gap              = c->radical_vertical_gap,
    .radical_display_vertical_gap      = c->radical_display_vertical_gap,
    .radical_rule_thickness            = c->radical_rule_thickness,
    .radical_extra_ascender            = c->radical_extra_ascender,
    .radical_kern_before_degree        = c->radical_kern_before_degree,
    .radical_kern_after_degree         = c->radical_kern_after_degree,
    .radical_degree_bottom_raise       = c->radical_degree_bottom_raise,
    .min_connector_overlap             = c->min_connector_overlap,
  };
}

ek_font_t ek_font_math(ek_t *e) {
  if (e->math_font.v) return e->math_font;
  if (ek_lane_idx() == 0 && e->text) {
    e->math_font = ek_text_api_load(e, "data/fonts/latinmodern-math.otf");
  }
  return e->math_font.v ? e->math_font : e->builtin_fonts[EK_FONT_SANS];
}

static ek_font_h ek_latex_resolve_font(ek_t *e, const ek_latex_style_t *style) {
  ek_font_t f = (style && style->font.v) ? style->font : ek_font_math(e);
  return (ek_font_h){ f.v };
}

static ek_color_t ek_latex_resolve_color(const ek_latex_style_t *style) {
  if (style && (style->color.r | style->color.g | style->color.b | style->color.a)) return style->color;
  return EK_WHITE;
}

static f32 ek_latex_resolve_size(const ek_latex_style_t *style) {
  return (style && style->size > 0.0f) ? style->size : 32.0f;
}

static ek_latex_font_iface_t ek_latex_make_iface(ek_t *e, ek_font_h font, ek_latex_font_bridge_t *bridge) {
  bridge->text = e->text;
  bridge->font = font;
  ek_latex_constants_t tc = {0};
  ek_text_math_constants(e->text, font, &tc);
  return (ek_latex_font_iface_t){
    .user = bridge,
    .consts = ek_latex_consts_from_text(&tc),
    .glyph_index = ek_latex_bridge_glyph,
    .glyph_metrics = ek_latex_bridge_metrics,
    .italic_corr = ek_latex_bridge_italic,
    .accent_x = ek_latex_bridge_accent,
    .variants = ek_latex_bridge_variants,
    .assembly = ek_latex_bridge_assembly,
  };
}

ek_latex_layout_t ek_latex_layout(ek_t *e, ek_arena_t *arena, sp_str_t tex, const ek_latex_style_t *style) {
  if (!e->text || !arena) return (ek_latex_layout_t){0};
  ek_font_h font = ek_latex_resolve_font(e, style);
  ek_latex_font_bridge_t bridge;
  ek_latex_font_iface_t iface = ek_latex_make_iface(e, font, &bridge);
  bool disp = !(style && style->inline_style);
  return ek_latex_typeset(arena, &iface, tex, disp, ek_latex_resolve_color(style));
}

ek_vec2_t ek_measure_math(ek_t *e, sp_str_t tex, const ek_latex_style_t *style) {
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_latex_layout_t lay = ek_latex_layout(e, temp.arena, tex, style);
  f32 sz = ek_latex_resolve_size(style);
  ek_vec2_t out = { lay.width * sz, (lay.ascent + lay.descent) * sz };
  ek_temp_end(temp);
  return out;
}

// A rule (fraction bar, radical's bar, overline) on whole pixel rows when the
// view isn't scaled: a 2.2 px bar across three half-covered rows looks soft
// beside Slug's glyph edges.
static void ek_latex_draw_rule(ek_t *e, f32 x, f32 y, f32 w, f32 h, ek_color_t c, f32 view_scale) {
  if (!c.a || w <= 0.0f) return;
  if (view_scale == 1.0f) {
    f32 y0 = ek_floorf(y + 0.5f), y1 = ek_floorf(y + h + 0.5f);
    if (y1 <= y0) y1 = y0 + 1.0f;
    y = y0, h = y1 - y0;
  }
  ek_draw_rect(e, (ek_rect_t){ x, y, w, EK_MAX(h, 1.0f) }, c);
}

// A glyph that may be moving (a morph): AUTO is Slug, exact at any position,
// zoom or turn, so motion stays smooth and a zoomed-in morph stays sharp.
static void ek_latex_draw_one_glyph(ek_t *e, ek_font_h font, u32 glyph, f32 gx, f32 gy, f32 px_size, ek_color_t color,
                                   ek_text_method_t method, f32 view_scale) {
  if (!glyph || !color.a || px_size <= 0.1f) return;
  ek_text_resolved_t ps = { .font = font, .size = px_size, .color = color, .method = method, .contrast = ek_text_contrast(color, 1.0f) };
  ek_text_xform_t xf = {0};
  ek_text_method_t m = method;
  if (m == EK_TEXT_AUTO) m = e->slug ? EK_TEXT_SLUG : EK_TEXT_ATLAS;
  if (!e->slug && m == EK_TEXT_SLUG) m = EK_TEXT_ATLAS;
  ek_text_glyph(e, &ps, &xf, font, glyph, gx, gy, m, view_scale);
}

// How a still formula's glyphs draw: as ek_draw_text decides for text. On an
// unscaled, unturned view, the glyph atlas up to EK_TEXT_ATLAS_MAX_PX (our
// rasterizer, on whole pixels: the bars of "=" land on single rows) and Slug
// above; zoomed or turned, Slug (exact at any scale).
static ek_text_method_t ek_latex_still_method(ek_t *e, ek_text_method_t asked, f32 px, bool plain) {
  if (asked == EK_TEXT_AUTO) asked = plain && px <= EK_TEXT_ATLAS_MAX_PX ? EK_TEXT_ATLAS : EK_TEXT_SLUG;
  return asked == EK_TEXT_SLUG && !e->slug ? EK_TEXT_ATLAS : asked;
}

void ek_draw_latex_layout(ek_t *e, const ek_latex_layout_t *layout, ek_vec2_t position, const ek_latex_style_t *style) {
  EK_ASSERT(e->drawing);
  if (!e->render || !e->text || !layout) return;
  ek_font_h font = ek_latex_resolve_font(e, style);
  f32 sz = ek_latex_resolve_size(style);
  ek_text_method_t method = style ? style->method : EK_TEXT_AUTO;
  f32 view_scale = 1.0f, view_rot = 0.0f;
  ek_render_view_transform(e->render, &view_scale, &view_rot);
  f32 base_y = position.y + layout->ascent * sz;

  for (u32 i = 0; i < layout->rule_count; i++) {
    const ek_latex_rule_t *r = &layout->rules[i];
    ek_latex_draw_rule(e, position.x + r->x * sz, base_y + r->y * sz, r->w * sz, r->h * sz, r->color, view_scale);
  }
  // Still glyphs on an unscaled view sit on whole pixels (each origin rounded),
  // as text's do: horizontal strokes on single rows, the same look as ek_draw_text.
  bool plain = view_scale == 1.0f && view_rot == 0.0f;
  for (u32 i = 0; i < layout->glyph_count; i++) {
    const ek_latex_glyph_t *g = &layout->glyphs[i];
    f32 px = g->scale * sz, gx = position.x + g->x * sz, gy = base_y + g->y * sz;
    if (plain) gx = ek_floorf(gx + 0.5f), gy = ek_floorf(gy + 0.5f);
    ek_latex_draw_one_glyph(e, font, g->glyph, gx, gy, px, g->color, ek_latex_still_method(e, method, px, plain), view_scale);
  }
}

void ek_draw_latex_pro(ek_t *e, sp_str_t tex, ek_vec2_t position, const ek_latex_style_t *style) {
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_latex_layout_t lay = ek_latex_layout(e, temp.arena, tex, style);
  ek_draw_latex_layout(e, &lay, position, style);
  ek_temp_end(temp);
}

void ek_draw_latex(ek_t *e, const char *tex, ek_vec2_t position, f32 size, ek_color_t color) {
  ek_draw_latex_pro(e, sp_cstr_as_str(tex ? tex : ""), position, &(ek_latex_style_t){ .size = size, .color = color });
}

// One glyph's outline into a shape: ems y up from its origin (gx, gy) to pixels y down.
static void ek_latex_glyph_shape(ek_t *e, ek_font_h font, u32 glyph, f32 gx, f32 gy, f32 gsz, ek_arena_t *arena, ek_shape_t *shape) {
  ek_glyph_outline_t o;
  if (!ek_text_glyph_outline(e->text, font, glyph, arena, &o)) return;
  for (u32 c = 0, at = 0; c < o.contour_count; c++) {
    u32 end = o.contour_ends[c];
    for (u32 k = at; k < end; k++) {
      ek_curve_t cv = o.curves[k];
      ek_vec2_t p0 = { gx + cv.p0.x * gsz, gy - cv.p0.y * gsz };
      ek_vec2_t p1 = { gx + cv.p1.x * gsz, gy - cv.p1.y * gsz };
      ek_vec2_t p2 = { gx + cv.p2.x * gsz, gy - cv.p2.y * gsz };
      if (k == at) ek_shape_move(shape, p0);
      if (cv.line) ek_shape_line(shape, p2);
      else ek_shape_quad(shape, p1, p2);
    }
    if (end > at) ek_shape_close(shape);
    at = end;
  }
}

bool ek_shape_add_math(ek_t *e, ek_shape_t *shape, const ek_latex_layout_t *layout, ek_vec2_t position,
                       const ek_latex_style_t *style) {
  if (!e->text || !shape || !layout) return false;
  ek_font_h font = ek_latex_resolve_font(e, style);
  f32 sz = ek_latex_resolve_size(style);
  f32 base_y = position.y + layout->ascent * sz;
  ek_temp_t temp = ek_scratch_begin(NULL);

  for (u32 i = 0; i < layout->rule_count; i++) {
    const ek_latex_rule_t *r = &layout->rules[i];
    ek_shape_rect(shape, (ek_rect_t){ position.x + r->x * sz, base_y + r->y * sz, r->w * sz, EK_MAX(r->h * sz, 1.0f) }, 0.0f);
  }
  for (u32 i = 0; i < layout->glyph_count; i++) {
    const ek_latex_glyph_t *g = &layout->glyphs[i];
    ek_latex_glyph_shape(e, font, g->glyph, position.x + g->x * sz, base_y + g->y * sz, g->scale * sz, temp.arena, shape);
  }
  ek_temp_end(temp);
  return !shape->overflow;
}

ek_shape_t ek_shape_from_math(ek_t *e, ek_arena_t *arena, sp_str_t tex, ek_vec2_t position, const ek_latex_style_t *style) {
  ek_temp_t temp = ek_scratch_begin(arena);
  ek_latex_layout_t lay = ek_latex_layout(e, temp.arena, tex, style);
  u32 cap = EK_MAX((lay.glyph_count + lay.rule_count) * 96u, 256u);
  ek_shape_t s = ek_shape_make(arena, cap);
  ek_shape_add_math(e, &s, &lay, position, style);
  ek_temp_end(temp);
  return s;
}

static ek_color_t ek_latex_fade(ek_color_t c, f32 alpha) {
  f32 a = ek_clampf(alpha, 0.0f, 1.0f);
  c.a = (u8)((f32)c.a * a + 0.5f);
  return c;
}

void ek_draw_latex_morph(ek_t *e, const ek_latex_layout_t *from, const ek_latex_layout_t *to, ek_vec2_t position,
                        const ek_latex_style_t *style, f32 t, ek_latex_morph_kind_t kind) {
  EK_ASSERT(e->drawing);
  if (!e->render || !e->text) return;
  t = ek_clampf(t, 0.0f, 1.0f);
  f32 sz = ek_latex_resolve_size(style);
  ek_font_h font = ek_latex_resolve_font(e, style);
  ek_text_method_t method = style ? style->method : EK_TEXT_AUTO;
  f32 view_scale = 1.0f, view_rot = 0.0f;
  ek_render_view_transform(e->render, &view_scale, &view_rot);

  // At rest, a morph is its formula, drawn still (crisp, on whole pixels).
  if (kind == EK_MORPH_WRITE ? t >= 1.0f : (t <= 0.0f || t >= 1.0f)) {
    const ek_latex_layout_t *rest = kind == EK_MORPH_WRITE ? (to ? to : from) : (t >= 1.0f ? (to ? to : from) : (from ? from : to));
    if (rest) ek_draw_latex_layout(e, rest, position, style);
    return;
  }
  if (kind == EK_MORPH_WRITE) {
    // manim's Write: item by item (rules first, then glyphs in reading order),
    // each one's outline drawing itself in its own colour, then its fill coming
    // up as the outline fades out. At t = 1 it is the formula, Slug glyphs only.
    const ek_latex_layout_t *lay = to ? to : from;
    if (!lay) return;
    u32 n = lay->rule_count + lay->glyph_count;
    if (!n) return;
    const f32 lag = 0.12f;                          // each item starts this share of its time after the last
    f32 each = 1.0f / (1.0f + lag * (f32)(n - 1u)); // an item's share of t
    f32 base_y = position.y + lay->ascent * sz;
    for (u32 i = 0; i < n; i++) {
      f32 p = ek_clampf((t - (f32)i * lag * each) / each, 0.0f, 1.0f);
      if (p <= 0.0f) continue;
      f32 stroke = ek_clampf(p / 0.6f, 0.0f, 1.0f);       // the outline's length drawn
      f32 fill = ek_ease(EK_EASE_SMOOTH, (p - 0.45f) / 0.55f); // the fill's opacity
      if (i < lay->rule_count) { // a rule grows from its left end
        const ek_latex_rule_t *r = &lay->rules[i];
        ek_latex_draw_rule(e, position.x + r->x * sz, base_y + r->y * sz, r->w * sz * stroke, r->h * sz, r->color, view_scale);
        continue;
      }
      const ek_latex_glyph_t *g = &lay->glyphs[i - lay->rule_count];
      f32 gsz = g->scale * sz, gx = position.x + g->x * sz, gy = base_y + g->y * sz;
      if (fill < 1.0f) {
        ek_temp_t temp = ek_scratch_begin(NULL);
        ek_shape_t full = ek_shape_make(temp.arena, 512);
        ek_latex_glyph_shape(e, font, g->glyph, gx, gy, gsz, temp.arena, &full);
        ek_shape_t part = ek_shape_make(temp.arena, full.curve_count + ek_shape_contours(&full) + 4u);
        ek_shape_partial(&full, stroke, 0.0f, &part);
        if (part.curve_count) {
          ek_draw_shape_pro(e, &part, (ek_vec2_t){0}, 1.0f, &(ek_shape_style_t){
            .color = ek_latex_fade(g->color, 1.0f - fill), .outline = EK_MAX(gsz * 0.03f, 1.0f),
            .join = EK_JOIN_ROUND, .cap = EK_CAP_ROUND });
        }
        ek_temp_end(temp);
      }
      if (fill > 0.0f) ek_latex_draw_one_glyph(e, font, g->glyph, gx, gy, gsz, ek_latex_fade(g->color, fill), method, view_scale);
    }
    return;
  }

  if (!from && to) { ek_draw_latex_layout(e, to, position, style); return; }
  if (from && !to) { ek_draw_latex_layout(e, from, position, style); return; }
  if (!from && !to) return;

  if (kind == EK_MORPH_REPLACE) {
    ek_temp_t temp = ek_scratch_begin(NULL);
    u32 cap_a = EK_MAX((from->glyph_count + from->rule_count) * 96u, 256u);
    u32 cap_b = EK_MAX((to->glyph_count + to->rule_count) * 96u, 256u);
    ek_shape_t sa = ek_shape_make(temp.arena, cap_a);
    ek_shape_t sb = ek_shape_make(temp.arena, cap_b);
    ek_shape_add_math(e, &sa, from, position, style);
    ek_shape_add_math(e, &sb, to, position, style);
    ek_draw_shape_morph(e, &sa, &sb, t, &(ek_shape_style_t){ .color = ek_latex_resolve_color(style) });
    ek_temp_end(temp);
    return;
  }

  // EK_MORPH_MATCH (3Blue1Brown TransformMatchingTex)
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_latex_morph_plan_t plan = ek_latex_morph_match(temp.arena, from, to);
  f32 et = ek_ease(EK_EASE_IN_OUT_CUBIC, t);
  f32 asc = from->ascent + (to->ascent - from->ascent) * et;
  f32 base_y = position.y + asc * sz;

  // Rules (fraction bars, radical bars, overlines): pair by index/tag, grow/shrink extras.
  u32 max_r = EK_MAX(from->rule_count, to->rule_count);
  for (u32 i = 0; i < max_r; i++) {
    if (i < from->rule_count && i < to->rule_count) {
      const ek_latex_rule_t *a = &from->rules[i], *b = &to->rules[i];
      ek_rect_t rect = {
        position.x + (a->x + (b->x - a->x) * et) * sz,
        base_y + (a->y + (b->y - a->y) * et) * sz,
        (a->w + (b->w - a->w) * et) * sz,
        EK_MAX((a->h + (b->h - a->h) * et) * sz, 1.0f),
      };
      ek_latex_draw_rule(e, rect.x, rect.y, rect.width, rect.height, ek_tween_color(a->color, b->color, et), view_scale);
    } else {
      // A rule only one side has fades in place at full size, like the
      // unmatched glyphs below: a radical's bar stays joined to its sign.
      bool going = i < from->rule_count;
      const ek_latex_rule_t *r = going ? &from->rules[i] : &to->rules[i];
      f32 k = going ? 1.0f - ek_ease(EK_EASE_OUT_QUAD, t) : ek_ease(EK_EASE_IN_QUAD, t);
      f32 ry = going ? from->ascent : to->ascent; // its own formula's baseline
      if (k > 0.01f) ek_latex_draw_rule(e, position.x + r->x * sz, position.y + (ry + r->y) * sz, r->w * sz, r->h * sz,
                                       ek_latex_fade(r->color, k), view_scale);
    }
  }

  // Glyphs: matched ones glide along an arc; unmatched ones fade out or in
  // where their own formula has them, at full size, so pieces that join
  // (a radical and its bar, an assembled brace) stay joined while they fade.
  for (u32 i = 0; i < plan.pair_count; i++) {
    ek_latex_morph_pair_t p = plan.pairs[i];
    if (p.from_idx >= 0 && p.to_idx >= 0) {
      const ek_latex_glyph_t *a = &from->glyphs[p.from_idx];
      const ek_latex_glyph_t *b = &to->glyphs[p.to_idx];
      f32 dx = b->x - a->x, dy = b->y - a->y;
      f32 dist = ek_sqrtf(dx * dx + dy * dy);
      // Gentle parabolic arc lift proportional to horizontal travel so swapping terms don't collide.
      f32 arc = -EK_MIN(dist * 0.22f, 0.55f) * 4.0f * et * (1.0f - et);
      f32 x = position.x + (a->x + dx * et) * sz;
      f32 y = base_y + (a->y + dy * et + arc) * sz;
      f32 sc = (a->scale + (b->scale - a->scale) * et) * sz;
      ek_color_t col = ek_tween_color(a->color, b->color, et);
      u32 glyph = et < 0.5f ? a->glyph : b->glyph;
      ek_latex_draw_one_glyph(e, font, glyph, x, y, sc, col, method, view_scale);
    } else if (p.from_idx >= 0) {
      const ek_latex_glyph_t *a = &from->glyphs[p.from_idx];
      f32 k = 1.0f - ek_ease(EK_EASE_OUT_QUAD, t);
      if (k > 0.01f) {
        ek_latex_draw_one_glyph(e, font, a->glyph, position.x + a->x * sz, position.y + (from->ascent + a->y) * sz,
                               a->scale * sz, ek_latex_fade(a->color, k), method, view_scale);
      }
    } else if (p.to_idx >= 0) {
      const ek_latex_glyph_t *b = &to->glyphs[p.to_idx];
      f32 k = ek_ease(EK_EASE_IN_QUAD, t);
      if (k > 0.01f) {
        ek_latex_draw_one_glyph(e, font, b->glyph, position.x + b->x * sz, position.y + (to->ascent + b->y) * sz,
                               b->scale * sz, ek_latex_fade(b->color, k), method, view_scale);
      }
    }
  }
  ek_temp_end(temp);
}

// ---------------------------------------------------------------------------
// UI widget: ek_ui_latex (host-side custom draw box, like ek_ui_charts.c)

typedef struct {
  ek_t *engine;
  ek_latex_layout_t layout;
  f32 px_size;
  ek_color_t color;
} ek_ui_latex_draw_t;

static void ek_ui_latex_draw_cb(ek_t *e, const ek_ui_draw_item_t *item, void *user) {
  ek_ui_latex_draw_t *d = user;
  if (!d || !e) return;
  // The layout keeps its glyphs' colours: fade them with the item (a popup opening).
  if (item->alpha < 1.0f) {
    for (u32 i = 0; i < d->layout.glyph_count; i++) d->layout.glyphs[i].color = ek_latex_fade(d->layout.glyphs[i].color, item->alpha);
    for (u32 i = 0; i < d->layout.rule_count; i++) d->layout.rules[i].color = ek_latex_fade(d->layout.rules[i].color, item->alpha);
  }
  ek_latex_style_t st = { .size = d->px_size, .color = d->color };
  ek_draw_latex_layout(e, &d->layout, (ek_vec2_t){ item->rect.x, item->rect.y }, &st);
}

void ek_ui_latex(ek_ui_t *ui, sp_str_t key, sp_str_t tex, f32 size, ek_color_t color) {
  if (!ui) return;
  ek_t *e = ui->host.user;
  if (!e || !e->text) return;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 logical_sz = size > 0.0f ? size : t->font_size * 1.4f;
  f32 px_sz = logical_sz * ui->in.scale;
  ek_color_t col = (color.r | color.g | color.b | color.a) ? color : t->text;
  ek_ui_latex_draw_t *d = EK_PUSH(ui->frame, ek_ui_latex_draw_t);
  d->engine = e;
  d->px_size = px_sz;
  d->color = col;
  d->layout = ek_latex_layout(e, ui->frame, tex, &(ek_latex_style_t){ .size = px_sz, .color = col });
  f32 lw = EK_MAX(d->layout.width * logical_sz, 8.0f);
  f32 lh = EK_MAX((d->layout.ascent + d->layout.descent) * logical_sz, logical_sz);
  ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(lw), .height = EK_UI_FIXED(lh),
    .draw = ek_ui_latex_draw_cb, .user = d,
  });
  ek_ui_box_end(ui);
}
