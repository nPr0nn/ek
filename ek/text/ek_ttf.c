// The font reader (ek_ttf.h): the sfnt container, cmap, metrics, glyf outlines, kerning, names and SVG documents.
// CFF and CFF2 outlines are in ek_ttf_cff.c, variations in ek_ttf_var.c. Written from the OpenType specification
// (1.9.1); where stb_truetype (which it replaces) had a choice to make, the same choice, so text lays out the same.
//
// Every read goes through ek_ttf_r8/16/32, which give 0 past the file's end: a broken font reads as zeros, never
// past its memory. Offsets are u64 while they're added up.

static inline u32 ek_ttf_r8(sp_mem_slice_t d, u64 at) {
  return at < d.len ? d.data[at] : 0u;
}

static inline u32 ek_ttf_r16(sp_mem_slice_t d, u64 at) {
  return at + 2u <= d.len ? (u32)d.data[at] << 8 | d.data[at + 1] : 0u;
}

static inline s32 ek_ttf_rs16(sp_mem_slice_t d, u64 at) {
  return (s32)(s16)(u16)ek_ttf_r16(d, at);
}

static inline u32 ek_ttf_r24(sp_mem_slice_t d, u64 at) {
  return at + 3u <= d.len ? (u32)d.data[at] << 16 | (u32)d.data[at + 1] << 8 | d.data[at + 2] : 0u;
}

static inline u32 ek_ttf_r32(sp_mem_slice_t d, u64 at) {
  return at + 4u <= d.len ? (u32)d.data[at] << 24 | (u32)d.data[at + 1] << 16 | (u32)d.data[at + 2] << 8 | d.data[at + 3]
                          : 0u;
}

static inline s32 ek_ttf_rs32(sp_mem_slice_t d, u64 at) {
  return (s32)ek_ttf_r32(d, at);
}

static inline u64 ek_ttf_end(ek_ttf_range_t t) {
  return (u64)t.offset + t.length;
}

// TrueType outlines (glyf and loca; glyf may be empty when every glyph is), else CFF or CFF2.
static inline bool ek_ttf_has_glyf(const ek_ttf_t *f) {
  return f->glyf.offset && f->loca.length;
}

// -------------------------------------------------------------------------------------------------------------------
// The container.

static bool ek_ttf_is_sfnt(sp_mem_slice_t d, u64 at) {
  u32 v = ek_ttf_r32(d, at);
  return v == 0x00010000u || v == EK_TTF_TAG('O', 'T', 'T', 'O') || v == EK_TTF_TAG('t', 'r', 'u', 'e') ||
         v == EK_TTF_TAG('t', 'y', 'p', '1') || v == EK_TTF_TAG('1', 0, 0, 0);
}

static bool ek_ttf_is_collection(sp_mem_slice_t d) {
  u32 v = ek_ttf_r32(d, 4);
  return ek_ttf_r32(d, 0) == EK_TTF_TAG('t', 't', 'c', 'f') && (v == 0x00010000u || v == 0x00020000u);
}

u32 ek_ttf_count(sp_mem_slice_t file) {
  if (file.len < 12) return 0;
  if (ek_ttf_is_sfnt(file, 0)) return 1;
  if (!ek_ttf_is_collection(file)) return 0;
  u32 n = ek_ttf_r32(file, 8);
  return (u64)n * 4u + 12u <= file.len ? n : 0u;
}

static bool ek_ttf_start(sp_mem_slice_t file, u32 index, u32 *start) {
  u32 n = ek_ttf_count(file);
  if (index >= n) return false;
  *start = ek_ttf_is_sfnt(file, 0) ? 0u : ek_ttf_r32(file, 12u + 4u * (u64)index);
  return (u64)*start + 12u <= file.len && ek_ttf_is_sfnt(file, *start);
}

// The first table with the tag (as stb_truetype reads the directory), if it lies inside the file.
static ek_ttf_range_t ek_ttf_find_range(sp_mem_slice_t d, u32 start, u32 tag) {
  u32 n = ek_ttf_r16(d, (u64)start + 4u);
  for (u32 i = 0; i < n; i++) {
    u64 e = (u64)start + 12u + 16u * (u64)i;
    if (e + 16u > d.len) break;
    if (ek_ttf_r32(d, e) != tag) continue;
    u32 offset = ek_ttf_r32(d, e + 8u), length = ek_ttf_r32(d, e + 12u);
    if ((u64)offset + length > d.len) return (ek_ttf_range_t){ 0 };
    return (ek_ttf_range_t){ offset, length };
  }
  return (ek_ttf_range_t){ 0 };
}

sp_mem_slice_t ek_ttf_table(const ek_ttf_t *f, u32 tag) {
  ek_ttf_range_t r = ek_ttf_find_range(f->file, f->start, tag);
  return r.length ? (sp_mem_slice_t){ .data = f->file.data + r.offset, .len = r.length } : (sp_mem_slice_t){ 0 };
}

static ek_err_t ek_ttf_cff_open(ek_ttf_t *f);
static ek_err_t ek_ttf_cff2_open(ek_ttf_t *f);
static void     ek_ttf_var_open(ek_ttf_t *f);

// cmap subtables by preference: a full Unicode repertoire, then the BMP, then a symbol font's. Among equals the last
// listed, as stb_truetype picks (records are sorted, so Windows comes after Unicode). Format 14 is kept apart: it
// lists variation sequences, not characters.
static void ek_ttf_cmap_open(ek_ttf_t *f) {
  sp_mem_slice_t d = f->file;
  u64 cmap = f->cmap.offset, end = ek_ttf_end(f->cmap);
  u32 n = ek_ttf_r16(d, cmap + 2u), best = 0;
  for (u32 i = 0; i < n && cmap + 4u + 8u * (u64)(i + 1u) <= end; i++) {
    u64 rec = cmap + 4u + 8u * (u64)i;
    u32 platform = ek_ttf_r16(d, rec), encoding = ek_ttf_r16(d, rec + 2u);
    u64 at = cmap + ek_ttf_r32(d, rec + 4u);
    if (at + 4u > end) continue;
    u32 format = ek_ttf_r16(d, at);
    if (format == 14) {
      if (platform == 0 && encoding == 5) f->cmap_uvs = (u32)at;
      continue;
    }
    if (format != 0 && format != 4 && format != 6 && format != 12 && format != 13) continue;
    u32 rank = 0;
    if ((platform == 3 && encoding == 10) || (platform == 0 && (encoding == 4 || encoding == 6))) rank = 3;
    else if ((platform == 3 && encoding == 1) || (platform == 0 && encoding <= 3)) rank = 2;
    else if (platform == 3 && encoding == 0) rank = 1;
    if (rank && rank >= best) {
      best = rank;
      f->cmap_map = (u32)at;
    }
  }
}

