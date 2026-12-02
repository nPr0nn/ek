// Sample 27: an image editor, docked like sample 16, made of image/ek_image.h.
// Layers with blend modes and opacity, brushes and shapes drawn with exact
// antialiasing, text, flood fill, gradients, a magic wand, adjustments with a
// live preview, filters (blur, sharpen, emboss, glow, normal map, pixelate,
// posterize with dither), resizing and turning, palettes, undo, and files:
// PNG, JPEG, BMP, QOI and GIF out (a GIF of the layers as frames, a sprite
// sheet of them), anything stb reads in (a GIF's frames become layers). The
// picture is drawn with a texture updated in place (only the part that
// changed), mipmapped when zoomed out; the window can be captured back into a
// layer. Drop an image on the window to open it.
//
//   B brush  E eraser  L line  R rectangle  O ellipse  G fill  D gradient  T text  W wand  I picker  M move
//   [ ] brush size   Ctrl+Z / Ctrl+Y undo, redo   Ctrl+A / Ctrl+D select all, none   F fit   1 actual size
#include "ek.h"

#define LAYERS 8u
#define UNDO 12u
#define SIDE_MAX 2048u
#define FRAME_PAD 24.0f // the canvas's shadow

typedef enum { T_BRUSH, T_ERASER, T_LINE, T_RECT, T_ELLIPSE, T_FILL, T_GRADIENT, T_TEXT, T_WAND, T_PICKER, T_MOVE, T_COUNT } tool_kind_t;
static const char *const tool_names[T_COUNT] = { "Brush", "Eraser", "Line", "Rectangle", "Ellipse", "Fill", "Gradient", "Text", "Wand", "Picker", "Move" };
static const ek_ui_icon_t tool_icons[T_COUNT] = { EK_UI_ICON_EDIT, EK_UI_ICON_TRASH, EK_UI_ICON_MINUS, EK_UI_ICON_SQUARE, EK_UI_ICON_DOT, EK_UI_ICON_INBOX,
                                                  EK_UI_ICON_TREND_UP, EK_UI_ICON_TEXT, EK_UI_ICON_STAR, EK_UI_ICON_EYE, EK_UI_ICON_ARROW_RIGHT };
static const ek_key_t tool_keys[T_COUNT] = { EK_KEY_B, EK_KEY_E, EK_KEY_L, EK_KEY_R, EK_KEY_O, EK_KEY_G, EK_KEY_D, EK_KEY_T, EK_KEY_W, EK_KEY_I, EK_KEY_M };

typedef struct {
  ek_image_t image;
  c8 name[32];
  bool hidden;
  f32 opacity;
  ek_image_blend_t blend;
} layer_t;

typedef struct {
  c8 what[40];
  s32 layer;      // the layer it was before; -1: free slot
  ek_image_t image;
} undo_t;

typedef struct {
  // The document: its own arena, made again when its size changes.
  ek_arena_t *arena;
  u32 width, height;
  layer_t layers[LAYERS];
  u32 layer_count, current;
  ek_image_t comp;      // what the layers make, blended
  ek_image_t before;    // the current layer as the edit in progress began
  ek_image_t stroke;    // the brush's coverage so far
  ek_image_t selection; // white where selected; empty: everything
  ek_image_t original;  // as opened: what the difference compares with
  ek_image_t diff;
  undo_t undo[UNDO];
  u32 undo_count, undo_at; // the steps kept; how many of them are done
  ek_texture_t texture, texture_mips, overlay;
  bool mips_stale, overlay_stale;
  ek_image_rect_t dirty; // of comp, for the texture
  // The view.
  f32 zoom;
  ek_vec2_t pan; // the picture's top left from the canvas box's
  bool fit; // the view follows the canvas's size until zoomed or moved
  // Tools.
  tool_kind_t tool;
  ek_color_t color, color2;
  f32 size, opacity, tolerance, text_size;
  ek_image_blend_t blend;
  bool filled, connected, nearest;
  u32 gradient_kind;
  bool dragging;
  ek_vec2_t from, last, move;
  ek_image_rect_t stroke_rect;
  c8 text[128];
  ek_vec2_t text_at;
  // Panels.
  ek_image_adjust_t adjust;
  bool adjusting;
  f32 blur, sharpen, glow, normal, pixel;
  ek_color_t glow_color;
  u32 posterize, dither;
  ek_color_t palette[16];
  u32 palette_count;
  u32 new_w, new_h, resize_filter;
  s32 resize_w, resize_h, canvas_w, canvas_h;
  u32 format, quality;
  f32 frame_seconds;
  bool show_diff;
  ek_image_diff_t diff_stats;
  // Files.
  ek_ui_file_dialog_t open_dialog, save_dialog;
  ek_readback_t capture;
  ek_texture_t checker, shadow;
  c8 status[160];
  ek_ui_t *ui;
} editor_t;

// The status line.
#define SAY(s, ...)                                                       \
  do {                                                                    \
    sp_str_r say_ = sp_fmt_buf((s)->status, sizeof((s)->status) - 1u, __VA_ARGS__); \
    (s)->status[say_.err ? 0 : say_.value.len] = 0;                       \
  } while (0)

static void set_text(c8 *dst, u32 cap, const char *src) {
  u32 n = 0;
  while (src[n] && n + 1u < cap) dst[n] = src[n], n++;
  dst[n] = 0;
}

static ek_image_rect_t whole(editor_t *s) { return (ek_image_rect_t){ 0, 0, (s32)s->width, (s32)s->height }; }

