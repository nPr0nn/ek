// Palettes (ek_image.h): chosen by median cut in OKLab, refined by a few
// rounds of k-means; pictures reduced to one, with or without dither.

#define EK_PALETTE_BINS 32768u // 5 bits a channel
typedef struct { ek_vec3_t lab; f32 weight; } ek_palette_bin_t;
typedef struct { u32 first, count; } ek_palette_box_t;

static f32 ek_palette_axis(const ek_palette_bin_t *b, u32 axis) { return axis == 0 ? b->lab.x : axis == 1u ? b->lab.y : b->lab.z; }

u32 ek_image_palette(ek_arena_t *scratch, ek_image_t image, ek_color_t *out, u32 cap) {
  if (!ek_image_valid(image) || !cap) return 0;
  cap = EK_MIN(cap, 256u);
  ek_temp_t t = ek_temp_begin(scratch);
  u32 *counts = EK_PUSH_ARRAY(scratch, u32, EK_PALETTE_BINS), n = 0;
  u32 (*sums)[3] = ek_arena_push(scratch, (u64)EK_PALETTE_BINS * sizeof(u32) * 3u, 16);
  u64 total = (u64)image.width * image.height, step = total / 4194304u + 1u; // enough of a huge one
  for (u64 i = 0; i < total; i += step) {
    const u8 *p = image.rgba + i * 4u;
    if (p[3] < 128u) continue;
    u32 bin = (u32)(p[0] >> 3) << 10 | (u32)(p[1] >> 3) << 5 | (u32)(p[2] >> 3);
    counts[bin]++;
    for (u32 c = 0; c < 3u; c++) sums[bin][c] += p[c];
  }
  ek_palette_bin_t *bins = EK_PUSH_ARRAY(scratch, ek_palette_bin_t, EK_PALETTE_BINS), *tmp = EK_PUSH_ARRAY(scratch, ek_palette_bin_t, EK_PALETTE_BINS);
  for (u32 i = 0; i < EK_PALETTE_BINS; i++) {
    if (!counts[i]) continue;
    u32 h = counts[i] / 2u;
    ek_color_t mean = { (u8)((sums[i][0] + h) / counts[i]), (u8)((sums[i][1] + h) / counts[i]), (u8)((sums[i][2] + h) / counts[i]), 255 };
    bins[n++] = (ek_palette_bin_t){ ek_color_to_oklab(mean), (f32)counts[i] };
  }
  if (!n) {
    ek_temp_end(t);
    return 0;
  }
  u64 *keys = EK_PUSH_ARRAY(scratch, u64, n), *tmp_keys = EK_PUSH_ARRAY(scratch, u64, n);
  u32 *order = EK_PUSH_ARRAY(scratch, u32, n), *tmp_order = EK_PUSH_ARRAY(scratch, u32, n);
  ek_palette_box_t boxes[256] = { { 0, n } };
  f32 spread[256];
  u32 axes[256], count = 1;
  for (u32 fresh = 0;;) {
    for (; fresh < count; fresh++) { // the box's widest axis, by variance
      f32 w = 0, mean[3] = { 0, 0, 0 }, var[3] = { 0, 0, 0 };
      const ek_palette_bin_t *b = bins + boxes[fresh].first;
      for (u32 i = 0; i < boxes[fresh].count; i++) {
        w += b[i].weight;
        for (u32 a = 0; a < 3u; a++) mean[a] += ek_palette_axis(b + i, a) * b[i].weight;
      }
      for (u32 a = 0; a < 3u; a++) mean[a] /= w;
      for (u32 i = 0; i < boxes[fresh].count; i++) {
        for (u32 a = 0; a < 3u; a++) var[a] += (ek_palette_axis(b + i, a) - mean[a]) * (ek_palette_axis(b + i, a) - mean[a]) * b[i].weight;
      }
      axes[fresh] = var[0] >= var[1] && var[0] >= var[2] ? 0u : var[1] >= var[2] ? 1u : 2u;
      spread[fresh] = boxes[fresh].count > 1u ? var[axes[fresh]] : 0.0f;
    }
    u32 widest = 0;
    for (u32 i = 1; i < count; i++) if (spread[i] > spread[widest]) widest = i;
    if (count >= cap || !(spread[widest] > 0.0f)) break;
    ek_palette_box_t box = boxes[widest];
    ek_palette_bin_t *b = bins + box.first;
    f32 w = 0, half = 0;
    for (u32 i = 0; i < box.count; i++) {
      keys[i] = ek_sort_f32_key(ek_palette_axis(b + i, axes[widest]));
      order[i] = i;
      tmp[i] = b[i];
      w += b[i].weight;
    }
    ek_sort_u64(keys, order, tmp_keys, tmp_order, box.count, 0, 32);
    for (u32 i = 0; i < box.count; i++) b[i] = tmp[order[i]];
    u32 cut = 0;
    while (cut + 1u < box.count - 1u && half + b[cut].weight < w * 0.5f) half += b[cut++].weight;
    cut++;
    boxes[widest] = (ek_palette_box_t){ box.first, cut };
    boxes[count++] = (ek_palette_box_t){ box.first + cut, box.count - cut };
    // The half left in place is measured again with the new one.
    ek_palette_box_t moved = boxes[widest];
    boxes[widest] = boxes[count - 2u];
    if (widest != count - 2u) {
      spread[widest] = spread[count - 2u];
      axes[widest] = axes[count - 2u];
    }
    boxes[count - 2u] = moved;
    fresh = count - 2u;
  }
  ek_vec3_t middle[256];
  for (u32 k = 0; k < count; k++) {
    ek_vec3_t s = {0};
    f32 w = 0;
    for (u32 i = boxes[k].first; i < boxes[k].first + boxes[k].count; i++) {
      s.x += bins[i].lab.x * bins[i].weight, s.y += bins[i].lab.y * bins[i].weight, s.z += bins[i].lab.z * bins[i].weight;
      w += bins[i].weight;
    }
    middle[k] = (ek_vec3_t){ s.x / w, s.y / w, s.z / w };
  }
  for (u32 round = 0; round < 4u; round++) {
    ek_vec4_t s[256];
    EK_MEM_ZERO(s, sizeof(s));
    for (u32 i = 0; i < n; i++) {
      u32 best = 0;
      f32 d = 1e9f;
      for (u32 k = 0; k < count; k++) {
        f32 x = bins[i].lab.x - middle[k].x, y = bins[i].lab.y - middle[k].y, z = bins[i].lab.z - middle[k].z, e = x * x + y * y + z * z;
        if (e < d) d = e, best = k;
      }
      f32 w = bins[i].weight;
      s[best].x += bins[i].lab.x * w, s[best].y += bins[i].lab.y * w, s[best].z += bins[i].lab.z * w, s[best].w += w;
    }
    for (u32 k = 0; k < count; k++) if (s[k].w > 0.0f) middle[k] = (ek_vec3_t){ s[k].x / s[k].w, s[k].y / s[k].w, s[k].z / s[k].w };
  }
  for (u32 k = 0; k < count; k++) out[k] = ek_color_oklab(middle[k], 1.0f);
  ek_temp_end(t);
  return count;
}