ek_err_t ek_ttf_open(ek_ttf_t *f, sp_mem_slice_t file, u32 index) {
  *f = (ek_ttf_t){ 0 };
  u32 start;
  if (file.len > 0xFFFFFFFFu || !ek_ttf_start(file, index, &start)) return EK_ERR_INVALID_DATA;
  f->file = file;
  f->start = start;
#define EK_TTF_FIND(field, a, b, c, d) f->field = ek_ttf_find_range(file, start, EK_TTF_TAG(a, b, c, d))
  EK_TTF_FIND(head, 'h', 'e', 'a', 'd');
  EK_TTF_FIND(hhea, 'h', 'h', 'e', 'a');
  EK_TTF_FIND(hmtx, 'h', 'm', 't', 'x');
  EK_TTF_FIND(vhea, 'v', 'h', 'e', 'a');
  EK_TTF_FIND(vmtx, 'v', 'm', 't', 'x');
  EK_TTF_FIND(maxp, 'm', 'a', 'x', 'p');
  EK_TTF_FIND(os2, 'O', 'S', '/', '2');
  EK_TTF_FIND(post, 'p', 'o', 's', 't');
  EK_TTF_FIND(name, 'n', 'a', 'm', 'e');
  EK_TTF_FIND(cmap, 'c', 'm', 'a', 'p');
  EK_TTF_FIND(loca, 'l', 'o', 'c', 'a');
  EK_TTF_FIND(glyf, 'g', 'l', 'y', 'f');
  EK_TTF_FIND(cff, 'C', 'F', 'F', ' ');
  EK_TTF_FIND(cff2, 'C', 'F', 'F', '2');
  EK_TTF_FIND(kern, 'k', 'e', 'r', 'n');
  EK_TTF_FIND(gpos, 'G', 'P', 'O', 'S');
  EK_TTF_FIND(svg, 'S', 'V', 'G', ' ');
  EK_TTF_FIND(fvar, 'f', 'v', 'a', 'r');
  EK_TTF_FIND(avar, 'a', 'v', 'a', 'r');
  EK_TTF_FIND(gvar, 'g', 'v', 'a', 'r');
  EK_TTF_FIND(hvar, 'H', 'V', 'A', 'R');
  EK_TTF_FIND(vvar, 'V', 'V', 'A', 'R');
  EK_TTF_FIND(mvar, 'M', 'V', 'A', 'R');
#undef EK_TTF_FIND
  if (f->head.length < 54 || f->hhea.length < 36 || !f->hmtx.length) return EK_ERR_INVALID_DATA;
  f->units_per_em = ek_ttf_r16(file, f->head.offset + 18u);
  if (f->units_per_em < 16 || f->units_per_em > 16384) return EK_ERR_INVALID_DATA;
  f->loca_format = ek_ttf_r16(file, f->head.offset + 50u);
  f->glyph_count = f->maxp.length >= 6 ? ek_ttf_r16(file, f->maxp.offset + 4u) : 0xFFFFu;
  f->long_hmetrics = EK_MIN(ek_ttf_r16(file, f->hhea.offset + 34u), f->hmtx.length / 4u);
  if (f->vhea.length >= 36 && f->vmtx.length) {
    f->long_vmetrics = EK_MIN(ek_ttf_r16(file, f->vhea.offset + 34u), f->vmtx.length / 4u);
  }
  if (ek_ttf_has_glyf(f)) {
    if (f->loca_format > 1) return EK_ERR_INVALID_DATA;
    u32 entries = f->loca.length / (f->loca_format ? 4u : 2u);
    if (entries < 2) return EK_ERR_INVALID_DATA;
    f->glyph_count = EK_MIN(f->glyph_count, entries - 1u);
  } else {
    ek_err_t err = f->cff.length ? ek_ttf_cff_open(f) : f->cff2.length ? ek_ttf_cff2_open(f) : EK_ERR_INVALID_DATA;
    if (err != EK_OK) return err;
  }
  if (f->cmap.length >= 4) ek_ttf_cmap_open(f); // without a Unicode map the font opens, its glyphs by index only
  if (f->svg.length >= 6) {
    u64 list = (u64)f->svg.offset + ek_ttf_r32(file, f->svg.offset + 2u);
    if (list + 2u <= ek_ttf_end(f->svg)) f->svg_docs = (u32)list;
  }
  ek_ttf_var_open(f);
  return EK_OK;
}

// -------------------------------------------------------------------------------------------------------------------
// Characters to glyphs.

static u32 ek_ttf_cmap_lookup(sp_mem_slice_t d, u64 m, u32 cp) {
  u32 format = ek_ttf_r16(d, m);
  if (format == 0) {
    u32 length = ek_ttf_r16(d, m + 2u);
    return cp < 256u && cp + 6u < length ? ek_ttf_r8(d, m + 6u + cp) : 0u;
  }
  if (format == 6) {
    u32 first = ek_ttf_r16(d, m + 6u), count = ek_ttf_r16(d, m + 8u);
    return cp >= first && cp - first < count ? ek_ttf_r16(d, m + 10u + 2u * (u64)(cp - first)) : 0u;
  }
  if (format == 4) {
    if (cp > 0xFFFFu) return 0;
    u32 seg2 = ek_ttf_r16(d, m + 6u) & ~1u;
    u64 ends = m + 14u, starts = ends + seg2 + 2u, deltas = starts + seg2, ranges = deltas + seg2;
    u32 lo = 0, hi = seg2 / 2u; // the first segment whose end is >= cp
    while (lo < hi) {
      u32 mid = (lo + hi) / 2u;
      if (ek_ttf_r16(d, ends + 2u * (u64)mid) < cp) lo = mid + 1u;
      else hi = mid;
    }
    if (lo == seg2 / 2u) return 0;
    u32 start = ek_ttf_r16(d, starts + 2u * (u64)lo);
    if (cp < start) return 0;
    u32 delta = ek_ttf_r16(d, deltas + 2u * (u64)lo);
    u64 range_at = ranges + 2u * (u64)lo;
    u32 range = ek_ttf_r16(d, range_at);
    if (!range) return (cp + delta) & 0xFFFFu;
    u32 g = ek_ttf_r16(d, range_at + range + 2u * (u64)(cp - start));
    return g ? (g + delta) & 0xFFFFu : 0u;
  }
  if (format == 12 || format == 13) {
    u32 groups = EK_MIN(ek_ttf_r32(d, m + 12u), (u32)(d.len / 12u));
    u32 lo = 0, hi = groups;
    while (lo < hi) {
      u32 mid = lo + (hi - lo) / 2u;
      u64 g = m + 16u + 12u * (u64)mid;
      u32 first = ek_ttf_r32(d, g), last = ek_ttf_r32(d, g + 4u);
      if (cp < first) hi = mid;
      else if (cp > last) lo = mid + 1u;
      else return format == 12 ? ek_ttf_r32(d, g + 8u) + (cp - first) : ek_ttf_r32(d, g + 8u);
    }
  }
  return 0;
}

u32 ek_ttf_glyph(const ek_ttf_t *f, u32 codepoint) {
  if (!f->cmap_map) return 0;
  u32 g = ek_ttf_cmap_lookup(f->file, f->cmap_map, codepoint);
  return g < f->glyph_count ? g : 0u;
}

u32 ek_ttf_glyph_variant(const ek_ttf_t *f, u32 codepoint, u32 selector) {
  if (!f->cmap_uvs) return 0;
  sp_mem_slice_t d = f->file;
  u64 m = f->cmap_uvs;
  u32 n = EK_MIN(ek_ttf_r32(d, m + 6u), (u32)(d.len / 11u)), lo = 0, hi = n;
  while (lo < hi) { // variation selector records, sorted
    u32 mid = (lo + hi) / 2u;
    u32 s = ek_ttf_r24(d, m + 10u + 11u * (u64)mid);
    if (s < selector) lo = mid + 1u;
    else hi = mid;
  }
  if (lo == n) return 0;
  u64 rec = m + 10u + 11u * (u64)lo;
  if (ek_ttf_r24(d, rec) != selector) return 0;
  u32 defaults = ek_ttf_r32(d, rec + 3u), specials = ek_ttf_r32(d, rec + 7u);
  if (specials) { // non-default: (codepoint u24, glyph u16), sorted
    u64 t = m + specials;
    u32 count = EK_MIN(ek_ttf_r32(d, t), (u32)(d.len / 5u)), a = 0, b = count;
    while (a < b) {
      u32 mid = (a + b) / 2u;
      u32 c = ek_ttf_r24(d, t + 4u + 5u * (u64)mid);
      if (c < codepoint) a = mid + 1u;
      else if (c > codepoint) b = mid;
      else {
        u32 g = ek_ttf_r16(d, t + 4u + 5u * (u64)mid + 3u);
        return g < f->glyph_count ? g : 0u;
      }
    }
  }
  if (defaults) { // default: ranges (start u24, additional count u8), sorted: the cmap's own glyph
    u64 t = m + defaults;
    u32 count = EK_MIN(ek_ttf_r32(d, t), (u32)(d.len / 4u)), a = 0, b = count;
    while (a < b) {
      u32 mid = (a + b) / 2u;
      u64 r = t + 4u + 4u * (u64)mid;
      u32 start = ek_ttf_r24(d, r), last = start + ek_ttf_r8(d, r + 3u);
      if (codepoint < start) b = mid;
      else if (codepoint > last) a = mid + 1u;
      else return ek_ttf_glyph(f, codepoint);
    }
  }
  return 0;
}

