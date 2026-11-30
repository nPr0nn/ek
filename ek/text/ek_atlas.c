// The glyph atlas (ek_text.h): coverage bitmaps packed into R8 pages.
//
// Lookups are lock-free: an open-addressed table of 64-bit keys, each slot's
// key stored (release) after its record is written, so a reader that sees
// the key sees the record. Misses rasterize outside any lock, then take the
// atlas lock to look again (another lane may have won), pack, copy and
// publish. Two lanes missing the same glyph both rasterize it and one copy is
// kept; the pixels don't depend on which, so pictures don't depend on lanes.
//
// Packing: shelves (rows) whose heights are multiples of 4; a glyph takes
// the first shelf of its height with room, or opens a shelf. Each glyph keeps
// a pixel of zeros around it, so filtering never reaches a neighbour.
//
// Eviction empties a whole page (the least recently drawn) at the start of a
// frame, when the last frame ran out of room: the table is rebuilt without
// its glyphs. Earlier frames still on the GPU finish reading the page before
// its new pixels land (in-frame uploads wait for them).

#define EK_ATLAS_RECORDS 16384u
#define EK_ATLAS_SLOTS 32768u // a power of two, twice the records
#define EK_ATLAS_SHELVES 512u // per page

typedef struct {
  u64 key;
  ek_atlas_glyph_t glyph;
} ek_atlas_record_t;

typedef struct {
  u16 y, height, used;
} ek_atlas_shelf_t;

typedef struct {
  u8 *pixels; // NULL until the page opens
  ek_atlas_shelf_t shelves[EK_ATLAS_SHELVES];
  u32 shelf_count;
  u32 bottom;         // first row no shelf uses
  sp_atomic_u64_t last_used; // the frame it was last drawn from
  bool dirty;
  u32 dirty_x0, dirty_y0, dirty_x1, dirty_y1;
} ek_atlas_page_t;

struct ek_glyph_atlas {
  ek_arena_t *arena; // pages' pixels, as they open (under the lock)
  ek_text_t *text;
  ek_atlas_kind_t kind;
  u32 bytes; // a texel's
  sp_atomic_u64_t *keys;  // by slot; 0: empty
  u32 *slot_records;      // by slot, written before the key
  ek_atlas_record_t *records;
  u32 record_count;
  ek_atlas_page_t pages[EK_ATLAS_MAX_PAGES];
  u32 page_count;         // opened
  u32 page_limit;         // may open
  u64 frame;
  sp_atomic_u32_t ran_out; // a get found no room since the last frame began
  sp_atomic_s32_t lock;
  ek_atlas_stats_t stats;
};

ek_glyph_atlas_t *ek_glyph_atlas_create(ek_arena_t *arena, ek_text_t *text, ek_atlas_kind_t kind) {
  ek_glyph_atlas_t *a = EK_PUSH(arena, ek_glyph_atlas_t);
  a->arena = arena;
  a->text = text;
  a->kind = kind;
  a->bytes = kind == EK_ATLAS_MTSDF ? 4u : 1u;
  a->keys = EK_PUSH_ARRAY(arena, sp_atomic_u64_t, EK_ATLAS_SLOTS);
  a->slot_records = EK_PUSH_ARRAY(arena, u32, EK_ATLAS_SLOTS);
  a->records = EK_PUSH_ARRAY(arena, ek_atlas_record_t, EK_ATLAS_RECORDS);
  a->page_limit = 1;
  return a;
}

u32 ek_glyph_atlas_texel_bytes(ek_glyph_atlas_t *atlas) {
  return atlas->bytes;
}

void ek_glyph_atlas_destroy(ek_glyph_atlas_t *atlas) {
  if (atlas) *atlas = (ek_glyph_atlas_t){0}; // its memory is the caller's arena
}

static u64 ek_atlas_key(ek_font_h font, u32 glyph, u32 size_q, u32 subpixel) {
  return (u64)font.v << 32 | (u64)(glyph & 0xFFFFu) << 16 | (u64)(size_q & 0xFFFu) << 2 | (subpixel & 3u);
}

