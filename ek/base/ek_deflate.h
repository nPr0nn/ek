#ifndef EK_DEFLATE_H
#define EK_DEFLATE_H

#include "base/ek_arena.h"

// DEFLATE (RFC 1951), our own, with the zlib (RFC 1950) and gzip (RFC 1952)
// wrappers: raylib's CompressData/DecompressData, and what PNG, zip, gzip and
// HTTP speak. Not the format for ek's own packs (those want a faster codec).
//
// Compression: LZ77 over a 32 KB window with hash chains (zlib's search
// settings per level, lazy matching from level 4), then each block written
// stored, with fixed codes or with its own Huffman codes, whichever is
// smallest. Decompression: table-driven Huffman decoding, every input
// checked (a corrupt stream is an error, never a read or write out of
// bounds), and zlib's Adler-32 and gzip's CRC-32 and length verified.

typedef enum {
  EK_DEFLATE_RAW,  // bare DEFLATE blocks
  EK_DEFLATE_ZLIB, // 2-byte header, Adler-32 trailer
  EK_DEFLATE_GZIP, // 10-byte header, CRC-32 and size trailer (a .gz file)
} ek_deflate_format_t;

#define EK_DEFLATE_DEFAULT_LEVEL 6u
#define EK_INFLATE_DEFAULT_MAX EK_GB(1)

// level 0 stores, 1 is fastest, 9 smallest. The result lands in arena;
// scratch holds about 400 KB of match finder state and the output's worst
// case (the input plus 5 bytes per 64 KB) during the call.
sp_mem_slice_t ek_deflate(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t data, ek_deflate_format_t format,
                          u32 level);

// Decompresses into arena: exactly the output's size (the stream is decoded
// twice: once to count, once to write). More than max_size
// bytes (0: EK_INFLATE_DEFAULT_MAX) is EK_ERR_INVALID_DATA: a compressed bomb
// can't eat the arena. Corrupt data, a bad checksum or a truncated stream
// are EK_ERR_INVALID_DATA too.
ek_err_t ek_inflate(ek_arena_t *arena, sp_mem_slice_t data, ek_deflate_format_t format, u64 max_size, sp_mem_slice_t *out);

// Decompresses into a buffer the caller sized (formats that store the size,
// or a known asset): one pass. More output than cap is EK_ERR_INVALID_DATA.
ek_err_t ek_inflate_into(u8 *dst, u64 cap, sp_mem_slice_t data, ek_deflate_format_t format, u64 *written);

#endif
