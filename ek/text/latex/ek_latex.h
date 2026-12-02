#ifndef EK_LATEX_H
#define EK_LATEX_H

#include "base/ek_arena.h"
#include "base/ek_math.h"

// Pure L2 LaTeX math parser, TeX Appendix G layout engine, and formula morph
// matcher.
//
// No GPU, no OS, and no direct include of ek/text/ (obeying the L2 isolation
// rule): the caller supplies an ek_latex_font_iface_t backed by an OpenType
// MATH font (Latin Modern Math). All coordinates in ek_latex_layout_t are in
// em units, x right from the left edge, y down from the formula's baseline.

#define EK_LATEX_TS_MAX_VARIANTS 16u
#define EK_LATEX_TS_MAX_PARTS    16u
#define EK_LATEX_TS_MAX_DEPTH    64u

typedef struct {
  f32 advance;        // em
  f32 x0, y0, x1, y1; // em, y up from baseline
} ek_latex_font_metrics_t;

typedef struct {
  f32 script_scale;
  f32 script_script_scale;
  f32 display_operator_min_height;
  f32 axis_height;
  f32 accent_base_height;
  f32 subscript_shift_down;
  f32 subscript_top_max;
  f32 subscript_baseline_drop_min;
  f32 superscript_shift_up;
  f32 superscript_shift_up_cramped;
  f32 superscript_bottom_min;
  f32 superscript_baseline_drop_max;
  f32 sub_superscript_gap_min;
  f32 superscript_bottom_max_with_sub;
  f32 space_after_script;
  f32 upper_limit_gap_min;
  f32 upper_limit_baseline_rise_min;
  f32 lower_limit_gap_min;
  f32 lower_limit_baseline_drop_min;
  f32 stack_top_shift_up;
  f32 stack_top_display_shift_up;
  f32 stack_bottom_shift_down;
  f32 stack_bottom_display_shift_down;
  f32 stack_gap_min;
  f32 stack_display_gap_min;
  f32 fraction_num_shift_up;
  f32 fraction_num_display_shift_up;
  f32 fraction_denom_shift_down;
  f32 fraction_denom_display_shift_down;
  f32 fraction_num_gap_min;
  f32 fraction_num_display_gap_min;
  f32 fraction_rule_thickness;
  f32 fraction_denom_gap_min;
  f32 fraction_denom_display_gap_min;
  f32 overbar_vertical_gap;
  f32 overbar_rule_thickness;
  f32 overbar_extra_ascender;
  f32 underbar_vertical_gap;
  f32 underbar_rule_thickness;
  f32 underbar_extra_descender;
  f32 radical_vertical_gap;
  f32 radical_display_vertical_gap;
  f32 radical_rule_thickness;
  f32 radical_extra_ascender;
  f32 radical_kern_before_degree;
  f32 radical_kern_after_degree;
  f32 radical_degree_bottom_raise;
  f32 min_connector_overlap;
} ek_latex_font_constants_t;

typedef struct {
  u32 glyph;
  f32 advance;
} ek_latex_font_variant_t;

typedef struct {
  u32 glyph;
  f32 start_connector;
  f32 end_connector;
  f32 full_advance;
  bool extender;
} ek_latex_font_part_t;

typedef struct {
  f32 italics_correction;
  u32 part_count;
  ek_latex_font_part_t parts[EK_LATEX_TS_MAX_PARTS];
} ek_latex_font_assembly_t;

typedef struct {
  void *user;
  ek_latex_font_constants_t consts;
  u32  (*glyph_index)(void *user, u32 codepoint);
  bool (*glyph_metrics)(void *user, u32 glyph, ek_latex_font_metrics_t *out);
  f32  (*italic_corr)(void *user, u32 glyph);
  bool (*accent_x)(void *user, u32 glyph, f32 *out_x);
  u32  (*variants)(void *user, u32 glyph, bool vertical, ek_latex_font_variant_t *out, u32 cap);
  bool (*assembly)(void *user, u32 glyph, bool vertical, ek_latex_font_assembly_t *out);
} ek_latex_font_iface_t;

// Defaults (Latin Modern Math values) when a font has no MATH table.
ek_latex_font_constants_t ek_latex_default_constants(void);

