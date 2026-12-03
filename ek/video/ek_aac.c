// MPEG-4 AAC-LC audio encoder (ek_video.h): our own deterministic ISO/IEC
// 14496-3 encoder (ONLY_LONG_SEQUENCE, sine window, 2048-point MDCT via
// 512-point radix-2 FFT, perceptual per-band scalefactors, all 11 spectral
// Huffman codebooks + ESCAPE, M/S stereo, bit reservoir). Pure C11, arena-only,
// no external dependencies, bit-identical on every platform. Unity fragment.

#include "video/ek_aac_tables.h"

#define EK_AAC_N       2048u // MDCT window length
#define EK_AAC_M       1024u // spectral lines (= EK_AAC_FRAME_SAMPLES)
#define EK_AAC_Q        512u // FFT length (N / 4)
#define EK_AAC_MAX_SFB   49u // 48 kHz / 44.1 kHz long-window scale factor bands
#define EK_AAC_MAX_QUANT 8191
#define EK_AAC_OUT_CAP  2048u // > 6144 * 2 / 8 bytes (ISO max stereo AAC frame)

// ISO/IEC 14496-3 Table 4.111: swb_offset_long_window for 48 kHz and 44.1 kHz (49 bands).
static const u16 ek_aac_swb_48k[EK_AAC_MAX_SFB + 1u] = {
    0,   4,   8,  12,  16,  20,  24,  28,  32,  36,  40,  48,  56,  64,  72,  80,  88,
   96, 108, 120, 132, 144, 160, 176, 196, 216, 240, 264, 292, 320, 352, 384, 416, 448,
  480, 512, 544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 1024,
};

static const u32 ek_aac_rates[12] = {
  96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000,
};

typedef struct {
  f32 re, im;
} ek_aac_cpx_t;

typedef struct {
  u8 max_sfb;
  u8 global_gain;
  u8 cb[EK_AAC_MAX_SFB];
  u8 sf[EK_AAC_MAX_SFB];
  s16 q[EK_AAC_M];
} ek_aac_chan_t;

struct ek_aac {
  u32 sample_rate;
  u32 sr_index;
  u32 channels;
  u32 bitrate;
  u32 target_bits;
  u32 max_bits;
  s32 reservoir;     // extra bits saved from quieter frames
  s32 max_reservoir;
  // Precomputed tables
  f32 win[EK_AAC_N];
  f32 tw_cos[EK_AAC_Q]; // pre- and post-twiddle for length-1024 DCT-IV
  f32 tw_sin[EK_AAC_Q];
  f32 fft_cos[EK_AAC_Q / 2u]; // 512-point radix-2 FFT twiddles
  f32 fft_sin[EK_AAC_Q / 2u];
  u16 bitrev[EK_AAC_Q];
  f32 inv_qscale[256]; // 2^(-0.25 * (sf - 100)) for quantization before ^(3/4)
  // Overlap-add history (previous 1024 PCM samples per channel, s16 range as f32)
  f32 prev[2][EK_AAC_M];
  // Scratch buffers inside the encoder struct (single-threaded per encoder)
  f32 mdct_in[EK_AAC_N];
  f32 mdct_d[EK_AAC_M];
  ek_aac_cpx_t fft_buf[EK_AAC_Q];
  f32 spec[2][EK_AAC_M];
  f32 spec_ms[2][EK_AAC_M];
  s16 q_try[2][EK_AAC_M];
  u8 sf_min[2][EK_AAC_MAX_SFB];
  s32 sf_base[2][EK_AAC_MAX_SFB];
  ek_aac_chan_t ch[2];
  u8 out[EK_AAC_OUT_CAP];
};

// Fast portable log2(x) for positive f32 (no libm/JS import on wasm).
static f32 ek_aac_log2f(f32 x) {
  if (x <= 0.0f) return -126.0f;
  u32 bits = 0;
  EK_MEM_COPY(&bits, &x, 4);
  s32 e = (s32)((bits >> 23) & 0xFFu) - 127;
  u32 mbits = (bits & 0x007FFFFFu) | 0x3F800000u;
  f32 m = 0.0f;
  EK_MEM_COPY(&m, &mbits, 4);
  // Minimax approximation of log2(m) on [1, 2) via y = (m - 1) / (m + 1).
  f32 y = (m - 1.0f) / (m + 1.0f);
  f32 y2 = y * y;
  f32 ln_m = 2.0f * y * (1.0f + y2 * (0.33333334f + y2 * (0.20000000f + y2 * 0.14285715f)));
  return (f32)e + ln_m * 1.44269504f;
}

