// CFF and CFF2 outlines (ek_ttf.h): the Compact Font Format's INDEXes and DICTs, and a Type 2 charstring interpreter
// (Adobe TN #5176 and #5177, OpenType's CFF2 chapter). Outlines come out as stb_truetype gave them: cubics, a line
// back to the contour's start where the pen isn't there, coordinates exact rather than cut to integers. Unlike stb, a
// moveto that draws nothing leaves no point (it would widen the glyph's box), and a CFF charstring may end without
// endchar (FreeType's leniency). Not read: hints (skipped), the deprecated arithmetic operators and seac accents.
//
// Offsets here are relative to the table: t is the CFF or CFF2 table.

#define EK_TTF_CFF_MAX_OPS 262144u // operators one glyph may run (subroutines nest, so a loop bound is needed)

typedef struct {
  u64 offsets, base, end; // where the offsets are, where offset 1 points, past the last object
  u32 count, size;
} ek_ttf_cff_index_t;

static sp_mem_slice_t ek_ttf_cff_table(const ek_ttf_t *f) {
  ek_ttf_range_t r = f->cff.length ? f->cff : f->cff2;
  return (sp_mem_slice_t){ .data = f->file.data + r.offset, .len = r.length };
}

static bool ek_ttf_cff_index(sp_mem_slice_t t, u64 at, bool cff2, ek_ttf_cff_index_t *out) {
  *out = (ek_ttf_cff_index_t){ 0 };
  u64 head = cff2 ? 4u : 2u;
  if (!at || at + head > t.len) return false;
  out->count = cff2 ? ek_ttf_r32(t, at) : ek_ttf_r16(t, at);
  if (!out->count) {
    out->end = at + head;
    return true;
  }
  out->size = ek_ttf_r8(t, at + head);
  if (out->size < 1 || out->size > 4) return false;
  out->offsets = at + head + 1u;
  out->base = out->offsets + ((u64)out->count + 1u) * out->size - 1u;
  if (out->base + 1u > t.len) return false;
  u64 last = 0;
  for (u32 k = 0; k < out->size; k++) last = last << 8 | ek_ttf_r8(t, out->offsets + (u64)out->count * out->size + k);
  if (!last || out->base + last > t.len) return false;
  out->end = out->base + last;
  return true;
}

static u64 ek_ttf_cff_offset(sp_mem_slice_t t, const ek_ttf_cff_index_t *x, u32 i) {
  u64 v = 0;
  for (u32 k = 0; k < x->size; k++) v = v << 8 | ek_ttf_r8(t, x->offsets + (u64)i * x->size + k);
  return v;
}

static bool ek_ttf_cff_get(sp_mem_slice_t t, const ek_ttf_cff_index_t *x, u32 i, u64 *start, u64 *end) {
  if (i >= x->count) return false;
  u64 a = ek_ttf_cff_offset(t, x, i), b = ek_ttf_cff_offset(t, x, i + 1u);
  if (!a || a > b || x->base + b > x->end) return false;
  *start = x->base + a;
  *end = x->base + b;
  return true;
}

// A DICT's operands for one operator (two-byte operators as 0x0C00 | second byte): how many (up to cap written),
// or -1 when the dict doesn't have it. Blends in CFF2 private dicts count as operators (what they blend isn't read).
static s32 ek_ttf_dict_find(sp_mem_slice_t t, u64 at, u64 end, u32 op, f32 *args, u32 cap) {
  f32 ops[48];
  u32 n = 0;
  end = EK_MIN(end, (u64)t.len);
  while (at < end) {
    u32 b0 = ek_ttf_r8(t, at);
    f32 v;
    if (b0 <= 21 || b0 == 23 || b0 == 24) { // an operator
      u32 key = b0 == 12 ? 0x0C00u | ek_ttf_r8(t, at + 1u) : b0;
      at += b0 == 12 ? 2u : 1u;
      if (key == op) {
        for (u32 i = 0; i < n && i < cap && i < 48u; i++) args[i] = ops[i];
        return (s32)n;
      }
      n = 0;
      continue;
    }
    if (b0 == 28) {
      v = (f32)ek_ttf_rs16(t, at + 1u);
      at += 3u;
    } else if (b0 == 29) {
      v = (f32)ek_ttf_rs32(t, at + 1u);
      at += 5u;
    } else if (b0 == 30) { // a real: nibbles to 0xF; only offsets and counts are read, so its value is 0
      at++;
      while (at < end && (ek_ttf_r8(t, at) & 0x0Fu) != 0x0Fu && (ek_ttf_r8(t, at) >> 4) != 0x0Fu) at++;
      at++;
      v = 0.0f;
    } else if (b0 >= 32 && b0 <= 246) {
      v = (f32)((s32)b0 - 139);
      at++;
    } else if (b0 >= 247 && b0 <= 250) {
      v = (f32)(((s32)b0 - 247) * 256 + (s32)ek_ttf_r8(t, at + 1u) + 108);
      at += 2u;
    } else if (b0 >= 251 && b0 <= 254) {
      v = (f32)(-((s32)b0 - 251) * 256 - (s32)ek_ttf_r8(t, at + 1u) - 108);
      at += 2u;
    } else {
      return -1; // reserved
    }
    if (n < 48u) ops[n] = v;
    n++;
  }
  return -1;
}

