// ek.h's text: fonts, ek_draw_text and friends. Wires the text service
// (ek/text/: shaping, layout, the glyph atlas) to the renderer (page
// textures, coverage sprites). A unity fragment after ek_api.c (struct ek).
//
// A frame: ek_draw_begin makes sure every atlas page in use has its texture
// (the coverage atlas keeps a spare; the field atlases get their first when
// something asks for them), and tells each atlas how many it may fill. Draws (any
// lane) shape, lay out and look glyphs up (rasterizing misses). Before the
// renderer records, lane 0 uploads what the atlas changed, inside the frame.

static const c8 *const ek_font_builtin_paths[EK_FONT_BUILTIN_COUNT] = {
  "data/fonts/NotoSans-Regular.ttf",
  "data/fonts/NotoSans-Bold.ttf",
  "data/fonts/NotoSansMono-Regular.ttf",
  NULL, // the pixel font is in code (base/ek_pixel_font.h)
};

// EK_FONT_PIXEL's handle: never a live text-service handle (generation 0xFFF, index max).
#define EK_FONT_PIXEL_HANDLE 0xFFFFFFFFu
#define EK_PIXEL_FONT_COLS 16u
_Static_assert(EK_PIXEL_FONT_COUNT <= EK_PIXEL_FONT_COLS * 6u, "the pixel font texture holds 16 x 6 glyphs");

#define EK_TEXT_SLUG_BYTES EK_MB(16) // the Slug glyph store: ~850 bytes a Latin glyph

// Text-local pixels (x right, y down from the box's top left) to the target.
typedef struct {
  ek_vec2_t at;     // the box's top left, before rotation
  ek_vec2_t origin; // the pivot, in the box
  f32 c, s;         // the rotation
  bool turned;
} ek_text_xform_t;

static ek_vec2_t ek_text_xform(const ek_text_xform_t *x, f32 px, f32 py) {
  if (!x->turned) return (ek_vec2_t){ x->at.x + px, x->at.y + py };
  f32 dx = px - x->origin.x, dy = py - x->origin.y;
  return (ek_vec2_t){ x->at.x + x->origin.x + dx * x->c - dy * x->s, x->at.y + x->origin.y + dx * x->s + dy * x->c };
}

static ek_font_h ek_font_h_of(ek_t *e, ek_font_t font) {
  if (!font.v) font = e->builtin_fonts[EK_FONT_SANS];
  return (ek_font_h){ font.v };
}

