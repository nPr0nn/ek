// QOI (qoiformat.org): lossless, a page of code, many times faster than PNG.

static u32 ek_qoi_slot(const u8 *p) { return ((u32)p[0] * 3u + (u32)p[1] * 5u + (u32)p[2] * 7u + (u32)p[3] * 11u) & 63u; }
static u32 ek_qoi_u32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void ek_qoi_put_u32(u8 *p, u32 v) { p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v; }

static sp_mem_slice_t ek_qoi_encode(ek_arena_t *arena, ek_image_t image, bool opaque) {
  u64 n = (u64)image.width * image.height, at = 14;
  u8 *out = ek_arena_push_no_zero(arena, n * 5u + 22u, 16), seen[64][4], last[4] = { 0, 0, 0, 255 };
  EK_MEM_ZERO(seen, sizeof(seen));
  EK_MEM_COPY(out, "qoif", 4);
  ek_qoi_put_u32(out + 4, image.width);
  ek_qoi_put_u32(out + 8, image.height);
  out[12] = opaque ? 3 : 4;
  out[13] = 0;
  u32 run = 0;
  for (u64 i = 0; i < n; i++) {
    const u8 *p = image.rgba + i * 4u;
    if (EK_MEM_EQ(p, last, 4)) {
      if (++run == 62u || i + 1u == n) out[at++] = (u8)(0xC0u | (run - 1u)), run = 0;
      continue;
    }
    if (run) out[at++] = (u8)(0xC0u | (run - 1u)), run = 0;
    u32 slot = ek_qoi_slot(p);
    if (EK_MEM_EQ(seen[slot], p, 4)) {
      out[at++] = (u8)slot;
    } else {
      EK_MEM_COPY(seen[slot], p, 4);
      if (p[3] == last[3]) {
        s32 dr = (s8)(u8)(p[0] - last[0]), dg = (s8)(u8)(p[1] - last[1]), db = (s8)(u8)(p[2] - last[2]), rg = dr - dg, bg = db - dg;
        if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
          out[at++] = (u8)(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2));
        } else if (dg >= -32 && dg <= 31 && rg >= -8 && rg <= 7 && bg >= -8 && bg <= 7) {
          out[at++] = (u8)(0x80 | (dg + 32));
          out[at++] = (u8)((rg + 8) << 4 | (bg + 8));
        } else {
          out[at++] = 0xFE;
          EK_MEM_COPY(out + at, p, 3);
          at += 3;
        }
      } else {
        out[at++] = 0xFF;
        EK_MEM_COPY(out + at, p, 4);
        at += 4;
      }
    }
    EK_MEM_COPY(last, p, 4);
  }
  EK_MEM_ZERO(out + at, 7);
  out[at + 7] = 1;
  return (sp_mem_slice_t){ out, at + 8u };
}

static bool ek_qoi_is(sp_mem_slice_t f) { return f.len >= 14 && EK_MEM_EQ(f.data, "qoif", 4); }

static ek_err_t ek_qoi_decode(ek_arena_t *arena, sp_mem_slice_t f, ek_image_t *out) {
  u32 w = ek_qoi_u32(f.data + 4), h = ek_qoi_u32(f.data + 8);
  // A byte makes 62 pixels at the most: a header that claims more is not believed.
  if (!w || !h || w > EK_IMAGE_MAX_SIDE || h > EK_IMAGE_MAX_SIDE || (u64)w * h > f.len * 62u || (u64)w * h > EK_IMAGE_MAX_PIXELS) return EK_ERR_INVALID_DATA;
  ek_temp_t undo = ek_temp_begin(arena);
  *out = ek_image_alloc(arena, w, h, false);
  if (!out->rgba) return EK_ERR_OUT_OF_MEMORY;
  u8 seen[64][4], px[4] = { 0, 0, 0, 255 };
  EK_MEM_ZERO(seen, sizeof(seen));
  u64 at = 14, n = (u64)w * h;
  u32 run = 0;
  for (u64 i = 0; i < n; i++) {
    if (run) {
      run--;
    } else {
      if (at >= f.len) goto bad;
      u32 b = f.data[at++];
      if (b == 0xFE || b == 0xFF) {
        u32 c = b == 0xFE ? 3u : 4u;
        if (f.len - at < c) goto bad;
        EK_MEM_COPY(px, f.data + at, c);
        at += c;
      } else if (b >> 6 == 0) {
        EK_MEM_COPY(px, seen[b], 4);
      } else if (b >> 6 == 1) {
        px[0] = (u8)(px[0] + (b >> 4 & 3u) - 2u);
        px[1] = (u8)(px[1] + (b >> 2 & 3u) - 2u);
        px[2] = (u8)(px[2] + (b & 3u) - 2u);
      } else if (b >> 6 == 2) {
        if (at >= f.len) goto bad;
        u32 c = f.data[at++], g = (b & 63u) - 32u;
        px[0] = (u8)(px[0] + g + (c >> 4) - 8u);
        px[1] = (u8)(px[1] + g);
        px[2] = (u8)(px[2] + g + (c & 15u) - 8u);
      } else {
        run = b & 63u;
      }
      EK_MEM_COPY(seen[ek_qoi_slot(px)], px, 4);
    }
    EK_MEM_COPY(out->rgba + i * 4u, px, 4);
  }
  return EK_OK;
bad:
  ek_temp_end(undo);
  *out = (ek_image_t){0};
  return EK_ERR_INVALID_DATA;
}
