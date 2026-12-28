#include "base/ek_reflect.h"
#include "base/ek_lane.h"

// ---------------------------------------------------------------------------
// The types that need no description

#define EK_REFLECT_SCALAR(T, kind_)                                                                                    \
  const ek_type_t *ek_type_of_##T(void) {                                                                              \
    static const ek_type_t type = { .name = #T, .kind = kind_, .size = (u32)sizeof(T), .align = (u32)_Alignof(T) };    \
    return &type;                                                                                                      \
  }
#undef ek_type_of__Bool
const ek_type_t *ek_type_of_bool(void) {
  static const ek_type_t type = { .name = "bool", .kind = EK_TYPE_BOOL, .size = 1, .align = 1 };
  return &type;
}
#define ek_type_of__Bool ek_type_of_bool
_Static_assert(sizeof(bool) == 1, "a bool is a byte");
EK_REFLECT_SCALAR(c8, EK_TYPE_CHAR)
EK_REFLECT_SCALAR(u8, EK_TYPE_U8)
EK_REFLECT_SCALAR(u16, EK_TYPE_U16)
EK_REFLECT_SCALAR(u32, EK_TYPE_U32)
EK_REFLECT_SCALAR(u64, EK_TYPE_U64)
EK_REFLECT_SCALAR(s8, EK_TYPE_S8)
EK_REFLECT_SCALAR(s16, EK_TYPE_S16)
EK_REFLECT_SCALAR(s32, EK_TYPE_S32)
EK_REFLECT_SCALAR(s64, EK_TYPE_S64)
EK_REFLECT_SCALAR(f32, EK_TYPE_F32)
EK_REFLECT_SCALAR(f64, EK_TYPE_F64)
const ek_type_t *ek_type_of_raw(void) {
  static const ek_type_t type = { .name = "raw", .kind = EK_TYPE_RAW, .size = 1, .align = 1 };
  return &type;
}

static const ek_type_t *ek_type_scalar(u32 kind) {
  switch (kind) {
    case EK_TYPE_BOOL: return ek_type_of_bool();
    case EK_TYPE_CHAR: return ek_type_of_c8();
    case EK_TYPE_U8: return ek_type_of_u8();
    case EK_TYPE_U16: return ek_type_of_u16();
    case EK_TYPE_U32: return ek_type_of_u32();
    case EK_TYPE_U64: return ek_type_of_u64();
    case EK_TYPE_S8: return ek_type_of_s8();
    case EK_TYPE_S16: return ek_type_of_s16();
    case EK_TYPE_S32: return ek_type_of_s32();
    case EK_TYPE_S64: return ek_type_of_s64();
    case EK_TYPE_F32: return ek_type_of_f32();
    case EK_TYPE_F64: return ek_type_of_f64();
    case EK_TYPE_RAW: return ek_type_of_raw();
    default: return NULL;
  }
}

// ---------------------------------------------------------------------------
// Looking things up

static bool ek_reflect_same_name(const c8 *a, const c8 *b) { return a == b || (a && b && sp_cstr_equal(a, b)); }

const ek_field_t *ek_type_field(const ek_type_t *type, sp_str_t name) {
  for (u32 i = 0; type->kind == EK_TYPE_STRUCT && i < type->count; i++) {
    if (sp_str_equal_cstr(name, type->fields[i].name)) return &type->fields[i];
  }
  return NULL;
}

// The field of type that f, found at index i of its own struct, is called there. Most of the time it's at i too.
static const ek_field_t *ek_reflect_match(const ek_type_t *type, const ek_field_t *f, u32 i) {
  if (i < type->count && ek_reflect_same_name(type->fields[i].name, f->name)) return &type->fields[i];
  const ek_field_t *found = ek_type_field(type, sp_cstr_as_str(f->name));
  return found || !f->was ? found : ek_type_field(type, sp_cstr_as_str(f->was));
}

// An integer or enum of 1, 2, 4 or 8 bytes, as its bits.
static u64 ek_reflect_bits(const void *p, u32 size) {
  u64 v = 0;
  EK_MEM_COPY(&v, p, EK_MIN(size, 8u));
  return v;
}
static u64 ek_reflect_mask(u32 size) { return size >= 8u ? UINT64_MAX : (1ull << (size * 8u)) - 1u; }

