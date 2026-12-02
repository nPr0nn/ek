// Pure L2 TeX Appendix G math layout engine & formula morph matcher.
//
// Boxes are constructed in em units with y UP from their baseline (matching
// OpenType MATH & TeXbook conventions), then flattened into ek_latex_layout_t
// with y DOWN from the formula's baseline (matching screen drawing).

ek_latex_font_constants_t ek_latex_default_constants(void) {
  return (ek_latex_font_constants_t){
    .script_scale                      = 0.70f,
    .script_script_scale               = 0.50f,
    .display_operator_min_height       = 1.30f,
    .axis_height                       = 0.25f,
    .accent_base_height                = 0.45f,
    .subscript_shift_down              = 0.247f,
    .subscript_top_max                 = 0.344f,
    .subscript_baseline_drop_min       = 0.20f,
    .superscript_shift_up              = 0.363f,
    .superscript_shift_up_cramped      = 0.289f,
    .superscript_bottom_min            = 0.108f,
    .superscript_baseline_drop_max     = 0.25f,
    .sub_superscript_gap_min           = 0.16f,
    .superscript_bottom_max_with_sub   = 0.344f,
    .space_after_script                = 0.055f,
    .upper_limit_gap_min               = 0.20f,
    .upper_limit_baseline_rise_min     = 0.111f,
    .lower_limit_gap_min               = 0.167f,
    .lower_limit_baseline_drop_min     = 0.60f,
    .stack_top_shift_up                = 0.444f,
    .stack_top_display_shift_up        = 0.677f,
    .stack_bottom_shift_down           = 0.345f,
    .stack_bottom_display_shift_down   = 0.686f,
    .stack_gap_min                     = 0.12f,
    .stack_display_gap_min             = 0.28f,
    .fraction_num_shift_up             = 0.394f,
    .fraction_num_display_shift_up     = 0.677f,
    .fraction_denom_shift_down         = 0.345f,
    .fraction_denom_display_shift_down = 0.686f,
    .fraction_num_gap_min              = 0.04f,
    .fraction_num_display_gap_min      = 0.12f,
    .fraction_rule_thickness           = 0.04f,
    .fraction_denom_gap_min            = 0.04f,
    .fraction_denom_display_gap_min    = 0.12f,
    .overbar_vertical_gap              = 0.12f,
    .overbar_rule_thickness            = 0.04f,
    .overbar_extra_ascender            = 0.04f,
    .underbar_vertical_gap             = 0.12f,
    .underbar_rule_thickness           = 0.04f,
    .underbar_extra_descender          = 0.04f,
    .radical_vertical_gap              = 0.05f,
    .radical_display_vertical_gap      = 0.148f,
    .radical_rule_thickness            = 0.04f,
    .radical_extra_ascender            = 0.04f,
    .radical_kern_before_degree        = 0.277f,
    .radical_kern_after_degree         = -0.555f,
    .radical_degree_bottom_raise       = 0.60f,
    .min_connector_overlap             = 0.05f,
  };
}

// TeX inter-atom spacing table (TeXbook p. 170):
// 0 = none, 1 = thin (3mu), 2 = med (4mu, D/T only), 3 = thick (5mu, D/T only), -1 = thin (D/T only).
static f32 ek_ml_atom_space(ek_latex_atom_class_t left, ek_latex_atom_class_t right, ek_latex_tex_style_t style) {
  const s8 tbl[8][8] = {
    //         ORD  OP  BIN REL OPN CLS PUN INN
    /* ORD */ {  0,  1,  2,  3,  0,  0,  0, -1 },
    /* OP  */ {  1,  1,  0,  3,  0,  0,  0, -1 },
    /* BIN */ {  2,  2,  0,  0,  2,  0,  0,  2 },
    /* REL */ {  3,  3,  0,  0,  3,  0,  0,  3 },
    /* OPN */ {  0,  0,  0,  0,  0,  0,  0,  0 },
    /* CLS */ {  0,  1,  2,  3,  0,  0,  0, -1 },
    /* PUN */ { -1, -1,  0, -1, -1, -1, -1, -1 },
    /* INN */ { -1,  1,  2,  3, -1,  0, -1, -1 },
  };
  s8 code = tbl[(u32)left & 7u][(u32)right & 7u];
  bool script = style >= EK_LATEX_STYLE_S;
  if (code == 1) return 3.0f / 18.0f;
  if (script) return 0.0f;
  if (code == -1) return 3.0f / 18.0f;
  if (code == 2) return 4.0f / 18.0f;
  if (code == 3) return 5.0f / 18.0f;
  return 0.0f;
}

typedef struct {
  ek_arena_t *arena;
  const ek_latex_font_iface_t *font;
  ek_latex_font_constants_t mc;
  // Flat output buffers (growable inside layout scope via fixed-cap arena chunk)
  ek_latex_glyph_t *glyphs;
  u32 glyph_count, glyph_cap;
  ek_latex_rule_t *rules;
  u32 rule_count, rule_cap;
} ek_ml_ctx_t;

// A laid-out box referencing slices [g0, g1) of ctx->glyphs and [r0, r1) of ctx->rules.
// Coordinates inside those slices are relative to the box's origin (0, 0) with y UP!
typedef struct {
  u32 g0, g1;
  u32 r0, r1;
  f32 width;
  f32 ascent;  // positive above baseline
  f32 descent; // positive below baseline
  f32 italic;  // trailing italic correction
  ek_latex_atom_class_t cls;
} ek_ml_box_t;

typedef struct {
  ek_latex_tex_style_t style;
  bool cramped;
  ek_latex_font_variant_e font_var;
  ek_color_t color;
  u32 tag;
} ek_ml_env_t;

static f32 ek_ml_scale(const ek_ml_ctx_t *ctx, ek_latex_tex_style_t s) {
  if (s == EK_LATEX_STYLE_S) return ctx->mc.script_scale > 0.1f ? ctx->mc.script_scale : 0.70f;
  if (s == EK_LATEX_STYLE_SS) return ctx->mc.script_script_scale > 0.1f ? ctx->mc.script_script_scale : 0.50f;
  return 1.0f;
}

static ek_latex_tex_style_t ek_ml_script_style(ek_latex_tex_style_t s) {
  return s <= EK_LATEX_STYLE_T ? EK_LATEX_STYLE_S : EK_LATEX_STYLE_SS;
}

static ek_latex_tex_style_t ek_ml_frac_style(ek_latex_tex_style_t s) {
  if (s == EK_LATEX_STYLE_D) return EK_LATEX_STYLE_T;
  if (s == EK_LATEX_STYLE_T) return EK_LATEX_STYLE_S;
  return EK_LATEX_STYLE_SS;
}

static void ek_ml_shift(ek_ml_ctx_t *ctx, ek_ml_box_t b, f32 dx, f32 dy) {
  for (u32 i = b.g0; i < b.g1; i++) {
    ctx->glyphs[i].x += dx;
    ctx->glyphs[i].y += dy;
  }
  for (u32 i = b.r0; i < b.r1; i++) {
    ctx->rules[i].x += dx;
    ctx->rules[i].y += dy;
  }
}

static void ek_ml_push_glyph(ek_ml_ctx_t *ctx, u32 glyph, u32 cp, f32 x, f32 y, f32 scale, ek_color_t col, u32 tag) {
  if (ctx->glyph_count >= ctx->glyph_cap) return;
  u32 idx = ctx->glyph_count++;
  ctx->glyphs[idx] = (ek_latex_glyph_t){
    .glyph = glyph, .codepoint = cp, .x = x, .y = y, .scale = scale,
    .color = col, .tag = tag, .atom_id = idx,
  };
}

