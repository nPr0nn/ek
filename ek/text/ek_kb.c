// The kb_text_shape adapter: the only file that includes it. kb segments a
// string (paragraphs, bidi runs, scripts, graphemes, words, line breaks),
// picks a font per grapheme from the chain, and shapes each run with the
// font's OpenType rules.
//
// Memory. A font's tables go to the font's arena (kb never frees them). Each
// lane's shaper is a kb context placed in a fixed block: kb's own arenas
// recycle their blocks inside it, so its use stays at the peak of one
// string. A string that doesn't fit fails with KBTS_SHAPE_ERROR_OUT_OF_MEMORY
// and the caller places a larger shaper.

#define KB_TEXT_SHAPE_NO_CRT
#include "kb/kb_text_shape.h"

static void ek_kb_arena_allocator(void *data, kbts_allocator_op *op) {
  if (op->Kind == KBTS_ALLOCATOR_OP_KIND_ALLOCATE) {
    op->Allocate.Pointer = ek_arena_push((ek_arena_t *)data, op->Allocate.Size, 16);
  } // frees: the arena goes with the font
}

typedef struct {
  kbts_font font;
} ek_kb_font_t;

// kb checks the font as it copies the tables it uses into its blob (on arena); its scratch memory (5 bytes per byte of
// the blob) comes from a scratch arena.
static ek_kb_font_t *ek_kb_font_open(ek_arena_t *arena, u8 *data, u64 size) {
  if (size > 0x7FFFFFFFu) return NULL;
  ek_kb_font_t *f = EK_PUSH(arena, ek_kb_font_t);
  kbts_load_font_state state = {0};
  int scratch_size = 0, output_size = 0;
  if (kbts_LoadFont(&f->font, &state, data, (int)size, 0, &scratch_size, &output_size) !=
      KBTS_LOAD_FONT_ERROR_NEED_TO_CREATE_BLOB) {
    return NULL;
  }
  ek_temp_t t = ek_scratch_begin(arena);
  void *scratch = ek_arena_try_push(t.arena, (u64)scratch_size, 16, false);
  void *output = ek_arena_try_push(arena, (u64)output_size, 16, false);
  kbts_load_font_error error = scratch && output ? kbts_PlaceBlob(&f->font, &state, scratch, output)
                                                 : KBTS_LOAD_FONT_ERROR_OUT_OF_MEMORY;
  ek_temp_end(t);
  if (error != KBTS_LOAD_FONT_ERROR_NONE || !kbts_FontIsValid(&f->font)) return NULL;
  f->font.Allocator = ek_kb_arena_allocator; // as kbts_FontFromMemory leaves it (kbts_FreeFont frees through it)
  f->font.AllocatorData = arena;
  return f;
}

typedef struct {
  kbts_shape_context *ctx;
  u64 size;
  kbts_font *stack[1 + EK_TEXT_MAX_FALLBACKS]; // the fonts pushed, priority first
  u32 stack_count;
} ek_kb_shaper_t;

// A shaper in [memory, memory + size); NULL when size is too small.
static ek_kb_shaper_t *ek_kb_shaper_place(ek_arena_t *arena, u64 size) {
  if (size > 0x7FFFFFFFu) return NULL;
  ek_kb_shaper_t *s = EK_PUSH(arena, ek_kb_shaper_t);
  void *memory = ek_arena_push(arena, size, 16);
  s->ctx = kbts_PlaceShapeContextFixedMemory2(memory, (int)size, KBTS_SHAPE_CONTEXT_FLAG_FONT_PRIORITY_BOTTOM_TO_TOP);
  s->size = size;
  return s->ctx ? s : NULL;
}

static bool ek_kb_is_space(u32 c) {
  return c == ' ' || c == '\t' || c == 0x1680u || (c >= 0x2000u && c <= 0x200Au && c != 0x2007u) || c == 0x205Fu ||
         c == 0x3000u;
}

static bool ek_kb_is_newline(u32 c) {
  return c == '\n' || c == '\r' || c == 0x0Bu || c == 0x0Cu || c == 0x85u || c == 0x2028u || c == 0x2029u;
}

