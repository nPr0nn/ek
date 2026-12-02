// The stb_truetype adapter: the only file that includes it. stb reads the
// font's tables (cmap, metrics, glyf/CFF outlines); our rasterizer, Slug and
// the distance fields draw. stb's own rasterizer stays in reach only as the
// tests' reference (ek_tt_reference_bitmap).
//
// stb allocates through STBTT_malloc(size, userdata), userdata being the
// fontinfo's: each call works on a copy of the fontinfo whose userdata is the
// arena for that call, so lanes can read one font at once.

static void *ek_tt_malloc(u64 size, void *arena) {
  EK_ASSERT(arena && "stb_truetype allocated outside an ek_tt call");
  return ek_arena_push(arena, size, 16);
}

static u64 ek_tt_strlen(const c8 *s) {
  u64 n = 0;
  while (s[n]) n++;
  return n;
}

#define STBTT_ifloor(x)    ((int)ek_floorf((f32)(x)))
#define STBTT_iceil(x)     ((int)ek_ceilf((f32)(x)))
#define STBTT_sqrt(x)      ek_sqrtf((f32)(x))
#define STBTT_pow(x, y)    ek_powf((f32)(x), (f32)(y))
#define STBTT_fmod(x, y)   ek_fmodf((f32)(x), (f32)(y))
#define STBTT_cos(x)       ek_cosf((f32)(x))
#define STBTT_acos(x)      ek_acosf((f32)(x))
#define STBTT_fabs(x)      ek_absf((f32)(x))
#define STBTT_malloc(x, u) ek_tt_malloc((u64)(x), (u))
#define STBTT_free(x, u)   ((void)(x), (void)(u))
#define STBTT_assert(x)    EK_ASSERT(x)
#define STBTT_strlen(x)    ek_tt_strlen(x)
#define STBTT_memcpy(d, s, n) EK_MEM_COPY((d), (s), (n))
#define STBTT_memset(d, v, n) EK_MEM_SET((d), (v), (n))
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"

typedef struct {
  stbtt_fontinfo info; // userdata NULL: copied per call
  f32 scale;           // 1 / units per em
  u64 size;            // the file's bytes
  // Colour glyphs (COLRv0 with a CPAL palette), checked at open; 0: none.
  u32 colr_bases, colr_layers; // offsets of the base glyph and layer records
  u32 base_count, layer_count;
  u32 cpal_colors, cpal_count; // palette 0's first colour record, the records' count
  // OpenType MATH table offsets (0: absent).
  u32 math_table;
  u32 math_glyph_info;
  u32 math_variants;
  ek_latex_constants_t math_consts;
} ek_tt_font_t;

static u16 ek_tt_u16(const u8 *p) { return (u16)((u32)p[0] << 8 | p[1]); }
static s16 ek_tt_s16(const u8 *p) { return (s16)ek_tt_u16(p); }
static u32 ek_tt_u32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

