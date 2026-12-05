#ifndef EK_TTF_H
#define EK_TTF_H

#include "base/ek_base.h"
#include "base/ek_arena.h"

// TrueType and OpenType fonts (the sfnt format: .ttf, .otf, .ttc collections): ours, pure (L2, base only). It reads
// what a text engine needs from a font: which glyph a character is, metrics, kerning, outlines (glyf, CFF, CFF2),
// names, SVG glyph documents, and variable fonts (fvar, avar, gvar, HVAR, VVAR, MVAR, CFF2 blends).
//
// Fonts may come from strangers: every read is bounds-checked, broken tables read as absent or give errors, a
// composite glyph nests at most EK_TTF_MAX_DEPTH deep and CFF subroutines EK_TTF_MAX_SUBR_DEPTH deep, and nothing
// loops more than the font's own sizes allow. The file is borrowed, never copied: it must outlive the ek_ttf_t.
//
// Units are the font's (units per em, y up) unless said otherwise. An ek_ttf_t is a value: copy it to read the same
// font at another variation instance (ek_ttf_set_variation), or from several threads at once.

#define EK_TTF_MAX_AXES       64u // variation axes a font may have (more: the font opens without variations)
#define EK_TTF_MAX_DEPTH      16u // composite glyphs within composite glyphs
#define EK_TTF_MAX_SUBR_DEPTH 10u // CFF subroutine calls (the CFF specification's limit)

typedef struct {
  u32 offset, length; // in the file; length 0: absent
} ek_ttf_range_t;

typedef struct {
  u32 tag;          // 'wght' as EK_TTF_TAG('w','g','h','t')
  f32 min, def, max; // user coordinates (wght: 100..900)
  u16 name_id;      // the axis's name in the name table
  bool hidden;
} ek_ttf_axis_t;

#define EK_TTF_TAG(a, b, c, d) ((u32)(u8)(a) << 24 | (u32)(u8)(b) << 16 | (u32)(u8)(c) << 8 | (u32)(u8)(d))

typedef struct {
  sp_mem_slice_t file;
  u32 start; // this font's table directory in the file (a collection holds several)
  u32 glyph_count;
  u32 units_per_em;
  u32 loca_format; // 0: u16 offsets / 2, 1: u32 offsets
  u32 long_hmetrics, long_vmetrics;
  ek_ttf_range_t head, hhea, hmtx, vhea, vmtx, maxp, os2, post, name, cmap, loca, glyf, cff, cff2, kern, gpos, svg;
  ek_ttf_range_t fvar, avar, gvar, hvar, vvar, mvar;
  u32 cmap_map;  // the Unicode subtable used (its offset; 0: none)
  u32 cmap_uvs;  // the format 14 subtable (variation sequences; 0: none)
  u32 svg_docs;  // the SVG table's document list (0: none)
  // CFF and CFF2: where the charstrings, global and local subroutines (INDEXes), font dicts (CID-keyed and CFF2)
  // and FDSelect are, as offsets in the CFF or CFF2 table (0: none); CFF2's variation store (in the file; 0: none)
  // and the private dict's default vsindex.
  u32 cff_charstrings, cff_gsubrs, cff_subrs, cff_fdarray, cff_fdselect, cff_vstore, cff_vsindex;
  // Variations: the axes (fvar) and the instance read (normalized coordinates, -1..1, after avar; all 0: default).
  u32 axis_count;
  f32 coords[EK_TTF_MAX_AXES];
  bool varied; // some coordinate isn't 0
} ek_ttf_t;

// Fonts in a file: 1 for a single font, the count for a collection (.ttc), 0 when it isn't a font.
u32 ek_ttf_count(sp_mem_slice_t file);
// Opens font index of file (0 for a single font). EK_ERR_INVALID_DATA when the file is broken or lacks a table every
// font needs (head, hhea, hmtx, and glyf + loca, CFF or CFF2: bitmap-only fonts don't open), EK_ERR_UNSUPPORTED for a
// format it can't read (CFF with Type 1 charstrings). A font without a Unicode cmap opens; ek_ttf_glyph gives 0.
ek_err_t ek_ttf_open(ek_ttf_t *font, sp_mem_slice_t file, u32 index);
// A table by tag (any table, including ones this reader doesn't use): empty when absent.
sp_mem_slice_t ek_ttf_table(const ek_ttf_t *font, u32 tag);

// The glyph for a codepoint: 0 (the missing glyph) when the font has none. ek_ttf_glyph_variant asks for a variation
// sequence (codepoint + selector, U+FE00..FE0F or U+E0100..E01EF; cmap format 14), the default glyph where the
// sequence takes it, 0 where the font doesn't list it.
u32 ek_ttf_glyph(const ek_ttf_t *font, u32 codepoint);
u32 ek_ttf_glyph_variant(const ek_ttf_t *font, u32 codepoint, u32 selector);

typedef struct {
  s32 ascent, descent, line_gap;              // hhea
  bool has_typo;                              // OS/2 present
  s32 typo_ascent, typo_descent, typo_line_gap; // OS/2
  s32 win_ascent, win_descent;                // OS/2 (descent as a positive distance, as stored)
  s32 x_height, cap_height;                   // OS/2 version 2 and up; 0 otherwise
  bool has_vertical;                          // vhea present
  s32 vert_ascent, vert_descent, vert_line_gap; // vhea
  s32 x0, y0, x1, y1;                         // head: the box around every glyph
  bool has_underline;                         // post present
  s32 underline_position, underline_thickness;
  s32 strikeout_position, strikeout_size;     // OS/2
} ek_ttf_metrics_t;

