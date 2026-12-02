// Sample 27: an image editor made of image/ek_image.h, docked like sample 16 and coloured like Photoshop.
// Layers with blend modes, opacity and thumbnails; brushes and shapes drawn with exact antialiasing; text; flood
// fill; gradients; a rectangle selection and a magic wand, shown with marching ants; adjustments and filters seen
// live on the layer while their settings move (Apply or Enter keeps them, Cancel, Esc or Ctrl+Z drops them);
// resizing, cropping, trimming and turning; palettes; a history to click back through; files: PNG, JPEG, BMP, QOI
// and GIF out (the layers as GIF frames or as a sprite sheet), anything stb reads in (a GIF's frames become layers).
// The picture is a texture updated in place (only the part that changed), mipmapped when zoomed out; the window can
// be captured back into a layer. Drop an image on the window to open it.
//
//   V move  M select  W wand  I picker  B brush  E eraser  G fill  Shift+G gradient  T text  L line  R rectangle
//   O ellipse  H hand  Z zoom (Alt: out). Space held: pan. Alt+click while painting: pick. Shift: squares, circles;
//   with the wand, add to the selection. X swap colours  D black and white  [ ] brush size  Delete clear
//   Ctrl+Z / Ctrl+Y undo, redo  Ctrl+A / Ctrl+D / Ctrl+Shift+I select all, none, invert  Ctrl+J duplicate layer
//   Ctrl+E merge down  Ctrl+F the filter again  Ctrl+0 fit  Ctrl+1 actual size  Ctrl+= Ctrl+- zoom
//   Ctrl+N new  Ctrl+O open  Ctrl+S export  Ctrl+Shift+S save as
//
// Document changes (new, open, resize) happen anywhere in the frame; the textures that show the document are made
// again at the next frame's start, outside ek_draw_begin/end, where textures may be made and unloaded.
#include "ek.h"

#define LAYERS 8u
#define UNDO 12u
#define SIDE_MAX 2048u
#define FRAME_PAD 24.0f // the canvas's shadow
#define THUMB 36u       // layer thumbnails, pixels

// Photoshop's look: grey panels, a darker pasteboard, its blue.
#define PS_GREY(v) EK_COLOR(v, v, v, 255)
#define PASTEBOARD PS_GREY(0x1f)

typedef enum { T_MOVE, T_SELECT, T_WAND, T_PICKER, T_BRUSH, T_ERASER, T_FILL, T_GRADIENT, T_TEXT, T_LINE, T_RECT, T_ELLIPSE, T_HAND, T_ZOOM, T_COUNT } tool_kind_t;
static const char *const tool_names[T_COUNT] = { "Move", "Rectangle select", "Magic wand", "Colour picker", "Brush", "Eraser", "Fill",
                                                 "Gradient", "Text", "Line", "Rectangle", "Ellipse", "Hand", "Zoom" };
static const char *const tool_keys_text[T_COUNT] = { "V", "M", "W", "I", "B", "E", "G", "Shift+G", "T", "L", "R", "O", "H", "Z" };
static const ek_key_t tool_keys[T_COUNT] = { EK_KEY_V, EK_KEY_M, EK_KEY_W, EK_KEY_I, EK_KEY_B, EK_KEY_E, EK_KEY_G,
                                             EK_KEY_G, EK_KEY_T, EK_KEY_L, EK_KEY_R, EK_KEY_O, EK_KEY_H, EK_KEY_Z };
static const ek_ui_icon_t tool_icons[T_COUNT] = { EK_UI_ICON_ARROW_RIGHT, EK_UI_ICON_GRID, EK_UI_ICON_STAR, EK_UI_ICON_EYE, EK_UI_ICON_EDIT,
                                                  EK_UI_ICON_TRASH, EK_UI_ICON_INBOX, EK_UI_ICON_TREND_UP, EK_UI_ICON_TEXT, EK_UI_ICON_MINUS,
                                                  EK_UI_ICON_SQUARE, EK_UI_ICON_DOT, EK_UI_ICON_GRIP, EK_UI_ICON_SEARCH };

static const char *const tool_notes[T_COUNT] = {
  "Drag to move the layer.", "Drag a rectangle to select; a click selects nothing.", "Click to select what looks like it; Shift adds.",
  "Click to take the colour under it as the front one.", "Paint with the front colour; Alt+click picks one; [ and ] size.",
  "Take the layer away where it passes.", "Fill what touches the click and looks like it.", "Drag from the front colour to the back one.",
  "Click where the text goes, then type it.", "Drag a line.", "Drag a rectangle; Shift makes a square.", "Drag an ellipse; Shift makes a circle.",
  "Drag to move the view (or hold Space with any tool).", "Click to zoom in, Alt+click to zoom out; the wheel zooms too.",
};

typedef enum { F_BLUR, F_SHARPEN, F_EMBOSS, F_EDGES, F_NOISE, F_PIXELATE, F_POSTERIZE, F_REPLACE, F_GLOW, F_OUTLINE, F_NORMAL, F_FIELD, F_BLEED, F_COUNT } filter_kind_t;
static const char *const filter_names[F_COUNT] = { "Gaussian blur", "Sharpen", "Emboss", "Find edges", "Add noise", "Pixelate", "Posterize",
                                                   "Replace colour", "Outer glow", "Outline", "Normal map", "Distance field", "Bleed edges" };
static const char *const filter_notes[F_COUNT] = {
  "A true Gaussian, in linear light.",
  "An unsharp mask: the layer plus what a blur takes from it.",
  "Light from the top left over the layer's own edges.",
  "Dark lines where the colour changes, on white.",
  "Noise over space (gradient, value, cells or their edges), blended as an overlay.",
  "Blocks: an area average down, nearest pixels up.",
  "A palette made from the layer (median cut, then k-means, in OKLab), and the layer in it, dithered or not.",
  "The front colour becomes the back one, softly out to the tolerance.",
  "A soft glow around what the layer holds, from its alpha: try it on Title.",
  "A hard line around what the layer holds, from its alpha: try it on Title.",
  "The layer's brightness as heights, made into a normal map for 3D.",
  "How far each pixel is from the layer's edge, as alpha: what text and icons scale with. Try it on Title.",
  "Spreads edge colours under see-through pixels, so mipmaps get no dark fringes. Unseen until Layer > Remove transparency.",
};

typedef struct {
  ek_image_t image; // made when the slot is first used
  c8 name[32];
  bool hidden;
  f32 opacity;
  ek_image_blend_t blend;
} layer_t;

typedef struct {
  c8 what[40];
  s32 layer; // the layer it was before; -1: free slot
  ek_image_t image;
} undo_t;

// A change seen live on the layer, from its pixels as the change began (before): one undo step.
typedef enum { P_NONE, P_ADJUST, P_FILTER } preview_t;

typedef struct {
  f32 blur, sharpen_radius, sharpen_amount, emboss, edges, noise_scale, noise_amount, pixel, tolerance, glow, outline, bumps, field;
  ek_color_t glow_color, outline_color;
  u32 colors, dither, noise_kind;
} filter_params_t;

typedef struct {
  // The document: its own arena, made again when its size changes.
  ek_arena_t *arena;
  u32 width, height;
  layer_t layers[LAYERS];
  u32 layer_count, current;
  ek_image_t comp;      // what the layers make, blended
  ek_image_t before;    // the current layer as the edit in progress began
  ek_image_t stroke;    // the brush's coverage so far
  ek_image_t selection; // its alpha: how selected (when selected)
  ek_image_t original;  // as opened: what the difference compares with
  ek_image_t diff;
  ek_image_t ants;      // the selection's edge, dashed
  bool selected;
  u32 *edges, edge_count; // the selection's edge pixels
  ek_image_rect_t edge_rect, ants_rect, ants_dirty;
  u32 ants_phase;
  bool edges_stale, ants_repaint;
  undo_t undo[UNDO];
  u32 undo_count, undo_at; // the steps kept; how many of them are done
  // What shows it.
  ek_texture_t texture, texture_mips, ants_texture, thumbs[LAYERS], checker, shadow;
  bool textures_stale, mips_stale;
  u32 thumbs_stale; // a bit a layer
  ek_image_rect_t dirty; // of comp, for the texture
  // The view.
  f32 zoom;
  ek_vec2_t pan;  // the picture's top left from the canvas box's
  ek_vec2_t view; // the canvas box's size
  bool fit;       // the view follows the canvas's size until zoomed or moved
  bool hovering, panning;
  ek_vec2_t mouse; // over the canvas, from its top left
  ek_vec2_t at;    // the picture's pixel under it
  // Tools.
  tool_kind_t tool, dragged;
  ek_color_t color, color2;
  f32 size, opacity, tolerance, text_size;
  ek_image_blend_t blend;
  bool filled, connected;
  u32 gradient_kind;
  bool dragging;
  ek_vec2_t from, last;
  ek_image_rect_t stroke_rect;
  c8 text[128];
  ek_vec2_t text_at;
  // Previews: adjustments and filters.
  preview_t preview;
  u32 preview_layer;
  ek_image_adjust_t adjust;
  filter_kind_t filter;
  filter_params_t f;
  // Panels.
  ek_color_t palette[16];
  u32 palette_count;
  u32 resize_filter;
  s32 resize_w, resize_h;
  bool keep_ratio;
  u32 format, quality;
  f32 frame_seconds;
  bool show_diff;
  ek_image_diff_t diff_stats;
  // Files.
  ek_ui_file_dialog_t open_dialog, save_dialog;
  ek_readback_t capture;
  c8 status[160];
  ek_ui_t *ui;
  ek_ui_theme_t theme;
} editor_t;

// The status line.
#define SAY(s, ...)                                                                    \
  do {                                                                                 \
    sp_str_r say_ = sp_fmt_buf((s)->status, sizeof((s)->status) - 1u, __VA_ARGS__);  \
    (s)->status[say_.err ? 0 : say_.value.len] = 0;                                    \
  } while (0)

// A formatted label (a key: label##suffix, or weak text) into a buffer on the stack.
#define FMT(buf, ...) sp_fmt_buf((buf), sizeof(buf), __VA_ARGS__).value

// The same into a C string (names that are kept).
#define CFMT(buf, ...)                                                        \
  do {                                                                        \
    sp_str_r cfmt_ = sp_fmt_buf((buf), sizeof(buf) - 1u, __VA_ARGS__);        \
    (buf)[cfmt_.err ? 0 : cfmt_.value.len] = 0;                               \
  } while (0)

static void set_text(c8 *dst, u32 cap, const char *src) {
  u32 n = 0;
  while (src[n] && n + 1u < cap) dst[n] = src[n], n++;
  dst[n] = 0;
}

static void weak(ek_ui_t *ui, sp_str_t text) { ek_ui_label_pro(ui, text, &(ek_ui_label_t){ .weak = true }); }

static u64 doc_bytes(const editor_t *s) { return (u64)s->width * s->height * 4u; }
static ek_image_rect_t whole(const editor_t *s) { return (ek_image_rect_t){ 0, 0, (s32)s->width, (s32)s->height }; }