// data must outlive the font (the caller keeps a copy in the font's arena).
static ek_tt_font_t *ek_tt_open(ek_arena_t *arena, const u8 *data, u64 size, ek_font_info_t *info) {
  *info = (ek_font_info_t){0};
  if (size < 12 || size > 0x7FFFFFFFu) return NULL;
  int offset = stbtt_GetFontOffsetForIndex(data, 0);
  if (offset < 0) return NULL;
  ek_tt_font_t *f = EK_PUSH(arena, ek_tt_font_t);
  if (!stbtt_InitFont(&f->info, data, offset)) return NULL;
  f->info.userdata = NULL;
  u32 upem = ek_tt_u16(data + f->info.head + 18);
  if (upem < 16 || upem > 16384) return NULL;
  f->scale = 1.0f / (f32)upem;
  int ascent = 0, descent = 0, gap = 0;
  stbtt_GetFontVMetrics(&f->info, &ascent, &descent, &gap);
  if (ascent == 0 && descent == 0) stbtt_GetFontVMetricsOS2(&f->info, &ascent, &descent, &gap);
  info->ascent = (f32)ascent * f->scale;
  info->descent = (f32)descent * f->scale;
  info->line_gap = (f32)gap * f->scale;
  info->units_per_em = (f32)upem;
  info->glyph_count = (u32)f->info.numGlyphs;
  // Cap and x heights: OS/2 version 2 and up has them; else the ink of H and x.
  u32 os2 = stbtt__find_table((u8 *)data, (u32)offset, "OS/2");
  if (os2 && (u64)os2 + 90 <= size && ek_tt_u16(data + os2) >= 2) {
    info->x_height = (f32)ek_tt_s16(data + os2 + 86) * f->scale;
    info->cap_height = (f32)ek_tt_s16(data + os2 + 88) * f->scale;
  }
  int x0, y0, x1, y1;
  if (info->cap_height <= 0.0f && stbtt_GetGlyphBox(&f->info, stbtt_FindGlyphIndex(&f->info, 'H'), &x0, &y0, &x1, &y1)) {
    info->cap_height = (f32)y1 * f->scale;
  }
  if (info->x_height <= 0.0f && stbtt_GetGlyphBox(&f->info, stbtt_FindGlyphIndex(&f->info, 'x'), &x0, &y0, &x1, &y1)) {
    info->x_height = (f32)y1 * f->scale;
  }
  f->size = size;
  // COLRv0: version 0 (or 1, whose v0 part is the same), base glyph records
  // (glyph, first layer, layer count; sorted by glyph) and layer records
  // (glyph, palette entry); CPAL's palette 0 gives the colours (BGRA).
  u32 colr = stbtt__find_table((u8 *)data, (u32)offset, "COLR");
  u32 cpal = stbtt__find_table((u8 *)data, (u32)offset, "CPAL");
  if (colr && cpal && (u64)colr + 14 <= size && (u64)cpal + 14 <= size && ek_tt_u16(data + colr) <= 1) {
    u32 nb = ek_tt_u16(data + colr + 2), nl = ek_tt_u16(data + colr + 12);
    u32 bo = colr + ek_tt_u32(data + colr + 4), lo = colr + ek_tt_u32(data + colr + 8);
    u32 entries = ek_tt_u16(data + cpal + 2), records = ek_tt_u16(data + cpal + 6);
    u32 co = cpal + ek_tt_u32(data + cpal + 8), first = ek_tt_u16(data + cpal + 12);
    if ((u64)bo + (u64)nb * 6u <= size && (u64)lo + (u64)nl * 4u <= size && (u64)co + (u64)records * 4u <= size &&
        first + entries <= records) {
      f->colr_bases = bo;
      f->colr_layers = lo;
      f->base_count = nb;
      f->layer_count = nl;
      f->cpal_colors = co + first * 4u;
      f->cpal_count = entries;
    }
  }
  // OpenType MATH table (version 1.0): constants, glyph italic corrections /
  // accent attachment, and vertical/horizontal stretchy variants & assemblies.
  u32 math = stbtt__find_table((u8 *)data, (u32)offset, "MATH");
  if (math && (u64)math + 10u <= size && ek_tt_u16(data + math) == 1u) {
    u32 c_off = ek_tt_u16(data + math + 4);
    u32 g_off = ek_tt_u16(data + math + 6);
    u32 v_off = ek_tt_u16(data + math + 8);
    if (c_off && (u64)math + c_off + 214u <= size) {
      const u8 *c = data + math + c_off;
      f32 s = f->scale;
      ek_latex_constants_t mc = { .present = true };
      mc.script_scale                = (f32)ek_tt_s16(c + 0) / 100.0f;
      mc.script_script_scale         = (f32)ek_tt_s16(c + 2) / 100.0f;
      mc.delimited_sub_formula_min_h = (f32)ek_tt_u16(c + 4) * s;
      mc.display_operator_min_height = (f32)ek_tt_u16(c + 6) * s;
      #define EK_MC_REC(idx) ((f32)ek_tt_s16(c + 8u + (idx) * 4u) * s)
      mc.math_leading                      = EK_MC_REC(0);
      mc.axis_height                       = EK_MC_REC(1);
      mc.accent_base_height                = EK_MC_REC(2);
      mc.flattened_accent_base_height      = EK_MC_REC(3);
      mc.subscript_shift_down              = EK_MC_REC(4);
      mc.subscript_top_max                 = EK_MC_REC(5);
      mc.subscript_baseline_drop_min       = EK_MC_REC(6);
      mc.superscript_shift_up              = EK_MC_REC(7);
      mc.superscript_shift_up_cramped      = EK_MC_REC(8);
      mc.superscript_bottom_min            = EK_MC_REC(9);
      mc.superscript_baseline_drop_max     = EK_MC_REC(10);
      mc.sub_superscript_gap_min           = EK_MC_REC(11);
      mc.superscript_bottom_max_with_sub   = EK_MC_REC(12);
      mc.space_after_script                = EK_MC_REC(13);
      mc.upper_limit_gap_min               = EK_MC_REC(14);
      mc.upper_limit_baseline_rise_min     = EK_MC_REC(15);
      mc.lower_limit_gap_min               = EK_MC_REC(16);
      mc.lower_limit_baseline_drop_min     = EK_MC_REC(17);
      mc.stack_top_shift_up                = EK_MC_REC(18);
      mc.stack_top_display_shift_up        = EK_MC_REC(19);
      mc.stack_bottom_shift_down           = EK_MC_REC(20);
      mc.stack_bottom_display_shift_down   = EK_MC_REC(21);
      mc.stack_gap_min                     = EK_MC_REC(22);
      mc.stack_display_gap_min             = EK_MC_REC(23);
      mc.fraction_num_shift_up             = EK_MC_REC(28);
      mc.fraction_num_display_shift_up     = EK_MC_REC(29);
      mc.fraction_denom_shift_down         = EK_MC_REC(30);
      mc.fraction_denom_display_shift_down = EK_MC_REC(31);
      mc.fraction_num_gap_min              = EK_MC_REC(32);
      mc.fraction_num_display_gap_min      = EK_MC_REC(33);
      mc.fraction_rule_thickness           = EK_MC_REC(34);
      mc.fraction_denom_gap_min            = EK_MC_REC(35);
      mc.fraction_denom_display_gap_min    = EK_MC_REC(36);
      mc.overbar_vertical_gap              = EK_MC_REC(39);
      mc.overbar_rule_thickness            = EK_MC_REC(40);
      mc.overbar_extra_ascender            = EK_MC_REC(41);
      mc.underbar_vertical_gap             = EK_MC_REC(42);
      mc.underbar_rule_thickness           = EK_MC_REC(43);
      mc.underbar_extra_descender          = EK_MC_REC(44);
      mc.radical_vertical_gap              = EK_MC_REC(45);
      mc.radical_display_vertical_gap      = EK_MC_REC(46);
      mc.radical_rule_thickness            = EK_MC_REC(47);
      mc.radical_extra_ascender            = EK_MC_REC(48);
      mc.radical_kern_before_degree        = EK_MC_REC(49);
      mc.radical_kern_after_degree         = EK_MC_REC(50);
      #undef EK_MC_REC
      mc.radical_degree_bottom_raise       = (f32)ek_tt_s16(c + 212) / 100.0f;
      f->math_table = math;
      f->math_glyph_info = g_off && (u64)math + g_off + 8u <= size ? math + g_off : 0u;
      f->math_variants = v_off && (u64)math + v_off + 10u <= size ? math + v_off : 0u;
      if (f->math_variants) mc.min_connector_overlap = (f32)ek_tt_u16(data + f->math_variants) * s;
      f->math_consts = mc;
    }
  }
  return f;
}

