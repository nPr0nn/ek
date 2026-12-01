// GIF writing (ek_image.h): a palette a frame, LZW. Opaque films keep what
// didn't change from one frame to the next: only the rect that did is
// written, transparent where it is the same.

typedef struct {
  u8 *out;
  u64 at, cap;   // cap: what the worst case needs, so nothing is checked
  u32 bits, have;
  u64 block;     // where the open sub-block's length byte is
} ek_gif_t;

static void ek_gif_byte(ek_gif_t *g, u32 v) {
  EK_ASSERT(g->at < g->cap);
  g->out[g->at++] = (u8)v;
}
static void ek_gif_u16(ek_gif_t *g, u32 v) {
  ek_gif_byte(g, v);
  ek_gif_byte(g, v >> 8);
}

static void ek_gif_data(ek_gif_t *g, u32 v) {
  if (g->at - g->block > 255u) { // full: the next one
    g->out[g->block] = 255;
    g->block = g->at;
    ek_gif_byte(g, 0);
  }
  ek_gif_byte(g, v);
}

static void ek_gif_code(ek_gif_t *g, u32 code, u32 size) {
  g->bits |= code << g->have;
  g->have += size;
  while (g->have >= 8u) {
    ek_gif_data(g, g->bits & 255u);
    g->bits >>= 8;
    g->have -= 8u;
  }
}

#define EK_GIF_HASH 8192u
static void ek_gif_lzw(ek_gif_t *g, ek_arena_t *scratch, const u8 *px, u64 count) {
  ek_temp_t t = ek_temp_begin(scratch);
  u32 *keys = EK_PUSH_ARRAY(scratch, u32, EK_GIF_HASH); // (prefix << 8 | byte) + 1; 0: free
  u16 *codes = EK_PUSH_ARRAY(scratch, u16, EK_GIF_HASH);
  u32 next = 258, size = 9;
  g->bits = g->have = 0;
  ek_gif_byte(g, 8);
  g->block = g->at;
  ek_gif_byte(g, 0);
  ek_gif_code(g, 256, size);
  u32 prefix = px[0];
  for (u64 i = 1; i < count; i++) {
    u32 key = (prefix << 8 | px[i]) + 1u, h = key * 2654435761u >> 19;
    while (keys[h] && keys[h] != key) h = (h + 1u) & (EK_GIF_HASH - 1u);
    if (keys[h]) {
      prefix = codes[h];
      continue;
    }
    ek_gif_code(g, prefix, size);
    if (next == 4096u) {
      ek_gif_code(g, 256, size);
      EK_MEM_ZERO(keys, EK_GIF_HASH * sizeof(u32));
      next = 258;
      size = 9;
    } else {
      if (next == 1u << size && size < 12u) size++;
      keys[h] = key;
      codes[h] = (u16)next++;
    }
    prefix = px[i];
  }
  ek_gif_code(g, prefix, size);
  if (next == 1u << size && size < 12u) size++;
  ek_gif_code(g, 257, size);
  if (g->have) ek_gif_data(g, g->bits & 255u);
  g->out[g->block] = (u8)(g->at - g->block - 1u);
  ek_gif_byte(g, 0);
  ek_temp_end(t);
}