static ek_image_rect_t rect_union(ek_image_rect_t a, ek_image_rect_t b) {
  if (!a.width) return b;
  if (!b.width) return a;
  s32 x0 = EK_MIN(a.x, b.x), y0 = EK_MIN(a.y, b.y), x1 = EK_MAX(a.x + a.width, b.x + b.width), y1 = EK_MAX(a.y + a.height, b.y + b.height);
  return (ek_image_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

static ek_image_rect_t rect_clip(const editor_t *s, ek_image_rect_t r) {
  s32 x0 = EK_MAX(r.x, 0), y0 = EK_MAX(r.y, 0), x1 = EK_MIN(r.x + r.width, (s32)s->width), y1 = EK_MIN(r.y + r.height, (s32)s->height);
  return x1 > x0 && y1 > y0 ? (ek_image_rect_t){ x0, y0, x1 - x0, y1 - y0 } : (ek_image_rect_t){0};
}

static ek_image_rect_t around(ek_vec2_t a, ek_vec2_t b, f32 pad) {
  f32 x0 = EK_MIN(a.x, b.x) - pad, y0 = EK_MIN(a.y, b.y) - pad, x1 = EK_MAX(a.x, b.x) + pad, y1 = EK_MAX(a.y, b.y) + pad;
  return (ek_image_rect_t){ (s32)ek_floorf(x0), (s32)ek_floorf(y0), (s32)ek_ceilf(x1 - ek_floorf(x0)) + 1, (s32)ek_ceilf(y1 - ek_floorf(y0)) + 1 };
}

static layer_t *cur(editor_t *s) { return &s->layers[s->current]; }
static ek_image_t sel_mask(const editor_t *s) { return s->selected ? s->selection : (ek_image_t){0}; }
static ek_image_adjust_t adjust_none(void) { return (ek_image_adjust_t){ .gamma = 1, .white = 1 }; }

// A slot's pixels, made the first time it is used (a document holds only what it uses).
static ek_image_t slot_image(editor_t *s, ek_image_t *image) {
  if (!image->rgba) *image = ek_image_make(s->arena, s->width, s->height, EK_BLANK);
  return *image;
}

// The whole picture as curves, to fill with a paint (a colour or a gradient through the selection).
static void fill_all(editor_t *s, ek_image_t target, const ek_image_paint_t *paint) {
  const f32 w = (f32)s->width, h = (f32)s->height;
  const ek_curve_t box[4] = { { .p0 = { 0, 0 }, .p2 = { w, 0 }, .line = true }, { .p0 = { w, 0 }, .p2 = { w, h }, .line = true },
                              { .p0 = { w, h }, .p2 = { 0, h }, .line = true }, { .p0 = { 0, h }, .p2 = { 0, 0 }, .line = true } };
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_fill_curves(t.arena, target, box, 4, paint);
  ek_temp_end(t);
}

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
  s->thumbs_stale |= 1u << s->current;
}

// A blank document. Textures are made again at the next frame's start (see the top).
static void doc_make(editor_t *s, u32 w, u32 h) {
  if (s->arena) ek_arena_destroy(s->arena);
  w = EK_CLAMP(w, 1u, SIDE_MAX);
  h = EK_CLAMP(h, 1u, SIDE_MAX);
  s->arena = ek_arena_create(EK_GB(2));
  s->width = w;
  s->height = h;
  s->layer_count = s->current = 0;
  for (u32 i = 0; i < LAYERS; i++) s->layers[i] = (layer_t){0};
  for (u32 i = 0; i < UNDO; i++) s->undo[i] = (undo_t){ .layer = -1 };
  s->undo_count = s->undo_at = 0;
  s->comp = ek_image_make(s->arena, w, h, EK_BLANK);
  s->before = ek_image_make(s->arena, w, h, EK_BLANK);
  s->stroke = ek_image_make(s->arena, w, h, EK_BLANK);
  s->original = ek_image_make(s->arena, w, h, EK_BLANK);
  s->selection = ek_image_make(s->arena, w, h, EK_BLANK);
  s->ants = ek_image_make(s->arena, w, h, EK_BLANK);
  s->diff = (ek_image_t){0};
  s->edges = NULL;
  s->edge_count = 0;
  s->edge_rect = s->ants_rect = s->ants_dirty = s->dirty = (ek_image_rect_t){0};
  s->selected = s->edges_stale = s->show_diff = s->dragging = s->panning = false;
  s->preview = P_NONE;
  s->adjust = adjust_none();
  s->textures_stale = true;
  s->thumbs_stale = ~0u;
  s->fit = true;
  s->resize_w = (s32)w;
  s->resize_h = (s32)h;
}

// Outside ek_draw_begin/end: the document's textures, from what it holds now.
static void doc_textures(ek_t *e, editor_t *s) {
  if (s->texture.v) {
    ek_texture_unload(e, s->texture);
    ek_texture_unload(e, s->texture_mips);
    ek_texture_unload(e, s->ants_texture);
  }
  s->texture = ek_texture_from_image(e, s->comp, NULL);
  s->texture_mips = ek_texture_from_image(e, s->comp, &(ek_texture_config_t){ .mipmaps = true });
  s->ants_texture = ek_texture_from_image(e, s->ants, &(ek_texture_config_t){ .filter = EK_FILTER_NEAREST });
  s->dirty = s->ants_dirty = (ek_image_rect_t){0};
  s->textures_stale = s->mips_stale = false;
}

// --- previews and the history ---

static void preview_commit(editor_t *s) {
  if (s->preview == P_ADJUST) s->adjust = adjust_none();
  s->preview = P_NONE;
}

// The current layer as it is now goes on the undo list, before an edit to it (which keeps a preview).
static void undo_push(editor_t *s, const char *what) {
  preview_commit(s);
  if (s->undo_at < s->undo_count) s->undo_count = s->undo_at; // redo is gone
  if (s->undo_count == UNDO) { // the oldest goes; its pixels are reused
    undo_t first = s->undo[0];
    EK_MEM_MOVE(&s->undo[0], &s->undo[1], (UNDO - 1u) * sizeof(undo_t));
    s->undo[UNDO - 1u] = first;
    s->undo_count--;
  }
  undo_t *u = &s->undo[s->undo_count++];
  s->undo_at = s->undo_count;
  set_text(u->what, sizeof(u->what), what);
  u->layer = (s32)s->current;
  EK_MEM_COPY(slot_image(s, &u->image).rgba, cur(s)->image.rgba, doc_bytes(s));
}

static void history_forget(editor_t *s) { // the history named layers by place
  for (u32 i = 0; i < UNDO; i++) s->undo[i].layer = -1;
  s->undo_count = s->undo_at = 0;
}

// The layer as it was before the preview, and its step gone.
static void preview_cancel(editor_t *s) {
  if (s->preview == P_NONE) return;
  EK_MEM_COPY(s->layers[s->preview_layer].image.rgba, s->before.rgba, doc_bytes(s));
  if (s->undo_count) s->undo_count--;
  s->undo_at = s->undo_count;
  SAY(s, "{} cancelled", sp_fmt_cstr(s->preview == P_ADJUST ? "the adjustment" : filter_names[s->filter]));
  preview_commit(s);
  s->current = s->preview_layer;
  comp_update(s, whole(s));
}

static void filter_apply(editor_t *s, ek_arena_t *a, ek_image_t img);

// Runs the adjustment or the filter again on the layer as it was, through the selection.
static void preview_run(editor_t *s, preview_t kind) {
  if (!s->layer_count) return;
  if (s->preview != kind || s->preview_layer != s->current) {
    undo_push(s, kind == P_ADJUST ? "Adjust" : filter_names[s->filter]);
    EK_MEM_COPY(s->before.rgba, cur(s)->image.rgba, doc_bytes(s));
    s->preview = kind;
    s->preview_layer = s->current;
    SAY(s, "{} on {}: Apply or Enter keeps it, Cancel or Esc drops it", sp_fmt_cstr(kind == P_ADJUST ? "Adjusting" : filter_names[s->filter]),
        sp_fmt_cstr(cur(s)->name));
  } else if (kind == P_FILTER && s->undo_count) { // another filter: the same step, renamed
    set_text(s->undo[s->undo_count - 1u].what, sizeof(s->undo[0].what), filter_names[s->filter]);
  }
  layer_t *l = &s->layers[s->preview_layer];
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_t out = ek_image_copy(t.arena, s->before, (ek_image_rect_t){0}, EK_BLANK);
  if (kind == P_ADJUST) ek_image_adjust(out, &s->adjust);
  else filter_apply(s, t.arena, out);
  EK_MEM_COPY(l->image.rgba, s->selected ? s->before.rgba : out.rgba, doc_bytes(s));
  if (s->selected) ek_image_draw_pro(l->image, out, &(ek_image_draw_t){ .blend = EK_IMAGE_REPLACE, .mask = s->selection });
  ek_temp_end(t);
  comp_update(s, whole(s));
}

static void preview_apply(editor_t *s, preview_t kind) {
  if (s->preview != kind) preview_run(s, kind);
  if (s->preview != kind) return; // nothing to run it on
  SAY(s, "{} on {}", sp_fmt_cstr(kind == P_ADJUST ? "the adjustment" : filter_names[s->filter]), sp_fmt_cstr(s->layers[s->preview_layer].name));
  preview_commit(s);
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
  if (s->preview != P_NONE) { // a preview is the newest step
    preview_cancel(s);
    return;
  }
  if (!s->undo_at) return;
  undo_swap(s, &s->undo[--s->undo_at]);
  SAY(s, "undid {}", sp_fmt_cstr(s->undo[s->undo_at].what));
}

static void redo(editor_t *s) {
  preview_commit(s);
  if (s->undo_at == s->undo_count) return;
  undo_swap(s, &s->undo[s->undo_at++]);
  SAY(s, "redid {}", sp_fmt_cstr(s->undo[s->undo_at - 1u].what));
}

static void history_go(editor_t *s, u32 at) {
  while (s->undo_at > at) undo(s);
  while (s->undo_at < at && s->undo_at < s->undo_count) redo(s);
}

// --- layers ---

static layer_t *layer_add(editor_t *s, const char *name, ek_image_t from) {
  preview_commit(s);
  if (s->layer_count == LAYERS) {
    SAY(s, "{} layers at the most", sp_fmt_uint(LAYERS));
    return NULL;
  }
  u32 at = s->layer_count ? s->current + 1u : 0u;
  ek_image_t keep = slot_image(s, &s->layers[s->layer_count].image); // the slot's pixels move with it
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
  s->thumbs_stale = ~0u;
  return l;
}

static void layer_select(editor_t *s, u32 k) {
  preview_commit(s);
  if (k < s->layer_count) s->current = k;
}

static void layer_duplicate(editor_t *s) {
  if (!s->layer_count) return;
  layer_t was = *cur(s);
  c8 name[32];
  CFMT(name, "{} copy", sp_fmt_cstr(was.name));
  layer_t *l = layer_add(s, name, was.image);
  if (l) l->opacity = was.opacity, l->blend = was.blend, l->hidden = was.hidden;
  comp_update(s, whole(s));
}

static void layer_delete(editor_t *s) {
  preview_commit(s);
  if (s->layer_count < 2u) {
    SAY(s, "the last layer stays");
    return;
  }
  ek_image_t keep = cur(s)->image;
  EK_MEM_MOVE(&s->layers[s->current], &s->layers[s->current + 1u], (s->layer_count - s->current - 1u) * sizeof(layer_t));
  s->layers[--s->layer_count] = (layer_t){ .image = keep };
  history_forget(s);
  s->current = EK_MIN(s->current, s->layer_count - 1u);
  s->thumbs_stale = ~0u;
  comp_update(s, whole(s));
}

// The current layer drawn onto the one under it as it shows (its blend and opacity), then gone.
static void layer_merge_down(editor_t *s) {
  preview_commit(s);
  if (!s->current) {
    SAY(s, "nothing under {} to merge into", sp_fmt_cstr(cur(s)->name));
    return;
  }
  const layer_t *top = cur(s);
  u32 below = s->current - 1u;
  if (!top->hidden) ek_image_draw_pro(s->layers[s->current - 1u].image, top->image, &(ek_image_draw_t){ .blend = top->blend, .tint = ek_color_fade(EK_WHITE, top->opacity) });
  layer_delete(s);
  s->current = below;
  SAY(s, "merged down (the history starts again)");
}

static void layer_move(editor_t *s, bool up) {
  preview_commit(s);
  u32 other = up ? s->current + 1u : s->current - 1u;
  if (other >= s->layer_count) return;
  layer_t t = s->layers[other];
  s->layers[other] = s->layers[s->current];
  s->layers[s->current] = t;
  for (u32 i = 0; i < UNDO; i++) {
    if (s->undo[i].layer == (s32)other) s->undo[i].layer = (s32)s->current;
    else if (s->undo[i].layer == (s32)s->current) s->undo[i].layer = (s32)other;
  }
  s->current = other;
  s->thumbs_stale = ~0u;
  comp_update(s, whole(s));
}

// --- the selection ---

static void selection_changed(editor_t *s) { s->edges_stale = true; }

static void select_none(editor_t *s) {
  s->selected = false;
  selection_changed(s);
}

static void select_all(editor_t *s) {
  ek_image_fill_rect(s->selection, whole(s), EK_WHITE, EK_IMAGE_REPLACE);
  s->selected = true;
  selection_changed(s);
}

static void select_invert(editor_t *s) {
  if (!s->selected) ek_image_fill_rect(s->selection, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
  ek_image_channel(s->selection, EK_CHANNEL_ALPHA, s->selection, EK_CHANNEL_ALPHA, true);
  s->selected = true;
  selection_changed(s);
}

static void select_rect(editor_t *s, ek_vec2_t a, ek_vec2_t b) {
  s32 x0 = (s32)ek_floorf(EK_MIN(a.x, b.x) + 0.5f), y0 = (s32)ek_floorf(EK_MIN(a.y, b.y) + 0.5f);
  s32 x1 = (s32)ek_floorf(EK_MAX(a.x, b.x) + 0.5f), y1 = (s32)ek_floorf(EK_MAX(a.y, b.y) + 0.5f);
  ek_image_rect_t r = rect_clip(s, (ek_image_rect_t){ x0, y0, x1 - x0, y1 - y0 });
  ek_image_fill_rect(s->selection, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
  ek_image_fill_rect(s->selection, r, EK_WHITE, EK_IMAGE_REPLACE);
  s->selected = r.width > 0;
  selection_changed(s);
}

// The edge's pixels: selected ones beside one that isn't (or the picture's border).
static void edges_find(editor_t *s) {
  s->edges_stale = false;
  s->edge_count = 0;
  s->edge_rect = (ek_image_rect_t){0};
  if (!s->selected) return;
  if (!s->edges) s->edges = EK_PUSH_ARRAY(s->arena, u32, (u64)s->width * s->height);
  ek_image_rect_t b = ek_image_bounds(s->selection, 127);
  s32 w = (s32)s->width, h = (s32)s->height;
  const u8 *a = s->selection.rgba + 3;
#define SELECTED_AT(x, y) (a[((u64)(y) * (u64)w + (u64)(x)) * 4u] > 127u)
  for (s32 y = b.y; y < b.y + b.height; y++) {
    for (s32 x = b.x; x < b.x + b.width; x++) {
      if (!SELECTED_AT(x, y)) continue;
      if (x == 0 || y == 0 || x == w - 1 || y == h - 1 || !SELECTED_AT(x - 1, y) || !SELECTED_AT(x + 1, y) || !SELECTED_AT(x, y - 1) || !SELECTED_AT(x, y + 1)) {
        s->edges[s->edge_count++] = (u32)(y * w + x);
      }
    }
  }
#undef SELECTED_AT
  s->edge_rect = b;
}

// Marching ants: the edge dashed black and white, moving a pixel at each phase.
static void ants_paint(editor_t *s, u32 phase) {
  ek_image_fill_rect(s->ants, s->ants_rect, EK_BLANK, EK_IMAGE_REPLACE);
  for (u32 i = 0; i < s->edge_count; i++) {
    u32 p = s->edges[i], x = p % s->width, y = p / s->width;
    u8 v = (((x + y + phase) / 4u) & 1u) ? 0u : 255u;
    u8 *px = s->ants.rgba + (u64)p * 4u;
    px[0] = px[1] = px[2] = v;
    px[3] = 255;
  }
  s->ants_dirty = rect_union(s->ants_dirty, rect_union(s->ants_rect, s->edge_rect));
  s->ants_rect = s->edge_rect;
  s->ants_phase = phase;
}

// --- reshaping: a new size, every layer through fn (a resize, a crop, a turn), the history gone with the old size ---

typedef ek_image_t layer_fn_t(ek_arena_t *arena, ek_image_t image, editor_t *s, u32 w, u32 h);

static void doc_reshape(editor_t *s, u32 w, u32 h, layer_fn_t *fn, const char *what) {
  preview_commit(s);
  if (!s->layer_count) return;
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
  if (!w || !h) {
    SAY(s, "{}: nothing would be left", sp_fmt_cstr(what));
    ek_arena_destroy(keep);
    return;
  }
  doc_make(s, w, h);
  for (u32 i = 0; i < count; i++) {
    layer_t *l = layer_add(s, layers[i].name, layers[i].image);
    if (!l) break;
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
// Crop: to the selection's bounds. Trim: to what the picture holds (its transparent edges go).
static ek_image_t fn_crop(ek_arena_t *a, ek_image_t i, editor_t *s, u32 w, u32 h) {
  (void)w, (void)h;
  ek_image_rect_t r = ek_image_bounds(s->selected ? s->selection : s->comp, 0);
  return ek_image_copy(a, i, r.width ? r : whole(s), EK_BLANK);
}

static void image_flip(editor_t *s, bool across) {
  preview_commit(s);
  for (u32 i = 0; i < s->layer_count; i++) ek_image_flip(s->layers[i].image, across, !across);
  ek_image_flip(s->original, across, !across);
  history_forget(s); // a flip of every layer isn't a step of one
  s->thumbs_stale = ~0u;
  comp_update(s, whole(s));
  SAY(s, "flipped {} (the history starts again)", sp_fmt_cstr(across ? "across" : "up and down"));
}

// --- documents ---

static void doc_new(editor_t *s) {
  doc_make(s, 800, 600);
  layer_add(s, "Background", (ek_image_t){0});
  ek_image_fill_rect(cur(s)->image, whole(s), EK_WHITE, EK_IMAGE_REPLACE);
  comp_update(s, whole(s));
  EK_MEM_COPY(s->original.rgba, s->comp.rgba, doc_bytes(s));
  SAY(s, "a new picture, 800x600");
}

// A picture to start with: a dusk sky, hills of noise, a sun with a glow, a title.
static void doc_example(ek_t *e, editor_t *s) {
  doc_make(s, 640, 400);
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
  s->current = 2; // the hills: filters show on them at once
  comp_update(s, whole(s));
  EK_MEM_COPY(s->original.rgba, s->comp.rgba, doc_bytes(s));
  SAY(s, "a picture made with the image calls: open one with File > Open or drop one on the window");
}

// A file's bytes as the document (a GIF's frames as layers).
static void doc_open(editor_t *s, sp_mem_slice_t file, sp_str_t name) {
  for (u32 i = (u32)name.len; i-- > 0;) { // the file's name, without its folders
    if (name.data[i] == '/' || name.data[i] == '\\') {
      name = (sp_str_t){ name.data + i + 1u, name.len - i - 1u };
      break;
    }
  }
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  ek_image_anim_t anim;
  if (ek_image_decode_anim(t.arena, work, file, &anim) != EK_OK || !anim.count) {
    SAY(s, "{}: not an image I can read", sp_fmt_str(name));
  } else {
    ek_image_t first = anim.frames[0].image;
    if (first.width > SIDE_MAX || first.height > SIDE_MAX) { // made to fit
      f32 k = (f32)SIDE_MAX / (f32)EK_MAX(first.width, first.height);
      u32 w = EK_MAX((u32)((f32)first.width * k), 1u), h = EK_MAX((u32)((f32)first.height * k), 1u);
      for (u32 i = 0; i < anim.count; i++) anim.frames[i].image = ek_image_resize(t.arena, anim.frames[i].image, w, h, EK_RESIZE_AREA);
      first = anim.frames[0].image;
    }
    doc_make(s, first.width, first.height);
    for (u32 i = 0; i < EK_MIN(anim.count, LAYERS); i++) {
      c8 label[32];
      CFMT(label, "Frame {}", sp_fmt_uint(i + 1u));
      layer_add(s, anim.count > 1u ? label : "Image", anim.frames[i].image);
      if (i) cur(s)->hidden = true;
    }
    s->current = 0;
    comp_update(s, whole(s));
    EK_MEM_COPY(s->original.rgba, s->comp.rgba, doc_bytes(s));
    SAY(s, "{}: {}x{}, {} frames", sp_fmt_str(name), sp_fmt_uint(s->width), sp_fmt_uint(s->height), sp_fmt_uint(anim.count));
  }
  ek_arena_destroy(work);
  ek_temp_end(t);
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
  if (s->selected) { // the coverage, only where selected
    through = ek_image_copy(t.arena, s->stroke, (ek_image_rect_t){0}, EK_BLANK);
    ek_image_draw_pro(through, s->selection, &(ek_image_draw_t){ .src = r, .position = { (f32)r.x, (f32)r.y }, .blend = EK_IMAGE_KEEP });
  }
  ek_curve_t box[4];
  const ek_vec2_t p[4] = { { (f32)r.x, (f32)r.y }, { (f32)(r.x + r.width), (f32)r.y }, { (f32)(r.x + r.width), (f32)(r.y + r.height) }, { (f32)r.x, (f32)(r.y + r.height) } };
  for (u32 k = 0; k < 4u; k++) box[k] = (ek_curve_t){ .p0 = p[k], .p2 = p[(k + 1u) % 4u], .line = true };
  ek_image_blend_t blend = s->dragged == T_ERASER ? EK_IMAGE_ERASE : s->blend;
  ek_image_fill_curves(t.arena, l->image, box, 4, &(ek_image_paint_t){ .color = ek_color_fade(s->color, s->opacity), .blend = blend, .mask = through });
  ek_temp_end(t);
  comp_update(s, r);
}

// A shape from the drag's start to p, into the stroke's coverage (it is cleared where the last one was). Shift:
// a square or a circle.
static void shape_preview(editor_t *s, ek_vec2_t p, bool shift) {
  if (shift && s->dragged != T_LINE) {
    f32 d = EK_MAX(ek_absf(p.x - s->from.x), ek_absf(p.y - s->from.y));
    p = (ek_vec2_t){ s->from.x + (p.x < s->from.x ? -d : d), s->from.y + (p.y < s->from.y ? -d : d) };
  }
  ek_image_rect_t was = s->stroke_rect;
  ek_image_fill_rect(s->stroke, was, EK_BLANK, EK_IMAGE_REPLACE);
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_paint_t white = { .color = EK_WHITE };
  if (s->dragged == T_LINE) {
    const ek_vec2_t pts[2] = { s->from, p };
    ek_image_stroke(t.arena, s->stroke, pts, 2, s->size, false, &white);
  } else {
    ek_shape_t shape = ek_shape_make(t.arena, 64);
    ek_rect_t r = { EK_MIN(s->from.x, p.x), EK_MIN(s->from.y, p.y), ek_absf(p.x - s->from.x), ek_absf(p.y - s->from.y) };
    if (s->dragged == T_RECT) ek_shape_rect(&shape, r, 0);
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
  EK_MEM_COPY(l->image.rgba, s->before.rgba, doc_bytes(s));
  const ek_color_t colors[2] = { ek_color_fade(s->color, s->opacity), ek_color_fade(s->color2, s->opacity) };
  ek_image_gradient_t g = { .kind = (ek_image_gradient_kind_t)s->gradient_kind, .from = s->from, .to = p, .colors = colors, .count = 2 };
  if (ek_absf(p.x - s->from.x) + ek_absf(p.y - s->from.y) < 1.0f) g.to.x += 1.0f;
  fill_all(s, l->image, &(ek_image_paint_t){ .gradient = &g, .blend = s->blend, .mask = sel_mask(s) });
  comp_update(s, whole(s));
}

static void move_apply(editor_t *s, ek_vec2_t offset) {
  layer_t *l = cur(s);
  ek_image_fill_rect(l->image, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
  ek_image_draw_pro(l->image, s->before, &(ek_image_draw_t){ .position = { ek_floorf(offset.x + 0.5f), ek_floorf(offset.y + 0.5f) }, .blend = EK_IMAGE_REPLACE });
  comp_update(s, whole(s));
}

// Edit > Clear (Delete) and Edit > Fill: through the selection.
static void layer_clear(editor_t *s) {
  if (!s->layer_count) return;
  undo_push(s, "Clear");
  if (s->selected) ek_image_draw_pro(cur(s)->image, s->selection, &(ek_image_draw_t){ .blend = EK_IMAGE_ERASE });
  else ek_image_fill_rect(cur(s)->image, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
  comp_update(s, whole(s));
}

static void layer_fill(editor_t *s) {
  if (!s->layer_count) return;
  undo_push(s, "Fill with the colour");
  fill_all(s, cur(s)->image, &(ek_image_paint_t){ .color = ek_color_fade(s->color, s->opacity), .blend = s->blend, .mask = sel_mask(s) });
  comp_update(s, whole(s));
}

static void layer_opaque(editor_t *s) {
  if (!s->layer_count) return;
  undo_push(s, "Remove transparency");
  ek_image_channel(cur(s)->image, EK_CHANNEL_ALPHA, cur(s)->image, EK_CHANNEL_ONE, false);
  comp_update(s, whole(s));
}

// --- filters ---

static void filter_apply(editor_t *s, ek_arena_t *a, ek_image_t img) {
  const filter_params_t *f = &s->f;
  u32 w = img.width, h = img.height;
  switch (s->filter) {
    case F_BLUR: ek_image_blur(a, img, f->blur); break;
    case F_SHARPEN: ek_image_sharpen(a, img, f->sharpen_radius, f->sharpen_amount); break;
    case F_EMBOSS: {
      const f32 k = f->emboss, kernel[9] = { -2.0f * k, -k, 0, -k, 1, k, 0, k, 2.0f * k };
      ek_image_convolve(a, img, kernel, 3, 3, 1, 0);
      break;
    }
    case F_EDGES: {
      const f32 k = f->edges, kernel[9] = { -k, -k, -k, -k, 8.0f * k, -k, -k, -k, -k };
      ek_image_convolve(a, img, kernel, 3, 3, 1, 0);
      ek_image_adjust(img, &(ek_image_adjust_t){ .invert = true });
      break;
    }
    case F_NOISE: {
      ek_image_t n = ek_image_noise(a, w, h, &(ek_noise_pattern_t){ .kind = (ek_noise_kind_t)f->noise_kind, .seed = 27, .octaves = 4 }, f->noise_scale, EK_BLACK, EK_WHITE);
      ek_image_draw_pro(img, n, &(ek_image_draw_t){ .blend = EK_IMAGE_OVERLAY, .tint = ek_color_fade(EK_WHITE, f->noise_amount) });
      ek_image_channel(img, EK_CHANNEL_ALPHA, s->before, EK_CHANNEL_ALPHA, false);
      break;
    }
    case F_PIXELATE: {
      u32 sw = EK_MAX((u32)((f32)w / f->pixel), 1u), sh = EK_MAX((u32)((f32)h / f->pixel), 1u);
      ek_image_t big = ek_image_resize(a, ek_image_resize(a, img, sw, sh, EK_RESIZE_AREA), w, h, EK_RESIZE_NEAREST);
      EK_MEM_COPY(img.rgba, big.rgba, (u64)w * h * 4u);
      break;
    }
    case F_POSTERIZE: {
      ek_color_t pal[64];
      u32 n = ek_image_palette(a, img, pal, EK_CLAMP(f->colors, 2u, 64u));
      ek_image_quantize(a, img, pal, n, (ek_dither_t)f->dither);
      ek_image_channel(img, EK_CHANNEL_ALPHA, s->before, EK_CHANNEL_ALPHA, false);
      break;
    }
    case F_REPLACE: ek_image_replace(img, s->color, s->color2, f->tolerance); break;
    case F_GLOW:
    case F_OUTLINE: { // around the layer, under it
      bool glow = s->filter == F_GLOW;
      ek_image_t g = ek_image_outline(a, img, &(ek_image_outline_t){ .width = glow ? f->glow * 0.25f : f->outline, .softness = glow ? f->glow : 1.0f,
                                                                     .color = glow ? f->glow_color : f->outline_color, .only = true });
      s32 pad = ((s32)g.width - (s32)w) / 2;
      ek_image_t under = ek_image_copy(a, g, (ek_image_rect_t){ pad, pad, (s32)w, (s32)h }, EK_BLANK);
      ek_image_draw(under, img, 0, 0);
      EK_MEM_COPY(img.rgba, under.rgba, (u64)w * h * 4u);
      break;
    }
    case F_NORMAL: {
      ek_image_t n = ek_image_normal_map(a, img, f->bumps, true);
      EK_MEM_COPY(img.rgba, n.rgba, (u64)w * h * 4u);
      break;
    }
    case F_FIELD: {
      ek_image_t d = ek_image_field(a, img, f->field);
      s32 pad = ((s32)d.width - (s32)w) / 2;
      ek_image_t mid = ek_image_copy(a, d, (ek_image_rect_t){ pad, pad, (s32)w, (s32)h }, EK_BLANK);
      EK_MEM_COPY(img.rgba, mid.rgba, (u64)w * h * 4u);
      break;
    }
    case F_BLEED: ek_image_bleed(a, img); break;
    case F_COUNT:
    default: break;
  }
}

// The filter as set, at once (Ctrl+F, Filter > the filter again).
static void filter_again(editor_t *s) {
  preview_commit(s);
  preview_apply(s, P_FILTER);
}

// --- the view ---

static void zoom_at(editor_t *s, ek_vec2_t at, f32 factor) {
  f32 z = EK_CLAMP(s->zoom * factor, 0.05f, 32.0f);
  ek_vec2_t p = { (at.x - s->pan.x) / s->zoom, (at.y - s->pan.y) / s->zoom };
  s->pan = (ek_vec2_t){ at.x - p.x * z, at.y - p.y * z };
  s->zoom = z;
  s->fit = false;
}

static void zoom_actual(editor_t *s) { zoom_at(s, (ek_vec2_t){ s->view.x * 0.5f, s->view.y * 0.5f }, 1.0f / s->zoom); }

// The canvas's mouse: press, drag, release, in the picture's pixels.
static void canvas_input(ek_t *e, editor_t *s, ek_ui_signal_t sig) {
  if (!(s->zoom > 0.0f)) s->zoom = 1.0f; // before the canvas has a size
  ek_vec2_t p = { (sig.mouse.x - s->pan.x) / s->zoom, (sig.mouse.y - s->pan.y) / s->zoom };
  s->hovering = sig.hovered;
  s->mouse = sig.mouse;
  s->at = p;
  u32 mods = ek_mods(e);
  bool shift = (mods & EK_MOD_SHIFT) != 0, alt = (mods & EK_MOD_ALT) != 0;
  if (sig.hovered) {
    f32 wheel = ek_mouse_wheel(e).y;
    if (wheel != 0.0f) zoom_at(s, sig.mouse, ek_exp2f(wheel * 0.25f)); // about the mouse
  }
  // The hand, Space held, or the middle button: the view moves.
  bool hand = s->tool == T_HAND || (ek_key_down(e, EK_KEY_SPACE) && !ek_ui_wants_keyboard(s->ui));
  if (sig.pressed && hand && !s->dragging) s->panning = true;
  if (s->panning || (sig.hovered && ek_mouse_down(e, EK_MOUSE_MIDDLE))) {
    ek_vec2_t d = ek_mouse_delta(e);
    s->pan.x += d.x;
    s->pan.y += d.y;
    s->fit = false;
  }
  if (s->panning) {
    if (sig.released || !ek_mouse_down(e, EK_MOUSE_LEFT)) s->panning = false;
    return;
  }
  layer_t *l = cur(s);
  if (sig.pressed && s->layer_count) {
    s->from = s->last = p;
    tool_kind_t tool = s->tool;
    if (alt && tool >= T_BRUSH && tool <= T_ELLIPSE) tool = T_PICKER; // Photoshop's Alt
    s32 x = (s32)ek_floorf(p.x), y = (s32)ek_floorf(p.y);
    switch (tool) {
      case T_PICKER: {
        ek_color_t c = ek_image_at(s->comp, x, y);
        if (c.a) s->color = (ek_color_t){ c.r, c.g, c.b, 255 };
        SAY(s, "picked {}, {}, {}", sp_fmt_uint(c.r), sp_fmt_uint(c.g), sp_fmt_uint(c.b));
        return;
      }
      case T_ZOOM: zoom_at(s, sig.mouse, alt ? 0.5f : 2.0f); return;
      case T_WAND: {
        ek_temp_t t = ek_scratch_begin(NULL);
        ek_image_t mask = ek_image_select(t.arena, s->comp, x, y, s->tolerance, s->connected);
        if (!(shift && s->selected)) ek_image_fill_rect(s->selection, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
        ek_image_draw_pro(s->selection, mask, &(ek_image_draw_t){ .blend = EK_IMAGE_OVER });
        ek_temp_end(t);
        s->selected = true;
        selection_changed(s);
        SAY(s, "selected what is like it (tolerance {}){}", sp_fmt_float((f64)s->tolerance), sp_fmt_cstr(shift ? ", added" : ""));
        return;
      }
      case T_TEXT:
        s->text_at = p;
        ek_ui_popup_open(s->ui, sp_str_lit("Text"), NULL);
        return;
      case T_FILL: {
        undo_push(s, "Fill");
        ek_temp_t t = ek_scratch_begin(NULL);
        ek_image_t mask = ek_image_select(t.arena, l->image, x, y, s->tolerance, s->connected);
        ek_image_fill_rect(s->stroke, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
        ek_image_draw_pro(s->stroke, mask, &(ek_image_draw_t){ .blend = EK_IMAGE_REPLACE });
        ek_temp_end(t);
        EK_MEM_COPY(s->before.rgba, l->image.rgba, doc_bytes(s));
        s->dragged = T_FILL;
        stroke_apply(s, whole(s));
        return;
      }
      case T_SELECT:
      case T_HAND:
        break;
      case T_MOVE:
      case T_BRUSH:
      case T_ERASER:
      case T_GRADIENT:
      case T_LINE:
      case T_RECT:
      case T_ELLIPSE:
        undo_push(s, tool_names[tool]);
        EK_MEM_COPY(s->before.rgba, l->image.rgba, doc_bytes(s));
        ek_image_fill_rect(s->stroke, whole(s), EK_BLANK, EK_IMAGE_REPLACE);
        s->stroke_rect = (ek_image_rect_t){0};
        break;
      case T_COUNT:
      default: return;
    }
    s->dragged = tool;
    s->dragging = true;
  }
  if (!s->dragging) return;
  if (sig.down) {
    switch (s->dragged) {
      case T_BRUSH:
      case T_ERASER:
        if (sig.pressed || p.x != s->last.x || p.y != s->last.y) {
          const ek_vec2_t pts[2] = { s->last, p };
          ek_temp_t t = ek_scratch_begin(NULL);
          ek_image_stroke(t.arena, s->stroke, pts, sig.pressed ? 1u : 2u, s->size, false, &(ek_image_paint_t){ .color = EK_WHITE });
          ek_temp_end(t);
          ek_image_rect_t r = around(s->last, p, s->size);
          s->stroke_rect = rect_union(s->stroke_rect, r);
          stroke_apply(s, r);
        }
        break;
      case T_LINE:
      case T_RECT:
      case T_ELLIPSE: shape_preview(s, p, shift); break;
      case T_GRADIENT: gradient_apply(s, p); break;
      case T_MOVE: move_apply(s, (ek_vec2_t){ p.x - s->from.x, p.y - s->from.y }); break;
      case T_SELECT: select_rect(s, s->from, p); break;
      case T_WAND:
      case T_PICKER:
      case T_FILL:
      case T_TEXT:
      case T_HAND:
      case T_ZOOM:
      case T_COUNT:
      default: break;
    }
    s->last = p;
  }
  if (sig.released) s->dragging = false;
}

// --- panels ---

static void panel_tools(editor_t *s, ek_ui_t *ui) {
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  for (u32 row = 0; row < T_COUNT; row += 5u) {
    EK_UI_BOX(ui, "", .gap = 3, .align_y = EK_UI_ALIGN_CENTER) {
      for (u32 i = row; i < EK_MIN(row + 5u, (u32)T_COUNT); i++) {
        c8 key[24], tip[48];
        ek_ui_signal_t b = ek_ui_button_icon(ui, FMT(key, "##tool{}", sp_fmt_uint(i)), tool_icons[i], (sp_str_t){0});
        if ((u32)s->tool == i) ek_ui_box_desc(b.box)->background = th->accent;
        if (b.clicked) s->tool = (tool_kind_t)i;
        ek_ui_tooltip(ui, b, FMT(tip, "{} ({})", sp_fmt_cstr(tool_names[i]), sp_fmt_cstr(tool_keys_text[i])));
      }
    }
  }
  // The front and back colours, as Photoshop keeps them.
  EK_UI_BOX(ui, "", .gap = 4, .align_y = EK_UI_ALIGN_CENTER) {
    ek_ui_color(ui, sp_str_lit("##front"), &s->color);
    ek_ui_signal_t sw = ek_ui_button_icon(ui, sp_str_lit("##swap"), EK_UI_ICON_REFRESH, (sp_str_t){0});
    if (sw.clicked) {
      ek_color_t c = s->color;
      s->color = s->color2, s->color2 = c;
    }
    ek_ui_tooltip(ui, sw, sp_str_lit("Swap them (X)"));
    ek_ui_color(ui, sp_str_lit("##back"), &s->color2);
    ek_ui_signal_t bw = ek_ui_button_icon(ui, sp_str_lit("##bw"), EK_UI_ICON_REPLY, (sp_str_t){0});
    if (bw.clicked) s->color = EK_BLACK, s->color2 = EK_WHITE;
    ek_ui_tooltip(ui, bw, sp_str_lit("Black and white (D)"));
  }
  // Between them, mixed in OKLab: no grey middle.
  EK_UI_BOX(ui, "", .gap = 2) {
    for (u32 i = 0; i < 10u; i++) {
      ek_color_t c = ek_color_mix(s->color, s->color2, (f32)i / 9.0f);
      c8 key[16];
      ek_ui_box_t *b = ek_ui_box_begin(ui, FMT(key, "mix{}", sp_fmt_uint(i)), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(16), .height = EK_UI_FIXED(14),
        .background = c, .radius = 2, .flags = EK_UI_CLICKABLE, .cursor = EK_CURSOR_HAND });
      if (ek_ui_signal(ui, b).clicked) s->color = c;
      ek_ui_box_end(ui);
    }
  }
  ek_ui_separator(ui);
  c8 head[48];
  ek_ui_heading(ui, FMT(head, "{}  ({})", sp_fmt_cstr(tool_names[s->tool]), sp_fmt_cstr(tool_keys_text[s->tool])));
  tool_kind_t t = s->tool;
  bool paints = t == T_BRUSH || t == T_LINE || t == T_RECT || t == T_ELLIPSE || t == T_FILL || t == T_GRADIENT || t == T_TEXT;
  EK_UI_FORM(ui, "tool") {
    if (t == T_BRUSH || t == T_ERASER || t == T_LINE || ((t == T_RECT || t == T_ELLIPSE) && !s->filled)) ek_ui_slider(ui, sp_str_lit("Size##tool"), &s->size, 1, 200);
    if (paints || t == T_ERASER) ek_ui_slider(ui, sp_str_lit("Opacity##tool"), &s->opacity, 0.01f, 1);
    if (paints) {
      const char *blends[EK_IMAGE_BLENDS];
      for (u32 i = 0; i < EK_IMAGE_BLENDS; i++) blends[i] = ek_image_blend_name((ek_image_blend_t)i);
      u32 blend = (u32)s->blend;
      ek_ui_dropdown(ui, sp_str_lit("Blend##tool"), blends, EK_IMAGE_BLENDS, &blend);
      s->blend = (ek_image_blend_t)blend;
    }
    if (t == T_RECT || t == T_ELLIPSE) EK_UI_FORM_ROW(ui, "Filled") ek_ui_toggle(ui, sp_str_lit("##filled"), &s->filled);
    if (t == T_FILL || t == T_WAND) {
      ek_ui_slider(ui, sp_str_lit("Tolerance##tool"), &s->tolerance, 0, 1);
      EK_UI_FORM_ROW(ui, "Touching") ek_ui_toggle(ui, sp_str_lit("##connected"), &s->connected);
    }
    if (t == T_GRADIENT) {
      const char *kinds[4] = { "Linear", "Radial", "Square", "Conic" };
      ek_ui_dropdown(ui, sp_str_lit("Kind##gradient"), kinds, 4, &s->gradient_kind);
    }
    if (t == T_TEXT) ek_ui_slider(ui, sp_str_lit("Text size"), &s->text_size, 8, 200);
  }
  weak(ui, sp_cstr_as_str(tool_notes[t]));
}

static void panel_layers(editor_t *s, ek_ui_t *ui) {
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  if (!s->layer_count) return;
  layer_t *l = cur(s);
  EK_UI_FORM(ui, "layer") {
    const char *blends[EK_IMAGE_BLENDS];
    for (u32 i = 0; i < EK_IMAGE_BLENDS; i++) blends[i] = ek_image_blend_name((ek_image_blend_t)i);
    u32 blend = (u32)l->blend;
    if (ek_ui_dropdown(ui, sp_str_lit("Blend##layer"), blends, EK_IMAGE_BLENDS, &blend).changed) {
      l->blend = (ek_image_blend_t)blend;
      comp_update(s, whole(s));
    }
    if (ek_ui_slider(ui, sp_str_lit("Opacity##layer"), &l->opacity, 0, 1).changed) comp_update(s, whole(s));
  }
  for (u32 k = s->layer_count; k-- > 0;) { // the top one first
    layer_t *lk = &s->layers[k];
    c8 key[24], eye[24], thumb[24], sub[48];
    ek_ui_box_t *row = ek_ui_box_begin(ui, FMT(key, "layer{}", sp_fmt_uint(k)), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .padding = EK_UI_PAD_XY(4, 3),
      .gap = 8, .radius = 3, .align_y = EK_UI_ALIGN_CENTER, .background = k == s->current ? th->background_pop : EK_BLANK,
      .flags = EK_UI_CLICKABLE | EK_UI_HOT_EFFECTS });
    ek_ui_signal_t eye_sig = ek_ui_button_icon(ui, FMT(eye, "##eye{}", sp_fmt_uint(k)), lk->hidden ? EK_UI_ICON_MINUS : EK_UI_ICON_EYE, (sp_str_t){0});
    if (eye_sig.clicked) {
      lk->hidden = !lk->hidden;
      comp_update(s, whole(s));
    }
    ek_ui_tooltip(ui, eye_sig, lk->hidden ? sp_str_lit("Show it") : sp_str_lit("Hide it"));
    ek_ui_image(ui, FMT(thumb, "##thumb{}", sp_fmt_uint(k)), (ek_ui_image_t){ .texture = s->thumbs[k] }, (ek_vec2_t){ (f32)THUMB, (f32)THUMB }, 2);
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .gap = 1) {
      ek_ui_label(ui, sp_cstr_as_str(lk->name));
      if (lk->blend != EK_IMAGE_OVER || lk->opacity < 1.0f) {
        weak(ui, FMT(sub, "{}, {}%", sp_fmt_cstr(ek_image_blend_name(lk->blend)), sp_fmt_uint((u32)(lk->opacity * 100.0f + 0.5f))));
      }
    }
    if (ek_ui_signal(ui, row).clicked) layer_select(s, k);
    ek_ui_box_end(ui);
  }
  EK_UI_BOX(ui, "", .gap = 3, .align_y = EK_UI_ALIGN_CENTER) {
    const struct { const char *key, *tip; ek_ui_icon_t icon; } buttons[6] = {
      { "##add", "New layer (Ctrl+Shift+N)", EK_UI_ICON_PLUS }, { "##dup", "Duplicate (Ctrl+J)", EK_UI_ICON_COPY },
      { "##merge", "Merge down (Ctrl+E)", EK_UI_ICON_DOWNLOAD }, { "##up", "Up", EK_UI_ICON_ARROW_UP },
      { "##down", "Down", EK_UI_ICON_ARROW_DOWN }, { "##del", "Delete", EK_UI_ICON_TRASH },
    };
    for (u32 i = 0; i < 6u; i++) {
      ek_ui_signal_t b = ek_ui_button_icon(ui, sp_cstr_as_str(buttons[i].key), buttons[i].icon, (sp_str_t){0});
      ek_ui_tooltip(ui, b, sp_cstr_as_str(buttons[i].tip));
      if (!b.clicked) continue;
      switch (i) {
        case 0: layer_add(s, "Layer", (ek_image_t){0}); break;
        case 1: layer_duplicate(s); break;
        case 2: layer_merge_down(s); break;
        case 3: layer_move(s, true); break;
        case 4: layer_move(s, false); break;
        default: layer_delete(s); break;
      }
    }
  }
  EK_UI_FORM(ui, "name") ek_ui_text_field(ui, sp_str_lit("Name##layer"), cur(s)->name, sizeof(cur(s)->name));
}

static void preview_buttons(editor_t *s, ek_ui_t *ui, preview_t kind) {
  EK_UI_ROW(ui) {
    if (ek_ui_button_accent(ui, kind == P_ADJUST ? sp_str_lit("Apply##adjust") : sp_str_lit("Apply##filter")).clicked) preview_apply(s, kind);
    ek_ui_disabled_push(ui, s->preview != kind);
    if (ek_ui_button(ui, kind == P_ADJUST ? sp_str_lit("Cancel##adjust") : sp_str_lit("Cancel##filter")).clicked) preview_cancel(s);
    ek_ui_disabled_pop(ui);
  }
  c8 on[96];
  const layer_t *l = &s->layers[s->preview == kind ? s->preview_layer : s->current];
  weak(ui, FMT(on, "{} {}{}", sp_fmt_cstr(s->preview == kind ? "Previewing on" : "On"), sp_fmt_cstr(l->name),
               sp_fmt_cstr(s->selected ? ", inside the selection" : "")));
}

// Adjustments: seen live on the layer; Apply keeps them.
static void panel_adjust(editor_t *s, ek_ui_t *ui) {
  bool changed = false;
  ek_image_adjust_t *a = &s->adjust;
  EK_UI_FORM(ui, "adjust") {
    changed |= ek_ui_slider(ui, sp_str_lit("Exposure"), &a->exposure, -3, 3).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Contrast"), &a->contrast, -1, 1).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Saturation"), &a->saturation, -1, 1).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Hue"), &a->hue, -180, 180).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Temperature"), &a->temperature, -1, 1).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Gamma"), &a->gamma, 0.2f, 3).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("Black"), &a->black, 0, 0.5f).changed;
    changed |= ek_ui_slider(ui, sp_str_lit("White"), &a->white, 0.5f, 1).changed;
    EK_UI_FORM_ROW(ui, "Invert") changed |= ek_ui_toggle(ui, sp_str_lit("##invert"), &a->invert).changed;
  }
  if (changed) preview_run(s, P_ADJUST);
  preview_buttons(s, ui, P_ADJUST);
}

// Filters: pick one, its settings show it live on the layer; Apply keeps it.
static void panel_filters(editor_t *s, ek_ui_t *ui) {
  bool changed = false;
  filter_params_t *f = &s->f;
  EK_UI_FORM(ui, "filter") {
    u32 k = (u32)s->filter;
    if (ek_ui_dropdown(ui, sp_str_lit("Filter"), filter_names, F_COUNT, &k).changed) s->filter = (filter_kind_t)k, changed = true;
  }
  weak(ui, sp_cstr_as_str(filter_notes[s->filter]));
  EK_UI_FORM(ui, "settings") {
    switch (s->filter) {
      case F_BLUR: changed |= ek_ui_slider(ui, sp_str_lit("Radius (px)##blur"), &f->blur, 0.5f, 60).changed; break;
      case F_SHARPEN:
        changed |= ek_ui_slider(ui, sp_str_lit("Radius (px)##sharpen"), &f->sharpen_radius, 0.3f, 10).changed;
        changed |= ek_ui_slider(ui, sp_str_lit("Amount##sharpen"), &f->sharpen_amount, 0.1f, 4).changed;
        break;
      case F_EMBOSS: changed |= ek_ui_slider(ui, sp_str_lit("Strength##emboss"), &f->emboss, 0.1f, 3).changed; break;
      case F_EDGES: changed |= ek_ui_slider(ui, sp_str_lit("Strength##edges"), &f->edges, 0.2f, 4).changed; break;
      case F_NOISE: {
        const char *kinds[4] = { "Gradient", "Value", "Cells", "Cell edges" };
        changed |= ek_ui_dropdown(ui, sp_str_lit("Kind##noise"), kinds, 4, &f->noise_kind).changed;
        changed |= ek_ui_slider(ui, sp_str_lit("Scale (px)##noise"), &f->noise_scale, 2, 200).changed;
        changed |= ek_ui_slider(ui, sp_str_lit("Amount##noise"), &f->noise_amount, 0, 1).changed;
        break;
      }
      case F_PIXELATE: changed |= ek_ui_slider(ui, sp_str_lit("Cell (px)##pixelate"), &f->pixel, 2, 64).changed; break;
      case F_POSTERIZE: {
        s32 colors = (s32)f->colors;
        changed |= ek_ui_drag_s32(ui, sp_str_lit("Colours##posterize"), &colors, 0.2f, 2, 64).changed;
        f->colors = (u32)colors;
        const char *dithers[EK_DITHERS] = { "None", "Ordered", "Diffused" };
        changed |= ek_ui_dropdown(ui, sp_str_lit("Dither##posterize"), dithers, EK_DITHERS, &f->dither).changed;
        break;
      }
      case F_REPLACE:
        EK_UI_FORM_ROW(ui, "From, to") {
          changed |= ek_ui_color(ui, sp_str_lit("##replace_from"), &s->color).changed;
          changed |= ek_ui_color(ui, sp_str_lit("##replace_to"), &s->color2).changed;
        }
        changed |= ek_ui_slider(ui, sp_str_lit("Tolerance##replace"), &f->tolerance, 0.01f, 1).changed;
        break;
      case F_GLOW:
        changed |= ek_ui_slider(ui, sp_str_lit("Size (px)##glow"), &f->glow, 1, 60).changed;
        EK_UI_FORM_ROW(ui, "Colour") changed |= ek_ui_color(ui, sp_str_lit("##glow_color"), &f->glow_color).changed;
        break;
      case F_OUTLINE:
        changed |= ek_ui_slider(ui, sp_str_lit("Width (px)##outline"), &f->outline, 1, 30).changed;
        EK_UI_FORM_ROW(ui, "Colour") changed |= ek_ui_color(ui, sp_str_lit("##outline_color"), &f->outline_color).changed;
        break;
      case F_NORMAL: changed |= ek_ui_slider(ui, sp_str_lit("Bumps##normal"), &f->bumps, 0.5f, 10).changed; break;
      case F_FIELD: changed |= ek_ui_slider(ui, sp_str_lit("Range (px)##field"), &f->field, 2, 64).changed; break;
      case F_BLEED:
      case F_COUNT:
      default: break;
    }
  }
  if (changed) preview_run(s, P_FILTER);
  preview_buttons(s, ui, P_FILTER);
}

static void panel_image(editor_t *s, ek_ui_t *ui) {
  ek_ui_labelf(ui, "{} x {} pixels, {} layers", sp_fmt_uint(s->width), sp_fmt_uint(s->height), sp_fmt_uint(s->layer_count));
  EK_UI_FORM(ui, "size") {
    s32 was_w = s->resize_w, was_h = s->resize_h;
    ek_ui_drag_s32(ui, sp_str_lit("Width##size"), &s->resize_w, 1, 1, (s32)SIDE_MAX);
    ek_ui_drag_s32(ui, sp_str_lit("Height##size"), &s->resize_h, 1, 1, (s32)SIDE_MAX);
    EK_UI_FORM_ROW(ui, "Keep its shape") ek_ui_toggle(ui, sp_str_lit("##ratio"), &s->keep_ratio);
    if (s->keep_ratio && s->resize_w != was_w) s->resize_h = EK_CLAMP((s32)((f32)s->resize_w * (f32)s->height / (f32)s->width + 0.5f), 1, (s32)SIDE_MAX);
    else if (s->keep_ratio && s->resize_h != was_h) s->resize_w = EK_CLAMP((s32)((f32)s->resize_h * (f32)s->width / (f32)s->height + 0.5f), 1, (s32)SIDE_MAX);
    const char *filters[EK_RESIZE_FILTERS] = { "Mitchell", "Lanczos", "Area", "Bilinear", "Nearest" };
    ek_ui_dropdown(ui, sp_str_lit("Filter##size"), filters, EK_RESIZE_FILTERS, &s->resize_filter);
  }
  EK_UI_ROW(ui) {
    if (ek_ui_button(ui, sp_str_lit("Resize")).clicked) doc_reshape(s, (u32)s->resize_w, (u32)s->resize_h, fn_resize, "resized");
    if (ek_ui_button(ui, sp_str_lit("Canvas size")).clicked) doc_reshape(s, (u32)s->resize_w, (u32)s->resize_h, fn_canvas, "canvas");
  }
  EK_UI_ROW(ui) {
    ek_ui_disabled_push(ui, !s->selected);
    if (ek_ui_button(ui, sp_str_lit("Crop")).clicked) doc_reshape(s, 0, 0, fn_crop, "cropped to the selection");
    ek_ui_disabled_pop(ui);
    ek_ui_disabled_push(ui, s->selected);
    if (ek_ui_button(ui, sp_str_lit("Trim")).clicked) doc_reshape(s, 0, 0, fn_crop, "trimmed");
    ek_ui_disabled_pop(ui);
  }
  EK_UI_ROW(ui) {
    if (ek_ui_button(ui, sp_str_lit("Turn left")).clicked) doc_reshape(s, 0, 0, fn_turn_left, "turned");
    if (ek_ui_button(ui, sp_str_lit("Turn right")).clicked) doc_reshape(s, 0, 0, fn_turn_right, "turned");
  }
  EK_UI_ROW(ui) {
    if (ek_ui_button(ui, sp_str_lit("Flip across")).clicked) image_flip(s, true);
    if (ek_ui_button(ui, sp_str_lit("Flip up")).clicked) image_flip(s, false);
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
      ek_ui_box_t *b = ek_ui_box_begin(ui, FMT(key, "pal{}", sp_fmt_uint(i)), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(16), .height = EK_UI_FIXED(22),
        .background = s->palette[i], .radius = 2, .flags = EK_UI_CLICKABLE, .cursor = EK_CURSOR_HAND });
      if (ek_ui_signal(ui, b).clicked) s->color = s->palette[i];
      ek_ui_box_end(ui);
    }
  }
  if (s->palette_count) weak(ui, sp_str_lit("Click one to paint with it."));
}

static void diff_toggle(editor_t *s) {
  if (s->show_diff) {
    ek_temp_t t = ek_scratch_begin(NULL);
    s->show_diff = false;
    comp_update(s, whole(s)); // the picture without the last difference
    ek_image_t d = ek_image_diff(t.arena, s->original, s->comp, &s->diff_stats);
    slot_image(s, &s->diff);
    if (d.width == s->width && d.height == s->height) EK_MEM_COPY(s->diff.rgba, d.rgba, doc_bytes(s));
    s->show_diff = true;
    ek_temp_end(t);
    SAY(s, "{} pixels differ from the opened picture, by {} at the most", sp_fmt_uint(s->diff_stats.pixels), sp_fmt_uint(s->diff_stats.largest));
  }
  comp_update(s, whole(s));
}

static void panel_history(editor_t *s, ek_ui_t *ui) {
  EK_UI_ROW(ui) {
    if (ek_ui_button_icon(ui, sp_str_lit("##undo"), EK_UI_ICON_ARROW_LEFT, sp_str_lit("Undo")).clicked) undo(s);
    if (ek_ui_button_icon(ui, sp_str_lit("##redo"), EK_UI_ICON_ARROW_RIGHT, sp_str_lit("Redo")).clicked) redo(s);
  }
  if (ek_ui_selectable_icon(ui, sp_str_lit("Opened##h"), EK_UI_ICON_FILE, s->undo_at == 0).clicked) history_go(s, 0);
  for (u32 i = 0; i < s->undo_count; i++) {
    c8 label[64];
    bool done = i < s->undo_at;
    if (ek_ui_selectable_icon(ui, FMT(label, "{}##h{}", sp_fmt_cstr(s->undo[i].what), sp_fmt_uint(i)), done ? EK_UI_ICON_CHECK : EK_UI_ICON_REPLY,
                              s->undo_at == i + 1u).clicked) {
      history_go(s, i + 1u);
    }
  }
  weak(ui, sp_str_lit("Click a step to go back to it."));
}

// --- files ---

static const char *const formats[EK_IMAGE_FORMATS] = { "PNG", "JPEG", "BMP", "QOI", "GIF" };
static const char *const extensions[EK_IMAGE_FORMATS] = { "png", "jpg", "bmp", "qoi", "gif" };

// To the path the save dialog chose (desktop), else the saves (a browser: a download).
static void file_out(ek_t *e, editor_t *s, const char *name, sp_mem_slice_t bytes, const char *path) {
  if (!bytes.len) {
    SAY(s, "{}: nothing to write", sp_fmt_cstr(name));
  } else if (path && path[0] && ek_fs_write(e, path, bytes.data, bytes.len) == EK_OK) {
    SAY(s, "wrote {} ({} KB)", sp_fmt_cstr(path), sp_fmt_uint(bytes.len / 1024u));
  } else if (ek_offer_file(e, name, bytes.data, bytes.len)) {
    SAY(s, "{} offered for download ({} KB)", sp_fmt_cstr(name), sp_fmt_uint(bytes.len / 1024u));
  } else {
    ek_request_free(e, ek_save_write(e, name, bytes.data, bytes.len));
    SAY(s, "saved {} ({} KB)", sp_fmt_cstr(name), sp_fmt_uint(bytes.len / 1024u));
  }
  ek_ui_toast(s->ui, sp_cstr_as_str(s->status), bytes.len ? EK_UI_TONE_GOOD : EK_UI_TONE_BAD);
}

static void export_image(ek_t *e, editor_t *s, const char *path) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  sp_mem_slice_t bytes = ek_image_encode(t.arena, work, s->comp, &(ek_image_encode_t){ .format = (ek_image_format_t)s->format, .quality = s->quality });
  c8 name[32];
  CFMT(name, "image.{}", sp_fmt_cstr(extensions[s->format]));
  file_out(e, s, name, bytes, path);
  ek_arena_destroy(work);
  ek_temp_end(t);
}