// The nearest entry, by eye (OKLab), remembered per 6-bit cell: what falls in the same cell gets the same answer.
typedef struct {
  ek_vec3_t lab[256];
  u32 count;
  u16 *cells; // 262144; 0: not asked yet
} ek_palette_near_t;

static void ek_palette_near_init(ek_palette_near_t *p, ek_arena_t *arena, const ek_color_t *palette, u32 count) {
  p->count = EK_MIN(count, 256u);
  for (u32 i = 0; i < p->count; i++) p->lab[i] = ek_color_to_oklab(palette[i]);
  p->cells = EK_PUSH_ARRAY(arena, u16, 262144);
}

static u32 ek_palette_nearest(ek_palette_near_t *p, ek_color_t c) {
  u16 *cell = &p->cells[(u32)(c.r >> 2) << 12 | (u32)(c.g >> 2) << 6 | (u32)(c.b >> 2)];
  if (*cell) return *cell - 1u;
  ek_vec3_t o = ek_color_to_oklab((ek_color_t){ (u8)((c.r & 252u) | (c.r >> 6)), (u8)((c.g & 252u) | (c.g >> 6)), (u8)((c.b & 252u) | (c.b >> 6)), 255 });
  u32 best = 0;
  f32 d = 1e9f;
  for (u32 k = 0; k < p->count; k++) {
    f32 x = o.x - p->lab[k].x, y = o.y - p->lab[k].y, z = o.z - p->lab[k].z, e = x * x + y * y + z * z;
    if (e < d) d = e, best = k;
  }
  *cell = (u16)(best + 1u);
  return best;
}

