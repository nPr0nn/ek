// Text: fonts, per-lane shaping with a cache, layout (ek_text.h). The two
// vendored libraries sit behind ek_truetype.c (outlines, metrics) and
// ek_kb.c (shaping); nothing here includes them.

#define EK_TEXT_FONT_RESERVE EK_MB(256)  // a font's arena: its file and kb's tables (address space only)
#define EK_TEXT_LANE_RESERVE EK_MB(512)  // a lane's: shapers and the cache
#define EK_TEXT_SHAPER_BYTES EK_MB(1)    // a lane's first shaper; doubles when a string needs more
#define EK_TEXT_SHAPER_MAX EK_MB(64)
#define EK_TEXT_CACHE_ENTRIES 8192u      // shaped strings a lane remembers (a power of two): a UI full of labels
#define EK_TEXT_CACHE_PROBES 8u
#define EK_TEXT_CACHE_BYTES EK_MB(2)     // and the ring their glyphs live in

typedef struct {
  ek_arena_t *arena; // NULL: a free slot
  u8 *data;
  u64 size;
  ek_tt_font_t *tt;
  ek_kb_font_t *kb;
  ek_font_info_t info;
  f32 scale;         // 1 / units per em
  ek_font_h fallbacks[EK_TEXT_MAX_FALLBACKS];
  u32 fallback_count;
} ek_text_font_t;

// A shaped string in the lane's ring: [text][glyphs][runs], from start.
typedef struct {
  u64 hash;
  u64 start; // ring position (absolute: bytes ever written before it); 0 with size 0: empty
  u32 size;
  u32 text_len, glyph_count, run_count;
} ek_text_cache_entry_t;

typedef struct {
  ek_arena_t *arena;
  ek_kb_shaper_t *shaper;
  u64 epoch;         // t->epoch the shaper's font stack was pushed under
  ek_text_cache_entry_t *entries;
  u8 *ring;
  u64 head;          // absolute end of the last write
  ek_arena_t *big;   // results too large for the ring, kept until the lane's next shape
  ek_text_cache_stats_t stats;
} ek_text_lane_t;

struct ek_text {
  ek_arena_t *arena;
  ek_pool_t font_pool;
  ek_text_font_t fonts[EK_TEXT_MAX_FONTS];
  // Bumps whenever a font comes or goes or a chain changes: cache keys and
  // shaper stacks made before it are stale.
  u64 epoch;
  sp_atomic_s32_t lanes_lock; // ek_text_lock
  ek_text_lane_t *lanes[EK_LANE_MAX]; // made by each lane at its first shape
};

// A spin lock on sp's atomics (sp_spin_lock's wait loop reads without one,
// which ThreadSanitizer reports). Held for an arena creation, rarely.
static void ek_text_lock(sp_atomic_s32_t *lock) {
  while (!sp_atomic_s32_cas(lock, 0, 1, SP_ATOMIC_ACQUIRE)) {
    while (sp_atomic_s32_load(lock, SP_ATOMIC_RELAXED)) sp_spin_pause();
  }
}

static void ek_text_unlock(sp_atomic_s32_t *lock) {
  sp_atomic_s32_store(lock, 0, SP_ATOMIC_RELEASE);
}

ek_text_t *ek_text_create(ek_arena_t *arena) {
  ek_text_t *t = EK_PUSH(arena, ek_text_t);
  t->arena = arena;
  ek_pool_init(&t->font_pool, arena, EK_TEXT_MAX_FONTS);
  t->epoch = 1;
  return t;
}

void ek_text_destroy(ek_text_t *t) {
  if (!t) return;
  for (u32 i = 0; i < EK_TEXT_MAX_FONTS; i++) {
    if (t->fonts[i].arena) ek_arena_destroy(t->fonts[i].arena);
  }
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    if (!t->lanes[i]) continue;
    ek_arena_destroy(t->lanes[i]->big);
    ek_arena_destroy(t->lanes[i]->arena); // the lane record lives in it
  }
  *t = (ek_text_t){0};
}

