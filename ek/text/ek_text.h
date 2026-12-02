#ifndef EK_TEXT_H
#define EK_TEXT_H

#include "base/ek_arena.h"
#include "base/ek_handle.h"
#include "base/ek_lane.h"
#include "base/ek_math.h"

// Text, the L2 service: fonts, glyph outlines, shaping, line layout and glyph
// rasterizing. No GPU and no OS: the API layer reads font files and draws
// what this produces.
//
// Units. Everything here is in ems (the font's size: 1.0 = one em), so a
// shaped or laid-out string is the same at every size; multiply by the pixel
// size to draw. Outlines are y up from the baseline (the font's convention);
// layout positions are y down (the screen's), from the first line's baseline.
//
// Fonts load on lane 0 while no lane shapes. Shaping, layout and outlines
// work on any lane: each lane keeps its own shaper (kb_text_shape) and its
// own cache of shaped strings, so lanes never wait on each other, and the
// result doesn't depend on which lane asked.
//
// Fonts are trusted assets: stb_truetype and kb_text_shape are not safe on
// files from strangers (mods, downloads).

typedef struct ek_text ek_text_t;
typedef struct { u32 v; } ek_font_h;

#define EK_TEXT_MAX_FONTS 64u
#define EK_TEXT_MAX_FALLBACKS 7u // a chain is the font and up to this many fallbacks

typedef struct {
  f32 ascent;   // em, above the baseline (positive)
  f32 descent;  // em, below it (negative)
  f32 line_gap; // em: line height = ascent - descent + line_gap
  f32 cap_height, x_height;
  f32 units_per_em;
  u32 glyph_count;
} ek_font_info_t;

// Creates the service in arena (which must outlive it).
ek_text_t *ek_text_create(ek_arena_t *arena);
void       ek_text_destroy(ek_text_t *t); // frees every font's memory

// A TrueType or OpenType font from its file's bytes (copied: the caller's may
// go). name is for logs. Null when the bytes aren't a font both libraries read.
ek_font_h      ek_text_font_load(ek_text_t *t, sp_mem_slice_t file, sp_str_t name);
void           ek_text_font_unload(ek_text_t *t, ek_font_h font);
bool           ek_text_font_alive(ek_text_t *t, ek_font_h font);
ek_font_info_t ek_text_font_info(ek_text_t *t, ek_font_h font);
// Glyphs the font lacks come from its fallbacks, tried in the order added.
// False when the chain is full or either font is dead.
bool           ek_text_font_add_fallback(ek_text_t *t, ek_font_h font, ek_font_h fallback);
// The chain's fonts: [0] is font itself. Returns the count.
u32            ek_text_font_chain(ek_text_t *t, ek_font_h font, ek_font_h chain[1 + EK_TEXT_MAX_FALLBACKS]);

// ---------------------------------------------------------------------------
// Outlines. A glyph is closed contours of quadratic Bézier curves (cubics,
// from CFF fonts, are split into quadratics within EK_TEXT_CUBIC_TOLERANCE).
// The rasterizer, Slug and the distance fields all read this one form.

#define EK_TEXT_CUBIC_TOLERANCE (1.0f / 4096.0f) // em

// ek_curve_t (base/ek_math.h): a quadratic or a line.

typedef struct {
  ek_curve_t *curves;
  u32 curve_count;
  u32 *contour_ends; // contour i is curves [contour_ends[i - 1], contour_ends[i]) (0 for i = 0)
  u32 contour_count;
  ek_rect_t bounds;  // em, y up: x, y the minimum corner; empty for blank glyphs (space)
  f32 advance;       // em, unshaped
} ek_glyph_outline_t;

u32  ek_text_glyph_index(ek_text_t *t, ek_font_h font, u32 codepoint); // 0: the font's missing glyph

typedef struct {
  f32 advance;      // em, unshaped horizontal advance
  f32 x0, y0, x1, y1; // ink box in ems, y up from baseline (all 0 for blank glyphs)
} ek_glyph_metrics_t;

bool ek_text_glyph_metrics(ek_text_t *t, ek_font_h font, u32 glyph, ek_glyph_metrics_t *out);