// Each pixel's entry into out (transparent ones: count).
static void ek_image_index(ek_arena_t *scratch, ek_image_t image, const ek_color_t *palette, u32 count, ek_dither_t dither, u16 *out) {
  const u8 bayer[64] = { 0, 32, 8, 40, 2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4, 36, 14, 46, 6, 38, 60, 28, 52, 20, 62, 30, 54, 22,
                         3, 35, 11, 43, 1, 33, 9, 41, 51, 19, 59, 27, 49, 17, 57, 25, 15, 47, 7, 39, 13, 45, 5, 37, 63, 31, 55, 23, 61, 29, 53, 21 };
  ek_temp_t t = ek_temp_begin(scratch);
  ek_palette_near_t *near_by = EK_PUSH(scratch, ek_palette_near_t);
  ek_palette_near_init(near_by, scratch, palette, count);
  u32 w = image.width;
  f32 step = 255.0f / EK_MAX(ek_cbrtf((f32)count) - 1.0f, 1.0f); // about how far entries are apart
  // Errors spread in linear light: the light of an area stays.
  f32 *now = EK_PUSH_ARRAY(scratch, f32, (u64)(w + 2u) * 3u), *next = EK_PUSH_ARRAY(scratch, f32, (u64)(w + 2u) * 3u);
  for (u32 y = 0; y < image.height; y++) {
    EK_MEM_ZERO(next, (u64)(w + 2u) * 3u * sizeof(f32));
    for (u32 k = 0; k < w; k++) {
      bool back = dither == EK_DITHER_DIFFUSE && (y & 1u); // every other row right to left: no worms
      u32 x = back ? w - 1u - k : k;
      const u8 *p = ek_image_px(image, x, y);
      u16 *o = &out[(u64)y * w + x];
      if (p[3] < 128u) {
        *o = (u16)count;
        continue;
      }
      ek_color_t c = { p[0], p[1], p[2], 255 };
      if (dither == EK_DITHER_ORDERED) {
        f32 off = (((f32)bayer[(y & 7u) * 8u + (x & 7u)] + 0.5f) / 64.0f - 0.5f) * step;
        c.r = (u8)EK_CLAMP((f32)c.r + off + 0.5f, 0.0f, 255.0f);
        c.g = (u8)EK_CLAMP((f32)c.g + off + 0.5f, 0.0f, 255.0f);
        c.b = (u8)EK_CLAMP((f32)c.b + off + 0.5f, 0.0f, 255.0f);
      }
      f32 want[3];
      if (dither == EK_DITHER_DIFFUSE) {
        for (u32 i = 0; i < 3u; i++) want[i] = EK_CLAMP(ek_srgb_linear[p[i]] + now[(x + 1u) * 3u + i], -1.0f, 2.0f);
        c = (ek_color_t){ ek_srgb_from_linear(want[0]), ek_srgb_from_linear(want[1]), ek_srgb_from_linear(want[2]), 255 };
      }
      u32 best = ek_palette_nearest(near_by, c);
      *o = (u16)best;
      if (dither != EK_DITHER_DIFFUSE) continue;
      const f32 got[3] = { ek_srgb_linear[palette[best].r], ek_srgb_linear[palette[best].g], ek_srgb_linear[palette[best].b] };
      u32 ahead = back ? x : x + 2u, behind = back ? x + 2u : x;
      for (u32 i = 0; i < 3u; i++) {
        f32 e = want[i] - got[i];
        now[ahead * 3u + i] += e * (7.0f / 16.0f);
        next[behind * 3u + i] += e * (3.0f / 16.0f);
        next[(x + 1u) * 3u + i] += e * (5.0f / 16.0f);
        next[ahead * 3u + i] += e * (1.0f / 16.0f);
      }
    }
    f32 *swap = now;
    now = next;
    next = swap;
  }
  ek_temp_end(t);
}

void ek_image_quantize(ek_arena_t *scratch, ek_image_t image, const ek_color_t *palette, u32 count, ek_dither_t dither) {
  if (!ek_image_valid(image) || !count) return;
  count = EK_MIN(count, 256u);
  ek_temp_t t = ek_temp_begin(scratch);
  u16 *index = EK_PUSH_ARRAY_NO_ZERO(scratch, u16, (u64)image.width * image.height);
  ek_image_index(scratch, image, palette, count, dither, index);
  for (u64 i = 0; i < (u64)image.width * image.height; i++) {
    u8 *p = image.rgba + i * 4u;
    ek_image_put(p, index[i] < count ? (ek_color_t){ palette[index[i]].r, palette[index[i]].g, palette[index[i]].b, 255 } : (ek_color_t){0});
  }
  ek_temp_end(t);
}
