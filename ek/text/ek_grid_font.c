// Grid fonts (ek_grid_font.h): text to glyphs, glyphs to outlines around their texels, and those into a TrueType file with
// the tables a browser wants as well.

#define EK_GRID_GLYPHS 512u
#define EK_GRID_COLUMNS 64u // a glyph's most texels across
#define EK_GRID_ROWS 64u
#define EK_GRID_BELOW 24    // rows under the baseline a glyph may have
#define EK_GRID_UNITS 64u   // of the font for a pixel
#define EK_GRID_LENGTH 100  // the largest em, ascent, gap ...: TrueType's 16-bit coordinates hold it at every cut

typedef struct {
  u32 code;   // 0: a mark
  sp_str_t name;
  u32 width;
  u64 rows[EK_GRID_ROWS]; // bit x: a texel; row 0 is EK_GRID_BELOW
} ek_grid_glyph_t;

typedef struct {
  s32 em, ascent, descent, leading, space, gap, tight_gap;
  sp_str_t tight;
  ek_grid_glyph_t *glyphs; // by code, once sorted
  u32 count;
  u32 line;                // for messages
} ek_grid_font_t;

static bool ek_grid_fail(const ek_grid_font_t *f, const c8 *what) {
  EK_LOG(EK_LOG_ERROR, "font", "grid font, line {}: {}", sp_fmt_uint(f->line), sp_fmt_cstr(what));
  return false;
}

// --- reading ---

static sp_str_t ek_grid_line(sp_str_t *rest) {
  u32 n = 0;
  while (n < rest->len && rest->data[n] != '\n') n++;
  sp_str_t line = { .data = rest->data, .len = n };
  u32 skip = EK_MIN(n + 1u, rest->len);
  rest->data += skip;
  rest->len -= skip;
  while (line.len && (line.data[line.len - 1u] == ' ' || line.data[line.len - 1u] == '\r')) line.len--;
  return line;
}

// The next word, "" at the line's end.
static sp_str_t ek_grid_word(sp_str_t *line) {
  u32 from = 0, to;
  while (from < line->len && line->data[from] == ' ') from++;
  to = from;
  while (to < line->len && line->data[to] != ' ') to++;
  sp_str_t word = { .data = line->data + from, .len = to - from };
  line->data += to;
  line->len -= to;
  return word;
}

// Takes a letter off the front (UTF-8); 0 when there is none.
static u32 ek_grid_code(sp_str_t *s) {
  if (!s->len) return 0;
  u8 c = (u8)s->data[0];
  u32 n = c < 0x80u ? 1u : c < 0xe0u ? 2u : c < 0xf0u ? 3u : 4u, code = n == 1u ? c : c & (0x7fu >> n);
  n = EK_MIN(n, s->len);
  for (u32 i = 1; i < n; i++) code = code << 6 | ((u8)s->data[i] & 0x3fu);
  s->data += n;
  s->len -= n;
  return code;
}

static bool ek_grid_has(sp_str_t letters, u32 code) {
  while (letters.len) if (ek_grid_code(&letters) == code) return true;
  return false;
}

static s32 ek_grid_number(sp_str_t word) {
  bool minus = word.len && word.data[0] == '-';
  s32 v = 0;
  for (u32 i = minus; i < word.len && word.data[i] >= '0' && word.data[i] <= '9'; i++) v = EK_MIN(v * 10 + (word.data[i] - '0'), 9999);
  return minus ? -v : v;
}

static ek_grid_glyph_t *ek_grid_glyph(ek_grid_font_t *f, u32 code, sp_str_t name) {
  for (u32 i = 0; i < f->count; i++) if (f->glyphs[i].code == code && (code || sp_str_equal(f->glyphs[i].name, name))) return &f->glyphs[i];
  return NULL;
}

static ek_grid_glyph_t *ek_grid_add(ek_grid_font_t *f, u32 code, sp_str_t name) {
  if (f->count == EK_GRID_GLYPHS || ek_grid_glyph(f, code, name)) return NULL;
  ek_grid_glyph_t *g = &f->glyphs[f->count++];
  *g = (ek_grid_glyph_t){ .code = code, .name = name };
  return g;
}