// Every layer a frame.
static void export_gif(ek_t *e, editor_t *s) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_arena_t *work = ek_arena_create(EK_MB(512));
  ek_image_frame_t frames[LAYERS];
  for (u32 i = 0; i < s->layer_count; i++) frames[i] = (ek_image_frame_t){ s->layers[i].image, s->frame_seconds };
  file_out(e, s, "layers.gif", ek_image_encode_gif(t.arena, work, frames, s->layer_count, &(ek_gif_desc_t){ .dither = (ek_dither_t)s->f.dither }), NULL);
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

static void save_as(editor_t *s, ek_ui_t *ui) {
  s->save_dialog.save = true;
  c8 name[32];
  CFMT(name, "image.{}", sp_fmt_cstr(extensions[s->format]));
  set_text(s->save_dialog.name, sizeof(s->save_dialog.name), name);
  ek_ui_file_dialog_open(ui, sp_str_lit("Save the picture"), &s->save_dialog);
}

static void panel_export(ek_t *e, editor_t *s, ek_ui_t *ui) {
  EK_UI_FORM(ui, "export") {
    ek_ui_dropdown(ui, sp_str_lit("Format"), formats, EK_IMAGE_FORMATS, &s->format);
    if (s->format == EK_IMAGE_JPEG) {
      s32 q = (s32)s->quality;
      ek_ui_drag_s32(ui, sp_str_lit("Quality"), &q, 0.5f, 1, 100);
      s->quality = (u32)q;
    }
    ek_ui_slider(ui, sp_str_lit("GIF frame (s)"), &s->frame_seconds, 0.02f, 1);
  }
  if (ek_ui_button_accent(ui, sp_str_lit("Export the picture")).clicked) export_image(e, s, NULL);
  if (ek_ui_button(ui, sp_str_lit("Save as...")).clicked) save_as(s, ui);
  if (ek_ui_button(ui, sp_str_lit("The layers as a GIF")).clicked) export_gif(e, s);
  if (ek_ui_button(ui, sp_str_lit("The layers as a sprite sheet")).clicked) export_sheet(e, s);
  if (ek_ui_button(ui, sp_str_lit("Capture the window as a layer")).clicked) s->capture = ek_texture_read(e, (ek_texture_t){0});
  weak(ui, sp_str_lit("Exports go to the saves folder (a download in a browser); Save as picks a place."));
}