static void ek_ml_push_rule(ek_ml_ctx_t *ctx, f32 x, f32 y_bottom, f32 w, f32 h, ek_color_t col, u32 tag) {
  if (ctx->rule_count >= ctx->rule_cap) return;
  ctx->rules[ctx->rule_count++] = (ek_latex_rule_t){
    .x = x, .y = y_bottom, .w = w, .h = h, .color = col, .tag = tag,
  };
}

static ek_ml_box_t ek_ml_empty_box(const ek_ml_ctx_t *ctx) {
  return (ek_ml_box_t){ .g0 = ctx->glyph_count, .g1 = ctx->glyph_count, .r0 = ctx->rule_count, .r1 = ctx->rule_count };
}

static ek_ml_box_t ek_ml_glyph_box(ek_ml_ctx_t *ctx, u32 glyph, u32 cp, f32 scale, ek_color_t col, u32 tag,
                                   ek_latex_atom_class_t cls) {
  ek_ml_box_t b = ek_ml_empty_box(ctx);
  b.cls = cls;
  ek_latex_font_metrics_t m = {0};
  if (ctx->font && ctx->font->glyph_metrics && glyph) ctx->font->glyph_metrics(ctx->font->user, glyph, &m);
  f32 ic = (ctx->font && ctx->font->italic_corr && glyph) ? ctx->font->italic_corr(ctx->font->user, glyph) : 0.0f;
  ek_ml_push_glyph(ctx, glyph, cp, 0.0f, 0.0f, scale, col, tag);
  b.g1 = ctx->glyph_count;
  b.width = m.advance * scale;
  b.ascent = EK_MAX(m.y1 * scale, 0.0f);
  b.descent = EK_MAX(-m.y0 * scale, 0.0f);
  b.italic = ic * scale;
  return b;
}

static ek_ml_box_t ek_ml_codepoint_box(ek_ml_ctx_t *ctx, u32 cp, ek_ml_env_t env, ek_latex_atom_class_t cls) {
  u32 styled = ek_latex_styled_codepoint(cp, env.font_var);
  u32 g = (ctx->font && ctx->font->glyph_index) ? ctx->font->glyph_index(ctx->font->user, styled) : 0u;
  if (!g && styled != cp && ctx->font && ctx->font->glyph_index) {
    g = ctx->font->glyph_index(ctx->font->user, cp);
  }
  return ek_ml_glyph_box(ctx, g, cp, ek_ml_scale(ctx, env.style), env.color, env.tag, cls);
}

// Builds a vertical stretchy glyph (delimiter, radical, or display operator) of at least target_h ems.
static ek_ml_box_t ek_ml_stretchy_v(ek_ml_ctx_t *ctx, u32 cp, f32 target_h, f32 scale, ek_color_t col, u32 tag,
                                    ek_latex_atom_class_t cls, bool center_on_axis) {
  if (!cp) return ek_ml_empty_box(ctx);
  u32 base_g = (ctx->font && ctx->font->glyph_index) ? ctx->font->glyph_index(ctx->font->user, cp) : 0u;
  if (!base_g) return ek_ml_empty_box(ctx);

  f32 want = target_h / scale;
  ek_latex_font_variant_t vars[EK_LATEX_TS_MAX_VARIANTS];
  u32 vcount = (ctx->font && ctx->font->variants)
      ? ctx->font->variants(ctx->font->user, base_g, true, vars, EK_LATEX_TS_MAX_VARIANTS) : 0u;

  u32 chosen = base_g;
  bool found = false;
  ek_latex_font_metrics_t bm = {0};
  if (ctx->font->glyph_metrics) ctx->font->glyph_metrics(ctx->font->user, base_g, &bm);
  if ((bm.y1 - bm.y0) >= want) {
    found = true;
  } else {
    for (u32 i = 0; i < vcount; i++) {
      chosen = vars[i].glyph;
      if (vars[i].advance >= want) { found = true; break; }
    }
  }

  if (found) {
    ek_ml_box_t b = ek_ml_glyph_box(ctx, chosen, cp, scale, col, tag, cls);
    if (center_on_axis) {
      f32 axis = ctx->mc.axis_height * scale;
      f32 mid = (b.ascent - b.descent) * 0.5f;
      f32 shift = axis - mid;
      ek_ml_shift(ctx, b, 0.0f, shift);
      b.ascent += shift;
      b.descent -= shift;
    }
    return b;
  }

  // Try OpenType MATH vertical glyph assembly.
  ek_latex_font_assembly_t as = {0};
  if (ctx->font && ctx->font->assembly && ctx->font->assembly(ctx->font->user, base_g, true, &as) && as.part_count > 0) {
    f32 min_ov = EK_MAX(ctx->mc.min_connector_overlap, 0.02f);
    // Find minimum repetitions of extender parts to reach `want`.
    u32 reps = 0;
    f32 total_h = 0.0f;
    for (u32 r = 0; r <= 64u; r++) {
      f32 h = 0.0f;
      bool first = true;
      f32 prev_end = 0.0f;
      for (u32 i = 0; i < as.part_count; i++) {
        u32 cnt = as.parts[i].extender ? r : 1u;
        for (u32 k = 0; k < cnt; k++) {
          if (first) {
            h = as.parts[i].full_advance;
            first = false;
          } else {
            f32 ov = EK_MIN(EK_MIN(prev_end, as.parts[i].start_connector), min_ov);
            h += as.parts[i].full_advance - ov;
          }
          prev_end = as.parts[i].end_connector;
        }
      }
      total_h = h;
      reps = r;
      if (h >= want) break;
    }

    ek_ml_box_t b = ek_ml_empty_box(ctx);
    b.cls = cls;
    f32 y_cur = 0.0f;
    bool first = true;
    f32 prev_end = 0.0f;
    f32 max_w = 0.0f;
    f32 min_y = 1e9f, max_y = -1e9f;
    for (u32 i = 0; i < as.part_count; i++) {
      u32 cnt = as.parts[i].extender ? reps : 1u;
      for (u32 k = 0; k < cnt; k++) {
        ek_latex_font_metrics_t pm = {0};
        if (ctx->font->glyph_metrics) ctx->font->glyph_metrics(ctx->font->user, as.parts[i].glyph, &pm);
        if (!first) {
          f32 ov = EK_MIN(EK_MIN(prev_end, as.parts[i].start_connector), min_ov);
          y_cur -= ov;
        }
        // Place part so its bottom aligns with y_cur.
        f32 py = y_cur - pm.y0;
        ek_ml_push_glyph(ctx, as.parts[i].glyph, cp, 0.0f, py * scale, scale, col, tag);
        if (pm.advance > max_w) max_w = pm.advance;
        if (y_cur < min_y) min_y = y_cur;
        if (y_cur + (pm.y1 - pm.y0) > max_y) max_y = y_cur + (pm.y1 - pm.y0);
        y_cur += as.parts[i].full_advance;
        prev_end = as.parts[i].end_connector;
        first = false;
      }
    }
    (void)total_h;
    b.g1 = ctx->glyph_count;
    b.width = max_w * scale;
    b.ascent = max_y * scale;
    b.descent = -min_y * scale;
    b.italic = as.italics_correction * scale;
    if (center_on_axis) {
      f32 axis = ctx->mc.axis_height * scale;
      f32 mid = (b.ascent - b.descent) * 0.5f;
      f32 shift = axis - mid;
      ek_ml_shift(ctx, b, 0.0f, shift);
      b.ascent += shift;
      b.descent -= shift;
    }
    return b;
  }

  // Fallback: largest discrete variant.
  ek_ml_box_t b = ek_ml_glyph_box(ctx, chosen, cp, scale, col, tag, cls);
  if (center_on_axis) {
    f32 axis = ctx->mc.axis_height * scale;
    f32 mid = (b.ascent - b.descent) * 0.5f;
    f32 shift = axis - mid;
    ek_ml_shift(ctx, b, 0.0f, shift);
    b.ascent += shift;
    b.descent -= shift;
  }
  return b;
}

