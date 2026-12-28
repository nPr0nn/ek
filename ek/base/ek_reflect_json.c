#include "base/ek_reflect.h"
#include "base/ek_lane.h"
#include "base/ek_number.h"

// ---------------------------------------------------------------------------
// Writing: run twice, first only counting (ek_reflect_out_t).

static void ek_json_put(ek_reflect_out_t *o, const c8 *s) { ek_reflect_put(o, s, sp_cstr_len(s)); }
static void ek_json_line(ek_reflect_out_t *o, u32 depth) {
  ek_json_put(o, "\n");
  for (u32 i = 0; i < depth; i++) ek_json_put(o, "  ");
}

static void ek_json_put_text(ek_reflect_out_t *o, const u8 *s, u32 cap) {
  ek_json_put(o, "\"");
  for (u32 i = 0; i < cap && s[i]; i++) {
    c8 escape[7] = { '\\', 0 };
    switch (s[i]) {
      case '"': escape[1] = '"'; break;
      case '\\': escape[1] = '\\'; break;
      case '\n': escape[1] = 'n'; break;
      case '\t': escape[1] = 't'; break;
      case '\r': escape[1] = 'r'; break;
      default:
        if (s[i] >= 0x20) {
          ek_reflect_put(o, &s[i], 1);
          continue;
        }
        EK_MEM_COPY(escape, "\\u00", 4);
        escape[4] = (c8)('0' + (s[i] >> 4));
        escape[5] = "0123456789abcdef"[s[i] & 15u];
    }
    ek_json_put(o, escape);
  }
  ek_json_put(o, "\"");
}

static bool ek_json_saved(const ek_field_t *f) { return !(f->flags & EK_FIELD_NO_SAVE) && ek_field_type(f)->kind != EK_TYPE_RAW; }

// The field that says how much of an array is used: the array's length says it already.
static bool ek_json_is_len(const ek_type_t *type, const ek_field_t *f) {
  for (u32 i = 0; i < type->count; i++) {
    if (type->fields[i].len && sp_cstr_equal(type->fields[i].len, f->name) && ek_json_saved(&type->fields[i])) return true;
  }
  return false;
}

// Small structs of plain numbers go on one line: { "x": 1, "y": 2 }.
static bool ek_json_is_small(const ek_type_t *type) {
  if (type->kind != EK_TYPE_STRUCT) return true;
  for (u32 i = 0; i < type->count; i++) {
    if (type->fields[i].count != 1 || ek_field_type(&type->fields[i])->kind == EK_TYPE_STRUCT) return false;
  }
  return type->count <= 4;
}

static void ek_json_put_struct(ek_reflect_out_t *o, const ek_type_t *type, const u8 *value, u32 depth);

static void ek_json_put_one(ek_reflect_out_t *o, const ek_type_t *t, const u8 *p, u32 depth) {
  c8 buf[32];
  if (t->kind == EK_TYPE_STRUCT) {
    ek_json_put_struct(o, t, p, depth);
  } else if (t->kind == EK_TYPE_BOOL) {
    ek_json_put(o, *p ? "true" : "false");
  } else if (t->kind == EK_TYPE_F32 || t->kind == EK_TYPE_F64) {
    f32 v32 = 0.0f;
    f64 v64 = 0.0;
    if (t->kind == EK_TYPE_F32) EK_MEM_COPY(&v32, p, 4);
    else EK_MEM_COPY(&v64, p, 8);
    sp_str_t s = t->kind == EK_TYPE_F32 ? ek_f32_to_text(v32, buf) : ek_f64_to_text(v64, buf);
    bool quoted = s.data[0] == 'b';
    if (quoted) ek_json_put(o, "\"");
    ek_reflect_put(o, s.data, s.len);
    if (quoted) ek_json_put(o, "\"");
  } else {
    sp_str_t name = ek_type_value_name(t, p);
    if (name.len) {
      ek_json_put_text(o, (const u8 *)name.data, name.len);
      return;
    }
    const ek_type_t *as = t->kind != EK_TYPE_ENUM ? t : t->size == 1 ? ek_type_of_s8() : t->size == 2 ? ek_type_of_s16() : t->size == 4 ? ek_type_of_s32() : ek_type_of_s64();
    ek_reflect_number_t n = ek_reflect_read(as, p);
    u32 len = sizeof buf;
    do buf[--len] = (c8)('0' + n.magnitude % 10u); while (n.magnitude /= 10u);
    if (n.negative) buf[--len] = '-';
    ek_reflect_put(o, buf + len, sizeof buf - len);
  }
}