// -------------------------------------------------------------------------------------------------------------------
// Metrics.

static f32  ek_ttf_mvar(const ek_ttf_t *f, u32 tag);
static bool ek_ttf_hvar(const ek_ttf_t *f, u32 glyph, bool vertical, f32 *advance, f32 *bearing, bool *has_bearing);
static bool ek_ttf_phantom_metrics(const ek_ttf_t *f, u32 glyph, bool vertical, f32 *advance, f32 *bearing);
static bool ek_ttf_outline_box(const ek_ttf_t *f, u32 glyph, ek_ttf_box_t *out);

static s32 ek_ttf_varied(const ek_ttf_t *f, s32 value, u32 tag) {
  if (!f->varied) return value;
  f32 v = EK_CLAMP((f32)value + ek_ttf_mvar(f, tag), -1e9f, 1e9f); // deltas are 32-bit: keep the sum an s32
  return (s32)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

void ek_ttf_metrics(const ek_ttf_t *f, ek_ttf_metrics_t *out) {
  *out = (ek_ttf_metrics_t){ 0 };
  sp_mem_slice_t d = f->file;
  u64 hhea = f->hhea.offset, head = f->head.offset;
  out->ascent = ek_ttf_varied(f, ek_ttf_rs16(d, hhea + 4u), EK_TTF_TAG('h', 'a', 's', 'c'));
  out->descent = ek_ttf_varied(f, ek_ttf_rs16(d, hhea + 6u), EK_TTF_TAG('h', 'd', 's', 'c'));
  out->line_gap = ek_ttf_varied(f, ek_ttf_rs16(d, hhea + 8u), EK_TTF_TAG('h', 'l', 'g', 'p'));
  out->x0 = ek_ttf_rs16(d, head + 36u);
  out->y0 = ek_ttf_rs16(d, head + 38u);
  out->x1 = ek_ttf_rs16(d, head + 40u);
  out->y1 = ek_ttf_rs16(d, head + 42u);
  if (f->os2.length >= 78) {
    u64 os2 = f->os2.offset;
    out->has_typo = true;
    out->typo_ascent = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 68u), EK_TTF_TAG('h', 'a', 's', 'c'));
    out->typo_descent = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 70u), EK_TTF_TAG('h', 'd', 's', 'c'));
    out->typo_line_gap = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 72u), EK_TTF_TAG('h', 'l', 'g', 'p'));
    out->win_ascent = ek_ttf_varied(f, (s32)ek_ttf_r16(d, os2 + 74u), EK_TTF_TAG('h', 'c', 'l', 'a'));
    out->win_descent = ek_ttf_varied(f, (s32)ek_ttf_r16(d, os2 + 76u), EK_TTF_TAG('h', 'c', 'l', 'd'));
    out->strikeout_size = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 26u), EK_TTF_TAG('s', 't', 'r', 's'));
    out->strikeout_position = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 28u), EK_TTF_TAG('s', 't', 'r', 'o'));
    if (ek_ttf_r16(d, os2) >= 2 && f->os2.length >= 90) {
      out->x_height = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 86u), EK_TTF_TAG('x', 'h', 'g', 't'));
      out->cap_height = ek_ttf_varied(f, ek_ttf_rs16(d, os2 + 88u), EK_TTF_TAG('c', 'p', 'h', 't'));
    }
  }
  if (f->vhea.length >= 36) {
    u64 vhea = f->vhea.offset;
    out->has_vertical = true;
    out->vert_ascent = ek_ttf_varied(f, ek_ttf_rs16(d, vhea + 4u), EK_TTF_TAG('v', 'a', 's', 'c'));
    out->vert_descent = ek_ttf_varied(f, ek_ttf_rs16(d, vhea + 6u), EK_TTF_TAG('v', 'd', 's', 'c'));
    out->vert_line_gap = ek_ttf_varied(f, ek_ttf_rs16(d, vhea + 8u), EK_TTF_TAG('v', 'l', 'g', 'p'));
  }
  if (f->post.length >= 12) {
    out->has_underline = true;
    out->underline_position = ek_ttf_varied(f, ek_ttf_rs16(d, f->post.offset + 8u), EK_TTF_TAG('u', 'n', 'd', 'o'));
    out->underline_thickness = ek_ttf_varied(f, ek_ttf_rs16(d, f->post.offset + 10u), EK_TTF_TAG('u', 'n', 'd', 's'));
  }
}

// hmtx and vmtx: long metrics (advance, bearing), then bearings alone; past the long ones the last advance holds.
static void ek_ttf_mtx(const ek_ttf_t *f, ek_ttf_range_t mtx, u32 longs, u32 glyph, f32 *advance, f32 *bearing) {
  *advance = *bearing = 0.0f;
  if (glyph >= f->glyph_count || !longs) return;
  sp_mem_slice_t d = f->file;
  u64 at = mtx.offset, end = ek_ttf_end(mtx);
  if (glyph < longs) {
    *advance = (f32)ek_ttf_r16(d, at + 4u * (u64)glyph);
    *bearing = (f32)ek_ttf_rs16(d, at + 4u * (u64)glyph + 2u);
  } else {
    *advance = (f32)ek_ttf_r16(d, at + 4u * (u64)(longs - 1u));
    u64 b = at + 4u * (u64)longs + 2u * (u64)(glyph - longs);
    *bearing = b + 2u <= end ? (f32)ek_ttf_rs16(d, b) : 0.0f;
  }
}

// Varied metrics: HVAR / VVAR where the font has them, else (and for side bearings they don't map) the varied
// outline: phantom points for glyf, the box for CFF2 (whose horizontal origin is 0, so the left bearing is xMin).
static void ek_ttf_vary_metrics(const ek_ttf_t *f, u32 glyph, bool vertical, f32 *advance, f32 *bearing) {
  f32 da = 0.0f, db = 0.0f, pa = 0.0f, pb = 0.0f;
  bool has_db = false, has_da = ek_ttf_hvar(f, glyph, vertical, &da, &db, &has_db);
  if (has_da && has_db) {
  } else if (ek_ttf_phantom_metrics(f, glyph, vertical, &pa, &pb)) {
    if (!has_da) da = pa;
    if (!has_db) db = pb;
  } else if (!has_db && !vertical && !ek_ttf_has_glyf(f)) {
    ek_ttf_box_t box;
    if (ek_ttf_outline_box(f, glyph, &box)) db = box.x0 - *bearing;
  }
  *advance += da;
  *bearing += db;
}

void ek_ttf_hmetrics(const ek_ttf_t *f, u32 glyph, f32 *advance, f32 *bearing) {
  ek_ttf_mtx(f, f->hmtx, f->long_hmetrics, glyph, advance, bearing);
  if (f->varied && glyph < f->glyph_count) ek_ttf_vary_metrics(f, glyph, false, advance, bearing);
}

void ek_ttf_vmetrics(const ek_ttf_t *f, u32 glyph, f32 *advance, f32 *bearing) {
  ek_ttf_mtx(f, f->vmtx, f->long_vmetrics, glyph, advance, bearing);
  if (f->varied && glyph < f->glyph_count && f->long_vmetrics) ek_ttf_vary_metrics(f, glyph, true, advance, bearing);
}

// -------------------------------------------------------------------------------------------------------------------
// glyf outlines: the glyph's points (on- and off-curve), with variation deltas, components placed, then the contours
// as stb_truetype walks them (implied on-curve points halfway between two off-curve ones, exactly here).

