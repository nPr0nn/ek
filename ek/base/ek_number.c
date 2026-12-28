#include "base/ek_number.h"

// Powers of ten an f64 holds exactly.
static const f64 ek_number_pow10[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
#define EK_NUMBER_POW10 ((s32)EK_ARRAY_COUNT(ek_number_pow10) - 1)

// v * 10^e: one rounding up to 10^22, more after it (the writers check what they wrote, so theirs come back exactly).
static f64 ek_number_scale(f64 v, s32 e) {
  for (; e > 0; e -= EK_MIN(e, EK_NUMBER_POW10)) v *= ek_number_pow10[EK_MIN(e, EK_NUMBER_POW10)];
  for (; e < 0; e += EK_MIN(-e, EK_NUMBER_POW10)) v /= ek_number_pow10[EK_MIN(-e, EK_NUMBER_POW10)];
  return v;
}

static bool ek_number_hex(sp_str_t t, u32 digits, u64 *out) {
  if (t.len != 5u + digits || !sp_mem_is_equal(t.data, "bits:", 5)) return false;
  u64 bits = 0;
  for (u32 i = 5; i < t.len; i++) {
    c8 c = t.data[i];
    u32 d;
    if (c >= '0' && c <= '9') d = (u32)(c - '0');
    else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a') + 10u;
    else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A') + 10u;
    else return false;
    bits = bits << 4 | d;
  }
  *out = bits;
  return true;
}

static bool ek_number_decimal(sp_str_t t, f64 *out) {
  u32 i = 0;
  bool neg = false, dot = false;
  if (i < t.len && (t.data[i] == '-' || t.data[i] == '+')) neg = t.data[i++] == '-';
  u64 m = 0;
  u32 digits = 0, significant = 0;
  s32 e = 0;
  for (; i < t.len; i++) {
    c8 c = t.data[i];
    if (c == '.' && !dot) {
      dot = true;
      continue;
    }
    if (c < '0' || c > '9') break;
    digits++;
    if (significant == 19) { // more than a u64 holds: they only count for the size
      if (!dot && e < 4096) e++;
      continue;
    }
    m = m * 10u + (u64)(c - '0');
    significant += m != 0;
    if (dot && e > -4096) e--;
  }
  if (!digits) return false;
  if (i < t.len && (t.data[i] == 'e' || t.data[i] == 'E')) {
    i++;
    bool down = false;
    if (i < t.len && (t.data[i] == '-' || t.data[i] == '+')) down = t.data[i++] == '-';
    s32 power = 0;
    u32 first = i;
    for (; i < t.len && t.data[i] >= '0' && t.data[i] <= '9'; i++) power = EK_MIN(power * 10 + (t.data[i] - '0'), 4096);
    if (i == first) return false;
    e += down ? -power : power;
  }
  if (i != t.len) return false;
  f64 v = m ? ek_number_scale((f64)m, e) : 0.0;
  *out = neg ? -v : v;
  return true;
}

bool ek_f32_from_text(sp_str_t text, f32 *out) {
  u64 bits;
  if (ek_number_hex(text, 8, &bits)) {
    u32 low = (u32)bits;
    EK_MEM_COPY(out, &low, 4);
    return true;
  }
  f64 v;
  if (!ek_number_decimal(text, &v)) return false;
  *out = (f32)v;
  return true;
}

bool ek_f64_from_text(sp_str_t text, f64 *out) {
  u64 bits;
  if (!ek_number_hex(text, 16, &bits)) return ek_number_decimal(text, out);
  EK_MEM_COPY(out, &bits, 8);
  return true;
}

// m * 10^-k: 5, 2 -> "0.05"; far from the point, "5e-9".
static sp_str_t ek_number_write(c8 buf[32], bool neg, u64 m, s32 k) {
  c8 digits[40];
  s32 n = 0, len = 0;
  while (m && m % 10u == 0 && (k > 0 || k < -6)) { // "100", but "1e20"
    m /= 10u;
    k--;
  }
  do {
    digits[n++] = (c8)('0' + m % 10u);
    m /= 10u;
  } while (m);
  if (neg) buf[len++] = '-';
  if (k > 12 || k < -6 || (k < 0 && n - k > 16)) {
    for (s32 i = n; i > 0; i--) buf[len++] = digits[i - 1];
    buf[len++] = 'e';
    if (k > 0) buf[len++] = '-';
    u32 power = (u32)(k > 0 ? k : -k);
    if (power >= 100) buf[len++] = (c8)('0' + power / 100u);
    if (power >= 10) buf[len++] = (c8)('0' + power / 10u % 10u);
    buf[len++] = (c8)('0' + power % 10u);
    return (sp_str_t){ .data = buf, .len = (u32)len };
  }
  while (n <= k) digits[n++] = '0';
  for (s32 i = n; i > 0; i--) {
    if (i == k && k) buf[len++] = '.';
    buf[len++] = digits[i - 1];
  }
  for (; k < 0; k++) buf[len++] = '0';
  return (sp_str_t){ .data = buf, .len = (u32)len };
}

static sp_str_t ek_number_bits(c8 buf[32], u64 bits, u32 digits) {
  EK_MEM_COPY(buf, "bits:", 5);
  for (u32 i = 0; i < digits; i++) buf[5u + i] = "0123456789abcdef"[(bits >> (4u * (digits - 1u - i))) & 0xFu];
  return (sp_str_t){ .data = buf, .len = 5u + digits };
}

// The power of ten that leaves a (> 0) with one digit before the point.
static s32 ek_number_power(f64 a) {
  s32 p = 0;
  while (p < 330 && ek_number_scale(a, -p) >= 10.0) p++;
  while (p > -330 && ek_number_scale(a, -p) < 1.0) p--;
  return p;
}

sp_str_t ek_f32_to_text(f32 value, c8 buf[32]) {
  u32 bits;
  EK_MEM_COPY(&bits, &value, 4);
  if ((bits & 0x7FFFFFFFu) == 0) return ek_number_write(buf, bits >> 31, 0, 0);
  if (((bits >> 23) & 0xFFu) != 0xFFu) {
    f64 a = value < 0.0f ? -(f64)value : (f64)value;
    s32 p = ek_number_power(a);
    for (s32 more = 0; more < 10; more++) { // the fewest digits that come back
      sp_str_t s = ek_number_write(buf, value < 0.0f, (u64)(ek_number_scale(a, more - p) + 0.5), more - p);
      f32 back;
      if (ek_f32_from_text(s, &back) && EK_MEM_EQ(&back, &value, 4)) return s;
    }
  }
  return ek_number_bits(buf, bits, 8);
}

sp_str_t ek_f64_to_text(f64 value, c8 buf[32]) {
  u64 bits;
  EK_MEM_COPY(&bits, &value, 8);
  if ((bits & 0x7FFFFFFFFFFFFFFFull) == 0) return ek_number_write(buf, bits >> 63, 0, 0);
  if (((bits >> 52) & 0x7FFu) != 0x7FFu) {
    f64 a = value < 0.0 ? -value : value;
    s32 p = ek_number_power(a);
    for (s32 more = 0; more < 17; more++) {
      sp_str_t s = ek_number_write(buf, value < 0.0, (u64)(ek_number_scale(a, more - p) + 0.5), more - p);
      f64 back;
      if (ek_f64_from_text(s, &back) && EK_MEM_EQ(&back, &value, 8)) return s;
    }
  }
  return ek_number_bits(buf, bits, 16);
}
