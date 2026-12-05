// Variable fonts (ek_ttf.h): fvar's axes and named instances, avar's mappings, the item variation store (CFF2
// blends, HVAR, VVAR, MVAR) and gvar's glyph deltas, with inferred deltas for the points a tuple leaves out (IUP).
// Normalized coordinates are F2Dot14 values held as f32, rounded to 1/16384 as the specification asks. avar
// version 2's extra mapping (an axis index map and its own variation store) isn't read: its segment maps are.

static inline f32 ek_ttf_f2dot14(sp_mem_slice_t d, u64 at) {
  return (f32)ek_ttf_rs16(d, at) / 16384.0f;
}

static inline f32 ek_ttf_fixed(sp_mem_slice_t d, u64 at) {
  return (f32)ek_ttf_rs32(d, at) / 65536.0f;
}

// v in -2..2 (NaN gives 0).
static inline f32 ek_ttf_round14(f32 v) {
  if (!(v >= -2.0f && v <= 2.0f)) return 0.0f;
  f32 s = v * 16384.0f;
  return (f32)(s32)(s < 0.0f ? s - 0.5f : s + 0.5f) / 16384.0f;
}

static void ek_ttf_var_open(ek_ttf_t *f) {
  sp_mem_slice_t d = f->file;
  u64 fvar = f->fvar.offset;
  if (f->fvar.length < 16 || ek_ttf_r16(d, fvar) != 1) return;
  u32 axes = ek_ttf_r16(d, fvar + 8u), size = ek_ttf_r16(d, fvar + 10u);
  u64 first = fvar + ek_ttf_r16(d, fvar + 4u);
  if (!axes || axes > EK_TTF_MAX_AXES || size < 20 || first + (u64)axes * size > ek_ttf_end(f->fvar)) return;
  f->axis_count = axes;
}

u32 ek_ttf_axes(const ek_ttf_t *f, ek_ttf_axis_t *out, u32 cap) {
  sp_mem_slice_t d = f->file;
  u64 fvar = f->fvar.offset, first = fvar + ek_ttf_r16(d, fvar + 4u);
  u32 size = ek_ttf_r16(d, fvar + 10u);
  for (u32 i = 0; i < f->axis_count && i < cap; i++) {
    u64 a = first + (u64)i * size;
    out[i] = (ek_ttf_axis_t){
      .tag = ek_ttf_r32(d, a),
      .min = ek_ttf_fixed(d, a + 4u),
      .def = ek_ttf_fixed(d, a + 8u),
      .max = ek_ttf_fixed(d, a + 12u),
      .hidden = (ek_ttf_r16(d, a + 16u) & 1u) != 0,
      .name_id = (u16)ek_ttf_r16(d, a + 18u),
    };
  }
  return f->axis_count;
}

u32 ek_ttf_named_instances(const ek_ttf_t *f) {
  if (!f->axis_count) return 0;
  sp_mem_slice_t d = f->file;
  u64 fvar = f->fvar.offset;
  u32 n = ek_ttf_r16(d, fvar + 12u), size = ek_ttf_r16(d, fvar + 14u);
  u64 first = fvar + ek_ttf_r16(d, fvar + 4u) + (u64)f->axis_count * ek_ttf_r16(d, fvar + 10u);
  if (size < 4u + 4u * f->axis_count) return 0;
  u64 room = ek_ttf_end(f->fvar) > first ? (ek_ttf_end(f->fvar) - first) / size : 0u;
  return (u32)EK_MIN((u64)n, room);
}

bool ek_ttf_named_instance(const ek_ttf_t *f, u32 index, f32 *coords, u32 cap, u16 *name_id) {
  if (index >= ek_ttf_named_instances(f)) return false;
  sp_mem_slice_t d = f->file;
  u64 fvar = f->fvar.offset;
  u64 first = fvar + ek_ttf_r16(d, fvar + 4u) + (u64)f->axis_count * ek_ttf_r16(d, fvar + 10u);
  u64 rec = first + (u64)index * ek_ttf_r16(d, fvar + 14u);
  if (name_id) *name_id = (u16)ek_ttf_r16(d, rec);
  for (u32 i = 0; i < f->axis_count && i < cap; i++) coords[i] = ek_ttf_fixed(d, rec + 4u + 4u * (u64)i);
  return true;
}