// Which of an enum's values this is; its count when it is none of them.
static u32 ek_type_value_index(const ek_type_t *type, const void *value) {
  u64 bits = ek_reflect_bits(value, type->size), mask = ek_reflect_mask(type->size);
  u32 i = 0;
  while (i < type->count && ((u64)type->values[i].value & mask) != bits) i++;
  return i;
}

sp_str_t ek_type_value_name(const ek_type_t *type, const void *value) {
  u32 i = type->kind == EK_TYPE_ENUM ? ek_type_value_index(type, value) : type->count;
  return i < type->count ? sp_cstr_as_str(type->values[i].name) : (sp_str_t){0};
}

static bool ek_type_is_int(const ek_type_t *t) { return t->kind >= EK_TYPE_U8 && t->kind <= EK_TYPE_S64; }
static bool ek_type_is_number(const ek_type_t *t) { return t->kind >= EK_TYPE_U8 && t->kind <= EK_TYPE_F64; }

u32 ek_field_used(const ek_type_t *type, const ek_field_t *f, const void *value) {
  const ek_field_t *len = f->len ? ek_type_field(type, sp_cstr_as_str(f->len)) : NULL;
  if (!len) return f->count;
  const ek_type_t *t = ek_field_type(len);
  u64 n = ek_reflect_bits((const u8 *)value + len->offset, t->size);
  bool negative = t->kind >= EK_TYPE_S8 && n >> (t->size * 8u - 1u);
  return negative ? 0u : (u32)EK_MIN(n, (u64)f->count);
}

// ---------------------------------------------------------------------------
// Checking and comparing descriptions

static sp_str_t ek_type_problem(ek_arena_t *arena, const ek_type_t *type, const c8 *field, const c8 *what) {
  u64 cap = 320;
  c8 *buf = EK_PUSH_ARRAY(arena, c8, cap);
  sp_str_r r = sp_fmt_buf(buf, cap, "{}{}{}: {}", sp_fmt_cstr(type->name), sp_fmt_cstr(field ? "." : ""), sp_fmt_cstr(field ? field : ""), sp_fmt_cstr(what));
  return r.err ? sp_cstr_as_str("a type's description is wrong") : r.value;
}

sp_str_t ek_type_check(ek_arena_t *arena, const ek_type_t *type) {
  if (type->kind == EK_TYPE_ENUM) {
    if (type->size != 1 && type->size != 2 && type->size != 4 && type->size != 8) return ek_type_problem(arena, type, NULL, "an enum of an odd size");
    return type->count ? (sp_str_t){0} : ek_type_problem(arena, type, NULL, "no values");
  }
  if (type->kind != EK_TYPE_STRUCT) return (sp_str_t){0};
  for (u32 i = 0; i < type->count; i++) {
    const ek_field_t *f = &type->fields[i];
    const ek_type_t *t = ek_field_type(f);
    for (u32 k = 0; k < i; k++) {
      if (ek_reflect_same_name(type->fields[k].name, f->name)) return ek_type_problem(arena, type, f->name, "listed twice");
    }
    if (f->len) {
      const ek_field_t *len = ek_type_field(type, sp_cstr_as_str(f->len));
      if (!len || len->count != 1 || !ek_type_is_int(ek_field_type(len))) return ek_type_problem(arena, type, f->name, ".len isn't the name of an integer field");
    }
    if (t->kind == EK_TYPE_STRUCT || t->kind == EK_TYPE_ENUM) {
      sp_str_t inside = ek_type_check(arena, t);
      if (inside.len) return inside;
    }
  }
  // Going up the struct: what comes next, and whether the hole before it is more than padding.
  for (u32 at = 0; at < type->size;) {
    const ek_field_t *next = NULL, *before = NULL;
    for (u32 i = 0; i < type->count; i++) {
      const ek_field_t *f = &type->fields[i];
      if (f->offset >= at && (!next || f->offset < next->offset)) next = f;
      if (f->offset < at && (!before || f->offset > before->offset)) before = f;
    }
    u32 end = next ? next->offset : type->size;
    // A raw field's alignment isn't known: 8 is the most it can be without help.
    const ek_type_t *t = next ? ek_field_type(next) : NULL;
    u32 align = !t ? type->align : t->kind == EK_TYPE_RAW ? 8u : t->align;
    if (end - at >= align) return ek_type_problem(arena, type, before ? before->name : NULL, before ? "the field after it isn't listed" : "the first field isn't listed");
    if (!next) break;
    at = next->offset + next->count * t->size;
  }
  return (sp_str_t){0};
}