// The font's metrics, at the current variation instance (MVAR).
void ek_ttf_metrics(const ek_ttf_t *font, ek_ttf_metrics_t *out);

// A glyph's horizontal advance and left side bearing (hmtx, HVAR), vertical advance and top side bearing (vmtx,
// VVAR; zeros without vmtx). Out of range: zeros.
void ek_ttf_hmetrics(const ek_ttf_t *font, u32 glyph, f32 *advance, f32 *bearing);
void ek_ttf_vmetrics(const ek_ttf_t *font, u32 glyph, f32 *advance, f32 *bearing);

typedef struct {
  f32 x0, y0, x1, y1;
} ek_ttf_box_t;

// The box around a glyph's outline: false when it has none (an empty glyph, a space).
bool ek_ttf_glyph_box(const ek_ttf_t *font, u32 glyph, ek_ttf_box_t *out);
bool ek_ttf_glyph_empty(const ek_ttf_t *font, u32 glyph);

typedef enum {
  EK_TTF_MOVE = 1,
  EK_TTF_LINE = 2,
  EK_TTF_QUAD = 3,
  EK_TTF_CUBIC = 4,
} ek_ttf_op_t;

// One step of an outline, as stb_truetype gives them: contours start with a MOVE to (x, y); LINE, QUAD (control
// cx, cy) and CUBIC (controls cx, cy then cx1, cy1) go from the previous point to (x, y). Contours close with a
// last step back to their start.
typedef struct {
  u32 op; // ek_ttf_op_t
  f32 x, y, cx, cy, cx1, cy1;
} ek_ttf_vertex_t;

typedef struct {
  ek_ttf_vertex_t *v;
  u32 count;
} ek_ttf_outline_t;

// A glyph's outline, pushed onto arena (contiguous); scratch only while it runs. EK_ERR_INVALID_DATA for a broken
// glyph (out comes back empty), EK_ERR_OUT_OF_MEMORY when arena is full.
ek_err_t ek_ttf_outline(const ek_ttf_t *font, u32 glyph, ek_arena_t *arena, ek_ttf_outline_t *out);

// Kerning between two glyphs, from the kern table (format 0) or GPOS pair adjustments (lookup type 2, the x
// advance of the first glyph), as stb_truetype reads them; 0 for none.
s32 ek_ttf_kern(const ek_ttf_t *font, u32 left, u32 right);
// The kern table's pairs (format 0): the count, up to cap written.
typedef struct {
  u32 left, right;
  s32 advance;
} ek_ttf_kern_pair_t;
u32 ek_ttf_kern_table(const ek_ttf_t *font, ek_ttf_kern_pair_t *out, u32 cap);

// Names (the name table): the raw string of a record (UTF-16BE for platforms 0 and 3, the platform's encoding for
// 1), empty when absent; the font's English full name (name 4, Mac or Windows English, the first listed) as UTF-8
// into out, NUL-terminated (its length; 0 for none); the number of records and each record's ids.
typedef struct {
  u16 platform, encoding, language, name_id;
} ek_ttf_name_t;
sp_mem_slice_t ek_ttf_name(const ek_ttf_t *font, u32 platform, u32 encoding, u32 language, u32 name_id);
u32            ek_ttf_name_count(const ek_ttf_t *font);
ek_ttf_name_t  ek_ttf_name_at(const ek_ttf_t *font, u32 index);
u32            ek_ttf_name_default(const ek_ttf_t *font, c8 *out, u32 cap);

typedef enum {
  EK_TTF_STYLE_ANY = 0,        // any style
  EK_TTF_STYLE_BOLD = 1,
  EK_TTF_STYLE_ITALIC = 2,
  EK_TTF_STYLE_UNDERSCORE = 4,
  EK_TTF_STYLE_NONE = 8,       // regular: none of the above
} ek_ttf_style_t;
// The font in file whose family name (and subfamily, or full name) is name (UTF-8) with style flags (head's
// macStyle, ek_ttf_style_t), as stb_truetype's FindMatchingFont: its index, or -1.
s32 ek_ttf_find(sp_mem_slice_t file, sp_str_t name, u32 style);

// A glyph's SVG document (the SVG table), empty for none. It may be gzip-compressed (it starts 1F 8B).
sp_mem_slice_t ek_ttf_svg(const ek_ttf_t *font, u32 glyph);

// Variations. The axes (up to cap written; the count), the named instances' count and their coordinates, and the
// instance to read: user coordinates for each axis (count of them; the rest at their default), normalized and
// mapped through avar. A font without variations ignores it.
u32  ek_ttf_axes(const ek_ttf_t *font, ek_ttf_axis_t *out, u32 cap);
u32  ek_ttf_named_instances(const ek_ttf_t *font);
bool ek_ttf_named_instance(const ek_ttf_t *font, u32 index, f32 *coords, u32 cap, u16 *name_id);
void ek_ttf_set_variation(ek_ttf_t *font, const f32 *user, u32 count);

#endif