// OpenType Coverage table lookup (format 1 or 2). Returns coverage index or -1.
static s32 ek_tt_coverage(const u8 *d, u64 size, u32 cov, u32 glyph) {
  if (!cov || (u64)cov + 4u > size) return -1;
  u16 fmt = ek_tt_u16(d + cov);
  u16 cnt = ek_tt_u16(d + cov + 2);
  if (fmt == 1u) {
    if ((u64)cov + 4u + (u64)cnt * 2u > size) return -1;
    u32 lo = 0, hi = cnt;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2u;
      u32 g = ek_tt_u16(d + cov + 4u + mid * 2u);
      if (g < glyph) lo = mid + 1u;
      else if (g > glyph) hi = mid;
      else return (s32)mid;
    }
  } else if (fmt == 2u) {
    if ((u64)cov + 4u + (u64)cnt * 6u > size) return -1;
    u32 lo = 0, hi = cnt;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2u;
      const u8 *r = d + cov + 4u + mid * 6u;
      u32 g0 = ek_tt_u16(r), g1 = ek_tt_u16(r + 2);
      if (glyph < g0) hi = mid;
      else if (glyph > g1) lo = mid + 1u;
      else return (s32)(ek_tt_u16(r + 4) + (glyph - g0));
    }
  }
  return -1;
}