static void ek_json_put_struct(ek_reflect_out_t *o, const ek_type_t *type, const u8 *value, u32 depth) {
  bool on_a_row = ek_json_is_small(type), first = true;
  ek_json_put(o, on_a_row ? "{ " : "{");
  for (u32 i = 0; i < type->count; i++) {
    const ek_field_t *f = &type->fields[i];
    const ek_type_t *t = ek_field_type(f);
    if (!ek_json_saved(f) || ek_json_is_len(type, f)) continue;
    if (!first) ek_json_put(o, on_a_row ? ", " : ",");
    if (!on_a_row) ek_json_line(o, depth + 1u);
    first = false;
    ek_json_put_text(o, (const u8 *)f->name, sp_cstr_len(f->name));
    ek_json_put(o, ": ");
    const u8 *p = value + f->offset;
    if (t->kind == EK_TYPE_CHAR) {
      ek_json_put_text(o, p, f->count);
    } else if (f->count == 1 && !f->len) {
      ek_json_put_one(o, t, p, depth + 1u);
    } else {
      u32 used = ek_field_used(type, f, value);
      bool inside = t->kind != EK_TYPE_STRUCT;
      ek_json_put(o, "[");
      for (u32 k = 0; k < used; k++) {
        if (k) ek_json_put(o, inside ? ", " : ",");
        if (!inside) ek_json_line(o, depth + 2u);
        ek_json_put_one(o, t, p + k * t->size, depth + 2u);
      }
      if (used && !inside) ek_json_line(o, depth + 1u);
      ek_json_put(o, "]");
    }
  }
  if (!on_a_row) ek_json_line(o, depth);
  ek_json_put(o, on_a_row ? " }" : "}");
}

sp_str_t ek_reflect_to_json(ek_arena_t *arena, const ek_type_t *type, const void *value) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_reflect_out_t count = {0};
  ek_json_put_struct(&count, type, value, 0);
  ek_reflect_out_t o = { .data = ek_arena_push(arena, count.len + 2u, 1) }; // a newline, and a null for whoever wants one
  ek_json_put_struct(&o, type, value, 0);
  ek_json_put(&o, "\n");
  return (sp_str_t){ .data = (const c8 *)o.data, .len = (u32)o.len };
}

// ---------------------------------------------------------------------------
// Reading: straight into the struct, which says what is expected where

#define EK_JSON_DEPTH 64u // of what is skipped; what is read is as deep as the type

typedef struct {
  sp_str_t text;
  u32 at;
  bool bad;
  ek_json_error_t error;
} ek_json_in_t;

static bool ek_json_fail(ek_json_in_t *in, const c8 *what, sp_str_t name) {
  if (in->bad) return false;
  in->bad = true;
  in->error.line = 1;
  for (u32 i = 0; i < in->at && i < in->text.len; i++) in->error.line += in->text.data[i] == '\n';
  name.len = EK_MIN(name.len, 40u);
  sp_str_r r = sp_fmt_buf(in->error.what, sizeof in->error.what - 1u, "{}{}{}", sp_fmt_str(name), sp_fmt_cstr(name.len ? ": " : ""), sp_fmt_cstr(what));
  in->error.what[r.err ? 0 : r.value.len] = 0;
  return false;
}

static void ek_json_space(ek_json_in_t *in) {
  while (in->at < in->text.len) {
    c8 c = in->text.data[in->at];
    if (c == '/' && in->at + 1u < in->text.len && in->text.data[in->at + 1u] == '/') {
      while (in->at < in->text.len && in->text.data[in->at] != '\n') in->at++;
    } else if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
      in->at++;
    } else {
      return;
    }
  }
}