static u32 ek_aac_find_rate(u32 rate) {
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_aac_rates); i++) {
    if (ek_aac_rates[i] == rate) return i;
  }
  return UINT32_MAX;
}

ek_aac_t *ek_aac_create(ek_arena_t *arena, const ek_aac_desc_t *desc) {
  if (!arena || !desc) return NULL;
  u32 sr = desc->sample_rate ? desc->sample_rate : 48000u;
  u32 ch = desc->channels ? desc->channels : 2u;
  // ISO Table 4.111 swb_48k is exact for 48000 and 44100 Hz.
  if ((sr != 48000u && sr != 44100u) || (ch != 1u && ch != 2u)) return NULL;
  u32 sr_idx = ek_aac_find_rate(sr);
  if (sr_idx == UINT32_MAX) return NULL;

  ek_aac_t *a = EK_PUSH(arena, ek_aac_t);
  a->sample_rate = sr;
  a->sr_index = sr_idx;
  a->channels = ch;
  u32 br = desc->bitrate ? desc->bitrate : (ch == 2u ? 192000u : 96000u);
  br = EK_CLAMP(br, ch * 32000u, ch * 256000u);
  a->bitrate = br;
  a->target_bits = (u32)((u64)br * EK_AAC_M / sr);
  a->max_bits = 6144u * ch - 64u;
  a->max_reservoir = (s32)EK_MIN(a->target_bits * 2u, a->max_bits - a->target_bits);

  // Sine analysis window: exact Princen-Bradley perfect reconstruction.
  for (u32 n = 0; n < EK_AAC_N; n++) {
    a->win[n] = ek_sinf((EK_PI / (f32)EK_AAC_N) * ((f32)n + 0.5f));
  }
  // Pre/post twiddles for length-1024 DCT-IV -> 512-point complex FFT.
  for (u32 k = 0; k < EK_AAC_Q; k++) {
    f32 ang = (EK_PI / (f32)EK_AAC_M) * ((f32)k + 0.125f);
    a->tw_cos[k] = ek_cosf(ang);
    a->tw_sin[k] = ek_sinf(ang);
  }
  // 512-point radix-2 FFT twiddles and bit-reversal indices.
  for (u32 k = 0; k < EK_AAC_Q / 2u; k++) {
    f32 ang = (2.0f * EK_PI / (f32)EK_AAC_Q) * (f32)k;
    a->fft_cos[k] = ek_cosf(ang);
    a->fft_sin[k] = -ek_sinf(ang);
  }
  for (u32 i = 0; i < EK_AAC_Q; i++) {
    u32 r = 0, x = i;
    for (u32 b = 0; b < 9u; b++) {
      r = (r << 1) | (x & 1u);
      x >>= 1;
    }
    a->bitrev[i] = (u16)r;
  }
  for (u32 sf = 0; sf < 256u; sf++) {
    a->inv_qscale[sf] = ek_exp2f(-0.25f * ((f32)sf - 100.0f));
  }
  return a;
}

u32 ek_aac_config(const ek_aac_t *aac, u8 out[8]) {
  if (!aac || !out) return 0;
  // audioObjectType=2 (5b) | samplingFrequencyIndex (4b) | channelConfig (4b) | 000 (3b)
  u16 asc = (u16)((2u << 11) | ((aac->sr_index & 0xFu) << 7) | ((aac->channels & 0xFu) << 3));
  out[0] = (u8)(asc >> 8);
  out[1] = (u8)(asc & 0xFFu);
  return 2;
}

// ---------------------------------------------------------------------------
// Fast 2048-point Forward MDCT via 512-point radix-2 Cooley-Tukey FFT.
// Matches ISO/IEC 14496-3's (2/N) inverse MDCT with unit overall gain:
//   X[k] = 2 * sum_{n=0}^{2047} (x[n] * w[n]) * cos(2*pi/2048 * (n + 512.5) * (k + 0.5))
// Note: Wait - check overall gain factor empirically in tests!