static ek_font_t ek_text_api_load(ek_t *e, const c8 *path) {
  if (!e->text) return (ek_font_t){0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t file = {0};
  ek_err_t err = ek_platform_read_data(e->platform, scratch.arena, sp_cstr_as_str(path), &file);
  ek_font_h font = {0};
  if (err) {
    EK_LOG(EK_LOG_ERROR, "text", "{}: can't read it (packaged data, next to the executable)", sp_fmt_cstr(path));
  } else {
    font = ek_text_font_load(e->text, file, sp_cstr_as_str(path));
  }
  ek_temp_end(scratch);
  return (ek_font_t){ font.v };
}

static void ek_text_api_init(ek_t *e) {
  e->text = ek_text_create(e->arena);
  for (u32 k = 0; k < 3u; k++) e->atlases[k].atlas = ek_glyph_atlas_create(e->arena, e->text, (ek_atlas_kind_t)k);
  if (ek_render_global_create(e->render, EK_TEXT_SLUG_BYTES)) {
    e->slug = ek_slug_store_create(e->arena, e->text, EK_TEXT_SLUG_BYTES);
  } else {
    EK_LOG(EK_LOG_WARN, "text", "no GPU buffer for Slug glyphs: all text goes through the atlas");
  }
  // All of them now: each takes under a millisecond (Noto Sans, 2026-11-22),
  // and draws on any lane can then ask for any of them.
  for (u32 i = 0; i < EK_FONT_BUILTIN_COUNT; i++) {
    if (ek_font_builtin_paths[i]) e->builtin_fonts[i] = ek_text_api_load(e, ek_font_builtin_paths[i]);
  }
  e->builtin_fonts[EK_FONT_PIXEL] = (ek_font_t){ EK_FONT_PIXEL_HANDLE };
  // The pixel font's glyphs: 16 cells across, 6 down, coverage 0 or 255.
  u32 w = EK_PIXEL_FONT_COLS * EK_PIXEL_FONT_CELL_W, h = 6u * EK_PIXEL_FONT_CELL_H;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u8 *px = EK_PUSH_ARRAY(scratch.arena, u8, (u64)w * h);
  for (u32 g = 0; g < EK_PIXEL_FONT_COUNT; g++) {
    u32 cx = (g % EK_PIXEL_FONT_COLS) * EK_PIXEL_FONT_CELL_W, cy = (g / EK_PIXEL_FONT_COLS) * EK_PIXEL_FONT_CELL_H;
    for (u32 row = 0; row < 8u; row++) {
      for (u32 col = 0; col < 5u; col++) {
        if (ek_pixel_font_rows[g][row] & (0x10u >> col)) px[(u64)(cy + row) * w + cx + col] = 255;
      }
    }
  }
  e->pixel_font = ek_render_texture_create_raw(e->render, w, h, EK_GPU_FORMAT_R8_UNORM);
  if (e->pixel_font.v) {
    ek_gpu_texture_write(e->gpu, e->pixel_font, 0, 0, w, h, px);
    ek_render_texture_sampling_part(e->render, e->pixel_font, (s32)EK_GPU_FILTER_NEAREST, -1);
  }
  ek_temp_end(scratch);
}

// The pixel font: whole-pixel scale (size / 8, at least 1), monospace, lines of 9 rows (the 8-row cell's last for
// descenders); no shaping. Lines break at newlines and, with a wrap width, at the last space that fits (a word longer
// than the line stays whole, as shaped text does); each line is aligned within the wrap width (or the widest line).
// Measuring and drawing walk the same lines. Returns the box's size.
typedef struct {
  u32 start, end, cells; // the bytes to draw and how many characters they are
} ek_text_pixel_line_t;

static u32 ek_text_pixel_next(sp_str_t t, u32 i) { // the byte after the character at i
  i++;
  while (i < t.len && ((u8)t.data[i] & 0xC0u) == 0x80u) i++;
  return i;
}

// The line from *at; *at moves past it and the space or newline it broke at (past the end: there are no more).
// max: characters a line holds (0: no limit).
static bool ek_text_pixel_line(sp_str_t t, u32 *at, u32 max, ek_text_pixel_line_t *out) {
  u32 i = *at;
  if (i > t.len) return false;
  u32 start = i, cells = 0, space = UINT32_MAX, space_cells = 0;
  while (i < t.len) {
    u8 c = (u8)t.data[i];
    if (c == '\n') {
      *out = (ek_text_pixel_line_t){ start, i, cells };
      *at = i + 1u;
      return true;
    }
    if (max && cells >= max && c == ' ') { // full: break at this space
      *out = (ek_text_pixel_line_t){ start, i, cells };
      *at = i + 1u;
      return true;
    }
    if (max && cells >= max && space != UINT32_MAX) { // full: back to the last space
      *out = (ek_text_pixel_line_t){ start, space, space_cells };
      *at = space + 1u;
      return true;
    }
    if (c == ' ') space = i, space_cells = cells;
    cells++;
    i = ek_text_pixel_next(t, i);
  }
  *out = (ek_text_pixel_line_t){ start, t.len, cells };
  *at = t.len + 1u;
  return true;
}

// Pixel-font text's metrics for the UI's text fields (ek_ui_engine.c), which the shaper can't give: it doesn't know
// EK_FONT_PIXEL. The same lines as drawing (default spacing, left-aligned, as fields are): where the caret before
// byte index sits, the byte nearest a point, and the line height.
typedef struct {
  f32 advance, line;
  u32 max; // characters a line holds (0: no limit)
} ek_text_pixel_grid_t;

static ek_text_pixel_grid_t ek_text_pixel_grid(f32 size, f32 wrap) {
  if (size <= 0.0f) size = 16.0f;
  f32 scale = EK_MAX(ek_floorf(size / (f32)EK_PIXEL_FONT_CELL_H + 0.5f), 1.0f);
  ek_text_pixel_grid_t g = { (f32)EK_PIXEL_FONT_CELL_W * scale, (f32)(EK_PIXEL_FONT_CELL_H + 1u) * scale, 0u };
  g.max = wrap > 0.0f ? (u32)EK_MAX(ek_floorf((wrap + 0.01f) / g.advance), 1.0f) : 0u;
  return g;
}

static ek_vec2_t ek_text_pixel_caret(sp_str_t text, f32 size, f32 wrap, u32 index) {
  ek_text_pixel_grid_t g = ek_text_pixel_grid(size, wrap);
  index = EK_MIN(index, (u32)text.len);
  ek_text_pixel_line_t ln;
  u32 at = 0, li = 0;
  while (ek_text_pixel_line(text, &at, g.max, &ln)) {
    if (index >= ln.start && index <= ln.end) {
      u32 cells = 0;
      for (u32 i = ln.start; i < index; i = ek_text_pixel_next(text, i)) cells++;
      return (ek_vec2_t){ (f32)cells * g.advance, (f32)li * g.line };
    }
    li++;
  }
  return (ek_vec2_t){ 0.0f, (f32)li * g.line };
}

static u32 ek_text_pixel_hit(sp_str_t text, f32 size, f32 wrap, ek_vec2_t p) {
  ek_text_pixel_grid_t g = ek_text_pixel_grid(size, wrap);
  s32 want = (s32)ek_floorf(p.y / g.line);
  ek_text_pixel_line_t ln, last = {0};
  u32 at = 0;
  s32 li = 0;
  bool found = false;
  while (ek_text_pixel_line(text, &at, g.max, &ln)) {
    last = ln;
    found = true;
    if (li++ >= want) break; // the line under the point (the first above the text, the last below it)
  }
  if (!found) return 0;
  f32 col = ek_floorf(p.x / g.advance + 0.5f);
  u32 n = col <= 0.0f ? 0u : (u32)EK_MIN(col, (f32)last.cells);
  u32 i = last.start;
  for (u32 k = 0; k < n && i < last.end; k++) i = ek_text_pixel_next(text, i);
  return EK_MIN(i, last.end);
}

static ek_vec2_t ek_text_pixel(ek_t *e, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style, bool draw) {
  f32 size = style && style->size > 0.0f ? style->size : 16.0f;
  f32 scale = EK_MAX(ek_floorf(size / (f32)EK_PIXEL_FONT_CELL_H + 0.5f), 1.0f);
  f32 advance = (f32)EK_PIXEL_FONT_CELL_W * scale + (style ? style->letter_spacing : 0.0f);
  f32 line = (f32)(EK_PIXEL_FONT_CELL_H + 1u) * scale * (style && style->line_spacing > 0.0f ? style->line_spacing : 1.0f);
  f32 wrap = style ? style->wrap : 0.0f;
  u32 max = wrap > 0.0f && advance > 0.0f ? (u32)EK_MAX(ek_floorf((wrap + 0.01f) / advance), 1.0f) : 0u;
  // The lines' widths first (alignment needs the widest).
  f32 widest = 0.0f;
  u32 lines = 0, at = 0;
  ek_text_pixel_line_t ln;
  while (ek_text_pixel_line(text, &at, max, &ln)) {
    widest = EK_MAX(widest, (f32)ln.cells * advance);
    lines++;
  }
  ek_vec2_t box = { widest, (f32)(EK_MAX(lines, 1u) - 1u) * line + (f32)EK_PIXEL_FONT_CELL_H * scale };
  if (!draw || !e->pixel_font.v) return box;
  ek_color_t color = style && (style->color.r | style->color.g | style->color.b | style->color.a) ? style->color : EK_WHITE;
  f32 rad = style ? style->rotation * (EK_PI / 180.0f) : 0.0f;
  ek_text_xform_t xf = { .at = position, .turned = rad != 0.0f };
  if (xf.turned) {
    xf.origin = style->origin;
    xf.c = ek_cosf(rad);
    xf.s = ek_sinf(rad);
    xf.at = (ek_vec2_t){ position.x - xf.origin.x, position.y - xf.origin.y };
  } else {
    xf.at = (ek_vec2_t){ ek_floorf(position.x + 0.5f), ek_floorf(position.y + 0.5f) };
  }
  ek_align_t align = style ? style->align : EK_ALIGN_START;
  f32 room = wrap > 0.0f ? wrap : widest;
  const f32 tw = 1.0f / (f32)(EK_PIXEL_FONT_COLS * EK_PIXEL_FONT_CELL_W), th = 1.0f / (f32)(6u * EK_PIXEL_FONT_CELL_H);
  f32 y = 0.0f;
  at = 0;
  while (ek_text_pixel_line(text, &at, max, &ln)) {
    f32 lw = (f32)ln.cells * advance, x = 0.0f;
    if (align == EK_ALIGN_CENTER) x = ek_floorf((room - lw) * 0.5f);
    else if (align == EK_ALIGN_END || align == EK_ALIGN_RIGHT) x = ek_floorf(room - lw);
    for (u32 i = ln.start; i < ln.end; i = ek_text_pixel_next(text, i)) {
      u32 c = (u8)text.data[i];
      if (c >= 0x80u) { // one glyph per character: the ellipsis has one, others draw '?'
        bool ellipsis = i + 2u < text.len && c == 0xE2u && (u8)text.data[i + 1u] == 0x80u && (u8)text.data[i + 2u] == 0xA6u;
        c = ellipsis ? EK_PIXEL_FONT_ELLIPSIS : '?';
      }
      if (c < EK_PIXEL_FONT_FIRST || c >= EK_PIXEL_FONT_FIRST + EK_PIXEL_FONT_COUNT) c = '?';
      if (c != ' ') {
        u32 g = c - EK_PIXEL_FONT_FIRST;
        f32 u0 = (f32)((g % EK_PIXEL_FONT_COLS) * EK_PIXEL_FONT_CELL_W) * tw;
        f32 v0 = (f32)((g / EK_PIXEL_FONT_COLS) * EK_PIXEL_FONT_CELL_H) * th;
        f32 x1 = x + (f32)EK_PIXEL_FONT_CELL_W * scale, y1 = y + (f32)EK_PIXEL_FONT_CELL_H * scale;
        ek_vec2_t corners[4] = { ek_text_xform(&xf, x, y), ek_text_xform(&xf, x1, y), ek_text_xform(&xf, x1, y1),
                                 ek_text_xform(&xf, x, y1) };
        f32 uv[4] = { u0, v0, u0 + (f32)EK_PIXEL_FONT_CELL_W * tw, v0 + (f32)EK_PIXEL_FONT_CELL_H * th };
        ek_render_sprite_pro(e->render, e->pixel_font, corners, uv, color, EK_RENDER_KIND_COVERAGE, 0, 0);
      }
      x += advance;
    }
    y += line;
  }
  return box;
}

static void ek_text_api_shutdown(ek_t *e) {
  if (!e->text) return;
  for (u32 k = 0; k < 3u; k++) {
    for (u32 i = 0; i < e->atlases[k].page_count; i++) ek_render_texture_destroy(e->render, e->atlases[k].pages[i]);
  }
  ek_render_texture_destroy(e->render, e->pixel_font);
  ek_text_destroy(e->text);
  e->text = NULL;
}

static void ek_text_api_frame_begin(ek_t *e) {
  if (!e->render) return;
  for (u32 k = 0; k < 3u; k++) {
    ek_text_atlas_t *ta = &e->atlases[k];
    if (!ta->atlas) continue;
    u32 used = ek_glyph_atlas_pages_used(ta->atlas);
    u32 want = EK_MIN(used + (k == EK_ATLAS_COVERAGE || used ? 1u : 0u), EK_ATLAS_MAX_PAGES);
    ek_gpu_format_t format = k == EK_ATLAS_MTSDF ? EK_GPU_FORMAT_RGBA8_UNORM : EK_GPU_FORMAT_R8_UNORM;
    while (ta->page_count < want) {
      ek_gpu_texture_h t = ek_render_texture_create_raw(e->render, EK_ATLAS_PAGE_SIZE, EK_ATLAS_PAGE_SIZE, format);
      if (!t.v) break;
      ta->pages[ta->page_count++] = t;
    }
    // A field atlas with no texture yet may still open its first page: that
    // frame its glyphs draw through Slug, the next through the new texture.
    ek_glyph_atlas_frame(ta->atlas, e->frame_index, EK_MAX(ta->page_count, 1u));
  }
}

// Lane 0, after the game's frame, before the renderer records.
static void ek_text_api_upload(ek_t *e) {
  if (!e->render) return;
  for (u32 k = 0; k < 3u; k++) {
    ek_text_atlas_t *ta = &e->atlases[k];
    if (!ta->atlas) continue;
    u32 bytes = ek_glyph_atlas_texel_bytes(ta->atlas);
    for (u32 p = 0; p < ek_glyph_atlas_pages_used(ta->atlas) && p < ta->page_count; p++) {
      ek_rect_t r;
      const u8 *pixels;
      if (!ek_glyph_atlas_take_dirty(ta->atlas, p, &r, &pixels)) continue;
      u32 x = (u32)r.x, y = (u32)r.y, w = (u32)r.width, h = (u32)r.height;
      if (!ek_render_texture_upload(e->render, ta->pages[p], x, y, w, h,
                                    pixels + ((u64)y * EK_ATLAS_PAGE_SIZE + x) * bytes, (u64)EK_ATLAS_PAGE_SIZE * bytes,
                                    bytes)) {
        ek_glyph_atlas_mark_dirty(ta->atlas, p, r); // no frame memory this time: next frame
      }
    }
  }
  u32 first, count;
  const u32 *words;
  if (e->slug && ek_slug_take_dirty(e->slug, &first, &count, &words)) {
    if (!ek_render_global_upload(e->render, (u64)first * 4u, words + first, (u64)count * 4u)) {
      ek_slug_mark_dirty(e->slug, first, count);
    }
  }
}

ek_font_t ek_font_load(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  return ek_text_api_load(e, path);
}

ek_font_t ek_font_builtin(ek_t *e, ek_font_builtin_t which) {
  return (u32)which < EK_FONT_BUILTIN_COUNT ? e->builtin_fonts[which] : (ek_font_t){0};
}

bool ek_font_add_fallback(ek_t *e, ek_font_t font, ek_font_t fallback) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  return e->text && ek_text_font_add_fallback(e->text, ek_font_h_of(e, font), ek_font_h_of(e, fallback));
}

