// ek/net: addresses, whole messages over a byte stream, join codes (ek_net.h). Pure: no OS calls.

// ---------------------------------------------------------------------------
// Addresses

static s32 ek_net_hex(c8 c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Digits of a decimal number at text[*i], at most max: false when there are none or it is bigger.
static bool ek_net_decimal(sp_str_t text, u32 *i, u32 max, u32 *out) {
  u32 start = *i, v = 0;
  while (*i < text.len && text.data[*i] >= '0' && text.data[*i] <= '9') {
    v = v * 10u + (u32)(text.data[*i] - '0');
    if (v > max || *i - start > 5u) return false;
    (*i)++;
  }
  *out = v;
  return *i > start;
}

static bool ek_net_parse_v4(sp_str_t text, u32 *i, u8 ip[4]) {
  for (u32 k = 0; k < 4; k++) {
    u32 v;
    if (k > 0) {
      if (*i >= text.len || text.data[*i] != '.') return false;
      (*i)++;
    }
    if (!ek_net_decimal(text, i, 255u, &v)) return false;
    ip[k] = (u8)v;
  }
  return true;
}

// IPv6 text up to end (no brackets): groups of hex, one "::" for a run of zeros, an IPv4 tail allowed.
static bool ek_net_parse_v6(sp_str_t text, u32 *i, u32 end, u8 ip[16]) {
  u16 groups[8] = {0};
  u32 count = 0, gap = 8u; // gap: where "::" was (8: none)
  if (*i + 1u < end && text.data[*i] == ':' && text.data[*i + 1u] == ':') {
    gap = 0;
    *i += 2u;
  }
  while (*i < end && count < 8u) {
    // An IPv4 tail: digits then a dot before the next colon.
    u32 j = *i;
    while (j < end && text.data[j] != ':' && text.data[j] != '.') j++;
    if (j < end && text.data[j] == '.') {
      u8 v4[4];
      if (count > 6u || !ek_net_parse_v4(text, i, v4)) return false;
      groups[count++] = (u16)(v4[0] << 8 | v4[1]);
      groups[count++] = (u16)(v4[2] << 8 | v4[3]);
      break;
    }
    u32 v = 0, digits = 0;
    while (*i < end && ek_net_hex(text.data[*i]) >= 0 && digits < 4u) {
      v = v << 4 | (u32)ek_net_hex(text.data[*i]);
      (*i)++;
      digits++;
    }
    if (digits == 0) return false;
    groups[count++] = (u16)v;
    if (*i >= end) break;
    if (text.data[*i] != ':') return false;
    (*i)++;
    if (*i < end && text.data[*i] == ':') {
      if (gap != 8u) return false; // two "::"
      gap = count;
      (*i)++;
    } else if (*i >= end) {
      return false; // ends with one colon
    }
  }
  if (*i != end) return false;
  if (gap == 8u ? count != 8u : count > 7u) return false;
  u16 full[8] = {0};
  if (gap == 8u) {
    for (u32 k = 0; k < 8u; k++) full[k] = groups[k];
  } else {
    for (u32 k = 0; k < gap; k++) full[k] = groups[k];
    u32 tail = count - gap;
    for (u32 k = 0; k < tail; k++) full[8u - tail + k] = groups[gap + k];
  }
  for (u32 k = 0; k < 8u; k++) {
    ip[2 * k] = (u8)(full[k] >> 8);
    ip[2 * k + 1] = (u8)full[k];
  }
  return true;
}

bool ek_net_addr_parse(sp_str_t text, ek_net_addr_t *out) {
  ek_net_addr_t a = {0};
  u32 i = 0;
  while (text.len && (text.data[text.len - 1] == ' ' || text.data[text.len - 1] == '\n' || text.data[text.len - 1] == '\r')) text.len--;
  while (i < text.len && text.data[i] == ' ') i++;
  if (i < text.len && text.data[i] == '[') { // [v6]:port
    u32 close = i + 1u;
    while (close < text.len && text.data[close] != ']') close++;
    if (close >= text.len) return false;
    i++;
    if (!ek_net_parse_v6(text, &i, close, a.ip)) return false;
    a.family = 6;
    i = close + 1u;
    if (i < text.len) {
      u32 port;
      if (text.data[i] != ':') return false;
      i++;
      if (!ek_net_decimal(text, &i, 65535u, &port) || i != text.len) return false;
      a.port = (u16)port;
    }
  } else {
    u32 colons = 0;
    for (u32 k = i; k < text.len; k++) colons += text.data[k] == ':';
    if (colons > 1u) { // bare IPv6, no port
      if (!ek_net_parse_v6(text, &i, (u32)text.len, a.ip)) return false;
      a.family = 6;
    } else {
      if (!ek_net_parse_v4(text, &i, a.ip)) return false;
      a.family = 4;
      if (i < text.len) {
        u32 port;
        if (text.data[i] != ':') return false;
        i++;
        if (!ek_net_decimal(text, &i, 65535u, &port) || i != text.len) return false;
        a.port = (u16)port;
      }
    }
  }
  *out = a;
  return true;
}

static u32 ek_net_put(c8 *out, u32 len, const c8 *s) {
  while (*s && len < EK_NET_ADDR_TEXT - 1u) out[len++] = *s++;
  return len;
}

static u32 ek_net_put_dec(c8 *out, u32 len, u32 v) {
  c8 digits[12];
  u32 n = 0;
  do {
    digits[n++] = (c8)('0' + v % 10u);
    v /= 10u;
  } while (v && n < sizeof digits);
  while (n && len < EK_NET_ADDR_TEXT - 1u) out[len++] = digits[--n];
  return len;
}

u32 ek_net_addr_format(const ek_net_addr_t *a, bool with_port, c8 out[EK_NET_ADDR_TEXT]) {
  u32 len = 0;
  if (a->family == 4) {
    for (u32 k = 0; k < 4; k++) {
      if (k) len = ek_net_put(out, len, ".");
      len = ek_net_put_dec(out, len, a->ip[k]);
    }
    if (with_port) len = ek_net_put_dec(out, ek_net_put(out, len, ":"), a->port);
  } else if (a->family == 6) {
    u16 g[8];
    for (u32 k = 0; k < 8; k++) g[k] = (u16)(a->ip[2 * k] << 8 | a->ip[2 * k + 1]);
    // The longest run of two or more zero groups becomes "::" (RFC 5952), the first if two tie.
    u32 best = 8, best_len = 1;
    for (u32 k = 0; k < 8;) {
      u32 run = 0;
      while (k + run < 8 && g[k + run] == 0) run++;
      if (run > best_len) {
        best = k;
        best_len = run;
      }
      k += run ? run : 1u;
    }
    if (with_port) len = ek_net_put(out, len, "[");
    for (u32 k = 0; k < 8; k++) {
      if (k == best) {
        len = ek_net_put(out, len, "::");
        k += best_len - 1u;
        continue;
      }
      if (k && k != best + best_len) len = ek_net_put(out, len, ":");
      static const c8 hex[] = "0123456789abcdef";
      bool lead = true;
      for (s32 shift = 12; shift >= 0; shift -= 4) {
        u32 d = (u32)(g[k] >> shift) & 15u;
        if (lead && d == 0 && shift) continue;
        lead = false;
        if (len < EK_NET_ADDR_TEXT - 1u) out[len++] = hex[d];
      }
    }
    if (with_port) len = ek_net_put_dec(out, ek_net_put(out, len, "]:"), a->port);
  }
  out[len] = 0;
  return len;
}

ek_net_addr_kind_t ek_net_addr_kind(const ek_net_addr_t *a) {
  const u8 *b = a->ip;
  if (a->family == 4) {
    if (b[0] == 127) return EK_NET_ADDR_LOOPBACK;
    if (b[0] == 10 || (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 192 && b[1] == 168)) return EK_NET_ADDR_PRIVATE;
    if (b[0] == 100 && (b[1] & 0xC0) == 64) return EK_NET_ADDR_SHARED;
    if (b[0] == 169 && b[1] == 254) return EK_NET_ADDR_LINK_LOCAL;
    if (b[0] == 0 || b[0] >= 224 || (b[0] == 192 && b[1] == 0 && (b[2] == 0 || b[2] == 2)) ||
        (b[0] == 198 && (b[1] & 0xFE) == 18) || (b[0] == 198 && b[1] == 51 && b[2] == 100) ||
        (b[0] == 203 && b[1] == 0 && b[2] == 113)) {
      return EK_NET_ADDR_OTHER; // this network, multicast and reserved, IETF, benchmarking, documentation
    }
    return EK_NET_ADDR_GLOBAL;
  }
  if (a->family == 6) {
    bool zero = true;
    for (u32 k = 0; k < 15; k++) zero = zero && b[k] == 0;
    if (zero && b[15] == 1) return EK_NET_ADDR_LOOPBACK;
    if (zero && b[15] == 0) return EK_NET_ADDR_OTHER;
    if ((b[0] & 0xFE) == 0xFC) return EK_NET_ADDR_PRIVATE; // unique local
    if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return EK_NET_ADDR_LINK_LOCAL;
    if (b[0] == 0xFF || (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0D && b[3] == 0xB8)) return EK_NET_ADDR_OTHER;
    if ((b[0] & 0xE0) == 0x20) return EK_NET_ADDR_GLOBAL; // 2000::/3
    return EK_NET_ADDR_OTHER;
  }
  return EK_NET_ADDR_NONE;
}

bool ek_net_addr_equal(const ek_net_addr_t *a, const ek_net_addr_t *b) {
  u32 n = a->family == 6 ? 16u : 4u;
  return a->family == b->family && a->port == b->port && __builtin_memcmp(a->ip, b->ip, n) == 0;
}

// ---------------------------------------------------------------------------
// Messages over a byte stream

bool ek_net_stream_put(ek_net_stream_t *s, const void *msg, u32 len) {
  if (len == 0 || len > EK_NET_MESSAGE_MAX) return false;
  if (s->out_len + 2u + len > EK_NET_STREAM_OUT) { // make room at the end: move what's unsent to the front
    u32 unsent = s->out_len - s->out_head;
    __builtin_memmove(s->out, s->out + s->out_head, unsent);
    s->out_head = 0;
    s->out_len = unsent;
    if (s->out_len + 2u + len > EK_NET_STREAM_OUT) return false;
  }
  s->out[s->out_len] = (u8)len;
  s->out[s->out_len + 1u] = (u8)(len >> 8);
  EK_MEM_COPY(s->out + s->out_len + 2u, msg, len);
  s->out_len += 2u + len;
  return true;
}

u32 ek_net_stream_outgoing(const ek_net_stream_t *s, const u8 **bytes) {
  *bytes = s->out + s->out_head;
  return s->out_len - s->out_head;
}

void ek_net_stream_sent(ek_net_stream_t *s, u32 count) {
  EK_ASSERT(count <= s->out_len - s->out_head);
  s->out_head += count;
  if (s->out_head == s->out_len) s->out_head = s->out_len = 0;
}

u32 ek_net_stream_room(ek_net_stream_t *s, u8 **space) {
  *space = s->in + s->in_len;
  return EK_NET_STREAM_IN - s->in_len;
}

void ek_net_stream_got(ek_net_stream_t *s, u32 count) {
  EK_ASSERT(count <= EK_NET_STREAM_IN - s->in_len);
  s->in_len += count;
}

s32 ek_net_stream_take(ek_net_stream_t *s, void *out, u32 cap) {
  if (s->broken) return -1;
  if (s->in_len < 2u) return 0;
  u32 len = (u32)s->in[0] | (u32)s->in[1] << 8;
  if (len == 0 || len > EK_NET_MESSAGE_MAX || len > cap) {
    s->broken = true;
    return -1;
  }
  if (s->in_len < 2u + len) return 0;
  EK_MEM_COPY(out, s->in + 2u, len);
  s->in_len -= 2u + len;
  __builtin_memmove(s->in, s->in + 2u + len, s->in_len);
  return (s32)len;
}

// ---------------------------------------------------------------------------
// Join codes. The bytes: a header (2 bits per address: 0 none, 1 IPv4, 2 IPv6; bit 6: one port for all; bit 7:
// a newer format), the addresses, the port or ports (big-endian), the secret (4 bytes). Then base32, 5 bits a
// character from the first byte's top bit, zeros padding the last; then the check: CRC-32 of the bytes, mod 32.

static const c8 ek_net_base32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static s32 ek_net_base32_value(c8 c) {
  if (c >= 'a' && c <= 'z') c = (c8)(c - 'a' + 'A');
  if (c == 'O') return 0;
  if (c == 'I' || c == 'L') return 1;
  for (s32 k = 0; k < 32; k++) {
    if (ek_net_base32[k] == c) return k;
  }
  return -1;
}

#define EK_NET_CODE_BYTES (1u + 3u * 16u + 3u * 2u + 4u)

u32 ek_net_code_write(const ek_net_code_t *code, c8 out[EK_NET_CODE_TEXT]) {
  u8 bytes[EK_NET_CODE_BYTES];
  u32 n = 1, count = EK_MIN(code->count, EK_NET_CODE_ADDRS);
  bool one_port = true;
  u8 header = 0;
  for (u32 k = 0; k < count; k++) {
    const ek_net_addr_t *a = &code->addrs[k];
    if (a->family != 4 && a->family != 6) return 0;
    header |= (u8)((a->family == 4 ? 1u : 2u) << (2u * k));
    one_port = one_port && a->port == code->addrs[0].port;
    u32 size = a->family == 4 ? 4u : 16u;
    EK_MEM_COPY(bytes + n, a->ip, size);
    n += size;
  }
  if (count == 0) return 0;
  if (one_port) header |= 0x40;
  for (u32 k = 0; k < (one_port ? 1u : count); k++) {
    bytes[n++] = (u8)(code->addrs[k].port >> 8);
    bytes[n++] = (u8)code->addrs[k].port;
  }
  for (u32 k = 0; k < 4; k++) bytes[n++] = (u8)(code->secret >> (24u - 8u * k));
  bytes[0] = header;

  u32 len = 0, chars = 0, bits = 0, acc = 0;
  for (u32 k = 0; k <= n; k++) {
    if (k < n) {
      acc = acc << 8 | bytes[k];
      bits += 8;
    } else if (bits) { // pad the last character with zeros
      acc <<= 5u - bits;
      bits = 5;
    }
    while (bits >= 5) {
      bits -= 5;
      if (chars && chars % 4u == 0) out[len++] = '-';
      out[len++] = ek_net_base32[(acc >> bits) & 31u];
      chars++;
    }
  }
  if (chars % 4u == 0) out[len++] = '-';
  out[len++] = ek_net_base32[ek_crc32(0, bytes, n) & 31u];
  out[len] = 0;
  return len;
}

ek_net_code_err_t ek_net_code_read(sp_str_t text, ek_net_code_t *out) {
  u8 values[EK_NET_CODE_TEXT];
  u32 count = 0;
  for (u32 k = 0; k < text.len; k++) {
    c8 c = text.data[k];
    if (c == ' ' || c == '-' || c == '\t' || c == '\n' || c == '\r') continue;
    s32 v = ek_net_base32_value(c);
    if (v < 0) return count ? EK_NET_CODE_BAD : EK_NET_CODE_EMPTY;
    if (count == EK_NET_CODE_TEXT) return EK_NET_CODE_BAD;
    values[count++] = (u8)v;
  }
  if (count == 0) return EK_NET_CODE_EMPTY;
  if (count < 3u) return EK_NET_CODE_BAD;
  u32 chars = count - 1u; // the last is the check
  u8 bytes[EK_NET_CODE_BYTES];
  u32 n = 0, bits = 0, acc = 0;
  for (u32 k = 0; k < chars; k++) {
    acc = acc << 5 | values[k];
    bits += 5;
    if (bits >= 8) {
      bits -= 8;
      if (n == EK_NET_CODE_BYTES) return EK_NET_CODE_BAD;
      bytes[n++] = (u8)(acc >> bits);
    }
  }
  if (bits >= 5 || (acc & ((1u << bits) - 1u)) != 0) return EK_NET_CODE_BAD; // a whole extra character, or padding that isn't zero
  if (n == 0) return EK_NET_CODE_BAD;
  if (bytes[0] & 0x80) return EK_NET_CODE_NEWER;
  if ((ek_crc32(0, bytes, n) & 31u) != values[chars]) return EK_NET_CODE_TYPO;

  ek_net_code_t code = {0};
  u8 header = bytes[0];
  bool one_port = header & 0x40;
  u32 at = 1;
  for (u32 k = 0; k < EK_NET_CODE_ADDRS; k++) {
    u32 family = (header >> (2u * k)) & 3u;
    if (family == 0) break;
    if (family == 3) return EK_NET_CODE_NEWER;
    u32 size = family == 1 ? 4u : 16u;
    if (at + size > n) return EK_NET_CODE_BAD;
    code.addrs[k].family = (u8)(family == 1 ? 4 : 6);
    EK_MEM_COPY(code.addrs[k].ip, bytes + at, size);
    at += size;
    code.count++;
  }
  if (code.count == 0) return EK_NET_CODE_BAD;
  for (u32 k = 0; k < (one_port ? 1u : code.count); k++) {
    if (at + 2u > n) return EK_NET_CODE_BAD;
    code.addrs[k].port = (u16)(bytes[at] << 8 | bytes[at + 1u]);
    at += 2;
  }
  if (one_port) {
    for (u32 k = 1; k < code.count; k++) code.addrs[k].port = code.addrs[0].port;
  }
  if (at + 4u != n) return EK_NET_CODE_BAD;
  code.secret = (u32)bytes[at] << 24 | (u32)bytes[at + 1u] << 16 | (u32)bytes[at + 2u] << 8 | bytes[at + 3u];
  *out = code;
  return EK_NET_CODE_OK;
}