// A glyph's bytes in glyf: false when it has none (an empty glyph) or loca points outside the table.
static bool ek_ttf_glyf_range(const ek_ttf_t *f, u32 glyph, u64 *at, u64 *end) {
  if (glyph >= f->glyph_count) return false;
  sp_mem_slice_t d = f->file;
  u64 a, b;
  if (f->loca_format == 0) {
    a = 2u * (u64)ek_ttf_r16(d, f->loca.offset + 2u * (u64)glyph);
    b = 2u * (u64)ek_ttf_r16(d, f->loca.offset + 2u * (u64)glyph + 2u);
  } else {
    a = ek_ttf_r32(d, f->loca.offset + 4u * (u64)glyph);
    b = ek_ttf_r32(d, f->loca.offset + 4u * (u64)glyph + 4u);
  }
  if (a >= b || b > f->glyf.length || b - a < 10u) return false;
  *at = f->glyf.offset + a;
  *end = f->glyf.offset + b;
  return true;
}

typedef struct {
  f32 x, y;
} ek_ttf_pt_t;

// The glyph's points and contours, everything nested included, so the arrays can be taken once. Components count
// against a budget too: nested composites of empty glyphs would otherwise multiply work without adding points.
#define EK_TTF_MAX_POINTS     0x100000u
#define EK_TTF_MAX_COMPONENTS 0x10000u

static bool ek_ttf_glyf_count(const ek_ttf_t *f, u32 glyph, u32 depth, u32 *points, u32 *contours, u32 *components) {
  u64 at, end;
  if (!ek_ttf_glyf_range(f, glyph, &at, &end)) return true;
  sp_mem_slice_t d = f->file;
  s32 nc = ek_ttf_rs16(d, at);
  if (nc > 0) {
    u64 ends = at + 10u;
    if (ends + 2u * (u64)nc + 2u > end) return false;
    *points += ek_ttf_r16(d, ends + 2u * (u64)(nc - 1)) + 1u;
    *contours += (u32)nc;
    return *points <= EK_TTF_MAX_POINTS;
  }
  if (nc == 0) return true;
  if (depth >= EK_TTF_MAX_DEPTH) return false;
  u64 c = at + 10u;
  for (bool more = true; more;) {
    if (c + 4u > end || ++*components > EK_TTF_MAX_COMPONENTS) return false;
    u32 flags = ek_ttf_r16(d, c), child = ek_ttf_r16(d, c + 2u);
    c += 4u + ((flags & 1u) ? 4u : 2u);
    c += (flags & 8u) ? 2u : (flags & 0x40u) ? 4u : (flags & 0x80u) ? 8u : 0u;
    if (c > end || !ek_ttf_glyf_count(f, child, depth + 1u, points, contours, components)) return false;
    more = (flags & 0x20u) != 0;
  }
  return *points <= EK_TTF_MAX_POINTS;
}

typedef struct {
  ek_ttf_pt_t *p;
  u8 *on;
  u32 *ends; // contour ends, inclusive, as indices into p
  u32 points, contours;
  ek_ttf_pt_t phantom[4]; // the outermost glyph's: left, right (advance), top, bottom (vertical advance)
} ek_ttf_glyf_t;

static bool ek_ttf_gvar_apply(const ek_ttf_t *f, u32 glyph, ek_ttf_pt_t *p, const u32 *ends, u32 points, u32 contours,
                              ek_arena_t *scratch);

// The four phantom points of a glyph: its horizontal origin and advance, vertical origin and advance (gvar varies them).
static void ek_ttf_phantoms(const ek_ttf_t *f, u32 glyph, s32 x_min, s32 y_max, ek_ttf_pt_t *ph) {
  f32 adv, lsb, vadv = 0.0f, tsb = 0.0f;
  ek_ttf_mtx(f, f->hmtx, f->long_hmetrics, glyph, &adv, &lsb);
  ek_ttf_mtx(f, f->vmtx, f->long_vmetrics, glyph, &vadv, &tsb);
  f32 left = (f32)x_min - lsb, top = (f32)y_max + tsb;
  ph[0] = (ek_ttf_pt_t){ left, 0.0f };
  ph[1] = (ek_ttf_pt_t){ left + adv, 0.0f };
  ph[2] = (ek_ttf_pt_t){ 0.0f, top };
  ph[3] = (ek_ttf_pt_t){ 0.0f, top - vadv };
}