// Dev builds: a wrong description is a programmer's error.
static void ek_reflect_assert(const ek_type_t *type) {
#if defined(EK_DEV)
  ek_temp_t t = ek_scratch_begin(NULL);
  sp_str_t wrong = ek_type_check(t.arena, type);
  if (wrong.len) EK_LOG(EK_LOG_ERROR, "reflect", "{}", sp_fmt_str(wrong));
  EK_ASSERT(!wrong.len);
  ek_temp_end(t);
#else
  (void)type;
#endif
}

static u64 ek_reflect_hash(u64 h, const void *data, u64 n) { // FNV-1a
  for (u64 i = 0; i < n; i++) h = (h ^ ((const u8 *)data)[i]) * 1099511628211ull;
  return h;
}
static u64 ek_reflect_hash_name(u64 h, const c8 *s) { return ek_reflect_hash(h, s ? s : "", (s ? sp_cstr_len(s) : 0u) + 1u); }

static u64 ek_type_hash_into(u64 h, const ek_type_t *type) {
  u32 head[2] = { (u32)type->kind, type->count };
  h = ek_reflect_hash(h, head, sizeof head);
  if (type->kind == EK_TYPE_ENUM) {
    for (u32 i = 0; i < type->count; i++) {
      h = ek_reflect_hash_name(h, type->values[i].name);
      h = ek_reflect_hash(h, &type->values[i].value, 8);
    }
  } else if (type->kind == EK_TYPE_STRUCT) {
    for (u32 i = 0; i < type->count; i++) {
      const ek_field_t *f = &type->fields[i];
      u32 shape[2] = { f->count, f->flags };
      f64 limits[3] = { f->min, f->max, f->step };
      h = ek_reflect_hash_name(h, f->name);
      h = ek_reflect_hash_name(h, f->len);
      h = ek_reflect_hash(h, shape, sizeof shape);
      h = ek_reflect_hash(h, limits, sizeof limits);
      h = ek_type_hash_into(h, ek_field_type(f));
    }
  }
  return h;
}

u64 ek_type_hash(const ek_type_t *type) {
  ek_reflect_assert(type);
  return ek_type_hash_into(14695981039346656037ull, type);
}

bool ek_type_same_layout(const ek_type_t *a, const ek_type_t *b) {
  if (a->kind != b->kind || a->size != b->size) return false;
  if (a->kind == EK_TYPE_ENUM) {
    for (u32 i = 0; i < EK_MAX(a->count, b->count); i++) {
      if (i >= a->count || i >= b->count || a->values[i].value != b->values[i].value || !ek_reflect_same_name(a->values[i].name, b->values[i].name)) return false;
    }
  }
  if (a->kind != EK_TYPE_STRUCT) return true;
  if (a->count != b->count) return false;
  for (u32 i = 0; i < a->count; i++) {
    const ek_field_t *f = &a->fields[i], *g = &b->fields[i];
    if (f->offset != g->offset || f->count != g->count || !ek_reflect_same_name(f->name, g->name) || !ek_type_same_layout(ek_field_type(f), ek_field_type(g))) return false;
  }
  return true;
}

static const c8 *ek_reflect_clone_name(ek_arena_t *arena, const c8 *s) { return s ? ek_arena_cstr(arena, sp_cstr_as_str(s)) : NULL; }