// One operand as an offset or count (it must be a whole number >= 0).
static u64 ek_ttf_dict_u(sp_mem_slice_t t, u64 at, u64 end, u32 op, u32 which) {
  f32 a[4];
  s32 n = ek_ttf_dict_find(t, at, end, op, a, 4);
  if (n <= (s32)which || a[which] < 0.0f || a[which] > 4294967295.0f) return 0;
  return (u64)a[which];
}

// The local subroutines of a private dict at (size, offset): the INDEX's offset, 0 for none.
static u32 ek_ttf_cff_private_subrs(sp_mem_slice_t t, u64 dict, u64 dict_end, bool cff2, u32 *vsindex) {
  f32 a[2];
  if (ek_ttf_dict_find(t, dict, dict_end, 18, a, 2) != 2 || a[0] < 0.0f || a[1] < 0.0f) return 0;
  u64 size = (u64)a[0], at = (u64)a[1];
  if (at + size > t.len) return 0;
  if (vsindex) *vsindex = (u32)ek_ttf_dict_u(t, at, at + size, 22, 0);
  u64 rel = ek_ttf_dict_u(t, at, at + size, 19, 0);
  ek_ttf_cff_index_t x;
  if (!rel || !ek_ttf_cff_index(t, at + rel, cff2, &x)) return 0;
  return (u32)(at + rel);
}

static ek_err_t ek_ttf_cff_open(ek_ttf_t *f) {
  sp_mem_slice_t t = ek_ttf_cff_table(f);
  if (ek_ttf_r8(t, 0) != 1) return EK_ERR_INVALID_DATA;
  ek_ttf_cff_index_t names, tops, strings, gsubrs, chars;
  if (!ek_ttf_cff_index(t, ek_ttf_r8(t, 2), false, &names) || !ek_ttf_cff_index(t, names.end, false, &tops) ||
      !ek_ttf_cff_index(t, tops.end, false, &strings) || !ek_ttf_cff_index(t, strings.end, false, &gsubrs)) {
    return EK_ERR_INVALID_DATA;
  }
  u64 top, top_end;
  if (!ek_ttf_cff_get(t, &tops, 0, &top, &top_end)) return EK_ERR_INVALID_DATA;
  f32 type = 2.0f;
  ek_ttf_dict_find(t, top, top_end, 0x0C06u, &type, 1);
  if (type != 2.0f) return EK_ERR_UNSUPPORTED;
  u64 cs = ek_ttf_dict_u(t, top, top_end, 17, 0);
  if (!ek_ttf_cff_index(t, cs, false, &chars) || !chars.count) return EK_ERR_INVALID_DATA;
  f->cff_charstrings = (u32)cs;
  f->cff_gsubrs = (u32)strings.end;
  f->glyph_count = EK_MIN(f->glyph_count, chars.count);
  u64 fdarray = ek_ttf_dict_u(t, top, top_end, 0x0C24u, 0);
  if (fdarray) { // CID-keyed: subroutines by font dict
    ek_ttf_cff_index_t fds;
    u64 fdselect = ek_ttf_dict_u(t, top, top_end, 0x0C25u, 0);
    if (!fdselect || fdselect >= t.len || !ek_ttf_cff_index(t, fdarray, false, &fds)) return EK_ERR_INVALID_DATA;
    f->cff_fdarray = (u32)fdarray;
    f->cff_fdselect = (u32)fdselect;
  } else {
    f->cff_subrs = ek_ttf_cff_private_subrs(t, top, top_end, false, NULL);
  }
  return EK_OK;
}