static bool ek_tt_glyph_metrics(ek_tt_font_t *f, u32 glyph, ek_glyph_metrics_t *out) {
  *out = (ek_glyph_metrics_t){0};
  if (glyph >= (u32)f->info.numGlyphs) return false;
  int adv = 0, lsb = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  stbtt_GetGlyphHMetrics(&f->info, (int)glyph, &adv, &lsb);
  out->advance = (f32)adv * f->scale;
  if (stbtt_GetGlyphBox(&f->info, (int)glyph, &x0, &y0, &x1, &y1)) {
    out->x0 = (f32)x0 * f->scale;
    out->y0 = (f32)y0 * f->scale;
    out->x1 = (f32)x1 * f->scale;
    out->y1 = (f32)y1 * f->scale;
  }
  return true;
}

static f32 ek_tt_math_italic_corr(ek_tt_font_t *f, u32 glyph) {
  if (!f->math_glyph_info) return 0.0f;
  const u8 *d = f->info.data;
  u32 sub_rel = ek_tt_u16(d + f->math_glyph_info);
  if (!sub_rel) return 0.0f;
  u32 sub = f->math_glyph_info + sub_rel;
  if ((u64)sub + 4u > f->size) return 0.0f;
  u32 cov_rel = ek_tt_u16(d + sub);
  u32 count = ek_tt_u16(d + sub + 2);
  if (!cov_rel || (u64)sub + 4u + (u64)count * 4u > f->size) return 0.0f;
  s32 idx = ek_tt_coverage(d, f->size, sub + cov_rel, glyph);
  if (idx < 0 || (u32)idx >= count) return 0.0f;
  return (f32)ek_tt_s16(d + sub + 4u + (u32)idx * 4u) * f->scale;
}

static bool ek_tt_math_accent_x(ek_tt_font_t *f, u32 glyph, f32 *out_x) {
  if (!f->math_glyph_info) return false;
  const u8 *d = f->info.data;
  u32 sub_rel = ek_tt_u16(d + f->math_glyph_info + 2);
  if (!sub_rel) return false;
  u32 sub = f->math_glyph_info + sub_rel;
  if ((u64)sub + 4u > f->size) return false;
  u32 cov_rel = ek_tt_u16(d + sub);
  u32 count = ek_tt_u16(d + sub + 2);
  if (!cov_rel || (u64)sub + 4u + (u64)count * 4u > f->size) return false;
  s32 idx = ek_tt_coverage(d, f->size, sub + cov_rel, glyph);
  if (idx < 0 || (u32)idx >= count) return false;
  *out_x = (f32)ek_tt_s16(d + sub + 4u + (u32)idx * 4u) * f->scale;
  return true;
}