const ek_type_t *ek_type_clone(ek_arena_t *arena, const ek_type_t *type) {
  if (type->kind != EK_TYPE_STRUCT && type->kind != EK_TYPE_ENUM) return ek_type_scalar((u32)type->kind);
  ek_type_t *t = EK_PUSH(arena, ek_type_t);
  *t = *type;
  t->name = ek_reflect_clone_name(arena, type->name);
  if (type->kind == EK_TYPE_ENUM) {
    ek_type_value_t *values = EK_PUSH_ARRAY(arena, ek_type_value_t, type->count);
    for (u32 i = 0; i < type->count; i++) values[i] = (ek_type_value_t){ ek_reflect_clone_name(arena, type->values[i].name), type->values[i].value };
    t->values = values;
    return t;
  }
  ek_field_t *fields = EK_PUSH_ARRAY(arena, ek_field_t, type->count);
  for (u32 i = 0; i < type->count; i++) {
    fields[i] = type->fields[i];
    fields[i].type = ek_type_clone(arena, ek_field_type(&type->fields[i]));
    fields[i].type_fn = NULL;
    fields[i].name = ek_reflect_clone_name(arena, fields[i].name);
    fields[i].len = ek_reflect_clone_name(arena, fields[i].len);
    fields[i].was = ek_reflect_clone_name(arena, fields[i].was);
    fields[i].label = ek_reflect_clone_name(arena, fields[i].label);
    fields[i].help = ek_reflect_clone_name(arena, fields[i].help);
  }
  t->fields = fields;
  return t;
}

// ---------------------------------------------------------------------------
// Numbers: any kind to any other, stopping at the ends

typedef struct {
  bool is_float, negative;
  u64 magnitude; // integers
  f64 f;
} ek_reflect_number_t;

typedef struct {
  f64 min, max, step;
} ek_reflect_limits_t;

static bool ek_reflect_limited(ek_reflect_limits_t l) { return l.max > l.min; }
// A field's own limits, or those of the struct it is in.
static ek_reflect_limits_t ek_reflect_limits(const ek_field_t *f, ek_reflect_limits_t outer) {
  return f->max > f->min ? (ek_reflect_limits_t){ f->min, f->max, f->step } : outer;
}

static bool ek_reflect_finite(f64 v) { return v - v == 0.0; }

static ek_reflect_number_t ek_reflect_read(const ek_type_t *t, const void *p) {
  if (t->kind == EK_TYPE_F32) {
    f32 v;
    EK_MEM_COPY(&v, p, 4);
    return (ek_reflect_number_t){ .is_float = true, .f = (f64)v };
  }
  if (t->kind == EK_TYPE_F64) {
    f64 v;
    EK_MEM_COPY(&v, p, 8);
    return (ek_reflect_number_t){ .is_float = true, .f = v };
  }
  u64 bits = ek_reflect_bits(p, t->size);
  bool negative = t->kind >= EK_TYPE_S8 && t->kind <= EK_TYPE_S64 && bits >> (t->size * 8u - 1u);
  return (ek_reflect_number_t){ .negative = negative, .magnitude = negative ? (~bits + 1u) & ek_reflect_mask(t->size) : bits };
}

static f64 ek_reflect_as_f64(ek_reflect_number_t n) { return n.is_float ? n.f : n.negative ? -(f64)n.magnitude : (f64)n.magnitude; }

static void ek_reflect_write(const ek_type_t *t, void *p, ek_reflect_number_t n) {
  if (t->kind == EK_TYPE_F64) {
    f64 v = ek_reflect_as_f64(n);
    EK_MEM_COPY(p, &v, 8);
    return;
  }
  if (t->kind == EK_TYPE_F32) {
    f64 v = ek_reflect_as_f64(n), most = 3.4028234663852886e38;
    if (ek_reflect_finite(v)) v = EK_CLAMP(v, -most, most);
    f32 out = (f32)v;
    EK_MEM_COPY(p, &out, 4);
    return;
  }
  bool is_signed = t->kind >= EK_TYPE_S8;
  u64 most = is_signed ? ek_reflect_mask(t->size) >> 1 : ek_reflect_mask(t->size);
  if (n.is_float) { // rounded to the nearest; NaN is 0
    f64 v = n.f;
    n.negative = v < 0.0;
    if (n.negative) v = -v;
    n.magnitude = v != v ? 0u : v >= 18446744073709549568.0 ? UINT64_MAX : (u64)(v + (v < 4503599627370496.0 ? 0.5 : 0.0));
  }
  if (n.negative && !is_signed) n.magnitude = 0;
  u64 magnitude = EK_MIN(n.magnitude, n.negative ? most + 1u : most);
  u64 bits = n.negative ? ~magnitude + 1u : magnitude;
  EK_MEM_COPY(p, &bits, t->size);
}