void ek_font_unload(ek_t *e, ek_font_t font) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  for (u32 i = 0; i < EK_FONT_BUILTIN_COUNT; i++) {
    if (e->builtin_fonts[i].v == font.v) return; // the engine's
  }
  if (font.v == EK_FONT_PIXEL_HANDLE) return;
  if (e->text) ek_text_font_unload(e->text, (ek_font_h){ font.v });
}

typedef struct {
  ek_font_h font;
  f32 size;
  ek_color_t color;
  ek_layout_desc_t layout;
  ek_text_method_t method;
  bool effects;        // any field effect asked for
  u32 extra;           // the fill pass's packed effects (ek_render_field_effects)
  ek_color_t outline_color;
  u32 contrast;        // ek_text_contrast of the colour
  sp_str_t features;
} ek_text_resolved_t;

#define EK_TEXT_CONTRAST 1.1f // black text's

// How much a glyph's coverage grows, in hundredths (sprite.slang:
// text_contrast), from how dark its colour is. Fitted to the ink of Chromium's
// rendering of the same lines on light pages (12 to 32 px, greys and colours),
// which is linear in it. What is under the text isn't known: from dark greys
// to middle ones, as likely over a dark page, it fades out.
static u32 ek_text_contrast(ek_color_t c, f32 amount) {
  if (amount <= 0.0f) return 0;
  f32 r = (f32)c.r / 255.0f, g = (f32)c.g / 255.0f, b = (f32)c.b / 255.0f;
  f32 light = ek_sqrtf(0.2126f * r * r + 0.7152f * g * g + 0.0722f * b * b); // about as bright as it looks
  f32 k = EK_TEXT_CONTRAST * amount * (1.0f - light) * EK_CLAMP((0.6f - light) / 0.3f, 0.0f, 1.0f);
  return (u32)(EK_MIN(k, 2.55f) * 100.0f + 0.5f);
}

