// Our own MP3 encoder (MPEG-1, 2 and 2.5 Layer III; ek_audio.h): LAME and
// Shine are LGPL. Deterministic: our own maths, the same file everywhere.
//
// A frame is two granules (one below 32 kHz) of 576 samples a channel. Each
// goes through the polyphase filter bank (32 subbands) and an MDCT in every
// subband (18 lines, or 3 x 6 around an attack, so its noise doesn't spread
// before it). Per scale factor band a masking threshold says how much noise
// goes unheard. The coder finds each band's coarsest step that stays under
// it (its gain), then moves all the gains together until the granule fits
// its bits. Bits a frame doesn't need wait in the reservoir for one that does.
//
// Standard: ISO/IEC 11172-3 and 13818-3. Units: lines are the decoder's own
// (1.0: full scale). A step: value = sign q^(4/3) 2^((gain - 210) / 4).

#include "audio/ek_mp3_tables.h"

#define EK_MP3_LINES 576u
#define EK_MP3_MAX_BANDS 39u
#define EK_MP3_MAX_Q 8206
#define EK_MP3_DELAY 528u       // encoder delay: with the decoder's 529, filter bank 481 + MDCT 576

static const u32 ek_mp3_rates[9] = { 44100, 48000, 32000, 22050, 24000, 16000, 11025, 12000, 8000 };
static const u8 ek_mp3_rate_row[9] = { 5, 6, 7, 2, 3, 4, 0, 0, 1 };
static const u16 ek_mp3_kbps[2][15] = {
  { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },     // MPEG-2 and 2.5
  { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 }, // MPEG-1
};
static const u8 ek_mp3_slen1[16] = { 0, 0, 0, 0, 3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4 };
static const u8 ek_mp3_slen2[16] = { 0, 1, 2, 3, 0, 1, 2, 3, 1, 2, 3, 1, 2, 3, 2, 3 };
static const u8 ek_mp3_pretab[22] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0 };
// Where the big values are split into three regions, by the band they end in.
static const u8 ek_mp3_regions[23][2] = {
  { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 1 }, { 1, 1 }, { 1, 1 }, { 1, 2 }, { 2, 2 }, { 2, 3 }, { 2, 3 },
  { 3, 4 }, { 3, 4 }, { 3, 4 }, { 4, 5 }, { 4, 5 }, { 4, 6 }, { 5, 6 }, { 5, 6 }, { 5, 7 }, { 6, 7 }, { 6, 7 },
};

typedef struct { // a channel's granule, as it is written
  s16 q[EK_MP3_LINES];
  u8 sf[EK_MP3_MAX_BANDS];
  u32 block;      // 0 long, 1 start, 2 short, 3 stop
  u32 gain;       // global_gain
  u32 compress, slen[4];
  bool coarse, pre; // scalefac_scale, preflag
  u32 big, quads, region[2], table[3], quad_table;
  u32 part2, bits;  // scale factors' bits; with the lines'
} ek_mp3_granule_t;

typedef struct {
  f32 x[EK_MP3_LINES], x34[EK_MP3_LINES];
  f32 allowed[EK_MP3_MAX_BANDS]; // noise energy
  s32 gains[EK_MP3_MAX_BANDS];   // each band's, for that noise
  bool quiet[EK_MP3_MAX_BANDS];  // it would go unheard: nothing to code
  u32 block;
  u32 demand;                    // bits at those gains
  f32 entropy;
} ek_mp3_channel_t;

typedef struct {
  u32 channels, rate, row, granules, mpeg1, version, rate_bits;
  u32 start_long[23], start_short[EK_MP3_MAX_BANDS + 1u]; // bands' first lines; short: 13 x 3 windows
  f32 ath_long[22], ath_short[13];
  f32 bark_long[22], bark_short[13];
  f32 window[4][36], short_window[12];
  f32 mdct[18][36], mdct6[6][12];
  f32 cs[8], ca[8];
  f32 synth[32][64];            // the analysis matrix
  f32 filter[512];
  f32 history[2][512];          // the last input samples, newest first at `at`
  f32 sub[2][3][18][32];        // subband samples: the previous, this and the next granule
  f32 energy_before[2];         // of the last sixths, for the attack detector
  bool late, early, late_next;  // attacks late in the previous granule, early in the next one, late in this one
  u32 block_before;
  f32 mask_before[2][22];
  f32 pow34_step[512];          // 2^(-3/16 (g - 210)), from g = -128
  f32 step[512];                // 2^((g - 210) / 4)
  f32 pow43[EK_MP3_MAX_Q + 2];
  ek_mp3_channel_t work[2][2];  // granule, channel
  u32 cutoff;                   // lines from here on are dropped
  ek_mp3_granule_t coded[2][2];
} ek_mp3_state_t;

// --- tables ---