// --- the canvas ---

static void draw_canvas(ek_t *e, const ek_ui_draw_item_t *item, void *user) {
  editor_t *s = user;
  ek_rect_t r = item->rect;
  ek_clip_t was = ek_draw_clip(e, (ek_clip_t){ true, item->clip });
  ek_draw_rect(e, r, PASTEBOARD);
  if (!s->textures_stale) { // a new document shows from the next frame
    ek_rect_t pic = { r.x + s->pan.x, r.y + s->pan.y, (f32)s->width * s->zoom, (f32)s->height * s->zoom };
    ek_rect_t src = { 0, 0, (f32)s->width, (f32)s->height };
    ek_draw_nine_patch(e, s->shadow, FRAME_PAD, (ek_rect_t){ pic.x - FRAME_PAD, pic.y - FRAME_PAD + 6.0f, pic.width + 2.0f * FRAME_PAD, pic.height + 2.0f * FRAME_PAD }, EK_WHITE);
    // Transparency as Photoshop's white and grey checkerboard: a texture repeated.
    ek_draw_texture_rect(e, s->checker, (ek_rect_t){ 0, 0, pic.width / 8.0f, pic.height / 8.0f }, pic, EK_WHITE);
    bool small_one = s->zoom < 0.99f && !s->mips_stale;
    ek_draw_texture_rect(e, small_one ? s->texture_mips : s->texture, src, pic, EK_WHITE);
    if (s->selected) ek_draw_texture_rect(e, s->ants_texture, src, pic, EK_WHITE);
    // The brush's size where it will paint.
    bool brush = s->tool == T_BRUSH || s->tool == T_ERASER;
    if (s->hovering && brush && !s->panning) {
      ek_vec2_t c = { r.x + s->mouse.x, r.y + s->mouse.y };
      f32 rad = EK_MAX(s->size * 0.5f * s->zoom, 2.0f);
      ek_draw_ring(e, c, rad, rad + 1.0f, 0, 360, EK_COLOR(0, 0, 0, 150));
      ek_draw_ring(e, c, rad - 1.0f, rad, 0, 360, EK_COLOR(255, 255, 255, 220));
    }
  }
  ek_draw_clip(e, was);
}