// avar's segment map for an axis: piecewise linear through its (from, to) pairs.
static f32 ek_ttf_avar_map(const ek_ttf_t *f, u32 axis, f32 v) {
  sp_mem_slice_t d = f->file;
  u64 avar = f->avar.offset, end = ek_ttf_end(f->avar);
  if (f->avar.length < 8 || (ek_ttf_r16(d, avar) != 1 && ek_ttf_r16(d, avar) != 2)) return v;
  if (ek_ttf_r16(d, avar + 6u) != f->axis_count) return v;
  u64 map = avar + 8u;
  for (u32 a = 0;; a++) {
    u32 n = ek_ttf_r16(d, map);
    if (map + 2u + 4u * (u64)n > end) return v;
    if (a == axis) {
      if (!n) return v;
      f32 from0 = ek_ttf_f2dot14(d, map + 2u), to0 = ek_ttf_f2dot14(d, map + 4u);
      if (v <= from0) return to0 + (v - from0); // outside the map: shifted, as HarfBuzz and FreeType do
      for (u32 i = 1; i < n; i++) {
        f32 from1 = ek_ttf_f2dot14(d, map + 2u + 4u * (u64)i), to1 = ek_ttf_f2dot14(d, map + 4u + 4u * (u64)i);
        if (v <= from1) return from1 == from0 ? to1 : to0 + (to1 - to0) * (v - from0) / (from1 - from0);
        from0 = from1, to0 = to1;
      }
      return to0 + (v - from0);
    }
    map += 2u + 4u * (u64)n;
  }
}

void ek_ttf_set_variation(ek_ttf_t *f, const f32 *user, u32 count) {
  if (!f->axis_count) return;
  ek_ttf_axis_t axes[EK_TTF_MAX_AXES];
  ek_ttf_axes(f, axes, EK_TTF_MAX_AXES);
  f->varied = false;
  for (u32 i = 0; i < f->axis_count; i++) {
    ek_ttf_axis_t a = axes[i];
    f32 v = i < count ? user[i] : a.def, n = 0.0f;
    v = EK_CLAMP(v, a.min, a.max);
    if (v < a.def && a.def > a.min) n = (v - a.def) / (a.def - a.min);
    else if (v > a.def && a.max > a.def) n = (v - a.def) / (a.max - a.def);
    n = ek_ttf_avar_map(f, i, ek_ttf_round14(n));
    f->coords[i] = ek_ttf_round14(EK_CLAMP(n, -1.0f, 1.0f)); // a broken map may send it anywhere (or to NaN: 0)
    f->varied |= f->coords[i] != 0.0f;
  }
}

// -------------------------------------------------------------------------------------------------------------------
// The item variation store.

// How much one axis of a region (start, peak, end) applies at coordinate v.
static f32 ek_ttf_axis_scalar(f32 start, f32 peak, f32 end, f32 v) {
  if (start > peak || peak > end || (start < 0.0f && end > 0.0f && peak != 0.0f) || peak == 0.0f || v == peak) {
    return 1.0f;
  }
  if (v <= start || v >= end) return 0.0f;
  return v < peak ? (v - start) / (peak - start) : (end - v) / (end - peak);
}

static f32 ek_ttf_region_scalar(const ek_ttf_t *f, u64 regions, u32 region) {
  sp_mem_slice_t d = f->file;
  u32 axes = ek_ttf_r16(d, regions), count = ek_ttf_r16(d, regions + 2u);
  if (region >= count) return 0.0f;
  u64 r = regions + 4u + (u64)region * axes * 6u;
  f32 s = 1.0f;
  for (u32 a = 0; a < axes && s != 0.0f; a++) {
    f32 v = a < f->axis_count ? f->coords[a] : 0.0f;
    s *= ek_ttf_axis_scalar(ek_ttf_f2dot14(d, r + 6u * a), ek_ttf_f2dot14(d, r + 6u * a + 2u),
                            ek_ttf_f2dot14(d, r + 6u * a + 4u), v);
  }
  return s;
}