// Horizontal stretchy glyph (\overbrace, \underbrace, \widehat, \widetilde).
static ek_ml_box_t ek_ml_stretchy_h(ek_ml_ctx_t *ctx, u32 cp, f32 target_w, f32 scale, ek_color_t col, u32 tag) {
  u32 base_g = (ctx->font && ctx->font->glyph_index) ? ctx->font->glyph_index(ctx->font->user, cp) : 0u;
  if (!base_g) return ek_ml_empty_box(ctx);
  f32 want = target_w / scale;
  ek_latex_font_variant_t vars[EK_LATEX_TS_MAX_VARIANTS];
  u32 vcount = (ctx->font && ctx->font->variants)
      ? ctx->font->variants(ctx->font->user, base_g, false, vars, EK_LATEX_TS_MAX_VARIANTS) : 0u;

  u32 chosen = base_g;
  bool found = false;
  ek_latex_font_metrics_t bm = {0};
  if (ctx->font->glyph_metrics) ctx->font->glyph_metrics(ctx->font->user, base_g, &bm);
  if (bm.advance >= want) {
    found = true;
  } else {
    for (u32 i = 0; i < vcount; i++) {
      chosen = vars[i].glyph;
      if (vars[i].advance >= want) { found = true; break; }
    }
  }
  if (found) return ek_ml_glyph_box(ctx, chosen, cp, scale, col, tag, EK_LATEX_ATOM_ORD);

  ek_latex_font_assembly_t as = {0};
  if (ctx->font && ctx->font->assembly && ctx->font->assembly(ctx->font->user, base_g, false, &as) && as.part_count > 0) {
    f32 min_ov = EK_MAX(ctx->mc.min_connector_overlap, 0.02f);
    u32 reps = 0;
    for (u32 r = 0; r <= 64u; r++) {
      f32 w = 0.0f;
      bool first = true;
      f32 prev_end = 0.0f;
      for (u32 i = 0; i < as.part_count; i++) {
        u32 cnt = as.parts[i].extender ? r : 1u;
        for (u32 k = 0; k < cnt; k++) {
          if (first) { w = as.parts[i].full_advance; first = false; }
          else w += as.parts[i].full_advance - EK_MIN(EK_MIN(prev_end, as.parts[i].start_connector), min_ov);
          prev_end = as.parts[i].end_connector;
        }
      }
      reps = r;
      if (w >= want) break;
    }
    ek_ml_box_t b = ek_ml_empty_box(ctx);
    f32 x_cur = 0.0f, min_y = 1e9f, max_y = -1e9f, prev_end = 0.0f;
    bool first = true;
    for (u32 i = 0; i < as.part_count; i++) {
      u32 cnt = as.parts[i].extender ? reps : 1u;
      for (u32 k = 0; k < cnt; k++) {
        ek_latex_font_metrics_t pm = {0};
        if (ctx->font->glyph_metrics) ctx->font->glyph_metrics(ctx->font->user, as.parts[i].glyph, &pm);
        if (!first) x_cur -= EK_MIN(EK_MIN(prev_end, as.parts[i].start_connector), min_ov);
        ek_ml_push_glyph(ctx, as.parts[i].glyph, cp, x_cur * scale, 0.0f, scale, col, tag);
        if (pm.y0 < min_y) min_y = pm.y0;
        if (pm.y1 > max_y) max_y = pm.y1;
        x_cur += as.parts[i].full_advance;
        prev_end = as.parts[i].end_connector;
        first = false;
      }
    }
    b.g1 = ctx->glyph_count;
    b.width = x_cur * scale;
    b.ascent = EK_MAX(max_y * scale, 0.0f);
    b.descent = EK_MAX(-min_y * scale, 0.0f);
    return b;
  }
  return ek_ml_glyph_box(ctx, chosen, cp, scale, col, tag, EK_LATEX_ATOM_ORD);
}

static ek_ml_box_t ek_ml_layout_node(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env);

static ek_ml_box_t ek_ml_layout_text_run(ek_ml_ctx_t *ctx, sp_str_t s, ek_ml_env_t env, ek_latex_atom_class_t cls) {
  ek_ml_box_t b = ek_ml_empty_box(ctx);
  b.cls = cls;
  f32 x = 0.0f, asc = 0.0f, desc = 0.0f;
  f32 sc = ek_ml_scale(ctx, env.style);
  u32 pos = 0;
  while (pos < s.len) {
    u8 b0 = (u8)s.data[pos++];
    u32 cp = b0;
    if (b0 >= 0x80u) {
      u32 extra = ((b0 & 0xE0u) == 0xC0u) ? 1u : (((b0 & 0xF0u) == 0xE0u) ? 2u : 3u);
      cp = (b0 & (0x3Fu >> extra));
      for (u32 i = 0; i < extra && pos < s.len; i++) cp = (cp << 6) | ((u8)s.data[pos++] & 0x3Fu);
    }
    if (cp == ' ') {
      x += 0.28f * sc;
      continue;
    }
    ek_ml_box_t gb = ek_ml_codepoint_box(ctx, cp, env, cls);
    ek_ml_shift(ctx, gb, x, 0.0f);
    x += gb.width;
    if (gb.ascent > asc) asc = gb.ascent;
    if (gb.descent > desc) desc = gb.descent;
  }
  b.g1 = ctx->glyph_count;
  b.r1 = ctx->rule_count;
  b.width = x;
  b.ascent = asc;
  b.descent = desc;
  return b;
}

static ek_ml_box_t ek_ml_layout_row(ek_ml_ctx_t *ctx, const ek_latex_node_t *head, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  f32 x = 0.0f, asc = 0.0f, desc = 0.0f;
  ek_latex_atom_class_t prev_cls = EK_LATEX_ATOM_OPEN; // forces leading +/- to be unary ORD
  bool has_prev = false;

  for (const ek_latex_node_t *cur = head; cur; cur = cur->next) {
    // Group-scoped switches
    if (cur->kind == EK_LATEX_NODE_STYLE) { env.style = (ek_latex_tex_style_t)cur->subkind; continue; }
    if (cur->kind == EK_LATEX_NODE_COLOR && cur->flag) { env.color = cur->color; continue; }
    if (cur->kind == EK_LATEX_NODE_SPACE) {
      x += cur->value * ek_ml_scale(ctx, env.style);
      continue;
    }

    ek_latex_atom_class_t cls = cur->cls;
    // TeX Rule 5: Bin at start or after Bin/Op/Rel/Open/Punct becomes Ord (unary minus).
    if (cls == EK_LATEX_ATOM_BIN) {
      bool unary = !has_prev || prev_cls == EK_LATEX_ATOM_BIN || prev_cls == EK_LATEX_ATOM_OP ||
                   prev_cls == EK_LATEX_ATOM_REL || prev_cls == EK_LATEX_ATOM_OPEN || prev_cls == EK_LATEX_ATOM_PUNCT;
      if (!unary && cur->next) {
        ek_latex_atom_class_t nc = cur->next->cls;
        if (nc == EK_LATEX_ATOM_REL || nc == EK_LATEX_ATOM_CLOSE || nc == EK_LATEX_ATOM_PUNCT) unary = true;
      }
      if (unary) cls = EK_LATEX_ATOM_ORD;
    }

    if (has_prev) {
      x += ek_ml_atom_space(prev_cls, cls, env.style) * ek_ml_scale(ctx, env.style);
    }

    ek_ml_box_t cb = ek_ml_layout_node(ctx, cur, env);
    ek_ml_shift(ctx, cb, x, 0.0f);
    x += cb.width;
    if (cb.ascent > asc) asc = cb.ascent;
    if (cb.descent > desc) desc = cb.descent;
    prev_cls = cls;
    has_prev = true;
  }

  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  out.width = x;
  out.ascent = asc;
  out.descent = desc;
  out.cls = has_prev ? prev_cls : EK_LATEX_ATOM_ORD;
  return out;
}