static bool ek_mp3_setup(ek_mp3_state_t *s, u32 channels, u32 rate) {
  u32 r = 0;
  while (r < 9u && ek_mp3_rates[r] != rate) r++;
  if (r == 9u || (channels != 1 && channels != 2)) return false;
  s->channels = channels;
  s->rate = rate;
  s->row = ek_mp3_rate_row[r];
  s->rate_bits = r % 3u;
  s->mpeg1 = r < 3u;
  s->version = r < 3u ? 3u : r < 6u ? 2u : 0u; // the header's bits
  s->granules = s->mpeg1 ? 2u : 1u;
  u32 at = 0;
  for (u32 b = 0; b < 22u; b++) {
    s->start_long[b] = at;
    at += ek_mp3_long_bands[s->row * 23u + b];
  }
  s->start_long[22] = at;
  at = 0;
  for (u32 b = 0; b < EK_MP3_MAX_BANDS; b++) {
    s->start_short[b] = at;
    at += ek_mp3_short_bands[s->row * 40u + b];
  }
  s->start_short[EK_MP3_MAX_BANDS] = at;
  for (u32 k = 0; k < 2u; k++) {
    u32 n = k ? 13u : 22u;
    for (u32 b = 0; b < n; b++) {
      u32 a = k ? s->start_short[b * 3u] / 3u : s->start_long[b], z = k ? s->start_short[b * 3u + 3u] / 3u : s->start_long[b + 1u];
      f32 hz = (f32)rate * 0.5f / (k ? 192.0f : 576.0f), best = 1e30f;
      for (u32 i = a; i < z; i++) {
        f32 f = EK_MAX(((f32)i + 0.5f) * hz * 1e-3f, 0.02f);
        f32 e = (f - 3.3f) * (f - 3.3f) * 0.6f;
        f32 db = 3.64f * ek_exp2f(-0.8f * ek_log2f(f)) - 6.5f * ek_exp2f(-e * 1.442695f) + 1e-3f * f * f * f * f;
        best = EK_MIN(best, db);
      }
      // Full scale is taken as 96 dB. Never below -114 dB: 16-bit sources end there.
      f32 ath = ek_exp2f(EK_MAX(EK_MIN(best, 110.0f) - 100.0f, -114.0f) * 0.332192809f) * (f32)(z - a);
      f32 mid = ((f32)a + (f32)z) * 0.5f * hz * 1e-3f;
      f32 bark = 13.0f * ek_atanf(0.76f * mid) + 3.5f * ek_atanf(mid * mid / 56.25f);
      if (k) s->ath_short[b] = ath, s->bark_short[b] = bark;
      else s->ath_long[b] = ath, s->bark_long[b] = bark;
    }
  }
  for (u32 i = 0; i < 36u; i++) {
    f32 sine = ek_sinf(EK_PI / 36.0f * ((f32)i + 0.5f));
    s->window[0][i] = sine;
    s->window[1][i] = i < 18u ? sine : i < 24u ? 1.0f : i < 30u ? ek_sinf(EK_PI / 12.0f * ((f32)i - 17.5f)) : 0.0f;
    s->window[3][i] = i < 6u ? 0.0f : i < 12u ? ek_sinf(EK_PI / 12.0f * ((f32)i - 5.5f)) : i < 18u ? 1.0f : sine;
  }
  for (u32 i = 0; i < 12u; i++) s->short_window[i] = ek_sinf(EK_PI / 12.0f * ((f32)i + 0.5f));
  for (u32 m = 0; m < 18u; m++) {
    for (u32 k = 0; k < 36u; k++) s->mdct[m][k] = ek_cosf(EK_PI / 72.0f * (f32)(((2u * k + 19u) * (2u * m + 1u)) % 144u)) / 9.0f;
  }
  for (u32 m = 0; m < 6u; m++) {
    for (u32 k = 0; k < 12u; k++) s->mdct6[m][k] = ek_cosf(EK_PI / 24.0f * (f32)(((2u * k + 7u) * (2u * m + 1u)) % 48u)) / 3.0f;
  }
  const f32 c[8] = { -0.6f, -0.535f, -0.33f, -0.185f, -0.095f, -0.041f, -0.0142f, -0.0037f };
  for (u32 i = 0; i < 8u; i++) {
    s->cs[i] = 1.0f / ek_sqrtf(1.0f + c[i] * c[i]);
    s->ca[i] = c[i] * s->cs[i];
  }
  for (u32 k = 0; k < 32u; k++) {
    for (u32 i = 0; i < 64u; i++) s->synth[k][i] = ek_cosf(EK_PI / 64.0f * (f32)(s32)(((2u * k + 1u) * (i + 112u)) % 128u)); // (i - 16), kept positive
  }
  for (u32 i = 0; i <= 256u; i++) {
    f32 v = (f32)ek_mp3_window[i] / (65536.0f * 32.0f);
    s->filter[i] = v;
    if (i) s->filter[512u - i] = i & 63u ? -v : v;
  }
  for (u32 g = 0; g < 512u; g++) {
    f32 e = (f32)((s32)g - 128 - 210);
    s->pow34_step[g] = ek_exp2f(-3.0f / 16.0f * e);
    s->step[g] = ek_exp2f(e * 0.25f);
  }
  for (u32 i = 0; i < EK_MP3_MAX_Q + 2u; i++) s->pow43[i] = i ? (f32)i * ek_exp2f(ek_log2f((f32)i) / 3.0f) : 0.0f;
  return true;
}

// --- from samples to lines ---

// 576 new samples of a channel through the filter bank: 18 slots of 32 subbands.
static void ek_mp3_analyse(ek_mp3_state_t *s, u32 ch, const f32 *pcm, f32 out[18][32]) {
  f32 *h = s->history[ch];
  for (u32 slot = 0; slot < 18u; slot++) {
    EK_MEM_MOVE(h + 32, h, 480u * sizeof(f32));
    for (u32 i = 0; i < 32u; i++) h[i] = pcm[slot * 32u + 31u - i];
    f32 z[64];
    for (u32 i = 0; i < 64u; i++) {
      f32 sum = 0.0f;
      for (u32 j = 0; j < 512u; j += 64u) sum += h[i + j] * s->filter[i + j];
      z[i] = sum;
    }
    for (u32 k = 0; k < 32u; k++) {
      f32 sum = 0.0f;
      for (u32 i = 0; i < 64u; i++) sum += s->synth[k][i] * z[i];
      // Odd subbands come out mirrored in frequency: the MDCT wants them turned round.
      out[slot][k] = (slot & k & 1u) ? -sum : sum;
    }
  }
}

// Attacks: sixths of the granule much louder than what was before. Bits 0..5.
static u32 ek_mp3_attack(ek_mp3_state_t *s, u32 ch, f32 sub[18][32]) {
  u32 found = 0;
  for (u32 part = 0; part < 6u; part++) {
    f32 e = 1e-9f;
    for (u32 slot = part * 3u; slot < part * 3u + 3u; slot++) {
      for (u32 k = 3; k < 32u; k++) e += sub[slot][k] * sub[slot][k];
    }
    f32 before = s->energy_before[ch];
    if (e > before * 12.0f && e > 2e-5f) found |= 1u << part;
    s->energy_before[ch] = EK_MAX(e, before * 0.6f);
  }
  return found;
}

// The lines of a granule: its subband samples after the one before's.
static void ek_mp3_transform(const ek_mp3_state_t *s, u32 block, f32 prev[18][32], f32 cur[18][32], f32 *x) {
  f32 raw[EK_MP3_LINES];
  for (u32 sb = 0; sb < 32u; sb++) {
    f32 in[36];
    for (u32 i = 0; i < 18u; i++) {
      in[i] = prev[i][sb];
      in[18u + i] = cur[i][sb];
    }
    f32 *out = raw + sb * 18u;
    if (block == 2u) {
      for (u32 w = 0; w < 3u; w++) {
        for (u32 m = 0; m < 6u; m++) {
          f32 sum = 0.0f;
          for (u32 k = 0; k < 12u; k++) sum += in[6u + w * 6u + k] * s->short_window[k] * s->mdct6[m][k];
          out[m * 3u + w] = sum;
        }
      }
    } else {
      f32 z[36];
      for (u32 k = 0; k < 36u; k++) z[k] = in[k] * s->window[block][k];
      for (u32 m = 0; m < 18u; m++) {
        f32 sum = 0.0f;
        for (u32 k = 0; k < 36u; k++) sum += z[k] * s->mdct[m][k];
        out[m] = sum;
      }
    }
  }
  if (block == 2u) {
    // By band, then by window (they come by line, then window).
    for (u32 b = 0; b < EK_MP3_MAX_BANDS; b += 3u) {
      u32 first = s->start_short[b] / 3u, width = s->start_short[b + 1u] - s->start_short[b];
      for (u32 w = 0; w < 3u; w++) {
        for (u32 i = 0; i < width; i++) x[s->start_short[b + w] + i] = raw[(first + i) * 3u + w];
      }
    }
    return;
  }
  for (u32 sb = 1; sb < 32u; sb++) {
    for (u32 i = 0; i < 8u; i++) {
      f32 *u = raw + sb * 18u - 1u - i, *d = raw + sb * 18u + i, a = *u, b = *d;
      *u = a * s->cs[i] + b * s->ca[i];
      *d = b * s->cs[i] - a * s->ca[i];
    }
  }
  EK_MEM_COPY(x, raw, sizeof(raw));
}