// --- the frame ---

static ek_ui_theme_t theme_photoshop(void) {
  ek_ui_theme_t t = ek_ui_theme_dark();
  const ek_color_t blue = EK_COLOR(0x14, 0x73, 0xe6, 255); // Spectrum's
  t.background = PS_GREY(0x32);
  t.background_alt = PS_GREY(0x28);
  t.background_pop = PS_GREY(0x4a);
  t.field = PS_GREY(0x24);
  t.button = PS_GREY(0x3e);
  t.border = PS_GREY(0x48);
  t.text = PS_GREY(0xd6);
  t.text_weak = PS_GREY(0x9a);
  t.accent = blue;
  t.focus_border = blue;
  t.focus_overlay = EK_COLOR(0x14, 0x73, 0xe6, 0x18);
  t.selection = EK_COLOR(0x14, 0x73, 0xe6, 0x66);
  t.cursor = PS_GREY(0xf0);
  t.floating_background = PS_GREY(0x32);
  t.floating_border = PS_GREY(0x1a);
  t.blur = 0;
  t.tab = PS_GREY(0x32);
  t.tab_border = PS_GREY(0x48);
  t.tab_inactive = PS_GREY(0x28);
  t.tab_inactive_border = PS_GREY(0x30);
  t.drop_site = EK_COLOR(0x14, 0x73, 0xe6, 0x10);
  t.drop_site_border = EK_COLOR(0x14, 0x73, 0xe6, 0x40);
  t.inactive_panel = EK_BLANK;
  t.scrollbar = PS_GREY(0x2c);
  t.scroll_thumb = PS_GREY(0x5a);
  t.radius = 3;
  t.window_radius = 4;
  t.gap = 5;
  t.padding = 7;
  t.shadow_size = 4;
  return t;
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 27 images", .width = 1400, .height = 860, .resizable = true })) return NULL;
  editor_t *s = EK_PUSH(ek_arena(e), editor_t);
  ek_save_set_app(e, "ek", "27_image_editor");
  s->theme = theme_photoshop();
  s->tool = T_BRUSH;
  s->color = EK_COLOR(255, 214, 90, 255);
  s->color2 = EK_COLOR(70, 120, 255, 255);
  s->size = 12;
  s->opacity = 1;
  s->tolerance = 0.15f;
  s->text_size = 48;
  s->connected = true;
  s->keep_ratio = true;
  s->f = (filter_params_t){ .blur = 4, .sharpen_radius = 1.5f, .sharpen_amount = 1, .emboss = 1, .edges = 1, .noise_scale = 24, .noise_amount = 0.5f,
                            .pixel = 8, .tolerance = 0.2f, .glow = 16, .outline = 4, .bumps = 3, .field = 16, .glow_color = EK_COLOR(255, 160, 60, 255),
                            .outline_color = EK_COLOR(20, 20, 30, 255), .colors = 8, .dither = EK_DITHER_DIFFUSE };
  s->quality = 90;
  s->frame_seconds = 0.2f;
  set_text(s->text, sizeof(s->text), "Hello");
  s->open_dialog.filter = "png;jpg;jpeg;bmp;tga;gif;qoi;psd;pnm;ppm;pgm";
  // A checkerboard to show transparency through, repeated; the canvas's shadow, made by blurring a square; a texture
  // a layer for thumbnails.
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_image_t check = ek_image_checker(t.arena, 2, 2, 1, PS_GREY(0xff), PS_GREY(0xcc));
  s->checker = ek_texture_from_image(e, check, &(ek_texture_config_t){ .filter = EK_FILTER_NEAREST, .wrap = EK_WRAP_REPEAT });
  ek_image_t shadow = ek_image_make(t.arena, 96, 96, EK_BLANK);
  ek_image_fill_rect(shadow, (ek_image_rect_t){ 24, 24, 48, 48 }, EK_COLOR(0, 0, 0, 170), EK_IMAGE_REPLACE);
  ek_image_blur(t.arena, shadow, 8);
  s->shadow = ek_texture_from_image(e, shadow, NULL);
  for (u32 i = 0; i < LAYERS; i++) s->thumbs[i] = ek_texture_create(e, THUMB, THUMB, NULL);
  ek_temp_end(t);
  doc_example(e, s);
  return s;
}