static c8 ek_json_peek(ek_json_in_t *in) {
  ek_json_space(in);
  return in->at < in->text.len ? in->text.data[in->at] : 0;
}
static bool ek_json_take(ek_json_in_t *in, c8 c) {
  if (in->bad || ek_json_peek(in) != c) return false;
  in->at++;
  return true;
}

// Four hex digits after \u.
static bool ek_json_hex4(ek_json_in_t *in, u32 *out) {
  if (in->text.len - in->at < 4u) return false;
  u32 v = 0;
  for (u32 i = 0; i < 4; i++) {
    c8 c = in->text.data[in->at++];
    u32 d = c >= '0' && c <= '9' ? (u32)(c - '0') : c >= 'a' && c <= 'f' ? (u32)(c - 'a') + 10u : c >= 'A' && c <= 'F' ? (u32)(c - 'A') + 10u : 16u;
    if (d > 15u) return false;
    v = v << 4 | d;
  }
  *out = v;
  return true;
}

// A string into out: at most cap bytes, never part of a character. What doesn't fit is dropped.
static bool ek_json_string(ek_json_in_t *in, c8 *out, u32 cap, u32 *len) {
  *len = 0;
  if (!ek_json_take(in, '"')) return ek_json_fail(in, "text in quotes was expected", (sp_str_t){0});
  bool full = false;
  while (in->at < in->text.len) {
    u8 c = (u8)in->text.data[in->at++], bytes[4] = { c };
    u32 n = 1;
    if (c == '"') return true;
    if (c == '\n') break;
    if (c == '\\' && in->at < in->text.len) {
      c = (u8)in->text.data[in->at++];
      switch (c) {
        case 'n': bytes[0] = '\n'; break;
        case 't': bytes[0] = '\t'; break;
        case 'r': bytes[0] = '\r'; break;
        case 'b': bytes[0] = '\b'; break;
        case 'f': bytes[0] = '\f'; break;
        case '"': case '\\': case '/': bytes[0] = c; break;
        case 'u': {
          u32 code, low;
          if (!ek_json_hex4(in, &code)) return ek_json_fail(in, "\\u takes four hex digits", (sp_str_t){0});
          if (code >= 0xD800u && code < 0xDC00u && in->text.len - in->at >= 6u && in->text.data[in->at] == '\\' && in->text.data[in->at + 1u] == 'u') {
            in->at += 2;
            if (!ek_json_hex4(in, &low)) return ek_json_fail(in, "\\u takes four hex digits", (sp_str_t){0});
            code = low >= 0xDC00u && low < 0xE000u ? 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u) : 0xFFFDu;
          }
          if (!code || (code >= 0xD800u && code < 0xE000u)) code = 0xFFFDu;
          if (code < 0x80u) bytes[0] = (u8)code;
          else if (code < 0x800u) n = 2, bytes[0] = (u8)(0xC0u | code >> 6);
          else if (code < 0x10000u) n = 3, bytes[0] = (u8)(0xE0u | code >> 12);
          else n = 4, bytes[0] = (u8)(0xF0u | code >> 18);
          for (u32 k = 1; k < n; k++) bytes[k] = (u8)(0x80u | ((code >> (6u * (n - 1u - k))) & 0x3Fu));
          break;
        }
        default: return ek_json_fail(in, "a \\ is followed by one of nrtbfu/\\ or a quote", (sp_str_t){0});
      }
    } else if (c >= 0xC0u) { // a character's other bytes come with it
      while (n < 4u && in->at < in->text.len && ((u8)in->text.data[in->at] & 0xC0u) == 0x80u) bytes[n++] = (u8)in->text.data[in->at++];
    }
    full = full || *len + n > cap;
    if (full) continue;
    EK_MEM_COPY(out + *len, bytes, n);
    *len += n;
  }
  return ek_json_fail(in, "the text's closing quote is missing", (sp_str_t){0});
}