// "top 6 a b", and the rows under it.
static bool ek_grid_band(ek_grid_font_t *f, sp_str_t line, sp_str_t *rest) {
  s32 row = ek_grid_number(ek_grid_word(&line));
  u32 first = f->count;
  for (sp_str_t name = ek_grid_word(&line); name.len; name = ek_grid_word(&line)) {
    sp_str_t letter = name;
    u32 code = name.len > 1 && name.data[0] == '.' ? 0u : ek_grid_code(&letter);
    if (code > 0xffffu) return ek_grid_fail(f, "letters past U+FFFF aren't supported");
    if (!ek_grid_add(f, code, name)) return ek_grid_fail(f, "a glyph is there twice, or there are too many");
  }
  for (;; row--) {
    f->line++;
    line = ek_grid_line(rest);
    if (!line.len) return true;
    if (row < -EK_GRID_BELOW || row >= (s32)EK_GRID_ROWS - EK_GRID_BELOW) return ek_grid_fail(f, "too high or too low");
    for (u32 i = first; i < f->count; i++) {
      ek_grid_glyph_t *g = &f->glyphs[i];
      sp_str_t texels = ek_grid_word(&line);
      if (!texels.len || texels.len > EK_GRID_COLUMNS || (g->width && g->width != texels.len)) return ek_grid_fail(f, "a glyph's rows aren't equally wide");
      g->width = texels.len;
      for (u32 x = 0; x < texels.len; x++) if (texels.data[x] == '#') g->rows[row + EK_GRID_BELOW] |= 1ull << x;
    }
    if (ek_grid_word(&line).len) return ek_grid_fail(f, "more columns than glyphs");
  }
}

// "mark .acute áé ae"
static bool ek_grid_mark(ek_grid_font_t *f, sp_str_t line) {
  const ek_grid_glyph_t *mark = ek_grid_glyph(f, 0, ek_grid_word(&line));
  sp_str_t made = ek_grid_word(&line), from = ek_grid_word(&line);
  if (!mark) return ek_grid_fail(f, "no such mark");
  s32 lowest = 0;
  while (lowest < (s32)EK_GRID_ROWS && !mark->rows[lowest]) lowest++;
  if (lowest == (s32)EK_GRID_ROWS) return ek_grid_fail(f, "the mark has no texels");
  while (made.len && from.len) {
    u32 of_code = ek_grid_code(&from), code = ek_grid_code(&made);
    const ek_grid_glyph_t *base = of_code ? ek_grid_glyph(f, of_code, (sp_str_t){0}) : NULL;
    ek_grid_glyph_t *g = base && code && code <= 0xffffu ? ek_grid_add(f, code, (sp_str_t){0}) : NULL;
    if (!g) return ek_grid_fail(f, "a letter to mark is missing, or made twice");
    s32 top = EK_GRID_ROWS - 1;
    while (top > 0 && !base->rows[top]) top--;
    s32 up = lowest < EK_GRID_BELOW ? 0 : top + 2 - lowest;
    u32 wide = EK_MAX(base->width, mark->width), base_x = (wide - base->width) / 2u, mark_x = (wide - mark->width) / 2u;
    g->width = wide;
    for (s32 row = 0; row < (s32)EK_GRID_ROWS; row++) {
      s32 of = row - up;
      g->rows[row] = base->rows[row] << base_x | (of >= 0 && of < (s32)EK_GRID_ROWS ? mark->rows[of] << mark_x : 0u);
    }
  }
  return !made.len && !from.len ? true : ek_grid_fail(f, "as many letters as they are made of");
}

