// Slug glyph data (ek_text.h): curves and bands a shader evaluates per pixel
// (Eric Lengyel's method, "GPU-Centered Font Rendering Directly from Glyph
// Outlines", JCGT 2017; patent dedicated to the public domain in 2025).
//
// A pixel finds its horizontal band (a slice of the glyph's height) and its
// vertical band, and casts a ray along each axis through the curves the band
// lists. Each list is sorted so the ray can stop at the first curve wholly
// behind the pixel (descending max x for horizontal bands, max y for
// vertical ones). Bands are uniform: band = coordinate * scale + offset.
//
// The store is one array of 32-bit words, shared by every font and lane, and
// mirrored into a GPU storage buffer (the API layer uploads what changed).
// A glyph's record, from its offset (all offsets in words, from the record):
//
//   [0] h | v << 16       band counts
//   [1] f32 y scale  [2] f32 y offset   horizontal bands (slicing y)
//   [3] f32 x scale  [4] f32 x offset   vertical bands (slicing x)
//   [5] curves       offset of the curves: 6 f32 each (p0, p1, p2), ems from the origin
//   [6 .. 6+h+v)     band headers: count | list offset << 16
//   lists            curve indices, one word each
//
// Lookups and publishing work like the atlas's (ek_atlas.c): lock-free
// probes, builds outside the lock. The store only grows; when it is full,
// new glyphs report EK_SLUG_FULL and draw another way.

#define EK_SLUG_SLOTS 32768u
#define EK_SLUG_MAX_BANDS 16u

struct ek_slug_store {
  ek_text_t *text;
  u32 *words;
  u32 capacity, used;     // words
  u32 dirty_lo, dirty_hi; // words changed since the last take
  sp_atomic_u64_t *keys;   // by slot; 0: empty
  ek_slug_glyph_t *glyphs; // by slot, written before the key
  u32 glyph_count;
  sp_atomic_s32_t lock;
  bool warned_full;
};

ek_slug_store_t *ek_slug_store_create(ek_arena_t *arena, ek_text_t *text, u64 bytes) {
  ek_slug_store_t *s = EK_PUSH(arena, ek_slug_store_t);
  s->text = text;
  s->capacity = (u32)EK_MIN(bytes / 4u, (u64)UINT32_MAX);
  s->words = EK_PUSH_ARRAY(arena, u32, s->capacity);
  s->keys = EK_PUSH_ARRAY(arena, sp_atomic_u64_t, EK_SLUG_SLOTS);
  s->glyphs = EK_PUSH_ARRAY(arena, ek_slug_glyph_t, EK_SLUG_SLOTS);
  s->dirty_lo = UINT32_MAX;
  return s;
}

static u32 ek_slug_home(u64 key) {
  return (u32)((key * 0x9E3779B97F4A7C15ull) >> 49) & (EK_SLUG_SLOTS - 1u);
}

static const ek_slug_glyph_t *ek_slug_find(ek_slug_store_t *s, u64 key) {
  for (u32 i = ek_slug_home(key), n = 0; n < EK_SLUG_SLOTS; i = (i + 1u) & (EK_SLUG_SLOTS - 1u), n++) {
    u64 k = sp_atomic_u64_load(&s->keys[i], SP_ATOMIC_ACQUIRE);
    if (k == key) return &s->glyphs[i];
    if (!k) return NULL;
  }
  return NULL;
}

static u32 ek_slug_f32_bits(f32 f) {
  u32 u;
  EK_MEM_COPY(&u, &f, 4);
  return u;
}

static f32 ek_slug_max3(f32 a, f32 b, f32 c) { return EK_MAX(a, EK_MAX(b, c)); }
static f32 ek_slug_min3(f32 a, f32 b, f32 c) { return EK_MIN(a, EK_MIN(b, c)); }