// --- masking ---

// Each band's energy spread over its neighbours along the Bark scale (the ear
// masks upwards more than downwards), less an offset: tones mask less than
// noise. Quality: 1 the usual thresholds; smaller is finer.
static void ek_mp3_mask(ek_mp3_state_t *s, u32 ch, const f32 *x, u32 block, f32 quality, f32 *allowed) {
  bool is_short = block == 2u;
  u32 bands = is_short ? 13u : 22u, windows = is_short ? 3u : 1u;
  for (u32 w = 0; w < windows; w++) {
    f32 energy[22], threshold[22];
    for (u32 b = 0; b < bands; b++) {
      u32 a = is_short ? s->start_short[b * 3u + w] : s->start_long[b], z = is_short ? s->start_short[b * 3u + w + 1u] : s->start_long[b + 1u];
      f32 e = 0.0f, logs = 0.0f;
      for (u32 i = a; i < z; i++) {
        f32 p = x[i] * x[i] + 1e-14f;
        e += p;
        logs += ek_log2f(p);
      }
      // Spectral flatness: 0 dB noise, -24 dB and below a tone.
      f32 n = (f32)(z - a), flat = (logs / n - ek_log2f(e / n)) * 3.01f;
      f32 tone = EK_CLAMP(flat / -24.0f, 0.0f, 1.0f);
      f32 bark = is_short ? s->bark_short[b] : s->bark_long[b];
      f32 offset = tone * (14.5f + bark * 0.4f) + (1.0f - tone) * (is_short ? 8.0f : 7.0f);
      energy[b] = e * ek_exp2f(-offset * 0.332192809f) * quality;
    }
    for (u32 b = 0; b < bands; b++) {
      f32 sum = 0.0f;
      for (u32 m = 0; m < bands; m++) {
        f32 dz = is_short ? s->bark_short[b] - s->bark_short[m] : s->bark_long[b] - s->bark_long[m];
        f32 db = dz >= 0.0f ? -12.0f * dz : 27.0f * dz;
        if (db > -60.0f) sum += energy[m] * ek_exp2f(db * 0.332192809f);
      }
      threshold[b] = EK_MAX(sum, (is_short ? s->ath_short[b] : s->ath_long[b]) * quality);
    }
    for (u32 b = 0; b < bands; b++) {
      if (is_short) {
        allowed[b * 3u + w] = threshold[b];
        continue;
      }
      // Noise must not come before a sound: no more than twice what the last granule allowed.
      f32 now = threshold[b], before = s->mask_before[ch][b];
      if (block == 0u && before > 0.0f) now = EK_MIN(now, EK_MAX(before * 4.0f, now * 0.1f));
      s->mask_before[ch][b] = threshold[b];
      allowed[b] = now;
    }
  }
  if (is_short) for (u32 b = 0; b < 22u; b++) s->mask_before[ch][b] = 0.0f;
}

// --- quantizing ---

static u32 ek_mp3_band_count(u32 block) { return block == 2u ? EK_MP3_MAX_BANDS : 22u; }
static const u32 *ek_mp3_band_starts(const ek_mp3_state_t *s, u32 block) { return block == 2u ? s->start_short : s->start_long; }

// The noise a band has at a gain.
static f32 ek_mp3_noise(const ek_mp3_state_t *s, const ek_mp3_channel_t *c, u32 a, u32 z, s32 gain) {
  f32 scale = s->pow34_step[gain + 128], step = s->step[gain + 128], noise = 0.0f;
  for (u32 i = a; i < z; i++) {
    f32 v = c->x34[i] * scale + 0.4054f;
    u32 q = v < (f32)EK_MP3_MAX_Q ? (u32)v : (u32)EK_MP3_MAX_Q;
    f32 d = ek_absf(c->x[i]) - s->pow43[q] * step;
    noise += d * d;
  }
  return noise;
}

// Each band's coarsest gain whose noise stays allowed. Never above where the band becomes all zeros.
static void ek_mp3_find_gains(const ek_mp3_state_t *s, ek_mp3_channel_t *c) {
  u32 bands = ek_mp3_band_count(c->block);
  const u32 *start = ek_mp3_band_starts(s, c->block);
  for (u32 b = 0; b < bands; b++) {
    f32 top = 0.0f;
    for (u32 i = start[b]; i < start[b + 1u]; i++) top = EK_MAX(top, c->x34[i]);
    f32 energy = 0.0f;
    for (u32 i = start[b]; i < start[b + 1u]; i++) energy += c->x[i] * c->x[i];
    c->quiet[b] = energy <= c->allowed[b];
    if (top <= 0.0f) {
      c->gains[b] = 383;
      continue;
    }
    // Between where the peak still fits (finer, values clip and the noise grows again) and where it becomes zero:
    // top 2^(-3/16 (g - 210)) is 8206 at the one, 0.59 at the other.
    f32 at = 210.0f + 16.0f / 3.0f * ek_log2f(top);
    s32 lo = EK_CLAMP((s32)(at - 16.0f / 3.0f * 13.0f) + 1, -120, 380);
    s32 hi = EK_CLAMP((s32)(at + 16.0f / 3.0f * 0.76f) + 1, lo + 1, 382);
    while (lo < hi) {
      s32 mid = lo + (hi - lo + 1) / 2;
      if (ek_mp3_noise(s, c, start[b], start[b + 1u], mid) <= c->allowed[b]) lo = mid;
      else hi = mid - 1;
    }
    c->gains[b] = lo;
  }
}

typedef struct { u8 *out; u64 at; } ek_mp3_bits_t; // at: bits

static void ek_mp3_put(ek_mp3_bits_t *w, u32 value, u32 n) {
  while (n) {
    u32 room = 8u - (u32)(w->at & 7u), take = EK_MIN(n, room);
    u32 part = (value >> (n - take)) & ((1u << take) - 1u);
    w->out[w->at >> 3] = (u8)(w->out[w->at >> 3] | part << (room - take));
    w->at += take;
    n -= take;
  }
}