static void ek_aac_fft512(const ek_aac_t *a, ek_aac_cpx_t *z) {
  for (u32 i = 0; i < EK_AAC_Q; i++) {
    u32 j = a->bitrev[i];
    if (i < j) {
      ek_aac_cpx_t t = z[i];
      z[i] = z[j];
      z[j] = t;
    }
  }
  for (u32 len = 2u; len <= EK_AAC_Q; len <<= 1) {
    u32 half = len >> 1;
    u32 step = EK_AAC_Q / len;
    for (u32 i = 0; i < EK_AAC_Q; i += len) {
      for (u32 k = 0; k < half; k++) {
        f32 wr = a->fft_cos[k * step], wi = a->fft_sin[k * step];
        ek_aac_cpx_t u = z[i + k], v = z[i + k + half];
        f32 tr = v.re * wr - v.im * wi;
        f32 ti = v.re * wi + v.im * wr;
        z[i + k] = (ek_aac_cpx_t){ u.re + tr, u.im + ti };
        z[i + k + half] = (ek_aac_cpx_t){ u.re - tr, u.im - ti };
      }
    }
  }
}

static void ek_aac_mdct(ek_aac_t *a, const f32 *x, f32 *out) {
  f32 *y = a->mdct_in;
  for (u32 n = 0; n < EK_AAC_N; n++) y[n] = x[n] * a->win[n];
  // Shift by N/4 with sign flip on wrap, then fold in half to a 1024-point DCT-IV.
  // v[m] = (m < 512) ? -y[m + 1536] : y[m - 512];  d[m] = v[m] - v[2047 - m]
  f32 *d = a->mdct_d;
  for (u32 m = 0; m < 512u; m++) {
    d[m] = -y[m + 1536u] - y[1535u - m];
  }
  for (u32 m = 512u; m < 1024u; m++) {
    d[m] = y[m - 512u] - y[1535u - m];
  }
  // Pre-twiddle into 512-point complex sequence.
  ek_aac_cpx_t *z = a->fft_buf;
  for (u32 r = 0; r < EK_AAC_Q; r++) {
    f32 dr = d[2u * r], di = d[EK_AAC_M - 1u - 2u * r];
    f32 cr = a->tw_cos[r], sr = a->tw_sin[r];
    // (dr + i*di) * (cr - i*sr)
    z[r] = (ek_aac_cpx_t){ dr * cr + di * sr, di * cr - dr * sr };
  }
  ek_aac_fft512(a, z);
  // Post-twiddle and scale by 2.0f for unit gain against ISO's (2/N) IMDCT.
  for (u32 p = 0; p < EK_AAC_Q; p++) {
    f32 cr = a->tw_cos[p], sr = a->tw_sin[p];
    f32 yr = z[p].re * cr + z[p].im * sr;
    f32 yi = z[p].im * cr - z[p].re * sr;
    out[2u * p] = 2.0f * yr;
    out[EK_AAC_M - 1u - 2u * p] = -2.0f * yi;
  }
}

// ---------------------------------------------------------------------------
// Bitstream writer

typedef struct {
  u8 *buf;
  u32 cap;
  u32 bytes;
  u32 acc;
  u32 bits;
} ek_aac_bw_t;

static void ek_aac_bw_put(ek_aac_bw_t *w, u32 val, u32 n) {
  if (!n) return;
  w->acc = (w->acc << n) | (val & ((1u << n) - 1u));
  w->bits += n;
  while (w->bits >= 8u) {
    w->bits -= 8u;
    if (w->bytes < w->cap) w->buf[w->bytes] = (u8)(w->acc >> w->bits);
    w->bytes++;
  }
}

static void ek_aac_bw_align(ek_aac_bw_t *w) {
  if (w->bits) ek_aac_bw_put(w, 0, 8u - w->bits);
}

// ---------------------------------------------------------------------------
// Huffman codebook lookup, cost estimation and emission

static inline u32 ek_aac_esc_bits(u32 v) {
  // v >= 16: (k - 4) ones + 1 zero + k bits = 2*k - 3 bits where 2^k <= v < 2^(k+1).
  u32 k = 4u;
  while ((1u << (k + 1u)) <= v) k++;
  return 2u * k - 3u;
}

static void ek_aac_put_esc(ek_aac_bw_t *w, u32 v) {
  u32 k = 4u;
  while ((1u << (k + 1u)) <= v) k++;
  u32 ones = k - 4u;
  ek_aac_bw_put(w, (1u << ones) - 1u, ones);
  ek_aac_bw_put(w, 0u, 1u);
  ek_aac_bw_put(w, v - (1u << k), k);
}