// The layers' thumbnails: the layer over a checkerboard, its shape kept. With the frame, without waiting.
static void thumbs_update(ek_t *e, editor_t *s) {
  if (!s->thumbs_stale || s->dragging) return;
  ek_temp_t t = ek_scratch_begin(NULL);
  f32 k = EK_MIN((f32)THUMB / (f32)s->width, (f32)THUMB / (f32)s->height);
  u32 tw = EK_CLAMP((u32)((f32)s->width * k + 0.5f), 1u, THUMB), th = EK_CLAMP((u32)((f32)s->height * k + 0.5f), 1u, THUMB);
  ek_image_t back = ek_image_checker(t.arena, tw, th, 4, PS_GREY(0xff), PS_GREY(0xcc));
  for (u32 i = 0; i < s->layer_count; i++) {
    if (!(s->thumbs_stale & (1u << i))) continue;
    ek_image_t img = ek_image_make(t.arena, THUMB, THUMB, PS_GREY(0x28));
    ek_image_t pic = ek_image_copy(t.arena, back, (ek_image_rect_t){0}, EK_BLANK);
    ek_image_draw(pic, ek_image_resize(t.arena, s->layers[i].image, tw, th, EK_RESIZE_AREA), 0, 0);
    ek_image_draw(img, pic, (s32)(THUMB - tw) / 2, (s32)(THUMB - th) / 2);
    if (ek_texture_update_rect(e, s->thumbs[i], img, (ek_image_rect_t){ 0, 0, THUMB, THUMB })) s->thumbs_stale &= ~(1u << i);
  }
  s->thumbs_stale &= (1u << s->layer_count) - 1u;
  ek_temp_end(t);
}