static u32 ek_mp3_pair_bits(const s16 *q, u32 a, u32 z, u32 table) {
  u32 first = ek_mp3_first[table], top = ek_mp3_max[table], lin = ek_mp3_linbits[table], bits = 0;
  for (u32 i = a; i < z; i += 2u) {
    u32 x = (u32)(q[i] < 0 ? -q[i] : q[i]), y = (u32)(q[i + 1u] < 0 ? -q[i + 1u] : q[i + 1u]);
    bits += (x != 0u ? 1u : 0u) + (y != 0u ? 1u : 0u);
    if (lin) {
      bits += (x >= 15u ? lin : 0u) + (y >= 15u ? lin : 0u);
      x = EK_MIN(x, 15u);
      y = EK_MIN(y, 15u);
    }
    bits += ek_mp3_len[first + x * (top + 1u) + y];
  }
  return bits;
}

// The cheapest table for a region, and its bits.
static u32 ek_mp3_best_table(const s16 *q, u32 a, u32 z, u32 *table) {
  u32 top = 0;
  for (u32 i = a; i < z; i++) top = EK_MAX(top, (u32)(q[i] < 0 ? -q[i] : q[i]));
  *table = 0;
  if (!top) return 0;
  u32 tries[3], n = 0;
  if (top == 1u) tries[n++] = 1;
  else if (top == 2u) tries[n++] = 2, tries[n++] = 3;
  else if (top == 3u) tries[n++] = 5, tries[n++] = 6;
  else if (top <= 5u) tries[n++] = 7, tries[n++] = 8, tries[n++] = 9;
  else if (top <= 7u) tries[n++] = 10, tries[n++] = 11, tries[n++] = 12;
  else if (top <= 15u) tries[n++] = 13, tries[n++] = 15;
  if (top > 15u) {
    for (u32 base = 16; base <= 24u; base += 8u) {
      u32 t = base;
      while (t < base + 7u && (1u << ek_mp3_linbits[t]) - 1u < top - 15u) t++;
      tries[n++] = t;
    }
  }
  u32 best = UINT32_MAX;
  for (u32 i = 0; i < n; i++) {
    u32 bits = ek_mp3_pair_bits(q, a, z, tries[i]);
    if (bits < best) {
      best = bits;
      *table = tries[i];
    }
  }
  return best;
}

// How the lines are laid out (big values in three regions, then quadruples of small ones) and their bits.
static u32 ek_mp3_layout(const ek_mp3_state_t *s, ek_mp3_granule_t *g) {
  u32 end = EK_MP3_LINES;
  while (end && !g->q[end - 1u]) end--;
  end = (end + 1u) & ~1u;
  u32 big = end;
  while (big >= 4u) {
    bool tiny = true;
    for (u32 i = big - 4u; i < big; i++) tiny = tiny && g->q[i] >= -1 && g->q[i] <= 1;
    if (!tiny) break;
    big -= 4u;
  }
  g->big = big / 2u;
  g->quads = (end - big) / 4u;
  u32 bits[2] = { 0, 0 };
  for (u32 i = big; i < big + g->quads * 4u; i += 4u) {
    u32 v = 0, signs = 0;
    for (u32 k = 0; k < 4u; k++) {
      v = v << 1 | (g->q[i + k] != 0);
      signs += g->q[i + k] != 0;
    }
    bits[0] += ek_mp3_quad_len[v] + signs;
    bits[1] += ek_mp3_quad_len[16u + v] + signs;
  }
  g->quad_table = bits[1] < bits[0];
  u32 total = bits[g->quad_table], r1, r2;
  if (g->block == 0u) {
    u32 b = 0;
    while (b < 22u && s->start_long[b] < big) b++;
    g->region[0] = ek_mp3_regions[b][0];
    g->region[1] = ek_mp3_regions[b][1];
    r1 = s->start_long[g->region[0] + 1u];
    r2 = s->start_long[EK_MIN(g->region[0] + g->region[1] + 2u, 22u)];
  } else {
    g->region[0] = g->block == 2u ? 8u : 7u; // implied, not written
    g->region[1] = 0;
    r1 = g->block == 2u ? s->start_short[9] : s->start_long[8];
    r2 = EK_MP3_LINES;
  }
  r1 = EK_MIN(r1, big);
  r2 = EK_MIN(r2, big);
  total += ek_mp3_best_table(g->q, 0, r1, &g->table[0]);
  total += ek_mp3_best_table(g->q, r1, r2, &g->table[1]);
  total += ek_mp3_best_table(g->q, r2, big, &g->table[2]);
  return total;
}

// The most scale factor a band may have.
static u32 ek_mp3_sf_limit(const ek_mp3_state_t *s, u32 block, u32 b) {
  if (block == 2u) return b >= 36u ? 0u : s->mpeg1 ? (b < 18u ? 15u : 7u) : (b < 18u ? 15u : 7u);
  return b >= 21u ? 0u : s->mpeg1 ? (b < 11u ? 15u : 7u) : (b < 11u ? 15u : 7u);
}

static u32 ek_mp3_bits_for(u32 v) { return v > 7u ? 4u : v > 3u ? 3u : v > 1u ? 2u : v; }