static u32 ek_tt_math_construction(ek_tt_font_t *f, u32 glyph, bool vertical) {
  if (!f->math_variants) return 0u;
  const u8 *d = f->info.data;
  u32 mv = f->math_variants;
  u32 v_cov = ek_tt_u16(d + mv + 2), h_cov = ek_tt_u16(d + mv + 4);
  u32 v_cnt = ek_tt_u16(d + mv + 6), h_cnt = ek_tt_u16(d + mv + 8);
  u32 cov_rel = vertical ? v_cov : h_cov;
  u32 cnt = vertical ? v_cnt : h_cnt;
  if (!cov_rel || !cnt) return 0u;
  s32 idx = ek_tt_coverage(d, f->size, mv + cov_rel, glyph);
  if (idx < 0 || (u32)idx >= cnt) return 0u;
  u32 list_off = mv + 10u + (vertical ? 0u : v_cnt * 2u) + (u32)idx * 2u;
  if ((u64)list_off + 2u > f->size) return 0u;
  u32 rel = ek_tt_u16(d + list_off);
  return rel && (u64)mv + rel + 4u <= f->size ? mv + rel : 0u;
}

static u32 ek_tt_math_variants(ek_tt_font_t *f, u32 glyph, bool vertical, ek_latex_variant_t *out, u32 cap) {
  u32 con = ek_tt_math_construction(f, glyph, vertical);
  if (!con) return 0u;
  const u8 *d = f->info.data;
  u32 cnt = ek_tt_u16(d + con + 2);
  if ((u64)con + 4u + (u64)cnt * 4u > f->size) return 0u;
  for (u32 i = 0; i < cnt && i < cap; i++) {
    const u8 *r = d + con + 4u + i * 4u;
    out[i] = (ek_latex_variant_t){
      .glyph = ek_tt_u16(r),
      .advance = (f32)ek_tt_u16(r + 2) * f->scale,
    };
  }
  return cnt;
}

static bool ek_tt_math_assembly(ek_tt_font_t *f, u32 glyph, bool vertical, ek_latex_assembly_t *out) {
  *out = (ek_latex_assembly_t){0};
  u32 con = ek_tt_math_construction(f, glyph, vertical);
  if (!con) return false;
  const u8 *d = f->info.data;
  u32 asm_rel = ek_tt_u16(d + con);
  if (!asm_rel) return false;
  u32 as = con + asm_rel;
  if ((u64)as + 6u > f->size) return false;
  out->italics_correction = (f32)ek_tt_s16(d + as) * f->scale;
  u32 cnt = ek_tt_u16(d + as + 4);
  if ((u64)as + 6u + (u64)cnt * 10u > f->size) return false;
  u32 n = EK_MIN(cnt, (u32)EK_LATEX_MAX_PARTS);
  for (u32 i = 0; i < n; i++) {
    const u8 *p = d + as + 6u + i * 10u;
    out->parts[i] = (ek_latex_part_t){
      .glyph = ek_tt_u16(p),
      .start_connector = (f32)ek_tt_u16(p + 2) * f->scale,
      .end_connector = (f32)ek_tt_u16(p + 4) * f->scale,
      .full_advance = (f32)ek_tt_u16(p + 6) * f->scale,
      .extender = (ek_tt_u16(p + 8) & 1u) != 0,
    };
  }
  out->part_count = n;
  return n > 0;
}