static bool ek_text_resolve(ek_t *e, const ek_text_style_t *style, ek_text_resolved_t *out) {
  const ek_text_style_t zero = {0};
  if (!style) style = &zero;
  if (!e->text) return false;
  out->font = ek_font_h_of(e, style->font);
  if (!ek_text_font_alive(e->text, out->font)) return false;
  out->size = style->size > 0.0f ? style->size : 16.0f;
  ek_color_t c = style->color;
  out->color = (c.r | c.g | c.b | c.a) ? c : EK_WHITE;
  ek_font_info_t info = ek_text_font_info(e->text, out->font);
  f32 spacing = style->line_spacing > 0.0f ? style->line_spacing : 1.0f;
  out->layout = (ek_layout_desc_t){
    .wrap = style->wrap > 0.0f ? style->wrap / out->size : 0.0f,
    .line_height = (info.ascent - info.descent + info.line_gap) * spacing,
    .spacing = style->letter_spacing / out->size,
    .align = (ek_text_align_t)style->align, // the same order
  };
  out->method = style->method;
  // Effects are in target pixels at the text's size; fields measure field pixels.
  f32 to_field = EK_FIELD_SIZE / out->size;
  f32 reach = EK_FIELD_RANGE * 0.5f; // a field knows distances up to this far from the outline
  out->effects = style->weight != 0.0f || style->outline > 0.0f || style->softness > 0.0f ||
                 (style->shadow_color.a && style->shadow_softness > 0.0f);
  out->extra = ek_render_field_effects(EK_MIN(style->outline * to_field, reach), EK_CLAMP(style->weight * to_field, -reach, reach),
                                       style->softness);
  out->outline_color = style->outline_color;
  out->contrast = ek_text_contrast(out->color, style->contrast != 0.0f ? style->contrast : 1.0f);
  out->features = style->features ? sp_cstr_as_str(style->features) : (sp_str_t){0};
  return true;
}