// From a file: nothing outside the limits, nothing that isn't a number. False: keep what was there.
static bool ek_reflect_tame(ek_reflect_number_t *n, ek_reflect_limits_t l) {
  if (n->is_float && !ek_reflect_finite(n->f)) return false;
  if (!ek_reflect_limited(l)) return true;
  f64 v = ek_reflect_as_f64(*n);
  if (v < l.min) *n = (ek_reflect_number_t){ .is_float = true, .f = l.min };
  if (v > l.max) *n = (ek_reflect_number_t){ .is_float = true, .f = l.max };
  return true;
}

// ---------------------------------------------------------------------------
// Converting: dst says what is looked for, so the work is bounded by it whatever src claims to be.

// live: src is this program's own memory (hot reload), so raw fields and odd numbers come over as they are.
static void ek_reflect_copy(const ek_type_t *dt, u8 *d, const ek_type_t *st, const u8 *s, bool live, ek_reflect_limits_t outer);

// Text of at most n bytes, cut before a character that doesn't fit whole.
static void ek_reflect_copy_text(u8 *d, u32 cap, const u8 *s, u32 n) {
  u32 room = cap > 1u ? cap - 1u : cap, len = 0;
  while (len < n && s[len]) len++;
  if (len > room) {
    len = room;
    while (len > 0 && (s[len] & 0xC0u) == 0x80u) len--;
  }
  EK_MEM_COPY(d, s, len);
  EK_MEM_ZERO(d + len, cap - len);
}

static void ek_reflect_copy_one(const ek_type_t *dt, u8 *d, const ek_type_t *st, const u8 *s, bool live, ek_reflect_limits_t l) {
  if (dt->kind == EK_TYPE_STRUCT) {
    if (st->kind == EK_TYPE_STRUCT) ek_reflect_copy(dt, d, st, s, live, l);
    return;
  }
  if (dt->kind == EK_TYPE_ENUM) {
    u32 at = dt->count;
    if (st->kind == EK_TYPE_ENUM) {
      u32 from = ek_type_value_index(st, s);
      if (from == st->count) { // not one of its names (flags together, say)
        if (live && st->size == dt->size) EK_MEM_COPY(d, s, dt->size);
        return;
      }
      for (at = 0; at < dt->count && !ek_reflect_same_name(dt->values[at].name, st->values[from].name);) at++;
    } else if (ek_type_is_int(st)) {
      u64 bits = ek_reflect_bits(s, st->size);
      for (at = 0; at < dt->count && (u64)dt->values[at].value != bits;) at++;
    }
    if (at < dt->count) EK_MEM_COPY(d, &dt->values[at].value, dt->size);
    return;
  }
  ek_reflect_number_t n;
  if (ek_type_is_number(st)) n = ek_reflect_read(st, s);
  else if (st->kind == EK_TYPE_BOOL) n = (ek_reflect_number_t){ .magnitude = *s != 0 };
  else if (st->kind == EK_TYPE_ENUM) n = ek_reflect_read(st->size == 1 ? ek_type_of_s8() : st->size == 2 ? ek_type_of_s16() : st->size == 4 ? ek_type_of_s32() : ek_type_of_s64(), s);
  else return;
  if (dt->kind == EK_TYPE_BOOL) *d = ek_reflect_as_f64(n) != 0.0;
  else if (ek_type_is_number(dt) && (live || ek_reflect_tame(&n, l))) {
    if (dt->kind == st->kind && live) EK_MEM_COPY(d, s, dt->size);
    else ek_reflect_write(dt, d, n);
  }
}

// After a value came from anywhere: no .len says more elements than there are.
static void ek_reflect_fix_lens(const ek_type_t *type, u8 *value) {
  for (u32 i = 0; i < type->count; i++) {
    const ek_field_t *f = &type->fields[i], *len = f->len ? ek_type_field(type, sp_cstr_as_str(f->len)) : NULL;
    if (!len) continue;
    ek_reflect_write(ek_field_type(len), value + len->offset, (ek_reflect_number_t){ .magnitude = ek_field_used(type, f, value) });
  }
}