// Every band at its gain moved by shift: scale factors, lines, and the bits it all takes (UINT32_MAX: it can't be coded).
static u32 ek_mp3_code(const ek_mp3_state_t *s, const ek_mp3_channel_t *c, s32 shift, ek_mp3_granule_t *g) {
  u32 bands = ek_mp3_band_count(c->block);
  const u32 *start = ek_mp3_band_starts(s, c->block);
  g->block = c->block;
  // The granule's gain is the coarsest band's; scale factors refine the others from there, as far as they reach. When
  // they don't reach the finest, the two meet half way: going all the way would cost every other band bits it doesn't
  // need. Bands nobody hears take no part while there are no bits to spare (shift below 0).
  // With too few bits the high bands give way first: all of them alike would go under together.
  bool skip[EK_MP3_MAX_BANDS];
  s32 want[EK_MP3_MAX_BANDS];
  s32 top = -1000, low = 1000;
  for (u32 b = 0; b < bands; b++) {
    u32 limit = ek_mp3_sf_limit(s, c->block, b);
    skip[b] = c->gains[b] == 383 || (c->quiet[b] && shift >= 0);
    want[b] = c->gains[b] + shift + (shift > 0 ? shift * (2 * (s32)b - (s32)bands) / (2 * (s32)bands) : 0);
    if (skip[b] || !limit) continue;
    top = EK_MAX(top, want[b]);
    low = EK_MIN(low, want[b] + (s32)limit * 4);
  }
  if (top == -1000) { // only what has no scale factor of its own, or nothing
    top = 255;
    for (u32 b = 0; b < bands; b++) if (!skip[b]) top = EK_MIN(top, want[b]);
    low = top;
  }
  if (low < top) low += (top - low) / 2;
  // Below what the peak allows values would pass 8206.
  f32 peak = 0.0f;
  for (u32 i = 0; i < EK_MP3_LINES; i++) peak = EK_MAX(peak, c->x34[i]);
  s32 least = peak > 0.0f ? (s32)(210.0f + 16.0f / 3.0f * (ek_log2f(peak) - 13.0f)) + 1 : 0;
  s32 gain = EK_CLAMP(EK_MIN(top, low), EK_CLAMP(least, 0, 255), 255);
  g->coarse = false;
  for (u32 b = 0; b < bands; b++) {
    u32 limit = ek_mp3_sf_limit(s, c->block, b);
    s32 d = skip[b] || !limit ? 0 : gain - want[b];
    g->coarse = g->coarse || (d > 0 && ((u32)d + 1u) / 2u > limit);
  }
  g->gain = (u32)gain;
  g->pre = false;
  u32 unit = g->coarse ? 4u : 2u;
  for (u32 b = 0; b < EK_MP3_MAX_BANDS; b++) g->sf[b] = 0;
  for (u32 b = 0; b < bands; b++) {
    u32 limit = ek_mp3_sf_limit(s, c->block, b);
    s32 d = skip[b] || !limit ? 0 : gain - want[b];
    g->sf[b] = (u8)EK_MIN(d > 0 ? ((u32)d + unit - 1u) / unit : 0u, limit);
  }
  // Lines.
  for (u32 b = 0; b < bands; b++) {
    s32 eff = gain - (s32)(g->sf[b] * unit);
    f32 scale = s->pow34_step[EK_CLAMP(eff + 128, 0, 511)];
    for (u32 i = start[b]; i < start[b + 1u]; i++) {
      f32 v = skip[b] ? 0.0f : c->x34[i] * scale + 0.4054f;
      if (!(v < (f32)EK_MP3_MAX_Q)) return UINT32_MAX;
      s32 q = (s32)v;
      g->q[i] = (s16)(c->x[i] < 0.0f ? -q : q);
    }
  }
  // Scale factors of bands that came out empty cost bits for nothing.
  for (u32 b = 0; b < bands; b++) {
    s32 any = 0;
    for (u32 i = start[b]; i < start[b + 1u]; i++) any |= g->q[i];
    if (!any) g->sf[b] = 0;
  }
  u32 most[4] = { 0, 0, 0, 0 };
  if (s->mpeg1) {
    if (c->block != 2u) {
      bool pre = true; // all of the upper ones are at least what preflag adds
      for (u32 b = 11; b < 21u; b++) pre = pre && g->sf[b] >= ek_mp3_pretab[b];
      g->pre = pre;
      for (u32 b = 11; b < 21u && pre; b++) g->sf[b] = (u8)(g->sf[b] - ek_mp3_pretab[b]);
    }
    u32 split = c->block == 2u ? 18u : 11u, last = c->block == 2u ? 36u : 21u;
    for (u32 b = 0; b < last; b++) most[b >= split] = EK_MAX(most[b >= split], g->sf[b]);
    u32 best = UINT32_MAX;
    for (u32 k = 0; k < 16u; k++) {
      if (ek_mp3_slen1[k] < ek_mp3_bits_for(most[0]) || ek_mp3_slen2[k] < ek_mp3_bits_for(most[1])) continue;
      u32 bits = split * ek_mp3_slen1[k] + (last - split) * ek_mp3_slen2[k];
      if (bits >= best) continue;
      best = bits;
      g->compress = k;
    }
    if (best == UINT32_MAX) return UINT32_MAX;
    g->slen[0] = ek_mp3_slen1[g->compress];
    g->slen[1] = ek_mp3_slen2[g->compress];
    g->part2 = best;
  } else {
    const u8 counts[2][4] = { { 6, 5, 5, 5 }, { 9, 9, 9, 9 } };
    const u8 *n = counts[c->block == 2u];
    g->part2 = 0;
    for (u32 k = 0, b = 0; k < 4u; b += n[k], k++) {
      for (u32 i = b; i < b + n[k]; i++) most[k] = EK_MAX(most[k], g->sf[i]);
      g->slen[k] = ek_mp3_bits_for(most[k]);
      if (g->slen[k] > (k < 2u ? 4u : 3u)) return UINT32_MAX;
      g->part2 += g->slen[k] * n[k];
    }
    g->compress = ((g->slen[0] * 5u + g->slen[1]) << 4) + (g->slen[2] << 2) + g->slen[3];
  }
  g->bits = g->part2 + ek_mp3_layout(s, g);
  return g->bits > 4095u ? UINT32_MAX : g->bits;
}

// The finest shift whose bits fit; g holds the result.
static void ek_mp3_fit(const ek_mp3_state_t *s, const ek_mp3_channel_t *c, u32 target, s32 finest, ek_mp3_granule_t *g) {
  s32 lo = finest, hi = 300;
  while (lo < hi) {
    s32 mid = lo + (hi - lo) / 2;
    u32 bits = ek_mp3_code(s, c, mid, g);
    if (bits <= target) hi = mid;
    else lo = mid + 1;
  }
  if (ek_mp3_code(s, c, lo, g) != UINT32_MAX) return;
  // Nothing fits (a target of next to nothing): silence.
  EK_MEM_ZERO(g, sizeof(*g));
  g->block = c->block;
  g->region[0] = c->block == 2u ? 8u : 7u;
}

// --- writing ---

