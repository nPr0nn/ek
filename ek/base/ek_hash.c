// Checksums and digests (ek_hash.h): CRC-32 and Adler-32 (RFC 1950), MD5 (RFC 1321),
// SHA-1 and SHA-256 (FIPS 180-4). Portable C; hardware paths (SHA-NI, ARMv8) later.

// Generated: the CRC of each byte value, reflected polynomial 0xEDB88320.
static const u32 ek_crc32_table[256] = {
  0x00000000u, 0x77073096u, 0xEE0E612Cu, 0x990951BAu, 0x076DC419u, 0x706AF48Fu, 0xE963A535u, 0x9E6495A3u,
  0x0EDB8832u, 0x79DCB8A4u, 0xE0D5E91Eu, 0x97D2D988u, 0x09B64C2Bu, 0x7EB17CBDu, 0xE7B82D07u, 0x90BF1D91u,
  0x1DB71064u, 0x6AB020F2u, 0xF3B97148u, 0x84BE41DEu, 0x1ADAD47Du, 0x6DDDE4EBu, 0xF4D4B551u, 0x83D385C7u,
  0x136C9856u, 0x646BA8C0u, 0xFD62F97Au, 0x8A65C9ECu, 0x14015C4Fu, 0x63066CD9u, 0xFA0F3D63u, 0x8D080DF5u,
  0x3B6E20C8u, 0x4C69105Eu, 0xD56041E4u, 0xA2677172u, 0x3C03E4D1u, 0x4B04D447u, 0xD20D85FDu, 0xA50AB56Bu,
  0x35B5A8FAu, 0x42B2986Cu, 0xDBBBC9D6u, 0xACBCF940u, 0x32D86CE3u, 0x45DF5C75u, 0xDCD60DCFu, 0xABD13D59u,
  0x26D930ACu, 0x51DE003Au, 0xC8D75180u, 0xBFD06116u, 0x21B4F4B5u, 0x56B3C423u, 0xCFBA9599u, 0xB8BDA50Fu,
  0x2802B89Eu, 0x5F058808u, 0xC60CD9B2u, 0xB10BE924u, 0x2F6F7C87u, 0x58684C11u, 0xC1611DABu, 0xB6662D3Du,
  0x76DC4190u, 0x01DB7106u, 0x98D220BCu, 0xEFD5102Au, 0x71B18589u, 0x06B6B51Fu, 0x9FBFE4A5u, 0xE8B8D433u,
  0x7807C9A2u, 0x0F00F934u, 0x9609A88Eu, 0xE10E9818u, 0x7F6A0DBBu, 0x086D3D2Du, 0x91646C97u, 0xE6635C01u,
  0x6B6B51F4u, 0x1C6C6162u, 0x856530D8u, 0xF262004Eu, 0x6C0695EDu, 0x1B01A57Bu, 0x8208F4C1u, 0xF50FC457u,
  0x65B0D9C6u, 0x12B7E950u, 0x8BBEB8EAu, 0xFCB9887Cu, 0x62DD1DDFu, 0x15DA2D49u, 0x8CD37CF3u, 0xFBD44C65u,
  0x4DB26158u, 0x3AB551CEu, 0xA3BC0074u, 0xD4BB30E2u, 0x4ADFA541u, 0x3DD895D7u, 0xA4D1C46Du, 0xD3D6F4FBu,
  0x4369E96Au, 0x346ED9FCu, 0xAD678846u, 0xDA60B8D0u, 0x44042D73u, 0x33031DE5u, 0xAA0A4C5Fu, 0xDD0D7CC9u,
  0x5005713Cu, 0x270241AAu, 0xBE0B1010u, 0xC90C2086u, 0x5768B525u, 0x206F85B3u, 0xB966D409u, 0xCE61E49Fu,
  0x5EDEF90Eu, 0x29D9C998u, 0xB0D09822u, 0xC7D7A8B4u, 0x59B33D17u, 0x2EB40D81u, 0xB7BD5C3Bu, 0xC0BA6CADu,
  0xEDB88320u, 0x9ABFB3B6u, 0x03B6E20Cu, 0x74B1D29Au, 0xEAD54739u, 0x9DD277AFu, 0x04DB2615u, 0x73DC1683u,
  0xE3630B12u, 0x94643B84u, 0x0D6D6A3Eu, 0x7A6A5AA8u, 0xE40ECF0Bu, 0x9309FF9Du, 0x0A00AE27u, 0x7D079EB1u,
  0xF00F9344u, 0x8708A3D2u, 0x1E01F268u, 0x6906C2FEu, 0xF762575Du, 0x806567CBu, 0x196C3671u, 0x6E6B06E7u,
  0xFED41B76u, 0x89D32BE0u, 0x10DA7A5Au, 0x67DD4ACCu, 0xF9B9DF6Fu, 0x8EBEEFF9u, 0x17B7BE43u, 0x60B08ED5u,
  0xD6D6A3E8u, 0xA1D1937Eu, 0x38D8C2C4u, 0x4FDFF252u, 0xD1BB67F1u, 0xA6BC5767u, 0x3FB506DDu, 0x48B2364Bu,
  0xD80D2BDAu, 0xAF0A1B4Cu, 0x36034AF6u, 0x41047A60u, 0xDF60EFC3u, 0xA867DF55u, 0x316E8EEFu, 0x4669BE79u,
  0xCB61B38Cu, 0xBC66831Au, 0x256FD2A0u, 0x5268E236u, 0xCC0C7795u, 0xBB0B4703u, 0x220216B9u, 0x5505262Fu,
  0xC5BA3BBEu, 0xB2BD0B28u, 0x2BB45A92u, 0x5CB36A04u, 0xC2D7FFA7u, 0xB5D0CF31u, 0x2CD99E8Bu, 0x5BDEAE1Du,
  0x9B64C2B0u, 0xEC63F226u, 0x756AA39Cu, 0x026D930Au, 0x9C0906A9u, 0xEB0E363Fu, 0x72076785u, 0x05005713u,
  0x95BF4A82u, 0xE2B87A14u, 0x7BB12BAEu, 0x0CB61B38u, 0x92D28E9Bu, 0xE5D5BE0Du, 0x7CDCEFB7u, 0x0BDBDF21u,
  0x86D3D2D4u, 0xF1D4E242u, 0x68DDB3F8u, 0x1FDA836Eu, 0x81BE16CDu, 0xF6B9265Bu, 0x6FB077E1u, 0x18B74777u,
  0x88085AE6u, 0xFF0F6A70u, 0x66063BCAu, 0x11010B5Cu, 0x8F659EFFu, 0xF862AE69u, 0x616BFFD3u, 0x166CCF45u,
  0xA00AE278u, 0xD70DD2EEu, 0x4E048354u, 0x3903B3C2u, 0xA7672661u, 0xD06016F7u, 0x4969474Du, 0x3E6E77DBu,
  0xAED16A4Au, 0xD9D65ADCu, 0x40DF0B66u, 0x37D83BF0u, 0xA9BCAE53u, 0xDEBB9EC5u, 0x47B2CF7Fu, 0x30B5FFE9u,
  0xBDBDF21Cu, 0xCABAC28Au, 0x53B39330u, 0x24B4A3A6u, 0xBAD03605u, 0xCDD70693u, 0x54DE5729u, 0x23D967BFu,
  0xB3667A2Eu, 0xC4614AB8u, 0x5D681B02u, 0x2A6F2B94u, 0xB40BBE37u, 0xC30C8EA1u, 0x5A05DF1Bu, 0x2D02EF8Du,
};