// OpenType MATH table (em units, y up). Present in OpenType math fonts such as
// Latin Modern Math; fonts without a MATH table return false / 0.
typedef struct {
  bool present;
  f32 script_scale;                 // e.g. 0.70 (scriptPercentScaleDown / 100)
  f32 script_script_scale;          // e.g. 0.50 (scriptScriptPercentScaleDown / 100)
  f32 delimited_sub_formula_min_h;
  f32 display_operator_min_height;
  f32 math_leading;
  f32 axis_height;
  f32 accent_base_height;
  f32 flattened_accent_base_height;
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
  f32 radical_degree_bottom_raise; // fraction (radicalDegreeBottomRaisePercent / 100)
  f32 min_connector_overlap;
} ek_latex_constants_t;

typedef struct {
  u32 glyph;
  f32 advance; // em (vertical height or horizontal width)
} ek_latex_variant_t;

typedef struct {
  u32 glyph;
  f32 start_connector; // em
  f32 end_connector;   // em
  f32 full_advance;    // em
  bool extender;       // true: may be repeated to reach target size
} ek_latex_part_t;

#define EK_LATEX_MAX_VARIANTS 16u
#define EK_LATEX_MAX_PARTS    16u

typedef struct {
  f32 italics_correction; // em
  u32 part_count;
  ek_latex_part_t parts[EK_LATEX_MAX_PARTS];
} ek_latex_assembly_t;

bool ek_text_math_constants(ek_text_t *t, ek_font_h font, ek_latex_constants_t *out);
f32  ek_text_math_italic_corr(ek_text_t *t, ek_font_h font, u32 glyph);
bool ek_text_math_accent_x(ek_text_t *t, ek_font_h font, u32 glyph, f32 *out_x);
u32  ek_text_math_variants(ek_text_t *t, ek_font_h font, u32 glyph, bool vertical, ek_latex_variant_t *out, u32 cap);
bool ek_text_math_assembly(ek_text_t *t, ek_font_h font, u32 glyph, bool vertical, ek_latex_assembly_t *out);

// Colour glyphs (emoji): a COLRv0 font draws some glyphs as layers of other
// glyphs, each in a colour of its palette (palette 0) or the text's own
// (foreground), bottom first. Returns the layer count (0: an ordinary glyph);
// writes at most cap. Any lane.
#define EK_TEXT_MAX_LAYERS 64u
typedef struct {
  u32 glyph;
  ek_color_t color; // sRGB, straight alpha
  bool foreground;  // the text's colour instead
} ek_glyph_layer_t;
u32  ek_text_glyph_layers(ek_text_t *t, ek_font_h font, u32 glyph, ek_glyph_layer_t *out, u32 cap);
// The glyph's outline in arena. False (and an empty outline) on a bad glyph
// index; a blank glyph is true with no curves.
bool ek_text_glyph_outline(ek_text_t *t, ek_font_h font, u32 glyph, ek_arena_t *arena, ek_glyph_outline_t *out);

// Coverage bitmaps: 8 bits a pixel, rows packed, the top row first. The
// top left pixel's corner is (x, y) pixels from the glyph's origin (y down).
typedef struct {
  u8 *pixels;
  s32 width, height;
  s32 x, y;
  u8 channels; // bytes a pixel: 1 (coverage, SDF) or 4 (MTSDF)
} ek_glyph_bitmap_t;

// stb_truetype's own rendering of a glyph, for tests to hold ours to. size is
// pixels per em; shift the subpixel origin. Empty (true) for blank glyphs.
bool ek_text_glyph_reference(ek_text_t *t, ek_font_h font, u32 glyph, f32 size, f32 shift_x, f32 shift_y,
                             ek_arena_t *arena, ek_glyph_bitmap_t *out);

// Our rasterizer: the glyph's exact coverage (nonzero winding) at size pixels
// per em, the origin at (shift_x, shift_y) pixels (subpixel positioning).
// Pixels in arena. False only for glyphs past 2048 pixels a side.
bool ek_text_raster(const ek_glyph_outline_t *outline, f32 size, f32 shift_x, f32 shift_y, ek_arena_t *arena,
                    ek_glyph_bitmap_t *out);