static void ek_reflect_copy(const ek_type_t *dt, u8 *d, const ek_type_t *st, const u8 *s, bool live, ek_reflect_limits_t outer) {
  for (u32 i = 0; i < dt->count; i++) {
    const ek_field_t *df = &dt->fields[i], *sf = ek_reflect_match(st, df, i);
    if (!sf) continue;
    const ek_type_t *dft = ek_field_type(df), *sft = ek_field_type(sf);
    u8 *to = d + df->offset;
    const u8 *from = s + sf->offset;
    if (dft->kind == EK_TYPE_RAW || sft->kind == EK_TYPE_RAW) {
      if (live && df->count * dft->size == sf->count * sft->size) EK_MEM_COPY(to, from, df->count * dft->size);
    } else if (dft->kind == EK_TYPE_CHAR) {
      if (sft->kind == EK_TYPE_CHAR) ek_reflect_copy_text(to, df->count, from, sf->count);
    } else if (sft->kind != EK_TYPE_CHAR) {
      ek_reflect_limits_t l = ek_reflect_limits(df, outer);
      for (u32 k = 0; k < EK_MIN(df->count, sf->count); k++) ek_reflect_copy_one(dft, to + k * dft->size, sft, from + k * sft->size, live, l);
    }
  }
  ek_reflect_fix_lens(dt, d);
}

void ek_reflect_convert(const ek_type_t *dst_type, void *dst, const ek_type_t *src_type, const void *src) {
  EK_ASSERT(dst_type->kind == EK_TYPE_STRUCT && src_type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(dst_type);
  ek_reflect_copy(dst_type, dst, src_type, src, true, (ek_reflect_limits_t){0});
}

// ---------------------------------------------------------------------------
// Saves: a header, the types (each after the ones it is made of), and the value packed without holes. All
// little-endian; sizes and counts are checked against the bytes there are.

#define EK_REFLECT_MAGIC 0x31524B45u // "EKR1"
#define EK_REFLECT_MOST EK_MB(256)
#define EK_REFLECT_TYPES 256u        // kinds of struct and enum in one save
#define EK_REFLECT_FIELDS 1024u      // of one struct, or values of one enum
#define EK_REFLECT_NAME 127u
#define EK_REFLECT_FIRST 32u         // a type's number: its kind below this, its place in the list from here on

typedef struct {
  u32 magic, version, types_size, value_size;
  u32 crc; // of everything after the header
  u32 zero;
} ek_reflect_header_t;

typedef struct {
  const ek_type_t *from[EK_REFLECT_TYPES]; // the program's
  ek_type_t *packed[EK_REFLECT_TYPES];     // the same with only saved fields, one after another
  u32 count;
} ek_reflect_types_t;

// The type's number; 0: there is nothing in it to save, and it isn't in the list.
static u32 ek_reflect_pack_type(ek_arena_t *arena, ek_reflect_types_t *all, const ek_type_t *type) {
  if (type->kind != EK_TYPE_STRUCT && type->kind != EK_TYPE_ENUM) return (u32)type->kind;
  for (u32 i = 0; i < all->count; i++) {
    if (all->from[i] == type) return EK_REFLECT_FIRST + i;
  }
  ek_type_t *t = EK_PUSH(arena, ek_type_t);
  *t = *type;
  if (type->kind == EK_TYPE_STRUCT) {
    ek_field_t *fields = EK_PUSH_ARRAY(arena, ek_field_t, type->count);
    t->count = 0;
    t->size = 0;
    for (u32 i = 0; i < type->count; i++) {
      const ek_field_t *f = &type->fields[i];
      const ek_type_t *ft = ek_field_type(f);
      if ((f->flags & EK_FIELD_NO_SAVE) || ft->kind == EK_TYPE_RAW) continue;
      u32 at = ek_reflect_pack_type(arena, all, ft);
      if (!at) continue;
      const ek_type_t *packed = at < EK_REFLECT_FIRST ? ft : all->packed[at - EK_REFLECT_FIRST];
      fields[t->count++] = (ek_field_t){ .name = f->name, .type = packed, .offset = t->size, .count = f->count };
      t->size += f->count * packed->size;
    }
    t->fields = fields;
    if (!t->size) return 0;
  }
  EK_ASSERT(all->count < EK_REFLECT_TYPES);
  all->from[all->count] = type;
  all->packed[all->count] = t;
  return EK_REFLECT_FIRST + all->count++;
}

// Writes into a buffer, or only counts when there is none.
typedef struct {
  u8 *data;
  u64 len;
} ek_reflect_out_t;

static void ek_reflect_put(ek_reflect_out_t *o, const void *p, u64 n) {
  if (o->data) EK_MEM_COPY(o->data + o->len, p, n);
  o->len += n;
}
static void ek_reflect_put_u32(ek_reflect_out_t *o, u32 v) { ek_reflect_put(o, &v, 4); }
static void ek_reflect_put_name(ek_reflect_out_t *o, const c8 *name) {
  u32 n = sp_cstr_len(name);
  EK_ASSERT(n > 0 && n <= EK_REFLECT_NAME);
  u8 len = (u8)EK_MIN(n, EK_REFLECT_NAME);
  ek_reflect_put(o, &len, 1);
  ek_reflect_put(o, name, len);
}

static void ek_reflect_put_types(ek_reflect_out_t *o, const ek_reflect_types_t *all) {
  ek_reflect_put_u32(o, all->count);
  for (u32 i = 0; i < all->count; i++) {
    const ek_type_t *t = all->packed[i];
    ek_reflect_put_name(o, t->name);
    ek_reflect_put_u32(o, (u32)t->kind);
    ek_reflect_put_u32(o, t->size);
    ek_reflect_put_u32(o, t->count);
    for (u32 k = 0; k < t->count; k++) {
      if (t->kind == EK_TYPE_ENUM) {
        ek_reflect_put_name(o, t->values[k].name);
        ek_reflect_put(o, &t->values[k].value, 8);
        continue;
      }
      const ek_field_t *f = &t->fields[k];
      u32 number = (u32)f->type->kind;
      for (u32 j = 0; j < i; j++) number = all->packed[j] == f->type ? EK_REFLECT_FIRST + j : number;
      ek_reflect_put_name(o, f->name);
      ek_reflect_put_u32(o, number);
      ek_reflect_put_u32(o, f->offset);
      ek_reflect_put_u32(o, f->count);
    }
  }
}

sp_mem_slice_t ek_reflect_save(ek_arena_t *arena, const ek_type_t *type, const void *value, u32 version) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_temp_t t = ek_scratch_begin(arena);
  ek_reflect_types_t *all = EK_PUSH(t.arena, ek_reflect_types_t);
  ek_reflect_pack_type(t.arena, all, type);
  EK_ASSERT(all->count && "nothing in it to save");
  const ek_type_t *packed = all->packed[all->count - 1u];
  EK_ASSERT(packed->size <= EK_REFLECT_MOST);
  ek_reflect_out_t types = {0};
  ek_reflect_put_types(&types, all);
  u64 size = sizeof(ek_reflect_header_t) + types.len + packed->size;
  u8 *out = ek_arena_push(arena, size, 8);
  types = (ek_reflect_out_t){ .data = out + sizeof(ek_reflect_header_t) };
  ek_reflect_put_types(&types, all);
  ek_reflect_copy(packed, types.data + types.len, type, value, true, (ek_reflect_limits_t){0});
  ek_reflect_header_t h = { .magic = EK_REFLECT_MAGIC, .version = version, .types_size = (u32)types.len, .value_size = packed->size,
                            .crc = ek_crc32(0, types.data, types.len + packed->size) };
  EK_MEM_COPY(out, &h, sizeof h);
  ek_temp_end(t);
  return (sp_mem_slice_t){ out, size };
}