static u32 ek_aac_band_bits(const s16 *q, u32 start, u32 end, u32 cb) {
  if (cb == 0u) return 0u;
  u32 bits = 0u;
  const u8 *lens = ek_aac_hcb_bits[cb];
  if (cb <= 2u) { // signed 4-tuple [-1, 1]
    for (u32 i = start; i < end; i += 4u) {
      u32 idx = (u32)(q[i] + 1) * 27u + (u32)(q[i + 1u] + 1) * 9u + (u32)(q[i + 2u] + 1) * 3u + (u32)(q[i + 3u] + 1);
      bits += lens[idx];
    }
  } else if (cb <= 4u) { // unsigned 4-tuple [0, 2]
    for (u32 i = start; i < end; i += 4u) {
      u32 a = (u32)(q[i] < 0 ? -q[i] : q[i]), b = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
      u32 c = (u32)(q[i + 2u] < 0 ? -q[i + 2u] : q[i + 2u]), d = (u32)(q[i + 3u] < 0 ? -q[i + 3u] : q[i + 3u]);
      bits += (u32)lens[a * 27u + b * 9u + c * 3u + d] + (a != 0u ? 1u : 0u) + (b != 0u ? 1u : 0u) + (c != 0u ? 1u : 0u) + (d != 0u ? 1u : 0u);
    }
  } else if (cb <= 6u) { // signed 2-tuple [-4, 4]
    for (u32 i = start; i < end; i += 2u) {
      u32 idx = (u32)(q[i] + 4) * 9u + (u32)(q[i + 1u] + 4);
      bits += lens[idx];
    }
  } else if (cb <= 10u) { // unsigned 2-tuple: lav 7 (cb 7,8) or 12 (cb 9,10)
    u32 base = cb <= 8u ? 8u : 13u;
    for (u32 i = start; i < end; i += 2u) {
      u32 a = (u32)(q[i] < 0 ? -q[i] : q[i]), b = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
      bits += (u32)lens[a * base + b] + (a != 0u ? 1u : 0u) + (b != 0u ? 1u : 0u);
    }
  } else { // cb == 11: unsigned 2-tuple [0, 16] + ESCAPE
    for (u32 i = start; i < end; i += 2u) {
      u32 a = (u32)(q[i] < 0 ? -q[i] : q[i]), b = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
      u32 ca = EK_MIN(a, 16u), cb_ = EK_MIN(b, 16u);
      bits += (u32)lens[ca * 17u + cb_] + (a != 0u ? 1u : 0u) + (b != 0u ? 1u : 0u);
      if (a >= 16u) bits += ek_aac_esc_bits(a);
      if (b >= 16u) bits += ek_aac_esc_bits(b);
    }
  }
  return bits;
}

static void ek_aac_put_band(ek_aac_bw_t *w, const s16 *q, u32 start, u32 end, u32 cb) {
  if (cb == 0u) return;
  const u8 *lens = ek_aac_hcb_bits[cb];
  const u16 *codes = ek_aac_hcb_codes[cb];
  if (cb <= 2u) {
    for (u32 i = start; i < end; i += 4u) {
      u32 idx = (u32)(q[i] + 1) * 27u + (u32)(q[i + 1u] + 1) * 9u + (u32)(q[i + 2u] + 1) * 3u + (u32)(q[i + 3u] + 1);
      ek_aac_bw_put(w, codes[idx], lens[idx]);
    }
  } else if (cb <= 4u) {
    for (u32 i = start; i < end; i += 4u) {
      u32 a = (u32)(q[i] < 0 ? -q[i] : q[i]), b = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
      u32 c = (u32)(q[i + 2u] < 0 ? -q[i + 2u] : q[i + 2u]), d = (u32)(q[i + 3u] < 0 ? -q[i + 3u] : q[i + 3u]);
      u32 idx = a * 27u + b * 9u + c * 3u + d;
      ek_aac_bw_put(w, codes[idx], lens[idx]);
      if (a) ek_aac_bw_put(w, q[i] < 0 ? 1u : 0u, 1u);
      if (b) ek_aac_bw_put(w, q[i + 1u] < 0 ? 1u : 0u, 1u);
      if (c) ek_aac_bw_put(w, q[i + 2u] < 0 ? 1u : 0u, 1u);
      if (d) ek_aac_bw_put(w, q[i + 3u] < 0 ? 1u : 0u, 1u);
    }
  } else if (cb <= 6u) {
    for (u32 i = start; i < end; i += 2u) {
      u32 idx = (u32)(q[i] + 4) * 9u + (u32)(q[i + 1u] + 4);
      ek_aac_bw_put(w, codes[idx], lens[idx]);
    }
  } else if (cb <= 10u) {
    u32 base = cb <= 8u ? 8u : 13u;
    for (u32 i = start; i < end; i += 2u) {
      u32 a = (u32)(q[i] < 0 ? -q[i] : q[i]), b = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
      u32 idx = a * base + b;
      ek_aac_bw_put(w, codes[idx], lens[idx]);
      if (a) ek_aac_bw_put(w, q[i] < 0 ? 1u : 0u, 1u);
      if (b) ek_aac_bw_put(w, q[i + 1u] < 0 ? 1u : 0u, 1u);
    }
  } else {
    for (u32 i = start; i < end; i += 2u) {
      u32 a = (u32)(q[i] < 0 ? -q[i] : q[i]), b = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
      u32 ca = EK_MIN(a, 16u), cb_ = EK_MIN(b, 16u);
      u32 idx = ca * 17u + cb_;
      ek_aac_bw_put(w, codes[idx], lens[idx]);
      if (a) ek_aac_bw_put(w, q[i] < 0 ? 1u : 0u, 1u);
      if (b) ek_aac_bw_put(w, q[i + 1u] < 0 ? 1u : 0u, 1u);
      if (a >= 16u) ek_aac_put_esc(w, a);
      if (b >= 16u) ek_aac_put_esc(w, b);
    }
  }
}