static u32 ek_atlas_home(u64 key) {
  return (u32)((key * 0x9E3779B97F4A7C15ull) >> 49) & (EK_ATLAS_SLOTS - 1u);
}

// Lock-free probe: the record for key, or NULL.
static const ek_atlas_record_t *ek_atlas_find(ek_glyph_atlas_t *a, u64 key) {
  for (u32 i = ek_atlas_home(key), n = 0; n < EK_ATLAS_SLOTS; i = (i + 1u) & (EK_ATLAS_SLOTS - 1u), n++) {
    u64 k = sp_atomic_u64_load(&a->keys[i], SP_ATOMIC_ACQUIRE);
    if (k == key) return &a->records[a->slot_records[i]];
    if (!k) return NULL;
  }
  return NULL;
}

// Under the lock (or with no lane drawing).
static void ek_atlas_insert(ek_glyph_atlas_t *a, u64 key, u32 record) {
  for (u32 i = ek_atlas_home(key);; i = (i + 1u) & (EK_ATLAS_SLOTS - 1u)) {
    if (!sp_atomic_u64_load(&a->keys[i], SP_ATOMIC_RELAXED)) {
      a->slot_records[i] = record;
      sp_atomic_u64_store(&a->keys[i], key, SP_ATOMIC_RELEASE);
      return;
    }
  }
}

static void ek_atlas_touch(ek_glyph_atlas_t *a, u32 page) {
  // Read first: most draws find the stamp current, and a store would bounce
  // the line between lanes.
  sp_atomic_u64_t *last = &a->pages[page].last_used;
  if (sp_atomic_u64_load(last, SP_ATOMIC_RELAXED) != a->frame) sp_atomic_u64_store(last, a->frame, SP_ATOMIC_RELAXED);
}

// Room for a w x h box (padding included) in page p; under the lock.
static bool ek_atlas_pack(ek_atlas_page_t *p, u32 w, u32 h, u32 *x, u32 *y) {
  u32 sh = (h + 3u) & ~3u;
  for (u32 i = 0; i < p->shelf_count; i++) {
    ek_atlas_shelf_t *s = &p->shelves[i];
    if (s->height == sh && s->used + w <= EK_ATLAS_PAGE_SIZE) {
      *x = s->used;
      *y = s->y;
      s->used = (u16)(s->used + w);
      return true;
    }
  }
  if (p->shelf_count == EK_ATLAS_SHELVES || p->bottom + sh > EK_ATLAS_PAGE_SIZE) return false;
  p->shelves[p->shelf_count++] = (ek_atlas_shelf_t){ .y = (u16)p->bottom, .height = (u16)sh, .used = (u16)w };
  *x = 0;
  *y = p->bottom;
  p->bottom += sh;
  return true;
}