static ek_err_t ek_ttf_cff2_open(ek_ttf_t *f) {
  sp_mem_slice_t t = ek_ttf_cff_table(f);
  if (ek_ttf_r8(t, 0) != 2) return EK_ERR_INVALID_DATA;
  u64 top = ek_ttf_r8(t, 2), top_end = top + ek_ttf_r16(t, 3);
  ek_ttf_cff_index_t gsubrs, chars, fds;
  if (top_end > t.len || !ek_ttf_cff_index(t, top_end, true, &gsubrs)) return EK_ERR_INVALID_DATA;
  u64 cs = ek_ttf_dict_u(t, top, top_end, 17, 0), fdarray = ek_ttf_dict_u(t, top, top_end, 0x0C24u, 0);
  if (!ek_ttf_cff_index(t, cs, true, &chars) || !chars.count) return EK_ERR_INVALID_DATA;
  if (!ek_ttf_cff_index(t, fdarray, true, &fds) || !fds.count) return EK_ERR_INVALID_DATA;
  f->cff_charstrings = (u32)cs;
  f->cff_gsubrs = (u32)top_end;
  f->cff_fdarray = (u32)fdarray;
  f->cff_fdselect = (u32)ek_ttf_dict_u(t, top, top_end, 0x0C25u, 0); // optional with one font dict
  f->glyph_count = EK_MIN(f->glyph_count, chars.count);
  u64 vstore = ek_ttf_dict_u(t, top, top_end, 24, 0);
  if (vstore && vstore + 2u < t.len) f->cff_vstore = f->cff2.offset + (u32)vstore + 2u; // past its u16 length
  return EK_OK;
}

// The font dict of a glyph (FDSelect formats 0, 3 and CFF2's 4): -1 when none says.
static s32 ek_ttf_fdselect(const ek_ttf_t *f, sp_mem_slice_t t, u32 glyph) {
  u64 at = f->cff_fdselect;
  if (!at) return f->cff2.length && !f->cff.length ? 0 : -1;
  u32 format = ek_ttf_r8(t, at);
  if (format == 0) return at + 1u + glyph < t.len ? (s32)ek_ttf_r8(t, at + 1u + glyph) : -1;
  if (format == 3) {
    u32 n = ek_ttf_r16(t, at + 1u);
    for (u32 i = 0; i < n; i++) {
      u64 r = at + 3u + 3u * (u64)i;
      if (r + 5u > t.len) break;
      if (glyph >= ek_ttf_r16(t, r) && glyph < ek_ttf_r16(t, r + 3u)) return (s32)ek_ttf_r8(t, r + 2u);
    }
  } else if (format == 4) {
    u32 n = ek_ttf_r32(t, at + 1u);
    for (u32 i = 0; i < n; i++) {
      u64 r = at + 5u + 6u * (u64)i;
      if (r + 10u > t.len) break;
      if (glyph >= ek_ttf_r32(t, r) && glyph < ek_ttf_r32(t, r + 6u)) return (s32)ek_ttf_r16(t, r + 4u);
    }
  }
  return -1;
}

// -------------------------------------------------------------------------------------------------------------------
// The charstring interpreter.

static u32 ek_ttf_ivs_scalars(const ek_ttf_t *f, u64 store, u32 outer, f32 *out, u32 cap);

typedef struct {
  sp_mem_slice_t t;
  bool cff2;
  ek_arena_t *arena;
  ek_ttf_vertex_t *v; // the first vertex pushed
  u32 n;
  bool full;
  f32 x, y, fx, fy; // the pen, the contour's start
  f32 s[513];       // CFF2's stack limit (CFF's is 48)
  u32 sp, limit;
  f32 *scalars;     // the current vsindex's region scalars (CFF2)
  u32 regions;
} ek_ttf_cs_t;

static void ek_ttf_cs_emit(ek_ttf_cs_t *c, u32 op, f32 x, f32 y, f32 cx, f32 cy, f32 cx1, f32 cy1) {
  if (c->full) return;
  ek_ttf_vertex_t *v = ek_arena_try_push(c->arena, sizeof(ek_ttf_vertex_t), 4, false);
  if (!v || (c->v && v != c->v + c->n)) {
    c->full = true;
    return;
  }
  if (!c->v) c->v = v;
  *v = (ek_ttf_vertex_t){ op, x, y, cx, cy, cx1, cy1 };
  c->n++;
}

