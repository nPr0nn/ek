// Base64 (ek_base64.h).

static const c8 ek_base64_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

sp_str_t ek_base64_encode(ek_arena_t *arena, sp_mem_slice_t data) {
  u64 len = (data.len + 2u) / 3u * 4u;
  c8 *out = ek_arena_push(arena, len + 1u, 1);
  u64 o = 0, i = 0;
  for (; i + 3u <= data.len; i += 3u) {
    u32 v = (u32)data.data[i] << 16 | (u32)data.data[i + 1] << 8 | data.data[i + 2];
    out[o++] = ek_base64_alphabet[v >> 18];
    out[o++] = ek_base64_alphabet[(v >> 12) & 63u];
    out[o++] = ek_base64_alphabet[(v >> 6) & 63u];
    out[o++] = ek_base64_alphabet[v & 63u];
  }
  if (i < data.len) {
    bool two = i + 1u < data.len;
    u32 v = (u32)data.data[i] << 16 | (two ? (u32)data.data[i + 1] << 8 : 0u);
    out[o++] = ek_base64_alphabet[v >> 18];
    out[o++] = ek_base64_alphabet[(v >> 12) & 63u];
    out[o++] = two ? ek_base64_alphabet[(v >> 6) & 63u] : '=';
    out[o++] = '=';
  }
  out[o] = '\0';
  return (sp_str_t){ .data = out, .len = (u32)o };
}

static s32 ek_base64_value(c8 c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

ek_err_t ek_base64_decode(ek_arena_t *arena, sp_str_t text, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  ek_temp_t undo = ek_temp_begin(arena);
  u8 *bytes = ek_arena_push(arena, (u64)text.len / 4u * 3u + 3u, 1);
  u64 n = 0;
  u32 acc = 0, bits = 0;
  bool padding = false;
  for (u32 i = 0; i < text.len; i++) {
    c8 c = text.data[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
    if (c == '=') {
      padding = true;
      continue;
    }
    s32 v = ek_base64_value(c);
    if (v < 0 || padding) { // a stray character, or data after the padding
      ek_temp_end(undo);
      return EK_ERR_INVALID_DATA;
    }
    acc = acc << 6 | (u32)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes[n++] = (u8)(acc >> bits);
    }
  }
  // 2 or 4 bits left over are the padding's; 6 means a lone character.
  if (bits >= 6) {
    ek_temp_end(undo);
    return EK_ERR_INVALID_DATA;
  }
  *out = (sp_mem_slice_t){ .data = bytes, .len = n };
  return EK_OK;
}