static ek_image_rect_t rect_union(ek_image_rect_t a, ek_image_rect_t b) {
  if (!a.width) return b;
  if (!b.width) return a;
  s32 x0 = EK_MIN(a.x, b.x), y0 = EK_MIN(a.y, b.y), x1 = EK_MAX(a.x + a.width, b.x + b.width), y1 = EK_MAX(a.y + a.height, b.y + b.height);
  return (ek_image_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

static ek_image_rect_t rect_clip(editor_t *s, ek_image_rect_t r) {
  s32 x0 = EK_MAX(r.x, 0), y0 = EK_MAX(r.y, 0), x1 = EK_MIN(r.x + r.width, (s32)s->width), y1 = EK_MIN(r.y + r.height, (s32)s->height);
  return x1 > x0 && y1 > y0 ? (ek_image_rect_t){ x0, y0, x1 - x0, y1 - y0 } : (ek_image_rect_t){0};
}

static layer_t *cur(editor_t *s) { return &s->layers[s->current]; }

// --- the document ---

static void comp_update(editor_t *s, ek_image_rect_t r) {
  r = rect_clip(s, r);
  if (!r.width) return;
  ek_image_fill_rect(s->comp, r, EK_BLANK, EK_IMAGE_REPLACE);
  for (u32 i = 0; i < s->layer_count; i++) {
    const layer_t *l = &s->layers[i];
    if (l->hidden) continue;
    ek_image_draw_pro(s->comp, l->image, &(ek_image_draw_t){ .clip = r, .blend = l->blend, .tint = ek_color_fade(EK_WHITE, l->opacity) });
  }
  if (s->show_diff && s->diff.rgba) ek_image_draw_pro(s->comp, s->diff, &(ek_image_draw_t){ .clip = r, .blend = EK_IMAGE_REPLACE });
  s->dirty = rect_union(s->dirty, r);
  s->mips_stale = true;
}

static void doc_make(ek_t *e, editor_t *s, u32 w, u32 h) {
  if (s->arena) ek_arena_destroy(s->arena);
  if (s->texture.v) ek_texture_unload(e, s->texture), ek_texture_unload(e, s->texture_mips), ek_texture_unload(e, s->overlay);
  w = EK_CLAMP(w, 1u, SIDE_MAX);
  h = EK_CLAMP(h, 1u, SIDE_MAX);
  s->arena = ek_arena_create(EK_GB(2));
  s->width = w;
  s->height = h;
  s->layer_count = 0;
  s->current = 0;
  for (u32 i = 0; i < UNDO; i++) s->undo[i] = (undo_t){ .layer = -1, .image = ek_image_make(s->arena, w, h, EK_BLANK) };
  for (u32 i = 0; i < LAYERS; i++) s->layers[i].image = ek_image_make(s->arena, w, h, EK_BLANK);
  s->undo_count = s->undo_at = 0;
  s->comp = ek_image_make(s->arena, w, h, EK_BLANK);
  s->before = ek_image_make(s->arena, w, h, EK_BLANK);
  s->stroke = ek_image_make(s->arena, w, h, EK_BLANK);
  s->original = ek_image_make(s->arena, w, h, EK_BLANK);
  s->diff = (ek_image_t){0};
  s->selection = (ek_image_t){0};
  s->texture = ek_texture_from_image(e, s->comp, NULL);
  s->texture_mips = ek_texture_from_image(e, s->comp, &(ek_texture_config_t){ .mipmaps = true });
  s->overlay = ek_texture_create(e, w, h, NULL);
  s->fit = true;
  s->canvas_w = s->resize_w = (s32)w;
  s->canvas_h = s->resize_h = (s32)h;
}

static layer_t *layer_add(editor_t *s, const char *name, ek_image_t from) {
  if (s->layer_count == LAYERS) {
    SAY(s, "{} layers at the most", sp_fmt_uint(LAYERS));
    return NULL;
  }
  u32 at = s->layer_count ? s->current + 1u : 0u;
  ek_image_t keep = s->layers[s->layer_count].image; // the slot's pixels move with it
  EK_MEM_MOVE(&s->layers[at + 1u], &s->layers[at], (s->layer_count - at) * sizeof(layer_t));
  layer_t *l = &s->layers[at];
  *l = (layer_t){ .image = keep, .opacity = 1.0f };
  set_text(l->name, sizeof(l->name), name);
  ek_image_fill_rect(l->image, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
  if (from.rgba) ek_image_draw_pro(l->image, from, &(ek_image_draw_t){ .blend = EK_IMAGE_REPLACE });
  s->layer_count++;
  s->current = at;
  // Undo entries name layers by place: those above moved up.
  for (u32 i = 0; i < UNDO; i++) if (s->undo[i].layer >= (s32)at) s->undo[i].layer++;
  return l;
}

// The current layer as it is now goes on the undo list, before an edit to it.
static void undo_push(editor_t *s, const char *what) {
  if (s->undo_at < s->undo_count) s->undo_count = s->undo_at; // redo is gone
  if (s->undo_count == UNDO) { // the oldest goes; its pixels are reused
    undo_t first = s->undo[0];
    EK_MEM_MOVE(&s->undo[0], &s->undo[1], (UNDO - 1u) * sizeof(undo_t));
    s->undo[UNDO - 1u] = first;
    s->undo_count--;
    s->undo_at = s->undo_count;
  }
  undo_t *u = &s->undo[s->undo_count++];
  s->undo_at = s->undo_count;
  set_text(u->what, sizeof(u->what), what);
  u->layer = (s32)s->current;
  EK_MEM_COPY(u->image.rgba, cur(s)->image.rgba, (u64)s->width * s->height * 4u);
}

// Swaps a step's pixels with its layer's: undoing and redoing are the same.
static void undo_swap(editor_t *s, undo_t *u) {
  if (u->layer < 0 || (u32)u->layer >= s->layer_count) return;
  ek_image_t t = s->layers[u->layer].image;
  s->layers[u->layer].image = u->image;
  u->image = t;
  s->current = (u32)u->layer;
  comp_update(s, whole(s));
}

static void undo(editor_t *s) {
  if (!s->undo_at) return;
  undo_swap(s, &s->undo[--s->undo_at]);
  SAY(s, "undid {}", sp_fmt_cstr(s->undo[s->undo_at].what));
}

static void redo(editor_t *s) {
  if (s->undo_at == s->undo_count) return;
  undo_swap(s, &s->undo[s->undo_at++]);
  SAY(s, "redid {}", sp_fmt_cstr(s->undo[s->undo_at - 1u].what));
}

static void select_none(editor_t *s) {
  s->selection = (ek_image_t){0};
  s->overlay_stale = true;
}

// A picture to start with: a dusk sky, hills of noise, a sun with a glow, a title.
static void doc_example(ek_t *e, editor_t *s) {
  doc_make(e, s, 640, 400);
  ek_temp_t t = ek_scratch_begin(NULL);
  const ek_color_t sky[3] = { EK_COLOR(28, 30, 80, 255), EK_COLOR(200, 90, 120, 255), EK_COLOR(255, 190, 110, 255) };
  layer_add(s, "Sky", ek_image_gradient(t.arena, s->width, s->height, &(ek_image_gradient_t){ .colors = sky, .count = 3 }));
  layer_t *sun = layer_add(s, "Sun", (ek_image_t){0});
  ek_shape_t disc = ek_shape_make(t.arena, 64);
  ek_shape_circle(&disc, (ek_vec2_t){ 430, 250 }, 60);
  ek_image_fill_shape(t.arena, sun->image, &disc, (ek_vec2_t){0}, &(ek_image_paint_t){ .color = EK_COLOR(255, 236, 180, 255) });
  ek_image_t glow = ek_image_outline(t.arena, sun->image, &(ek_image_outline_t){ .width = 4, .softness = 40, .color = EK_COLOR(255, 170, 90, 160), .only = true });
  ek_image_draw_pro(sun->image, glow, &(ek_image_draw_t){ .position = { -45, -45 }, .blend = EK_IMAGE_SCREEN });
  sun->blend = EK_IMAGE_SCREEN;
  layer_t *hills = layer_add(s, "Hills", (ek_image_t){0});
  ek_image_t ground = ek_image_noise(t.arena, s->width, s->height, &(ek_noise_pattern_t){ .octaves = 5, .seed = 27, .ridged = true }, 90,
                                     EK_COLOR(20, 40, 50, 255), EK_COLOR(60, 110, 90, 255));
  ek_shape_t ridge = ek_shape_make(t.arena, 128);
  ek_shape_move(&ridge, (ek_vec2_t){ 0, 400 });
  for (u32 i = 0; i <= 64u; i++) {
    f32 x = (f32)i * 10.0f;
    ek_shape_line(&ridge, (ek_vec2_t){ x, 290.0f + 50.0f * ek_noise_2d(&(ek_noise_pattern_t){ .octaves = 3, .seed = 4 }, x / 160.0f, 0.5f) });
  }
  ek_shape_line(&ridge, (ek_vec2_t){ 640, 400 });
  ek_shape_close(&ridge);
  ek_image_fill_shape(t.arena, hills->image, &ridge, (ek_vec2_t){0}, &(ek_image_paint_t){ .pattern = ground });
  layer_t *title = layer_add(s, "Title", (ek_image_t){0});
  ek_image_draw_text(e, t.arena, title->image, sp_str_lit("ek images"), (ek_vec2_t){ 40, 50 },
                     &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = 64, .color = EK_COLOR(255, 250, 240, 255) }, NULL);
  ek_image_t shadow = ek_image_outline(t.arena, title->image, &(ek_image_outline_t){ .width = 1, .softness = 8, .color = EK_COLOR(10, 10, 30, 200), .only = true });
  ek_image_draw_pro(title->image, shadow, &(ek_image_draw_t){ .position = { -6, -4 }, .blend = EK_IMAGE_OVER });
  ek_temp_end(t);
  comp_update(s, whole(s));
  EK_MEM_COPY(s->original.rgba, s->comp.rgba, (u64)s->width * s->height * 4u);
  SAY(s, "a picture made with the image calls: open one with the File menu or drop one on the window");
}

// A file's bytes as the document (a GIF's frames as layers).
static void doc_open(ek_t *e, editor_t *s, sp_mem_slice_t file, sp_str_t name) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  ek_image_anim_t anim;
  if (ek_image_decode_anim(t.arena, work, file, &anim) != EK_OK || !anim.count) {
    SAY(s, "{}: not an image I can read", sp_fmt_str(name));
  } else {
    ek_image_t first = anim.frames[0].image;
    if (first.width > SIDE_MAX || first.height > SIDE_MAX) { // made to fit
      f32 k = (f32)SIDE_MAX / (f32)EK_MAX(first.width, first.height);
      for (u32 i = 0; i < anim.count; i++) anim.frames[i].image = ek_image_resize(t.arena, anim.frames[i].image, (u32)((f32)first.width * k), (u32)((f32)first.height * k), EK_RESIZE_AREA);
      first = anim.frames[0].image;
    }
    doc_make(e, s, first.width, first.height);
    for (u32 i = 0; i < EK_MIN(anim.count, LAYERS); i++) {
      c8 label[32];
      sp_str_r l = sp_fmt_buf(label, sizeof(label) - 1u, anim.count > 1u ? "Frame {}" : "Image", sp_fmt_uint(i + 1u));
      label[l.err ? 0 : l.value.len] = 0;
      layer_add(s, label, anim.frames[i].image);
      if (i) s->layers[s->current].hidden = true;
    }
    s->current = 0;
    comp_update(s, whole(s));
    EK_MEM_COPY(s->original.rgba, s->comp.rgba, (u64)s->width * s->height * 4u);
    SAY(s, "{} ({} frames)", sp_fmt_str(name), sp_fmt_uint(anim.count));
  }
  ek_arena_destroy(work);
  ek_temp_end(t);
}

// A new size: every layer through fn (a resize, a crop, a turn), the history gone with the old size.
typedef ek_image_t layer_fn_t(ek_arena_t *arena, ek_image_t image, editor_t *s, u32 w, u32 h);

static void doc_reshape(ek_t *e, editor_t *s, u32 w, u32 h, layer_fn_t *fn, const char *what) {
  ek_arena_t *keep = ek_arena_create(EK_GB(2));
  layer_t layers[LAYERS];
  u32 count = s->layer_count, at = s->current;
  for (u32 i = 0; i < count; i++) {
    layers[i] = s->layers[i];
    layers[i].image = fn(keep, s->layers[i].image, s, w, h);
  }
  ek_image_t original = fn(keep, s->original, s, w, h);
  w = layers[0].image.width;
  h = layers[0].image.height;
  doc_make(e, s, w, h);
  for (u32 i = 0; i < count; i++) {
    layer_t *l = layer_add(s, layers[i].name, layers[i].image);
    l->hidden = layers[i].hidden, l->opacity = layers[i].opacity, l->blend = layers[i].blend;
  }
  ek_image_draw_pro(s->original, original, &(ek_image_draw_t){ .blend = EK_IMAGE_REPLACE });
  s->current = EK_MIN(at, s->layer_count - 1u);
  ek_arena_destroy(keep);
  comp_update(s, whole(s));
  SAY(s, "{}: {}x{} (the history starts again)", sp_fmt_cstr(what), sp_fmt_uint(w), sp_fmt_uint(h));
}

static ek_image_t fn_resize(ek_arena_t *a, ek_image_t i, editor_t *s, u32 w, u32 h) { return ek_image_resize(a, i, w, h, (ek_resize_filter_t)s->resize_filter); }
static ek_image_t fn_canvas(ek_arena_t *a, ek_image_t i, editor_t *s, u32 w, u32 h) {
  (void)s;
  return ek_image_copy(a, i, (ek_image_rect_t){ ((s32)i.width - (s32)w) / 2, ((s32)i.height - (s32)h) / 2, (s32)w, (s32)h }, EK_BLANK);
}
static ek_image_t fn_turn_right(ek_arena_t *a, ek_image_t i, editor_t *s, u32 w, u32 h) { (void)s, (void)w, (void)h; return ek_image_turn(a, i, 1); }
static ek_image_t fn_turn_left(ek_arena_t *a, ek_image_t i, editor_t *s, u32 w, u32 h) { (void)s, (void)w, (void)h; return ek_image_turn(a, i, -1); }
static ek_image_t fn_crop(ek_arena_t *a, ek_image_t i, editor_t *s, u32 w, u32 h) { // to the selection's (or the picture's) bounds
  (void)w, (void)h;
  ek_image_rect_t r = ek_image_bounds(s->selection.rgba ? s->selection : s->comp, 0);
  return ek_image_copy(a, i, r.width ? r : whole(s), EK_BLANK);
}

// --- painting ---

// The edit in progress: the layer as it was, then the brush's coverage, in the colour, through the selection.
static void stroke_apply(editor_t *s, ek_image_rect_t r) {
  r = rect_clip(s, r);
  if (!r.width) return;
  layer_t *l = cur(s);
  ek_image_draw_pro(l->image, s->before, &(ek_image_draw_t){ .src = r, .position = { (f32)r.x, (f32)r.y }, .blend = EK_IMAGE_REPLACE });
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_t through = s->stroke;
  if (s->selection.rgba) { // the coverage, only where selected
    through = ek_image_copy(t.arena, s->stroke, (ek_image_rect_t){0}, EK_BLANK);
    ek_image_draw_pro(through, s->selection, &(ek_image_draw_t){ .src = r, .position = { (f32)r.x, (f32)r.y }, .blend = EK_IMAGE_KEEP });
  }
  ek_curve_t box[4];
  const ek_vec2_t p[4] = { { (f32)r.x, (f32)r.y }, { (f32)(r.x + r.width), (f32)r.y }, { (f32)(r.x + r.width), (f32)(r.y + r.height) }, { (f32)r.x, (f32)(r.y + r.height) } };
  for (u32 k = 0; k < 4u; k++) box[k] = (ek_curve_t){ .p0 = p[k], .p2 = p[(k + 1u) % 4u], .line = true };
  ek_image_blend_t blend = s->tool == T_ERASER ? EK_IMAGE_ERASE : s->blend;
  ek_image_fill_curves(t.arena, l->image, box, 4, &(ek_image_paint_t){ .color = ek_color_fade(s->color, s->opacity), .blend = blend, .mask = through });
  ek_temp_end(t);
  comp_update(s, r);
}

static ek_image_rect_t around(ek_vec2_t a, ek_vec2_t b, f32 pad) {
  f32 x0 = EK_MIN(a.x, b.x) - pad, y0 = EK_MIN(a.y, b.y) - pad, x1 = EK_MAX(a.x, b.x) + pad, y1 = EK_MAX(a.y, b.y) + pad;
  return (ek_image_rect_t){ (s32)ek_floorf(x0), (s32)ek_floorf(y0), (s32)ek_ceilf(x1 - ek_floorf(x0)) + 1, (s32)ek_ceilf(y1 - ek_floorf(y0)) + 1 };
}

// A shape from the drag's start to p, into the stroke's coverage (it is cleared where the last one was).
static void shape_preview(editor_t *s, ek_vec2_t p) {
  ek_image_rect_t was = s->stroke_rect;
  ek_image_fill_rect(s->stroke, was, EK_BLANK, EK_IMAGE_REPLACE);
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_paint_t white = { .color = EK_WHITE };
  if (s->tool == T_LINE) {
    const ek_vec2_t pts[2] = { s->from, p };
    ek_image_stroke(t.arena, s->stroke, pts, 2, s->size, false, &white);
  } else {
    ek_shape_t shape = ek_shape_make(t.arena, 64);
    ek_rect_t r = { EK_MIN(s->from.x, p.x), EK_MIN(s->from.y, p.y), ek_absf(p.x - s->from.x), ek_absf(p.y - s->from.y) };
    if (s->tool == T_RECT) ek_shape_rect(&shape, r, 0);
    else ek_shape_ellipse(&shape, (ek_vec2_t){ r.x + r.width * 0.5f, r.y + r.height * 0.5f }, (ek_vec2_t){ r.width * 0.5f, r.height * 0.5f });
    if (s->filled) ek_image_fill_shape(t.arena, s->stroke, &shape, (ek_vec2_t){0}, &white);
    else ek_image_stroke_shape(t.arena, s->stroke, &shape, (ek_vec2_t){0}, s->size, &white);
  }
  ek_temp_end(t);
  s->stroke_rect = around(s->from, p, s->size + 2.0f);
  stroke_apply(s, rect_union(was, s->stroke_rect));
}

static void gradient_apply(editor_t *s, ek_vec2_t p) {
  layer_t *l = cur(s);
  EK_MEM_COPY(l->image.rgba, s->before.rgba, (u64)s->width * s->height * 4u);
  const ek_color_t colors[2] = { ek_color_fade(s->color, s->opacity), ek_color_fade(s->color2, s->opacity) };
  ek_image_gradient_t g = { .kind = (ek_image_gradient_kind_t)s->gradient_kind, .from = s->from, .to = p, .colors = colors, .count = 2 };
  if (ek_absf(p.x - s->from.x) + ek_absf(p.y - s->from.y) < 1.0f) g.to.x += 1.0f;
  ek_temp_t t = ek_scratch_begin(NULL);
  const ek_curve_t box[4] = { { .p0 = { 0, 0 }, .p2 = { (f32)s->width, 0 }, .line = true }, { .p0 = { (f32)s->width, 0 }, .p2 = { (f32)s->width, (f32)s->height }, .line = true },
                              { .p0 = { (f32)s->width, (f32)s->height }, .p2 = { 0, (f32)s->height }, .line = true }, { .p0 = { 0, (f32)s->height }, .p2 = { 0, 0 }, .line = true } };
  ek_image_fill_curves(t.arena, l->image, box, 4, &(ek_image_paint_t){ .gradient = &g, .blend = s->blend, .mask = s->selection });
  ek_temp_end(t);
  comp_update(s, whole(s));
}

static void move_apply(editor_t *s, ek_vec2_t offset) {
  layer_t *l = cur(s);
  ek_image_fill_rect(l->image, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
  ek_image_draw_pro(l->image, s->before, &(ek_image_draw_t){ .position = { ek_floorf(offset.x + 0.5f), ek_floorf(offset.y + 0.5f) }, .blend = EK_IMAGE_REPLACE });
  comp_update(s, whole(s));
}

// The canvas's mouse: press, drag, release, in the picture's pixels.
static void canvas_input(ek_t *e, editor_t *s, ek_ui_signal_t sig) {
  ek_vec2_t p = { (sig.mouse.x - s->pan.x) / s->zoom, (sig.mouse.y - s->pan.y) / s->zoom };
  if (sig.hovered) {
    f32 wheel = ek_mouse_wheel(e).y;
    if (wheel != 0.0f) { // about the mouse
      f32 z = EK_CLAMP(s->zoom * ek_exp2f(wheel * 0.25f), 0.05f, 32.0f);
      s->pan.x = sig.mouse.x - p.x * z;
      s->pan.y = sig.mouse.y - p.y * z;
      s->zoom = z;
      s->fit = false;
    }
  }
  if (ek_mouse_down(e, EK_MOUSE_MIDDLE) && sig.hovered) {
    ek_vec2_t d = ek_mouse_delta(e);
    s->pan.x += d.x;
    s->pan.y += d.y;
    s->fit = false;
  }
  layer_t *l = cur(s);
  if (sig.pressed) {
    s->from = s->last = p;
    switch (s->tool) {
      case T_PICKER: s->color = ek_image_at(s->comp, (s32)p.x, (s32)p.y); return;
      case T_WAND: {
        ek_image_t mask = ek_image_select(s->arena, s->comp, (s32)p.x, (s32)p.y, s->tolerance, s->connected);
        s->selection = mask; // the document's arena: a few selections a session are nothing
        s->overlay_stale = true;
        SAY(s, "selected what is like it: tolerance {}", sp_fmt_float((f64)s->tolerance));
        return;
      }
      case T_TEXT:
        s->text_at = p;
        ek_ui_popup_open(s->ui, sp_str_lit("Text"), NULL);
        return;
      case T_FILL: {
        undo_push(s, "fill");
        ek_temp_t t = ek_scratch_begin(NULL);
        ek_image_t mask = ek_image_select(t.arena, l->image, (s32)p.x, (s32)p.y, s->tolerance, s->connected);
        if (s->selection.rgba) ek_image_draw_pro(mask, s->selection, &(ek_image_draw_t){ .blend = EK_IMAGE_KEEP });
        ek_image_fill_rect(s->stroke, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
        ek_image_draw_pro(s->stroke, mask, &(ek_image_draw_t){ .blend = EK_IMAGE_REPLACE });
        ek_temp_end(t);
        EK_MEM_COPY(s->before.rgba, l->image.rgba, (u64)s->width * s->height * 4u);
        stroke_apply(s, whole(s));
        return;
      }
      case T_BRUSH:
      case T_ERASER:
      case T_LINE:
      case T_RECT:
      case T_ELLIPSE:
      case T_GRADIENT:
      case T_MOVE:
      case T_COUNT:
      default: break;
    }
    undo_push(s, tool_names[s->tool]);
    EK_MEM_COPY(s->before.rgba, l->image.rgba, (u64)s->width * s->height * 4u);
    ek_image_fill_rect(s->stroke, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
    s->stroke_rect = (ek_image_rect_t){0};
    s->dragging = true;
  }
  if (!s->dragging) return;
  if (sig.down) {
    if (s->tool == T_BRUSH || s->tool == T_ERASER) {
      if (sig.pressed || p.x != s->last.x || p.y != s->last.y) {
        const ek_vec2_t pts[2] = { s->last, p };
        ek_temp_t t = ek_scratch_begin(NULL);
        ek_image_stroke(t.arena, s->stroke, pts, sig.pressed ? 1u : 2u, s->size, false, &(ek_image_paint_t){ .color = EK_WHITE });
        ek_temp_end(t);
        ek_image_rect_t r = around(s->last, p, s->size);
        s->stroke_rect = rect_union(s->stroke_rect, r);
        stroke_apply(s, r);
      }
    } else if (s->tool == T_LINE || s->tool == T_RECT || s->tool == T_ELLIPSE) {
      shape_preview(s, p);
    } else if (s->tool == T_GRADIENT) {
      gradient_apply(s, p);
    } else if (s->tool == T_MOVE) {
      move_apply(s, (ek_vec2_t){ p.x - s->from.x, p.y - s->from.y });
    }
    s->last = p;
  }
  if (sig.released) s->dragging = false;
}

// --- panels ---

static void panel_tools(editor_t *s, ek_ui_t *ui) {
  for (u32 row = 0; row < T_COUNT; row += 4u) {
    EK_UI_ROW(ui) {
      for (u32 i = row; i < EK_MIN(row + 4u, (u32)T_COUNT); i++) {
        c8 key[24];
        sp_str_r k = sp_fmt_buf(key, sizeof(key), "##tool{}", sp_fmt_uint(i));
        ek_ui_signal_t b = ek_ui_button_icon(ui, k.value, tool_icons[i], (sp_str_t){0});
        if ((u32)s->tool == i) ek_ui_box_desc(b.box)->background = ek_ui_theme(ui)->accent;
        if (b.clicked) s->tool = (tool_kind_t)i;
        ek_ui_tooltip(ui, b, sp_cstr_as_str(tool_names[i]));
      }
    }
  }
  ek_ui_heading(ui, sp_cstr_as_str(tool_names[s->tool]));
  EK_UI_FORM(ui, "tool") {
    EK_UI_FORM_ROW(ui, "Colour") {
      ek_ui_color(ui, sp_str_lit("##color"), &s->color);
      ek_ui_color(ui, sp_str_lit("##color2"), &s->color2);
    }
    ek_ui_slider(ui, sp_str_lit("Size"), &s->size, 1, 200);
    ek_ui_slider(ui, sp_str_lit("Opacity"), &s->opacity, 0.01f, 1);
    const char *blends[EK_IMAGE_BLENDS];
    for (u32 i = 0; i < EK_IMAGE_BLENDS; i++) blends[i] = ek_image_blend_name((ek_image_blend_t)i);
    u32 blend = (u32)s->blend;
    ek_ui_dropdown(ui, sp_str_lit("Blend"), blends, EK_IMAGE_BLENDS, &blend);
    s->blend = (ek_image_blend_t)blend;
    if (s->tool == T_RECT || s->tool == T_ELLIPSE) EK_UI_FORM_ROW(ui, "Filled") ek_ui_toggle(ui, sp_str_lit("##filled"), &s->filled);
    if (s->tool == T_FILL || s->tool == T_WAND) {
      ek_ui_slider(ui, sp_str_lit("Tolerance"), &s->tolerance, 0, 1);
      EK_UI_FORM_ROW(ui, "Touching") ek_ui_toggle(ui, sp_str_lit("##connected"), &s->connected);
    }
    if (s->tool == T_GRADIENT) {
      const char *kinds[4] = { "Linear", "Radial", "Square", "Conic" };
      ek_ui_dropdown(ui, sp_str_lit("Kind"), kinds, 4, &s->gradient_kind);
    }
    if (s->tool == T_TEXT) ek_ui_slider(ui, sp_str_lit("Text size"), &s->text_size, 8, 200);
  }
  // Colour mixed in OKLab between the two: no grey middle.
  ek_ui_label_pro(ui, sp_str_lit("Between them, in OKLab"), &(ek_ui_label_t){ .weak = true, .scale = 0.85f });
  EK_UI_BOX(ui, "", .gap = 2) {
    for (u32 i = 0; i < 10u; i++) {
      ek_color_t c = ek_color_mix(s->color, s->color2, (f32)i / 9.0f);
      c8 key[16];
      sp_str_r k = sp_fmt_buf(key, sizeof(key), "mix{}", sp_fmt_uint(i));
      ek_ui_box_t *b = ek_ui_box_begin(ui, k.value, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(18), .height = EK_UI_FIXED(18), .background = c, .radius = 3, .flags = EK_UI_CLICKABLE });
      if (ek_ui_signal(ui, b).clicked) s->color = c;
      ek_ui_box_end(ui);
    }
  }
}

static void panel_layers(editor_t *s, ek_ui_t *ui) {
  for (u32 k = s->layer_count; k-- > 0;) { // the top one first
    layer_t *l = &s->layers[k];
    c8 key[24];
    sp_str_r r = sp_fmt_buf(key, sizeof(key), "layer{}", sp_fmt_uint(k));
    EK_UI_ROW(ui, .width = EK_UI_GROW()) {
      bool shown = !l->hidden;
      c8 eye[24];
      sp_str_r e2 = sp_fmt_buf(eye, sizeof(eye), "##eye{}", sp_fmt_uint(k));
      if (ek_ui_checkbox(ui, e2.value, &shown).changed) {
        l->hidden = !shown;
        comp_update(s, whole(s));
      }
      ek_ui_box_t *row = ek_ui_box_begin(ui, r.value, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .padding = EK_UI_PAD_XY(6, 3), .radius = 4,
        .background = k == s->current ? ek_ui_theme(ui)->background_pop : EK_BLANK, .flags = EK_UI_CLICKABLE | EK_UI_HOT_EFFECTS });
      ek_ui_label(ui, sp_cstr_as_str(l->name));
      if (ek_ui_signal(ui, row).clicked) s->current = k;
      ek_ui_box_end(ui);
    }
  }
  EK_UI_ROW(ui) {
    if (ek_ui_button_icon(ui, sp_str_lit("##add"), EK_UI_ICON_PLUS, sp_str_lit("New")).clicked) layer_add(s, "Layer", (ek_image_t){0});
    if (ek_ui_button_icon(ui, sp_str_lit("##dup"), EK_UI_ICON_COPY, sp_str_lit("Copy")).clicked) {
      layer_t was = *cur(s);
      layer_t *l = layer_add(s, "Copy", was.image);
      if (l) l->opacity = was.opacity, l->blend = was.blend;
      comp_update(s, whole(s));
    }
    if (ek_ui_button_icon(ui, sp_str_lit("##del"), EK_UI_ICON_TRASH, (sp_str_t){0}).clicked && s->layer_count > 1u) {
      ek_image_t keep = cur(s)->image;
      EK_MEM_MOVE(&s->layers[s->current], &s->layers[s->current + 1u], (s->layer_count - s->current - 1u) * sizeof(layer_t));
      s->layers[--s->layer_count].image = keep;
      for (u32 i = 0; i < UNDO; i++) s->undo[i].layer = -1; // the history named layers by place
      s->undo_count = s->undo_at = 0;
      s->current = EK_MIN(s->current, s->layer_count - 1u);
      comp_update(s, whole(s));
    }
    for (u32 up = 0; up < 2u; up++) {
      if (!ek_ui_button_icon(ui, up ? sp_str_lit("##up") : sp_str_lit("##down"), up ? EK_UI_ICON_ARROW_UP : EK_UI_ICON_ARROW_DOWN, (sp_str_t){0}).clicked) continue;
      u32 other = up ? s->current + 1u : s->current - 1u;
      if (other >= s->layer_count) continue;
      layer_t t = s->layers[other];
      s->layers[other] = s->layers[s->current];
      s->layers[s->current] = t;
      for (u32 i = 0; i < UNDO; i++) {
        if (s->undo[i].layer == (s32)other) s->undo[i].layer = (s32)s->current;
        else if (s->undo[i].layer == (s32)s->current) s->undo[i].layer = (s32)other;
      }
      s->current = other;
      comp_update(s, whole(s));
    }
  }
  layer_t *l = cur(s);
  EK_UI_FORM(ui, "layer") {
    ek_ui_text_field(ui, sp_str_lit("Name"), l->name, sizeof(l->name));
    if (ek_ui_slider(ui, sp_str_lit("Opacity##layer"), &l->opacity, 0, 1).changed) comp_update(s, whole(s));
    const char *blends[EK_IMAGE_BLENDS];
    for (u32 i = 0; i < EK_IMAGE_BLENDS; i++) blends[i] = ek_image_blend_name((ek_image_blend_t)i);
    u32 blend = (u32)l->blend;
    if (ek_ui_dropdown(ui, sp_str_lit("Blend##layer"), blends, EK_IMAGE_BLENDS, &blend).changed) {
      l->blend = (ek_image_blend_t)blend;
      comp_update(s, whole(s));
    }
  }
}

// Adjustments preview on the layer as it was when the first slider moved; Apply keeps them.
static void panel_adjust(editor_t *s, ek_ui_t *ui) {
  bool changed = false;
  EK_UI_FORM(ui, "adjust") {
    changed |= ek_ui_slider(ui, sp_str_lit("Exposure"), &s->adjust.exposure, -3, 3).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Contrast"), &s->adjust.contrast, -1, 1).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Saturation"), &s->adjust.saturation, -1, 1).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Hue"), &s->adjust.hue, -180, 180).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Temperature"), &s->adjust.temperature, -1, 1).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Gamma"), &s->adjust.gamma, 0.2f, 3).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Black"), &s->adjust.black, 0, 0.5f).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("White"), &s->adjust.white, 0.5f, 1).changed;
    EK_UI_FORM_ROW(ui, "Invert") changed |= ek_ui_toggle(ui, sp_str_lit("##invert"), &s->adjust.invert).changed;
  }
  if (changed) {
    if (!s->adjusting) {
      undo_push(s, "adjust");
      EK_MEM_COPY(s->before.rgba, cur(s)->image.rgba, (u64)s->width * s->height * 4u);
      s->adjusting = true;
    }
    EK_MEM_COPY(cur(s)->image.rgba, s->before.rgba, (u64)s->width * s->height * 4u);
    ek_image_adjust(cur(s)->image, &s->adjust);
    comp_update(s, whole(s));
  }
  EK_UI_ROW(ui) {
    ek_ui_disabled_push(ui, !s->adjusting);
    if (ek_ui_button_accent(ui, sp_str_lit("Apply")).clicked) s->adjusting = false, s->adjust = (ek_image_adjust_t){ .gamma = 1, .white = 1 };
    if (ek_ui_button(ui, sp_str_lit("Cancel")).clicked) {
      EK_MEM_COPY(cur(s)->image.rgba, s->before.rgba, (u64)s->width * s->height * 4u);
      s->adjusting = false;
      s->adjust = (ek_image_adjust_t){ .gamma = 1, .white = 1 };
      comp_update(s, whole(s));
    }
    ek_ui_disabled_pop(ui);
  }
}