_Static_assert((int)EK_ALIGN_RIGHT == (int)EK_TEXT_ALIGN_RIGHT && (int)EK_ALIGN_CENTER == (int)EK_TEXT_ALIGN_CENTER,
               "ek_align_t and ek_text_align_t share their order");

#define EK_TEXT_ATLAS_MAX_PX 48.0f // AUTO: the atlas up to this size (target pixels), Slug above

// To whole numbers, down; what can't be on a target (huge, not a number) is kept in range.
static s32 ek_text_floor(f32 x) {
  x = EK_CLAMP(x, -1e9f, 1e9f);
  s32 i = (s32)x;
  return i - (x < (f32)i);
}

// One glyph through the atlas; false when the atlas can't take it.
static bool ek_text_glyph_atlas(ek_t *e, const ek_text_resolved_t *st, const ek_text_xform_t *xf, ek_font_h font,
                                u32 glyph, f32 gx, f32 gy) {
  // Pens snap to quarter pixels across (the atlas keeps four offsets) and
  // whole pixels down.
  s32 q = ek_text_floor(gx * (f32)EK_ATLAS_SUBPIXELS + 0.5f);
  u32 sub = (u32)q & (EK_ATLAS_SUBPIXELS - 1u);
  f32 ix = (f32)((q - (s32)sub) / (s32)EK_ATLAS_SUBPIXELS);
  f32 iy = (f32)ek_text_floor(gy + 0.5f);
  ek_atlas_glyph_t ag;
  ek_text_atlas_t *ta = &e->atlases[EK_ATLAS_COVERAGE];
  ek_atlas_result_t res = ek_glyph_atlas_get(ta->atlas, font, glyph, ek_glyph_atlas_size(st->size), sub, &ag);
  if (res == EK_ATLAS_BLANK || res == EK_ATLAS_BAD) return true;
  if (res != EK_ATLAS_OK || ag.page >= ta->page_count) return false;
  f32 x0 = ix + (f32)ag.left, y0 = iy + (f32)ag.top;
  f32 x1 = x0 + (f32)ag.width, y1 = y0 + (f32)ag.height;
  ek_vec2_t corners[4] = { ek_text_xform(xf, x0, y0), ek_text_xform(xf, x1, y0), ek_text_xform(xf, x1, y1),
                           ek_text_xform(xf, x0, y1) };
  const f32 texel = 1.0f / (f32)EK_ATLAS_PAGE_SIZE;
  f32 uv[4] = { (f32)ag.x * texel, (f32)ag.y * texel, (f32)(ag.x + ag.width) * texel, (f32)(ag.y + ag.height) * texel };
  ek_render_sprite_pro(e->render, ta->pages[ag.page], corners, uv, st->color,
                       ek_render_kind_text(EK_RENDER_KIND_COVERAGE, st->contrast), 0, 0);
  return true;
}