static ek_ml_box_t ek_ml_layout_scripts(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = n->cls;
  f32 sc = ek_ml_scale(ctx, env.style);
  const ek_latex_font_constants_t *mc = &ctx->mc;

  ek_ml_box_t base = ek_ml_layout_node(ctx, n->child, env);
  ek_ml_env_t sup_env = env;
  sup_env.style = ek_ml_script_style(env.style);
  ek_ml_env_t sub_env = sup_env;
  sub_env.cramped = true;

  bool has_sup = n->second != NULL;
  bool has_sub = n->third != NULL;
  ek_ml_box_t sup = has_sup ? ek_ml_layout_node(ctx, n->second, sup_env) : ek_ml_empty_box(ctx);
  ek_ml_box_t sub = has_sub ? ek_ml_layout_node(ctx, n->third, sub_env) : ek_ml_empty_box(ctx);

  // Display limits above/below?
  bool do_limits = false;
  if (n->cls == EK_LATEX_ATOM_OP) {
    ek_latex_limits_t lim = (ek_latex_limits_t)n->subkind;
    if (lim == EK_LATEX_LIMITS_ON) do_limits = true;
    else if (lim == EK_LATEX_LIMITS_AUTO && env.style == EK_LATEX_STYLE_D && n->flag) do_limits = true;
  }

  if (do_limits) {
    f32 w = EK_MAX(base.width, EK_MAX(sup.width, sub.width));
    f32 asc = base.ascent, desc = base.descent;
    ek_ml_shift(ctx, base, (w - base.width) * 0.5f, 0.0f);
    if (has_sup) {
      f32 gap = EK_MAX(mc->upper_limit_gap_min * sc, mc->upper_limit_baseline_rise_min * sc - sup.descent);
      f32 dy = base.ascent + gap + sup.descent;
      ek_ml_shift(ctx, sup, (w - sup.width) * 0.5f + base.italic * 0.5f, dy);
      asc = EK_MAX(asc, dy + sup.ascent);
    }
    if (has_sub) {
      f32 gap = EK_MAX(mc->lower_limit_gap_min * sc, mc->lower_limit_baseline_drop_min * sc - sub.ascent);
      f32 dy = -(base.descent + gap + sub.ascent);
      ek_ml_shift(ctx, sub, (w - sub.width) * 0.5f - base.italic * 0.5f, dy);
      desc = EK_MAX(desc, -dy + sub.descent);
    }
    out.g1 = ctx->glyph_count;
    out.r1 = ctx->rule_count;
    out.width = w;
    out.ascent = asc;
    out.descent = desc;
    return out;
  }

  // Standard right-side scripts (TeX Rule 18 + OpenType MATH).
  bool single_char = n->child && n->child->kind == EK_LATEX_NODE_SYMBOL && n->child->cls != EK_LATEX_ATOM_OP;
  f32 u = single_char ? 0.0f : EK_MAX(base.ascent - mc->superscript_baseline_drop_max * sc, 0.0f);
  f32 v = single_char ? 0.0f : EK_MAX(base.descent + mc->subscript_baseline_drop_min * sc, 0.0f);

  if (has_sup) {
    f32 p = (env.cramped ? mc->superscript_shift_up_cramped : mc->superscript_shift_up) * sc;
    u = EK_MAX(u, EK_MAX(p, sup.descent + mc->superscript_bottom_min * sc));
  }
  if (has_sub) {
    v = EK_MAX(v, EK_MAX(mc->subscript_shift_down * sc, sub.ascent - mc->subscript_top_max * sc));
  }
  if (has_sup && has_sub) {
    f32 gap = (u - sup.descent) - (sub.ascent - v);
    f32 min_gap = mc->sub_superscript_gap_min * sc;
    if (gap < min_gap) {
      v += min_gap - gap;
      f32 psi = mc->superscript_bottom_max_with_sub * sc - (u - sup.descent);
      if (psi > 0.0f) { u += psi; v -= psi; }
    }
  }

  f32 sup_x = base.width + base.italic;
  f32 sub_x = base.width;
  if (n->child && n->child->cls == EK_LATEX_ATOM_OP) {
    // Integral signs tuck subscript left by italic correction
    sub_x = EK_MAX(base.width - base.italic * 0.6f, base.width * 0.5f);
  }
  if (has_sup) ek_ml_shift(ctx, sup, sup_x, u);
  if (has_sub) ek_ml_shift(ctx, sub, sub_x, -v);

  f32 right = base.width;
  if (has_sup) right = EK_MAX(right, sup_x + sup.width + mc->space_after_script * sc);
  if (has_sub) right = EK_MAX(right, sub_x + sub.width + mc->space_after_script * sc);

  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  out.width = right;
  out.ascent = EK_MAX(base.ascent, has_sup ? u + sup.ascent : 0.0f);
  out.descent = EK_MAX(base.descent, has_sub ? v + sub.descent : 0.0f);
  return out;
}

