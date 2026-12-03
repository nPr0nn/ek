// The dr_mp3 adapter (ek_audio.h): the only file that includes it. Decoding
// from memory, it allocates nothing; the allocation macros it would otherwise
// call are stubs. No SIMD: the same samples on every platform, which replays
// rely on (its SSE paths round differently from the plain ones wasm gets).

#define DR_MP3_NO_STDIO
#define DR_MP3_NO_WCHAR
#define DR_MP3_NO_SIMD
#include "dr/dr_mp3.h"

_Static_assert(sizeof(drmp3) + 16u <= EK_AUDIO_DECODER_MEMORY, "a streamed MP3 voice's decoder fits its block");
_Static_assert(sizeof(drmp3) <= EK_MP3_MEMORY, "EK_MP3_MEMORY holds a decoder");
_Static_assert(sizeof(drmp3_seek_point) <= sizeof(ek_mp3_seek_t), "ek_mp3_seek_t holds a seek point");
_Static_assert(_Alignof(drmp3_seek_point) <= _Alignof(ek_mp3_seek_t), "and is aligned for one");

// An MPEG audio frame header (4 bytes): valid, and its frame's length with padding (0: free format). The arithmetic
// of dr_mp3's (public domain) private header helpers.
static bool ek_mp3_header_valid(const u8 *h) {
  return h[0] == 0xFF && ((h[1] & 0xF0) == 0xF0 || (h[1] & 0xFE) == 0xE2) && ((h[1] >> 1) & 3) != 0 && (h[2] >> 4) != 15 &&
         ((h[2] >> 2) & 3) != 3;
}

static s32 ek_mp3_header_frame_bytes(const u8 *h) {
  static const u8 halfrate[2][3][15] = {
    { { 0, 4, 8, 12, 16, 20, 24, 28, 32, 40, 48, 56, 64, 72, 80 }, { 0, 4, 8, 12, 16, 20, 24, 28, 32, 40, 48, 56, 64, 72, 80 },
      { 0, 16, 24, 28, 32, 40, 48, 56, 64, 72, 80, 88, 96, 112, 128 } },
    { { 0, 16, 20, 24, 28, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160 }, { 0, 16, 24, 28, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192 },
      { 0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224 } },
  };
  static const u32 hz[3] = { 44100, 48000, 32000 };
  bool mpeg1 = (h[1] & 0x8) != 0, layer1 = (h[1] & 6) == 6;
  u32 kbps = 2u * halfrate[mpeg1 ? 1 : 0][((h[1] >> 1) & 3) - 1][h[2] >> 4];
  u32 rate = hz[(h[2] >> 2) & 3] >> (mpeg1 ? 0 : 1) >> ((h[1] & 0x10) ? 0 : 1);
  u32 samples = layer1 ? 384u : (1152u >> ((h[1] & 14) == 2 ? 1 : 0));
  s32 bytes = (s32)(samples * kbps * 125u / rate);
  if (layer1) bytes &= ~3;
  s32 padding = (h[2] & 0x2) ? (layer1 ? 4 : 1) : 0;
  return bytes + padding;
}

bool ek_mp3_is(sp_mem_slice_t f) {
  if (f.len >= 10 && EK_MEM_EQ(f.data, "ID3", 3)) return true;
  // No tag: a frame header, and another where that frame ends.
  for (u32 at = 0, k = 0; k < 2u; k++) {
    if (f.len < (u64)at + 4u || !ek_mp3_header_valid(f.data + at)) return k > 0 && f.len == at; // one frame, alone
    s32 bytes = ek_mp3_header_frame_bytes(f.data + at);
    if (bytes <= 4) return false;
    at += (u32)bytes;
  }
  return true;
}

void *ek_mp3_open(sp_mem_slice_t file, const ek_mp3_table_t *table, void *mem) {
  drmp3 *d = mem;
  if (!file.len || !d || !drmp3_init_memory(d, file.data, (size_t)file.len, NULL)) return NULL;
  if (table && table->count) drmp3_bind_seek_table(d, table->count, (drmp3_seek_point *)(void *)table->points);
  return d;
}

ek_err_t ek_mp3_info(ek_arena_t *scratch, sp_mem_slice_t file, ek_audio_info_t *info) {
  *info = (ek_audio_info_t){0};
  ek_temp_t temp = ek_temp_begin(scratch);
  drmp3 *d = ek_mp3_open(file, NULL, ek_arena_push(scratch, EK_MP3_MEMORY, 16));
  if (d) {
    u64 frames = drmp3_get_pcm_frame_count(d);
    if (frames && d->channels && d->sampleRate) *info = (ek_audio_info_t){ .channels = EK_MIN(d->channels, 2u), .rate = d->sampleRate, .frames = frames };
  }
  ek_temp_end(temp);
  return info->frames ? EK_OK : EK_ERR_INVALID_DATA;
}

ek_mp3_table_t ek_mp3_seek_table(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, u32 count) {
  ek_mp3_table_t t = { .points = EK_PUSH_ARRAY(arena, ek_mp3_seek_t, EK_MAX(count, 1u)), .count = count };
  ek_temp_t temp = ek_temp_begin(scratch);
  drmp3 *d = ek_mp3_open(file, NULL, ek_arena_push(scratch, EK_MP3_MEMORY, 16));
  drmp3_uint32 n = count;
  if (!t.points || !count || !d || !drmp3_calculate_seek_points(d, &n, (drmp3_seek_point *)(void *)t.points)) n = 0;
  t.count = n;
  ek_temp_end(temp);
  return t;
}

u32 ek_mp3_read(void *mp3, s16 *out, u32 frames) {
  return (u32)drmp3_read_pcm_frames_s16(mp3, frames, out);
}

bool ek_mp3_seek(void *mp3, u64 frame) {
  return drmp3_seek_to_pcm_frame(mp3, frame) != 0;
}