static void ek_mp3_put_granule(const ek_mp3_state_t *s, const ek_mp3_granule_t *g, ek_mp3_bits_t *w) {
  u32 bands = g->block == 2u ? 36u : 21u;
  if (s->mpeg1) {
    u32 split = g->block == 2u ? 18u : 11u;
    for (u32 b = 0; b < bands; b++) ek_mp3_put(w, g->sf[b], g->slen[b >= split]);
  } else {
    const u8 counts[2][4] = { { 6, 5, 5, 5 }, { 9, 9, 9, 9 } };
    for (u32 k = 0, b = 0; k < 4u; k++) {
      for (u32 i = 0; i < counts[g->block == 2u][k]; i++) ek_mp3_put(w, g->sf[b++], g->slen[k]);
    }
  }
  u32 end = g->big * 2u, r1, r2;
  if (g->block == 0u) {
    r1 = s->start_long[g->region[0] + 1u];
    r2 = s->start_long[EK_MIN(g->region[0] + g->region[1] + 2u, 22u)];
  } else {
    r1 = g->block == 2u ? s->start_short[9] : s->start_long[8];
    r2 = EK_MP3_LINES;
  }
  for (u32 i = 0; i < end; i += 2u) {
    u32 t = g->table[i < r1 ? 0 : i < r2 ? 1 : 2];
    if (!t) continue;
    u32 lin = ek_mp3_linbits[t], top = ek_mp3_max[t];
    u32 x = (u32)(g->q[i] < 0 ? -g->q[i] : g->q[i]), y = (u32)(g->q[i + 1u] < 0 ? -g->q[i + 1u] : g->q[i + 1u]);
    u32 cx = lin ? EK_MIN(x, 15u) : x, cy = lin ? EK_MIN(y, 15u) : y;
    u32 k = ek_mp3_first[t] + cx * (top + 1u) + cy;
    ek_mp3_put(w, ek_mp3_code_word[k], ek_mp3_len[k]);
    if (lin && x >= 15u) ek_mp3_put(w, x - 15u, lin);
    if (x) ek_mp3_put(w, g->q[i] < 0, 1);
    if (lin && y >= 15u) ek_mp3_put(w, y - 15u, lin);
    if (y) ek_mp3_put(w, g->q[i + 1u] < 0, 1);
  }
  for (u32 i = end; i < end + g->quads * 4u; i += 4u) {
    u32 v = 0;
    for (u32 k = 0; k < 4u; k++) v = v << 1 | (g->q[i + k] != 0);
    ek_mp3_put(w, ek_mp3_quad_code[g->quad_table * 16u + v], ek_mp3_quad_len[g->quad_table * 16u + v]);
    for (u32 k = 0; k < 4u; k++) if (g->q[i + k]) ek_mp3_put(w, g->q[i + k] < 0, 1);
  }
}

static u32 ek_mp3_side_bytes(const ek_mp3_state_t *s) {
  return s->mpeg1 ? (s->channels == 2u ? 32u : 17u) : (s->channels == 2u ? 17u : 9u);
}

static u32 ek_mp3_frame_bytes(const ek_mp3_state_t *s, u32 index, u32 pad) {
  return (s->mpeg1 ? 144000u : 72000u) * ek_mp3_kbps[s->mpeg1][index] / s->rate + pad;
}

static void ek_mp3_put_header(const ek_mp3_state_t *s, u8 *out, u32 index, u32 pad, bool ms) {
  out[0] = 0xFF;
  out[1] = (u8)(0xE0u | s->version << 3 | 1u << 1 | 1u); // layer III, no CRC
  out[2] = (u8)(index << 4 | s->rate_bits << 2 | pad << 1);
  out[3] = s->channels == 1u ? 0xC4 : (u8)(1u << 6 | (ms ? 2u : 0u) << 4 | 4u); // mono, or joint stereo; original
}

static void ek_mp3_put_side(const ek_mp3_state_t *s, u8 *out, u32 begin) {
  ek_mp3_bits_t w = { out, 0 };
  ek_mp3_put(&w, begin, s->mpeg1 ? 9 : 8);
  ek_mp3_put(&w, 0, s->mpeg1 ? (s->channels == 2u ? 3 : 5) : (s->channels == 2u ? 2 : 1)); // private
  if (s->mpeg1) ek_mp3_put(&w, 0, s->channels * 4u); // scfsi: every granule has its own scale factors
  for (u32 gr = 0; gr < s->granules; gr++) {
    for (u32 ch = 0; ch < s->channels; ch++) {
      const ek_mp3_granule_t *g = &s->coded[gr][ch];
      ek_mp3_put(&w, g->bits, 12);
      ek_mp3_put(&w, g->big, 9);
      ek_mp3_put(&w, g->gain, 8);
      ek_mp3_put(&w, g->compress, s->mpeg1 ? 4 : 9);
      ek_mp3_put(&w, g->block != 0, 1);
      if (g->block) {
        ek_mp3_put(&w, g->block, 2);
        ek_mp3_put(&w, 0, 1); // not mixed
        ek_mp3_put(&w, g->table[0], 5);
        ek_mp3_put(&w, g->table[1], 5);
        ek_mp3_put(&w, 0, 9); // subblock gains
      } else {
        for (u32 k = 0; k < 3u; k++) ek_mp3_put(&w, g->table[k], 5);
        ek_mp3_put(&w, g->region[0], 4);
        ek_mp3_put(&w, g->region[1], 3);
      }
      if (s->mpeg1) ek_mp3_put(&w, g->pre, 1);
      ek_mp3_put(&w, g->coarse, 1);
      ek_mp3_put(&w, g->quad_table, 1);
    }
  }
}

// --- the encoder ---

// 576 samples of a channel from sample `at` on (zeros outside).
static void ek_mp3_take(const s16 *pcm, u64 count, u32 channels, u32 ch, s64 at, f32 *out) {
  for (u32 i = 0; i < EK_MP3_LINES; i++) {
    s64 k = at + (s64)i;
    out[i] = k >= 0 && (u64)k < count ? (f32)pcm[(u64)k * channels + ch] * (1.0f / 32768.0f) : 0.0f;
  }
}

// The lines of every channel of granule gr, its masks, and the kind of block.
static void ek_mp3_granule(ek_mp3_state_t *s, u32 gr, const s16 *pcm, u64 count, u64 index, f32 quality) {
  // The filter bank runs one granule ahead: a start block has to know an attack is coming.
  u32 attacks = 0;
  for (u32 ch = 0; ch < s->channels; ch++) {
    EK_MEM_COPY(s->sub[ch][0], s->sub[ch][1], sizeof(s->sub[ch][0]));
    EK_MEM_COPY(s->sub[ch][1], s->sub[ch][2], sizeof(s->sub[ch][1]));
    f32 in[EK_MP3_LINES];
    ek_mp3_take(pcm, count, s->channels, ch, (s64)(index + 1u) * (s64)EK_MP3_LINES, in);
    ek_mp3_analyse(s, ch, in, s->sub[ch][2]);
    attacks |= ek_mp3_attack(s, ch, s->sub[ch][2]);
  }
  bool now = s->early || s->late; // an attack where this granule's short windows are
  bool soon = (attacks & 0xFu) != 0 || s->late_next;
  u32 block = now ? 2u : s->block_before == 2u ? (soon ? 2u : 3u) : soon ? 1u : 0u;
  s->late = s->late_next;
  s->late_next = (attacks & 0x3Cu) != 0;
  s->early = (attacks & 0xFu) != 0;
  s->block_before = block;
  for (u32 ch = 0; ch < s->channels; ch++) {
    ek_mp3_channel_t *c = &s->work[gr][ch];
    c->block = block;
    ek_mp3_transform(s, block, s->sub[ch][0], s->sub[ch][1], c->x);
    if (block == 2u) {
      for (u32 b = 0; b < EK_MP3_MAX_BANDS; b++) {
        u32 first = s->start_short[b - b % 3u];
        for (u32 i = s->start_short[b]; i < s->start_short[b + 1u]; i++) {
          if (first + (i - s->start_short[b]) * 3u >= s->cutoff) c->x[i] = 0.0f;
        }
      }
    } else {
      for (u32 i = s->cutoff; i < EK_MP3_LINES; i++) c->x[i] = 0.0f;
    }
    ek_mp3_mask(s, ch, c->x, block, quality, c->allowed);
  }
}