static ek_ml_box_t ek_ml_layout_frac(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = EK_LATEX_ATOM_INNER;
  if (n->subkind == 1u) env.style = EK_LATEX_STYLE_D;
  else if (n->subkind == 2u) env.style = EK_LATEX_STYLE_T;

  f32 sc = ek_ml_scale(ctx, env.style);
  const ek_latex_font_constants_t *mc = &ctx->mc;
  bool disp = env.style == EK_LATEX_STYLE_D;
  bool binom = n->flag;

  ek_ml_env_t num_env = env;
  num_env.style = ek_ml_frac_style(env.style);
  ek_ml_env_t den_env = num_env;
  den_env.cramped = true;

  ek_ml_box_t num = ek_ml_layout_node(ctx, n->child, num_env);
  ek_ml_box_t den = ek_ml_layout_node(ctx, n->second, den_env);

  f32 axis = mc->axis_height * sc;
  f32 theta = binom ? 0.0f : mc->fraction_rule_thickness * sc;
  f32 u = (binom ? (disp ? mc->stack_top_display_shift_up : mc->stack_top_shift_up)
                 : (disp ? mc->fraction_num_display_shift_up : mc->fraction_num_shift_up)) * sc;
  f32 v = (binom ? (disp ? mc->stack_bottom_display_shift_down : mc->stack_bottom_shift_down)
                 : (disp ? mc->fraction_denom_display_shift_down : mc->fraction_denom_shift_down)) * sc;

  if (!binom) {
    f32 num_gap = (disp ? mc->fraction_num_display_gap_min : mc->fraction_num_gap_min) * sc;
    f32 den_gap = (disp ? mc->fraction_denom_display_gap_min : mc->fraction_denom_gap_min) * sc;
    if ((u - num.descent) - (axis + 0.5f * theta) < num_gap) {
      u = axis + 0.5f * theta + num_gap + num.descent;
    }
    if ((axis - 0.5f * theta) - (den.ascent - v) < den_gap) {
      v = -(axis - 0.5f * theta - den_gap - den.ascent);
    }
  } else {
    f32 gap = (disp ? mc->stack_display_gap_min : mc->stack_gap_min) * sc;
    f32 cur = (u - num.descent) - (den.ascent - v);
    if (cur < gap) {
      f32 add = (gap - cur) * 0.5f;
      u += add;
      v += add;
    }
  }

  f32 body_w = EK_MAX(num.width, den.width);
  f32 pad = binom ? 0.04f * sc : 0.08f * sc;
  f32 x_off = pad;
  if (binom) {
    f32 total_h = (u + num.ascent) + (v + den.descent);
    ek_ml_box_t ldel = ek_ml_stretchy_v(ctx, '(', total_h, sc, env.color, env.tag, EK_LATEX_ATOM_OPEN, true);
    x_off = ldel.width + pad;
    ek_ml_shift(ctx, num, x_off + (body_w - num.width) * 0.5f, u);
    ek_ml_shift(ctx, den, x_off + (body_w - den.width) * 0.5f, -v);
    ek_ml_box_t rdel = ek_ml_stretchy_v(ctx, ')', total_h, sc, env.color, env.tag, EK_LATEX_ATOM_CLOSE, true);
    ek_ml_shift(ctx, rdel, x_off + body_w + pad, 0.0f);
    out.width = x_off + body_w + pad + rdel.width;
    out.ascent = EK_MAX(EK_MAX(u + num.ascent, ldel.ascent), rdel.ascent);
    out.descent = EK_MAX(EK_MAX(v + den.descent, ldel.descent), rdel.descent);
  } else {
    ek_ml_shift(ctx, num, x_off + (body_w - num.width) * 0.5f, u);
    ek_ml_shift(ctx, den, x_off + (body_w - den.width) * 0.5f, -v);
    ek_ml_push_rule(ctx, pad, axis - 0.5f * theta, body_w, theta, env.color, env.tag);
    out.width = body_w + pad * 2.0f;
    out.ascent = u + num.ascent;
    out.descent = v + den.descent;
  }
  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  return out;
}

static ek_ml_box_t ek_ml_layout_radical(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = EK_LATEX_ATOM_ORD;
  f32 sc = ek_ml_scale(ctx, env.style);
  const ek_latex_font_constants_t *mc = &ctx->mc;

  ek_ml_env_t body_env = env;
  body_env.cramped = true;
  ek_ml_box_t body = ek_ml_layout_node(ctx, n->child, body_env);

  f32 theta = mc->radical_rule_thickness * sc;
  f32 phi = (env.style == EK_LATEX_STYLE_D ? mc->radical_display_vertical_gap : mc->radical_vertical_gap) * sc;
  f32 clear = phi + 0.25f * theta;
  f32 want_h = body.ascent + body.descent + clear + theta;
  ek_ml_box_t rad = ek_ml_stretchy_v(ctx, 0x221Au, want_h, sc, env.color, env.tag, EK_LATEX_ATOM_ORD, false);

  // Align radical top with body.ascent + clear + theta.
  f32 rad_h = rad.ascent + rad.descent;
  f32 extra = EK_MAX(rad_h - (body.ascent + body.descent + clear + theta), 0.0f);
  f32 rule_top = body.ascent + clear + theta + extra * 0.5f;
  f32 rad_shift = rule_top - rad.ascent;
  ek_ml_shift(ctx, rad, 0.0f, rad_shift);
  rad.ascent += rad_shift;
  rad.descent -= rad_shift;

  f32 x_start = 0.0f;
  f32 deg_asc = 0.0f;
  if (n->second) {
    ek_ml_env_t deg_env = env;
    deg_env.style = EK_LATEX_STYLE_SS;
    ek_ml_box_t deg = ek_ml_layout_node(ctx, n->second, deg_env);
    f32 before = mc->radical_kern_before_degree * sc;
    f32 after = mc->radical_kern_after_degree * sc;
    f32 raise = (rad.ascent + rad.descent) * mc->radical_degree_bottom_raise - rad.descent;
    f32 deg_x = before;
    x_start = EK_MAX(before + deg.width + after, 0.0f);
    ek_ml_shift(ctx, deg, deg_x, raise + deg.descent);
    ek_ml_shift(ctx, rad, x_start, 0.0f);
    deg_asc = raise + deg.descent + deg.ascent;
  }

  f32 body_x = x_start + rad.width;
  ek_ml_shift(ctx, body, body_x, 0.0f);
  // The bar starts where the sign's ink ends (its top stroke meets it there),
  // which can be short of its advance: from there, seen at any zoom, they join.
  f32 ink_right = rad.width;
  if (ctx->font && ctx->font->glyph_metrics && rad.g1 > rad.g0) {
    ink_right = 0.0f;
    for (u32 i = rad.g0; i < rad.g1; i++) {
      ek_latex_font_metrics_t gm = {0};
      ctx->font->glyph_metrics(ctx->font->user, ctx->glyphs[i].glyph, &gm);
      ink_right = EK_MAX(ink_right, ctx->glyphs[i].x - x_start + gm.x1 * ctx->glyphs[i].scale);
    }
    ink_right = EK_MIN(ink_right, rad.width);
  }
  f32 overlap = 0.02f * sc; // a little under the sign's end: no seam
  f32 bar_x = x_start + ink_right - overlap;
  ek_ml_push_rule(ctx, bar_x, rule_top - theta, body_x + body.width + 0.04f * sc - bar_x, theta, env.color, env.tag);

  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  out.width = body_x + body.width + 0.06f * sc;
  out.ascent = EK_MAX(EK_MAX(rule_top + mc->radical_extra_ascender * sc, rad.ascent), deg_asc);
  out.descent = EK_MAX(body.descent, rad.descent);
  return out;
}

static ek_ml_box_t ek_ml_layout_delim(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = EK_LATEX_ATOM_INNER;
  f32 sc = ek_ml_scale(ctx, env.style);
  f32 axis = ctx->mc.axis_height * sc;

  ek_ml_box_t body = ek_ml_layout_node(ctx, n->child, env);
  f32 half = EK_MAX(body.ascent - axis, body.descent + axis);
  f32 target_h = EK_MAX(half * 2.0f * 0.92f, 0.95f * sc);

  ek_ml_box_t ldel = ek_ml_stretchy_v(ctx, n->codepoint, target_h, sc, env.color, env.tag, EK_LATEX_ATOM_OPEN, true);
  ek_ml_shift(ctx, body, ldel.width, 0.0f);
  ek_ml_box_t rdel = ek_ml_stretchy_v(ctx, n->codepoint2, target_h, sc, env.color, env.tag, EK_LATEX_ATOM_CLOSE, true);
  ek_ml_shift(ctx, rdel, ldel.width + body.width, 0.0f);

  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  out.width = ldel.width + body.width + rdel.width;
  out.ascent = EK_MAX(body.ascent, EK_MAX(ldel.ascent, rdel.ascent));
  out.descent = EK_MAX(body.descent, EK_MAX(ldel.descent, rdel.descent));
  return out;
}