static bool ek_grid_read(ek_grid_font_t *f, sp_str_t text) {
  while (text.len) {
    f->line++;
    sp_str_t line = ek_grid_line(&text), word = ek_grid_word(&line);
    if (!word.len || word.data[0] == '#') continue;
    const struct { const c8 *name; s32 *to; } numbers[] = {
      { "em", &f->em }, { "ascent", &f->ascent }, { "descent", &f->descent }, { "leading", &f->leading }, { "space", &f->space }, { "gap", &f->gap },
      { "tight", &f->tight_gap },
    };
    bool known = false;
    for (u32 i = 0; i < EK_ARRAY_COUNT(numbers); i++) {
      if (!sp_str_equal_cstr(word, numbers[i].name)) continue;
      *numbers[i].to = ek_grid_number(ek_grid_word(&line));
      if (numbers[i].to == &f->tight_gap) f->tight = ek_grid_word(&line);
      known = true;
    }
    if (known) continue;
    if (sp_str_equal_cstr(word, "top")) {
      if (!ek_grid_band(f, line, &text)) return false;
    } else if (sp_str_equal_cstr(word, "mark")) {
      if (!ek_grid_mark(f, line)) return false;
    } else return ek_grid_fail(f, "not a word this kind of file knows");
  }
  const s32 lengths[] = { f->em, f->ascent, f->descent, f->leading, f->space, f->gap, f->tight_gap };
  for (u32 i = 0; i < EK_ARRAY_COUNT(lengths); i++) {
    if (lengths[i] < 0 || lengths[i] > EK_GRID_LENGTH) return ek_grid_fail(f, "em, ascent, descent, leading, space, gap and tight are 0 to 100");
  }
  return f->em > 0 && f->count ? true : ek_grid_fail(f, "no em, or no glyphs");
}

// --- writing ---

typedef struct { u8 *data; u32 len, cap; ek_arena_t *arena; } ek_grid_bytes_t;

static void ek_grid_u8(ek_grid_bytes_t *b, u32 v) {
  if (b->len == b->cap) {
    u32 cap = EK_MAX(b->cap * 2u, 1024u);
    u8 *more = ek_arena_push(b->arena, cap, 16);
    if (b->len) EK_MEM_COPY(more, b->data, b->len);
    b->data = more;
    b->cap = cap;
  }
  b->data[b->len++] = (u8)v;
}
static void ek_grid_u16(ek_grid_bytes_t *b, u32 v) { ek_grid_u8(b, v >> 8); ek_grid_u8(b, v); }
static void ek_grid_u32(ek_grid_bytes_t *b, u32 v) { ek_grid_u16(b, v >> 16); ek_grid_u16(b, v); }
static void ek_grid_words(ek_grid_bytes_t *b, const s32 *v, u32 count) { for (u32 i = 0; i < count; i++) ek_grid_u16(b, (u32)v[i]); }

// Where column or row `at` begins, in units.
static s32 ek_grid_edge(s32 at, u32 halves) {
  s32 twice = at * (s32)halves;
  return (twice >= 0 ? (twice + 1) / 2 : -(-twice / 2)) * (s32)EK_GRID_UNITS;
}

#define EK_GRID_POINTS 2048u
typedef struct { s16 x, y; } ek_grid_point_t;
typedef struct {
  ek_grid_point_t points[EK_GRID_POINTS];
  u16 ends[EK_GRID_POINTS / 4u];
  u32 point_count, contours;
} ek_grid_outline_t;

static bool ek_grid_texel(const ek_grid_glyph_t *g, s32 x, s32 y) {
  return x >= 0 && y >= 0 && x < (s32)EK_GRID_COLUMNS && y < (s32)EK_GRID_ROWS && (g->rows[y] >> x & 1u);
}