// Decodes glyph into g's arrays from g->points / g->contours on; phantom gets its four phantom points.
static bool ek_ttf_glyf_decode(const ek_ttf_t *f, u32 glyph, u32 depth, ek_ttf_glyf_t *g, ek_ttf_pt_t *phantom,
                               ek_arena_t *scratch) {
  u64 at, end;
  bool has = ek_ttf_glyf_range(f, glyph, &at, &end);
  sp_mem_slice_t d = f->file;
  s32 nc = has ? ek_ttf_rs16(d, at) : 0;
  if (nc == 0) { // no outline (a space, perhaps hinted): only the phantom points vary
    ek_ttf_phantoms(f, glyph, has ? ek_ttf_rs16(d, at + 2u) : 0, has ? ek_ttf_rs16(d, at + 8u) : 0, phantom);
    if (f->varied) {
      ek_temp_t t = ek_temp_begin(scratch);
      ek_ttf_gvar_apply(f, glyph, phantom, NULL, 4, 0, scratch);
      ek_temp_end(t);
    }
    return true;
  }
  ek_ttf_phantoms(f, glyph, ek_ttf_rs16(d, at + 2u), ek_ttf_rs16(d, at + 8u), phantom);
  if (nc > 0) {
    u32 base = g->points, cbase = g->contours, prev = 0;
    u64 ends = at + 10u;
    for (u32 i = 0; i < (u32)nc; i++) {
      u32 e = ek_ttf_r16(d, ends + 2u * (u64)i);
      if (i && e <= prev) return false; // contours must hold a point each
      g->ends[cbase + i] = base + e;
      prev = e;
    }
    u32 n = prev + 1u;
    u64 p = ends + 2u * (u64)nc;
    p += 2u + ek_ttf_r16(d, p); // instructions
    u8 *on = g->on + base;
    for (u32 i = 0; i < n;) { // flags, with repeats
      if (p >= end) return false;
      u32 flag = ek_ttf_r8(d, p++), repeat = 0;
      if (flag & 8u) {
        if (p >= end) return false;
        repeat = ek_ttf_r8(d, p++);
      }
      for (u32 r = 0; r <= repeat && i < n; r++) on[i++] = (u8)flag;
    }
    s32 x = 0, y = 0;
    for (u32 i = 0; i < n; i++) {
      u32 flag = on[i];
      if (flag & 2u) {
        if (p >= end) return false;
        s32 dx = (s32)ek_ttf_r8(d, p++);
        x += (flag & 16u) ? dx : -dx;
      } else if (!(flag & 16u)) {
        if (p + 2u > end) return false;
        x += ek_ttf_rs16(d, p);
        p += 2u;
      }
      g->p[base + i].x = (f32)(s16)x; // stb's (and the format's) 16-bit wrap
    }
    for (u32 i = 0; i < n; i++) {
      u32 flag = on[i];
      if (flag & 4u) {
        if (p >= end) return false;
        s32 dy = (s32)ek_ttf_r8(d, p++);
        y += (flag & 32u) ? dy : -dy;
      } else if (!(flag & 32u)) {
        if (p + 2u > end) return false;
        y += ek_ttf_rs16(d, p);
        p += 2u;
      }
      g->p[base + i].y = (f32)(s16)y;
      on[i] = (u8)(on[i] & 1u);
    }
    if (f->varied) {
      // Deltas go to the points and the phantoms together: one array, the phantoms after the points.
      ek_temp_t t = ek_temp_begin(scratch);
      ek_ttf_pt_t *all = EK_PUSH_ARRAY_NO_ZERO(scratch, ek_ttf_pt_t, (u64)n + 4u);
      u32 *local_ends = EK_PUSH_ARRAY_NO_ZERO(scratch, u32, (u64)nc);
      EK_MEM_COPY(all, g->p + base, (u64)n * sizeof(ek_ttf_pt_t));
      EK_MEM_COPY(all + n, phantom, 4u * sizeof(ek_ttf_pt_t));
      for (u32 i = 0; i < (u32)nc; i++) local_ends[i] = g->ends[cbase + i] - base;
      ek_ttf_gvar_apply(f, glyph, all, local_ends, n + 4u, (u32)nc, scratch);
      EK_MEM_COPY(g->p + base, all, (u64)n * sizeof(ek_ttf_pt_t));
      EK_MEM_COPY(phantom, all + n, 4u * sizeof(ek_ttf_pt_t));
      ek_temp_end(t);
    }
    g->points += n;
    g->contours += (u32)nc;
    return true;
  }
  if (depth >= EK_TTF_MAX_DEPTH) return false;

  // A composite: first its components' records, so variations can move their offsets (one delta each).
  ek_temp_t t = ek_temp_begin(scratch);
  u32 count = 0;
  for (u64 c = at + 10u;;) {
    u32 flags = ek_ttf_r16(d, c);
    c += 4u + ((flags & 1u) ? 4u : 2u);
    c += (flags & 8u) ? 2u : (flags & 0x40u) ? 4u : (flags & 0x80u) ? 8u : 0u;
    count++;
    if (!(flags & 0x20u) || c > end) break;
  }
  ek_ttf_pt_t *offsets = EK_PUSH_ARRAY(scratch, ek_ttf_pt_t, (u64)count + 4u);
  u64 c = at + 10u;
  for (u32 i = 0; i < count; i++) {
    u32 flags = ek_ttf_r16(d, c);
    c += 4u;
    if (flags & 1u) {
      offsets[i] = (ek_ttf_pt_t){ (f32)ek_ttf_rs16(d, c), (f32)ek_ttf_rs16(d, c + 2u) };
      c += 4u;
    } else {
      offsets[i] = (ek_ttf_pt_t){ (f32)(s8)(u8)ek_ttf_r8(d, c), (f32)(s8)(u8)ek_ttf_r8(d, c + 1u) };
      c += 2u;
    }
    c += (flags & 8u) ? 2u : (flags & 0x40u) ? 4u : (flags & 0x80u) ? 8u : 0u;
  }
  EK_MEM_COPY(offsets + count, phantom, 4u * sizeof(ek_ttf_pt_t));
  if (f->varied) ek_ttf_gvar_apply(f, glyph, offsets, NULL, count + 4u, 0, scratch);
  EK_MEM_COPY(phantom, offsets + count, 4u * sizeof(ek_ttf_pt_t));

  u32 first = g->points;
  c = at + 10u;
  for (u32 i = 0; i < count; i++) {
    u32 flags = ek_ttf_r16(d, c), child = ek_ttf_r16(d, c + 2u);
    c += 4u;
    u32 arg1, arg2;
    if (flags & 1u) {
      arg1 = ek_ttf_r16(d, c), arg2 = ek_ttf_r16(d, c + 2u);
      c += 4u;
    } else {
      arg1 = ek_ttf_r8(d, c), arg2 = ek_ttf_r8(d, c + 1u);
      c += 2u;
    }
    f32 m[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
    if (flags & 8u) {
      m[0] = m[3] = (f32)ek_ttf_rs16(d, c) / 16384.0f;
      c += 2u;
    } else if (flags & 0x40u) {
      m[0] = (f32)ek_ttf_rs16(d, c) / 16384.0f;
      m[3] = (f32)ek_ttf_rs16(d, c + 2u) / 16384.0f;
      c += 4u;
    } else if (flags & 0x80u) {
      m[0] = (f32)ek_ttf_rs16(d, c) / 16384.0f;
      m[1] = (f32)ek_ttf_rs16(d, c + 2u) / 16384.0f;
      m[2] = (f32)ek_ttf_rs16(d, c + 4u) / 16384.0f;
      m[3] = (f32)ek_ttf_rs16(d, c + 6u) / 16384.0f;
      c += 8u;
    }
    u32 start = g->points;
    ek_ttf_pt_t child_phantom[4];
    if (!ek_ttf_glyf_decode(f, child, depth + 1u, g, child_phantom, scratch)) {
      ek_temp_end(t);
      return false;
    }
    if (flags & 0x200u) EK_MEM_COPY(phantom, child_phantom, sizeof(child_phantom)); // USE_MY_METRICS
    for (u32 k = start; k < g->points; k++) {
      ek_ttf_pt_t q = g->p[k];
      g->p[k] = (ek_ttf_pt_t){ m[0] * q.x + m[2] * q.y, m[1] * q.x + m[3] * q.y };
    }
    ek_ttf_pt_t off;
    if (flags & 2u) { // ARGS_ARE_XY_VALUES
      off = offsets[i];
      if ((flags & 0x800u) && !(flags & 0x1000u)) { // SCALED_COMPONENT_OFFSET, not UNSCALED: as stb_truetype
        off.x *= ek_sqrtf(m[0] * m[0] + m[1] * m[1]);
        off.y *= ek_sqrtf(m[2] * m[2] + m[3] * m[3]);
      }
    } else { // point matching: the parent's point arg1 meets the child's point arg2
      if (first + arg1 >= start || start + arg2 >= g->points) {
        ek_temp_end(t);
        return false;
      }
      ek_ttf_pt_t a = g->p[first + arg1], b = g->p[start + arg2];
      off = (ek_ttf_pt_t){ a.x - b.x, a.y - b.y };
    }
    for (u32 k = start; k < g->points; k++) g->p[k].x += off.x, g->p[k].y += off.y;
  }
  ek_temp_end(t);
  return true;
}

static ek_err_t ek_ttf_glyf_points(const ek_ttf_t *f, u32 glyph, ek_arena_t *scratch, ek_ttf_glyf_t *g) {
  *g = (ek_ttf_glyf_t){ 0 };
  u32 points = 0, contours = 0, components = 0;
  if (!ek_ttf_glyf_count(f, glyph, 0, &points, &contours, &components)) return EK_ERR_INVALID_DATA;
  g->p = EK_PUSH_ARRAY_NO_ZERO(scratch, ek_ttf_pt_t, (u64)points + 1u);
  g->on = EK_PUSH_ARRAY(scratch, u8, (u64)points + 1u);
  g->ends = EK_PUSH_ARRAY(scratch, u32, (u64)contours + 1u);
  if (!ek_ttf_glyf_decode(f, glyph, 0, g, g->phantom, scratch) || g->points != points || g->contours != contours) {
    return EK_ERR_INVALID_DATA;
  }
  return EK_OK;
}

static inline ek_ttf_vertex_t ek_ttf_vtx(ek_ttf_op_t op, ek_ttf_pt_t p, ek_ttf_pt_t c) {
  return (ek_ttf_vertex_t){ .op = (u32)op, .x = p.x, .y = p.y, .cx = c.x, .cy = c.y };
}

static inline ek_ttf_pt_t ek_ttf_mid(ek_ttf_pt_t a, ek_ttf_pt_t b) {
  return (ek_ttf_pt_t){ (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f };
}

// The contours as stb_truetype walks them; v has room for points + 2 * contours.
static u32 ek_ttf_glyf_contours(const ek_ttf_glyf_t *g, ek_ttf_vertex_t *v) {
  u32 n = 0, s = 0;
  const ek_ttf_pt_t zero = { 0.0f, 0.0f };
  for (u32 c = 0; c < g->contours; c++) {
    u32 e = g->ends[c], i = s;
    const ek_ttf_pt_t *p = g->p;
    bool start_off = !g->on[s] && s < e, was_off = false;
    ek_ttf_pt_t start, start_ctrl = zero, ctrl = zero;
    if (start_off) {
      start_ctrl = p[s];
      if (!g->on[s + 1]) {
        start = ek_ttf_mid(p[s], p[s + 1]);
      } else {
        start = p[s + 1];
        i++;
      }
    } else {
      start = p[s];
    }
    v[n++] = ek_ttf_vtx(EK_TTF_MOVE, start, zero);
    for (i++; i <= e; i++) {
      if (!g->on[i]) {
        if (was_off) v[n++] = ek_ttf_vtx(EK_TTF_QUAD, ek_ttf_mid(ctrl, p[i]), ctrl);
        ctrl = p[i];
        was_off = true;
      } else {
        v[n++] = was_off ? ek_ttf_vtx(EK_TTF_QUAD, p[i], ctrl) : ek_ttf_vtx(EK_TTF_LINE, p[i], zero);
        was_off = false;
      }
    }
    if (start_off) {
      if (was_off) v[n++] = ek_ttf_vtx(EK_TTF_QUAD, ek_ttf_mid(ctrl, start_ctrl), ctrl);
      v[n++] = ek_ttf_vtx(EK_TTF_QUAD, start, start_ctrl);
    } else {
      v[n++] = was_off ? ek_ttf_vtx(EK_TTF_QUAD, start, ctrl) : ek_ttf_vtx(EK_TTF_LINE, start, zero);
    }
    s = e + 1u;
  }
  return n;
}

static ek_err_t ek_ttf_cff_outline(const ek_ttf_t *f, u32 glyph, ek_arena_t *arena, ek_ttf_outline_t *out);

ek_err_t ek_ttf_outline(const ek_ttf_t *f, u32 glyph, ek_arena_t *arena, ek_ttf_outline_t *out) {
  *out = (ek_ttf_outline_t){ 0 };
  if (glyph >= f->glyph_count) return EK_OK;
  if (!ek_ttf_has_glyf(f)) return ek_ttf_cff_outline(f, glyph, arena, out);
  ek_temp_t t = ek_scratch_begin(arena);
  ek_ttf_glyf_t g;
  ek_err_t err = ek_ttf_glyf_points(f, glyph, t.arena, &g);
  if (err == EK_OK && g.contours) {
    u64 cap = (u64)g.points + 2u * (u64)g.contours;
    ek_ttf_vertex_t *v = ek_arena_try_push(arena, cap * sizeof(ek_ttf_vertex_t), 16, false);
    if (!v) {
      err = EK_ERR_OUT_OF_MEMORY;
    } else {
      u32 n = ek_ttf_glyf_contours(&g, v);
      ek_arena_pop_to(arena, ek_arena_pos(arena) - (cap - n) * sizeof(ek_ttf_vertex_t));
      *out = (ek_ttf_outline_t){ v, n };
    }
  }
  ek_temp_end(t);
  return err;
}

// A TrueType glyph's varied metrics without HVAR / VVAR: from its phantom points (gvar varies them with the outline).
// The advance is the distance between the phantoms, the side bearing the outline's edge from the origin; as deltas
// from the same reading at the default instance (so a composite's USE_MY_METRICS can't disagree with hmtx).
static bool ek_ttf_phantom_read(const ek_ttf_t *f, u32 glyph, bool vertical, f32 *advance, f32 *bearing) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_ttf_glyf_t g;
  bool ok = ek_ttf_glyf_points(f, glyph, t.arena, &g) == EK_OK;
  if (ok) {
    const ek_ttf_pt_t *ph = g.phantom;
    f32 edge = 0.0f; // xMin, or yMax for the vertical side bearing
    for (u32 i = 0; i < g.points; i++) {
      f32 v = vertical ? g.p[i].y : g.p[i].x;
      edge = i == 0 ? v : vertical ? EK_MAX(edge, v) : EK_MIN(edge, v);
    }
    *advance = vertical ? ph[2].y - ph[3].y : ph[1].x - ph[0].x;
    *bearing = !g.points ? 0.0f : vertical ? ph[2].y - edge : edge - ph[0].x;
  }
  ek_temp_end(t);
  return ok;
}

static bool ek_ttf_phantom_metrics(const ek_ttf_t *f, u32 glyph, bool vertical, f32 *advance, f32 *bearing) {
  if (!ek_ttf_has_glyf(f) || !f->gvar.length) return false;
  ek_ttf_t plain = *f;
  plain.varied = false;
  f32 a0, b0, a1, b1;
  if (!ek_ttf_phantom_read(&plain, glyph, vertical, &a0, &b0) || !ek_ttf_phantom_read(f, glyph, vertical, &a1, &b1)) {
    return false;
  }
  *advance = a1 - a0;
  *bearing = b1 - b0;
  return true;
}

// -------------------------------------------------------------------------------------------------------------------
// Boxes.

static bool ek_ttf_outline_box(const ek_ttf_t *f, u32 glyph, ek_ttf_box_t *out) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_ttf_outline_t o;
  bool ok = ek_ttf_outline(f, glyph, t.arena, &o) == EK_OK && o.count > 0;
  if (ok) {
    ek_ttf_box_t b = { 1e30f, 1e30f, -1e30f, -1e30f };
    for (u32 i = 0; i < o.count; i++) {
      const ek_ttf_vertex_t *v = &o.v[i];
      b.x0 = EK_MIN(b.x0, v->x), b.y0 = EK_MIN(b.y0, v->y), b.x1 = EK_MAX(b.x1, v->x), b.y1 = EK_MAX(b.y1, v->y);
      if (v->op >= EK_TTF_QUAD) {
        b.x0 = EK_MIN(b.x0, v->cx), b.y0 = EK_MIN(b.y0, v->cy), b.x1 = EK_MAX(b.x1, v->cx), b.y1 = EK_MAX(b.y1, v->cy);
      }
      if (v->op == EK_TTF_CUBIC) {
        b.x0 = EK_MIN(b.x0, v->cx1), b.y0 = EK_MIN(b.y0, v->cy1), b.x1 = EK_MAX(b.x1, v->cx1), b.y1 = EK_MAX(b.y1, v->cy1);
      }
    }
    *out = b;
  }
  ek_temp_end(t);
  return ok;
}