// How many bits a channel's lines ask for, roughly: what a mid/side choice compares.
static f32 ek_mp3_entropy(const ek_mp3_state_t *s, const f32 *x, const f32 *allowed, u32 block) {
  const u32 *start = ek_mp3_band_starts(s, block);
  f32 sum = 0.0f;
  for (u32 b = 0; b < ek_mp3_band_count(block); b++) {
    f32 e = 0.0f;
    for (u32 i = start[b]; i < start[b + 1u]; i++) e += x[i] * x[i];
    sum += (f32)(start[b + 1u] - start[b]) * ek_log2f(1.0f + e / allowed[b]);
  }
  return sum;
}

// Mid and side instead of left and right, when that asks for fewer bits. The noise each may have is the stricter
// side's: it ends up in both.
static bool ek_mp3_choose_ms(ek_mp3_state_t *s) {
  if (s->channels != 2u) return false;
  const f32 k = 0.70710678f;
  f32 lr = 0.0f, ms = 0.0f;
  for (u32 gr = 0; gr < s->granules; gr++) {
    ek_mp3_channel_t *l = &s->work[gr][0], *r = &s->work[gr][1];
    f32 mid[EK_MP3_LINES], side[EK_MP3_LINES], allowed[EK_MP3_MAX_BANDS];
    for (u32 i = 0; i < EK_MP3_LINES; i++) {
      mid[i] = (l->x[i] + r->x[i]) * k;
      side[i] = (l->x[i] - r->x[i]) * k;
    }
    for (u32 b = 0; b < ek_mp3_band_count(l->block); b++) allowed[b] = EK_MIN(l->allowed[b], r->allowed[b]);
    lr += ek_mp3_entropy(s, l->x, l->allowed, l->block) + ek_mp3_entropy(s, r->x, r->allowed, r->block);
    ms += ek_mp3_entropy(s, mid, allowed, l->block) + ek_mp3_entropy(s, side, allowed, l->block);
  }
  if (ms >= lr) return false;
  for (u32 gr = 0; gr < s->granules; gr++) {
    ek_mp3_channel_t *l = &s->work[gr][0], *r = &s->work[gr][1];
    for (u32 i = 0; i < EK_MP3_LINES; i++) {
      f32 a = l->x[i], b = r->x[i];
      l->x[i] = (a + b) * k;
      r->x[i] = (a - b) * k;
    }
    for (u32 b = 0; b < EK_MP3_MAX_BANDS; b++) l->allowed[b] = r->allowed[b] = EK_MIN(l->allowed[b], r->allowed[b]);
  }
  return true;
}

// The first frame: silent to a decoder, but players read from it how long the file is, where its parts are, and how
// many samples to cut at both ends (the Xing tag, with LAME's addition: readers look for those names).
static u32 ek_mp3_tag(const ek_mp3_state_t *s, u8 *out, u32 index, bool vbr, u32 frames, u64 bytes, const u32 *ends, u32 padding) {
  u32 size = ek_mp3_frame_bytes(s, index, 0), at = 4u + ek_mp3_side_bytes(s);
  EK_MEM_ZERO(out, size);
  ek_mp3_put_header(s, out, index, 0, false);
  u8 *p = out + at;
  EK_MEM_COPY(p, vbr ? "Xing" : "Info", 4);
  ek_mp3_bits_t w = { p, 32 };
  ek_mp3_put(&w, 15, 32); // frames, bytes, places, quality
  ek_mp3_put(&w, frames, 32);
  ek_mp3_put(&w, (u32)EK_MIN(bytes, (u64)UINT32_MAX), 32);
  for (u32 i = 0; i < 100u; i++) ek_mp3_put(&w, (u32)EK_MIN((u64)(frames ? ends[(u64)i * frames / 100u] : 0u) * 256u / EK_MAX(bytes, 1u), 255u), 8);
  ek_mp3_put(&w, 80, 32);
  u8 *lame = p + 120;
  EK_MEM_COPY(lame, "LAMEek1.0", 9);
  lame[9] = vbr ? 3 : 1;
  lame[21] = (u8)(EK_MP3_DELAY >> 4);
  lame[22] = (u8)((EK_MP3_DELAY & 15u) << 4 | padding >> 8);
  lame[23] = (u8)padding;
  ek_mp3_bits_t music = { lame + 28, 0 };
  ek_mp3_put(&music, (u32)EK_MIN(bytes, (u64)UINT32_MAX), 32);
  u32 crc = 0; // CRC-16 of everything before it
  for (const u8 *b = out; b < lame + 34; b++) {
    crc ^= *b;
    for (u32 k = 0; k < 8u; k++) crc = crc & 1u ? crc >> 1 ^ 0xA001u : crc >> 1;
  }
  lame[34] = (u8)(crc >> 8);
  lame[35] = (u8)crc;
  return size;
}

static u32 ek_mp3_cutoff_hz(u32 kbps, u32 channels) {
  const u32 table[10][2] = { { 12, 5500 }, { 16, 7500 }, { 24, 10000 }, { 32, 11500 }, { 40, 14000 }, { 48, 15500 },
                             { 64, 16500 }, { 80, 18000 }, { 96, 19200 }, { 128, 20500 } };
  u32 k = kbps / channels, hz = 5500;
  for (u32 i = 0; i < 10u; i++) if (k >= table[i][0]) hz = table[i][1];
  return hz;
}