// Around the texels, those on the right hand: right along their tops, down their right sides ... Where two touch at a corner
// alone each keeps its own way round.
static bool ek_grid_trace(const ek_grid_glyph_t *g, ek_grid_outline_t *out) {
  static const s8 step[4][2] = { { 1, 0 }, { 0, -1 }, { -1, 0 }, { 0, 1 } };
  static const s8 right[4][2] = { { 0, -1 }, { -1, -1 }, { -1, 0 }, { 0, 0 } }; // the texel on the right hand of a step from a corner
  static const s8 left[4][2] = { { 0, 0 }, { 0, -1 }, { -1, -1 }, { -1, 0 } };
  u64 seen[EK_GRID_ROWS] = {0}; // tops that have been walked along
  out->point_count = out->contours = 0;
  for (s32 y = 0; y < (s32)EK_GRID_ROWS; y++) {
    for (s32 x = 0; x < (s32)EK_GRID_COLUMNS; x++) {
      if (!ek_grid_texel(g, x, y) || ek_grid_texel(g, x, y + 1) || (seen[y] >> x & 1u) || (ek_grid_texel(g, x - 1, y) && !ek_grid_texel(g, x - 1, y + 1))) continue;
      s32 at[2] = { x, y + 1 };
      u32 way = 0;
      do {
        if (out->point_count == EK_GRID_POINTS) return false;
        out->points[out->point_count++] = (ek_grid_point_t){ (s16)at[0], (s16)at[1] };
        do {
          if (!way) seen[at[1] - 1] |= 1ull << at[0];
          at[0] += step[way][0];
          at[1] += step[way][1];
        } while (ek_grid_texel(g, at[0] + right[way][0], at[1] + right[way][1]) && !ek_grid_texel(g, at[0] + left[way][0], at[1] + left[way][1]));
        way = ek_grid_texel(g, at[0] + right[way][0], at[1] + right[way][1]) ? (way + 3u) & 3u : (way + 1u) & 3u;
      } while (at[0] != x || at[1] != y + 1 || way);
      if (out->contours == EK_ARRAY_COUNT(out->ends)) return false;
      out->ends[out->contours++] = (u16)(out->point_count - 1u);
    }
  }
  return true;
}

typedef struct { u32 tag; ek_grid_bytes_t bytes; } ek_grid_table_t;
#define EK_GRID_TAG(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))
enum { EK_GRID_OS2, EK_GRID_CMAP, EK_GRID_GLYF, EK_GRID_HEAD, EK_GRID_HHEA, EK_GRID_HMTX, EK_GRID_LOCA, EK_GRID_MAXP, EK_GRID_NAME, EK_GRID_POST, EK_GRID_TABLES };

static void ek_grid_cmap(ek_grid_bytes_t *b, const ek_grid_font_t *f) {
  u32 segments = f->count + 1u, search = 1, power = 0; // each letter one of its own
  while (search * 2u <= segments) search *= 2u, power++;
  ek_grid_words(b, (s32[]){ 0, 1, 3, 1, 0, 12, 4, (s32)(16u + segments * 8u), 0, (s32)segments * 2, (s32)search * 2, (s32)power, (s32)(segments - search) * 2 }, 13);
  for (u32 part = 0; part < 4; part++) { // ends, starts, what is added, where else to look
    for (u32 i = 0; i < f->count; i++) ek_grid_u16(b, part < 2u ? f->glyphs[i].code : part == 2u ? i + 1u - f->glyphs[i].code : 0u);
    ek_grid_u16(b, part < 2u ? 0xffffu : part == 2u ? 1u : 0u);
    if (!part) ek_grid_u16(b, 0);
  }
}

static u32 ek_grid_sum(const u8 *data, u32 len) {
  u32 sum = 0;
  for (u32 i = 0; i < len; i++) sum += (u32)data[i] << (24u - 8u * (i & 3u));
  return sum;
}

static sp_mem_slice_t ek_grid_file(ek_arena_t *arena, ek_grid_table_t *tables) {
  ek_grid_bytes_t file = { .arena = arena };
  ek_grid_u32(&file, 0x00010000u);
  ek_grid_words(&file, (s32[]){ EK_GRID_TABLES, 128, 3, EK_GRID_TABLES * 16 - 128 }, 4);
  u32 at = 12u + 16u * EK_GRID_TABLES;
  for (u32 i = 0; i < EK_GRID_TABLES; i++) {
    const ek_grid_bytes_t *t = &tables[i].bytes;
    ek_grid_u32(&file, tables[i].tag);
    ek_grid_u32(&file, ek_grid_sum(t->data, t->len));
    ek_grid_u32(&file, at);
    ek_grid_u32(&file, t->len);
    at += (t->len + 3u) & ~3u;
  }
  u32 head = 0;
  for (u32 i = 0; i < EK_GRID_TABLES; i++) {
    if (i == EK_GRID_HEAD) head = file.len;
    for (u32 k = 0; k < tables[i].bytes.len; k++) ek_grid_u8(&file, tables[i].bytes.data[k]);
    while (file.len & 3u) ek_grid_u8(&file, 0);
  }
  u32 adjust = 0xb1b0afbau - ek_grid_sum(file.data, file.len);
  for (u32 i = 0; i < 4; i++) file.data[head + 8u + i] = (u8)(adjust >> (24u - 8u * i));
  return (sp_mem_slice_t){ .data = file.data, .len = file.len };
}

