#ifndef EK_VECTOR_H
#define EK_VECTOR_H

#include "base/ek_arena.h"
#include "base/ek_math.h"

// Vector graphics, the L2 service: shapes built from lines and curves, their
// polylines for strokes, and SVG documents parsed into shapes with paints.
// Pure: no GPU, no OS, no other service. The API layer fills shapes through
// Slug (text/ek_slug.c builds records from ek_curve_t lists) and strokes them
// through the renderer's polylines (docs/plans/vector-2d.md).

// ---------------------------------------------------------------------------
// Shapes: contours of lines and quadratic curves in the caller's units
// (pixels, usually; y down). Cubics and arcs become quadratics as they are
// added, within tolerance. Memory is fixed at ek_shape_make: curves past
// capacity are dropped and overflow is set (drawing it logs once).
//
// A contour starts at a move (or at the first curve, from the last point)
// and ends at the next move, a close, or the end. Fills close open contours
// with a straight line; strokes leave them open, with caps.

#define EK_SHAPE_CLOSED 0x80000000u // in ends[]: the contour was closed
#define EK_SHAPE_TOLERANCE (1.0f / 256.0f) // the default: exact to a quarter pixel at 64x zoom

typedef struct {
  ek_curve_t *curves;
  u32 curve_count, capacity;
  u32 *ends;            // contour i is curves [end(i - 1), end(i)), end = ends[i] & ~EK_SHAPE_CLOSED
  u32 contour_count;    // finished contours; curves after the last end are an open one
  ek_vec2_t start, pen; // the current contour's first point; where the next curve starts
  bool overflow;        // curves were dropped
  f32 tolerance;        // units; 0 (zeroed shapes): EK_SHAPE_TOLERANCE
  ek_rect_t bounds;     // every point, control points included (the curves' hull); empty without curves
} ek_shape_t;

// Room for capacity curves (and as many contours) from arena.
ek_shape_t ek_shape_make(ek_arena_t *arena, u32 capacity);
void       ek_shape_reset(ek_shape_t *s); // empty again, the same memory

void ek_shape_move(ek_shape_t *s, ek_vec2_t p);
void ek_shape_line(ek_shape_t *s, ek_vec2_t p);
void ek_shape_quad(ek_shape_t *s, ek_vec2_t control, ek_vec2_t p);
void ek_shape_cubic(ek_shape_t *s, ek_vec2_t c1, ek_vec2_t c2, ek_vec2_t p);
// An elliptical arc about center from start to end degrees (clockwise on a
// y-down screen, 0 along +x; end < start goes the other way): a line from the
// pen to its first point when a contour is open, else a move there.
void ek_shape_arc(ek_shape_t *s, ek_vec2_t center, ek_vec2_t radii, f32 start, f32 end);
// SVG's arc command: from the pen to p on an ellipse of radii turned rotation
// degrees; large and sweep pick one of the four arcs (SVG's flags).
void ek_shape_arc_to(ek_shape_t *s, ek_vec2_t radii, f32 rotation, bool large, bool sweep, ek_vec2_t p);
void ek_shape_close(ek_shape_t *s);

// Whole contours, closed.
void ek_shape_rect(ek_shape_t *s, ek_rect_t r, f32 radius);
void ek_shape_ellipse(ek_shape_t *s, ek_vec2_t center, ek_vec2_t radii);
void ek_shape_circle(ek_shape_t *s, ek_vec2_t center, f32 radius);
void ek_shape_polygon(ek_shape_t *s, const ek_vec2_t *points, u32 count, bool closed);
// SVG path data ("M10 10 h20 a5 5 0 0 1 5 5 z"): every command, relative and
// absolute. False at the first syntax error; what came before it stays.
bool ek_shape_svg_path(ek_shape_t *s, sp_str_t d);
// Moves every point (bounds follow).
void ek_shape_transform(ek_shape_t *s, const ek_affine_t *m);

// Reading: contour i's curves, open contours included.
u32  ek_shape_contours(const ek_shape_t *s);
void ek_shape_contour(const ek_shape_t *s, u32 i, u32 *first, u32 *count, bool *closed);
// Contour i as a polyline within tolerance units of its curves: the point
// count (out NULL: just count it). Closed contours don't repeat their first
// point. out takes at most cap points.
u32  ek_shape_flatten(const ek_shape_t *s, u32 contour, f32 tolerance, ek_vec2_t *out, u32 cap);
// The curves a fill needs: every contour, open ones closed with a line. out
// takes curve_count + ek_shape_contours() curves at most; returns the count.
u32  ek_shape_fill_curves(const ek_shape_t *s, ek_curve_t *out, u32 cap);
// Whether p is inside the fill (nonzero, or even-odd): hit tests.
bool ek_shape_contains(const ek_shape_t *s, ek_vec2_t p, bool even_odd);