static ek_text_font_t *ek_text_font(ek_text_t *t, ek_font_h font) {
  return ek_pool_alive(&t->font_pool, font.v) ? &t->fonts[ek_handle_index(font.v)] : NULL;
}

ek_font_h ek_text_font_load(ek_text_t *t, sp_mem_slice_t file, sp_str_t name) {
  u32 handle = ek_pool_alloc(&t->font_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "text", "{}: too many fonts ({} at once)", sp_fmt_str(name), sp_fmt_uint(EK_TEXT_MAX_FONTS));
    return (ek_font_h){0};
  }
  ek_text_font_t *f = &t->fonts[ek_handle_index(handle)];
  *f = (ek_text_font_t){0};
  f->arena = ek_arena_create(EK_TEXT_FONT_RESERVE);
  if (!f->arena) {
    ek_pool_free(&t->font_pool, handle);
    return (ek_font_h){0};
  }
  f->data = ek_arena_push(f->arena, file.len ? file.len : 1u, 16);
  if (file.len) EK_MEM_COPY(f->data, file.data, file.len);
  f->size = file.len;
  f->tt = ek_tt_open(f->arena, f->data, f->size, &f->info);
  f->kb = f->tt ? ek_kb_font_open(f->arena, f->data, f->size) : NULL;
  if (!f->kb) {
    EK_LOG(EK_LOG_ERROR, "text", "{}: not a font ({} bytes)", sp_fmt_str(name), sp_fmt_uint(file.len));
    ek_arena_destroy(f->arena);
    *f = (ek_text_font_t){0};
    ek_pool_free(&t->font_pool, handle);
    return (ek_font_h){0};
  }
  f->scale = 1.0f / f->info.units_per_em;
  t->epoch++;
  EK_LOG(EK_LOG_DEBUG, "text", "{}: {} glyphs, {} units per em", sp_fmt_str(name), sp_fmt_uint(f->info.glyph_count),
         sp_fmt_uint((u64)f->info.units_per_em));
  return (ek_font_h){ handle };
}

void ek_text_font_unload(ek_text_t *t, ek_font_h font) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f) return;
  ek_arena_destroy(f->arena);
  *f = (ek_text_font_t){0};
  ek_pool_free(&t->font_pool, font.v);
  t->epoch++; // shapers drop their stacks (which point into the font) before shaping again
}

bool ek_text_font_alive(ek_text_t *t, ek_font_h font) {
  return ek_text_font(t, font) != NULL;
}

ek_font_info_t ek_text_font_info(ek_text_t *t, ek_font_h font) {
  ek_text_font_t *f = ek_text_font(t, font);
  return f ? f->info : (ek_font_info_t){0};
}

bool ek_text_font_add_fallback(ek_text_t *t, ek_font_h font, ek_font_h fallback) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f || !ek_text_font(t, fallback) || font.v == fallback.v || f->fallback_count == EK_TEXT_MAX_FALLBACKS) return false;
  f->fallbacks[f->fallback_count++] = fallback;
  t->epoch++;
  return true;
}

u32 ek_text_font_chain(ek_text_t *t, ek_font_h font, ek_font_h chain[1 + EK_TEXT_MAX_FALLBACKS]) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f) return 0;
  u32 n = 0;
  chain[n++] = font;
  for (u32 i = 0; i < f->fallback_count; i++) {
    if (ek_text_font(t, f->fallbacks[i])) chain[n++] = f->fallbacks[i]; // unloaded fallbacks drop out
  }
  return n;
}

u32 ek_text_glyph_index(ek_text_t *t, ek_font_h font, u32 codepoint) {
  ek_text_font_t *f = ek_text_font(t, font);
  return f ? ek_tt_glyph_index(f->tt, codepoint) : 0u;
}

bool ek_text_glyph_metrics(ek_text_t *t, ek_font_h font, u32 glyph, ek_glyph_metrics_t *out) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f) {
    *out = (ek_glyph_metrics_t){0};
    return false;
  }
  return ek_tt_glyph_metrics(f->tt, glyph, out);
}

bool ek_text_math_constants(ek_text_t *t, ek_font_h font, ek_latex_constants_t *out) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f || !f->tt->math_consts.present) {
    *out = (ek_latex_constants_t){0};
    return false;
  }
  *out = f->tt->math_consts;
  return true;
}