sp_mem_slice_t ek_grid_font_cook(ek_arena_t *arena, sp_str_t text, u32 halves) {
  EK_ASSERT(halves >= 1 && halves <= 9);
  ek_grid_font_t f = { .glyphs = EK_PUSH_ARRAY(arena, ek_grid_glyph_t, EK_GRID_GLYPHS) };
  if (!ek_grid_read(&f, text)) return (sp_mem_slice_t){0};
  u32 kept = 0; // marks have done their work; the space comes with the letters, which stand in order
  for (u32 i = 0; i < f.count; i++) if (f.glyphs[i].code) f.glyphs[kept++] = f.glyphs[i];
  f.count = kept;
  ek_grid_glyph_t *space = ek_grid_add(&f, ' ', (sp_str_t){0});
  if (!space) {
    ek_grid_fail(&f, "too many glyphs, or one for the space (`space` says how wide it is)");
    return (sp_mem_slice_t){0};
  }
  for (u32 i = 1; i < f.count; i++) {
    ek_grid_glyph_t g = f.glyphs[i];
    u32 k = i;
    for (; k && f.glyphs[k - 1u].code > g.code; k--) f.glyphs[k] = f.glyphs[k - 1u];
    f.glyphs[k] = g;
  }

  ek_grid_table_t t[EK_GRID_TABLES] = {
    [EK_GRID_OS2] = { .tag = EK_GRID_TAG('O', 'S', '/', '2') }, [EK_GRID_CMAP] = { .tag = EK_GRID_TAG('c', 'm', 'a', 'p') },
    [EK_GRID_GLYF] = { .tag = EK_GRID_TAG('g', 'l', 'y', 'f') }, [EK_GRID_HEAD] = { .tag = EK_GRID_TAG('h', 'e', 'a', 'd') },
    [EK_GRID_HHEA] = { .tag = EK_GRID_TAG('h', 'h', 'e', 'a') }, [EK_GRID_HMTX] = { .tag = EK_GRID_TAG('h', 'm', 't', 'x') },
    [EK_GRID_LOCA] = { .tag = EK_GRID_TAG('l', 'o', 'c', 'a') }, [EK_GRID_MAXP] = { .tag = EK_GRID_TAG('m', 'a', 'x', 'p') },
    [EK_GRID_NAME] = { .tag = EK_GRID_TAG('n', 'a', 'm', 'e') }, [EK_GRID_POST] = { .tag = EK_GRID_TAG('p', 'o', 's', 't') },
  };
  for (u32 i = 0; i < EK_GRID_TABLES; i++) t[i].bytes.arena = arena;
  ek_grid_bytes_t *glyf = &t[EK_GRID_GLYF].bytes, *loca = &t[EK_GRID_LOCA].bytes, *hmtx = &t[EK_GRID_HMTX].bytes, *b;
  ek_grid_outline_t *o = EK_PUSH(arena, ek_grid_outline_t);
  s32 em = ek_grid_edge(f.em, halves), top = ek_grid_edge(f.ascent, halves), bottom = ek_grid_edge(-f.descent, halves);
  s32 widest = 0, all[4] = { 0, bottom, 0, top }, most_points = 0, most_contours = 0;
  for (u32 i = 0; i <= f.count; i++) { // the first stands for all that aren't there: an empty box
    ek_grid_glyph_t box = { .width = 5 }, *g = i ? &f.glyphs[i - 1u] : &box;
    for (u32 y = 0; !i && y < 8u; y++) box.rows[EK_GRID_BELOW + y] = y == 0u || y == 7u ? 0x1fu : 0x11u;
    if (!ek_grid_trace(g, o)) {
      ek_grid_fail(&f, "a glyph has too many corners");
      return (sp_mem_slice_t){0};
    }
    ek_grid_u32(loca, glyf->len);
    s32 low[2] = { 0, 0 }, high[2] = { 0, 0 };
    for (u32 k = 0; k < o->point_count; k++) {
      ek_grid_point_t *p = &o->points[k];
      s32 at[2] = { ek_grid_edge(p->x, halves), ek_grid_edge(p->y - EK_GRID_BELOW, halves) };
      *p = (ek_grid_point_t){ (s16)at[0], (s16)at[1] };
      for (u32 a = 0; a < 2; a++) {
        low[a] = k ? EK_MIN(low[a], at[a]) : at[a];
        high[a] = k ? EK_MAX(high[a], at[a]) : at[a];
      }
    }
    if (o->contours) {
      ek_grid_words(glyf, (s32[]){ (s32)o->contours, low[0], low[1], high[0], high[1] }, 5);
      for (u32 k = 0; k < o->contours; k++) ek_grid_u16(glyf, o->ends[k]);
      ek_grid_u16(glyf, 0);
      for (u32 k = 0; k < o->point_count; k++) ek_grid_u8(glyf, 1); // on the curve, words follow
      for (u32 k = 0; k < o->point_count; k++) ek_grid_u16(glyf, (u32)(o->points[k].x - (k ? o->points[k - 1u].x : 0)));
      for (u32 k = 0; k < o->point_count; k++) ek_grid_u16(glyf, (u32)(o->points[k].y - (k ? o->points[k - 1u].y : 0)));
      while (glyf->len & 3u) ek_grid_u8(glyf, 0);
    }
    s32 columns = g->code == ' ' ? f.space : (s32)g->width + (ek_grid_has(f.tight, g->code) ? f.tight_gap : f.gap);
    s32 wide = (columns * (s32)halves + 1) / 2 * (s32)EK_GRID_UNITS;
    ek_grid_words(hmtx, (s32[]){ wide, low[0] }, 2);
    widest = EK_MAX(widest, wide);
    all[2] = EK_MAX(all[2], high[0]);
    most_points = EK_MAX(most_points, (s32)o->point_count);
    most_contours = EK_MAX(most_contours, (s32)o->contours);
  }
  ek_grid_u32(loca, glyf->len);
  ek_grid_cmap(&t[EK_GRID_CMAP].bytes, &f);

  s32 line_gap = ek_grid_edge(f.leading, halves), glyphs = (s32)f.count + 1;
  b = &t[EK_GRID_HEAD].bytes;
  ek_grid_words(b, (s32[]){ 1, 0, 1, 0, 0, 0, 0x5f0f, 0x3cf5, 0, em, 0, 0, 0, 0, 0, 0, 0, 0, all[0], all[1], all[2], all[3], 0, 8, 2, 1, 0 }, 27);
  b = &t[EK_GRID_HHEA].bytes;
  ek_grid_words(b, (s32[]){ 1, 0, top, bottom, line_gap, widest, 0, 0, all[2], 1, 0, 0, 0, 0, 0, 0, 0, glyphs }, 18);
  b = &t[EK_GRID_MAXP].bytes;
  ek_grid_words(b, (s32[]){ 1, 0, glyphs, most_points, most_contours, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 }, 16);
  b = &t[EK_GRID_POST].bytes;
  ek_grid_words(b, (s32[]){ 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, 16);
  b = &t[EK_GRID_OS2].bytes;
  ek_grid_words(b, (s32[]){ 4, em / 2, 400, 5, 0, em / 2, em / 2, 0, 0, em / 2, em / 2, 0, em / 3, em / 16, em / 4, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0x2020, 0x2020,
                            0x40, (s32)f.glyphs[0].code, (s32)f.glyphs[f.count - 1u].code, top, bottom, line_gap, top, -bottom, 0, 1, 0, 0, em / 2, em / 2, 0, 32, 1 }, 48);
  b = &t[EK_GRID_NAME].bytes; // "grid", for family, face, the whole and the file's
  static const u32 names[4] = { 1, 2, 4, 6 };
  ek_grid_words(b, (s32[]){ 0, 4, 6 + 4 * 12 }, 3);
  for (u32 i = 0; i < 4; i++) ek_grid_words(b, (s32[]){ 3, 1, 0x409, (s32)names[i], 8, 0 }, 6);
  ek_grid_words(b, (s32[]){ 'g', 'r', 'i', 'd' }, 4);
  return ek_grid_file(arena, t);
}