static u8 ek_aac_best_cb(const s16 *q, u32 start, u32 end, u32 *out_bits) {
  u32 max_q = 0u;
  for (u32 i = start; i < end; i++) {
    u32 v = (u32)(q[i] < 0 ? -q[i] : q[i]);
    if (v > max_q) max_q = v;
  }
  if (max_q == 0u) {
    *out_bits = 0u;
    return 0u;
  }
  const u8 lavs[12] = { 0, 1, 1, 2, 2, 4, 4, 7, 7, 12, 12, 255 };
  u8 best_cb = 11u;
  u32 best_bits = UINT32_MAX;
  for (u32 cb = 1u; cb <= 11u; cb++) {
    if (cb < 11u && max_q > lavs[cb]) continue;
    u32 b = ek_aac_band_bits(q, start, end, cb);
    if (b < best_bits) {
      best_bits = b;
      best_cb = (u8)cb;
    }
  }
  *out_bits = best_bits;
  return best_cb;
}

// ---------------------------------------------------------------------------
// Per-channel quantization, scalefactor shaping and bit counting

// Quantize all bands of channel c with global scalefactor offset g_off,
// pick optimal codebooks, enforce adjacent scalefactor delta limits, and
// return exact bit count for this individual_channel_stream.
static u32 ek_aac_quantize_chan(ek_aac_t *a, u32 ci, const f32 *spec, s32 g_off, bool common_window, ek_aac_chan_t *out) {
  u32 max_sfb = 0u;
  u8 sf[EK_AAC_MAX_SFB];
  u8 cb[EK_AAC_MAX_SFB];
  s16 *q = a->q_try[ci];

  // 1. Compute candidate scalefactors and quantize each band.
  for (u32 b = 0; b < EK_AAC_MAX_SFB; b++) {
    s32 s = a->sf_base[ci][b] + g_off;
    s = EK_CLAMP(s, (s32)a->sf_min[ci][b], 255);
    sf[b] = (u8)s;
    f32 scale = a->inv_qscale[s];
    u32 start = ek_aac_swb_48k[b], end = ek_aac_swb_48k[b + 1u];
    bool any = false;
    for (u32 i = start; i < end; i++) {
      f32 v = spec[i];
      f32 av = ek_absf(v) * scale;
      // av^(3/4) = sqrt(av * sqrt(av))
      f32 qf = av > 0.0f ? ek_sqrtf(av * ek_sqrtf(av)) + 0.4054f : 0.0f;
      s32 qi = qf >= (f32)EK_AAC_MAX_QUANT ? EK_AAC_MAX_QUANT : (s32)qf;
      if (qi) any = true;
      q[i] = (s16)(v < 0.0f ? -qi : qi);
    }
    if (any) max_sfb = b + 1u;
  }

  // 2. Clamp scalefactor deltas between consecutive active bands to [-60, +60].
  // Always raise upward so sf never drops below sf_min (keeps |q| <= 8191); iterate
  // in case a raised band quantizes to zero and exposes a wider gap to its neighbour.
  for (u32 b = 0; b < max_sfb; b++) {
    u32 band_b = 0;
    cb[b] = ek_aac_best_cb(q, ek_aac_swb_48k[b], ek_aac_swb_48k[b + 1u], &band_b);
  }
  for (u32 pass = 0; pass < 8u; pass++) {
    bool changed = false;
    s32 prev_b = -1;
    for (u32 b = 0; b < max_sfb; b++) {
      if (cb[b] == 0u) continue;
      if (prev_b >= 0 && (s32)sf[b] - (s32)sf[prev_b] < -60) {
        sf[b] = (u8)(sf[prev_b] - 60);
        u32 start = ek_aac_swb_48k[b], end = ek_aac_swb_48k[b + 1u];
        f32 scale = a->inv_qscale[sf[b]];
        for (u32 i = start; i < end; i++) {
          f32 av = ek_absf(spec[i]) * scale;
          s32 qi = av > 0.0f ? (s32)(ek_sqrtf(av * ek_sqrtf(av)) + 0.4054f) : 0;
          if (qi > EK_AAC_MAX_QUANT) qi = EK_AAC_MAX_QUANT;
          q[i] = (s16)(spec[i] < 0.0f ? -qi : qi);
        }
        u32 band_b = 0;
        cb[b] = ek_aac_best_cb(q, start, end, &band_b);
        changed = true;
      }
      if (cb[b] != 0u) prev_b = (s32)b;
    }
    s32 next_b = -1;
    for (s32 b = (s32)max_sfb - 1; b >= 0; b--) {
      if (cb[b] == 0u) continue;
      if (next_b >= 0 && (s32)sf[next_b] - (s32)sf[b] > 60) {
        sf[b] = (u8)(sf[next_b] - 60);
        u32 start = ek_aac_swb_48k[b], end = ek_aac_swb_48k[b + 1];
        f32 scale = a->inv_qscale[sf[b]];
        for (u32 i = start; i < end; i++) {
          f32 av = ek_absf(spec[i]) * scale;
          s32 qi = av > 0.0f ? (s32)(ek_sqrtf(av * ek_sqrtf(av)) + 0.4054f) : 0;
          if (qi > EK_AAC_MAX_QUANT) qi = EK_AAC_MAX_QUANT;
          q[i] = (s16)(spec[i] < 0.0f ? -qi : qi);
        }
        u32 band_b = 0;
        cb[b] = ek_aac_best_cb(q, start, end, &band_b);
        changed = true;
      }
      if (cb[b] != 0u) next_b = b;
    }
    if (!changed) break;
  }

  // Trim trailing zero bands.
  while (max_sfb > 0u && cb[max_sfb - 1u] == 0u) max_sfb--;

  // 3. Count exact ICS bits: global_gain(8) + optional ics_info(11) + section_data +
  //    scale_factor_data + pulse/tns/gain(3) + spectral_data.
  u32 bits = 8u + (common_window ? 0u : 11u) + 3u;
  // Section data (runs of identical cb).
  u32 s = 0u;
  while (s < max_sfb) {
    u32 run = 1u;
    while (s + run < max_sfb && cb[s + run] == cb[s]) run++;
    bits += 4u + (run / 31u + 1u) * 5u;
    s += run;
  }
  // Scalefactor data + spectral data.
  u8 global_gain = 100u;
  bool have_gain = false;
  s32 prev_sf = 100;
  for (u32 b = 0; b < max_sfb; b++) {
    if (cb[b] == 0u) continue;
    if (!have_gain) {
      global_gain = sf[b];
      prev_sf = (s32)global_gain;
      have_gain = true;
    }
    s32 delta = (s32)sf[b] - prev_sf;
    bits += ek_aac_sf_bits[delta + 60];
    prev_sf = (s32)sf[b];
    bits += ek_aac_band_bits(q, ek_aac_swb_48k[b], ek_aac_swb_48k[b + 1u], cb[b]);
  }

  if (out) {
    out->max_sfb = (u8)max_sfb;
    out->global_gain = global_gain;
    EK_MEM_COPY(out->cb, cb, sizeof(cb));
    EK_MEM_COPY(out->sf, sf, sizeof(sf));
    EK_MEM_COPY(out->q, q, sizeof(out->q));
  }
  return bits;
}