static ek_ml_box_t ek_ml_layout_accent(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = EK_LATEX_ATOM_ORD;
  f32 sc = ek_ml_scale(ctx, env.style);
  ek_ml_env_t base_env = env;
  base_env.cramped = true;
  ek_ml_box_t base = ek_ml_layout_node(ctx, n->child, base_env);

  // Pick accent anchor x from OpenType MathTopAccentAttachment if base is a single glyph.
  f32 anchor_x = base.width * 0.5f;
  if (base.g1 - base.g0 == 1u && ctx->font && ctx->font->accent_x) {
    f32 ax = 0.0f;
    if (ctx->font->accent_x(ctx->font->user, ctx->glyphs[base.g0].glyph, &ax)) anchor_x = ax * sc;
  }

  ek_ml_box_t acc = n->flag
      ? ek_ml_stretchy_h(ctx, n->codepoint, base.width, sc, env.color, env.tag)
      : ek_ml_codepoint_box(ctx, n->codepoint, env, EK_LATEX_ATOM_ORD);

  // Determine accent's ink box to position it cleanly above the base.
  f32 acc_x0 = 0.0f, acc_x1 = acc.width, acc_y0 = 0.0f;
  if (acc.g1 - acc.g0 == 1u && ctx->font && ctx->font->glyph_metrics) {
    ek_latex_font_metrics_t am = {0};
    ctx->font->glyph_metrics(ctx->font->user, ctx->glyphs[acc.g0].glyph, &am);
    acc_x0 = am.x0 * sc;
    acc_x1 = am.x1 * sc;
    acc_y0 = am.y0 * sc;
  }
  f32 acc_mid = (acc_x0 + acc_x1) * 0.5f;
  f32 target_y = EK_MAX(base.ascent, ctx->mc.accent_base_height * sc) + 0.04f * sc;
  f32 dy = target_y - acc_y0;
  ek_ml_shift(ctx, acc, anchor_x - acc_mid, dy);

  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  out.width = EK_MAX(base.width, acc.width);
  out.ascent = EK_MAX(base.ascent, acc.ascent + dy);
  out.descent = base.descent;
  return out;
}

static ek_ml_box_t ek_ml_layout_overunder(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = n->cls;
  f32 sc = ek_ml_scale(ctx, env.style);
  const ek_latex_font_constants_t *mc = &ctx->mc;
  ek_latex_overunder_kind_t k = (ek_latex_overunder_kind_t)n->subkind;

  ek_ml_env_t b_env = env;
  if (k == EK_LATEX_OU_OVERLINE) b_env.cramped = true;
  ek_ml_box_t base = ek_ml_layout_node(ctx, n->child, b_env);

  if (k == EK_LATEX_OU_OVERLINE) {
    f32 gap = mc->overbar_vertical_gap * sc, th = mc->overbar_rule_thickness * sc;
    ek_ml_push_rule(ctx, 0.0f, base.ascent + gap, base.width, th, env.color, env.tag);
    out.width = base.width;
    out.ascent = base.ascent + gap + th + mc->overbar_extra_ascender * sc;
    out.descent = base.descent;
  } else if (k == EK_LATEX_OU_UNDERLINE) {
    f32 gap = mc->underbar_vertical_gap * sc, th = mc->underbar_rule_thickness * sc;
    ek_ml_push_rule(ctx, 0.0f, -(base.descent + gap + th), base.width, th, env.color, env.tag);
    out.width = base.width;
    out.ascent = base.ascent;
    out.descent = base.descent + gap + th + mc->underbar_extra_descender * sc;
  } else if (k == EK_LATEX_OU_OVERBRACE || k == EK_LATEX_OU_UNDERBRACE) {
    u32 bcp = k == EK_LATEX_OU_OVERBRACE ? 0x23DEu : 0x23DFu;
    ek_ml_box_t brace = ek_ml_stretchy_h(ctx, bcp, base.width, sc, env.color, env.tag);
    f32 w = EK_MAX(base.width, brace.width);
    ek_ml_shift(ctx, base, (w - base.width) * 0.5f, 0.0f);
    f32 gap = 0.08f * sc;
    if (k == EK_LATEX_OU_OVERBRACE) {
      f32 dy = base.ascent + gap + brace.descent;
      ek_ml_shift(ctx, brace, (w - brace.width) * 0.5f, dy);
      out.ascent = dy + brace.ascent;
      out.descent = base.descent;
    } else {
      f32 dy = -(base.descent + gap + brace.ascent);
      ek_ml_shift(ctx, brace, (w - brace.width) * 0.5f, dy);
      out.ascent = base.ascent;
      out.descent = -dy + brace.descent;
    }
    out.width = w;
  } else {
    // \overset / \underset
    ek_ml_env_t a_env = env;
    a_env.style = ek_ml_script_style(env.style);
    ek_ml_box_t ann = ek_ml_layout_node(ctx, n->second, a_env);
    f32 w = EK_MAX(base.width, ann.width);
    ek_ml_shift(ctx, base, (w - base.width) * 0.5f, 0.0f);
    f32 gap = 0.14f * sc;
    if (k == EK_LATEX_OU_OVERSET) {
      f32 dy = base.ascent + gap + ann.descent;
      ek_ml_shift(ctx, ann, (w - ann.width) * 0.5f, dy);
      out.ascent = dy + ann.ascent;
      out.descent = base.descent;
    } else {
      f32 dy = -(base.descent + gap + ann.ascent);
      ek_ml_shift(ctx, ann, (w - ann.width) * 0.5f, dy);
      out.ascent = base.ascent;
      out.descent = -dy + ann.descent;
    }
    out.width = w;
  }
  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  return out;
}