// One glyph through a distance field (SDF or MTSDF): built once at
// EK_FIELD_SIZE, scaled to the text's size, unsnapped.
static bool ek_text_glyph_field(ek_t *e, const ek_text_resolved_t *st, const ek_text_xform_t *xf, ek_font_h font,
                                u32 glyph, f32 gx, f32 gy, ek_atlas_kind_t kind) {
  u32 oc;
  EK_MEM_COPY(&oc, &st->outline_color, 4);
  ek_text_atlas_t *ta = &e->atlases[kind];
  ek_atlas_glyph_t ag;
  ek_atlas_result_t res = ek_glyph_atlas_get(ta->atlas, font, glyph, EK_FIELD_SIZE, 0, &ag);
  if (res == EK_ATLAS_BLANK || res == EK_ATLAS_BAD) return true;
  if (res != EK_ATLAS_OK || ag.page >= ta->page_count) return false;
  f32 k = st->size / EK_FIELD_SIZE;
  f32 x0 = gx + (f32)ag.left * k, y0 = gy + (f32)ag.top * k;
  f32 x1 = x0 + (f32)ag.width * k, y1 = y0 + (f32)ag.height * k;
  ek_vec2_t corners[4] = { ek_text_xform(xf, x0, y0), ek_text_xform(xf, x1, y0), ek_text_xform(xf, x1, y1),
                           ek_text_xform(xf, x0, y1) };
  const f32 texel = 1.0f / (f32)EK_ATLAS_PAGE_SIZE;
  f32 uv[4] = { (f32)ag.x * texel, (f32)ag.y * texel, (f32)(ag.x + ag.width) * texel, (f32)(ag.y + ag.height) * texel };
  ek_render_kind_t rk = kind == EK_ATLAS_MTSDF ? EK_RENDER_KIND_MTSDF : EK_RENDER_KIND_SDF;
  ek_render_sprite_pro(e->render, ta->pages[ag.page], corners, uv, st->color,
                       ek_render_kind_text(rk, st->contrast), oc, st->extra);
  return true;
}

// One glyph through Slug: its em box, grown by a target pixel for the
// antialiasing ramp, with the box's ems as uv.
static bool ek_text_glyph_slug(ek_t *e, const ek_text_resolved_t *st, const ek_text_xform_t *xf, ek_font_h font,
                               u32 glyph, f32 gx, f32 gy, f32 view_scale) {
  ek_slug_glyph_t sg;
  ek_slug_result_t res = ek_slug_get(e->slug, font, glyph, &sg);
  if (res == EK_SLUG_BLANK || res == EK_SLUG_BAD) return true;
  if (res != EK_SLUG_OK) return false;
  f32 m = 1.0f / (st->size * view_scale);
  f32 ex0 = sg.bounds.x - m, ex1 = sg.bounds.x + sg.bounds.width + m;
  f32 ey0 = sg.bounds.y - m, ey1 = sg.bounds.y + sg.bounds.height + m;
  f32 x0 = gx + ex0 * st->size, x1 = gx + ex1 * st->size;
  f32 y0 = gy - ey1 * st->size, y1 = gy - ey0 * st->size; // y flips: ems go up
  ek_vec2_t corners[4] = { ek_text_xform(xf, x0, y0), ek_text_xform(xf, x1, y0), ek_text_xform(xf, x1, y1),
                           ek_text_xform(xf, x0, y1) };
  f32 uv[4] = { ex0, ey1, ex1, ey0 };
  ek_render_sprite_pro(e->render, (ek_gpu_texture_h){0}, corners, uv, st->color,
                       ek_render_kind_text(EK_RENDER_KIND_SLUG, st->contrast), sg.offset, 0);
  return true;
}