// Builds the record into words; returns its length, 0 when blank, UINT32_MAX when it doesn't fit.
u32 ek_slug_build(const ek_glyph_outline_t *o, u32 *words, u32 cap) {
  u32 n = o->curve_count;
  if (!n) return 0;
  u32 bands = EK_CLAMP((n + 1u) / 2u, 1u, EK_SLUG_MAX_BANDS);
  f32 x0 = o->bounds.x, y0 = o->bounds.y, w = EK_MAX(o->bounds.width, 1e-6f), h = EK_MAX(o->bounds.height, 1e-6f);
  f32 ys = (f32)bands / h, xs = (f32)bands / w;
  u32 at = 6u + 2u * bands;
  if (at > cap) return UINT32_MAX;
  words[0] = bands | bands << 16;
  words[1] = ek_slug_f32_bits(ys);
  words[2] = ek_slug_f32_bits(-y0 * ys);
  words[3] = ek_slug_f32_bits(xs);
  words[4] = ek_slug_f32_bits(-x0 * xs);
  for (u32 axis = 0; axis < 2; axis++) { // 0: horizontal bands (by y), 1: vertical bands (by x)
    for (u32 b = 0; b < bands; b++) {
      f32 lo = axis == 0 ? y0 + (f32)b / ys : x0 + (f32)b / xs;
      f32 hi = axis == 0 ? y0 + (f32)(b + 1u) / ys : x0 + (f32)(b + 1u) / xs;
      u32 start = at;
      for (u32 i = 0; i < n; i++) {
        const ek_curve_t *c = &o->curves[i];
        f32 cmin = axis == 0 ? ek_slug_min3(c->p0.y, c->p1.y, c->p2.y) : ek_slug_min3(c->p0.x, c->p1.x, c->p2.x);
        f32 cmax = axis == 0 ? ek_slug_max3(c->p0.y, c->p1.y, c->p2.y) : ek_slug_max3(c->p0.x, c->p1.x, c->p2.x);
        if (cmin == cmax) continue; // parallel to this axis's rays: never crossed
        if (cmax < lo || cmin > hi) continue;
        if (at == cap) return UINT32_MAX;
        // Insert by descending max along the ray (x for horizontal bands).
        f32 key = axis == 0 ? ek_slug_max3(c->p0.x, c->p1.x, c->p2.x) : ek_slug_max3(c->p0.y, c->p1.y, c->p2.y);
        u32 j = at++;
        while (j > start) {
          const ek_curve_t *p = &o->curves[words[j - 1u]];
          f32 pk = axis == 0 ? ek_slug_max3(p->p0.x, p->p1.x, p->p2.x) : ek_slug_max3(p->p0.y, p->p1.y, p->p2.y);
          if (pk >= key) break;
          words[j] = words[j - 1u];
          j--;
        }
        words[j] = i;
      }
      EK_ASSERT(at - start < 65536u && start < 65536u);
      words[6u + axis * bands + b] = (at - start) | start << 16;
    }
  }
  if (at + 6u * n > cap) return UINT32_MAX;
  words[5] = at;
  for (u32 i = 0; i < n; i++) {
    const ek_curve_t *c = &o->curves[i];
    f32 v[6] = { c->p0.x, c->p0.y, c->p1.x, c->p1.y, c->p2.x, c->p2.y };
    for (u32 k = 0; k < 6; k++) words[at++] = ek_slug_f32_bits(v[k]);
  }
  return at;
}

ek_slug_result_t ek_slug_get(ek_slug_store_t *s, ek_font_h font, u32 glyph, ek_slug_glyph_t *out) {
  *out = (ek_slug_glyph_t){0};
  u64 key = (u64)font.v << 32 | glyph;
  const ek_slug_glyph_t *found = ek_slug_find(s, key);
  if (found) {
    *out = *found;
    return out->words ? EK_SLUG_OK : EK_SLUG_BLANK;
  }
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_glyph_outline_t o;
  if (!ek_text_glyph_outline(s->text, font, glyph, temp.arena, &o)) {
    ek_temp_end(temp);
    return EK_SLUG_BAD;
  }
  u32 cap = 6u + 2u * EK_SLUG_MAX_BANDS + o.curve_count * (2u * EK_SLUG_MAX_BANDS + 6u);
  u32 *words = EK_PUSH_ARRAY(temp.arena, u32, cap);
  u32 len = ek_slug_build(&o, words, cap);
  if (len == UINT32_MAX || len > (1u << 16)) { // more than a record's 16-bit offsets reach
    ek_temp_end(temp);
    return EK_SLUG_TOO_BIG;
  }
  ek_slug_result_t result = EK_SLUG_OK;
  ek_text_lock(&s->lock);
  found = ek_slug_find(s, key);
  if (found) {
    *out = *found;
  } else if (s->glyph_count == EK_SLUG_SLOTS / 2u || s->used + len > s->capacity) {
    result = EK_SLUG_FULL;
    if (!s->warned_full) {
      s->warned_full = true;
      EK_LOG(EK_LOG_WARN, "text", "the Slug glyph store is full ({} KB): new glyphs draw another way",
             sp_fmt_uint((u64)s->capacity * 4u / 1024u));
    }
  } else {
    ek_slug_glyph_t g = { .offset = s->used, .words = len, .bounds = o.bounds };
    if (len) {
      EK_MEM_COPY(s->words + s->used, words, (u64)len * 4u);
      s->dirty_lo = EK_MIN(s->dirty_lo, s->used);
      s->used += len;
      s->dirty_hi = s->used;
    }
    s->glyph_count++;
    for (u32 i = ek_slug_home(key);; i = (i + 1u) & (EK_SLUG_SLOTS - 1u)) {
      if (!sp_atomic_u64_load(&s->keys[i], SP_ATOMIC_RELAXED)) {
        s->glyphs[i] = g;
        sp_atomic_u64_store(&s->keys[i], key, SP_ATOMIC_RELEASE);
        break;
      }
    }
    *out = g;
  }
  ek_text_unlock(&s->lock);
  ek_temp_end(temp);
  if (result != EK_SLUG_OK) return result;
  return out->words ? EK_SLUG_OK : EK_SLUG_BLANK;
}