// A number, true, false or null, as it is written.
static sp_str_t ek_json_word(ek_json_in_t *in) {
  ek_json_space(in);
  u32 from = in->at;
  while (in->at < in->text.len) {
    c8 c = in->text.data[in->at];
    bool part = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '+' || c == '.';
    if (!part) break;
    in->at++;
  }
  return (sp_str_t){ .data = in->text.data + from, .len = in->at - from };
}

// Any value, thrown away.
static bool ek_json_skip(ek_json_in_t *in) {
  c8 closes[EK_JSON_DEPTH], dropped[4];
  u32 depth = 0, len;
  do {
    c8 c = ek_json_peek(in);
    if (depth && c == closes[depth - 1u]) {
      in->at++;
      depth--;
    } else if (c == '{' || c == '[') {
      if (depth == EK_JSON_DEPTH) return ek_json_fail(in, "nested too deep", (sp_str_t){0});
      closes[depth++] = c == '{' ? '}' : ']';
      in->at++;
      continue;
    } else if (c == '"') {
      if (!ek_json_string(in, dropped, 0, &len)) return false;
      if (depth && closes[depth - 1u] == '}' && ek_json_take(in, ':')) continue;
    } else if (!ek_json_word(in).len) {
      return ek_json_fail(in, "a value was expected", (sp_str_t){0});
    }
    if (depth) ek_json_take(in, ',');
  } while (depth);
  return true;
}

static bool ek_json_struct(ek_json_in_t *in, const ek_type_t *type, u8 *value, ek_reflect_limits_t outer);

static bool ek_json_one(ek_json_in_t *in, const ek_type_t *t, u8 *p, sp_str_t name, ek_reflect_limits_t l) {
  if (t->kind == EK_TYPE_STRUCT) return ek_json_struct(in, t, p, l);
  c8 text[EK_REFLECT_NAME + 1u];
  sp_str_t word = { .data = text };
  bool quoted = ek_json_peek(in) == '"';
  if (quoted) {
    if (!ek_json_string(in, text, sizeof text, &word.len)) return false;
  } else {
    word = ek_json_word(in);
  }
  if (t->kind == EK_TYPE_BOOL) {
    bool yes = !quoted && sp_str_equal_cstr(word, "true");
    if (!yes && (quoted || !sp_str_equal_cstr(word, "false"))) return ek_json_fail(in, "true or false was expected", name);
    *p = yes;
    return true;
  }
  if (t->kind == EK_TYPE_ENUM && quoted) {
    for (u32 i = 0; i < t->count; i++) {
      if (!sp_str_equal_cstr(word, t->values[i].name)) continue;
      EK_MEM_COPY(p, &t->values[i].value, t->size);
      return true;
    }
    return ek_json_fail(in, "not one of its values", name);
  }
  ek_reflect_number_t n = {0};
  bool negative = word.len > 1u && word.data[0] == '-', whole = !quoted && word.len > (negative ? 1u : 0u);
  for (u32 i = negative; whole && i < word.len; i++) {
    u32 d = (u32)(word.data[i] - '0');
    whole = d <= 9u && n.magnitude <= (UINT64_MAX - d) / 10u;
    if (whole) n.magnitude = n.magnitude * 10u + d;
  }
  n.negative = negative && n.magnitude;
  if (t->kind == EK_TYPE_ENUM) { // by number only what is one of them
    u64 bits = n.negative ? ~n.magnitude + 1u : n.magnitude;
    for (u32 i = 0; whole && i < t->count; i++) {
      if ((u64)t->values[i].value != bits) continue;
      EK_MEM_COPY(p, &bits, t->size);
      return true;
    }
    return ek_json_fail(in, "not one of its values", name);
  }
  f32 v32;
  if (t->kind == EK_TYPE_F32 && ek_f32_from_text(word, &v32) && (!quoted || word.data[0] == 'b')) n = (ek_reflect_number_t){ .is_float = true, .f = (f64)v32 };
  else if (!whole || t->kind == EK_TYPE_F64) {
    n = (ek_reflect_number_t){ .is_float = true };
    if (!ek_f64_from_text(word, &n.f) || (quoted && word.data[0] != 'b')) return ek_json_fail(in, "a number was expected", name);
  }
  if (ek_reflect_tame(&n, l)) ek_reflect_write(t, p, n);
  return true;
}