static ek_ml_box_t ek_ml_layout_array(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  ek_ml_box_t out = ek_ml_empty_box(ctx);
  out.cls = EK_LATEX_ATOM_INNER;
  if (!n->rows || !n->cols) return out;

  f32 sc = ek_ml_scale(ctx, env.style);
  ek_latex_array_kind_t ak = (ek_latex_array_kind_t)n->subkind;
  ek_ml_env_t cell_env = env;
  if (ak != EK_LATEX_ARRAY_ALIGNED) cell_env.style = EK_LATEX_STYLE_T;

  u32 total = n->rows * n->cols;
  ek_temp_t temp = ek_scratch_begin(ctx->arena);
  ek_ml_box_t *boxes = EK_PUSH_ARRAY(temp.arena, ek_ml_box_t, total);
  f32 *col_w = EK_PUSH_ARRAY(temp.arena, f32, n->cols);
  f32 *row_a = EK_PUSH_ARRAY(temp.arena, f32, n->rows);
  f32 *row_d = EK_PUSH_ARRAY(temp.arena, f32, n->rows);

  for (u32 r = 0; r < n->rows; r++) {
    row_a[r] = 0.72f * sc;
    row_d[r] = 0.28f * sc;
    for (u32 c = 0; c < n->cols; c++) {
      ek_latex_node_t *cell = n->cells[r * n->cols + c];
      ek_ml_box_t b = cell ? ek_ml_layout_node(ctx, cell, cell_env) : ek_ml_empty_box(ctx);
      boxes[r * n->cols + c] = b;
      if (b.width > col_w[c]) col_w[c] = b.width;
      if (b.ascent > row_a[r]) row_a[r] = b.ascent;
      if (b.descent > row_d[r]) row_d[r] = b.descent;
    }
  }

  f32 col_gap = (ak == EK_LATEX_ARRAY_ALIGNED ? 0.15f : 0.85f) * sc;
  f32 row_gap = 0.30f * sc;
  f32 grid_h = 0.0f;
  for (u32 r = 0; r < n->rows; r++) {
    grid_h += row_a[r] + row_d[r];
    if (r + 1u < n->rows) grid_h += row_gap;
  }
  f32 grid_w = 0.0f;
  for (u32 c = 0; c < n->cols; c++) {
    grid_w += col_w[c];
    if (c + 1u < n->cols) grid_w += (ak == EK_LATEX_ARRAY_ALIGNED && (c & 1u)) ? 1.2f * sc : col_gap;
  }

  // Center grid vertically on math axis.
  f32 axis = ctx->mc.axis_height * sc;
  f32 y_top = axis + grid_h * 0.5f;

  u32 lcp = 0, rcp = 0;
  switch (ak) {
    case EK_LATEX_ARRAY_PMATRIX:  lcp = '('; rcp = ')'; break;
    case EK_LATEX_ARRAY_BMATRIX:  lcp = '['; rcp = ']'; break;
    case EK_LATEX_ARRAY_BRMATRIX: lcp = '{'; rcp = '}'; break;
    case EK_LATEX_ARRAY_VMATRIX:  lcp = '|'; rcp = '|'; break;
    case EK_LATEX_ARRAY_DVMATRIX: lcp = 0x2016u; rcp = 0x2016u; break;
    case EK_LATEX_ARRAY_CASES:    lcp = '{'; rcp = 0;   break;
    default: break;
  }

  f32 pad = (lcp || rcp) ? 0.12f * sc : 0.0f;
  ek_ml_box_t ldel = lcp ? ek_ml_stretchy_v(ctx, lcp, grid_h + 0.12f * sc, sc, env.color, env.tag, EK_LATEX_ATOM_OPEN, true)
                         : ek_ml_empty_box(ctx);
  f32 x_origin = ldel.width + pad;

  f32 y_cur = y_top;
  for (u32 r = 0; r < n->rows; r++) {
    f32 baseline = y_cur - row_a[r];
    f32 x_cur = x_origin;
    for (u32 c = 0; c < n->cols; c++) {
      ek_ml_box_t b = boxes[r * n->cols + c];
      f32 dx = 0.0f;
      if (ak == EK_LATEX_ARRAY_CASES) dx = 0.0f; // left-aligned
      else if (ak == EK_LATEX_ARRAY_ALIGNED) dx = (c & 1u) ? 0.0f : (col_w[c] - b.width); // R L R L
      else dx = (col_w[c] - b.width) * 0.5f; // centered
      ek_ml_shift(ctx, b, x_cur + dx, baseline);
      x_cur += col_w[c] + ((ak == EK_LATEX_ARRAY_ALIGNED && (c & 1u)) ? 1.2f * sc : col_gap);
    }
    y_cur -= row_a[r] + row_d[r] + row_gap;
  }

  ek_ml_box_t rdel = rcp ? ek_ml_stretchy_v(ctx, rcp, grid_h + 0.12f * sc, sc, env.color, env.tag, EK_LATEX_ATOM_CLOSE, true)
                         : ek_ml_empty_box(ctx);
  ek_ml_shift(ctx, rdel, x_origin + grid_w + pad, 0.0f);

  ek_temp_end(temp);
  out.g1 = ctx->glyph_count;
  out.r1 = ctx->rule_count;
  out.width = x_origin + grid_w + pad + rdel.width;
  out.ascent = EK_MAX(y_top, EK_MAX(ldel.ascent, rdel.ascent));
  out.descent = EK_MAX(grid_h - y_top, EK_MAX(ldel.descent, rdel.descent));
  return out;
}

static ek_ml_box_t ek_ml_layout_node(ek_ml_ctx_t *ctx, const ek_latex_node_t *n, ek_ml_env_t env) {
  if (!n) return ek_ml_empty_box(ctx);
  f32 sc = ek_ml_scale(ctx, env.style);
  switch (n->kind) {
    case EK_LATEX_NODE_ROW:
      return ek_ml_layout_row(ctx, n->child, env);
    case EK_LATEX_NODE_SYMBOL: {
      if (n->cls == EK_LATEX_ATOM_OP && env.style == EK_LATEX_STYLE_D) {
        return ek_ml_stretchy_v(ctx, n->codepoint, ctx->mc.display_operator_min_height * sc, sc, env.color, env.tag,
                                EK_LATEX_ATOM_OP, true);
      }
      return ek_ml_codepoint_box(ctx, n->codepoint, env, n->cls);
    }
    case EK_LATEX_NODE_OP_WORD: {
      ek_ml_env_t op_env = env;
      op_env.font_var = EK_LATEX_FONT_RM;
      return ek_ml_layout_text_run(ctx, n->text, op_env, EK_LATEX_ATOM_OP);
    }
    case EK_LATEX_NODE_TEXT: {
      ek_ml_env_t t_env = env;
      t_env.font_var = (ek_latex_font_variant_e)n->subkind;
      return ek_ml_layout_text_run(ctx, n->text, t_env, EK_LATEX_ATOM_ORD);
    }
    case EK_LATEX_NODE_SCRIPTS:
      return ek_ml_layout_scripts(ctx, n, env);
    case EK_LATEX_NODE_FRAC:
      return ek_ml_layout_frac(ctx, n, env);
    case EK_LATEX_NODE_RADICAL:
      return ek_ml_layout_radical(ctx, n, env);
    case EK_LATEX_NODE_DELIM:
      return ek_ml_layout_delim(ctx, n, env);
    case EK_LATEX_NODE_SIZED_DELIM:
      return ek_ml_stretchy_v(ctx, n->codepoint, n->value * sc, sc, env.color, env.tag, n->cls, true);
    case EK_LATEX_NODE_ACCENT:
      return ek_ml_layout_accent(ctx, n, env);
    case EK_LATEX_NODE_OVERUNDER:
      return ek_ml_layout_overunder(ctx, n, env);
    case EK_LATEX_NODE_ARRAY:
      return ek_ml_layout_array(ctx, n, env);
    case EK_LATEX_NODE_FONT: {
      ek_ml_env_t f_env = env;
      f_env.font_var = (ek_latex_font_variant_e)n->subkind;
      return ek_ml_layout_node(ctx, n->child, f_env);
    }
    case EK_LATEX_NODE_COLOR: {
      ek_ml_env_t c_env = env;
      c_env.color = n->color;
      return ek_ml_layout_node(ctx, n->child, c_env);
    }
    case EK_LATEX_NODE_TAG: {
      ek_ml_env_t t_env = env;
      t_env.tag = n->tag;
      return ek_ml_layout_node(ctx, n->child, t_env);
    }
    case EK_LATEX_NODE_SPACE:
    case EK_LATEX_NODE_STYLE:
      return ek_ml_empty_box(ctx);
  }
  return ek_ml_empty_box(ctx);
}