static void ek_ttf_cs_close(ek_ttf_cs_t *c) {
  if (c->fx != c->x || c->fy != c->y) ek_ttf_cs_emit(c, EK_TTF_LINE, c->fx, c->fy, 0, 0, 0, 0);
}

// Drops a contour that is only its moveto.
static void ek_ttf_cs_drop_lone_move(ek_ttf_cs_t *c) {
  if (c->n && c->v[c->n - 1u].op == EK_TTF_MOVE) {
    c->n--;
    ek_arena_pop_to(c->arena, ek_arena_pos(c->arena) - sizeof(ek_ttf_vertex_t));
  }
}

static void ek_ttf_cs_move(ek_ttf_cs_t *c, f32 dx, f32 dy) {
  ek_ttf_cs_close(c);
  ek_ttf_cs_drop_lone_move(c);
  c->fx = c->x = c->x + dx;
  c->fy = c->y = c->y + dy;
  ek_ttf_cs_emit(c, EK_TTF_MOVE, c->x, c->y, 0, 0, 0, 0);
}

static void ek_ttf_cs_end(ek_ttf_cs_t *c) {
  ek_ttf_cs_close(c);
  ek_ttf_cs_drop_lone_move(c);
}

static void ek_ttf_cs_line(ek_ttf_cs_t *c, f32 dx, f32 dy) {
  c->x += dx;
  c->y += dy;
  ek_ttf_cs_emit(c, EK_TTF_LINE, c->x, c->y, 0, 0, 0, 0);
}

static void ek_ttf_cs_curve(ek_ttf_cs_t *c, f32 dx1, f32 dy1, f32 dx2, f32 dy2, f32 dx3, f32 dy3) {
  f32 x1 = c->x + dx1, y1 = c->y + dy1, x2 = x1 + dx2, y2 = y1 + dy2;
  c->x = x2 + dx3;
  c->y = y2 + dy3;
  ek_ttf_cs_emit(c, EK_TTF_CUBIC, c->x, c->y, x1, y1, x2, y2);
}

static bool ek_ttf_cs_subr(sp_mem_slice_t t, u64 index, bool cff2, s32 n, u64 *start, u64 *end) {
  ek_ttf_cff_index_t x;
  if (!ek_ttf_cff_index(t, index, cff2, &x)) return false;
  s32 bias = x.count < 1240u ? 107 : x.count < 33900u ? 1131 : 32768;
  n += bias;
  return n >= 0 && ek_ttf_cff_get(t, &x, (u32)n, start, end);
}

static bool ek_ttf_cs_vsindex(const ek_ttf_t *f, ek_ttf_cs_t *c, u32 vsindex, ek_arena_t *scratch) {
  if (!f->cff_vstore) {
    c->regions = 0;
    return true;
  }
  u32 n = ek_ttf_ivs_scalars(f, f->cff_vstore, vsindex, NULL, 0);
  c->scalars = EK_PUSH_ARRAY(scratch, f32, (u64)n + 1u);
  c->regions = ek_ttf_ivs_scalars(f, f->cff_vstore, vsindex, c->scalars, n);
  return true;
}