// One glyph by method, falling back when its atlas or store has no room.
static void ek_text_glyph(ek_t *e, const ek_text_resolved_t *ps, const ek_text_xform_t *xf, ek_font_h f, u32 glyph, f32 gx,
                          f32 gy, ek_text_method_t method, f32 view_scale) {
  bool drawn = method == EK_TEXT_ATLAS ? ek_text_glyph_atlas(e, ps, xf, f, glyph, gx, gy)
               : method == EK_TEXT_SLUG ? ek_text_glyph_slug(e, ps, xf, f, glyph, gx, gy, view_scale)
               : ek_text_glyph_field(e, ps, xf, f, glyph, gx, gy, method == EK_TEXT_SDF ? EK_ATLAS_SDF : EK_ATLAS_MTSDF);
  if (!drawn && method != EK_TEXT_SLUG && e->slug) { // no room in an atlas this frame
    ek_text_glyph_slug(e, ps, xf, f, glyph, gx, gy, view_scale);
  } else if (!drawn && method == EK_TEXT_SLUG) {     // the store is full
    ek_text_glyph_atlas(e, ps, xf, f, glyph, gx, gy);
  }
}

static void ek_text_draw(ek_t *e, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style) {
  EK_ASSERT(e->drawing);
  if (style && style->font.v == EK_FONT_PIXEL_HANDLE) {
    if (e->render) ek_text_pixel(e, text, position, style, true);
    return;
  }
  ek_text_resolved_t st;
  if (!e->render || !ek_text_resolve(e, style, &st)) return;
  ek_shaped_t shaped;
  if (!ek_text_shape_pro(e->text, st.font, text, EK_TEXT_DIR_AUTO, st.features, &shaped) || !shaped.glyph_count) return;
  ek_font_h chain[1 + EK_TEXT_MAX_FALLBACKS];
  ek_text_font_chain(e->text, st.font, chain);
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_layout_t lay;
  ek_text_layout(e->text, &shaped, &st.layout, temp.arena, &lay);

  f32 view_scale, view_rotation;
  ek_render_view_transform(e->render, &view_scale, &view_rotation);
  f32 rotation = style ? style->rotation : 0.0f;
  ek_text_xform_t xf = { .at = position, .origin = style ? style->origin : (ek_vec2_t){0}, .turned = rotation != 0.0f };
  if (xf.turned) {
    f32 rad = rotation * (EK_PI / 180.0f);
    xf.c = ek_cosf(rad);
    xf.s = ek_sinf(rad);
    xf.at = (ek_vec2_t){ position.x - xf.origin.x, position.y - xf.origin.y }; // position is where the origin lands
  }
  ek_text_method_t method = st.method;
  if (method == EK_TEXT_AUTO) {
    bool plain = !xf.turned && view_rotation == 0.0f && view_scale == 1.0f;
    method = st.effects ? EK_TEXT_MTSDF : plain && st.size <= EK_TEXT_ATLAS_MAX_PX ? EK_TEXT_ATLAS : EK_TEXT_SLUG;
  }
  if (!e->slug && method == EK_TEXT_SLUG) method = EK_TEXT_ATLAS;
  // Atlas glyphs snap in text space: unrotated, that is the target's pixels.
  f32 base_x = xf.turned ? 0.0f : position.x, base_y = xf.turned ? 0.0f : position.y;
  if (!xf.turned) xf.at = (ek_vec2_t){0};
  // Two passes: the shadow (when asked for), then the text over it.
  bool shadow = style && style->shadow_color.a;
  for (u32 pass = shadow ? 0u : 1u; pass < 2u; pass++) {
    ek_text_resolved_t ps = st;
    f32 ox = 0.0f, oy = 0.0f;
    if (pass == 0) {
      ps.color = style->shadow_color;
      ps.contrast = 0; // a shadow is as soft as it blends
      ps.outline_color = (ek_color_t){0};
      ps.extra = ek_render_field_effects(0.0f, 0.0f, style->shadow_softness) |
                 (st.extra & 0xFF00u); // the fill's weight, its outline folded in below
      if (style->outline > 0.0f) {
        f32 grow = EK_MIN(style->outline * EK_FIELD_SIZE / st.size, EK_FIELD_RANGE * 0.5f);
        f32 w = (f32)(s32)(s8)((st.extra >> 8) & 0xFFu) / 16.0f + grow;
        ps.extra = ek_render_field_effects(0.0f, EK_MIN(w, EK_FIELD_RANGE * 0.5f), style->shadow_softness);
      }
      ox = style->shadow.x;
      oy = style->shadow.y;
    }
    for (u32 i = 0; i < lay.glyph_count; i++) {
      const ek_placed_glyph_t *g = &lay.glyphs[i];
      f32 gx = base_x + ox + g->x * st.size, gy = base_y + oy + (lay.ascent + g->y) * st.size;
      ek_font_h f = chain[g->font];
      // Colour glyphs (emoji) are layers of glyphs, each in its own colour
      // (the text's alpha still fades them); field effects stay off them,
      // all but the weight, and the shadow takes each layer's shape.
      ek_glyph_layer_t layers[EK_TEXT_MAX_LAYERS];
      u32 nl = EK_MIN(ek_text_glyph_layers(e->text, f, g->glyph, layers, EK_TEXT_MAX_LAYERS), EK_TEXT_MAX_LAYERS);
      if (!nl) {
        ek_text_glyph(e, &ps, &xf, f, g->glyph, gx, gy, method, view_scale);
        continue;
      }
      for (u32 l = 0; l < nl; l++) {
        ek_text_resolved_t ls = ps;
        if (pass == 1) {
          if (!layers[l].foreground) {
            ls.color = layers[l].color;
            ls.color.a = (u8)((ls.color.a * ps.color.a + 127u) / 255u);
          }
          ls.extra &= 0xFF00u;
          ls.contrast = 0; // a picture's colours, not ink
        }
        ek_text_glyph(e, &ls, &xf, f, layers[l].glyph, gx, gy, method, view_scale);
      }
    }
  }
  ek_temp_end(temp);
}

