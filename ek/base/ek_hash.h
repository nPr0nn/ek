#ifndef EK_HASH_H
#define EK_HASH_H

#include "base/ek_arena.h"

// Checksums and digests. For hash tables, use sp_hash.
//
// CRC-32 and Adler-32 catch accidental damage (file formats: zlib, gzip, PNG).
// MD5 and SHA-1 are for interop only (file checksums people publish, the
// WebSocket handshake, git object ids): both are broken against attackers.
// SHA-256 is the one to use for content hashes (cook caches, pack integrity).
// None of them is for passwords.

// CRC-32 (ISO 3309, as zlib, PNG and gzip use it). Pass the previous result
// as crc to continue over several pieces; start with 0.
u32 ek_crc32(u32 crc, const void *data, u64 size);

// Adler-32 (zlib). Start with 1.
u32 ek_adler32(u32 adler, const void *data, u64 size);

// Digests, in the byte order their specs print them.
typedef struct { u8 bytes[16]; } ek_md5_t;
typedef struct { u8 bytes[20]; } ek_sha1_t;
typedef struct { u8 bytes[32]; } ek_sha256_t;

// Streaming: begin, update with each piece, end. The one-shot forms below
// hash a single buffer.
typedef struct {
  u32 h[8];
  u64 len; // bytes so far
  u8 block[64];
  u32 used;
} ek_digest_ctx_t;

void        ek_md5_begin(ek_digest_ctx_t *ctx);
void        ek_md5_update(ek_digest_ctx_t *ctx, const void *data, u64 size);
ek_md5_t    ek_md5_end(ek_digest_ctx_t *ctx);
void        ek_sha1_begin(ek_digest_ctx_t *ctx);
void        ek_sha1_update(ek_digest_ctx_t *ctx, const void *data, u64 size);
ek_sha1_t   ek_sha1_end(ek_digest_ctx_t *ctx);
void        ek_sha256_begin(ek_digest_ctx_t *ctx);
void        ek_sha256_update(ek_digest_ctx_t *ctx, const void *data, u64 size);
ek_sha256_t ek_sha256_end(ek_digest_ctx_t *ctx);

ek_md5_t    ek_md5(const void *data, u64 size);
ek_sha1_t   ek_sha1(const void *data, u64 size);
ek_sha256_t ek_sha256(const void *data, u64 size);

// Lowercase hex, in arena: ek_hex(arena, d.bytes, sizeof(d.bytes)).
sp_str_t ek_hex(ek_arena_t *arena, const void *bytes, u64 size);

#endif