static bool ek_json_struct(ek_json_in_t *in, const ek_type_t *type, u8 *value, ek_reflect_limits_t outer) {
  if (!ek_json_take(in, '{')) return ek_json_fail(in, "a { was expected", (sp_str_t){0});
  while (!ek_json_take(in, '}')) {
    c8 text[EK_REFLECT_NAME + 1u];
    sp_str_t name = { .data = text };
    if (!ek_json_string(in, text, sizeof text, &name.len)) return false;
    if (!ek_json_take(in, ':')) return ek_json_fail(in, "a : was expected after the name", name);
    const ek_field_t *f = ek_type_field(type, name);
    for (u32 i = 0; !f && i < type->count; i++) {
      if (type->fields[i].was && sp_str_equal_cstr(name, type->fields[i].was)) f = &type->fields[i];
    }
    if (!f || !ek_json_saved(f)) {
      EK_LOG(EK_LOG_WARN, "reflect", "json: {} has no \"{}\"", sp_fmt_cstr(type->name), sp_fmt_str(name));
      if (!ek_json_skip(in)) return false;
    } else {
      const ek_type_t *t = ek_field_type(f);
      ek_reflect_limits_t l = ek_reflect_limits(f, outer);
      u8 *p = value + f->offset;
      if (t->kind == EK_TYPE_CHAR) {
        u32 len;
        if (ek_json_peek(in) != '"') return ek_json_fail(in, "text in quotes was expected", name);
        EK_MEM_ZERO(p, f->count);
        if (!ek_json_string(in, (c8 *)p, f->count > 1u ? f->count - 1u : 1u, &len)) return false;
      } else if (f->count == 1 && !f->len) {
        if (!ek_json_one(in, t, p, name, l)) return false;
      } else {
        u32 used = 0;
        if (!ek_json_take(in, '[')) return ek_json_fail(in, "a [ was expected", name);
        while (!ek_json_take(in, ']')) {
          if (used < f->count ? !ek_json_one(in, t, p + used * t->size, name, l) : !ek_json_skip(in)) return false;
          used += used < f->count;
          if (!ek_json_take(in, ',') && ek_json_peek(in) != ']') return ek_json_fail(in, "a , or ] was expected", name);
        }
        const ek_field_t *len = f->len ? ek_type_field(type, sp_cstr_as_str(f->len)) : NULL;
        if (len) ek_reflect_write(ek_field_type(len), value + len->offset, (ek_reflect_number_t){ .magnitude = used });
      }
    }
    if (!ek_json_take(in, ',') && ek_json_peek(in) != '}') return ek_json_fail(in, "a , or } was expected", name);
  }
  ek_reflect_fix_lens(type, value);
  return true;
}

bool ek_reflect_from_json(const ek_type_t *type, void *value, sp_str_t text, ek_json_error_t *error) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_temp_t t = ek_scratch_begin(NULL);
  u8 *copy = ek_arena_push_no_zero(t.arena, type->size, EK_MAX(type->align, 1u)); // all of it, or nothing
  EK_MEM_COPY(copy, value, type->size);
  ek_json_in_t in = { .text = text };
  if (text.len >= 3 && EK_MEM_EQ(text.data, "\xEF\xBB\xBF", 3)) in.at = 3; // some editors' mark
  bool ok = ek_json_struct(&in, type, copy, (ek_reflect_limits_t){0});
  if (ok && ek_json_peek(&in)) ok = ek_json_fail(&in, "something after the closing }", (sp_str_t){0});
  if (ok) EK_MEM_COPY(value, copy, type->size);
  if (error) *error = in.error;
  ek_temp_end(t);
  return ok;
}