static void ek_aac_put_ics_info(ek_aac_bw_t *w, u32 max_sfb) {
  ek_aac_bw_put(w, 0u, 1u);      // ics_reserved_bit
  ek_aac_bw_put(w, 0u, 2u);      // window_sequence = ONLY_LONG_SEQUENCE
  ek_aac_bw_put(w, 0u, 1u);      // window_shape = sine
  ek_aac_bw_put(w, max_sfb, 6u); // max_sfb
  ek_aac_bw_put(w, 0u, 1u);      // predictor_data_present = 0
}

static void ek_aac_emit_ics(ek_aac_bw_t *w, const ek_aac_chan_t *c, bool common_window, u32 max_sfb) {
  ek_aac_bw_put(w, c->global_gain, 8u);
  if (!common_window) ek_aac_put_ics_info(w, max_sfb);
  // section_data
  u32 s = 0u;
  while (s < max_sfb) {
    u32 cb = s < c->max_sfb ? c->cb[s] : 0u;
    u32 run = 1u;
    while (s + run < max_sfb && (s + run < c->max_sfb ? c->cb[s + run] : 0u) == cb) run++;
    ek_aac_bw_put(w, cb, 4u);
    u32 rem = run;
    while (rem >= 31u) {
      ek_aac_bw_put(w, 31u, 5u);
      rem -= 31u;
    }
    ek_aac_bw_put(w, rem, 5u);
    s += run;
  }
  // scale_factor_data
  s32 prev_sf = (s32)c->global_gain;
  for (u32 b = 0; b < max_sfb; b++) {
    u32 cb = b < c->max_sfb ? c->cb[b] : 0u;
    if (cb == 0u) continue;
    s32 delta = (s32)c->sf[b] - prev_sf;
    ek_aac_bw_put(w, ek_aac_sf_codes[delta + 60], ek_aac_sf_bits[delta + 60]);
    prev_sf = (s32)c->sf[b];
  }
  // pulse_data_present, tns_data_present, gain_control_data_present
  ek_aac_bw_put(w, 0u, 3u);
  // spectral_data
  for (u32 b = 0; b < max_sfb; b++) {
    u32 cb = b < c->max_sfb ? c->cb[b] : 0u;
    if (cb != 0u) ek_aac_put_band(w, c->q, ek_aac_swb_48k[b], ek_aac_swb_48k[b + 1u], cb);
  }
}