// The item variation data `outer` of the store at `store` (in the file): its offset, 0 when absent.
static u64 ek_ttf_ivs_data(const ek_ttf_t *f, u64 store, u32 outer, u64 *regions) {
  sp_mem_slice_t d = f->file;
  if (!store || ek_ttf_r16(d, store) != 1 || outer >= ek_ttf_r16(d, store + 6u)) return 0;
  *regions = store + ek_ttf_r32(d, store + 2u);
  u32 off = ek_ttf_r32(d, store + 8u + 4u * (u64)outer);
  return off ? store + off : 0u;
}

// The scalars of the regions item variation data `outer` uses (up to cap written): their count.
static u32 ek_ttf_ivs_scalars(const ek_ttf_t *f, u64 store, u32 outer, f32 *out, u32 cap) {
  u64 regions, data = ek_ttf_ivs_data(f, store, outer, &regions);
  if (!data) return 0;
  sp_mem_slice_t d = f->file;
  u32 n = ek_ttf_r16(d, data + 4u);
  for (u32 i = 0; i < n && i < cap; i++) {
    out[i] = f->varied ? ek_ttf_region_scalar(f, regions, ek_ttf_r16(d, data + 6u + 2u * (u64)i)) : 0.0f;
  }
  return out ? EK_MIN(n, cap) : n;
}

// The delta of item (outer, inner) at the font's coordinates.
static f32 ek_ttf_ivs_delta(const ek_ttf_t *f, u64 store, u32 outer, u32 inner) {
  if (!f->varied) return 0.0f;
  u64 regions, data = ek_ttf_ivs_data(f, store, outer, &regions);
  if (!data) return 0.0f;
  sp_mem_slice_t d = f->file;
  u32 items = ek_ttf_r16(d, data), words = ek_ttf_r16(d, data + 2u), n = ek_ttf_r16(d, data + 4u);
  bool longs = (words & 0x8000u) != 0;
  words &= 0x7FFFu;
  if (inner >= items || words > n) return 0.0f;
  u32 big = longs ? 4u : 2u, narrow = longs ? 2u : 1u;
  u64 row = data + 6u + 2u * (u64)n + (u64)inner * ((u64)words * big + (u64)(n - words) * narrow);
  f32 sum = 0.0f;
  for (u32 i = 0; i < n; i++) {
    s32 v;
    if (i < words) v = longs ? ek_ttf_rs32(d, row + 4u * (u64)i) : ek_ttf_rs16(d, row + 2u * (u64)i);
    else {
      u64 at = row + (u64)words * big + (u64)(i - words) * narrow;
      v = longs ? ek_ttf_rs16(d, at) : (s32)(s8)(u8)ek_ttf_r8(d, at);
    }
    if (v) sum += (f32)v * ek_ttf_region_scalar(f, regions, ek_ttf_r16(d, data + 6u + 2u * (u64)i));
  }
  return sum;
}

// A DeltaSetIndexMap entry (the last one past its end): false when the map is absent.
static bool ek_ttf_delta_map(sp_mem_slice_t d, u64 map, u32 index, u32 *outer, u32 *inner) {
  u32 format = ek_ttf_r8(d, map), entry = ek_ttf_r8(d, map + 1u);
  u32 count = format == 1 ? ek_ttf_r32(d, map + 2u) : ek_ttf_r16(d, map + 2u);
  u64 first = map + (format == 1 ? 6u : 4u);
  if (!count || format > 1) return false;
  u32 size = ((entry >> 4) & 3u) + 1u, bits = (entry & 0xFu) + 1u;
  index = EK_MIN(index, count - 1u);
  u32 v = 0;
  for (u32 k = 0; k < size; k++) v = v << 8 | ek_ttf_r8(d, first + (u64)index * size + k);
  *outer = v >> bits;
  *inner = v & ((1u << bits) - 1u);
  return true;
}