ek_atlas_result_t ek_glyph_atlas_get(ek_glyph_atlas_t *a, ek_font_h font, u32 glyph, f32 size, u32 subpixel,
                                     ek_atlas_glyph_t *out) {
  *out = (ek_atlas_glyph_t){0};
  bool field = a->kind != EK_ATLAS_COVERAGE;
  if (field) {
    size = EK_FIELD_SIZE;
    subpixel = 0;
  }
  if (size <= 0.0f) return EK_ATLAS_BLANK;
  if (size > EK_ATLAS_MAX_SIZE) return EK_ATLAS_TOO_BIG;
  u32 size_q = (u32)(size * 4.0f + 0.5f);
  subpixel &= EK_ATLAS_SUBPIXELS - 1u;
  u64 key = ek_atlas_key(font, glyph, size_q, subpixel);
  const ek_atlas_record_t *found = ek_atlas_find(a, key);
  if (found) {
    *out = found->glyph;
    if (!out->width) return EK_ATLAS_BLANK;
    ek_atlas_touch(a, out->page);
    return EK_ATLAS_OK;
  }

  // Rasterize outside the lock.
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_glyph_outline_t outline;
  if (!ek_text_glyph_outline(a->text, font, glyph, temp.arena, &outline)) {
    ek_temp_end(temp);
    return EK_ATLAS_BAD;
  }
  ek_glyph_bitmap_t bm;
  f32 sz = (f32)size_q * 0.25f;
  bool built = field ? ek_text_field(&outline, sz, EK_FIELD_RANGE, a->kind == EK_ATLAS_MTSDF, temp.arena, &bm)
                     : ek_text_raster(&outline, sz, (f32)subpixel / (f32)EK_ATLAS_SUBPIXELS, 0.0f, temp.arena, &bm);
  if (!built || bm.width > EK_ATLAS_MAX_GLYPH || bm.height > EK_ATLAS_MAX_GLYPH) {
    ek_temp_end(temp);
    return EK_ATLAS_TOO_BIG;
  }

  ek_atlas_result_t result = EK_ATLAS_OK;
  ek_text_lock(&a->lock);
  found = ek_atlas_find(a, key);
  if (found) { // another lane got there first
    *out = found->glyph;
  } else if (a->record_count == EK_ATLAS_RECORDS) {
    result = EK_ATLAS_FULL;
  } else if (!bm.width) {
    a->records[a->record_count] = (ek_atlas_record_t){ .key = key };
    ek_atlas_insert(a, key, a->record_count++);
  } else {
    u32 bw = (u32)bm.width + 2u, bh = (u32)bm.height + 2u, x = 0, y = 0, page = 0;
    bool packed = false;
    while (page < a->page_count && !(packed = ek_atlas_pack(&a->pages[page], bw, bh, &x, &y))) page++;
    if (!packed && a->page_count < a->page_limit) {
      page = a->page_count++;
      ek_atlas_page_t *fresh = &a->pages[page];
      if (!fresh->pixels) fresh->pixels = ek_arena_push(a->arena, (u64)EK_ATLAS_PAGE_SIZE * EK_ATLAS_PAGE_SIZE * a->bytes, 64);
      packed = ek_atlas_pack(fresh, bw, bh, &x, &y);
    }
    if (!packed) {
      result = EK_ATLAS_FULL;
    } else {
      ek_atlas_page_t *p = &a->pages[page];
      u64 b = a->bytes;
      for (s32 row = 0; row < bm.height; row++) {
        EK_MEM_COPY(p->pixels + ((u64)(y + 1u + (u32)row) * EK_ATLAS_PAGE_SIZE + x + 1u) * b,
                    bm.pixels + (u64)row * (u64)bm.width * b, (u64)bm.width * b);
      }
      if (!p->dirty) {
        p->dirty = true;
        p->dirty_x0 = x;
        p->dirty_y0 = y;
        p->dirty_x1 = x + bw;
        p->dirty_y1 = y + bh;
      } else {
        p->dirty_x0 = EK_MIN(p->dirty_x0, x);
        p->dirty_y0 = EK_MIN(p->dirty_y0, y);
        p->dirty_x1 = EK_MAX(p->dirty_x1, x + bw);
        p->dirty_y1 = EK_MAX(p->dirty_y1, y + bh);
      }
      ek_atlas_glyph_t g = { .page = (u16)page, .x = (u16)(x + 1u), .y = (u16)(y + 1u), .width = (u16)bm.width,
                             .height = (u16)bm.height, .left = (s16)bm.x, .top = (s16)bm.y };
      a->records[a->record_count] = (ek_atlas_record_t){ .key = key, .glyph = g };
      ek_atlas_insert(a, key, a->record_count++);
      a->stats.rasterized++;
      *out = g;
    }
  }
  ek_text_unlock(&a->lock);
  ek_temp_end(temp);
  if (result == EK_ATLAS_FULL) {
    sp_atomic_u32_store(&a->ran_out, 1, SP_ATOMIC_RELAXED);
    return result;
  }
  if (!out->width) return EK_ATLAS_BLANK;
  ek_atlas_touch(a, out->page);
  return EK_ATLAS_OK;
}