// A distance field of the glyph (ek_field.c) at size pixels per em, spanning
// range pixels (half inside, half outside the outline; 0.5 is the edge).
// multi: MTSDF (RGBA: multi-channel pseudo-distances, the true distance in
// alpha); else SDF (one channel, the true distance). False past 1024 a side.
#define EK_FIELD_SIZE 40.0f // pixels per em the atlas builds fields at
#define EK_FIELD_RANGE 16.0f // pixels of distance a field spans (outlines and glows reach half of it past the outline)
bool ek_text_field(const ek_glyph_outline_t *outline, f32 size, f32 range, bool multi, ek_arena_t *arena,
                   ek_glyph_bitmap_t *out);

// ---------------------------------------------------------------------------
// The glyph atlas: rasterized glyphs packed into pages of coverage (R8),
// shared by every lane. A glyph is rasterized once per (font, glyph, size,
// subpixel offset) by whichever lane meets it first, then found without
// locks. Pages hold their pixels here; the API layer uploads what changed
// to page textures before rendering. When every page is full the least
// recently drawn page is emptied at the start of a frame (never during one:
// a frame's sprites keep pointing at what they were given).

#define EK_ATLAS_PAGE_SIZE 1024u
#define EK_ATLAS_MAX_PAGES 8u
#define EK_ATLAS_SUBPIXELS 4u    // pen x offsets per pixel
#define EK_ATLAS_MAX_GLYPH 256   // pixels a side; bigger glyphs aren't the atlas's
#define EK_ATLAS_MAX_SIZE 1023.0f // pixels per em (the key holds size * 4 in 12 bits)

typedef struct ek_glyph_atlas ek_glyph_atlas_t;

// What an atlas holds. Fields ignore size and subpixel: each glyph is built
// once at EK_FIELD_SIZE and scaled when drawn.
typedef enum {
  EK_ATLAS_COVERAGE = 0, // R8: rasterized at each size
  EK_ATLAS_SDF,          // R8: true signed distance
  EK_ATLAS_MTSDF,        // RGBA8: multi-channel and true distance
} ek_atlas_kind_t;

typedef struct {
  u16 page;
  u16 x, y, width, height; // texels in the page (padding outside)
  s16 left, top;           // the bitmap's top left from the glyph's origin, pixels
} ek_atlas_glyph_t;

typedef enum {
  EK_ATLAS_OK = 0,
  EK_ATLAS_BLANK, // nothing to draw (a space, an empty glyph)
  EK_ATLAS_FULL,  // no room this frame: draw it another way
  EK_ATLAS_TOO_BIG,
  EK_ATLAS_BAD,   // dead font or bad glyph index
} ek_atlas_result_t;

ek_glyph_atlas_t *ek_glyph_atlas_create(ek_arena_t *arena, ek_text_t *text, ek_atlas_kind_t kind);
u32               ek_glyph_atlas_texel_bytes(ek_glyph_atlas_t *atlas);
void              ek_glyph_atlas_destroy(ek_glyph_atlas_t *atlas);
// The size the atlas rasterizes at for size: quarter pixels.
static inline f32 ek_glyph_atlas_size(f32 size) {
  return (f32)(u32)(size * 4.0f + 0.5f) * 0.25f;
}
// Any lane, between ek_glyph_atlas_frame calls. size is pixels per em (taken
// to quarter pixels), subpixel the pen's x fraction in EK_ATLAS_SUBPIXELS ths.
ek_atlas_result_t ek_glyph_atlas_get(ek_glyph_atlas_t *atlas, ek_font_h font, u32 glyph, f32 size, u32 subpixel,
                                     ek_atlas_glyph_t *out);