static void ek_aac_analyze_bands(ek_aac_t *a, u32 ci, const f32 *spec) {
  // Uniform quantization noise floor across audible bands (0..16 kHz) with a
  // gentle high-frequency rolloff above ~16 kHz (bands 40..48). Keeping the
  // base flat ensures inaudible/sidelobe bands quantize cleanly to zero instead
  // of burning bits, while rate control shifts every band together to hit the
  // target bitrate.
  for (u32 b = 0; b < EK_AAC_MAX_SFB; b++) {
    u32 start = ek_aac_swb_48k[b], end = ek_aac_swb_48k[b + 1u];
    f32 peak = 0.0f;
    for (u32 i = start; i < end; i++) {
      f32 av = ek_absf(spec[i]);
      if (av > peak) peak = av;
    }
    // Minimum legal sf so |q| <= 8191: peak * 2^(-0.25 * (sf - 100)) <= 8191^(4/3) (~164762).
    s32 smin = 0;
    if (peak > 1.0f) {
      f32 need = 100.0f + (ek_aac_log2f(peak) - 17.32f) / 0.25f;
      smin = (s32)ek_ceilf(need);
      smin = EK_CLAMP(smin, 0, 255);
    }
    a->sf_min[ci][b] = (u8)smin;
    s32 base = 100;
    if (b >= 40u) base += (s32)(b - 39u) * 2; // gentle HF rolloff above ~16 kHz
    a->sf_base[ci][b] = base;
  }
}