f32 ek_text_math_italic_corr(ek_text_t *t, ek_font_h font, u32 glyph) {
  ek_text_font_t *f = ek_text_font(t, font);
  return f ? ek_tt_math_italic_corr(f->tt, glyph) : 0.0f;
}

bool ek_text_math_accent_x(ek_text_t *t, ek_font_h font, u32 glyph, f32 *out_x) {
  ek_text_font_t *f = ek_text_font(t, font);
  return f ? ek_tt_math_accent_x(f->tt, glyph, out_x) : false;
}

u32 ek_text_math_variants(ek_text_t *t, ek_font_h font, u32 glyph, bool vertical, ek_latex_variant_t *out, u32 cap) {
  ek_text_font_t *f = ek_text_font(t, font);
  return f ? ek_tt_math_variants(f->tt, glyph, vertical, out, cap) : 0u;
}

bool ek_text_math_assembly(ek_text_t *t, ek_font_h font, u32 glyph, bool vertical, ek_latex_assembly_t *out) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f) {
    *out = (ek_latex_assembly_t){0};
    return false;
  }
  return ek_tt_math_assembly(f->tt, glyph, vertical, out);
}

u32 ek_text_glyph_layers(ek_text_t *t, ek_font_h font, u32 glyph, ek_glyph_layer_t *out, u32 cap) {
  ek_text_font_t *f = ek_text_font(t, font);
  return f ? ek_tt_layers(f->tt, glyph, out, cap) : 0u;
}

bool ek_text_glyph_outline(ek_text_t *t, ek_font_h font, u32 glyph, ek_arena_t *arena, ek_glyph_outline_t *out) {
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f) {
    *out = (ek_glyph_outline_t){0};
    return false;
  }
  return ek_tt_outline(f->tt, glyph, arena, out);
}

bool ek_text_glyph_reference(ek_text_t *t, ek_font_h font, u32 glyph, f32 size, f32 shift_x, f32 shift_y,
                             ek_arena_t *arena, ek_glyph_bitmap_t *out) {
  *out = (ek_glyph_bitmap_t){0};
  ek_text_font_t *f = ek_text_font(t, font);
  if (!f || glyph >= f->info.glyph_count) return false;
  out->pixels = ek_tt_reference_bitmap(f->tt, glyph, size, shift_x, shift_y, arena, &out->width, &out->height, &out->x,
                                       &out->y);
  if (!out->pixels) out->width = out->height = 0;
  return true;
}

// ---------------------------------------------------------------------------
// Shaping

static ek_text_lane_t *ek_text_lane(ek_text_t *t) {
  u32 idx = ek_lane_idx();
  ek_text_lane_t *lane = t->lanes[idx]; // only this lane writes its slot
  if (lane) return lane;
  // Arenas reserve address space through the platform; serialise the rare
  // first calls rather than trust every platform's reserve to be reentrant.
  ek_text_lock(&t->lanes_lock);
  ek_arena_t *arena = ek_arena_create(EK_TEXT_LANE_RESERVE);
  ek_arena_t *big = arena ? ek_arena_create(EK_TEXT_LANE_RESERVE) : NULL;
  ek_text_unlock(&t->lanes_lock);
  if (!big) {
    if (arena) ek_arena_destroy(arena);
    return NULL;
  }
  lane = EK_PUSH(arena, ek_text_lane_t);
  lane->arena = arena;
  lane->big = big;
  lane->entries = EK_PUSH_ARRAY(arena, ek_text_cache_entry_t, EK_TEXT_CACHE_ENTRIES);
  lane->ring = ek_arena_push(arena, EK_TEXT_CACHE_BYTES, 16);
  lane->shaper = ek_kb_shaper_place(arena, EK_TEXT_SHAPER_BYTES);
  if (!lane->shaper) return NULL; // the arena stays: destroy finds nothing to free (slot unset)
  t->lanes[idx] = lane;
  return lane;
}