// HVAR or VVAR deltas for a glyph's advance and side bearing; false without the table. *has_bearing: whether it
// maps side bearings (without, they come from the varied outline).
static bool ek_ttf_hvar(const ek_ttf_t *f, u32 glyph, bool vertical, f32 *advance, f32 *bearing, bool *has_bearing) {
  ek_ttf_range_t r = vertical ? f->vvar : f->hvar;
  *has_bearing = false;
  if (r.length < 20) return false;
  sp_mem_slice_t d = f->file;
  u64 t = r.offset, store = t + ek_ttf_r32(d, t + 4u);
  u32 adv_map = ek_ttf_r32(d, t + 8u), side_map = ek_ttf_r32(d, t + 12u), outer = 0, inner = glyph;
  if (!adv_map || ek_ttf_delta_map(d, t + adv_map, glyph, &outer, &inner)) {
    *advance = ek_ttf_ivs_delta(f, store, outer, inner);
  }
  if (side_map && ek_ttf_delta_map(d, t + side_map, glyph, &outer, &inner)) {
    *bearing = ek_ttf_ivs_delta(f, store, outer, inner);
    *has_bearing = true;
  }
  return true;
}

// MVAR's delta for a font metric by tag.
static f32 ek_ttf_mvar(const ek_ttf_t *f, u32 tag) {
  if (f->mvar.length < 12) return 0.0f;
  sp_mem_slice_t d = f->file;
  u64 t = f->mvar.offset;
  u32 size = ek_ttf_r16(d, t + 6u), n = ek_ttf_r16(d, t + 8u), store = ek_ttf_r16(d, t + 10u);
  if (size < 8 || !store) return 0.0f;
  u32 lo = 0, hi = n;
  while (lo < hi) {
    u32 mid = (lo + hi) / 2u;
    u64 rec = t + 12u + (u64)mid * size;
    u32 rt = ek_ttf_r32(d, rec);
    if (rt < tag) lo = mid + 1u;
    else if (rt > tag) hi = mid;
    else return ek_ttf_ivs_delta(f, t + store, ek_ttf_r16(d, rec + 4u), ek_ttf_r16(d, rec + 6u));
  }
  return 0.0f;
}

// -------------------------------------------------------------------------------------------------------------------
// gvar.

// Packed point numbers at *at: their count (*all when the tuple covers every point), written into out (cap).
static bool ek_ttf_gvar_points(sp_mem_slice_t d, u64 *at, u64 end, u16 *out, u32 cap, u32 *count, bool *all) {
  u32 n = ek_ttf_r8(d, (*at)++);
  if (n & 0x80u) n = (n & 0x7Fu) << 8 | ek_ttf_r8(d, (*at)++);
  *all = n == 0;
  *count = n;
  if (!n) return *at <= end;
  if (n > cap) return false;
  u32 i = 0, p = 0;
  while (i < n) {
    if (*at >= end) return false;
    u32 control = ek_ttf_r8(d, (*at)++), run = (control & 0x7Fu) + 1u;
    bool words = (control & 0x80u) != 0;
    for (u32 k = 0; k < run && i < n; k++) {
      p += words ? ek_ttf_r16(d, *at) : ek_ttf_r8(d, *at);
      *at += words ? 2u : 1u;
      out[i++] = (u16)p;
    }
  }
  return *at <= end;
}

// n packed deltas at *at into out.
static bool ek_ttf_gvar_deltas(sp_mem_slice_t d, u64 *at, u64 end, f32 *out, u32 n) {
  u32 i = 0;
  while (i < n) {
    if (*at >= end) return false;
    u32 control = ek_ttf_r8(d, (*at)++), run = (control & 0x3Fu) + 1u, kind = control >> 6;
    u32 size = kind == 0 ? 1u : kind == 1 ? 2u : kind == 2 ? 0u : 4u; // bytes, words, zeros, longs (1.9.1)
    for (u32 k = 0; k < run && i < n; k++) {
      s32 v = size == 1 ? (s32)(s8)(u8)ek_ttf_r8(d, *at) : size == 2 ? ek_ttf_rs16(d, *at) : size == 4 ? ek_ttf_rs32(d, *at) : 0;
      *at += size;
      out[i++] = (f32)v;
    }
  }
  return *at <= end;
}