u32 ek_crc32(u32 crc, const void *data, u64 size) {
  const u8 *p = data;
  crc = ~crc;
  for (u64 i = 0; i < size; i++) crc = ek_crc32_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
  return ~crc;
}

u32 ek_adler32(u32 adler, const void *data, u64 size) {
  const u8 *p = data;
  u32 a = adler & 0xFFFFu, b = adler >> 16;
  while (size) {
    // 5552 bytes is the most that can be summed before b overflows 32 bits.
    u64 n = EK_MIN(size, 5552u);
    for (u64 i = 0; i < n; i++) {
      a += p[i];
      b += a;
    }
    a %= 65521u;
    b %= 65521u;
    p += n;
    size -= n;
  }
  return (b << 16) | a;
}

// ---------------------------------------------------------------------------
// Digests. One block buffer for all three; each has its own compression
// function, and MD5 counts length little-endian where SHA counts big-endian.

static const u32 ek_md5_k[64] = {
  0xD76AA478u, 0xE8C7B756u, 0x242070DBu, 0xC1BDCEEEu, 0xF57C0FAFu, 0x4787C62Au, 0xA8304613u, 0xFD469501u,
  0x698098D8u, 0x8B44F7AFu, 0xFFFF5BB1u, 0x895CD7BEu, 0x6B901122u, 0xFD987193u, 0xA679438Eu, 0x49B40821u,
  0xF61E2562u, 0xC040B340u, 0x265E5A51u, 0xE9B6C7AAu, 0xD62F105Du, 0x02441453u, 0xD8A1E681u, 0xE7D3FBC8u,
  0x21E1CDE6u, 0xC33707D6u, 0xF4D50D87u, 0x455A14EDu, 0xA9E3E905u, 0xFCEFA3F8u, 0x676F02D9u, 0x8D2A4C8Au,
  0xFFFA3942u, 0x8771F681u, 0x6D9D6122u, 0xFDE5380Cu, 0xA4BEEA44u, 0x4BDECFA9u, 0xF6BB4B60u, 0xBEBFBC70u,
  0x289B7EC6u, 0xEAA127FAu, 0xD4EF3085u, 0x04881D05u, 0xD9D4D039u, 0xE6DB99E5u, 0x1FA27CF8u, 0xC4AC5665u,
  0xF4292244u, 0x432AFF97u, 0xAB9423A7u, 0xFC93A039u, 0x655B59C3u, 0x8F0CCC92u, 0xFFEFF47Du, 0x85845DD1u,
  0x6FA87E4Fu, 0xFE2CE6E0u, 0xA3014314u, 0x4E0811A1u, 0xF7537E82u, 0xBD3AF235u, 0x2AD7D2BBu, 0xEB86D391u,
};