bool ek_ttf_glyph_box(const ek_ttf_t *f, u32 glyph, ek_ttf_box_t *out) {
  *out = (ek_ttf_box_t){ 0 };
  if (glyph >= f->glyph_count) return false;
  if (ek_ttf_has_glyf(f) && !f->varied) { // the box glyf stores
    u64 at, end;
    if (!ek_ttf_glyf_range(f, glyph, &at, &end)) return false;
    sp_mem_slice_t d = f->file;
    *out = (ek_ttf_box_t){ (f32)ek_ttf_rs16(d, at + 2u), (f32)ek_ttf_rs16(d, at + 4u), (f32)ek_ttf_rs16(d, at + 6u),
                           (f32)ek_ttf_rs16(d, at + 8u) };
    return true;
  }
  return ek_ttf_outline_box(f, glyph, out);
}

bool ek_ttf_glyph_empty(const ek_ttf_t *f, u32 glyph) {
  if (glyph >= f->glyph_count) return true;
  if (ek_ttf_has_glyf(f)) {
    u64 at, end;
    return !ek_ttf_glyf_range(f, glyph, &at, &end) || ek_ttf_rs16(f->file, at) == 0;
  }
  ek_ttf_box_t b;
  return !ek_ttf_outline_box(f, glyph, &b);
}

// -------------------------------------------------------------------------------------------------------------------
// Kerning, as stb_truetype reads it: GPOS pair adjustments first (any lookup of type 2, or 9 holding type 2; value
// formats 4 and 68 only, the first subtable that covers the left glyph decides), then the kern table's first
// subtable when it is horizontal format 0.

static s32 ek_ttf_coverage(sp_mem_slice_t d, u64 cov, u32 glyph) {
  u32 format = ek_ttf_r16(d, cov), n = ek_ttf_r16(d, cov + 2u), lo = 0, hi = n;
  if (format == 1) {
    while (lo < hi) {
      u32 mid = (lo + hi) / 2u, g = ek_ttf_r16(d, cov + 4u + 2u * (u64)mid);
      if (g < glyph) lo = mid + 1u;
      else if (g > glyph) hi = mid;
      else return (s32)mid;
    }
  } else if (format == 2) {
    while (lo < hi) {
      u32 mid = (lo + hi) / 2u;
      u64 r = cov + 4u + 6u * (u64)mid;
      u32 a = ek_ttf_r16(d, r), b = ek_ttf_r16(d, r + 2u);
      if (glyph < a) hi = mid;
      else if (glyph > b) lo = mid + 1u;
      else return (s32)(ek_ttf_r16(d, r + 4u) + glyph - a);
    }
  }
  return -1;
}

