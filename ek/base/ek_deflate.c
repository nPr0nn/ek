// DEFLATE, zlib and gzip (ek_deflate.h).

#define EK_DEFL_WINDOW 32768u
#define EK_DEFL_MIN_MATCH 3u
#define EK_DEFL_MAX_MATCH 258u
#define EK_DEFL_HASH_BITS 15u
#define EK_DEFL_BLOCK_SYMBOLS 16384u // symbols per block before its codes are rebuilt
#define EK_HUFF_FAST_BITS 10u
#define EK_HUFF_MAX_BITS 15u

static const u16 ek_defl_len_base[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                          31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const u8 ek_defl_len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const u16 ek_defl_dist_base[30] = { 1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                           193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const u8 ek_defl_dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
// The order code-length code lengths are sent in.
static const u8 ek_defl_cl_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

static u32 ek_defl_reverse(u32 code, u32 n) {
  u32 r = 0;
  for (u32 i = 0; i < n; i++) r |= ((code >> i) & 1u) << (n - 1u - i);
  return r;
}

// The fixed codes' lengths (RFC 1951 3.2.6).
static void ek_defl_fixed_lengths(u8 lit[288], u8 dist[32]) {
  for (u32 s = 0; s < 288; s++) lit[s] = s < 144 ? 8 : s < 256 ? 9 : s < 280 ? 7 : 8;
  for (u32 s = 0; s < 32; s++) dist[s] = 5;
}

// ---------------------------------------------------------------------------
// Inflate

typedef struct {
  u16 fast[1u << EK_HUFF_FAST_BITS]; // (symbol << 4) | length for codes this short; 0: look further
  u16 count[EK_HUFF_MAX_BITS + 1];   // codes of each length
  u16 symbols[288];                  // in canonical order
} ek_huff_t;

// False for an over-subscribed code (more codes than lengths allow).
// Incomplete codes are allowed, as zlib allows them: a code that is never
// sent can't do harm, and one that is sent is caught when decoding.
static bool ek_huff_build(ek_huff_t *h, const u8 *lengths, u32 n) {
  EK_MEM_ZERO(h, sizeof(*h));
  for (u32 i = 0; i < n; i++) h->count[lengths[i]]++;
  h->count[0] = 0;
  s32 left = 1;
  for (u32 len = 1; len <= EK_HUFF_MAX_BITS; len++) {
    left = (left << 1) - h->count[len];
    if (left < 0) return false;
  }
  u16 offs[EK_HUFF_MAX_BITS + 2];
  offs[1] = 0;
  for (u32 len = 1; len <= EK_HUFF_MAX_BITS; len++) offs[len + 1] = (u16)(offs[len] + h->count[len]);
  for (u32 i = 0; i < n; i++) {
    if (lengths[i]) h->symbols[offs[lengths[i]]++] = (u16)i;
  }
  u32 next[EK_HUFF_MAX_BITS + 1];
  u32 code = 0;
  for (u32 len = 1; len <= EK_HUFF_MAX_BITS; len++) {
    code = (code + h->count[len - 1]) << 1;
    next[len] = code;
  }
  for (u32 sym = 0; sym < n; sym++) {
    u32 len = lengths[sym];
    if (!len) continue;
    u32 c = next[len]++;
    if (len > EK_HUFF_FAST_BITS) continue;
    // Codes go least significant bit first: every table index that starts
    // with the reversed code decodes to this symbol.
    for (u32 f = ek_defl_reverse(c, len); f < (1u << EK_HUFF_FAST_BITS); f += 1u << len) {
      h->fast[f] = (u16)(sym << 4 | len);
    }
  }
  return true;
}

// Reading bits least significant first. Past the end of the input the
// buffer fills with zeros, counted in pad: consuming into them means the
// stream was cut short.
typedef struct {
  const u8 *in;
  u64 len, pos;
  u64 bits;
  u32 n;   // valid bits in bits
  u32 pad; // of those, zero bytes added past the end
} ek_bits_t;

static void ek_bits_refill(ek_bits_t *b) {
  while (b->n <= 56) {
    if (b->pos < b->len) {
      b->bits |= (u64)b->in[b->pos++] << b->n;
    } else {
      b->pad++;
    }
    b->n += 8;
  }
}

static bool ek_bits_overrun(const ek_bits_t *b) {
  return b->n < b->pad * 8u;
}

static u32 ek_bits_get(ek_bits_t *b, u32 count) {
  if (b->n < count) ek_bits_refill(b);
  u32 v = (u32)(b->bits & ((1ull << count) - 1u));
  b->bits >>= count;
  b->n -= count;
  return v;
}

// Back to a byte boundary, with the buffered whole bytes handed back to the
// input (stored blocks and trailers are read as bytes).
static void ek_bits_align(ek_bits_t *b) {
  ek_bits_get(b, b->n & 7u);
  u32 bytes = b->n / 8u;
  b->pos -= bytes > b->pad ? bytes - b->pad : 0u;
  b->bits = 0;
  b->n = 0;
  b->pad = 0;
}

static s32 ek_huff_decode(ek_bits_t *b, const ek_huff_t *h) {
  if (b->n < EK_HUFF_MAX_BITS) ek_bits_refill(b);
  u16 e = h->fast[b->bits & ((1u << EK_HUFF_FAST_BITS) - 1u)];
  if (e) {
    b->bits >>= e & 15u;
    b->n -= e & 15u;
    return e >> 4;
  }
  // Longer codes, one bit at a time in canonical order (as zlib's puff does).
  s32 code = 0, first = 0, index = 0;
  for (u32 len = 1; len <= EK_HUFF_MAX_BITS; len++) {
    code |= (s32)((b->bits >> (len - 1u)) & 1u);
    s32 count = h->count[len];
    if (code - first < count) {
      b->bits >>= len;
      b->n -= len;
      return h->symbols[index + code - first];
    }
    index += count;
    first = (first + count) << 1;
    code <<= 1;
  }
  return -1; // a code no symbol has
}

typedef struct {
  u8 *out; // NULL: only count
  u64 cap;
  u64 len;
} ek_inflate_out_t;

static bool ek_inflate_block(ek_bits_t *b, ek_inflate_out_t *o, const ek_huff_t *lit, const ek_huff_t *dist) {
  for (;;) {
    s32 sym = ek_huff_decode(b, lit);
    if (sym < 0 || ek_bits_overrun(b)) return false;
    if (sym < 256) {
      if (o->len >= o->cap) return false;
      if (o->out) o->out[o->len] = (u8)sym;
      o->len++;
      continue;
    }
    if (sym == 256) return true;
    u32 li = (u32)sym - 257u;
    if (li >= 29) return false;
    u32 length = ek_defl_len_base[li] + ek_bits_get(b, ek_defl_len_extra[li]);
    s32 dsym = ek_huff_decode(b, dist);
    if (dsym < 0 || dsym >= 30) return false;
    u32 d = ek_defl_dist_base[dsym] + ek_bits_get(b, ek_defl_dist_extra[dsym]);
    if (ek_bits_overrun(b) || d > o->len || length > o->cap - o->len) return false;
    if (o->out) {
      u8 *dst = o->out + o->len;
      const u8 *src = dst - d;
      if (d >= length) {
        EK_MEM_COPY(dst, src, length);
      } else {
        for (u32 i = 0; i < length; i++) dst[i] = src[i]; // overlapping: a run
      }
    }
    o->len += length;
  }
}

// One raw DEFLATE stream, from b's position; leaves b just after it, byte-aligned.
static bool ek_inflate_raw(ek_bits_t *b, ek_inflate_out_t *o) {
  ek_huff_t lit, dist;
  bool final = false;
  while (!final) {
    final = ek_bits_get(b, 1);
    u32 type = ek_bits_get(b, 2);
    if (ek_bits_overrun(b)) return false;
    if (type == 0) { // stored
      ek_bits_align(b);
      if (b->pos + 4u > b->len) return false;
      u32 len = (u32)b->in[b->pos] | (u32)b->in[b->pos + 1] << 8;
      u32 nlen = (u32)b->in[b->pos + 2] | (u32)b->in[b->pos + 3] << 8;
      b->pos += 4;
      if (len != (~nlen & 0xFFFFu) || len > b->len - b->pos || len > o->cap - o->len) return false;
      if (o->out) EK_MEM_COPY(o->out + o->len, b->in + b->pos, len);
      o->len += len;
      b->pos += len;
    } else if (type == 1) { // fixed codes
      u8 lit_len[288], dist_len[32];
      ek_defl_fixed_lengths(lit_len, dist_len);
      ek_huff_build(&lit, lit_len, 288);
      ek_huff_build(&dist, dist_len, 32);
      if (!ek_inflate_block(b, o, &lit, &dist)) return false;
    } else if (type == 2) { // the block's own codes
      u32 hlit = ek_bits_get(b, 5) + 257u, hdist = ek_bits_get(b, 5) + 1u, hclen = ek_bits_get(b, 4) + 4u;
      if (hlit > 286 || hdist > 30) return false;
      u8 cl_len[19] = {0};
      for (u32 i = 0; i < hclen; i++) cl_len[ek_defl_cl_order[i]] = (u8)ek_bits_get(b, 3);
      ek_huff_t cl;
      if (!ek_huff_build(&cl, cl_len, 19)) return false;
      u8 lens[286 + 30];
      u32 total = hlit + hdist;
      for (u32 i = 0; i < total;) {
        s32 sym = ek_huff_decode(b, &cl);
        if (sym < 0 || ek_bits_overrun(b)) return false;
        if (sym < 16) {
          lens[i++] = (u8)sym;
          continue;
        }
        u8 value = 0;
        u32 repeat;
        if (sym == 16) {
          if (!i) return false; // nothing to repeat
          value = lens[i - 1];
          repeat = 3u + ek_bits_get(b, 2);
        } else if (sym == 17) {
          repeat = 3u + ek_bits_get(b, 3);
        } else {
          repeat = 11u + ek_bits_get(b, 7);
        }
        if (repeat > total - i) return false;
        for (u32 r = 0; r < repeat; r++) lens[i++] = value;
      }
      if (!lens[256]) return false; // no end-of-block code
      if (!ek_huff_build(&lit, lens, hlit) || !ek_huff_build(&dist, lens + hlit, hdist)) return false;
      if (!ek_inflate_block(b, o, &lit, &dist)) return false;
    } else {
      return false;
    }
  }
  ek_bits_align(b);
  return true;
}

static u32 ek_defl_le32(const u8 *p) {
  return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

// A whole stream in format. With o->out NULL only counts (checksums need the
// bytes, so the writing pass checks them).
static bool ek_inflate_stream(sp_mem_slice_t data, ek_deflate_format_t format, ek_inflate_out_t *o) {
  const u8 *in = data.data;
  u64 start = 0;
  if (format == EK_DEFLATE_ZLIB) {
    if (data.len < 6) return false;
    u32 cmf = in[0], flg = in[1];
    // deflate, a window of at most 32 KB, a valid check, no preset dictionary
    if ((cmf & 15u) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31u || (flg & 0x20u)) return false;
    start = 2;
  } else if (format == EK_DEFLATE_GZIP) {
    if (data.len < 18 || in[0] != 0x1F || in[1] != 0x8B || in[2] != 8) return false;
    u32 flags = in[3];
    start = 10;
    if (flags & 4u) { // FEXTRA
      if (start + 2u > data.len) return false;
      start += 2u + ((u32)in[start] | (u32)in[start + 1] << 8);
    }
    for (u32 field = 8; field <= 16; field <<= 1) { // FNAME, FCOMMENT: NUL-terminated
      if (!(flags & field)) continue;
      while (start < data.len && in[start]) start++;
      start++;
    }
    if (flags & 2u) start += 2; // FHCRC
    if (start >= data.len) return false;
  }
  ek_bits_t b = { .in = in, .len = data.len, .pos = start };
  if (!ek_inflate_raw(&b, o)) return false;
  if (format == EK_DEFLATE_ZLIB) {
    if (b.pos + 4u > data.len) return false;
    u32 want = (u32)in[b.pos] << 24 | (u32)in[b.pos + 1] << 16 | (u32)in[b.pos + 2] << 8 | in[b.pos + 3];
    if (o->out && ek_adler32(1, o->out, o->len) != want) return false;
  } else if (format == EK_DEFLATE_GZIP) {
    if (b.pos + 8u > data.len) return false;
    if (ek_defl_le32(in + b.pos + 4) != (u32)o->len) return false;
    if (o->out && ek_crc32(0, o->out, o->len) != ek_defl_le32(in + b.pos)) return false;
  }
  return true;
}

ek_err_t ek_inflate_into(u8 *dst, u64 cap, sp_mem_slice_t data, ek_deflate_format_t format, u64 *written) {
  ek_inflate_out_t o = { .out = dst, .cap = cap };
  bool ok = dst && ek_inflate_stream(data, format, &o);
  *written = ok ? o.len : 0;
  return ok ? EK_OK : EK_ERR_INVALID_DATA;
}

ek_err_t ek_inflate(ek_arena_t *arena, sp_mem_slice_t data, ek_deflate_format_t format, u64 max_size, sp_mem_slice_t *out) {
  *out = (sp_mem_slice_t){0};
  if (!max_size) max_size = EK_INFLATE_DEFAULT_MAX;
  // Count first, even for gzip (whose stored size a corrupt file could
  // inflate): the buffer is exactly the output, never more than max_size.
  ek_inflate_out_t count = { .cap = max_size };
  if (!ek_inflate_stream(data, format, &count)) return EK_ERR_INVALID_DATA;
  u64 size = count.len;
  ek_temp_t undo = ek_temp_begin(arena);
  u8 *dst = ek_arena_push(arena, EK_MAX(size, 1u), 16);
  u64 written = 0;
  if (ek_inflate_into(dst, size, data, format, &written) != EK_OK || written != size) {
    ek_temp_end(undo);
    return EK_ERR_INVALID_DATA;
  }
  *out = (sp_mem_slice_t){ .data = dst, .len = size };
  return EK_OK;
}

// ---------------------------------------------------------------------------
// Deflate

// zlib's search settings: how many chain links to follow, the match length
// below which lazy matching is tried (0: greedy), the length that is "good
// enough", and for greedy levels the longest match whose positions all go
// into the hash chains (longer ones only add their start: much faster on
// long runs, little lost).
typedef struct {
  u16 chain, lazy, nice, insert;
} ek_defl_level_t;

static const ek_defl_level_t ek_defl_levels[10] = {
  { 0, 0, 0, 0 },          { 4, 0, 8, 4 },          { 8, 0, 16, 5 },     { 32, 0, 32, 6 },
  { 16, 16, 16, 258 },     { 32, 32, 32, 258 },     { 128, 64, 128, 258 }, { 256, 128, 128, 258 },
  { 1024, 258, 258, 258 }, { 4096, 258, 258, 258 },
};

typedef struct {
  u8 *out;
  u64 len, cap;
  u64 bits;
  u32 n;
} ek_bitw_t;

static void ek_bitw_put(ek_bitw_t *w, u32 value, u32 count) {
  w->bits |= (u64)value << w->n;
  w->n += count;
  while (w->n >= 8) {
    EK_ASSERT(w->len < w->cap);
    w->out[w->len++] = (u8)w->bits;
    w->bits >>= 8;
    w->n -= 8;
  }
}

static void ek_bitw_align(ek_bitw_t *w) {
  if (w->n & 7u) ek_bitw_put(w, 0, 8u - (w->n & 7u));
}

static u32 ek_defl_len_code(u32 len) { // 3..258 -> 0..28
  if (len == 258) return 28;
  u32 l = len - 3u;
  if (l < 8) return l;
  u32 bits = 0;
  while (l >> (bits + 1u)) bits++;
  return 4u * (bits - 1u) + ((l >> (bits - 2u)) & 3u);
}

static u32 ek_defl_dist_code(u32 d) { // 1..32768 -> 0..29
  if (d <= 4) return d - 1u;
  u32 v = d - 1u, bits = 0;
  while (v >> (bits + 1u)) bits++;
  return 2u * bits + ((v >> (bits - 1u)) & 1u);
}

// Code lengths for freq (n symbols) of at most limit bits: Huffman's
// lengths, then miniz's adjustment for the ones past the limit (moves the
// overflow up the tree until Kraft's sum is exactly one), shortest codes to
// the most frequent symbols.
static void ek_defl_lengths(const u32 *freq, u32 n, u32 limit, u8 *lengths) {
  u16 sym[288];
  u32 node_freq[576];
  u16 parent[576];
  u8 depth[576];
  u32 m = 0;
  EK_MEM_ZERO(lengths, n);
  for (u32 s = 0; s < n; s++) {
    if (freq[s]) sym[m++] = (u16)s;
  }
  if (!m) return;
  if (m == 1) {
    lengths[sym[0]] = 1;
    return;
  }
  // By frequency, then symbol (insertion sort: at most 288).
  for (u32 i = 1; i < m; i++) {
    u16 s = sym[i];
    u32 j = i;
    while (j && (freq[sym[j - 1]] > freq[s] || (freq[sym[j - 1]] == freq[s] && sym[j - 1] > s))) {
      sym[j] = sym[j - 1];
      j--;
    }
    sym[j] = s;
  }
  // Two queues: leaves in order, and internal nodes, which come out in order too.
  for (u32 i = 0; i < m; i++) node_freq[i] = freq[sym[i]];
  u32 leaf = 0, inner = m;
  for (u32 k = m; k < 2u * m - 1u; k++) {
    u32 pick[2];
    for (u32 t = 0; t < 2; t++) {
      if (leaf < m && (inner >= k || node_freq[leaf] <= node_freq[inner])) pick[t] = leaf++;
      else pick[t] = inner++;
    }
    node_freq[k] = node_freq[pick[0]] + node_freq[pick[1]];
    parent[pick[0]] = parent[pick[1]] = (u16)k;
  }
  u32 root = 2u * m - 2u;
  depth[root] = 0;
  for (u32 x = root; x-- > 0;) depth[x] = (u8)(depth[parent[x]] + 1u);

  u32 count[EK_HUFF_MAX_BITS + 2] = {0};
  bool over = false;
  for (u32 i = 0; i < m; i++) {
    u32 d = depth[i];
    over |= d > limit;
    count[EK_MIN(d, limit)]++;
  }
  if (over) {
    u32 total = 0;
    for (u32 l = 1; l <= limit; l++) total += count[l] << (limit - l);
    while (total != 1u << limit) {
      count[limit]--;
      for (u32 l = limit - 1u; l > 0; l--) {
        if (count[l]) {
          count[l]--;
          count[l + 1u] += 2;
          break;
        }
      }
      total--;
    }
  }
  // The rarest symbols (first in sym) take the longest codes.
  u32 at = 0;
  for (u32 l = limit; l >= 1; l--) {
    for (u32 c = 0; c < count[l]; c++) lengths[sym[at++]] = (u8)l;
  }
}

// Canonical codes for lengths, bit-reversed for writing.
static void ek_defl_codes(const u8 *lengths, u32 n, u16 *codes) {
  u32 count[EK_HUFF_MAX_BITS + 1] = {0};
  for (u32 i = 0; i < n; i++) count[lengths[i]]++;
  count[0] = 0;
  u32 next[EK_HUFF_MAX_BITS + 1], code = 0;
  for (u32 len = 1; len <= EK_HUFF_MAX_BITS; len++) {
    code = (code + count[len - 1]) << 1;
    next[len] = code;
  }
  for (u32 s = 0; s < n; s++) codes[s] = lengths[s] ? (u16)ek_defl_reverse(next[lengths[s]]++, lengths[s]) : 0;
}

// zlib's rule: at least two codes in a tree, so every decoder takes it.
static void ek_defl_two_codes(u32 *freq, u32 n) {
  u32 used = 0;
  for (u32 s = 0; s < n && used < 2; s++) used += freq[s] != 0;
  for (u32 s = 0; s < n && used < 2; s++) {
    if (!freq[s]) {
      freq[s] = 1;
      used++;
    }
  }
}

typedef struct {
  const u8 *data;
  u64 n;
  const ek_defl_level_t *level;
  u32 *head; // per hash: position + 1 of the latest, 0: none
  u32 *prev; // per position in the window: the previous with the same hash
  u16 *sym_len;  // per symbol: a literal byte (dist 0), or a match length
  u16 *sym_dist;
  u32 nsym;
} ek_defl_t;

static u32 ek_defl_hash(const u8 *p) {
  u32 v = (u32)p[0] << 16 | (u32)p[1] << 8 | (u32)p[2];
  return (v * 2654435761u) >> (32u - EK_DEFL_HASH_BITS);
}

static void ek_defl_insert(ek_defl_t *d, u64 pos) {
  if (pos + EK_DEFL_MIN_MATCH > d->n) return;
  u32 h = ek_defl_hash(d->data + pos);
  d->prev[pos & (EK_DEFL_WINDOW - 1u)] = d->head[h];
  d->head[h] = (u32)(pos + 1u);
}

// The longest match at pos longer than beat, within chain links; 0 if none.
static u32 ek_defl_find(ek_defl_t *d, u64 pos, u32 beat, u32 chain, u32 *dist) {
  if (pos + EK_DEFL_MIN_MATCH > d->n) return 0;
  u32 max = (u32)EK_MIN((u64)EK_DEFL_MAX_MATCH, d->n - pos);
  if (beat >= max) return 0;
  const u8 *data = d->data;
  u64 limit = pos > EK_DEFL_WINDOW ? pos - EK_DEFL_WINDOW : 0;
  u32 best = beat, nice = EK_MIN((u32)d->level->nice, max);
  u32 cand = d->head[ek_defl_hash(data + pos)];
  while (cand && chain--) {
    u64 c = cand - 1u;
    if (c < limit) break;
    if (data[c + best] == data[pos + best] && data[c] == data[pos]) {
      u32 len = 0;
      while (len < max && data[c + len] == data[pos + len]) len++;
      if (len > best) {
        best = len;
        *dist = (u32)(pos - c);
        if (len >= nice) break;
      }
    }
    u32 next = d->prev[c & (EK_DEFL_WINDOW - 1u)];
    if (!next || next - 1u >= c) break; // that slot now holds a newer position
    cand = next;
  }
  return best > beat ? best : 0;
}

// Writes the block of symbols covering data[start, end): stored, fixed or
// dynamic, whichever is fewest bits.
static void ek_defl_block(ek_defl_t *d, ek_bitw_t *w, u64 start, u64 end, bool final, bool stored_only) {
  u32 lit_freq[286] = {0}, dist_freq[30] = {0};
  u64 extra_bits = 0;
  for (u32 i = 0; i < d->nsym; i++) {
    if (!d->sym_dist[i]) {
      lit_freq[d->sym_len[i]]++;
      continue;
    }
    u32 lc = ek_defl_len_code(d->sym_len[i]), dc = ek_defl_dist_code(d->sym_dist[i]);
    lit_freq[257 + lc]++;
    dist_freq[dc]++;
    extra_bits += ek_defl_len_extra[lc] + ek_defl_dist_extra[dc];
  }
  lit_freq[256] = 1;

  // The block's own codes and their cost.
  u32 dyn_lit_freq[286], dyn_dist_freq[30];
  EK_MEM_COPY(dyn_lit_freq, lit_freq, sizeof(lit_freq));
  EK_MEM_COPY(dyn_dist_freq, dist_freq, sizeof(dist_freq));
  ek_defl_two_codes(dyn_lit_freq, 286);
  ek_defl_two_codes(dyn_dist_freq, 30);
  u8 lit_len[286], dist_len[30];
  ek_defl_lengths(dyn_lit_freq, 286, 15, lit_len);
  ek_defl_lengths(dyn_dist_freq, 30, 15, dist_len);
  u32 hlit = 286, hdist = 30;
  while (hlit > 257 && !lit_len[hlit - 1]) hlit--;
  while (hdist > 1 && !dist_len[hdist - 1]) hdist--;
  // The lengths as code-length symbols: runs of zeros (17, 18) and repeats (16).
  u8 all[286 + 30];
  EK_MEM_COPY(all, lit_len, hlit);
  EK_MEM_COPY(all + hlit, dist_len, hdist);
  u32 total = hlit + hdist;
  u8 cl_sym[286 + 30], cl_extra[286 + 30];
  u32 ncl = 0;
  u32 cl_freq[19] = {0};
  for (u32 i = 0; i < total;) {
    u8 v = all[i];
    u32 run = 1;
    while (i + run < total && all[i + run] == v) run++;
    i += run;
    if (!v) {
      while (run >= 11) {
        u32 r = EK_MIN(run, 138u);
        cl_sym[ncl] = 18, cl_extra[ncl++] = (u8)(r - 11u), run -= r;
      }
      if (run >= 3) cl_sym[ncl] = 17, cl_extra[ncl++] = (u8)(run - 3u), run = 0;
    } else {
      cl_sym[ncl] = v, cl_extra[ncl++] = 0, run--;
      while (run >= 3) {
        u32 r = EK_MIN(run, 6u);
        cl_sym[ncl] = 16, cl_extra[ncl++] = (u8)(r - 3u), run -= r;
      }
    }
    while (run--) cl_sym[ncl] = v, cl_extra[ncl++] = 0;
  }
  for (u32 i = 0; i < ncl; i++) cl_freq[cl_sym[i]]++;
  ek_defl_two_codes(cl_freq, 19);
  u8 cl_len[19];
  ek_defl_lengths(cl_freq, 19, 7, cl_len);
  u32 hclen = 19;
  while (hclen > 4 && !cl_len[ek_defl_cl_order[hclen - 1]]) hclen--;

  u64 dyn_bits = 3u + 14u + 3u * hclen;
  for (u32 i = 0; i < ncl; i++) dyn_bits += cl_len[cl_sym[i]] + (cl_sym[i] == 16 ? 2u : cl_sym[i] == 17 ? 3u : cl_sym[i] == 18 ? 7u : 0u);
  u8 fix_lit[288], fix_dist[32];
  ek_defl_fixed_lengths(fix_lit, fix_dist);
  u64 fix_bits = 3u + extra_bits;
  dyn_bits += extra_bits;
  for (u32 s = 0; s < 286; s++) {
    dyn_bits += (u64)lit_freq[s] * lit_len[s];
    fix_bits += (u64)lit_freq[s] * fix_lit[s];
  }
  for (u32 s = 0; s < 30; s++) {
    dyn_bits += (u64)dist_freq[s] * dist_len[s];
    fix_bits += (u64)dist_freq[s] * 5u;
  }
  u64 bytes = end - start;
  u64 stored_bits = (bytes / 65535u + 1u) * (3u + 7u + 32u) + bytes * 8u;

  if (stored_only || (stored_bits <= dyn_bits && stored_bits <= fix_bits)) {
    // Stored blocks hold at most 65535 bytes each.
    u64 at = start;
    do {
      u64 chunk = EK_MIN(end - at, (u64)65535u);
      bool last = final && at + chunk == end;
      ek_bitw_put(w, last, 1);
      ek_bitw_put(w, 0, 2);
      ek_bitw_align(w);
      ek_bitw_put(w, (u32)chunk, 16);
      ek_bitw_put(w, (u32)~chunk & 0xFFFFu, 16);
      EK_ASSERT(w->len + chunk <= w->cap);
      EK_MEM_COPY(w->out + w->len, d->data + at, chunk);
      w->len += chunk;
      at += chunk;
    } while (at < end);
    return;
  }

  bool dynamic = dyn_bits < fix_bits;
  const u8 *use_lit = dynamic ? lit_len : fix_lit, *use_dist = dynamic ? dist_len : fix_dist;
  u16 lit_code[288], dist_code[32];
  ek_defl_codes(use_lit, dynamic ? 286u : 288u, lit_code);
  ek_defl_codes(use_dist, dynamic ? 30u : 32u, dist_code);
  ek_bitw_put(w, final, 1);
  ek_bitw_put(w, dynamic ? 2u : 1u, 2);
  if (dynamic) {
    ek_bitw_put(w, hlit - 257u, 5);
    ek_bitw_put(w, hdist - 1u, 5);
    ek_bitw_put(w, hclen - 4u, 4);
    for (u32 i = 0; i < hclen; i++) ek_bitw_put(w, cl_len[ek_defl_cl_order[i]], 3);
    u16 cl_code[19];
    ek_defl_codes(cl_len, 19, cl_code);
    for (u32 i = 0; i < ncl; i++) {
      u32 s = cl_sym[i];
      ek_bitw_put(w, cl_code[s], cl_len[s]);
      if (s == 16) ek_bitw_put(w, cl_extra[i], 2);
      else if (s == 17) ek_bitw_put(w, cl_extra[i], 3);
      else if (s == 18) ek_bitw_put(w, cl_extra[i], 7);
    }
  }
  for (u32 i = 0; i < d->nsym; i++) {
    u32 len = d->sym_len[i], dist = d->sym_dist[i];
    if (!dist) {
      ek_bitw_put(w, lit_code[len], use_lit[len]);
      continue;
    }
    u32 lc = ek_defl_len_code(len), dc = ek_defl_dist_code(dist);
    ek_bitw_put(w, lit_code[257 + lc], use_lit[257 + lc]);
    ek_bitw_put(w, len - ek_defl_len_base[lc], ek_defl_len_extra[lc]);
    ek_bitw_put(w, dist_code[dc], use_dist[dc]);
    ek_bitw_put(w, dist - ek_defl_dist_base[dc], ek_defl_dist_extra[dc]);
  }
  ek_bitw_put(w, lit_code[256], use_lit[256]);
}

static void ek_defl_literal(ek_defl_t *d, u8 byte) {
  d->sym_len[d->nsym] = byte;
  d->sym_dist[d->nsym++] = 0;
}

static void ek_defl_raw(ek_defl_t *d, ek_bitw_t *w, u32 level) {
  u64 block_start = 0, pos = 0;
  if (level == 0) { // stored only
    d->nsym = 0;
    ek_defl_block(d, w, 0, d->n, true, true);
    return;
  }
  u32 chain = d->level->chain, lazy = d->level->lazy;
  u32 pend_len = 0, pend_dist = 0; // a match found for pos by the last lazy look-ahead
  while (pos < d->n) {
    u32 dist = 0, len;
    if (pend_len) {
      len = pend_len;
      dist = pend_dist;
      pend_len = 0;
    } else {
      len = ek_defl_find(d, pos, EK_DEFL_MIN_MATCH - 1u, chain, &dist);
    }
    ek_defl_insert(d, pos);
    if (len && len < lazy && pos + 1u < d->n) {
      // Lazy matching: a longer match one byte on is worth a literal now.
      u32 dist2 = 0;
      u32 len2 = ek_defl_find(d, pos + 1u, len, len >= 32 ? chain / 4u : chain, &dist2);
      if (len2) {
        ek_defl_literal(d, d->data[pos]);
        pos++;
        pend_len = len2;
        pend_dist = dist2;
        len = 0;
      }
    }
    if (len) {
      d->sym_len[d->nsym] = (u16)len;
      d->sym_dist[d->nsym++] = (u16)dist;
      if (len <= d->level->insert) {
        for (u64 k = pos + 1u; k < pos + len; k++) ek_defl_insert(d, k);
      }
      pos += len;
    } else if (!pend_len) {
      ek_defl_literal(d, d->data[pos]);
      pos++;
    }
    if (d->nsym >= EK_DEFL_BLOCK_SYMBOLS - 2u && !pend_len) {
      ek_defl_block(d, w, block_start, pos, false, false);
      block_start = pos;
      d->nsym = 0;
    }
  }
  ek_defl_block(d, w, block_start, pos, true, false);
}

// gzip's header: deflate, no name, no time, XFL (filled in), unknown OS.
static const u8 ek_gzip_header[10] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 255 };

sp_mem_slice_t ek_deflate(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t data, ek_deflate_format_t format,
                          u32 level) {
  EK_ASSERT(arena != scratch);
  level = EK_MIN(level, 9u);
  ek_temp_t temp = ek_temp_begin(scratch);
  ek_defl_t d = {
    .data = data.data,
    .n = data.len,
    .level = &ek_defl_levels[level],
    .head = EK_PUSH_ARRAY(scratch, u32, 1u << EK_DEFL_HASH_BITS),
    .prev = EK_PUSH_ARRAY(scratch, u32, EK_DEFL_WINDOW),
    .sym_len = EK_PUSH_ARRAY(scratch, u16, EK_DEFL_BLOCK_SYMBOLS),
    .sym_dist = EK_PUSH_ARRAY(scratch, u16, EK_DEFL_BLOCK_SYMBOLS),
  };
  // Worst case: every byte stored, 5 bytes per stored block (at level >= 1,
  // blocks flush every EK_DEFL_BLOCK_SYMBOLS - 2 literals), plus wrappers.
  u64 block_bytes = level ? (EK_DEFL_BLOCK_SYMBOLS - 2u) : 65535u;
  ek_bitw_t w = { .cap = data.len + (data.len / block_bytes + 2u) * 5u + 32u };
  w.out = ek_arena_push(scratch, w.cap, 16);

  if (format == EK_DEFLATE_ZLIB) {
    u32 flevel = level <= 1 ? 0u : level <= 5 ? 1u : level == 6 ? 2u : 3u;
    u32 cmf = 0x78, flg = flevel << 6;
    flg |= 31u - ((cmf << 8) | flg) % 31u;
    ek_bitw_put(&w, cmf, 8);
    ek_bitw_put(&w, flg, 8);
  } else if (format == EK_DEFLATE_GZIP) {
    for (u32 i = 0; i < 10; i++) ek_bitw_put(&w, i == 8 ? (level >= 9 ? 2u : level == 1 ? 4u : 0u) : ek_gzip_header[i], 8);
  }
  ek_defl_raw(&d, &w, level);
  ek_bitw_align(&w);
  if (format == EK_DEFLATE_ZLIB) {
    u32 adler = ek_adler32(1, data.data, data.len);
    for (u32 i = 0; i < 4; i++) ek_bitw_put(&w, (adler >> (24 - 8 * i)) & 0xFFu, 8);
  } else if (format == EK_DEFLATE_GZIP) {
    u32 crc = ek_crc32(0, data.data, data.len);
    for (u32 i = 0; i < 4; i++) ek_bitw_put(&w, (crc >> (8 * i)) & 0xFFu, 8);
    for (u32 i = 0; i < 4; i++) ek_bitw_put(&w, (u32)(data.len >> (8 * i)) & 0xFFu, 8);
  }
  u8 *out = ek_arena_push(arena, EK_MAX(w.len, 1u), 16);
  EK_MEM_COPY(out, w.out, w.len);
  ek_temp_end(temp);
  return (sp_mem_slice_t){ .data = out, .len = w.len };
}