// A colour glyph's layers, bottom first: count (0: not one), cap written.
static u32 ek_tt_layers(ek_tt_font_t *f, u32 glyph, ek_glyph_layer_t *out, u32 cap) {
  if (!f->base_count) return 0;
  const u8 *d = f->info.data;
  u32 lo = 0, hi = f->base_count;
  while (lo < hi) { // binary search: base records are sorted by glyph
    u32 mid = (lo + hi) / 2u;
    u32 g = ek_tt_u16(d + f->colr_bases + mid * 6u);
    if (g < glyph) lo = mid + 1u;
    else hi = mid;
  }
  if (lo == f->base_count || ek_tt_u16(d + f->colr_bases + lo * 6u) != glyph) return 0;
  const u8 *b = d + f->colr_bases + lo * 6u;
  u32 first = ek_tt_u16(b + 2), count = ek_tt_u16(b + 4);
  if (first + count > f->layer_count) return 0;
  for (u32 i = 0; i < count && i < cap; i++) {
    const u8 *l = d + f->colr_layers + (first + i) * 4u;
    u32 index = ek_tt_u16(l + 2);
    ek_glyph_layer_t layer = { .glyph = ek_tt_u16(l), .foreground = index == 0xFFFFu || index >= f->cpal_count };
    if (!layer.foreground) {
      const u8 *c = d + f->cpal_colors + index * 4u;
      layer.color = (ek_color_t){ c[2], c[1], c[0], c[3] };
    }
    out[i] = layer;
  }
  return count;
}

static u32 ek_tt_glyph_index(ek_tt_font_t *f, u32 codepoint) {
  return (u32)stbtt_FindGlyphIndex(&f->info, (int)codepoint);
}

static f32 ek_tt_advance(ek_tt_font_t *f, u32 glyph) {
  int advance = 0, bearing = 0;
  stbtt_GetGlyphHMetrics(&f->info, (int)glyph, &advance, &bearing);
  return (f32)advance * f->scale;
}

// Outline building: curves pushed one by one onto the arena (contiguous: the
// builder is the arena's only user meanwhile), contour ends kept in scratch.
typedef struct {
  ek_arena_t *arena;
  ek_curve_t *curves;
  u32 count;
  ek_vec2_t min, max;
} ek_tt_builder_t;

static void ek_tt_bound(ek_tt_builder_t *b, ek_vec2_t p) {
  b->min.x = EK_MIN(b->min.x, p.x);
  b->min.y = EK_MIN(b->min.y, p.y);
  b->max.x = EK_MAX(b->max.x, p.x);
  b->max.y = EK_MAX(b->max.y, p.y);
}

static void ek_tt_push(ek_tt_builder_t *b, ek_vec2_t p0, ek_vec2_t p1, ek_vec2_t p2, bool line) {
  if (p0.x == p2.x && p0.y == p2.y && (line || (p1.x == p0.x && p1.y == p0.y))) return; // a point: nothing to fill
  ek_curve_t *c = EK_PUSH(b->arena, ek_curve_t);
  if (!b->curves) b->curves = c;
  EK_ASSERT(c == b->curves + b->count);
  *c = (ek_curve_t){ .p0 = p0, .p1 = line ? (ek_vec2_t){ (p0.x + p2.x) * 0.5f, (p0.y + p2.y) * 0.5f } : p1, .p2 = p2,
                     .line = line };
  b->count++;
  ek_tt_bound(b, p0);
  ek_tt_bound(b, c->p1);
  ek_tt_bound(b, p2);
}

// A cubic as quadratics within EK_TEXT_CUBIC_TOLERANCE (ek_cubic_quads).
static void ek_tt_cubic(ek_tt_builder_t *b, ek_vec2_t p0, ek_vec2_t c1, ek_vec2_t c2, ek_vec2_t p3) {
  ek_curve_t q[64];
  u32 n = ek_cubic_quads(p0, c1, c2, p3, EK_TEXT_CUBIC_TOLERANCE, q);
  for (u32 i = 0; i < n; i++) ek_tt_push(b, q[i].p0, q[i].p1, q[i].p2, false);
}