sp_mem_slice_t ek_mp3_encode(ek_arena_t *arena, ek_arena_t *scratch, const s16 *pcm, u64 count, u32 channels, u32 rate,
                             const ek_mp3_desc_t *desc) {
  const ek_mp3_desc_t none = {0};
  if (!desc) desc = &none;
  u32 kbps = desc->kbps ? desc->kbps : 192u;
  if (!pcm || !count || count > 1ull << 36) return (sp_mem_slice_t){0};
  ek_temp_t temp = ek_temp_begin(scratch);
  ek_mp3_state_t *s = EK_PUSH(scratch, ek_mp3_state_t);
  if (!ek_mp3_setup(s, channels, rate)) {
    ek_temp_end(temp);
    return (sp_mem_slice_t){0};
  }
  // The bit rate: the nearest there is, not below what was asked for.
  u32 index = 1;
  while (index < 14u && ek_mp3_kbps[s->mpeg1][index] < kbps) index++;
  s->cutoff = EK_MIN((u32)((u64)ek_mp3_cutoff_hz(kbps, channels) * 1152u / rate), EK_MP3_LINES);
  // Finer thresholds for higher rates: about the rate asked for on ordinary music. A constant rate asks for a little
  // less than it has, so easy frames save bits for hard ones.
  f32 quality = ek_exp2f(0.5f - (f32)kbps * 2.0f / (f32)channels / (desc->vbr ? 32.0f : 36.0f));
  u32 per_frame = s->granules * EK_MP3_LINES, side = ek_mp3_side_bytes(s);
  u32 frames = (u32)((count + EK_MP3_DELAY + 529u + per_frame - 1u) / per_frame);
  u32 padding = (u32)((u64)frames * per_frame - count - EK_MP3_DELAY);
  typedef struct { u8 head[36]; u32 room, at; } ek_mp3_frame_t;
  ek_mp3_frame_t *list = EK_PUSH_ARRAY(scratch, ek_mp3_frame_t, frames);
  u32 most = ek_mp3_frame_bytes(s, desc->vbr ? 14u : index, 1);
  u8 *data = list ? ek_arena_push(scratch, ((u64)frames + 4u) * most, 16) : NULL; // every frame's data, end to end
  u32 *ends = data ? EK_PUSH_ARRAY(scratch, u32, frames) : NULL;
  if (!ends) {
    ek_temp_end(temp);
    return (sp_mem_slice_t){0};
  }
  // The filter bank is a granule ahead.
  for (u32 ch = 0; ch < channels; ch++) {
    f32 in[EK_MP3_LINES];
    ek_mp3_take(pcm, count, channels, ch, 0, in);
    ek_mp3_analyse(s, ch, in, s->sub[ch][2]);
    if (ek_mp3_attack(s, ch, s->sub[ch][2])) s->early = true;
  }
  const u32 most_begin = s->mpeg1 ? 511u : 255u;
  u64 room_at = 0, data_at = 0, total = 0; // bytes: of the frames' room so far, of data written
  u32 carry = 0;
  for (u32 f = 0; f < frames; f++) {
    for (u32 gr = 0; gr < s->granules; gr++) ek_mp3_granule(s, gr, pcm, count, (u64)f * s->granules + gr, quality);
    bool ms = ek_mp3_choose_ms(s);
    u32 wants = 0;
    for (u32 gr = 0; gr < s->granules; gr++) {
      for (u32 ch = 0; ch < channels; ch++) {
        ek_mp3_channel_t *c = &s->work[gr][ch];
        for (u32 i = 0; i < EK_MP3_LINES; i++) {
          f32 a = ek_absf(c->x[i]);
          c->x34[i] = ek_sqrtf(a * ek_sqrtf(a));
        }
        ek_mp3_find_gains(s, c);
        c->demand = EK_MIN(ek_mp3_code(s, c, 0, &s->coded[gr][ch]), 4095u);
        wants += c->demand;
      }
    }
    // The frame's size. Constant rates pad now and then, so the average comes out exact.
    u32 waiting = (u32)(room_at - data_at); // reservoir, bytes
    u32 k = index, pad = 0;
    if (desc->vbr) {
      k = 1;
      while (k < 14u && (ek_mp3_frame_bytes(s, k, 0) - 4u - side + waiting) * 8u < wants + 64u) k++;
      while (ek_mp3_frame_bytes(s, k, 0) < 4u + side + 1u) k++;
    } else {
      carry += (s->mpeg1 ? 144000u : 72000u) * ek_mp3_kbps[s->mpeg1][k] % s->rate;
      pad = carry >= s->rate;
      if (pad) carry -= s->rate;
    }
    u32 room = ek_mp3_frame_bytes(s, k, pad) - 4u - side;
    u32 have = (room + waiting) * 8u, floor_bits = have > most_begin * 8u ? have - most_begin * 8u : 0u;
    u32 target = wants <= room * 8u ? EK_MAX(wants, floor_bits) : EK_MIN(wants, EK_MIN(have, room * 8u + waiting * 6u));
    if (desc->vbr) target = EK_MIN(wants, have);
    ek_mp3_bits_t w = { data + data_at, 0 };
    u32 left = EK_MIN(target, have), still = wants;
    for (u32 gr = 0; gr < s->granules; gr++) {
      for (u32 ch = 0; ch < channels; ch++) {
        const ek_mp3_channel_t *c = &s->work[gr][ch];
        u32 share = still ? (u32)((u64)left * c->demand / still) : left;
        ek_mp3_granule_t *g = &s->coded[gr][ch];
        if (share != c->demand || c->demand == 4095u) ek_mp3_fit(s, c, EK_MIN(share, 4095u), -80, g);
        else ek_mp3_code(s, c, 0, g);
        left -= EK_MIN(g->bits, left);
        still -= c->demand;
        ek_mp3_put_granule(s, g, &w);
      }
    }
    ek_mp3_frame_t *fr = &list[f];
    ek_mp3_put_header(s, fr->head, k, pad, ms);
    ek_mp3_put_side(s, fr->head + 4, waiting);
    fr->room = room;
    data_at += (w.at + 7u) / 8u;
    room_at += room;
    if (room_at - data_at > most_begin) data_at = room_at - most_begin; // more than may wait: filler
    total += 4u + side + room;
    ends[f] = (u32)EK_MIN(total, (u64)UINT32_MAX);
  }
  // The file: the tag's frame (the smallest rate it fits), then each frame's head and its share of the data.
  u32 tag_index = desc->vbr ? 1u : index;
  while (ek_mp3_frame_bytes(s, tag_index, 0) < 4u + side + 156u) tag_index++;
  u32 tag = ek_mp3_frame_bytes(s, tag_index, 0);
  u8 *out = ek_arena_push(arena, tag + total, 16);
  u64 at = tag, from = 0;
  for (u32 f = 0; out && f < frames; f++) {
    EK_MEM_COPY(out + at, list[f].head, 4u + side);
    EK_MEM_COPY(out + at + 4u + side, data + from, list[f].room);
    at += 4u + side + list[f].room;
    from += list[f].room;
  }
  if (out) ek_mp3_tag(s, out, tag_index, desc->vbr, frames, tag + total, ends, padding);
  ek_temp_end(temp);
  return (sp_mem_slice_t){ .data = out, .len = out ? tag + total : 0u };
}