static bool ek_ttf_cs_run(const ek_ttf_t *f, u32 glyph, ek_ttf_cs_t *c, ek_arena_t *scratch) {
  sp_mem_slice_t t = c->t;
  ek_ttf_cff_index_t chars;
  u64 at, end;
  if (!ek_ttf_cff_index(t, f->cff_charstrings, c->cff2, &chars) || !ek_ttf_cff_get(t, &chars, glyph, &at, &end)) {
    return false;
  }
  u64 subrs = f->cff_subrs;
  u32 vsindex = 0;
  if (f->cff_fdarray) {
    s32 fd = ek_ttf_fdselect(f, t, glyph);
    ek_ttf_cff_index_t fds;
    u64 d, d_end;
    subrs = 0;
    if (fd >= 0 && ek_ttf_cff_index(t, f->cff_fdarray, c->cff2, &fds) && ek_ttf_cff_get(t, &fds, (u32)fd, &d, &d_end)) {
      subrs = ek_ttf_cff_private_subrs(t, d, d_end, c->cff2, &vsindex);
    }
  }
  if (c->cff2) ek_ttf_cs_vsindex(f, c, vsindex, scratch);
  struct {
    u64 at, end;
  } calls[EK_TTF_MAX_SUBR_DEPTH];
  u32 depth = 0, hints = 0, ops = 0;
  f32 *s = c->s;
  for (;;) {
    if (at >= end) { // the end of a subroutine returns; of the charstring, ends it (CFF2 has no endchar)
      if (depth) {
        depth--;
        at = calls[depth].at, end = calls[depth].end;
        continue;
      }
      ek_ttf_cs_end(c);
      return true;
    }
    if (++ops > EK_TTF_CFF_MAX_OPS) return false;
    u32 b0 = ek_ttf_r8(t, at++), i = 0, sp = c->sp;
    bool clear = true;
    switch (b0) {
    case 1: // hstem
    case 3: // vstem
    case 18: // hstemhm
    case 23: // vstemhm
      hints += sp / 2u;
      break;
    case 19: // hintmask
    case 20: // cntrmask
      hints += sp / 2u; // stems before the mask are an implied vstem
      at += (hints + 7u) / 8u;
      break;
    case 21: // rmoveto
      if (sp < 2) return false;
      ek_ttf_cs_move(c, s[sp - 2], s[sp - 1]);
      break;
    case 4: // vmoveto
      if (sp < 1) return false;
      ek_ttf_cs_move(c, 0, s[sp - 1]);
      break;
    case 22: // hmoveto
      if (sp < 1) return false;
      ek_ttf_cs_move(c, s[sp - 1], 0);
      break;
    case 5: // rlineto
      if (sp < 2) return false;
      for (; i + 1 < sp; i += 2) ek_ttf_cs_line(c, s[i], s[i + 1]);
      break;
    case 6: // hlineto, then alternating
    case 7: // vlineto, then alternating
      if (sp < 1) return false;
      for (bool h = b0 == 6; i < sp; i++, h = !h) ek_ttf_cs_line(c, h ? s[i] : 0, h ? 0 : s[i]);
      break;
    case 30: // vhcurveto
    case 31: // hvcurveto
      if (sp < 4) return false;
      for (bool h = b0 == 31; i + 3 < sp; i += 4, h = !h) {
        f32 last = sp - i == 5 ? s[i + 4] : 0.0f;
        if (h) ek_ttf_cs_curve(c, s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
        else ek_ttf_cs_curve(c, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
      }
      break;
    case 8: // rrcurveto
      if (sp < 6) return false;
      for (; i + 5 < sp; i += 6) ek_ttf_cs_curve(c, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
      break;
    case 24: // rcurveline
      if (sp < 8) return false;
      for (; i + 5 < sp - 2; i += 6) ek_ttf_cs_curve(c, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
      ek_ttf_cs_line(c, s[i], s[i + 1]);
      break;
    case 25: // rlinecurve
      if (sp < 8) return false;
      for (; i + 1 < sp - 6; i += 2) ek_ttf_cs_line(c, s[i], s[i + 1]);
      ek_ttf_cs_curve(c, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
      break;
    case 26: // vvcurveto
    case 27: { // hhcurveto
      if (sp < 4) return false;
      f32 first = 0.0f;
      if (sp & 1u) first = s[i++];
      for (; i + 3 < sp; i += 4, first = 0.0f) {
        if (b0 == 27) ek_ttf_cs_curve(c, s[i], first, s[i + 1], s[i + 2], s[i + 3], 0);
        else ek_ttf_cs_curve(c, first, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
      }
      break;
    }
    case 10: // callsubr
    case 29: { // callgsubr
      if (sp < 1 || depth >= EK_TTF_MAX_SUBR_DEPTH) return false;
      f32 n = s[--sp];
      u64 a, e;
      if (n < -65536.0f || n > 65536.0f) return false;
      if (!ek_ttf_cs_subr(t, b0 == 10 ? subrs : f->cff_gsubrs, c->cff2, (s32)n, &a, &e)) return false;
      calls[depth].at = at, calls[depth].end = end;
      depth++;
      at = a, end = e;
      c->sp = sp;
      clear = false;
      break;
    }
    case 11: // return
      if (c->cff2 || !depth) return false;
      depth--;
      at = calls[depth].at, end = calls[depth].end;
      clear = false;
      break;
    case 14: // endchar
      if (c->cff2) return false;
      ek_ttf_cs_end(c);
      return true;
    case 15: // vsindex (CFF2)
      if (!c->cff2 || sp < 1 || s[sp - 1] < 0.0f) return false;
      ek_ttf_cs_vsindex(f, c, (u32)s[sp - 1], scratch);
      break;
    case 16: { // blend (CFF2): n values, each its default plus its deltas times the regions' scalars
      if (!c->cff2 || sp < 1) return false;
      f32 nf = s[sp - 1];
      u32 k = c->regions;
      if (nf < 0.0f || nf > 513.0f) return false;
      u32 n = (u32)nf;
      if ((u64)n * (k + 1u) + 1u > sp) return false;
      u32 base = sp - 1u - n * (k + 1u);
      for (u32 j = 0; j < n; j++) {
        f32 v = s[base + j];
        for (u32 r = 0; r < k; r++) v += s[base + n + j * k + r] * c->scalars[r];
        s[base + j] = v;
      }
      c->sp = base + n;
      clear = false;
      break;
    }
    case 12: { // escape
      u32 b1 = ek_ttf_r8(t, at++);
      if (b1 == 0) { // dotsection: a deprecated hint
      } else if (b1 == 34) { // hflex
        if (sp < 7) return false;
        ek_ttf_cs_curve(c, s[0], 0, s[1], s[2], s[3], 0);
        ek_ttf_cs_curve(c, s[4], 0, s[5], -s[2], s[6], 0);
      } else if (b1 == 35) { // flex
        if (sp < 13) return false;
        ek_ttf_cs_curve(c, s[0], s[1], s[2], s[3], s[4], s[5]);
        ek_ttf_cs_curve(c, s[6], s[7], s[8], s[9], s[10], s[11]);
      } else if (b1 == 36) { // hflex1
        if (sp < 9) return false;
        ek_ttf_cs_curve(c, s[0], s[1], s[2], s[3], s[4], 0);
        ek_ttf_cs_curve(c, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
      } else if (b1 == 37) { // flex1
        if (sp < 11) return false;
        f32 dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
        f32 dx6 = s[10], dy6 = s[10];
        if (ek_absf(dx) > ek_absf(dy)) dy6 = -dy;
        else dx6 = -dx;
        ek_ttf_cs_curve(c, s[0], s[1], s[2], s[3], s[4], s[5]);
        ek_ttf_cs_curve(c, s[6], s[7], s[8], s[9], dx6, dy6);
      } else {
        return false; // the arithmetic operators: deprecated, unread
      }
      break;
    }
    default: { // a number
      f32 v;
      if (b0 == 28) {
        v = (f32)ek_ttf_rs16(t, at);
        at += 2u;
      } else if (b0 == 255) {
        v = (f32)ek_ttf_rs32(t, at) / 65536.0f;
        at += 4u;
      } else if (b0 >= 32 && b0 <= 246) {
        v = (f32)((s32)b0 - 139);
      } else if (b0 >= 247 && b0 <= 250) {
        v = (f32)(((s32)b0 - 247) * 256 + (s32)ek_ttf_r8(t, at++) + 108);
      } else if (b0 >= 251 && b0 <= 254) {
        v = (f32)(-((s32)b0 - 251) * 256 - (s32)ek_ttf_r8(t, at++) - 108);
      } else {
        return false; // reserved
      }
      if (sp >= c->limit) return false;
      s[c->sp++] = v;
      clear = false;
      break;
    }
    }
    if (c->full) return false;
    if (clear) c->sp = 0;
  }
}

static ek_err_t ek_ttf_cff_outline(const ek_ttf_t *f, u32 glyph, ek_arena_t *arena, ek_ttf_outline_t *out) {
  ek_temp_t t = ek_scratch_begin(arena);
  ek_ttf_cs_t *c = EK_PUSH(t.arena, ek_ttf_cs_t);
  c->t = ek_ttf_cff_table(f);
  c->cff2 = !f->cff.length;
  c->arena = arena;
  c->limit = c->cff2 ? 513u : 48u;
  u64 pos = ek_arena_pos(arena);
  bool ok = ek_ttf_cs_run(f, glyph, c, t.arena);
  ek_err_t err = ok ? EK_OK : c->full ? EK_ERR_OUT_OF_MEMORY : EK_ERR_INVALID_DATA;
  if (ok && c->n) *out = (ek_ttf_outline_t){ c->v, c->n };
  else ek_arena_pop_to(arena, pos);
  ek_temp_end(t);
  return err;
}