static void filter_done(editor_t *s, const char *what) {
  comp_update(s, whole(s));
  SAY(s, "{} on {}", sp_fmt_cstr(what), sp_fmt_cstr(cur(s)->name));
}

static void panel_filters(editor_t *s, ek_ui_t *ui) {
  layer_t *l = cur(s);
  ek_temp_t t = ek_scratch_begin(NULL);
  EK_UI_FORM(ui, "filters") {
    ek_ui_slider(ui, sp_str_lit("Blur (px)"), &s->blur, 0.5f, 60);
    ek_ui_slider(ui, sp_str_lit("Sharpen"), &s->sharpen, 0.1f, 3);
    ek_ui_slider(ui, sp_str_lit("Glow (px)"), &s->glow, 1, 60);
    EK_UI_FORM_ROW(ui, "Glow colour") ek_ui_color(ui, sp_str_lit("##glow"), &s->glow_color);
    ek_ui_slider(ui, sp_str_lit("Pixel size"), &s->pixel, 2, 32);
    s32 colors = (s32)s->posterize;
    ek_ui_drag_s32(ui, sp_str_lit("Colours"), &colors, 0.2f, 2, 64);
    s->posterize = (u32)colors;
    const char *dithers[EK_DITHERS] = { "None", "Ordered", "Diffused" };
    ek_ui_dropdown(ui, sp_str_lit("Dither"), dithers, EK_DITHERS, &s->dither);
    ek_ui_slider(ui, sp_str_lit("Bumps"), &s->normal, 0.5f, 10);
  }
  const char *names[] = { "Blur", "Sharpen", "Emboss", "Edges", "Glow", "Pixelate", "Posterize", "Normal map", "Bleed", "Distance field", "Trim" };
  for (u32 i = 0; i < EK_ARRAY_COUNT(names); i++) {
    if (i % 3u == 0) ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = ek_ui_theme(ui)->gap });
    if (ek_ui_button(ui, sp_cstr_as_str(names[i])).clicked) {
      undo_push(s, names[i]);
      const f32 emboss[9] = { -2, -1, 0, -1, 1, 1, 0, 1, 2 }, edges[9] = { -1, -1, -1, -1, 8, -1, -1, -1, -1 };
      switch (i) {
        case 0: ek_image_blur(t.arena, l->image, s->blur); break;
        case 1: ek_image_sharpen(t.arena, l->image, 1.5f, s->sharpen); break;
        case 2: ek_image_convolve(t.arena, l->image, emboss, 3, 3, 1, 0.5f); break;
        case 3: ek_image_convolve(t.arena, l->image, edges, 3, 3, 1, 0); break;
        case 4: { // under the picture, as large as it
          ek_image_t g = ek_image_outline(t.arena, l->image, &(ek_image_outline_t){ .width = s->glow * 0.25f, .softness = s->glow, .color = s->glow_color });
          s32 pad = ((s32)g.width - (s32)s->width) / 2;
          ek_image_draw_pro(l->image, g, &(ek_image_draw_t){ .position = { (f32)-pad, (f32)-pad }, .blend = EK_IMAGE_REPLACE });
          break;
        }
        case 5: {
          u32 w = EK_MAX((u32)((f32)s->width / s->pixel), 1u), h = EK_MAX((u32)((f32)s->height / s->pixel), 1u);
          ek_image_t small_one = ek_image_resize(t.arena, l->image, w, h, EK_RESIZE_AREA);
          ek_image_t big = ek_image_resize(t.arena, small_one, s->width, s->height, EK_RESIZE_NEAREST);
          EK_MEM_COPY(l->image.rgba, big.rgba, (u64)s->width * s->height * 4u);
          break;
        }
        case 6: {
          s->palette_count = ek_image_palette(t.arena, l->image, s->palette, EK_MIN(s->posterize, 16u));
          ek_color_t pal[64];
          u32 n = ek_image_palette(t.arena, l->image, pal, s->posterize);
          ek_image_t keep_alpha = ek_image_copy(t.arena, l->image, (ek_image_rect_t){0}, EK_BLANK);
          ek_image_quantize(t.arena, l->image, pal, n, (ek_dither_t)s->dither);
          ek_image_channel(l->image, EK_CHANNEL_ALPHA, keep_alpha, EK_CHANNEL_ALPHA, false);
          break;
        }
        case 7: {
          ek_image_t n = ek_image_normal_map(t.arena, l->image, s->normal, true);
          EK_MEM_COPY(l->image.rgba, n.rgba, (u64)s->width * s->height * 4u);
          break;
        }
        case 8: ek_image_bleed(t.arena, l->image); break;
        case 9: {
          ek_image_t f = ek_image_field(t.arena, l->image, 16);
          ek_image_draw_pro(l->image, f, &(ek_image_draw_t){ .position = { -16, -16 }, .blend = EK_IMAGE_REPLACE });
          break;
        }
        default: {
          ek_image_rect_t b = ek_image_bounds(l->image, 0);
          ek_image_t trimmed = ek_image_copy(t.arena, l->image, b, EK_BLANK);
          ek_image_fill_rect(l->image, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
          ek_image_draw(l->image, trimmed, 0, 0); // to the top left
          break;
        }
      }
      filter_done(s, names[i]);
    }
    if (i % 3u == 2u || i + 1u == EK_ARRAY_COUNT(names)) ek_ui_box_end(ui);
  }
  ek_temp_end(t);
}