// Inferred deltas for the points of one contour [s, e] a tuple left out (fontTools' iup_contour).
static void ek_ttf_iup(const ek_ttf_pt_t *orig, ek_ttf_pt_t *delta, const u8 *touched, u32 s, u32 e) {
  u32 first = UINT32_MAX;
  for (u32 i = s; i <= e; i++) {
    if (touched[i]) {
      first = i;
      break;
    }
  }
  if (first == UINT32_MAX) return;
  u32 len = e - s + 1u;
  for (u32 k = 0, p1 = first; k < len;) {
    // p1 touched; find the next touched point p2 (wrapping around the contour)
    u32 steps = 1, p2 = p1;
    for (; steps <= len; steps++) {
      p2 = s + (p1 - s + steps) % len;
      if (touched[p2]) break;
    }
    for (u32 j = 1; j < steps; j++) {
      u32 q = s + (p1 - s + j) % len;
      for (u32 axis = 0; axis < 2; axis++) {
        f32 x1 = axis ? orig[p1].y : orig[p1].x, x2 = axis ? orig[p2].y : orig[p2].x;
        f32 d1 = axis ? delta[p1].y : delta[p1].x, d2 = axis ? delta[p2].y : delta[p2].x;
        f32 x = axis ? orig[q].y : orig[q].x, out;
        if (x1 == x2) out = d1 == d2 ? d1 : 0.0f;
        else {
          if (x1 > x2) {
            f32 tx = x1, td = d1;
            x1 = x2, d1 = d2, x2 = tx, d2 = td;
          }
          out = x <= x1 ? d1 : x >= x2 ? d2 : d1 + (x - x1) * (d2 - d1) / (x2 - x1);
        }
        if (axis) delta[q].y = out;
        else delta[q].x = out;
      }
    }
    k += steps;
    p1 = p2;
  }
}