void ek_draw_text(ek_t *e, const char *text, ek_vec2_t position, f32 size, ek_color_t color) {
  ek_text_draw(e, sp_cstr_as_str(text), position, &(ek_text_style_t){ .size = size, .color = color });
}

void ek_draw_textf(ek_t *e, ek_vec2_t position, f32 size, ek_color_t color, const char *fmt, ...) {
  c8 buf[4096];
  va_list args;
  va_start(args, fmt);
  sp_str_r s = sp_fmt_buf_v(buf, sizeof(buf), sp_cstr_as_str(fmt), args);
  va_end(args);
  if (s.err) return;
  ek_text_draw(e, s.value, position, &(ek_text_style_t){ .size = size, .color = color });
}

void ek_draw_text_pro(ek_t *e, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style) {
  ek_text_draw(e, text, position, style);
}

// Text's outlines into a shape, placed as ek_draw_text places them: glyph
// outlines are ems, y up, from their origin; the shape is pixels, y down.
bool ek_shape_add_text(ek_t *e, ek_shape_t *shape, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style) {
  if (style && style->font.v == EK_FONT_PIXEL_HANDLE) return false; // a bitmap font: no outlines
  ek_text_resolved_t st;
  if (!ek_text_resolve(e, style, &st)) return false;
  ek_shaped_t shaped;
  if (!ek_text_shape_pro(e->text, st.font, text, EK_TEXT_DIR_AUTO, st.features, &shaped)) return false;
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_layout_t lay;
  ek_text_layout(e->text, &shaped, &st.layout, temp.arena, &lay);
  ek_font_h chain[1 + EK_TEXT_MAX_FALLBACKS];
  ek_text_font_chain(e->text, st.font, chain);
  for (u32 i = 0; i < lay.glyph_count; i++) {
    const ek_placed_glyph_t *g = &lay.glyphs[i];
    f32 gx = position.x + g->x * st.size, gy = position.y + (lay.ascent + g->y) * st.size;
    ek_glyph_outline_t o;
    if (!ek_text_glyph_outline(e->text, chain[g->font], g->glyph, temp.arena, &o)) continue;
    for (u32 c = 0, at = 0; c < o.contour_count; c++) {
      u32 end = o.contour_ends[c];
      for (u32 k = at; k < end; k++) {
        ek_curve_t cv = o.curves[k];
        ek_vec2_t p0 = { gx + cv.p0.x * st.size, gy - cv.p0.y * st.size }, p1 = { gx + cv.p1.x * st.size, gy - cv.p1.y * st.size };
        ek_vec2_t p2 = { gx + cv.p2.x * st.size, gy - cv.p2.y * st.size };
        if (k == at) ek_shape_move(shape, p0);
        if (cv.line) ek_shape_line(shape, p2);
        else ek_shape_quad(shape, p1, p2);
      }
      if (end > at) ek_shape_close(shape);
      at = end;
    }
  }
  ek_temp_end(temp);
  return !shape->overflow;
}

ek_vec2_t ek_measure_text(ek_t *e, sp_str_t text, const ek_text_style_t *style) {
  if (style && style->font.v == EK_FONT_PIXEL_HANDLE) return ek_text_pixel(e, text, (ek_vec2_t){0}, style, false);
  ek_text_resolved_t st;
  if (!ek_text_resolve(e, style, &st)) return (ek_vec2_t){0};
  ek_shaped_t shaped;
  if (!ek_text_shape_pro(e->text, st.font, text, EK_TEXT_DIR_AUTO, st.features, &shaped)) return (ek_vec2_t){0};
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_layout_t lay;
  ek_text_layout(e->text, &shaped, &st.layout, temp.arena, &lay);
  ek_temp_end(temp);
  return (ek_vec2_t){ lay.width * st.size, lay.height * st.size };
}

ek_shape_t ek_shape_from_text(ek_t *e, ek_arena_t *arena, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style) {
  u32 cap = EK_MAX(text.len * 64u, 256u);
  ek_shape_t s = ek_shape_make(arena, cap);
  ek_shape_add_text(e, &s, text, position, style);
  return s;
}