// The glyph's contours in ems, y up. arena gets the curves, then the contour
// ends; scratch only during the call.
static bool ek_tt_outline(ek_tt_font_t *f, u32 glyph, ek_arena_t *arena, ek_glyph_outline_t *out) {
  *out = (ek_glyph_outline_t){0};
  if (glyph >= (u32)f->info.numGlyphs) return false;
  out->advance = ek_tt_advance(f, glyph);
  ek_temp_t temp = ek_scratch_begin(arena);
  stbtt_fontinfo info = f->info;
  info.userdata = temp.arena;
  stbtt_vertex *v = NULL;
  int n = stbtt_GetGlyphShape(&info, (int)glyph, &v);
  // Contour ends go to scratch while curves fill the arena, then move over.
  u32 *ends = n > 0 ? EK_PUSH_ARRAY(temp.arena, u32, (u64)n) : NULL;
  u32 contours = 0;
  ek_tt_builder_t b = { .arena = arena, .min = { 1e30f, 1e30f }, .max = { -1e30f, -1e30f } };
  f32 s = f->scale;
  ek_vec2_t start = {0}, pen = {0};
  bool open = false;
  for (int i = 0; i < n; i++) {
    ek_vec2_t p = { (f32)v[i].x * s, (f32)v[i].y * s };
    switch (v[i].type) {
      case STBTT_vmove:
        if (open) {
          ek_tt_push(&b, pen, pen, start, true); // close the last contour
          if (b.count > (contours ? ends[contours - 1] : 0u)) ends[contours++] = b.count;
        }
        start = pen = p;
        open = true;
        break;
      case STBTT_vline:
        ek_tt_push(&b, pen, pen, p, true);
        pen = p;
        break;
      case STBTT_vcurve:
        ek_tt_push(&b, pen, (ek_vec2_t){ (f32)v[i].cx * s, (f32)v[i].cy * s }, p, false);
        pen = p;
        break;
      case STBTT_vcubic:
        ek_tt_cubic(&b, pen, (ek_vec2_t){ (f32)v[i].cx * s, (f32)v[i].cy * s },
                    (ek_vec2_t){ (f32)v[i].cx1 * s, (f32)v[i].cy1 * s }, p);
        pen = p;
        break;
      default: break;
    }
  }
  if (open) {
    ek_tt_push(&b, pen, pen, start, true);
    if (b.count > (contours ? ends[contours - 1] : 0u)) ends[contours++] = b.count;
  }
  out->curves = b.curves;
  out->curve_count = b.count;
  if (contours) {
    out->contour_ends = EK_PUSH_ARRAY(arena, u32, contours);
    EK_MEM_COPY(out->contour_ends, ends, (u64)contours * sizeof(u32));
    out->contour_count = contours;
  }
  if (b.count) out->bounds = (ek_rect_t){ b.min.x, b.min.y, b.max.x - b.min.x, b.max.y - b.min.y };
  ek_temp_end(temp);
  return true;
}

// stb's own rendering of the glyph: the reference the tests hold our
// rasterizer to. size in pixels per em; shift is the subpixel pen offset.
// The bitmap's top left is (x0, y0) pixels from the pen, y down.
static u8 *ek_tt_reference_bitmap(ek_tt_font_t *f, u32 glyph, f32 size, f32 shift_x, f32 shift_y, ek_arena_t *arena,
                                  s32 *w, s32 *h, s32 *x0, s32 *y0) {
  stbtt_fontinfo info = f->info;
  info.userdata = arena;
  f32 scale = size * f->scale;
  int ix0, iy0, ix1, iy1;
  stbtt_GetGlyphBitmapBoxSubpixel(&info, (int)glyph, scale, scale, shift_x, shift_y, &ix0, &iy0, &ix1, &iy1);
  *w = ix1 - ix0;
  *h = iy1 - iy0;
  *x0 = ix0;
  *y0 = iy0;
  if (*w <= 0 || *h <= 0) return NULL;
  u8 *px = ek_arena_push(arena, (u64)*w * (u64)*h, 16);
  stbtt_MakeGlyphBitmapSubpixel(&info, px, *w, *h, *w, scale, scale, shift_x, shift_y, (int)glyph);
  return px;
}