// Adds the glyph's gvar deltas to its n points (the outline's then 4 phantoms; a composite's component offsets then
// 4 phantoms). ends: the outline's contour ends (contours of them), for inferred deltas; NULL for a composite.
static bool ek_ttf_gvar_apply(const ek_ttf_t *f, u32 glyph, ek_ttf_pt_t *p, const u32 *ends, u32 points, u32 contours,
                              ek_arena_t *scratch) {
  sp_mem_slice_t d = f->file;
  u64 g = f->gvar.offset, gend = ek_ttf_end(f->gvar);
  if (!f->varied || f->gvar.length < 20 || ek_ttf_r16(d, g) != 1) return false;
  u32 axes = ek_ttf_r16(d, g + 4u), shared_count = ek_ttf_r16(d, g + 6u), glyphs = ek_ttf_r16(d, g + 12u);
  u32 flags = ek_ttf_r16(d, g + 14u);
  if (axes != f->axis_count || glyph >= glyphs) return false;
  u64 shared = g + ek_ttf_r32(d, g + 8u), array = g + ek_ttf_r32(d, g + 16u);
  u64 a, b;
  if (flags & 1u) a = ek_ttf_r32(d, g + 20u + 4u * (u64)glyph), b = ek_ttf_r32(d, g + 24u + 4u * (u64)glyph);
  else a = 2u * (u64)ek_ttf_r16(d, g + 20u + 2u * (u64)glyph), b = 2u * (u64)ek_ttf_r16(d, g + 22u + 2u * (u64)glyph);
  if (a >= b || array + b > gend) return false;
  u64 v = array + a, vend = array + b;
  u32 tuples = ek_ttf_r16(d, v);
  u64 data = v + ek_ttf_r16(d, v + 2u), header = v + 4u;
  if (data > vend) return false;

  ek_ttf_pt_t *orig = EK_PUSH_ARRAY_NO_ZERO(scratch, ek_ttf_pt_t, points);
  ek_ttf_pt_t *delta = EK_PUSH_ARRAY_NO_ZERO(scratch, ek_ttf_pt_t, points);
  f32 *dx = EK_PUSH_ARRAY_NO_ZERO(scratch, f32, points), *dy = EK_PUSH_ARRAY_NO_ZERO(scratch, f32, points);
  u16 *shared_pts = EK_PUSH_ARRAY_NO_ZERO(scratch, u16, points), *own_pts = EK_PUSH_ARRAY_NO_ZERO(scratch, u16, points);
  u8 *touched = EK_PUSH_ARRAY_NO_ZERO(scratch, u8, points);
  EK_MEM_COPY(orig, p, (u64)points * sizeof(ek_ttf_pt_t));
  u32 shared_n = 0;
  bool shared_all = true;
  if (tuples & 0x8000u) {
    if (!ek_ttf_gvar_points(d, &data, vend, shared_pts, points, &shared_n, &shared_all)) return false;
  }
  for (u32 t = 0; t < (tuples & 0x0FFFu); t++) {
    if (header + 4u > vend) return false;
    u32 size = ek_ttf_r16(d, header), index = ek_ttf_r16(d, header + 2u);
    u64 peak = header + 4u, start = 0, end = 0;
    header += 4u;
    if (index & 0x8000u) header += 2u * (u64)axes;
    else peak = shared + 2u * (u64)axes * (index & 0x0FFFu);
    if (!(index & 0x8000u) && (index & 0x0FFFu) >= shared_count) return false;
    if (index & 0x4000u) {
      start = header;
      end = header + 2u * (u64)axes;
      header += 4u * (u64)axes;
    }
    u64 at = data, at_end = data + size;
    data = at_end;
    if (at_end > vend) return false;
    // The tuple's scalar at the font's coordinates.
    f32 scalar = 1.0f;
    for (u32 i = 0; i < axes && scalar != 0.0f; i++) {
      f32 pk = ek_ttf_f2dot14(d, peak + 2u * i), c = f->coords[i];
      if (pk == 0.0f) continue;
      if (c == 0.0f) {
        scalar = 0.0f;
        break;
      }
      f32 lo = pk < 0.0f ? pk : 0.0f, hi = pk > 0.0f ? pk : 0.0f;
      if (index & 0x4000u) lo = ek_ttf_f2dot14(d, start + 2u * i), hi = ek_ttf_f2dot14(d, end + 2u * i);
      if (c < lo || c > hi) scalar = 0.0f;
      else if (c < pk) scalar *= (c - lo) / (pk - lo);
      else if (c > pk) scalar *= (hi - c) / (hi - pk);
    }
    if (scalar == 0.0f) continue;
    const u16 *pts = shared_pts;
    u32 n = shared_n;
    bool all = shared_all;
    if (index & 0x2000u) {
      if (!ek_ttf_gvar_points(d, &at, at_end, own_pts, points, &n, &all)) return false;
      pts = own_pts;
    }
    u32 count = all ? points : n;
    if (!ek_ttf_gvar_deltas(d, &at, at_end, dx, count) || !ek_ttf_gvar_deltas(d, &at, at_end, dy, count)) return false;
    if (all) {
      for (u32 i = 0; i < points; i++) p[i].x += dx[i] * scalar, p[i].y += dy[i] * scalar;
      continue;
    }
    EK_MEM_ZERO(delta, (u64)points * sizeof(ek_ttf_pt_t));
    EK_MEM_ZERO(touched, points);
    for (u32 i = 0; i < n; i++) {
      if (pts[i] >= points) continue;
      delta[pts[i]] = (ek_ttf_pt_t){ dx[i], dy[i] };
      touched[pts[i]] = 1;
    }
    for (u32 c = 0, s = 0; ends && c < contours; c++) {
      if (ends[c] < s || ends[c] >= points) break;
      ek_ttf_iup(orig, delta, touched, s, ends[c]);
      s = ends[c] + 1u;
    }
    for (u32 i = 0; i < points; i++) p[i].x += delta[i].x * scalar, p[i].y += delta[i].y * scalar;
  }
  return true;
}
