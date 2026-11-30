// The dr_wav adapter (ek_audio.h): the only file that includes it. dr_wav
// takes allocation callbacks with a user pointer, so its memory comes from
// the caller's scratch arena with no global; its own malloc macros are
// stubs that are never reached.

#define EK_WAV_HEADER 16u // each block starts with its size, so realloc knows how much to copy

static void *ek_wav_malloc(size_t size, void *user) {
  u8 *block = ek_arena_push((ek_arena_t *)user, (u64)size + EK_WAV_HEADER, 16);
  if (!block) return NULL;
  u64 n = (u64)size;
  EK_MEM_COPY(block, &n, sizeof(n));
  return block + EK_WAV_HEADER;
}

static void *ek_wav_realloc(void *p, size_t size, void *user) {
  if (!p) return ek_wav_malloc(size, user);
  u64 old = 0;
  EK_MEM_COPY(&old, (u8 *)p - EK_WAV_HEADER, sizeof(old));
  if ((u64)size <= old) return p;
  void *grown = ek_wav_malloc(size, user);
  if (grown) EK_MEM_COPY(grown, p, old);
  return grown;
}

static void ek_wav_free(void *p, void *user) {
  (void)p;
  (void)user; // the arena's scope ends with the call
}

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#define DR_WAV_NO_WCHAR
#define DRWAV_API static
#define DRWAV_PRIVATE static
#define DRWAV_ASSERT(x)      EK_ASSERT(x)
#define DRWAV_MALLOC(sz)     ((void)(sz), (void *)0) // unused: every call passes the callbacks above
#define DRWAV_REALLOC(p, sz) ((void)(p), (void)(sz), (void *)0)
#define DRWAV_FREE(p)        ((void)(p))
#define DRWAV_COPY_MEMORY(dst, src, sz) EK_MEM_COPY((dst), (src), (sz))
#define DRWAV_ZERO_MEMORY(p, sz)        EK_MEM_ZERO((p), (sz))
#include "dr/dr_wav.h"

ek_err_t ek_wav_decode(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_audio_info_t *info, s16 **pcm) {
  *info = (ek_audio_info_t){0};
  *pcm = NULL;
  drwav_allocation_callbacks cb = { .pUserData = scratch, .onMalloc = ek_wav_malloc, .onRealloc = ek_wav_realloc,
                                    .onFree = ek_wav_free };
  drwav wav;
  if (!drwav_init_memory(&wav, file.data, (size_t)file.len, &cb)) return EK_ERR_INVALID_DATA;
  u32 channels = wav.channels;
  u64 frames = wav.totalPCMFrameCount;
  ek_err_t err = EK_OK;
  u32 out_ch = EK_MIN(channels, 2u);
  u64 bytes;
  s16 *out = NULL;
  if (!channels || !wav.sampleRate || !frames) {
    err = EK_ERR_INVALID_DATA;
  } else if (!ek_mul_ok(frames, (u64)out_ch * sizeof(s16), &bytes) || !(out = ek_arena_push(arena, bytes, 16))) {
    err = EK_ERR_OUT_OF_MEMORY;
  } else if (channels <= 2) {
    frames = drwav_read_pcm_frames_s16(&wav, frames, out);
  } else {
    // More than stereo: front left and right, with the centre (third channel) at -3 dB in both.
    enum { CHUNK = 1024 };
    s16 *chunk = ek_arena_push(scratch, (u64)CHUNK * channels * sizeof(s16), 16);
    u64 done = 0;
    while (chunk && done < frames) {
      u64 n = drwav_read_pcm_frames_s16(&wav, EK_MIN((u64)CHUNK, frames - done), chunk);
      if (!n) break;
      for (u64 i = 0; i < n; i++) {
        const s16 *f = chunk + i * channels;
        f32 c = (f32)f[2] * 0.70710678f;
        out[(done + i) * 2] = (s16)EK_CLAMP((f32)f[0] + c, -32768.0f, 32767.0f);
        out[(done + i) * 2 + 1] = (s16)EK_CLAMP((f32)f[1] + c, -32768.0f, 32767.0f);
      }
      done += n;
    }
    frames = done;
    if (!chunk) err = EK_ERR_OUT_OF_MEMORY;
  }
  if (err == EK_OK && !frames) err = EK_ERR_INVALID_DATA;
  if (err == EK_OK) {
    *info = (ek_audio_info_t){ .channels = out_ch, .rate = wav.sampleRate, .frames = frames };
    *pcm = out;
  }
  drwav_uninit(&wav);
  return err;
}

static void ek_wav_put(u8 *p, u32 v, u32 bytes) {
  for (u32 i = 0; i < bytes; i++) p[i] = (u8)(v >> (8 * i));
}

sp_mem_slice_t ek_wav_encode(ek_arena_t *arena, const s16 *frames, u64 count, u32 channels, u32 rate) {
  u64 data = 0;
  if (!channels || !ek_mul_ok(count, (u64)channels * 2u, &data) || data > 0xFFFFFFFFu - 44u) return (sp_mem_slice_t){0};
  u8 *p = ek_arena_push(arena, 44 + data, 16);
  if (!p) return (sp_mem_slice_t){0};
  EK_MEM_COPY(p, "RIFF", 4);
  ek_wav_put(p + 4, (u32)(36 + data), 4);
  EK_MEM_COPY(p + 8, "WAVEfmt ", 8);
  ek_wav_put(p + 16, 16, 4);              // fmt chunk size
  ek_wav_put(p + 20, 1, 2);               // PCM
  ek_wav_put(p + 22, channels, 2);
  ek_wav_put(p + 24, rate, 4);
  ek_wav_put(p + 28, rate * channels * 2, 4); // bytes per second
  ek_wav_put(p + 32, channels * 2, 2);    // block align
  ek_wav_put(p + 34, 16, 2);              // bits
  EK_MEM_COPY(p + 36, "data", 4);
  ek_wav_put(p + 40, (u32)data, 4);
  for (u64 i = 0; i < count * channels; i++) ek_wav_put(p + 44 + i * 2, (u16)frames[i], 2); // little-endian everywhere
  return (sp_mem_slice_t){ .data = p, .len = 44 + data };
}