static void panel_image(ek_t *e, editor_t *s, ek_ui_t *ui) {
  ek_ui_labelf(ui, "{} x {} pixels, {} layers", sp_fmt_uint(s->width), sp_fmt_uint(s->height), sp_fmt_uint(s->layer_count));
  EK_UI_FORM(ui, "size") {
    ek_ui_drag_s32(ui, sp_str_lit("Width"), &s->resize_w, 1, 1, (s32)SIDE_MAX);
    ek_ui_drag_s32(ui, sp_str_lit("Height"), &s->resize_h, 1, 1, (s32)SIDE_MAX);
    const char *filters[EK_RESIZE_FILTERS] = { "Mitchell", "Lanczos", "Area", "Bilinear", "Nearest" };
    ek_ui_dropdown(ui, sp_str_lit("Filter"), filters, EK_RESIZE_FILTERS, &s->resize_filter);
  }
  EK_UI_ROW(ui) {
    if (ek_ui_button(ui, sp_str_lit("Resize")).clicked) doc_reshape(e, s, (u32)s->resize_w, (u32)s->resize_h, fn_resize, "resized");
    if (ek_ui_button(ui, sp_str_lit("Canvas size")).clicked) doc_reshape(e, s, (u32)s->resize_w, (u32)s->resize_h, fn_canvas, "canvas");
    if (ek_ui_button(ui, sp_str_lit("Crop")).clicked) doc_reshape(e, s, 0, 0, fn_crop, "cropped");
  }
  EK_UI_ROW(ui) {
    if (ek_ui_button_icon(ui, sp_str_lit("##left"), EK_UI_ICON_REFRESH, sp_str_lit("Turn left")).clicked) doc_reshape(e, s, 0, 0, fn_turn_left, "turned");
    if (ek_ui_button(ui, sp_str_lit("Turn right")).clicked) doc_reshape(e, s, 0, 0, fn_turn_right, "turned");
  }
  EK_UI_ROW(ui) {
    for (u32 k = 0; k < 2u; k++) {
      if (!ek_ui_button(ui, k ? sp_str_lit("Flip up") : sp_str_lit("Flip across")).clicked) continue;
      for (u32 i = 0; i < s->layer_count; i++) ek_image_flip(s->layers[i].image, !k, k);
      comp_update(s, whole(s));
    }
  }
  ek_ui_separator(ui);
  ek_ui_heading(ui, sp_str_lit("Palette"));
  if (ek_ui_button(ui, sp_str_lit("From the picture")).clicked) {
    ek_temp_t t = ek_scratch_begin(NULL);
    s->palette_count = ek_image_palette(t.arena, s->comp, s->palette, 16);
    ek_temp_end(t);
  }
  EK_UI_BOX(ui, "", .gap = 2) {
    for (u32 i = 0; i < s->palette_count; i++) {
      c8 key[16];
      sp_str_r k = sp_fmt_buf(key, sizeof(key), "pal{}", sp_fmt_uint(i));
      ek_ui_box_t *b = ek_ui_box_begin(ui, k.value, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(16), .height = EK_UI_FIXED(22), .background = s->palette[i], .radius = 2, .flags = EK_UI_CLICKABLE });
      if (ek_ui_signal(ui, b).clicked) s->color = s->palette[i];
      ek_ui_box_end(ui);
    }
  }
  ek_ui_separator(ui);
  ek_ui_heading(ui, sp_str_lit("Compare"));
  if (ek_ui_toggle(ui, sp_str_lit("Show the difference with the opened picture"), &s->show_diff).changed) {
    if (s->show_diff) {
      ek_image_t now = ek_image_copy(s->arena, s->comp, (ek_image_rect_t){0}, EK_BLANK);
      s->diff = ek_image_diff(s->arena, s->original, now, &s->diff_stats);
    }
    comp_update(s, whole(s));
  }
  if (s->show_diff) {
    ek_ui_labelf(ui, "{} pixels differ, by {} at the most", sp_fmt_uint(s->diff_stats.pixels), sp_fmt_uint(s->diff_stats.largest));
  }
}