// Lane 0, before a frame's first ek_glyph_atlas_get. pages: how many pages
// the atlas may fill (the page textures that exist). Evicts a page when the
// last frame found them all full.
void ek_glyph_atlas_frame(ek_glyph_atlas_t *atlas, u64 frame, u32 pages);
u32  ek_glyph_atlas_pages_used(ek_glyph_atlas_t *atlas);
// Lane 0, outside frames' recording: the part of page that changed since the
// last call (false: none). pixels is the page's, rows EK_ATLAS_PAGE_SIZE
// texels apart.
bool ek_glyph_atlas_take_dirty(ek_glyph_atlas_t *atlas, u32 page, ek_rect_t *rect, const u8 **pixels);
// Gives back a rect taken whose upload failed: the next take includes it.
void ek_glyph_atlas_mark_dirty(ek_glyph_atlas_t *atlas, u32 page, ek_rect_t rect);

typedef struct {
  u64 glyphs;     // in the atlas now
  u64 rasterized; // since creation
  u64 evictions;  // pages emptied
} ek_atlas_stats_t;
ek_atlas_stats_t ek_glyph_atlas_stats(ek_glyph_atlas_t *atlas);

// ---------------------------------------------------------------------------
// Slug: glyph outlines a shader evaluates per pixel (ek_slug.c has the
// layout), exact at any size and under any transform. One store for every
// font, filled by whichever lane meets a glyph first and found without
// locks; the API layer mirrors it into the GPU's global buffer.

typedef struct ek_slug_store ek_slug_store_t;

typedef struct {
  u32 offset;       // words into the store
  u32 words;        // 0: blank
  ek_rect_t bounds; // em, y up
} ek_slug_glyph_t;

typedef enum {
  EK_SLUG_OK = 0,
  EK_SLUG_BLANK,
  EK_SLUG_FULL,
  EK_SLUG_TOO_BIG,
  EK_SLUG_BAD,
} ek_slug_result_t;

ek_slug_store_t *ek_slug_store_create(ek_arena_t *arena, ek_text_t *text, u64 bytes);
ek_slug_result_t ek_slug_get(ek_slug_store_t *store, ek_font_h font, u32 glyph, ek_slug_glyph_t *out); // any lane
// Lane 0, outside recording: the words appended since the last take.
bool ek_slug_take_dirty(ek_slug_store_t *store, u32 *first, u32 *count, const u32 **words);
void ek_slug_mark_dirty(ek_slug_store_t *store, u32 first, u32 count); // a take whose upload failed
u32  ek_slug_used(ek_slug_store_t *store);                             // words
const u32 *ek_slug_words(ek_slug_store_t *store);
// The shader's coverage at (x, y) ems from the glyph's origin, with ppe_x and
// ppe_y pixels per em along each axis (sprite.slang mirrors it); nonzero
// winding, or even-odd.
f32  ek_slug_coverage(const u32 *store, u32 offset, f32 x, f32 y, f32 ppe_x, f32 ppe_y, bool even_odd);
// A record made elsewhere (ek_slug_build) appended to the store for good:
// shapes that draw many times (SVG documents). Any lane. *offset: where.
ek_slug_result_t ek_slug_store_add(ek_slug_store_t *store, const u32 *words, u32 count, u32 *offset);
// A record for any outline (polygons and paths too, in their own units; the
// fill is nonzero): its length in words, 0 when it has no curves,
// UINT32_MAX when cap words aren't enough. Lists are 16-bit offsets: a record
// stays under 65536 words (about 8000 curves).
u32  ek_slug_build(const ek_glyph_outline_t *outline, u32 *words, u32 cap);

// ---------------------------------------------------------------------------
// Shaping: a UTF-8 string through the font's chain into glyphs, by kb_text_shape
// (kerning, ligatures, marks, Arabic and Indic shaping, bidi runs, fallback).

enum {
  EK_SHAPED_BREAK = 1u << 0,   // a line may break before this glyph
  EK_SHAPED_HARD = 1u << 1,    // a line must break before this glyph
  EK_SHAPED_SPACE = 1u << 2,   // whitespace: hangs past a line's end
  EK_SHAPED_NEWLINE = 1u << 3, // a line terminator: no width, never drawn
  EK_SHAPED_RTL = 1u << 4,     // in a right-to-left run
};