static s32 ek_ttf_class(sp_mem_slice_t d, u64 t, u32 glyph) {
  u32 format = ek_ttf_r16(d, t);
  if (format == 1) {
    u32 first = ek_ttf_r16(d, t + 2u), count = ek_ttf_r16(d, t + 4u);
    return glyph >= first && glyph - first < count ? (s32)ek_ttf_r16(d, t + 6u + 2u * (u64)(glyph - first)) : 0;
  }
  if (format == 2) {
    u32 n = ek_ttf_r16(d, t + 2u), lo = 0, hi = n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2u;
      u64 r = t + 4u + 6u * (u64)mid;
      u32 a = ek_ttf_r16(d, r), b = ek_ttf_r16(d, r + 2u);
      if (glyph < a) hi = mid;
      else if (glyph > b) lo = mid + 1u;
      else return (s32)ek_ttf_r16(d, r + 4u);
    }
    return 0;
  }
  return -1;
}

static s32 ek_ttf_gpos_kern(const ek_ttf_t *f, u32 left, u32 right) {
  sp_mem_slice_t d = f->file;
  u64 gpos = f->gpos.offset;
  if (f->gpos.length < 10 || ek_ttf_r16(d, gpos) != 1 || ek_ttf_r16(d, gpos + 2u) > 1) return 0;
  u64 list = gpos + ek_ttf_r16(d, gpos + 8u);
  u32 lookups = ek_ttf_r16(d, list);
  for (u32 i = 0; i < lookups; i++) {
    u64 lookup = list + ek_ttf_r16(d, list + 2u + 2u * (u64)i);
    u32 type = ek_ttf_r16(d, lookup), subtables = ek_ttf_r16(d, lookup + 4u);
    if (type != 2 && type != 9) continue;
    for (u32 s = 0; s < subtables; s++) {
      u64 t = lookup + ek_ttf_r16(d, lookup + 6u + 2u * (u64)s);
      if (type == 9) {
        if (ek_ttf_r16(d, t) != 1 || ek_ttf_r16(d, t + 2u) != 2) continue;
        t += ek_ttf_r32(d, t + 4u);
      }
      u32 format = ek_ttf_r16(d, t);
      s32 index = ek_ttf_coverage(d, t + ek_ttf_r16(d, t + 2u), left);
      if (index < 0) continue;
      u32 vf1 = ek_ttf_r16(d, t + 4u), vf2 = ek_ttf_r16(d, t + 6u);
      if (format != 1 && format != 2) return 0;
      if ((vf1 != 4 && vf1 != 68) || vf2 != 0) return 0;
      u32 size = vf1 == 68 ? 4u : 2u;
      if (format == 1) {
        u32 sets = ek_ttf_r16(d, t + 8u);
        if ((u32)index >= sets) return 0;
        u64 set = t + ek_ttf_r16(d, t + 10u + 2u * (u64)index);
        u32 n = ek_ttf_r16(d, set), lo = 0, hi = n;
        while (lo < hi) {
          u32 mid = (lo + hi) / 2u;
          u64 rec = set + 2u + (2u + size) * (u64)mid;
          u32 second = ek_ttf_r16(d, rec);
          if (second < right) lo = mid + 1u;
          else if (second > right) hi = mid;
          else return ek_ttf_rs16(d, rec + 2u);
        }
        continue; // not in this pair set: the next subtable may have it
      }
      s32 c1 = ek_ttf_class(d, t + ek_ttf_r16(d, t + 8u), left), c2 = ek_ttf_class(d, t + ek_ttf_r16(d, t + 10u), right);
      u32 n1 = ek_ttf_r16(d, t + 12u), n2 = ek_ttf_r16(d, t + 14u);
      if (c1 < 0 || (u32)c1 >= n1 || c2 < 0 || (u32)c2 >= n2) return 0;
      return ek_ttf_rs16(d, t + 16u + size * ((u64)c1 * n2 + (u64)c2));
    }
  }
  return 0;
}

// The kern table's first subtable, if horizontal format 0 (coverage 1): its pairs' count and where they start.
static u32 ek_ttf_kern_pairs(const ek_ttf_t *f, u64 *pairs) {
  sp_mem_slice_t d = f->file;
  u64 k = f->kern.offset;
  if (f->kern.length < 18 || ek_ttf_r16(d, k + 2u) < 1 || ek_ttf_r16(d, k + 8u) != 1) return 0;
  *pairs = k + 18u;
  return (u32)EK_MIN((u64)ek_ttf_r16(d, k + 10u), (ek_ttf_end(f->kern) - *pairs) / 6u);
}

s32 ek_ttf_kern(const ek_ttf_t *f, u32 left, u32 right) {
  s32 k = f->gpos.length ? ek_ttf_gpos_kern(f, left, right) : 0;
  if (k || !f->kern.length) return k;
  u64 pairs;
  u32 n = ek_ttf_kern_pairs(f, &pairs), lo = 0, hi = n, needle = left << 16 | (right & 0xFFFFu);
  while (lo < hi) {
    u32 mid = (lo + hi) / 2u, straw = ek_ttf_r32(f->file, pairs + 6u * (u64)mid);
    if (straw < needle) lo = mid + 1u;
    else if (straw > needle) hi = mid;
    else return ek_ttf_rs16(f->file, pairs + 6u * (u64)mid + 4u);
  }
  return 0;
}

u32 ek_ttf_kern_table(const ek_ttf_t *f, ek_ttf_kern_pair_t *out, u32 cap) {
  if (!f->kern.length) return 0;
  u64 pairs;
  u32 n = ek_ttf_kern_pairs(f, &pairs);
  for (u32 i = 0; i < n && i < cap; i++) {
    u64 p = pairs + 6u * (u64)i;
    out[i] = (ek_ttf_kern_pair_t){ ek_ttf_r16(f->file, p), ek_ttf_r16(f->file, p + 2u), ek_ttf_rs16(f->file, p + 4u) };
  }
  return n;
}

// -------------------------------------------------------------------------------------------------------------------
// Names.

static u32 ek_ttf_names_in(sp_mem_slice_t d, ek_ttf_range_t name) {
  if (name.length < 6) return 0;
  return (u32)EK_MIN((u64)ek_ttf_r16(d, name.offset + 2u), (name.length - 6u) / 12u);
}

static sp_mem_slice_t ek_ttf_name_string(sp_mem_slice_t d, ek_ttf_range_t name, u32 index) {
  u64 rec = (u64)name.offset + 6u + 12u * (u64)index;
  u64 at = (u64)name.offset + ek_ttf_r16(d, name.offset + 4u) + ek_ttf_r16(d, rec + 10u);
  u32 len = ek_ttf_r16(d, rec + 8u);
  if (at + len > ek_ttf_end(name)) return (sp_mem_slice_t){ 0 };
  return (sp_mem_slice_t){ .data = d.data + at, .len = len };
}

u32 ek_ttf_name_count(const ek_ttf_t *f) {
  return ek_ttf_names_in(f->file, f->name);
}

ek_ttf_name_t ek_ttf_name_at(const ek_ttf_t *f, u32 index) {
  if (index >= ek_ttf_name_count(f)) return (ek_ttf_name_t){ 0 };
  u64 rec = (u64)f->name.offset + 6u + 12u * (u64)index;
  sp_mem_slice_t d = f->file;
  return (ek_ttf_name_t){ (u16)ek_ttf_r16(d, rec), (u16)ek_ttf_r16(d, rec + 2u), (u16)ek_ttf_r16(d, rec + 4u),
                          (u16)ek_ttf_r16(d, rec + 6u) };
}

sp_mem_slice_t ek_ttf_name(const ek_ttf_t *f, u32 platform, u32 encoding, u32 language, u32 name_id) {
  u32 n = ek_ttf_name_count(f);
  for (u32 i = 0; i < n; i++) {
    ek_ttf_name_t r = ek_ttf_name_at(f, i);
    if (r.platform == platform && r.encoding == encoding && r.language == language && r.name_id == name_id) {
      return ek_ttf_name_string(f->file, f->name, i);
    }
  }
  return (sp_mem_slice_t){ 0 };
}