sp_mem_slice_t ek_image_encode_gif(ek_arena_t *arena, ek_arena_t *scratch, const ek_image_frame_t *frames, u32 count, const ek_gif_desc_t *how) {
  EK_ASSERT(arena != scratch);
  ek_gif_desc_t d = how ? *how : (ek_gif_desc_t){0};
  u32 colors = d.colors ? EK_CLAMP(d.colors, 2u, 255u) : 255u; // one is left for transparent
  if (!count || !ek_image_valid(frames[0].image)) return (sp_mem_slice_t){0};
  u32 w = frames[0].image.width, h = frames[0].image.height;
  if (w > 0xFFFFu || h > 0xFFFFu) return (sp_mem_slice_t){0};
  bool film = true;
  for (u32 f = 0; f < count; f++) {
    ek_image_t i = frames[f].image;
    if (i.width != w || i.height != h || !i.rgba) {
      EK_LOG(EK_LOG_WARN, "image", "gif: frame {} isn't the first one's size", sp_fmt_uint(f));
      return (sp_mem_slice_t){0};
    }
    for (u64 k = 0; k < (u64)w * h && film; k++) film = i.rgba[k * 4u + 3u] >= 128u;
  }
  ek_temp_t t = ek_temp_begin(scratch);
  // 12 bits a pixel at the most, a length byte every 255, a palette a frame.
  u64 cap = 64u + (u64)count * (1024u + (u64)w * h * 2u);
  ek_gif_t g = { .out = ek_arena_push_no_zero(scratch, cap, 16), .cap = cap };
  u16 *index = EK_PUSH_ARRAY_NO_ZERO(scratch, u16, (u64)w * h);
  u8 *line = EK_PUSH_ARRAY_NO_ZERO(scratch, u8, (u64)w * h);
  ek_image_t seen = ek_image_alloc(scratch, w, h, true); // what a viewer shows so far
  EK_MEM_COPY(g.out, "GIF89a", 6);
  g.at = 6;
  ek_gif_u16(&g, w);
  ek_gif_u16(&g, h);
  ek_gif_byte(&g, 0x70); // no global palette
  ek_gif_u16(&g, 0);
  if (count > 1u) {
    const u8 loop[16] = { 0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1 };
    for (u32 i = 0; i < 16u; i++) ek_gif_byte(&g, loop[i]);
    ek_gif_u16(&g, d.loops);
    ek_gif_byte(&g, 0);
  }
  f64 time = 0, shown = 0; // rounding delays to hundredths must not add up
  for (u32 f = 0; f < count; f++) {
    ek_image_t image = frames[f].image;
    ek_color_t palette[256];
    EK_MEM_ZERO(palette, sizeof(palette));
    u32 n = ek_image_palette(scratch, image, palette, colors);
    ek_image_index(scratch, image, palette, n, n ? d.dither : EK_DITHER_NONE, index);
    u32 x0 = 0, y0 = 0, x1 = w, y1 = h;
    bool keep = film && f > 0;
    if (keep) { // the rect that changed, as the viewer sees it
      x0 = w, y0 = h, x1 = 0, y1 = 0;
      for (u32 y = 0; y < h; y++) {
        for (u32 x = 0; x < w; x++) {
          if (EK_MEM_EQ(ek_image_px(seen, x, y), &palette[index[(u64)y * w + x]], 3)) continue;
          x0 = EK_MIN(x0, x), x1 = EK_MAX(x1, x + 1u), y0 = EK_MIN(y0, y), y1 = y + 1u;
        }
      }
      if (x1 <= x0) x0 = y0 = 0, x1 = y1 = 1;
    }
    u64 at = 0;
    for (u32 y = y0; y < y1; y++) {
      for (u32 x = x0; x < x1; x++) {
        u32 k = index[(u64)y * w + x];
        u8 *s = ek_image_px(seen, x, y);
        bool same = keep && EK_MEM_EQ(s, &palette[k], 3);
        line[at++] = same || k >= n ? 255u : (u8)k;
        if (k < n) ek_image_put(s, palette[k]);
      }
    }
    time += (f64)EK_MAX(frames[f].seconds, 0.0f);
    u32 delay = (u32)EK_CLAMP(time * 100.0 + 0.5 - shown, 0.0, 65535.0);
    if (count > 1u && delay < 2u) delay = 2; // less is played as a tenth of a second
    shown += (f64)delay;
    ek_gif_byte(&g, 0x21);
    ek_gif_byte(&g, 0xF9);
    ek_gif_byte(&g, 4);
    ek_gif_byte(&g, (film ? 1u : 2u) << 2 | 1u); // left there, or cleared for the next; has a transparent entry
    ek_gif_u16(&g, delay);
    ek_gif_byte(&g, 255);
    ek_gif_byte(&g, 0);
    ek_gif_byte(&g, 0x2C);
    ek_gif_u16(&g, x0);
    ek_gif_u16(&g, y0);
    ek_gif_u16(&g, x1 - x0);
    ek_gif_u16(&g, y1 - y0);
    ek_gif_byte(&g, 0x87); // 256 colours of its own
    for (u32 i = 0; i < 256u; i++) ek_gif_byte(&g, palette[i].r), ek_gif_byte(&g, palette[i].g), ek_gif_byte(&g, palette[i].b);
    ek_gif_lzw(&g, scratch, line, at);
  }
  ek_gif_byte(&g, 0x3B);
  sp_mem_slice_t out = { ek_arena_push_no_zero(arena, g.at, 16), g.at };
  EK_MEM_COPY(out.data, g.out, g.at);
  ek_temp_end(t);
  return out;
}