// TeX atom classes (TeXbook ch. 18).
typedef enum {
  EK_LATEX_ATOM_ORD = 0,
  EK_LATEX_ATOM_OP,
  EK_LATEX_ATOM_BIN,
  EK_LATEX_ATOM_REL,
  EK_LATEX_ATOM_OPEN,
  EK_LATEX_ATOM_CLOSE,
  EK_LATEX_ATOM_PUNCT,
  EK_LATEX_ATOM_INNER,
} ek_latex_atom_class_t;

typedef enum {
  EK_LATEX_STYLE_D = 0, // display
  EK_LATEX_STYLE_T,     // text (inline)
  EK_LATEX_STYLE_S,     // script
  EK_LATEX_STYLE_SS,    // scriptscript
} ek_latex_tex_style_t;

typedef enum {
  EK_LATEX_FONT_DEFAULT = 0, // math italic for Latin letters, upright for digits/symbols
  EK_LATEX_FONT_RM,          // \mathrm
  EK_LATEX_FONT_BF,          // \mathbf
  EK_LATEX_FONT_IT,          // \mathit
  EK_LATEX_FONT_SF,          // \mathsf
  EK_LATEX_FONT_TT,          // \mathtt
  EK_LATEX_FONT_BB,          // \mathbb
  EK_LATEX_FONT_CAL,         // \mathcal
  EK_LATEX_FONT_FRAK,        // \mathfrak
  EK_LATEX_FONT_SCR,         // \mathscr
  EK_LATEX_FONT_TEXT,        // \text (upright, preserves spaces)
} ek_latex_font_variant_e;

typedef enum {
  EK_LATEX_NODE_ROW = 0,
  EK_LATEX_NODE_SYMBOL,    // single Unicode codepoint + atom class
  EK_LATEX_NODE_OP_WORD,   // multi-letter upright operator (\sin, \lim, \operatorname{...})
  EK_LATEX_NODE_TEXT,      // literal text (\text{...})
  EK_LATEX_NODE_SCRIPTS,   // base + optional sup + optional sub
  EK_LATEX_NODE_FRAC,      // num / den (or binom if no_rule)
  EK_LATEX_NODE_RADICAL,   // \sqrt[degree]{body}
  EK_LATEX_NODE_DELIM,     // \left L body \right R (with optional \middle)
  EK_LATEX_NODE_SIZED_DELIM, // \big, \Big, \bigg, \Bigg + delimiter
  EK_LATEX_NODE_ACCENT,    // \hat, \vec, \bar, \tilde, \dot, \ddot, \widehat, \widetilde
  EK_LATEX_NODE_OVERUNDER, // \overline, \underline, \overbrace, \underbrace, \overset, \underset
  EK_LATEX_NODE_ARRAY,     // matrix, pmatrix, bmatrix, Bmatrix, vmatrix, Vmatrix, cases, aligned
  EK_LATEX_NODE_SPACE,     // explicit horizontal space in ems
  EK_LATEX_NODE_STYLE,     // \displaystyle, \textstyle, \scriptstyle, \scriptscriptstyle
  EK_LATEX_NODE_FONT,      // \mathrm{...}, \mathbf{...}, etc.
  EK_LATEX_NODE_COLOR,     // \color{...} / \textcolor{...}{...}
  EK_LATEX_NODE_TAG,       // \ek{key}{...} morph tag
} ek_latex_node_kind_t;

typedef enum {
  EK_LATEX_LIMITS_AUTO = 0, // display limits on \sum/\lim, side scripts on \int
  EK_LATEX_LIMITS_ON,       // \limits
  EK_LATEX_LIMITS_OFF,      // \nolimits
} ek_latex_limits_t;

typedef enum {
  EK_LATEX_OU_OVERLINE = 0,
  EK_LATEX_OU_UNDERLINE,
  EK_LATEX_OU_OVERBRACE,
  EK_LATEX_OU_UNDERBRACE,
  EK_LATEX_OU_OVERSET,
  EK_LATEX_OU_UNDERSET,
} ek_latex_overunder_kind_t;