static const u32 ek_sha256_k[64] = {
  0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u, 0x3956C25Bu, 0x59F111F1u, 0x923F82A4u, 0xAB1C5ED5u,
  0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u, 0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u,
  0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu, 0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
  0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u, 0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u,
  0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u, 0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u,
  0xA2BFE8A1u, 0xA81A664Bu, 0xC24B8B70u, 0xC76C51A3u, 0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
  0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u, 0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
  0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u, 0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u,
};

static const u32 ek_sha256_init[8] = {
  0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au, 0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
};

static u32 ek_rotl32(u32 x, u32 n) {
  return (x << n) | (x >> ((32u - n) & 31u));
}

static u32 ek_rotr32(u32 x, u32 n) {
  return (x >> n) | (x << ((32u - n) & 31u));
}

static u32 ek_load_le32(const u8 *p) {
  return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u32 ek_load_be32(const u8 *p) {
  return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | (u32)p[3];
}

static const u8 ek_md5_shift[64] = {
  7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
};

static void ek_md5_block(u32 *h, const u8 *block) {
  u32 m[16];
  for (u32 i = 0; i < 16; i++) m[i] = ek_load_le32(block + 4 * i);
  u32 a = h[0], b = h[1], c = h[2], d = h[3];
  for (u32 i = 0; i < 64; i++) {
    u32 f, g;
    if (i < 16)      { f = (b & c) | (~b & d); g = i; }
    else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
    else if (i < 48) { f = b ^ c ^ d;          g = (3 * i + 5) & 15; }
    else             { f = c ^ (b | ~d);       g = (7 * i) & 15; }
    u32 t = d;
    d = c;
    c = b;
    b = b + ek_rotl32(a + f + ek_md5_k[i] + m[g], ek_md5_shift[i]);
    a = t;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
}

static void ek_sha1_block(u32 *h, const u8 *block) {
  u32 w[80];
  for (u32 i = 0; i < 16; i++) w[i] = ek_load_be32(block + 4 * i);
  for (u32 i = 16; i < 80; i++) w[i] = ek_rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (u32 i = 0; i < 80; i++) {
    u32 f, k;
    if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999u; }
    else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1u; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
    else             { f = b ^ c ^ d;                   k = 0xCA62C1D6u; }
    u32 t = ek_rotl32(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = ek_rotl32(b, 30);
    b = a;
    a = t;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

static void ek_sha256_block(u32 *h, const u8 *block) {
  u32 w[64];
  for (u32 i = 0; i < 16; i++) w[i] = ek_load_be32(block + 4 * i);
  for (u32 i = 16; i < 64; i++) {
    u32 s0 = ek_rotr32(w[i - 15], 7) ^ ek_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    u32 s1 = ek_rotr32(w[i - 2], 17) ^ ek_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (u32 i = 0; i < 64; i++) {
    u32 s1 = ek_rotr32(e, 6) ^ ek_rotr32(e, 11) ^ ek_rotr32(e, 25);
    u32 ch = (e & f) ^ (~e & g);
    u32 t1 = hh + s1 + ch + ek_sha256_k[i] + w[i];
    u32 s0 = ek_rotr32(a, 2) ^ ek_rotr32(a, 13) ^ ek_rotr32(a, 22);
    u32 maj = (a & b) ^ (a & c) ^ (b & c);
    u32 t2 = s0 + maj;
    hh = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
  h[5] += f;
  h[6] += g;
  h[7] += hh;
}

typedef void ek_digest_block_fn(u32 *h, const u8 *block);

static void ek_digest_update(ek_digest_ctx_t *ctx, ek_digest_block_fn *block, const void *data, u64 size) {
  const u8 *p = data;
  ctx->len += size;
  if (ctx->used) {
    u64 n = EK_MIN(size, (u64)(64u - ctx->used));
    EK_MEM_COPY(ctx->block + ctx->used, p, n);
    ctx->used += (u32)n;
    p += n;
    size -= n;
    if (ctx->used < 64) return;
    block(ctx->h, ctx->block);
    ctx->used = 0;
  }
  for (; size >= 64; p += 64, size -= 64) block(ctx->h, p);
  EK_MEM_COPY(ctx->block, p, size);
  ctx->used = (u32)size;
}

// The padding: 0x80, zeros, then the length in bits in the last 8 bytes.
static void ek_digest_finish(ek_digest_ctx_t *ctx, ek_digest_block_fn *block, bool big_endian) {
  u64 bits = ctx->len * 8u;
  ctx->block[ctx->used++] = 0x80;
  if (ctx->used > 56) {
    EK_MEM_ZERO(ctx->block + ctx->used, 64u - ctx->used);
    block(ctx->h, ctx->block);
    ctx->used = 0;
  }
  EK_MEM_ZERO(ctx->block + ctx->used, 56u - ctx->used);
  for (u32 i = 0; i < 8; i++) ctx->block[56 + i] = (u8)(bits >> (big_endian ? 56 - 8 * i : 8 * i));
  block(ctx->h, ctx->block);
}

static void ek_digest_out(const u32 *h, u32 words, bool big_endian, u8 *out) {
  for (u32 i = 0; i < words; i++) {
    for (u32 b = 0; b < 4; b++) out[4 * i + b] = (u8)(h[i] >> (big_endian ? 24 - 8 * b : 8 * b));
  }
}

void ek_md5_begin(ek_digest_ctx_t *ctx) {
  *ctx = (ek_digest_ctx_t){ .h = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u } };
}

void ek_md5_update(ek_digest_ctx_t *ctx, const void *data, u64 size) {
  ek_digest_update(ctx, ek_md5_block, data, size);
}

ek_md5_t ek_md5_end(ek_digest_ctx_t *ctx) {
  ek_digest_finish(ctx, ek_md5_block, false);
  ek_md5_t d;
  ek_digest_out(ctx->h, 4, false, d.bytes);
  return d;
}

void ek_sha1_begin(ek_digest_ctx_t *ctx) {
  *ctx = (ek_digest_ctx_t){ .h = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u } };
}

void ek_sha1_update(ek_digest_ctx_t *ctx, const void *data, u64 size) {
  ek_digest_update(ctx, ek_sha1_block, data, size);
}

ek_sha1_t ek_sha1_end(ek_digest_ctx_t *ctx) {
  ek_digest_finish(ctx, ek_sha1_block, true);
  ek_sha1_t d;
  ek_digest_out(ctx->h, 5, true, d.bytes);
  return d;
}

void ek_sha256_begin(ek_digest_ctx_t *ctx) {
  *ctx = (ek_digest_ctx_t){0};
  EK_MEM_COPY(ctx->h, ek_sha256_init, sizeof(ek_sha256_init));
}

void ek_sha256_update(ek_digest_ctx_t *ctx, const void *data, u64 size) {
  ek_digest_update(ctx, ek_sha256_block, data, size);
}

ek_sha256_t ek_sha256_end(ek_digest_ctx_t *ctx) {
  ek_digest_finish(ctx, ek_sha256_block, true);
  ek_sha256_t d;
  ek_digest_out(ctx->h, 8, true, d.bytes);
  return d;
}

ek_md5_t ek_md5(const void *data, u64 size) {
  ek_digest_ctx_t ctx;
  ek_md5_begin(&ctx);
  ek_md5_update(&ctx, data, size);
  return ek_md5_end(&ctx);
}

ek_sha1_t ek_sha1(const void *data, u64 size) {
  ek_digest_ctx_t ctx;
  ek_sha1_begin(&ctx);
  ek_sha1_update(&ctx, data, size);
  return ek_sha1_end(&ctx);
}

ek_sha256_t ek_sha256(const void *data, u64 size) {
  ek_digest_ctx_t ctx;
  ek_sha256_begin(&ctx);
  ek_sha256_update(&ctx, data, size);
  return ek_sha256_end(&ctx);
}

static const c8 ek_hex_digits[] = "0123456789abcdef";

sp_str_t ek_hex(ek_arena_t *arena, const void *bytes, u64 size) {
  const u8 *p = bytes;
  c8 *out = ek_arena_push(arena, size * 2u + 1u, 1);
  for (u64 i = 0; i < size; i++) {
    out[2 * i] = ek_hex_digits[p[i] >> 4];
    out[2 * i + 1] = ek_hex_digits[p[i] & 15u];
  }
  return (sp_str_t){ .data = out, .len = (u32)(size * 2u) };
}