typedef struct {
  const u8 *data;
  u64 len, at;
  bool bad;
} ek_reflect_in_t;

static u32 ek_reflect_get_u32(ek_reflect_in_t *in) {
  u32 v = 0;
  if (in->bad || in->len - in->at < 4u) {
    in->bad = true;
    return 0;
  }
  EK_MEM_COPY(&v, in->data + in->at, 4);
  in->at += 4;
  return v;
}
static const c8 *ek_reflect_get_name(ek_reflect_in_t *in, ek_arena_t *arena) {
  u32 n = in->bad || in->at >= in->len ? 0u : in->data[in->at];
  if (!n || n > EK_REFLECT_NAME || in->len - in->at - 1u < n) {
    in->bad = true;
    return "";
  }
  c8 *name = EK_PUSH_ARRAY(arena, c8, n + 1u);
  EK_MEM_COPY(name, in->data + in->at + 1u, n);
  in->at += 1u + n;
  return name;
}

// The saved description, every offset inside its struct; NULL when it isn't one.
static const ek_type_t *ek_reflect_get_types(ek_reflect_in_t *in, ek_arena_t *arena, u32 value_size) {
  u32 count = ek_reflect_get_u32(in);
  if (in->bad || !count || count > EK_REFLECT_TYPES) return NULL;
  ek_type_t *all = EK_PUSH_ARRAY(arena, ek_type_t, count);
  for (u32 i = 0; i < count; i++) {
    ek_type_t *t = &all[i];
    t->name = ek_reflect_get_name(in, arena);
    u32 kind = ek_reflect_get_u32(in);
    t->size = ek_reflect_get_u32(in);
    t->count = ek_reflect_get_u32(in);
    t->align = 1;
    bool is_enum = kind == EK_TYPE_ENUM;
    if (in->bad || (!is_enum && kind != EK_TYPE_STRUCT) || !t->count || t->count > EK_REFLECT_FIELDS || !t->size || t->size > value_size) return NULL;
    if (is_enum && t->size != 1 && t->size != 2 && t->size != 4 && t->size != 8) return NULL;
    t->kind = is_enum ? EK_TYPE_ENUM : EK_TYPE_STRUCT;
    ek_type_value_t *values = is_enum ? EK_PUSH_ARRAY(arena, ek_type_value_t, t->count) : NULL;
    ek_field_t *fields = is_enum ? NULL : EK_PUSH_ARRAY(arena, ek_field_t, t->count);
    for (u32 k = 0; k < t->count; k++) {
      const c8 *name = ek_reflect_get_name(in, arena);
      if (is_enum) {
        u64 low = ek_reflect_get_u32(in), high = ek_reflect_get_u32(in);
        values[k] = (ek_type_value_t){ name, (s64)(low | high << 32) };
      } else {
        u32 number = ek_reflect_get_u32(in), offset = ek_reflect_get_u32(in), n = ek_reflect_get_u32(in);
        const ek_type_t *ft = number < EK_REFLECT_FIRST ? ek_type_scalar(number) : number - EK_REFLECT_FIRST < i ? &all[number - EK_REFLECT_FIRST] : NULL;
        if (in->bad || !ft || ft->kind == EK_TYPE_RAW || !n || (u64)offset + (u64)n * ft->size > t->size) return NULL;
        fields[k] = (ek_field_t){ .name = name, .type = ft, .offset = offset, .count = n };
      }
      if (in->bad) return NULL;
    }
    t->values = values;
    t->fields = fields;
  }
  const ek_type_t *root = &all[count - 1u];
  return in->at == in->len && root->kind == EK_TYPE_STRUCT && root->size == value_size ? root : NULL;
}