static void shortcuts(ek_t *e, editor_t *s, ek_ui_t *ui) {
  if (ek_ui_wants_keyboard(ui)) return;
  u32 mods = ek_mods(e);
  bool ctrl = (mods & EK_MOD_CTRL) != 0, shift = (mods & EK_MOD_SHIFT) != 0;
  if (ctrl) {
    if (ek_key_repeated(e, EK_KEY_Z)) shift ? redo(s) : undo(s);
    if (ek_key_repeated(e, EK_KEY_Y)) redo(s);
    if (ek_key_pressed(e, EK_KEY_A)) select_all(s);
    if (ek_key_pressed(e, EK_KEY_D)) select_none(s);
    if (ek_key_pressed(e, EK_KEY_I) && shift) select_invert(s);
    if (ek_key_pressed(e, EK_KEY_J)) layer_duplicate(s);
    if (ek_key_pressed(e, EK_KEY_E)) layer_merge_down(s);
    if (ek_key_pressed(e, EK_KEY_F)) filter_again(s);
    if (ek_key_pressed(e, EK_KEY_0)) s->fit = true;
    if (ek_key_pressed(e, EK_KEY_1)) zoom_actual(s);
    if (ek_key_repeated(e, EK_KEY_EQUAL)) zoom_at(s, (ek_vec2_t){ s->view.x * 0.5f, s->view.y * 0.5f }, 1.25f);
    if (ek_key_repeated(e, EK_KEY_MINUS)) zoom_at(s, (ek_vec2_t){ s->view.x * 0.5f, s->view.y * 0.5f }, 0.8f);
    if (ek_key_pressed(e, EK_KEY_S)) shift ? save_as(s, ui) : export_image(e, s, NULL);
    if (ek_key_pressed(e, EK_KEY_O)) ek_ui_file_dialog_open(ui, sp_str_lit("Open a picture"), &s->open_dialog);
    if (ek_key_pressed(e, EK_KEY_N)) shift ? (void)layer_add(s, "Layer", (ek_image_t){0}) : doc_new(s);
    return;
  }
  if (ek_key_pressed(e, EK_KEY_ENTER) && s->preview != P_NONE) preview_apply(s, s->preview);
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) preview_cancel(s);
  if (s->dragging) return;
  for (u32 i = 0; i < T_COUNT; i++) {
    if (i == T_FILL || i == T_GRADIENT) continue;
    if (ek_key_pressed(e, tool_keys[i])) s->tool = (tool_kind_t)i;
  }
  if (ek_key_pressed(e, EK_KEY_G)) s->tool = shift ? T_GRADIENT : T_FILL;
  if (ek_key_pressed(e, EK_KEY_X)) {
    ek_color_t c = s->color;
    s->color = s->color2, s->color2 = c;
  }
  if (ek_key_pressed(e, EK_KEY_D)) s->color = EK_BLACK, s->color2 = EK_WHITE;
  if (ek_key_repeated(e, EK_KEY_LEFT_BRACKET)) s->size = EK_MAX(s->size / 1.25f, 1.0f);
  if (ek_key_repeated(e, EK_KEY_RIGHT_BRACKET)) s->size = EK_MIN(s->size * 1.25f, 200.0f);
  if (ek_key_pressed(e, EK_KEY_DELETE) || ek_key_pressed(e, EK_KEY_BACKSPACE)) layer_clear(s);
  if (ek_key_pressed(e, EK_KEY_F)) s->fit = true;
}