static void panel_history(editor_t *s, ek_ui_t *ui) {
  EK_UI_ROW(ui) {
    if (ek_ui_button_icon(ui, sp_str_lit("##undo"), EK_UI_ICON_ARROW_LEFT, sp_str_lit("Undo")).clicked) undo(s);
    if (ek_ui_button_icon(ui, sp_str_lit("##redo"), EK_UI_ICON_ARROW_RIGHT, sp_str_lit("Redo")).clicked) redo(s);
  }
  for (u32 i = 0; i < s->undo_count; i++) {
    ek_ui_label_pro(ui, sp_cstr_as_str(s->undo[i].what), &(ek_ui_label_t){ .weak = i >= s->undo_at });
  }
  if (!s->undo_count) ek_ui_text_weak(ui, sp_str_lit("Nothing to undo."));
}

// --- files ---

static const char *const formats[EK_IMAGE_FORMATS] = { "PNG", "JPEG", "BMP", "QOI", "GIF" };
static const char *const extensions[EK_IMAGE_FORMATS] = { "png", "jpg", "bmp", "qoi", "gif" };

// To the path the save dialog chose (desktop), else the saves (a browser: a download).
static void file_out(ek_t *e, editor_t *s, const char *name, sp_mem_slice_t bytes, const char *path) {
  if (!bytes.len) {
    SAY(s, "{}: nothing to write", sp_fmt_cstr(name));
    return;
  }
  if (path && path[0] && ek_fs_write(e, path, bytes.data, bytes.len) == EK_OK) {
    SAY(s, "wrote {} ({} KB)", sp_fmt_cstr(path), sp_fmt_uint(bytes.len / 1024u));
  } else if (ek_offer_file(e, name, bytes.data, bytes.len)) {
    SAY(s, "{} offered for download ({} KB)", sp_fmt_cstr(name), sp_fmt_uint(bytes.len / 1024u));
  } else {
    ek_request_free(e, ek_save_write(e, name, bytes.data, bytes.len));
    SAY(s, "saved {} ({} KB)", sp_fmt_cstr(name), sp_fmt_uint(bytes.len / 1024u));
  }
  ek_ui_toast(s->ui, sp_cstr_as_str(s->status), EK_UI_TONE_GOOD);
}