// ---------------------------------------------------------------------------
// Morphs (ek_morph.c): one shape turning into another, manim's Transform. The
// contours pair nearest first (by centroid, then size); a contour left over
// pairs with a point at its centroid (it grows from nothing, or shrinks into
// one). A pair has one winding and the nearest start, and both are cut at
// both one's curve boundaries (by the share of their length), exactly: the
// shape at t is the pieces' points blended, corners stay corners, and the
// ends are the two shapes themselves.

#define EK_MORPH_SAMPLES 8u // even cuts every contour gets too (smoother turns between simple shapes)

typedef struct {
  u32 pairs, samples;
  u32 *first, *count;   // per pair: its first point, its pieces (quadratics)
  ek_vec2_t *points[2]; // per pair 2 * count + 1: on-curve, control, on-curve...
  bool *closed;
  u32 total;            // pieces, every pair's
  ek_shape_t ends[2];   // copies of the two shapes
} ek_morph_t;

ek_morph_t ek_morph_make(ek_arena_t *arena, const ek_shape_t *from, const ek_shape_t *to, u32 samples);
u32        ek_morph_capacity(const ek_morph_t *m); // the curves ek_morph_shape's out needs (ek_shape_make)
void       ek_morph_shape(const ek_morph_t *m, f32 t, ek_shape_t *out);
// The first t of each contour's outline, for strokes that draw themselves in
// (manim's Write): open until t reaches 1. lag 0..1 staggers the contours
// (0: all at once, 1: one after another). out needs s's curve count plus its
// contour count.
void       ek_shape_partial(const ek_shape_t *s, f32 t, f32 lag, ek_shape_t *out);

// ---------------------------------------------------------------------------
// SVG documents: the subset games and icon sets use. Elements: svg, g, path,
// rect, circle, ellipse, line, polyline, polygon, defs, linearGradient,
// radialGradient, stop, use (of those). Attributes and style="" properties:
// fill, stroke, *-opacity, opacity, fill-rule, stroke-width, -linecap,
// -linejoin, -miterlimit, -dasharray, -dashoffset, transform, display,
// visibility, viewBox, width, height. Not: CSS selectors (<style>), text,
// images, clip paths, masks, filters, patterns, markers; such elements are
// skipped and counted in ek_svg_doc_t.skipped.

#define EK_SVG_STOPS 4u // gradient stops kept (more are resampled to 4)

typedef enum {
  EK_SVG_PAINT_NONE = 0,
  EK_SVG_PAINT_COLOR,
  EK_SVG_PAINT_LINEAR,
  EK_SVG_PAINT_RADIAL,
} ek_svg_paint_kind_t;

typedef enum {
  EK_SVG_SPREAD_PAD = 0,
  EK_SVG_SPREAD_REFLECT,
  EK_SVG_SPREAD_REPEAT,
} ek_svg_spread_t;

// A paint, opacities folded into its colours' alpha. Gradients map a point
// p of the document to t: linear t = m[0] x + m[1] y + m[2]; radial t =
// |(m[0] x + m[1] y + m[2], m[3] x + m[4] y + m[5])| (any transform, exact).
typedef struct {
  ek_svg_paint_kind_t kind;
  ek_color_t color; // COLOR (gradients: their average, for anything that can't draw them)
  ek_svg_spread_t spread;
  u32 stop_count;
  f32 stops[EK_SVG_STOPS];
  ek_color_t colors[EK_SVG_STOPS];
  ek_affine_t m;
} ek_svg_paint_t;

typedef enum { EK_SVG_CAP_BUTT = 0, EK_SVG_CAP_ROUND, EK_SVG_CAP_SQUARE } ek_svg_cap_t;
typedef enum { EK_SVG_JOIN_MITER = 0, EK_SVG_JOIN_ROUND, EK_SVG_JOIN_BEVEL } ek_svg_join_t;

// One drawn element: its shape in document units (transforms applied).
typedef struct {
  ek_shape_t shape;
  ek_svg_paint_t fill, stroke;
  bool even_odd;
  f32 stroke_width;   // document units
  ek_svg_cap_t cap;
  ek_svg_join_t join;
  f32 miter_limit;
  f32 dash, gap, dash_offset; // the dash array's first pair (0: solid)
} ek_svg_item_t;

typedef struct {
  ek_svg_item_t *items;
  u32 item_count;
  ek_rect_t view;     // the viewBox (else 0 0 width height)
  f32 width, height;  // the intrinsic size (width and height, else the viewBox's)
  u32 skipped;        // elements or features left out
} ek_svg_doc_t;

// Parses text into arena. False (and a reason in error) when it isn't SVG
// at all; unsupported parts are skipped, not errors.
bool ek_svg_parse(sp_str_t text, ek_arena_t *arena, ek_svg_doc_t *out, sp_str_t *error);

// A CSS colour (#rgb, #rgba, #rrggbb, #rrggbbaa, rgb(), rgba(), the named
// colours): false when it isn't one.
bool ek_svg_color(sp_str_t s, ek_color_t *out);

#endif