static void menus(ek_t *e, editor_t *s, ek_ui_t *ui) {
  EK_UI_MENU_BAR(ui) {
    if (ek_ui_menu_begin(ui, sp_str_lit("File"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("New"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_FILE, .shortcut = "Ctrl+N" })) doc_new(s);
      if (ek_ui_menu_item(ui, sp_str_lit("The example"), NULL)) doc_example(e, s);
      if (ek_ui_menu_item(ui, sp_str_lit("Open..."), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_FOLDER, .shortcut = "Ctrl+O" })) ek_ui_file_dialog_open(ui, sp_str_lit("Open a picture"), &s->open_dialog);
      ek_ui_separator(ui);
      if (ek_ui_menu_item(ui, sp_str_lit("Export"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_DOWNLOAD, .shortcut = "Ctrl+S" })) export_image(e, s, NULL);
      if (ek_ui_menu_item(ui, sp_str_lit("Save as..."), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Shift+S" })) save_as(s, ui);
      if (ek_ui_menu_item(ui, sp_str_lit("The layers as a GIF"), NULL)) export_gif(e, s);
      if (ek_ui_menu_item(ui, sp_str_lit("The layers as a sprite sheet"), NULL)) export_sheet(e, s);
      if (ek_ui_menu_item(ui, sp_str_lit("Capture the window as a layer"), NULL)) s->capture = ek_texture_read(e, (ek_texture_t){0});
      ek_ui_separator(ui);
      if (ek_ui_menu_item(ui, sp_str_lit("Quit"), NULL)) ek_quit(e);
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Edit"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("Undo"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Z", .disabled = !s->undo_at && s->preview == P_NONE })) undo(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Redo"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Y", .disabled = s->undo_at == s->undo_count })) redo(s);
      ek_ui_separator(ui);
      if (ek_ui_menu_item(ui, sp_str_lit("Fill with the colour"), NULL)) layer_fill(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Clear"), &(ek_ui_menu_item_t){ .shortcut = "Delete" })) layer_clear(s);
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Image"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("Adjustments..."), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_SUN })) ek_ui_window_show(ui, sp_str_lit("Adjust"));
      if (ek_ui_menu_item(ui, sp_str_lit("Size..."), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_GRID })) ek_ui_window_show(ui, sp_str_lit("Image"));
      ek_ui_separator(ui);
      if (ek_ui_menu_item(ui, sp_str_lit("Crop to the selection"), &(ek_ui_menu_item_t){ .disabled = !s->selected })) doc_reshape(s, 0, 0, fn_crop, "cropped to the selection");
      if (ek_ui_menu_item(ui, sp_str_lit("Trim"), &(ek_ui_menu_item_t){ .disabled = s->selected })) doc_reshape(s, 0, 0, fn_crop, "trimmed");
      if (ek_ui_menu_item(ui, sp_str_lit("Turn left"), NULL)) doc_reshape(s, 0, 0, fn_turn_left, "turned");
      if (ek_ui_menu_item(ui, sp_str_lit("Turn right"), NULL)) doc_reshape(s, 0, 0, fn_turn_right, "turned");
      if (ek_ui_menu_item(ui, sp_str_lit("Flip across"), NULL)) image_flip(s, true);
      if (ek_ui_menu_item(ui, sp_str_lit("Flip up"), NULL)) image_flip(s, false);
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Layer"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("New layer"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_PLUS, .shortcut = "Ctrl+Shift+N" })) layer_add(s, "Layer", (ek_image_t){0});
      if (ek_ui_menu_item(ui, sp_str_lit("Duplicate"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_COPY, .shortcut = "Ctrl+J" })) layer_duplicate(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Merge down"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+E", .disabled = !s->current })) layer_merge_down(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Delete"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_TRASH, .disabled = s->layer_count < 2u })) layer_delete(s);
      ek_ui_separator(ui);
      if (ek_ui_menu_item(ui, sp_str_lit("Remove transparency"), NULL)) layer_opaque(s);
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Select"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("All"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+A" })) select_all(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Deselect"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+D", .disabled = !s->selected })) select_none(s);
      if (ek_ui_menu_item(ui, sp_str_lit("Invert"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Shift+I" })) select_invert(s);
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("Filter"))) {
      c8 again[48];
      if (ek_ui_menu_item(ui, FMT(again, "{} again", sp_fmt_cstr(filter_names[s->filter])), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+F" })) filter_again(s);
      ek_ui_separator(ui);
      for (u32 i = 0; i < F_COUNT; i++) {
        c8 label[48];
        if (!ek_ui_menu_item(ui, FMT(label, "{}...", sp_fmt_cstr(filter_names[i])), NULL)) continue;
        s->filter = (filter_kind_t)i;
        ek_ui_window_show(ui, sp_str_lit("Filters"));
        preview_run(s, P_FILTER);
      }
      ek_ui_menu_end(ui);
    }
    if (ek_ui_menu_begin(ui, sp_str_lit("View"))) {
      if (ek_ui_menu_item(ui, sp_str_lit("Zoom in"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+=" })) zoom_at(s, (ek_vec2_t){ s->view.x * 0.5f, s->view.y * 0.5f }, 1.25f);
      if (ek_ui_menu_item(ui, sp_str_lit("Zoom out"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+-" })) zoom_at(s, (ek_vec2_t){ s->view.x * 0.5f, s->view.y * 0.5f }, 0.8f);
      if (ek_ui_menu_item(ui, sp_str_lit("Fit"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+0" })) s->fit = true;
      if (ek_ui_menu_item(ui, sp_str_lit("Actual size"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+1" })) zoom_actual(s);
      ek_ui_separator(ui);
      bool was = s->show_diff;
      ek_ui_menu_item(ui, sp_str_lit("The difference with the opened picture"), &(ek_ui_menu_item_t){ .checked = &s->show_diff });
      if (was != s->show_diff) diff_toggle(s);
      ek_ui_menu_end(ui);
    }
  }
}

void ek_game_frame(ek_t *e, void *state) {
  editor_t *s = state;
  if (!s) return;
  // Outside drawing: a new document's textures; the mipmapped one written whole (it waits for the GPU) once an
  // edit has settled.
  if (s->textures_stale) doc_textures(e, s);
  if (s->mips_stale && !s->dragging && s->preview == P_NONE && s->zoom < 0.99f) {
    ek_texture_update(e, s->texture_mips, s->comp.rgba);
    s->mips_stale = false;
  }
  // Dropped files open.
  for (u32 i = 0; i < ek_dropped_count(e); i++) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes;
    if (ek_dropped_read(e, i, t.arena, &bytes)) doc_open(s, bytes, ek_dropped_path(e, i));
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
  ek_ui_set_theme(ui, &s->theme);
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  ek_clear(e, th->background_alt);
  shortcuts(e, s, ui);
  // The changed parts go up with this frame, without waiting (kept for the next one when the frame is full).
  if (!s->textures_stale) {
    if (s->dirty.width && ek_texture_update_rect(e, s->texture, s->comp, s->dirty)) s->dirty = (ek_image_rect_t){0};
    if (s->edges_stale) edges_find(s), s->ants_repaint = true;
    u32 phase = (u32)(ek_time(e) * 12.0) % 8u;
    if ((s->edge_count || s->ants_rect.width) && (phase != s->ants_phase || s->ants_repaint)) {
      ants_paint(s, phase);
      s->ants_repaint = false;
    }
    if (s->ants_dirty.width && ek_texture_update_rect(e, s->ants_texture, s->ants, s->ants_dirty)) s->ants_dirty = (ek_image_rect_t){0};
    thumbs_update(e, s);
  }
  EK_UI_BOX(ui, "app", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
    menus(e, s, ui);
    ek_ui_dockspace(ui, sp_str_lit("main"), NULL);
    EK_UI_BOX(ui, "status", .width = EK_UI_GROW(), .height = EK_UI_FIXED(24), .padding = EK_UI_PAD_XY(10, 0), .align_y = EK_UI_ALIGN_CENTER,
              .background = th->background_alt, .gap = 16) {
      const ek_ui_text_style_t small_one = { .color = th->text_weak, .size = 12 };
      // One line, cut where the numbers begin.
      ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(s->status), &small_one, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .clip = true, .flags = EK_UI_NO_WRAP });
      c8 where[64], size[40], zoom[40];
      s32 x = (s32)ek_floorf(s->at.x), y = (s32)ek_floorf(s->at.y);
      if (s->hovering && x >= 0 && y >= 0 && x < (s32)s->width && y < (s32)s->height) {
        ek_color_t c = ek_image_at(s->comp, x, y);
        ek_ui_text_box(ui, (sp_str_t){0}, FMT(where, "{}, {}   rgb {} {} {}  a {}", sp_fmt_int(x), sp_fmt_int(y), sp_fmt_uint(c.r), sp_fmt_uint(c.g),
                                              sp_fmt_uint(c.b), sp_fmt_uint(c.a)), &small_one, NULL);
        ek_ui_box_begin(ui, sp_str_lit("##under"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .radius = 2,
                                                                         .background = (ek_color_t){ c.r, c.g, c.b, 255 }, .border = th->border, .border_width = 1 });
        ek_ui_box_end(ui);
      }
      ek_ui_text_box(ui, (sp_str_t){0}, FMT(size, "{} x {}", sp_fmt_uint(s->width), sp_fmt_uint(s->height)), &small_one, NULL);
      ek_ui_text_box(ui, (sp_str_t){0}, FMT(zoom, "{}  {}%", sp_fmt_cstr(tool_names[s->tool]), sp_fmt_uint((u32)(s->zoom * 100.0f + 0.5f))), &small_one, NULL);
    }
  }
  if (ek_ui_dockspace_empty(ui, sp_str_lit("main"))) {
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Canvas"), (sp_str_t){0}, EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Tools"), sp_str_lit("Canvas"), EK_UI_DOCK_LEFT, 0.2f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Layers"), sp_str_lit("Canvas"), EK_UI_DOCK_RIGHT, 0.26f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("History"), sp_str_lit("Layers"), EK_UI_DOCK_BOTTOM, 0.38f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Filters"), sp_str_lit("Tools"), EK_UI_DOCK_BOTTOM, 0.55f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Adjust"), sp_str_lit("Filters"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Image"), sp_str_lit("History"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Export"), sp_str_lit("History"), EK_UI_DOCK_CENTER, 0);
  }
  EK_UI_WINDOW(ui, "Canvas", .icon = EK_UI_ICON_IMAGE, .no_scroll = true) {
    bool hand = s->panning || s->tool == T_HAND || (ek_key_down(e, EK_KEY_SPACE) && !ek_ui_wants_keyboard(ui));
    ek_cursor_t cursor = hand || s->tool == T_MOVE ? EK_CURSOR_RESIZE_ALL : s->tool == T_TEXT ? EK_CURSOR_TEXT : EK_CURSOR_CROSSHAIR;
    ek_ui_box_t *canvas = ek_ui_box_begin(ui, sp_str_lit("canvas"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW(), .clip = true,
      .flags = EK_UI_CLICKABLE, .draw = draw_canvas, .user = s, .cursor = cursor });
    ek_ui_signal_t sig = ek_ui_signal(ui, canvas);
    ek_ui_box_state_t st = ek_ui_box_state(canvas);
    s->view = (ek_vec2_t){ st.rect.width, st.rect.height };
    if (s->fit && st.rect.width > 1.0f) { // fit, in the middle
      s->zoom = EK_MIN(EK_MIN((st.rect.width - 80.0f) / (f32)s->width, (st.rect.height - 80.0f) / (f32)s->height), 4.0f);
      s->zoom = EK_MAX(s->zoom, 0.05f);
      s->pan = (ek_vec2_t){ (st.rect.width - (f32)s->width * s->zoom) * 0.5f, (st.rect.height - (f32)s->height * s->zoom) * 0.5f };
    }
    ek_texture_set_filter(e, s->texture, s->zoom >= 2.0f ? EK_FILTER_NEAREST : EK_FILTER_LINEAR);
    canvas_input(e, s, sig);
    ek_ui_box_end(ui);
  }
  EK_UI_WINDOW(ui, "Tools", .icon = EK_UI_ICON_EDIT) panel_tools(s, ui);
  EK_UI_WINDOW(ui, "Layers", .icon = EK_UI_ICON_COPY) panel_layers(s, ui);
  EK_UI_WINDOW(ui, "Filters", .icon = EK_UI_ICON_FILTER) panel_filters(s, ui);
  EK_UI_WINDOW(ui, "Adjust", .icon = EK_UI_ICON_SUN) panel_adjust(s, ui);
  EK_UI_WINDOW(ui, "Image", .icon = EK_UI_ICON_GRID) panel_image(s, ui);
  EK_UI_WINDOW(ui, "History", .icon = EK_UI_ICON_CLOCK) panel_history(s, ui);
  EK_UI_WINDOW(ui, "Export", .icon = EK_UI_ICON_DOWNLOAD) panel_export(e, s, ui);
  // Text: typed in a popup, drawn where the canvas was clicked.
  if (ek_ui_popup_begin(ui, sp_str_lit("Text"))) {
    ek_ui_text_field(ui, sp_str_lit("##text"), s->text, sizeof(s->text));
    if (ek_ui_button_accent(ui, sp_str_lit("Draw it")).clicked && s->layer_count) {
      undo_push(s, "Text");
      ek_temp_t t = ek_scratch_begin(NULL);
      ek_image_draw_text(e, t.arena, cur(s)->image, sp_cstr_as_str(s->text), s->text_at,
                         &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = s->text_size, .color = ek_color_fade(s->color, s->opacity) },
                         &(ek_image_paint_t){ .blend = s->blend, .mask = sel_mask(s) });
      ek_temp_end(t);
      comp_update(s, whole(s));
      ek_ui_popup_close(ui);
    }
    ek_ui_popup_end(ui);
  }
  if (ek_ui_file_dialog(e, ui, sp_str_lit("Open a picture"), &s->open_dialog)) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes;
    if (ek_fs_read(e, t.arena, s->open_dialog.path, &bytes) == EK_OK) doc_open(s, bytes, sp_cstr_as_str(s->open_dialog.path));
    else SAY(s, "can't read {}", sp_fmt_cstr(s->open_dialog.path));
    ek_temp_end(t);
  }
  if (ek_ui_file_dialog(e, ui, sp_str_lit("Save the picture"), &s->save_dialog)) {
    // The format from the name's extension.
    sp_str_t path = sp_cstr_as_str(s->save_dialog.path);
    for (u32 f = 0; f < EK_IMAGE_FORMATS; f++) {
      if (sp_str_ends_with(path, sp_cstr_as_str(extensions[f]))) s->format = f;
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