static void export_image(ek_t *e, editor_t *s, const char *path) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  sp_mem_slice_t bytes = ek_image_encode(t.arena, work, s->comp, &(ek_image_encode_t){ .format = (ek_image_format_t)s->format, .quality = s->quality });
  c8 name[32];
  sp_str_r n = sp_fmt_buf(name, sizeof(name) - 1u, "image.{}", sp_fmt_cstr(extensions[s->format]));
  name[n.err ? 0 : n.value.len] = 0;
  file_out(e, s, name, bytes, path);
  ek_arena_destroy(work);
  ek_temp_end(t);
}

// Every visible layer a frame.
static void export_gif(ek_t *e, editor_t *s) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  ek_image_frame_t frames[LAYERS];
  u32 n = 0;
  for (u32 i = 0; i < s->layer_count; i++) {
    frames[n++] = (ek_image_frame_t){ s->layers[i].image, s->frame_seconds };
  }
  file_out(e, s, "layers.gif", ek_image_encode_gif(t.arena, work, frames, n, &(ek_gif_desc_t){ .dither = (ek_dither_t)s->dither }), NULL);
  ek_arena_destroy(work);
  ek_temp_end(t);
}

// The layers trimmed to what they hold, packed into one sheet.
static void export_sheet(ek_t *e, editor_t *s) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  ek_image_t parts[LAYERS];
  ek_image_rect_t rects[LAYERS];
  for (u32 i = 0; i < s->layer_count; i++) parts[i] = ek_image_copy(t.arena, s->layers[i].image, ek_image_bounds(s->layers[i].image, 0), EK_BLANK);
  ek_image_t sheet = ek_image_pack(t.arena, parts, s->layer_count, 2, rects);
  ek_image_bleed(work, sheet);
  file_out(e, s, "sheet.png", ek_image_encode(t.arena, work, sheet, NULL), NULL);
  ek_arena_destroy(work);
  ek_temp_end(t);
}