// UTF-8 of one codepoint into out at *n (cap including room for the NUL): false when it doesn't fit.
static bool ek_ttf_put_utf8(c8 *out, u32 cap, u32 *n, u32 c) {
  u32 len = c < 0x80u ? 1u : c < 0x800u ? 2u : c < 0x10000u ? 3u : 4u;
  if (*n + len + 1u > cap) return false;
  c8 *o = out + *n;
  if (len == 1) o[0] = (c8)c;
  else if (len == 2) o[0] = (c8)(0xC0u | c >> 6), o[1] = (c8)(0x80u | (c & 0x3Fu));
  else if (len == 3) o[0] = (c8)(0xE0u | c >> 12), o[1] = (c8)(0x80u | (c >> 6 & 0x3Fu)), o[2] = (c8)(0x80u | (c & 0x3Fu));
  else {
    o[0] = (c8)(0xF0u | c >> 18), o[1] = (c8)(0x80u | (c >> 12 & 0x3Fu));
    o[2] = (c8)(0x80u | (c >> 6 & 0x3Fu)), o[3] = (c8)(0x80u | (c & 0x3Fu));
  }
  *n += len;
  return true;
}

// The next codepoint of UTF-16BE s at *i (unpaired surrogates as U+FFFD).
static u32 ek_ttf_utf16_next(sp_mem_slice_t s, u64 *i) {
  u32 c = ek_ttf_r16(s, *i);
  *i += 2u;
  if (c >= 0xD800u && c < 0xDC00u) {
    u32 lo = *i + 2u <= s.len ? ek_ttf_r16(s, *i) : 0u;
    if (lo >= 0xDC00u && lo < 0xE000u) {
      *i += 2u;
      return 0x10000u + ((c - 0xD800u) << 10) + (lo - 0xDC00u);
    }
    return 0xFFFDu;
  }
  return c >= 0xDC00u && c < 0xE000u ? 0xFFFDu : c;
}

// Mac Roman's upper half, as Unicode.
static const u16 ek_ttf_mac_roman[128] = {
  0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9,
  0x00E8, 0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9,
  0x00FB, 0x00FC, 0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8,
  0x2260, 0x00C6, 0x00D8, 0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA,
  0x00BA, 0x03A9, 0x00E6, 0x00F8, 0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0,
  0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153, 0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178,
  0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02, 0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB,
  0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4, 0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC,
  0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};

u32 ek_ttf_name_default(const ek_ttf_t *f, c8 *out, u32 cap) {
  if (cap) out[0] = 0;
  u32 count = ek_ttf_name_count(f);
  for (u32 i = 0; i < count; i++) {
    ek_ttf_name_t r = ek_ttf_name_at(f, i);
    if (r.name_id != 4) continue;
    if (!(r.platform == 1 && r.language == 0) && !(r.platform == 3 && r.language == 0x409)) continue;
    sp_mem_slice_t s = ek_ttf_name_string(f->file, f->name, i);
    u32 n = 0;
    if (r.platform == 3) {
      for (u64 k = 0; k + 2u <= s.len;) {
        if (!ek_ttf_put_utf8(out, cap, &n, ek_ttf_utf16_next(s, &k))) break;
      }
    } else {
      for (u64 k = 0; k < s.len; k++) {
        u32 b = s.data[k];
        if (!ek_ttf_put_utf8(out, cap, &n, b < 0x80u ? b : ek_ttf_mac_roman[b - 0x80u])) break;
      }
    }
    if (cap) out[n] = 0;
    return n;
  }
  return 0;
}

// stb_truetype's prefix comparison: how much of name (UTF-8) the UTF-16BE string s matches whole, or -1.
static s64 ek_ttf_match_prefix(sp_str_t name, sp_mem_slice_t s) {
  u64 i = 0;
  for (u64 k = 0; k + 2u <= s.len;) {
    u32 c = ek_ttf_utf16_next(s, &k);
    c8 buf[5];
    u32 n = 0;
    ek_ttf_put_utf8(buf, sizeof(buf), &n, c);
    if (i + n > name.len || !EK_MEM_EQ(name.data + i, buf, n)) return -1;
    i += n;
  }
  return (s64)i;
}

static bool ek_ttf_match_pair(const ek_ttf_t *f, sp_str_t name, u32 target, s32 next) {
  u32 count = ek_ttf_name_count(f);
  for (u32 i = 0; i < count; i++) {
    ek_ttf_name_t r = ek_ttf_name_at(f, i);
    if (r.name_id != target) continue;
    if (!(r.platform == 0 || (r.platform == 3 && (r.encoding == 1 || r.encoding == 10)))) continue;
    s64 matched = ek_ttf_match_prefix(name, ek_ttf_name_string(f->file, f->name, i));
    if (matched < 0) continue;
    ek_ttf_name_t after = ek_ttf_name_at(f, i + 1u);
    if (i + 1u < count && next >= 0 && after.name_id == (u32)next && after.platform == r.platform &&
        after.encoding == r.encoding && after.language == r.language) {
      sp_mem_slice_t s = ek_ttf_name_string(f->file, f->name, i + 1u);
      if (!s.len) {
        if ((u64)matched == name.len) return true;
      } else if ((u64)matched < name.len && name.data[matched] == ' ') {
        sp_str_t rest = { .data = name.data + matched + 1, .len = name.len - (u32)matched - 1u };
        if (ek_ttf_match_prefix(rest, s) == (s64)rest.len) return true;
      }
    } else if ((u64)matched == name.len) {
      return true;
    }
  }
  return false;
}

s32 ek_ttf_find(sp_mem_slice_t file, sp_str_t name, u32 style) {
  u32 n = ek_ttf_count(file);
  for (u32 i = 0; i < n; i++) {
    u32 start;
    if (!ek_ttf_start(file, i, &start)) continue;
    // Names and head are read straight from the directory: the font need not open whole to be found.
    ek_ttf_t f = { .file = file, .start = start };
    f.name = ek_ttf_find_range(file, start, EK_TTF_TAG('n', 'a', 'm', 'e'));
    if (style) {
      ek_ttf_range_t head = ek_ttf_find_range(file, start, EK_TTF_TAG('h', 'e', 'a', 'd'));
      if ((ek_ttf_r16(file, (u64)head.offset + 44u) & 7u) != (style & 7u)) continue;
    }
    if (!f.name.length) continue;
    bool hit = style ? ek_ttf_match_pair(&f, name, 16, -1) || ek_ttf_match_pair(&f, name, 1, -1) ||
                           ek_ttf_match_pair(&f, name, 3, -1)
                     : ek_ttf_match_pair(&f, name, 16, 17) || ek_ttf_match_pair(&f, name, 1, 2) ||
                           ek_ttf_match_pair(&f, name, 3, -1);
    if (hit) return (s32)i;
  }
  return -1;
}

// -------------------------------------------------------------------------------------------------------------------
// SVG glyph documents: records (first glyph, last glyph, offset, length) from the document list.

sp_mem_slice_t ek_ttf_svg(const ek_ttf_t *f, u32 glyph) {
  if (!f->svg_docs) return (sp_mem_slice_t){ 0 };
  sp_mem_slice_t d = f->file;
  u64 list = f->svg_docs, end = ek_ttf_end(f->svg);
  u32 n = ek_ttf_r16(d, list);
  for (u32 i = 0; i < n && list + 2u + 12u * (u64)(i + 1u) <= end; i++) {
    u64 rec = list + 2u + 12u * (u64)i;
    if (glyph < ek_ttf_r16(d, rec) || glyph > ek_ttf_r16(d, rec + 2u)) continue;
    u64 at = list + ek_ttf_r32(d, rec + 4u);
    u32 len = ek_ttf_r32(d, rec + 8u);
    if (at + len > end) return (sp_mem_slice_t){ 0 };
    return (sp_mem_slice_t){ .data = d.data + at, .len = len };
  }
  return (sp_mem_slice_t){ 0 };
}