ek_slug_result_t ek_slug_store_add(ek_slug_store_t *s, const u32 *words, u32 count, u32 *offset) {
  *offset = 0;
  if (!count) return EK_SLUG_BLANK;
  if (count > (1u << 16)) return EK_SLUG_TOO_BIG;
  ek_slug_result_t result = EK_SLUG_OK;
  ek_text_lock(&s->lock);
  if (s->used + count > s->capacity) {
    result = EK_SLUG_FULL;
  } else {
    *offset = s->used;
    EK_MEM_COPY(s->words + s->used, words, (u64)count * 4u);
    s->dirty_lo = EK_MIN(s->dirty_lo, s->used);
    s->used += count;
    s->dirty_hi = s->used;
  }
  ek_text_unlock(&s->lock);
  return result;
}

bool ek_slug_take_dirty(ek_slug_store_t *s, u32 *first, u32 *count, const u32 **words) {
  if (s->dirty_lo >= s->dirty_hi) return false;
  *first = s->dirty_lo;
  *count = s->dirty_hi - s->dirty_lo;
  *words = s->words;
  s->dirty_lo = UINT32_MAX;
  s->dirty_hi = 0;
  return true;
}

void ek_slug_mark_dirty(ek_slug_store_t *s, u32 first, u32 count) {
  s->dirty_lo = EK_MIN(s->dirty_lo, first);
  s->dirty_hi = EK_MAX(s->dirty_hi, first + count);
}

u32 ek_slug_used(ek_slug_store_t *s) {
  return s->used;
}

// ---------------------------------------------------------------------------
// The per-pixel evaluation, in C: what shaders/sprite.slang does, line for
// line, so tests can hold it to the rasterizer.

static f32 ek_slug_word_f32(const u32 *w, u32 i) {
  f32 f;
  EK_MEM_COPY(&f, &w[i], 4);
  return f;
}

// Which of a quadratic's two roots cross a ray along +x from the pixel (y1,
// y2, y3: its points' heights relative to the ray): bit 0 the first, bit 1
// the second. Lengyel's table, indexed by which of the three are above.
static u32 ek_slug_root_code(f32 y1, f32 y2, f32 y3) {
  u32 shift = (y1 > 0.0f ? 2u : 0u) | (y2 > 0.0f ? 4u : 0u) | (y3 > 0.0f ? 8u : 0u);
  return (0x2E74u >> shift) & 3u;
}

// The two crossings' positions along the ray: B(t) = a t^2 - 2 b t + c, roots
// of its height without cancellation; a ~ 0 is a line.
static void ek_slug_solve(f32 ay, f32 by, f32 cy, f32 ax, f32 bx, f32 cx, f32 *x1, f32 *x2) {
  f32 t1, t2;
  f32 disc = by * by - ay * cy;
  if (ek_absf(ay) < 1.0f / 65536.0f) {
    t1 = t2 = cy / (2.0f * by);
  } else if (disc <= 0.0f) {
    // The ray passes between the control point and the curve (the root code
    // still says two crossings): a double root at the vertex, which cancels.
    t1 = t2 = by / ay;
  } else {
    f32 d = ek_sqrtf(disc);
    f32 q = by >= 0.0f ? by + d : by - d;
    f32 t_near = q != 0.0f ? cy / q : 0.0f, t_far = q / ay;
    t1 = by >= 0.0f ? t_near : t_far;
    t2 = by >= 0.0f ? t_far : t_near;
  }
  *x1 = (ax * t1 - 2.0f * bx) * t1 + cx;
  *x2 = (ax * t2 - 2.0f * bx) * t2 + cx;
}