static void panel_export(ek_t *e, editor_t *s, ek_ui_t *ui) {
  EK_UI_FORM(ui, "export") {
    ek_ui_dropdown(ui, sp_str_lit("Format"), formats, EK_IMAGE_FORMATS, &s->format);
    if (s->format == EK_IMAGE_JPEG) {
      s32 q = (s32)s->quality;
      ek_ui_drag_s32(ui, sp_str_lit("Quality"), &q, 0.5f, 1, 100);
      s->quality = (u32)q;
    }
    ek_ui_slider(ui, sp_str_lit("Frame (s)"), &s->frame_seconds, 0.02f, 1);
  }
  if (ek_ui_button_accent(ui, sp_str_lit("Export the picture")).clicked) export_image(e, s, NULL);
  if (ek_ui_button(ui, sp_str_lit("Save as...")).clicked) {
    s->save_dialog.save = true;
    set_text(s->save_dialog.name, sizeof(s->save_dialog.name), "image.png");
    ek_ui_file_dialog_open(ui, sp_str_lit("Save the picture"), &s->save_dialog);
  }
  if (ek_ui_button(ui, sp_str_lit("The layers as a GIF")).clicked) export_gif(e, s);
  if (ek_ui_button(ui, sp_str_lit("The layers as a sprite sheet")).clicked) export_sheet(e, s);
  if (ek_ui_button(ui, sp_str_lit("Capture the window as a layer")).clicked) s->capture = ek_texture_read(e, (ek_texture_t){0});
}

// --- the canvas ---

static void draw_canvas(ek_t *e, const ek_ui_draw_item_t *item, void *user) {
  editor_t *s = user;
  ek_rect_t r = item->rect;
  ek_rect_t pic = { r.x + s->pan.x, r.y + s->pan.y, (f32)s->width * s->zoom, (f32)s->height * s->zoom };
  ek_clip_t was = ek_draw_clip(e, (ek_clip_t){ true, item->clip });
  ek_draw_nine_patch(e, s->shadow, FRAME_PAD, (ek_rect_t){ pic.x - FRAME_PAD, pic.y - FRAME_PAD + 6.0f, pic.width + 2.0f * FRAME_PAD, pic.height + 2.0f * FRAME_PAD }, EK_WHITE);
  // Transparency as a checkerboard, a texture repeated.
  ek_draw_texture_rect(e, s->checker, (ek_rect_t){ 0, 0, pic.width / 8.0f, pic.height / 8.0f }, pic, EK_WHITE);
  bool small_one = s->zoom < 0.99f && !s->mips_stale;
  ek_draw_texture_rect(e, small_one ? s->texture_mips : s->texture, (ek_rect_t){ 0, 0, (f32)s->width, (f32)s->height }, pic, EK_WHITE);
  if (s->selection.rgba) ek_draw_texture_rect(e, s->overlay, (ek_rect_t){ 0, 0, (f32)s->width, (f32)s->height }, pic, EK_COLOR(80, 160, 255, 90));
  ek_draw_clip(e, was);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 27 images", .width = 1400, .height = 860, .resizable = true })) return NULL;
  editor_t *s = EK_PUSH(ek_arena(e), editor_t);
  ek_save_set_app(e, "ek", "27_image_editor");
  s->color = EK_COLOR(255, 214, 90, 255);
  s->color2 = EK_COLOR(70, 120, 255, 255);
  s->size = 12;
  s->opacity = 1;
  s->tolerance = 0.15f;
  s->text_size = 48;
  s->connected = true;
  s->adjust = (ek_image_adjust_t){ .gamma = 1, .white = 1 };
  s->blur = 4;
  s->sharpen = 0.8f;
  s->glow = 12;
  s->glow_color = EK_COLOR(255, 120, 60, 255);
  s->pixel = 8;
  s->posterize = 8;
  s->dither = EK_DITHER_DIFFUSE;
  s->normal = 3;
  s->quality = 90;
  s->frame_seconds = 0.2f;
  set_text(s->text, sizeof(s->text), "Hello");
  s->open_dialog.filter = "png;jpg;jpeg;bmp;tga;gif;qoi;psd;pnm;ppm;pgm";
  // A checkerboard to show transparency through, repeated; the canvas's shadow, made by blurring a square.
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_t check = ek_image_checker(t.arena, 2, 2, 1, EK_COLOR(58, 58, 64, 255), EK_COLOR(72, 72, 80, 255));
  s->checker = ek_texture_from_image(e, check, &(ek_texture_config_t){ .filter = EK_FILTER_NEAREST, .wrap = EK_WRAP_REPEAT });
  ek_image_t shadow = ek_image_make(t.arena, 96, 96, EK_BLANK);
  ek_image_fill_rect(shadow, (ek_image_rect_t){ 24, 24, 48, 48 }, EK_COLOR(0, 0, 0, 150), EK_IMAGE_REPLACE);
  ek_image_blur(t.arena, shadow, 8);
  s->shadow = ek_texture_from_image(e, shadow, NULL);
  ek_temp_end(t);
  doc_example(e, s);
  return s;
}

static void shortcuts(ek_t *e, editor_t *s, ek_ui_t *ui) {
  if (ek_ui_wants_keyboard(ui)) return;
  bool ctrl = (ek_mods(e) & EK_MOD_CTRL) != 0;
  if (ctrl) {
    if (ek_key_repeated(e, EK_KEY_Z)) undo(s);
    if (ek_key_repeated(e, EK_KEY_Y)) redo(s);
    if (ek_key_pressed(e, EK_KEY_D)) select_none(s);
    if (ek_key_pressed(e, EK_KEY_A)) {
      s->selection = ek_image_make(s->arena, s->width, s->height, EK_WHITE);
      s->overlay_stale = true;
    }
    if (ek_key_pressed(e, EK_KEY_S)) export_image(e, s, NULL);
    return;
  }
  for (u32 i = 0; i < T_COUNT; i++) if (ek_key_pressed(e, tool_keys[i])) s->tool = (tool_kind_t)i;
  if (ek_key_repeated(e, EK_KEY_LEFT_BRACKET)) s->size = EK_MAX(s->size / 1.25f, 1.0f);
  if (ek_key_repeated(e, EK_KEY_RIGHT_BRACKET)) s->size = EK_MIN(s->size * 1.25f, 200.0f);
  if (ek_key_pressed(e, EK_KEY_F)) s->fit = true;
  if (ek_key_pressed(e, EK_KEY_1)) s->zoom = 1.0f, s->fit = false;
}