typedef struct {
  u32 glyph;     // glyph index in its font
  u32 cluster;   // byte offset of the first character it came from
  f32 advance;   // em
  f32 dx, dy;    // em, from the pen, y up
  u16 font;      // index in the chain: 0 is the font asked for
  u16 flags;     // EK_SHAPED_*
} ek_shaped_glyph_t;

typedef struct {
  u32 first, count; // glyphs, left to right on screen (right-to-left runs come reversed)
  bool rtl;
  bool paragraph_rtl;
} ek_shaped_run_t;

typedef struct {
  ek_font_h font; // the chain's first font
  const ek_shaped_glyph_t *glyphs;
  u32 glyph_count;
  const ek_shaped_run_t *runs; // in the string's (logical) order
  u32 run_count;
  u32 text_len;
} ek_shaped_t;

typedef enum {
  EK_TEXT_DIR_AUTO = 0, // from the first strong character (Unicode's rule)
  EK_TEXT_DIR_LTR,
  EK_TEXT_DIR_RTL,
} ek_text_dir_t;

// Any lane. The result lives in this lane's cache and stays valid until the
// lane's next ek_text_shape. False (and empty) when the font is dead or the
// shaper fails (logged); empty text is true with no glyphs.
bool ek_text_shape(ek_text_t *t, ek_font_h font, sp_str_t text, ek_text_dir_t dir, ek_shaped_t *out);
// With OpenType features: "tnum, -liga, ss01=2" (on, off, a value). What
// isn't a feature in it, and features the font doesn't have, do nothing.
bool ek_text_shape_pro(ek_text_t *t, ek_font_h font, sp_str_t text, ek_text_dir_t dir, sp_str_t features, ek_shaped_t *out);
#define EK_TEXT_MAX_FEATURES 16u
typedef struct { u32 tag, value; } ek_text_feature_t; // the tag's first character lowest
u32  ek_text_features(sp_str_t list, ek_text_feature_t out[EK_TEXT_MAX_FEATURES]);

// Cache counters for this lane since its last reset (EK_PERF, tests).
typedef struct {
  u64 hits, misses, evictions;
} ek_text_cache_stats_t;
ek_text_cache_stats_t ek_text_cache_stats(ek_text_t *t);

// ---------------------------------------------------------------------------
// Layout: lines from a shaped string. Pure: any lane, results in arena.

typedef enum {
  EK_TEXT_ALIGN_START = 0, // left for left-to-right paragraphs, right for right-to-left ones
  EK_TEXT_ALIGN_END,
  EK_TEXT_ALIGN_LEFT,
  EK_TEXT_ALIGN_CENTER,
  EK_TEXT_ALIGN_RIGHT,
} ek_text_align_t;

typedef struct {
  f32 wrap;        // em; 0: lines break only at newlines
  f32 line_height; // em; 0: the font's (ascent - descent + gap)
  f32 spacing;     // em added after every glyph (letter spacing)
  ek_text_align_t align;
} ek_layout_desc_t;

typedef struct {
  u32 glyph;
  u16 font;     // chain index
  u16 flags;    // EK_SHAPED_*
  u32 cluster;
  f32 x, y;     // em: the glyph's origin, y down from the first baseline
} ek_placed_glyph_t;

typedef struct {
  u32 first, count;       // glyphs, left to right
  u32 text_start, text_end; // bytes
  f32 x, width;           // em: the line's ink-free extent after alignment, trailing spaces out
  f32 baseline;           // em, y down from the first line's
} ek_text_line_t;

typedef struct {
  ek_placed_glyph_t *glyphs; // only drawn ones: no spaces, no newlines
  u32 glyph_count;
  ek_text_line_t *lines;
  u32 line_count;
  f32 width;               // em: the widest line (the wrap width when aligned within one)
  f32 height;              // em: from the first line's top (ascent above its baseline) to the last's bottom
  f32 ascent, line_height; // em, of the chain's first font
} ek_layout_t;

void ek_text_layout(ek_text_t *t, const ek_shaped_t *shaped, const ek_layout_desc_t *desc, ek_arena_t *arena,
                    ek_layout_t *out);

#endif