// A save's header and description, checked; NULL when it isn't one. The value is its last h->value_size bytes.
static const ek_type_t *ek_reflect_open(ek_arena_t *arena, sp_mem_slice_t bytes, ek_reflect_header_t *h) {
  if (bytes.len < sizeof *h) return NULL;
  EK_MEM_COPY(h, bytes.data, sizeof *h);
  const u8 *body = (const u8 *)bytes.data + sizeof *h;
  u64 size = bytes.len - sizeof *h;
  if (h->magic != EK_REFLECT_MAGIC || h->zero || (u64)h->types_size + h->value_size != size || size > EK_REFLECT_MOST + EK_MB(16)) return NULL;
  if (ek_crc32(0, body, size) != h->crc) return NULL;
  ek_reflect_in_t in = { .data = body, .len = h->types_size };
  return ek_reflect_get_types(&in, arena, h->value_size);
}

const ek_type_t *ek_reflect_saved_type(ek_arena_t *arena, sp_mem_slice_t bytes) {
  ek_reflect_header_t h;
  return ek_reflect_open(arena, bytes, &h);
}

ek_err_t ek_reflect_load(const ek_type_t *type, void *value, sp_mem_slice_t bytes, u32 *version) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_reflect_header_t h;
  ek_temp_t t = ek_scratch_begin(NULL);
  const ek_type_t *saved = ek_reflect_open(t.arena, bytes, &h);
  if (saved) {
    ek_reflect_copy(type, value, saved, (const u8 *)bytes.data + sizeof h + h.types_size, false, (ek_reflect_limits_t){0});
    if (version) *version = h.version;
  }
  ek_temp_end(t);
  return saved ? EK_OK : EK_ERR_INVALID_DATA;
}