void ek_game_frame(ek_t *e, void *state) {
  editor_t *s = state;
  if (!s) return;
  // Before drawing: a mipmapped texture is written whole, and waits for the GPU (once an edit has settled).
  if (s->mips_stale && !s->dragging && !s->adjusting && s->zoom < 0.99f) {
    ek_texture_update(e, s->texture_mips, s->comp.rgba);
    s->mips_stale = false;
  }
  if (s->overlay_stale) {
    ek_temp_t t = ek_scratch_begin(NULL);
    ek_image_t o = s->selection.rgba ? ek_image_copy(t.arena, s->selection, (ek_image_rect_t){0}, EK_BLANK) : ek_image_make(t.arena, s->width, s->height, EK_BLANK);
    ek_texture_update(e, s->overlay, o.rgba);
    ek_temp_end(t);
    s->overlay_stale = false;
  }
  // Dropped files open.
  for (u32 i = 0; i < ek_dropped_count(e); i++) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes;
    if (ek_dropped_read(e, i, t.arena, &bytes)) doc_open(e, s, bytes, ek_dropped_path(e, i));
    ek_temp_end(t);
  }
  // A capture of the window lands a few frames later: a layer of it, fitted.
  if (s->capture.v && ek_readback_status(e, s->capture) != EK_REQUEST_PENDING) {
    ek_temp_t t = ek_scratch_begin(NULL);
    ek_image_t shot;
    if (ek_readback_take(e, s->capture, t.arena, &shot)) {
      f32 k = EK_MIN((f32)s->width / (f32)shot.width, (f32)s->height / (f32)shot.height);
      ek_image_t fit = ek_image_resize(t.arena, shot, EK_MAX((u32)((f32)shot.width * k), 1u), EK_MAX((u32)((f32)shot.height * k), 1u), EK_RESIZE_AREA);
      if (layer_add(s, "Capture", fit)) comp_update(s, whole(s));
      SAY(s, "the window, {}x{}, as a layer", sp_fmt_uint(shot.width), sp_fmt_uint(shot.height));
      EK_LOG(EK_LOG_INFO, "editor", "{}", sp_fmt_cstr(s->status));
    } else {
      ek_readback_free(e, s->capture);
    }
    s->capture = (ek_readback_t){0};
    ek_temp_end(t);
  }

  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  s->ui = ui;
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  ek_clear(e, th->background_alt);
  shortcuts(e, s, ui);
  // The changed part of the picture goes up with this frame, without waiting.
  if (s->dirty.width) {
    if (!ek_texture_update_rect(e, s->texture, s->comp, s->dirty)) ek_texture_update_rect(e, s->texture, s->comp, s->dirty);
    s->dirty = (ek_image_rect_t){0};
  }
  EK_UI_BOX(ui, "app", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
    EK_UI_MENU_BAR(ui) {
      if (ek_ui_menu_begin(ui, sp_str_lit("File"))) {
        if (ek_ui_menu_item(ui, sp_str_lit("New picture"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_FILE })) {
          doc_make(e, s, 800, 600);
          layer_add(s, "Background", ek_image_make(s->arena, 800, 600, EK_WHITE));
          comp_update(s, whole(s));
        }
        if (ek_ui_menu_item(ui, sp_str_lit("The example"), NULL)) doc_example(e, s);
        if (ek_ui_menu_item(ui, sp_str_lit("Open..."), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_FOLDER })) ek_ui_file_dialog_open(ui, sp_str_lit("Open a picture"), &s->open_dialog);
        if (ek_ui_menu_item(ui, sp_str_lit("Export"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+S", .icon = EK_UI_ICON_DOWNLOAD })) export_image(e, s, NULL);
        ek_ui_separator(ui);
        if (ek_ui_menu_item(ui, sp_str_lit("Quit"), NULL)) ek_quit(e);
        ek_ui_menu_end(ui);
      }
      if (ek_ui_menu_begin(ui, sp_str_lit("Edit"))) {
        if (ek_ui_menu_item(ui, sp_str_lit("Undo"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Z" })) undo(s);
        if (ek_ui_menu_item(ui, sp_str_lit("Redo"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Y" })) redo(s);
        ek_ui_separator(ui);
        if (ek_ui_menu_item(ui, sp_str_lit("Select nothing"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+D" })) select_none(s);
        if (ek_ui_menu_item(ui, sp_str_lit("Clear the layer"), NULL)) {
          undo_push(s, "clear");
          ek_image_fill_rect(cur(s)->image, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
          comp_update(s, whole(s));
        }
        ek_ui_menu_end(ui);
      }
      if (ek_ui_menu_begin(ui, sp_str_lit("View"))) {
        if (ek_ui_menu_item(ui, sp_str_lit("Fit"), &(ek_ui_menu_item_t){ .shortcut = "F" })) s->fit = true;
        if (ek_ui_menu_item(ui, sp_str_lit("Actual size"), &(ek_ui_menu_item_t){ .shortcut = "1" })) s->zoom = 1.0f, s->fit = false;
        ek_ui_menu_end(ui);
      }
    }
    ek_ui_dockspace(ui, sp_str_lit("main"), NULL);
    EK_UI_BOX(ui, "status", .width = EK_UI_GROW(), .height = EK_UI_FIXED(22), .padding = EK_UI_PAD_XY(8, 0), .align_y = EK_UI_ALIGN_CENTER,
              .background = th->background_alt, .gap = 12) {
      ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(s->status), &(ek_ui_text_style_t){ .color = th->text_weak, .size = 12 }, NULL);
      ek_ui_spacer(ui);
      c8 zoom[40];
      sp_str_r z = sp_fmt_buf(zoom, sizeof(zoom), "{} {}%", sp_fmt_cstr(tool_names[s->tool]), sp_fmt_uint((u32)(s->zoom * 100.0f + 0.5f)));
      ek_ui_text_box(ui, (sp_str_t){0}, z.value, &(ek_ui_text_style_t){ .color = th->text_weak, .size = 12 }, NULL);
    }
  }
  if (ek_ui_dockspace_empty(ui, sp_str_lit("main"))) {
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Canvas"), (sp_str_t){0}, EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Tools"), sp_str_lit("Canvas"), EK_UI_DOCK_LEFT, 0.2f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Layers"), sp_str_lit("Canvas"), EK_UI_DOCK_RIGHT, 0.26f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("History"), sp_str_lit("Layers"), EK_UI_DOCK_BOTTOM, 0.35f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Adjust"), sp_str_lit("Tools"), EK_UI_DOCK_BOTTOM, 0.55f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Filters"), sp_str_lit("Adjust"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Image"), sp_str_lit("History"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Export"), sp_str_lit("History"), EK_UI_DOCK_CENTER, 0);
  }
  EK_UI_WINDOW(ui, "Canvas", .icon = EK_UI_ICON_IMAGE, .no_scroll = true) {
    ek_ui_box_t *canvas = ek_ui_box_begin(ui, sp_str_lit("canvas"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW(), .clip = true,
      .flags = EK_UI_CLICKABLE, .draw = draw_canvas, .user = s, .cursor = s->tool == T_MOVE ? EK_CURSOR_RESIZE_ALL : EK_CURSOR_CROSSHAIR });
    ek_ui_signal_t sig = ek_ui_signal(ui, canvas);
    ek_ui_box_state_t st = ek_ui_box_state(canvas);
    if (s->fit && st.rect.width > 1.0f) { // fit, in the middle
      s->zoom = EK_MIN(EK_MIN((st.rect.width - 80.0f) / (f32)s->width, (st.rect.height - 80.0f) / (f32)s->height), 4.0f);
      s->pan = (ek_vec2_t){ (st.rect.width - (f32)s->width * s->zoom) * 0.5f, (st.rect.height - (f32)s->height * s->zoom) * 0.5f };
    }
    ek_texture_set_filter(e, s->texture, s->zoom >= 2.0f ? EK_FILTER_NEAREST : EK_FILTER_LINEAR);
    canvas_input(e, s, sig);
    ek_ui_box_end(ui);
  }
  EK_UI_WINDOW(ui, "Tools", .icon = EK_UI_ICON_EDIT) panel_tools(s, ui);
  EK_UI_WINDOW(ui, "Layers", .icon = EK_UI_ICON_COPY) panel_layers(s, ui);
  EK_UI_WINDOW(ui, "Adjust", .icon = EK_UI_ICON_SUN) panel_adjust(s, ui);
  EK_UI_WINDOW(ui, "Filters", .icon = EK_UI_ICON_FILTER) panel_filters(s, ui);
  EK_UI_WINDOW(ui, "Image", .icon = EK_UI_ICON_GRID) panel_image(e, s, ui);
  EK_UI_WINDOW(ui, "History", .icon = EK_UI_ICON_CLOCK) panel_history(s, ui);
  EK_UI_WINDOW(ui, "Export", .icon = EK_UI_ICON_DOWNLOAD) panel_export(e, s, ui);
  // Text: typed in a popup, drawn where the canvas was clicked.
  if (ek_ui_popup_begin(ui, sp_str_lit("Text"))) {
    ek_ui_text_field(ui, sp_str_lit("##text"), s->text, sizeof(s->text));
    if (ek_ui_button_accent(ui, sp_str_lit("Draw it")).clicked) {
      undo_push(s, "text");
      ek_temp_t t = ek_scratch_begin(NULL);
      ek_image_draw_text(e, t.arena, cur(s)->image, sp_cstr_as_str(s->text), s->text_at,
                         &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = s->text_size, .color = ek_color_fade(s->color, s->opacity) },
                         &(ek_image_paint_t){ .blend = s->blend, .mask = s->selection });
      ek_temp_end(t);
      comp_update(s, whole(s));
      ek_ui_popup_close(ui);
    }
    ek_ui_popup_end(ui);
  }
  if (ek_ui_file_dialog(e, ui, sp_str_lit("Open a picture"), &s->open_dialog)) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes;
    if (ek_fs_read(e, t.arena, s->open_dialog.path, &bytes) == EK_OK) doc_open(e, s, bytes, sp_cstr_as_str(s->open_dialog.path));
    ek_temp_end(t);
  }
  if (ek_ui_file_dialog(e, ui, sp_str_lit("Save the picture"), &s->save_dialog)) {
    // The format from the name's extension.
    sp_str_t path = sp_cstr_as_str(s->save_dialog.path);
    for (u32 f = 0; f < EK_IMAGE_FORMATS; f++) {
      sp_str_t ext = sp_cstr_as_str(extensions[f]);
      if (sp_str_ends_with(path, ext)) s->format = f;
    }
    export_image(e, s, s->save_dialog.path);
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  editor_t *s = state;
  if (s && s->arena) ek_arena_destroy(s->arena);
}