static u64 ek_text_key(ek_text_t *t, ek_font_h font, ek_text_dir_t dir, sp_str_t features, sp_str_t text) {
  u64 seed = t->epoch * 0x9E3779B97F4A7C15ull ^ ((u64)font.v << 8) ^ (u64)dir;
  if (features.len) seed = sp_hash_bytes(features.data, features.len, seed);
  return sp_hash_bytes(text.data, text.len, seed);
}

static bool ek_text_entry_live(const ek_text_lane_t *lane, const ek_text_cache_entry_t *e) {
  return e->size && lane->head - e->start <= EK_TEXT_CACHE_BYTES;
}

static void ek_text_entry_view(ek_text_lane_t *lane, const ek_text_cache_entry_t *e, ek_font_h font, ek_shaped_t *out) {
  u8 *at = lane->ring + e->start % EK_TEXT_CACHE_BYTES + ((e->text_len + 7u) & ~7u);
  *out = (ek_shaped_t){
    .font = font,
    .glyphs = (const ek_shaped_glyph_t *)at,
    .glyph_count = e->glyph_count,
    .runs = (const ek_shaped_run_t *)(at + (u64)e->glyph_count * sizeof(ek_shaped_glyph_t)),
    .run_count = e->run_count,
    .text_len = e->text_len,
  };
}