typedef enum {
  EK_LATEX_ARRAY_MATRIX = 0,
  EK_LATEX_ARRAY_PMATRIX,
  EK_LATEX_ARRAY_BMATRIX,
  EK_LATEX_ARRAY_BRMATRIX, // Bmatrix
  EK_LATEX_ARRAY_VMATRIX,
  EK_LATEX_ARRAY_DVMATRIX, // Vmatrix
  EK_LATEX_ARRAY_CASES,
  EK_LATEX_ARRAY_ALIGNED,
} ek_latex_array_kind_t;

typedef struct ek_latex_node ek_latex_node_t;
struct ek_latex_node {
  ek_latex_node_kind_t kind;
  ek_latex_atom_class_t cls;
  ek_latex_node_t *next;     // sibling in a ROW or cell list
  ek_latex_node_t *child;    // primary child (ROW head, base, numerator, body, accent base)
  ek_latex_node_t *second;   // sup, denominator, radical degree, over/under annotation
  ek_latex_node_t *third;    // sub (for SCRIPTS)
  u32 codepoint;            // SYMBOL, ACCENT, SIZED_DELIM, left delim
  u32 codepoint2;           // right delim for DELIM
  sp_str_t text;            // OP_WORD, TEXT
  f32 value;                // SPACE (em), SIZED_DELIM target height (em)
  ek_color_t color;         // COLOR
  u32 tag;                  // TAG FNV-1a hash
  u8 subkind;               // limits mode, font variant, style, overunder kind, array kind
  bool flag;                // stretchy accent, binom no_rule, big_op display limits default, etc.
  u32 rows, cols;           // ARRAY dimensions
  ek_latex_node_t **cells;   // ARRAY cells[row * cols + col]
};

// Positioned output in em units (x right from 0, y down from baseline).
typedef struct {
  u32 glyph;       // glyph index in the math font
  u32 codepoint;   // Unicode codepoint (for morph matching & debugging)
  f32 x, y;        // em, glyph origin (y down from baseline)
  f32 scale;       // em scale (1.0 display/text, ~0.7 script, ~0.5 scriptscript)
  ek_color_t color;
  u32 tag;         // \ek{key} hash (0 if untagged)
  u32 atom_id;     // sequential index for deterministic ordering
} ek_latex_glyph_t;

typedef struct {
  f32 x, y, w, h;  // em, top-left (y down from baseline)
  ek_color_t color;
  u32 tag;
} ek_latex_rule_t;

typedef struct {
  ek_latex_glyph_t *glyphs;
  u32 glyph_count;
  ek_latex_rule_t *rules;
  u32 rule_count;
  f32 width;       // em
  f32 ascent;      // em above baseline (positive)
  f32 descent;     // em below baseline (positive)
  bool error;      // true if TeX parse failed (layout contains red source text)
  sp_str_t error_msg;
} ek_latex_layout_t;

// Formula morph pairing (TransformMatchingTex): each entry pairs a glyph in
// `from` with one in `to` (s32 index, or -1 if unmatched).
typedef struct {
  s32 from_idx; // -1: newly appearing in `to`
  s32 to_idx;   // -1: disappearing from `from`
} ek_latex_morph_pair_t;

typedef struct {
  ek_latex_morph_pair_t *pairs;
  u32 pair_count;
  u32 matched_count;
} ek_latex_morph_plan_t;

ek_latex_node_t      *ek_latex_parse(ek_arena_t *arena, sp_str_t tex, sp_str_t *out_error);
ek_latex_layout_t     ek_latex_layout_ast(ek_arena_t *arena, const ek_latex_font_iface_t *font, const ek_latex_node_t *root,
                                        bool display_style, ek_color_t default_color);
ek_latex_layout_t     ek_latex_typeset(ek_arena_t *arena, const ek_latex_font_iface_t *font, sp_str_t tex,
                                     bool display_style, ek_color_t default_color);
ek_latex_morph_plan_t ek_latex_morph_match(ek_arena_t *arena, const ek_latex_layout_t *from, const ek_latex_layout_t *to);

// Maps an ASCII letter/digit in a math font style (\mathrm, \mathbf, \mathbb, ...) to its Unicode codepoint.
u32 ek_latex_styled_codepoint(u32 cp, ek_latex_font_variant_e style);

#endif
