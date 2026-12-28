#include "base/ek_reflect.h"
#include "base/ek_lane.h"

// Messages: bits, lowest first. A bit says whether a thing differs from the base; what doesn't costs only that bit.
// A number with limits is sent as its step above min, in as many bits as the steps need; the comparison with the base is
// between those steps too, so a base that was rounded on its way to the other end counts the same as the exact one here.

typedef struct {
  u8 *out;       // writing
  const u8 *in;  // reading
  u64 cap, at;   // bits
  bool bad;      // no room, or not such a message
} ek_pack_t;

static void ek_pack_put(ek_pack_t *p, u64 v, u32 bits) {
  if (p->bad || p->cap - p->at < bits) {
    p->bad = true;
    return;
  }
  for (u32 i = 0; i < bits;) {
    u32 shift = (u32)(p->at & 7u), n = EK_MIN(8u - shift, bits - i);
    u8 part = (u8)((v >> i & ((1u << n) - 1u)) << shift);
    u8 *byte = &p->out[p->at >> 3];
    *byte = (u8)(shift ? *byte | part : part);
    p->at += n;
    i += n;
  }
}

static u64 ek_pack_get(ek_pack_t *p, u32 bits) {
  if (p->bad || p->cap - p->at < bits) {
    p->bad = true;
    return 0;
  }
  u64 v = 0;
  for (u32 i = 0; i < bits;) {
    u32 shift = (u32)(p->at & 7u), n = EK_MIN(8u - shift, bits - i);
    v |= (u64)((p->in[p->at >> 3] >> shift) & ((1u << n) - 1u)) << i;
    p->at += n;
    i += n;
  }
  return v;
}

static u32 ek_pack_bits_for(u64 most) { return most ? 64u - EK_CLZ64(most) : 0u; }

// How a number goes out: steps from min (most of them), or its own bits.
typedef struct {
  u32 bits;
  bool steps;
  f64 min, step;
  u64 most;
} ek_pack_form_t;

static ek_pack_form_t ek_pack_form(const ek_type_t *t, ek_reflect_limits_t l) {
  ek_pack_form_t f = { .bits = t->size * 8u };
  if (t->kind == EK_TYPE_BOOL) return (ek_pack_form_t){ .bits = 1 };
  if (t->kind == EK_TYPE_ENUM) return (ek_pack_form_t){ .bits = ek_pack_bits_for(t->count - 1u), .most = t->count - 1u };
  bool is_float = t->kind == EK_TYPE_F32 || t->kind == EK_TYPE_F64;
  if (!ek_type_is_number(t) || !ek_reflect_limited(l) || (is_float && l.step <= 0.0)) return f;
  f64 step = is_float || l.step >= 1.0 ? l.step : 1.0, steps = (l.max - l.min) / step + 0.5;
  if (steps >= 4503599627370496.0) return f; // past what an f64 counts one by one
  u32 bits = ek_pack_bits_for((u64)steps);
  return bits < f.bits ? (ek_pack_form_t){ .bits = bits, .steps = true, .min = l.min, .step = step, .most = (u64)steps } : f;
}

static u64 ek_pack_code(const ek_type_t *t, const u8 *p, const ek_pack_form_t *f) {
  if (t->kind == EK_TYPE_BOOL) return *p != 0;
  if (t->kind == EK_TYPE_ENUM) return EK_MIN(ek_type_value_index(t, p), t->count - 1u);
  if (!f->steps) return ek_reflect_bits(p, t->size);
  f64 v = (ek_reflect_as_f64(ek_reflect_read(t, p)) - f->min) / f->step + 0.5;
  return v >= (f64)f->most ? f->most : v > 0.0 ? (u64)v : 0u; // NaN: 0
}

static bool ek_pack_uncode(const ek_type_t *t, u8 *p, const ek_pack_form_t *f, u64 code) {
  if (t->kind == EK_TYPE_BOOL) *p = code != 0;
  else if (t->kind == EK_TYPE_ENUM) {
    if (code > f->most) return false;
    EK_MEM_COPY(p, &t->values[code].value, t->size);
  } else if (f->steps) {
    if (code > f->most) return false;
    ek_reflect_write(t, p, (ek_reflect_number_t){ .is_float = true, .f = f->min + (f64)code * f->step });
  } else {
    EK_MEM_COPY(p, &code, t->size);
    ek_reflect_number_t n = ek_reflect_read(t, p);
    if (n.is_float && !ek_reflect_finite(n.f)) return false;
  }
  return true;
}

static u32 ek_pack_text_len(const u8 *s, u32 cap) {
  u32 n = 0;
  while (n < cap && s[n]) n++;
  return n;
}

static bool ek_pack_sent(const ek_field_t *f) { return !(f->flags & EK_FIELD_NO_SEND) && ek_field_type(f)->kind != EK_TYPE_RAW; }

static bool ek_pack_same_one(const ek_type_t *t, const u8 *a, const u8 *b, ek_reflect_limits_t l);
static bool ek_pack_same_field(const ek_field_t *f, const u8 *a, const u8 *b, ek_reflect_limits_t outer) {
  const ek_type_t *t = ek_field_type(f);
  if (t->kind == EK_TYPE_CHAR) {
    u32 n = ek_pack_text_len(a, f->count);
    return n == ek_pack_text_len(b, f->count) && EK_MEM_EQ(a, b, n);
  }
  ek_reflect_limits_t l = ek_reflect_limits(f, outer);
  for (u32 k = 0; k < f->count; k++) {
    if (!ek_pack_same_one(t, a + k * t->size, b + k * t->size, l)) return false;
  }
  return true;
}
static bool ek_pack_same_one(const ek_type_t *t, const u8 *a, const u8 *b, ek_reflect_limits_t l) {
  if (EK_MEM_EQ(a, b, t->size)) return true;
  if (t->kind == EK_TYPE_STRUCT) {
    for (u32 i = 0; i < t->count; i++) {
      const ek_field_t *f = &t->fields[i];
      if (ek_pack_sent(f) && !ek_pack_same_field(f, a + f->offset, b + f->offset, l)) return false;
    }
    return true;
  }
  ek_pack_form_t form = ek_pack_form(t, l);
  return ek_pack_code(t, a, &form) == ek_pack_code(t, b, &form);
}

