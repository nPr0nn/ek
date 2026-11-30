#ifndef EK_BASE64_H
#define EK_BASE64_H

#include "base/ek_arena.h"

// Base64 (RFC 4648, standard alphabet, '=' padding): bytes as text, for data
// URLs, text formats, clipboards.

// The text, in arena (NUL-terminated as well, for OS calls).
sp_str_t ek_base64_encode(ek_arena_t *arena, sp_mem_slice_t data);

// The bytes, in arena. Whitespace and line breaks are skipped and padding is
// optional; any other character, or a dangling sixth bit group, is
// EK_ERR_INVALID_DATA.
ek_err_t ek_base64_decode(ek_arena_t *arena, sp_str_t text, sp_mem_slice_t *out);

#endif