// Even-odd: a winding number w (fractional near edges) folds to its
// distance from the nearest even number, so 1 and 3 are in, 0 and 2 out.
static f32 ek_slug_even_odd(f32 w) {
  return ek_absf(w - 2.0f * ek_floorf(w * 0.5f + 0.5f));
}

f32 ek_slug_coverage(const u32 *store, u32 offset, f32 x, f32 y, f32 ppe_x, f32 ppe_y, bool even_odd) {
  const u32 *g = store + offset;
  u32 hbands = g[0] & 0xFFFFu, vbands = g[0] >> 16;
  s32 hb = (s32)ek_floorf(y * ek_slug_word_f32(g, 1) + ek_slug_word_f32(g, 2));
  s32 vb = (s32)ek_floorf(x * ek_slug_word_f32(g, 3) + ek_slug_word_f32(g, 4));
  hb = EK_CLAMP(hb, 0, (s32)hbands - 1);
  vb = EK_CLAMP(vb, 0, (s32)vbands - 1);
  const u32 *curves = g + g[5];
  f32 xcov = 0.0f, xwgt = 0.0f, ycov = 0.0f, ywgt = 0.0f;
  for (u32 axis = 0; axis < 2; axis++) {
    u32 header = g[6u + (axis ? hbands + (u32)vb : (u32)hb)];
    u32 count = header & 0xFFFFu, list = header >> 16;
    f32 ppe = axis ? ppe_y : ppe_x;
    for (u32 k = 0; k < count; k++) {
      const u32 *c = curves + 6u * g[list + k];
      // Points relative to the pixel; for the vertical ray, x and y swap.
      f32 p[6];
      for (u32 i = 0; i < 3; i++) {
        f32 px = ek_slug_word_f32(c, 2 * i) - x, py = ek_slug_word_f32(c, 2 * i + 1) - y;
        p[2 * i] = axis ? py : px;     // along the ray
        p[2 * i + 1] = axis ? px : py; // across it
      }
      if (EK_MAX(p[0], EK_MAX(p[2], p[4])) * ppe < -0.5f) break; // this and every later curve is behind
      u32 code = ek_slug_root_code(p[1], p[3], p[5]);
      if (!code) continue;
      f32 r1, r2;
      ek_slug_solve(p[1] - 2.0f * p[3] + p[5], p[1] - p[3], p[1], p[0] - 2.0f * p[2] + p[4], p[0] - p[2], p[0], &r1,
                    &r2);
      r1 *= ppe;
      r2 *= ppe;
      // Horizontal rays count crossings up, vertical ones down: the winding's sign.
      f32 sign = axis ? -1.0f : 1.0f;
      f32 *cov = axis ? &ycov : &xcov, *wgt = axis ? &ywgt : &xwgt;
      if (code & 1u) {
        *cov += sign * EK_CLAMP(r1 + 0.5f, 0.0f, 1.0f);
        *wgt = EK_MAX(*wgt, EK_CLAMP(1.0f - ek_absf(r1) * 2.0f, 0.0f, 1.0f));
      }
      if (code & 2u) {
        *cov -= sign * EK_CLAMP(r2 + 0.5f, 0.0f, 1.0f);
        *wgt = EK_MAX(*wgt, EK_CLAMP(1.0f - ek_absf(r2) * 2.0f, 0.0f, 1.0f));
      }
    }
  }
  if (even_odd) {
    xcov = ek_slug_even_odd(xcov);
    ycov = ek_slug_even_odd(ycov);
  }
  // Each ray's coverage, weighted by how close its nearest crossing is (a ray
  // grazing an edge knows little); with no crossing near, the smaller.
  f32 c = ek_absf(xcov * xwgt + ycov * ywgt) / EK_MAX(xwgt + ywgt, 1.0f / 65536.0f);
  c = EK_MAX(c, EK_MIN(ek_absf(xcov), ek_absf(ycov)));
  return EK_CLAMP(c, 0.0f, 1.0f);
}

const u32 *ek_slug_words(ek_slug_store_t *s) {
  return s->words;
}