// Shapes text with chain (priority first; scales are each font's 1 / units
// per em). Glyphs are pushed onto glyph_arena and runs onto run_arena, each
// contiguous (nothing else may push onto them meanwhile). Returns kb's error.
static kbts_shape_error ek_kb_shape(ek_kb_shaper_t *s, ek_kb_font_t *const *chain, const f32 *scales, u32 chain_count,
                                    sp_str_t text, ek_text_dir_t dir, const ek_text_feature_t *features, u32 feature_count,
                                    ek_arena_t *glyph_arena, ek_arena_t *run_arena,
                                    ek_shaped_glyph_t **glyphs, u32 *glyph_count, ek_shaped_run_t **runs,
                                    u32 *run_count) {
  *glyphs = NULL;
  *runs = NULL;
  *glyph_count = *run_count = 0;
  EK_ASSERT(chain_count >= 1 && chain_count <= EK_ARRAY_COUNT(s->stack));
  if (text.len > 0x7FFFFFFFu) return KBTS_SHAPE_ERROR_GENERATED_TOO_MANY_GLYPHS;
  // Keep the stack when the chain is the same: kb remembers each font's
  // shaping configurations while it is pushed.
  bool same = s->stack_count == chain_count;
  for (u32 i = 0; same && i < chain_count; i++) same = s->stack[i] == &chain[i]->font;
  if (!same) {
    while (kbts_ShapePopFont(s->ctx)) {}
    s->stack_count = 0;
    for (u32 i = 0; i < chain_count; i++) {
      if (!kbts_ShapePushFont(s->ctx, &chain[i]->font)) return kbts_ShapeError(s->ctx);
      s->stack[s->stack_count++] = &chain[i]->font;
    }
  }
  kbts_direction direction = dir == EK_TEXT_DIR_LTR   ? KBTS_DIRECTION_LTR
                             : dir == EK_TEXT_DIR_RTL ? KBTS_DIRECTION_RTL
                                                      : KBTS_DIRECTION_DONT_KNOW;
  kbts_ShapeBegin(s->ctx, direction, KBTS_LANGUAGE_DONT_KNOW);
  for (u32 i = 0; i < feature_count; i++) kbts_ShapePushFeature(s->ctx, features[i].tag, (int)features[i].value);
  kbts_ShapeUtf8WithUserId(s->ctx, text.data, (int)text.len, 0, KBTS_USER_ID_GENERATION_MODE_SOURCE_INDEX);
  for (u32 i = feature_count; i-- > 0;) kbts_ShapePopFeature(s->ctx, features[i].tag);
  kbts_ShapeEnd(s->ctx);
  kbts_shape_error error = kbts_ShapeError(s->ctx);
  if (error != KBTS_SHAPE_ERROR_NONE) return error;

  kbts_run run;
  u32 count = 0, nruns = 0;
  while (kbts_ShapeRun(s->ctx, &run)) {
    u32 font = 0;
    for (u32 i = 0; i < chain_count; i++) {
      if (run.Font == &chain[i]->font) font = i;
    }
    f32 scale = scales[font];
    bool rtl = run.Direction == KBTS_DIRECTION_RTL;
    u32 first = count;
    kbts_glyph *g;
    while (kbts_GlyphIteratorNext(&run.Glyphs, &g)) {
      kbts_shape_codepoint cp = {0};
      kbts_ShapeGetShapeCodepoint(s->ctx, g->UserIdOrCodepointIndex, &cp);
      u32 c = (u32)cp.Codepoint;
      u16 flags = (u16)((cp.BreakFlags & KBTS_BREAK_FLAG_LINE_SOFT ? EK_SHAPED_BREAK : 0u) |
                        (cp.BreakFlags & KBTS_BREAK_FLAG_LINE_HARD ? EK_SHAPED_HARD : 0u) |
                        (ek_kb_is_space(c) ? EK_SHAPED_SPACE : 0u) | (ek_kb_is_newline(c) ? EK_SHAPED_NEWLINE : 0u) |
                        (rtl ? EK_SHAPED_RTL : 0u));
      ek_shaped_glyph_t *out = EK_PUSH(glyph_arena, ek_shaped_glyph_t);
      if (!*glyphs) *glyphs = out;
      EK_ASSERT(out == *glyphs + count);
      *out = (ek_shaped_glyph_t){
        .glyph = g->Id,
        .cluster = cp.UserId >= 0 ? (u32)cp.UserId : 0u,
        .advance = flags & EK_SHAPED_NEWLINE ? 0.0f : (f32)g->AdvanceX * scale,
        .dx = (f32)g->OffsetX * scale,
        .dy = (f32)g->OffsetY * scale,
        .font = (u16)font,
        .flags = flags,
      };
      count++;
    }
    ek_shaped_run_t *r = EK_PUSH(run_arena, ek_shaped_run_t);
    if (!*runs) *runs = r;
    EK_ASSERT(r == *runs + nruns);
    *r = (ek_shaped_run_t){ .first = first, .count = count - first, .rtl = rtl,
                            .paragraph_rtl = run.ParagraphDirection == KBTS_DIRECTION_RTL };
    nruns++;
  }
  *glyph_count = count;
  *run_count = nruns;
  return KBTS_SHAPE_ERROR_NONE;
}