static void ek_pack_struct(ek_pack_t *p, const ek_type_t *type, const u8 *value, const u8 *base, ek_reflect_limits_t outer) {
  for (u32 i = 0; i < type->count; i++) {
    const ek_field_t *f = &type->fields[i];
    if (!ek_pack_sent(f)) continue;
    const ek_type_t *t = ek_field_type(f);
    const u8 *v = value + f->offset, *b = base + f->offset;
    bool differs = !ek_pack_same_field(f, v, b, outer);
    ek_pack_put(p, differs, 1);
    if (!differs || (t->kind == EK_TYPE_BOOL && f->count == 1)) continue; // a bool that differs is the other one
    if (t->kind == EK_TYPE_CHAR) {
      u32 n = ek_pack_text_len(v, f->count);
      ek_pack_put(p, n, ek_pack_bits_for(f->count));
      for (u32 k = 0; k < n; k++) ek_pack_put(p, v[k], 8);
      continue;
    }
    ek_reflect_limits_t l = ek_reflect_limits(f, outer);
    ek_pack_form_t form = ek_pack_form(t, l);
    for (u32 k = 0; k < f->count; k++) {
      const u8 *ve = v + k * t->size, *be = b + k * t->size;
      if (f->count > 1) {
        bool other = !ek_pack_same_one(t, ve, be, l);
        ek_pack_put(p, other, 1);
        if (!other) continue;
      }
      if (t->kind == EK_TYPE_STRUCT) ek_pack_struct(p, t, ve, be, l);
      else ek_pack_put(p, ek_pack_code(t, ve, &form), form.bits);
    }
  }
}

static void ek_unpack_struct(ek_pack_t *p, const ek_type_t *type, u8 *value, ek_reflect_limits_t outer) {
  for (u32 i = 0; i < type->count && !p->bad; i++) {
    const ek_field_t *f = &type->fields[i];
    if (!ek_pack_sent(f) || !ek_pack_get(p, 1)) continue;
    const ek_type_t *t = ek_field_type(f);
    u8 *v = value + f->offset;
    if (t->kind == EK_TYPE_BOOL && f->count == 1) {
      *v = !*v;
      continue;
    }
    if (t->kind == EK_TYPE_CHAR) {
      u64 n = ek_pack_get(p, ek_pack_bits_for(f->count));
      if (n > f->count || (n == f->count && f->count > 1)) p->bad = true; // no room for the null
      if (p->bad) return;
      EK_MEM_ZERO(v, f->count);
      for (u32 k = 0; k < n; k++) v[k] = (u8)ek_pack_get(p, 8);
      continue;
    }
    ek_reflect_limits_t l = ek_reflect_limits(f, outer);
    ek_pack_form_t form = ek_pack_form(t, l);
    for (u32 k = 0; k < f->count && !p->bad; k++) {
      if (f->count > 1 && !ek_pack_get(p, 1)) continue;
      if (t->kind == EK_TYPE_STRUCT) {
        ek_unpack_struct(p, t, v + k * t->size, l);
        continue;
      }
      u64 code = ek_pack_get(p, form.bits);
      if (!p->bad && !ek_pack_uncode(t, v + k * t->size, &form, code)) p->bad = true;
    }
  }
}

// Every .len, all the way down: a message can't point past an array.
static void ek_pack_fix_lens(const ek_type_t *type, u8 *value) {
  for (u32 i = 0; i < type->count; i++) {
    const ek_type_t *t = ek_field_type(&type->fields[i]);
    for (u32 k = 0; t->kind == EK_TYPE_STRUCT && k < type->fields[i].count; k++) ek_pack_fix_lens(t, value + type->fields[i].offset + k * t->size);
  }
  ek_reflect_fix_lens(type, value);
}

s32 ek_reflect_pack(const ek_type_t *type, const void *value, const void *base, void *out, u32 cap) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_temp_t t = ek_scratch_begin(NULL);
  if (!base) base = ek_arena_push(t.arena, type->size, type->align);
  s32 bytes = 0;
  if (!ek_pack_same_one(type, value, base, (ek_reflect_limits_t){0})) {
    ek_pack_t p = { .out = out, .cap = (u64)EK_MIN(cap, 0x7FFFFFFFu) * 8u };
    ek_pack_struct(&p, type, value, base, (ek_reflect_limits_t){0});
    bytes = p.bad ? -1 : (s32)((p.at + 7u) / 8u);
  }
  ek_temp_end(t);
  return bytes;
}

bool ek_reflect_unpack(const ek_type_t *type, void *value, const void *bytes, u32 len) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_temp_t t = ek_scratch_begin(NULL);
  u8 *copy = ek_arena_push_no_zero(t.arena, type->size, type->align);
  EK_MEM_COPY(copy, value, type->size);
  ek_pack_t p = { .in = bytes, .cap = (u64)len * 8u };
  ek_unpack_struct(&p, type, copy, (ek_reflect_limits_t){0});
  bool ok = !p.bad && (p.at + 7u) / 8u == len;
  if (ok) {
    ek_pack_fix_lens(type, copy);
    EK_MEM_COPY(value, copy, type->size);
  }
  ek_temp_end(t);
  return ok;
}