ek_latex_layout_t ek_latex_layout_ast(ek_arena_t *arena, const ek_latex_font_iface_t *font, const ek_latex_node_t *root,
                                    bool display_style, ek_color_t default_color) {
  ek_latex_layout_t out = {0};
  if (!arena || !font || !root) return out;
  if (!default_color.r && !default_color.g && !default_color.b && !default_color.a) default_color = EK_WHITE;

  ek_temp_t temp = ek_scratch_begin(arena);
  u32 gcap = 2048u, rcap = 256u;
  ek_ml_ctx_t ctx = {
    .arena = temp.arena,
    .font = font,
    .mc = font->consts.axis_height > 0.0f ? font->consts : ek_latex_default_constants(),
    .glyphs = EK_PUSH_ARRAY(temp.arena, ek_latex_glyph_t, gcap),
    .glyph_cap = gcap,
    .rules = EK_PUSH_ARRAY(temp.arena, ek_latex_rule_t, rcap),
    .rule_cap = rcap,
  };
  ek_ml_env_t env = {
    .style = display_style ? EK_LATEX_STYLE_D : EK_LATEX_STYLE_T,
    .font_var = EK_LATEX_FONT_DEFAULT,
    .color = default_color,
  };
  ek_ml_box_t box = ek_ml_layout_node(&ctx, root, env);

  // Copy to caller's arena and flip y from y-up (TeX) to y-down (screen).
  out.width = box.width;
  out.ascent = EK_MAX(box.ascent, 0.72f);
  out.descent = EK_MAX(box.descent, 0.22f);
  out.glyph_count = ctx.glyph_count;
  out.rule_count = ctx.rule_count;
  if (ctx.glyph_count) {
    out.glyphs = EK_PUSH_ARRAY(arena, ek_latex_glyph_t, ctx.glyph_count);
    for (u32 i = 0; i < ctx.glyph_count; i++) {
      out.glyphs[i] = ctx.glyphs[i];
      out.glyphs[i].y = -ctx.glyphs[i].y;
    }
  }
  if (ctx.rule_count) {
    out.rules = EK_PUSH_ARRAY(arena, ek_latex_rule_t, ctx.rule_count);
    for (u32 i = 0; i < ctx.rule_count; i++) {
      out.rules[i] = ctx.rules[i];
      // Rule y was bottom in y-up -> top in y-down is -(y_bottom + h).
      out.rules[i].y = -(ctx.rules[i].y + ctx.rules[i].h);
    }
  }
  ek_temp_end(temp);
  return out;
}

ek_latex_layout_t ek_latex_typeset(ek_arena_t *arena, const ek_latex_font_iface_t *font, sp_str_t tex,
                                 bool display_style, ek_color_t default_color) {
  if (!arena || !font) return (ek_latex_layout_t){0};
  ek_temp_t temp = ek_scratch_begin(arena);
  sp_str_t err = {0};
  ek_latex_node_t *ast = ek_latex_parse(temp.arena, tex, &err);
  if (ast) {
    ek_latex_layout_t layout = ek_latex_layout_ast(arena, font, ast, display_style, default_color);
    ek_temp_end(temp);
    return layout;
  }
  // Parse error: render the raw TeX string in red so live editors never break.
  ek_latex_node_t err_node = {
    .kind = EK_LATEX_NODE_TEXT,
    .cls = EK_LATEX_ATOM_ORD,
    .text = tex,
    .subkind = EK_LATEX_FONT_TT,
  };
  ek_latex_layout_t layout = ek_latex_layout_ast(arena, font, &err_node, false, EK_COLOR(0xFC, 0x55, 0x55, 255));
  layout.error = true;
  layout.error_msg = err;
  ek_temp_end(temp);
  return layout;
}

// ---------------------------------------------------------------------------
// Formula morph glyph matching (\ek{key} tags first, then LCS on glyph/codepoint).

ek_latex_morph_plan_t ek_latex_morph_match(ek_arena_t *arena, const ek_latex_layout_t *from, const ek_latex_layout_t *to) {
  ek_latex_morph_plan_t plan = {0};
  if (!arena || !from || !to) return plan;
  u32 n = from->glyph_count, m = to->glyph_count;
  if (!n && !m) return plan;

  ek_temp_t temp = ek_scratch_begin(arena);
  s32 *match_from = EK_PUSH_ARRAY(temp.arena, s32, n ? n : 1u);
  s32 *match_to   = EK_PUSH_ARRAY(temp.arena, s32, m ? m : 1u);
  for (u32 i = 0; i < n; i++) match_from[i] = -1;
  for (u32 j = 0; j < m; j++) match_to[j] = -1;

  // Pass 1: pair glyphs sharing a non-zero \ek{key} tag (prefer matching codepoint inside tag, then order).
  for (u32 i = 0; i < n; i++) {
    u32 tag = from->glyphs[i].tag;
    if (!tag) continue;
    s32 best = -1;
    for (u32 j = 0; j < m; j++) {
      if (match_to[j] >= 0 || to->glyphs[j].tag != tag) continue;
      if (to->glyphs[j].codepoint == from->glyphs[i].codepoint) { best = (s32)j; break; }
      if (best < 0) best = (s32)j;
    }
    if (best >= 0) {
      match_from[i] = best;
      match_to[best] = (s32)i;
    }
  }

  // Pass 2: collect remaining unmatched indices and run LCS on (glyph, codepoint).
  u32 *ua = EK_PUSH_ARRAY(temp.arena, u32, n ? n : 1u);
  u32 *ub = EK_PUSH_ARRAY(temp.arena, u32, m ? m : 1u);
  u32 na = 0, nb = 0;
  for (u32 i = 0; i < n; i++) if (match_from[i] < 0) ua[na++] = i;
  for (u32 j = 0; j < m; j++) if (match_to[j] < 0) ub[nb++] = j;

  if (na > 0 && nb > 0 && (u64)na * nb <= 65536ull) {
    u32 cols = nb + 1u;
    u16 *dp = EK_PUSH_ARRAY(temp.arena, u16, (u64)(na + 1u) * cols);
    for (u32 i = na; i-- > 0;) {
      const ek_latex_glyph_t *ga = &from->glyphs[ua[i]];
      for (u32 j = nb; j-- > 0;) {
        const ek_latex_glyph_t *gb = &to->glyphs[ub[j]];
        bool same = (ga->glyph && ga->glyph == gb->glyph) || (ga->codepoint && ga->codepoint == gb->codepoint);
        if (same) {
          dp[i * cols + j] = (u16)(dp[(i + 1u) * cols + (j + 1u)] + 1u);
        } else {
          u16 d1 = dp[(i + 1u) * cols + j];
          u16 d2 = dp[i * cols + (j + 1u)];
          dp[i * cols + j] = d1 >= d2 ? d1 : d2;
        }
      }
    }
    u32 i = 0, j = 0;
    while (i < na && j < nb) {
      const ek_latex_glyph_t *ga = &from->glyphs[ua[i]];
      const ek_latex_glyph_t *gb = &to->glyphs[ub[j]];
      bool same = (ga->glyph && ga->glyph == gb->glyph) || (ga->codepoint && ga->codepoint == gb->codepoint);
      if (same && dp[i * cols + j] == (u16)(dp[(i + 1u) * cols + (j + 1u)] + 1u)) {
        match_from[ua[i]] = (s32)ub[j];
        match_to[ub[j]] = (s32)ua[i];
        i++; j++;
      } else if (dp[(i + 1u) * cols + j] >= dp[i * cols + (j + 1u)]) {
        i++;
      } else {
        j++;
      }
    }
  }

  // Emit unified pair list: matched pairs, then unmatched outgoing, then unmatched incoming.
  u32 cap = n + m;
  plan.pairs = EK_PUSH_ARRAY(arena, ek_latex_morph_pair_t, cap);
  for (u32 i = 0; i < n; i++) {
    if (match_from[i] >= 0) {
      plan.pairs[plan.pair_count++] = (ek_latex_morph_pair_t){ (s32)i, match_from[i] };
      plan.matched_count++;
    } else {
      plan.pairs[plan.pair_count++] = (ek_latex_morph_pair_t){ (s32)i, -1 };
    }
  }
  for (u32 j = 0; j < m; j++) {
    if (match_to[j] < 0) {
      plan.pairs[plan.pair_count++] = (ek_latex_morph_pair_t){ -1, (s32)j };
    }
  }
  ek_temp_end(temp);
  return plan;
}