u32 ek_text_features(sp_str_t list, ek_text_feature_t out[EK_TEXT_MAX_FEATURES]) {
  u32 n = 0;
  for (u32 i = 0; i < list.len && n < EK_TEXT_MAX_FEATURES;) {
    c8 c = list.data[i];
    if (c == ',' || c == ' ') {
      i++;
      continue;
    }
    u32 end = i;
    while (end < list.len && list.data[end] != ',' && list.data[end] != ' ') end++;
    u32 value = c == '-' ? 0u : 1u;
    if (c == '-' || c == '+') i++;
    bool ok = end - i >= 4u;
    u32 tag = 0; // the four characters as the font file has them, the first one lowest
    for (u32 k = 0; ok && k < 4u; k++) {
      c8 x = list.data[i + k];
      ok = (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || (x >= '0' && x <= '9');
      tag |= (u32)(u8)x << (8u * k);
    }
    if (ok && end - i > 4u) { // "=value"
      ok = list.data[i + 4u] == '=' && end - i > 5u && end - i <= 8u;
      value = 0;
      for (u32 k = i + 5u; ok && k < end; k++) {
        ok = list.data[k] >= '0' && list.data[k] <= '9';
        value = value * 10u + (u32)(list.data[k] - '0');
      }
    }
    if (ok) out[n++] = (ek_text_feature_t){ tag, value }; // what isn't a feature is skipped
    i = end;
  }
  return n;
}

bool ek_text_shape(ek_text_t *t, ek_font_h font, sp_str_t text, ek_text_dir_t dir, ek_shaped_t *out) {
  return ek_text_shape_pro(t, font, text, dir, (sp_str_t){0}, out);
}

bool ek_text_shape_pro(ek_text_t *t, ek_font_h font, sp_str_t text, ek_text_dir_t dir, sp_str_t features, ek_shaped_t *out) {
  *out = (ek_shaped_t){ .font = font };
  ek_font_h chain[1 + EK_TEXT_MAX_FALLBACKS];
  u32 chain_count = ek_text_font_chain(t, font, chain);
  if (!chain_count) return false;
  if (!text.len) return true;
  ek_text_lane_t *lane = ek_text_lane(t);
  if (!lane) return false;
  ek_arena_clear(lane->big);

  u64 hash = ek_text_key(t, font, dir, features, text);
  u32 home = (u32)hash & (EK_TEXT_CACHE_ENTRIES - 1u);
  u32 victim = home;
  u64 oldest = UINT64_MAX;
  for (u32 p = 0; p < EK_TEXT_CACHE_PROBES; p++) {
    u32 i = (home + p) & (EK_TEXT_CACHE_ENTRIES - 1u);
    ek_text_cache_entry_t *e = &lane->entries[i];
    bool live = ek_text_entry_live(lane, e);
    if (live && e->hash == hash && e->text_len == text.len &&
        sp_mem_is_equal(lane->ring + e->start % EK_TEXT_CACHE_BYTES, text.data, text.len)) {
      lane->stats.hits++;
      ek_text_entry_view(lane, e, font, out);
      return true;
    }
    u64 age = live ? e->start : 0u; // dead entries go first
    if (age < oldest) {
      oldest = age;
      victim = i;
    }
  }
  lane->stats.misses++;

  ek_text_feature_t feature_list[EK_TEXT_MAX_FEATURES];
  u32 feature_count = ek_text_features(features, feature_list);
  ek_kb_font_t *kb[1 + EK_TEXT_MAX_FALLBACKS];
  f32 scales[1 + EK_TEXT_MAX_FALLBACKS];
  for (u32 i = 0; i < chain_count; i++) {
    ek_text_font_t *f = ek_text_font(t, chain[i]);
    kb[i] = f->kb;
    scales[i] = f->scale;
  }
  if (lane->epoch != t->epoch) { // a font went away: its stack may point at freed memory
    lane->shaper->stack_count = 0;
    while (kbts_ShapePopFont(lane->shaper->ctx)) {}
    lane->epoch = t->epoch;
  }

  ek_temp_t glyph_temp = ek_scratch_begin(NULL);
  ek_temp_t run_temp = ek_scratch_begin(glyph_temp.arena);
  ek_shaped_glyph_t *glyphs;
  ek_shaped_run_t *runs;
  u32 glyph_count, run_count;
  kbts_shape_error error;
  for (;;) {
    error = ek_kb_shape(lane->shaper, kb, scales, chain_count, text, dir, feature_list, feature_count, glyph_temp.arena,
                        run_temp.arena, &glyphs, &glyph_count, &runs, &run_count);
    if (error != KBTS_SHAPE_ERROR_OUT_OF_MEMORY || lane->shaper->size >= EK_TEXT_SHAPER_MAX) break;
    // A larger shaper; the old block stays in the lane's arena (bounded: sizes double).
    ek_kb_shaper_t *bigger = ek_kb_shaper_place(lane->arena, lane->shaper->size * 2u);
    if (!bigger) break;
    lane->shaper = bigger;
    ek_temp_end(run_temp);
    ek_temp_end(glyph_temp);
    glyph_temp = ek_scratch_begin(NULL);
    run_temp = ek_scratch_begin(glyph_temp.arena);
  }
  if (error != KBTS_SHAPE_ERROR_NONE) {
    if (error == KBTS_SHAPE_ERROR_OUT_OF_MEMORY) { // the context is poisoned: start a fresh one
      lane->shaper = ek_kb_shaper_place(lane->arena, lane->shaper->size);
    }
    EK_LOG(EK_LOG_ERROR, "text", "shaping {} bytes failed (kb error {})", sp_fmt_uint(text.len), sp_fmt_uint(error));
    ek_temp_end(run_temp);
    ek_temp_end(glyph_temp);
    return false;
  }

  // Into the ring (or, too large, into the big arena until the next call).
  u64 text_bytes = (text.len + 7u) & ~(u64)7u;
  u64 size = text_bytes + (u64)glyph_count * sizeof(ek_shaped_glyph_t) + (u64)run_count * sizeof(ek_shaped_run_t);
  size = (size + 15u) & ~(u64)15u;
  u8 *dst;
  ek_text_cache_entry_t *e = &lane->entries[victim];
  if (size <= EK_TEXT_CACHE_BYTES / 4u) {
    u64 at = lane->head;
    if (at % EK_TEXT_CACHE_BYTES + size > EK_TEXT_CACHE_BYTES) at += EK_TEXT_CACHE_BYTES - at % EK_TEXT_CACHE_BYTES;
    if (ek_text_entry_live(lane, e)) lane->stats.evictions++;
    lane->head = at + size;
    dst = lane->ring + at % EK_TEXT_CACHE_BYTES;
    *e = (ek_text_cache_entry_t){ .hash = hash, .start = at, .size = (u32)size, .text_len = (u32)text.len,
                                  .glyph_count = glyph_count, .run_count = run_count };
  } else {
    dst = ek_arena_push(lane->big, size, 16);
  }
  EK_MEM_COPY(dst, text.data, text.len);
  if (glyph_count) EK_MEM_COPY(dst + text_bytes, glyphs, (u64)glyph_count * sizeof(ek_shaped_glyph_t));
  if (run_count) {
    EK_MEM_COPY(dst + text_bytes + (u64)glyph_count * sizeof(ek_shaped_glyph_t), runs,
                (u64)run_count * sizeof(ek_shaped_run_t));
  }
  ek_temp_end(run_temp);
  ek_temp_end(glyph_temp);
  *out = (ek_shaped_t){
    .font = font,
    .glyphs = (const ek_shaped_glyph_t *)(dst + text_bytes),
    .glyph_count = glyph_count,
    .runs = (const ek_shaped_run_t *)(dst + text_bytes + (u64)glyph_count * sizeof(ek_shaped_glyph_t)),
    .run_count = run_count,
    .text_len = (u32)text.len,
  };
  return true;
}

ek_text_cache_stats_t ek_text_cache_stats(ek_text_t *t) {
  ek_text_lane_t *lane = t->lanes[ek_lane_idx()];
  return lane ? lane->stats : (ek_text_cache_stats_t){0};
}

// ---------------------------------------------------------------------------
// Layout

// Unicode's rule L2 for one line, with the two or three levels runs have
// here (kb gives each run a direction, not an embedding level): from the
// highest level down to the lowest odd one, reverse every stretch of
// segments at that level or above.
static void ek_text_reorder(u32 *order, const u8 *levels, u32 n) {
  u8 high = 0, low_odd = 255;
  for (u32 i = 0; i < n; i++) {
    high = EK_MAX(high, levels[i]);
    if (levels[i] & 1u) low_odd = EK_MIN(low_odd, levels[i]);
  }
  for (u32 level = high; level >= low_odd && level > 0; level--) {
    for (u32 i = 0; i < n;) {
      if (levels[order[i]] < level) {
        i++;
        continue;
      }
      u32 j = i;
      while (j < n && levels[order[j]] >= level) j++;
      for (u32 a = i, b = j - 1u; a < b; a++, b--) {
        u32 tmp = order[a];
        order[a] = order[b];
        order[b] = tmp;
      }
      i = j;
    }
  }
}

typedef struct {
  u32 start, end; // logical positions [start, end), trailing spaces and newlines out
  u32 next;       // where the next line starts
  f32 width;
} ek_text_span_t;

// Labels: one left-to-right run on one line, at the start. What the general
// way gives, without its passes. False: it isn't one.
static bool ek_text_layout_label(const ek_shaped_t *shaped, const ek_layout_desc_t *desc, ek_arena_t *arena, ek_layout_t *out) {
  if (shaped->run_count != 1 || shaped->runs[0].rtl || shaped->runs[0].paragraph_rtl || desc->wrap > 0.0f) return false;
  u32 n = shaped->glyph_count;
  // A newline, or a required break, is another line.
  u16 flags = 0;
  for (u32 i = 0; i < n; i++) flags |= shaped->glyphs[i].flags & (u16)(i ? EK_SHAPED_NEWLINE | EK_SHAPED_HARD : EK_SHAPED_NEWLINE);
  if (flags || !n) return false;
  out->lines = EK_PUSH(arena, ek_text_line_t);
  out->line_count = 1;
  out->glyphs = EK_PUSH_ARRAY_NO_ZERO(arena, ek_placed_glyph_t, n);
  f32 pen = 0.0f, ink = 0.0f;
  for (u32 i = 0; i < n; i++) {
    const ek_shaped_glyph_t *g = &shaped->glyphs[i];
    if (!(g->flags & EK_SHAPED_SPACE)) {
      out->glyphs[out->glyph_count++] = (ek_placed_glyph_t){ .glyph = g->glyph, .font = g->font, .flags = g->flags,
                                                             .cluster = g->cluster, .x = pen + g->dx, .y = 0.0f - g->dy };
      ink = pen + g->advance; // spacing after the last glyph isn't ink
    }
    pen += g->advance + desc->spacing;
  }
  out->width = ink;
  // Every alignment is the same in a box as wide as the line.
  out->lines[0] = (ek_text_line_t){ .count = out->glyph_count, .text_start = shaped->glyphs[0].cluster, .text_end = shaped->text_len, .width = ink };
  return true;
}

void ek_text_layout(ek_text_t *t, const ek_shaped_t *shaped, const ek_layout_desc_t *desc, ek_arena_t *arena,
                    ek_layout_t *out) {
  *out = (ek_layout_t){0};
  ek_font_info_t info = ek_text_font_info(t, shaped->font);
  f32 line_height = desc->line_height > 0.0f ? desc->line_height : info.ascent - info.descent + info.line_gap;
  out->ascent = info.ascent;
  out->line_height = line_height;
  if (ek_text_layout_label(shaped, desc, arena, out)) {
    out->height = info.ascent - info.descent;
    return;
  }
  u32 n = shaped->glyph_count;
  ek_temp_t temp = ek_scratch_begin(arena);

  // Logical order: runs as they come, a right-to-left run's glyphs reversed.
  u32 *logical = EK_PUSH_ARRAY(temp.arena, u32, (u64)n + 1u);
  u32 *run_of = EK_PUSH_ARRAY(temp.arena, u32, (u64)n + 1u);
  u32 k = 0;
  for (u32 r = 0; r < shaped->run_count; r++) {
    const ek_shaped_run_t *run = &shaped->runs[r];
    for (u32 i = 0; i < run->count; i++) {
      logical[k] = run->rtl ? run->first + run->count - 1u - i : run->first + i;
      run_of[k++] = r;
    }
  }
  EK_ASSERT(k == n);

  // Lines, greedily: a glyph that would cross the wrap width breaks at the
  // last opportunity on the line (or before itself, for a word longer than
  // the line). Trailing spaces hang past the end.
  ek_text_span_t *spans = EK_PUSH_ARRAY(temp.arena, ek_text_span_t, (u64)n + 1u);
  u32 span_count = 0;
  f32 spacing = desc->spacing;
  for (u32 start = 0; start < n || span_count == 0;) {
    f32 pen = 0.0f, ink = 0.0f;
    u32 ink_end = start, end = n, next = n;
    u32 brk = 0; // a break opportunity: the line may end before brk (0: none yet)
    f32 brk_ink = 0.0f;
    u32 brk_ink_end = start;
    for (u32 i = start; i < n; i++) {
      const ek_shaped_glyph_t *g = &shaped->glyphs[logical[i]];
      if (i > start && (g->flags & EK_SHAPED_HARD) && !(shaped->glyphs[logical[i - 1u]].flags & EK_SHAPED_NEWLINE)) {
        end = ink_end;
        next = i;
        break;
      }
      if (g->flags & EK_SHAPED_NEWLINE) {
        end = ink_end;
        next = i + 1u;
        break;
      }
      if (i > start && (g->flags & EK_SHAPED_BREAK)) {
        brk = i;
        brk_ink = ink;
        brk_ink_end = ink_end;
      }
      f32 w = g->advance + spacing;
      if (!(g->flags & EK_SHAPED_SPACE)) {
        if (desc->wrap > 0.0f && pen + w > desc->wrap && i > start && g->advance > 0.0f) {
          if (brk) {
            end = brk_ink_end;
            ink = brk_ink;
            next = brk;
          } else {
            end = ink_end;
            next = i;
          }
          break;
        }
        ink = pen + g->advance; // spacing after the last glyph isn't ink
        ink_end = i + 1u;
      }
      pen += w;
      end = ink_end;
    }
    spans[span_count++] = (ek_text_span_t){ .start = start, .end = end, .next = next, .width = ink };
    if (next >= n) {
      // Text ending in a newline has an empty last line.
      if (n && next == n && (shaped->glyphs[logical[n - 1u]].flags & EK_SHAPED_NEWLINE)) {
        spans[span_count++] = (ek_text_span_t){ .start = n, .end = n, .next = n };
      }
      break;
    }
    start = next;
  }

  f32 box = desc->wrap;
  for (u32 i = 0; i < span_count; i++) out->width = EK_MAX(out->width, spans[i].width);
  if (box <= 0.0f) box = out->width;
  else out->width = box;

  out->lines = EK_PUSH_ARRAY(arena, ek_text_line_t, span_count);
  out->line_count = span_count;
  // Placed glyphs go onto arena one by one after the lines (contiguous).
  out->glyphs = NULL;
  u8 *levels = EK_PUSH_ARRAY(temp.arena, u8, (u64)n + 1u);
  u32 *order = EK_PUSH_ARRAY(temp.arena, u32, (u64)n + 1u);
  for (u32 li = 0; li < span_count; li++) {
    ek_text_span_t sp = spans[li];
    ek_text_line_t *line = &out->lines[li];
    bool para_rtl = sp.start < n ? shaped->runs[run_of[sp.start]].paragraph_rtl : false;
    if (sp.start == n && n) para_rtl = shaped->runs[run_of[n - 1u]].paragraph_rtl;
    // Segments: stretches of one run in logical order.
    u32 segs = 0;
    u32 *seg_start = EK_PUSH_ARRAY(temp.arena, u32, (u64)(sp.end - sp.start) + 1u);
    for (u32 i = sp.start; i < sp.end; i++) {
      if (i == sp.start || run_of[i] != run_of[i - 1u]) {
        bool rtl = shaped->runs[run_of[i]].rtl;
        levels[segs] = (u8)(para_rtl ? (rtl ? 1u : 2u) : (rtl ? 1u : 0u));
        order[segs] = segs;
        seg_start[segs++] = i;
      }
    }
    seg_start[segs] = sp.end;
    ek_text_reorder(order, levels, segs);
    f32 align_x = 0.0f;
    ek_text_align_t align = desc->align;
    if (align == EK_TEXT_ALIGN_START) align = para_rtl ? EK_TEXT_ALIGN_RIGHT : EK_TEXT_ALIGN_LEFT;
    if (align == EK_TEXT_ALIGN_END) align = para_rtl ? EK_TEXT_ALIGN_LEFT : EK_TEXT_ALIGN_RIGHT;
    if (align == EK_TEXT_ALIGN_CENTER) align_x = (box - sp.width) * 0.5f;
    if (align == EK_TEXT_ALIGN_RIGHT) align_x = box - sp.width;
    f32 baseline = (f32)li * line_height;
    *line = (ek_text_line_t){
      .first = out->glyph_count,
      .text_start = sp.start < n ? shaped->glyphs[logical[sp.start]].cluster : shaped->text_len,
      .x = align_x,
      .width = sp.width,
      .baseline = baseline,
    };
    f32 pen = 0.0f;
    for (u32 s = 0; s < segs; s++) {
      u32 seg = order[s];
      u32 a = seg_start[seg], b = seg_start[seg + 1u];
      bool rtl = shaped->runs[run_of[a]].rtl;
      for (u32 j = 0; j < b - a; j++) {
        u32 i = rtl ? b - 1u - j : a + j; // visual order within the segment
        const ek_shaped_glyph_t *g = &shaped->glyphs[logical[i]];
        if (!(g->flags & (EK_SHAPED_SPACE | EK_SHAPED_NEWLINE))) {
          ek_placed_glyph_t *p = EK_PUSH(arena, ek_placed_glyph_t);
          if (!out->glyphs) out->glyphs = p;
          EK_ASSERT(p == out->glyphs + out->glyph_count);
          *p = (ek_placed_glyph_t){ .glyph = g->glyph, .font = g->font, .flags = g->flags, .cluster = g->cluster,
                                    .x = align_x + pen + g->dx, .y = baseline - g->dy };
          out->glyph_count++;
        }
        pen += g->advance + spacing;
      }
    }
    line->count = out->glyph_count - line->first;
  }
  for (u32 li = 0; li < span_count; li++) {
    out->lines[li].text_end = li + 1u < span_count ? out->lines[li + 1u].text_start : shaped->text_len;
  }
  out->height = info.ascent + (f32)(span_count - 1u) * line_height - info.descent;
  ek_temp_end(temp);
}