bool ek_aac_encode(ek_aac_t *aac, const s16 *pcm, sp_mem_slice_t *out) {
  if (!aac || !pcm || !out) return false;
  u32 ch = aac->channels;

  // 1. Deinterleave s16 PCM, form 2048-sample overlapped window, run forward MDCT.
  for (u32 c = 0; c < ch; c++) {
    f32 buf[EK_AAC_N];
    EK_MEM_COPY(buf, aac->prev[c], EK_AAC_M * sizeof(f32));
    for (u32 i = 0; i < EK_AAC_M; i++) {
      f32 s = (f32)pcm[i * ch + c];
      buf[EK_AAC_M + i] = s;
      aac->prev[c][i] = s;
    }
    ek_aac_mdct(aac, buf, aac->spec[c]);
  }

  // 2. For stereo, pick M/S when mid+side spectral L1 norm is meaningfully smaller than L+R.
  bool use_ms = false;
  const f32 *chan_spec[2] = { aac->spec[0], aac->spec[1] };
  if (ch == 2u) {
    f32 lr_norm = 0.0f, ms_norm = 0.0f;
    for (u32 i = 0; i < EK_AAC_M; i++) {
      f32 l = aac->spec[0][i], r = aac->spec[1][i];
      f32 m = 0.5f * (l + r), s = 0.5f * (l - r);
      aac->spec_ms[0][i] = m;
      aac->spec_ms[1][i] = s;
      lr_norm += ek_absf(l) + ek_absf(r);
      ms_norm += ek_absf(m) + ek_absf(s);
    }
    if (ms_norm < lr_norm * 0.92f) {
      use_ms = true;
      chan_spec[0] = aac->spec_ms[0];
      chan_spec[1] = aac->spec_ms[1];
    }
  }

  // 3. Per-band energy analysis.
  for (u32 c = 0; c < ch; c++) ek_aac_analyze_bands(aac, c, chan_spec[c]);

  // 4. Rate control via binary search on global scalefactor offset g_off.
  // Allow spending up to half the bit reservoir on complex frames, never exceeding ISO max_bits.
  u32 header_bits = ch == 2u ? (3u + 4u + 1u + 11u + 2u + 3u + 7u + 32u) : (3u + 4u + 3u + 7u);
  u32 budget = aac->target_bits + (u32)(aac->reservoir > 0 ? aac->reservoir / 2 : 0);
  if (budget > aac->max_bits) budget = aac->max_bits;
  u32 payload_budget = budget > header_bits ? budget - header_bits : 64u;

  s32 lo = -100, hi = 155, best_off = hi;
  for (u32 iter = 0; iter < 9u; iter++) {
    s32 mid = lo + (hi - lo) / 2;
    u32 bits = 0u;
    for (u32 c = 0; c < ch; c++) bits += ek_aac_quantize_chan(aac, c, chan_spec[c], mid, ch == 2u, NULL);
    if (bits <= payload_budget) {
      best_off = mid;
      hi = mid - 1;
    } else {
      lo = mid + 1;
    }
  }
  // Final quantization at best_off (if still over max_bits, step up until strictly within ISO limit).
  u32 hard_budget = aac->max_bits - header_bits;
  for (;;) {
    u32 bits = 0u;
    for (u32 c = 0; c < ch; c++) bits += ek_aac_quantize_chan(aac, c, chan_spec[c], best_off, ch == 2u, &aac->ch[c]);
    if (bits <= hard_budget || best_off >= 255) break;
    best_off += 4;
  }

  // 5. Emit ISO/IEC 14496-3 raw_data_block.
  ek_aac_bw_t bw = { .buf = aac->out, .cap = EK_AAC_OUT_CAP };
  if (ch == 1u) {
    ek_aac_bw_put(&bw, 0u, 3u); // ID_SCE
    ek_aac_bw_put(&bw, 0u, 4u); // element_instance_tag
    ek_aac_emit_ics(&bw, &aac->ch[0], false, aac->ch[0].max_sfb);
  } else {
    u32 max_sfb = EK_MAX(aac->ch[0].max_sfb, aac->ch[1].max_sfb);
    ek_aac_bw_put(&bw, 1u, 3u);                // ID_CPE
    ek_aac_bw_put(&bw, 0u, 4u);                // element_instance_tag
    ek_aac_bw_put(&bw, 1u, 1u);                // common_window = 1
    ek_aac_put_ics_info(&bw, max_sfb);
    ek_aac_bw_put(&bw, use_ms ? 2u : 0u, 2u);  // ms_mask_present: 2 = all bands M/S, 0 = none
    ek_aac_emit_ics(&bw, &aac->ch[0], true, max_sfb);
    ek_aac_emit_ics(&bw, &aac->ch[1], true, max_sfb);
  }
  ek_aac_bw_put(&bw, 7u, 3u); // ID_END
  ek_aac_bw_align(&bw);

  if (bw.bytes > EK_AAC_OUT_CAP) return false;
  s32 used_bits = (s32)(bw.bytes * 8u);
  aac->reservoir = EK_CLAMP(aac->reservoir + (s32)aac->target_bits - used_bits, 0, aac->max_reservoir);
  *out = (sp_mem_slice_t){ .data = aac->out, .len = bw.bytes };
  return true;
}