void ek_glyph_atlas_frame(ek_glyph_atlas_t *a, u64 frame, u32 pages) {
  a->frame = frame;
  a->page_limit = EK_CLAMP(pages, 1u, EK_ATLAS_MAX_PAGES);
  bool ran_out = sp_atomic_u32_load(&a->ran_out, SP_ATOMIC_RELAXED) != 0;
  sp_atomic_u32_store(&a->ran_out, 0, SP_ATOMIC_RELAXED);
  // Out of room with every page it may have: empty the stalest one.
  if (!ran_out || (a->page_count < a->page_limit && a->record_count < EK_ATLAS_RECORDS)) return;
  u32 victim = 0;
  u64 oldest = UINT64_MAX;
  for (u32 i = 0; i < a->page_count; i++) {
    u64 used = sp_atomic_u64_load(&a->pages[i].last_used, SP_ATOMIC_RELAXED);
    if (used < oldest) {
      oldest = used;
      victim = i;
    }
  }
  ek_atlas_page_t *p = &a->pages[victim];
  EK_MEM_ZERO(p->pixels, (u64)EK_ATLAS_PAGE_SIZE * EK_ATLAS_PAGE_SIZE * a->bytes);
  p->shelf_count = 0;
  p->bottom = 0;
  p->dirty = true;
  p->dirty_x0 = p->dirty_y0 = 0;
  p->dirty_x1 = p->dirty_y1 = EK_ATLAS_PAGE_SIZE;
  // Keep the other pages' records (blank ones too: they cost no room), rebuild the table.
  u32 kept = 0;
  for (u32 i = 0; i < a->record_count; i++) {
    const ek_atlas_record_t *r = &a->records[i];
    if (r->glyph.width && r->glyph.page == victim) continue;
    a->records[kept++] = *r;
  }
  a->record_count = kept;
  EK_MEM_ZERO(a->keys, (u64)EK_ATLAS_SLOTS * sizeof(a->keys[0]));
  for (u32 i = 0; i < kept; i++) ek_atlas_insert(a, a->records[i].key, i);
  a->stats.evictions++;
  EK_LOG(EK_LOG_DEBUG, "text", "glyph atlas: page {} emptied (last drawn at frame {})", sp_fmt_uint(victim),
         sp_fmt_uint(oldest));
}

u32 ek_glyph_atlas_pages_used(ek_glyph_atlas_t *a) {
  return a->page_count;
}

bool ek_glyph_atlas_take_dirty(ek_glyph_atlas_t *a, u32 page, ek_rect_t *rect, const u8 **pixels) {
  if (page >= a->page_count || !a->pages[page].dirty) return false;
  ek_atlas_page_t *p = &a->pages[page];
  *rect = (ek_rect_t){ (f32)p->dirty_x0, (f32)p->dirty_y0, (f32)(p->dirty_x1 - p->dirty_x0),
                       (f32)(p->dirty_y1 - p->dirty_y0) };
  *pixels = p->pixels;
  p->dirty = false;
  return true;
}

void ek_glyph_atlas_mark_dirty(ek_glyph_atlas_t *a, u32 page, ek_rect_t rect) {
  if (page >= a->page_count || rect.width <= 0.0f || rect.height <= 0.0f) return;
  ek_atlas_page_t *p = &a->pages[page];
  u32 x0 = (u32)rect.x, y0 = (u32)rect.y, x1 = x0 + (u32)rect.width, y1 = y0 + (u32)rect.height;
  if (!p->dirty) {
    p->dirty = true;
    p->dirty_x0 = x0;
    p->dirty_y0 = y0;
    p->dirty_x1 = x1;
    p->dirty_y1 = y1;
    return;
  }
  p->dirty_x0 = EK_MIN(p->dirty_x0, x0);
  p->dirty_y0 = EK_MIN(p->dirty_y0, y0);
  p->dirty_x1 = EK_MAX(p->dirty_x1, x1);
  p->dirty_y1 = EK_MAX(p->dirty_y1, y1);
}

ek_atlas_stats_t ek_glyph_atlas_stats(ek_glyph_atlas_t *a) {
  ek_atlas_stats_t s = a->stats;
  s.glyphs = a->record_count;
  return s;
}
