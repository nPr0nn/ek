// The stb_vorbis adapter (ek_audio.h): the only file that includes it.
// Every decoder gets stb_vorbis's allocation buffer, so it allocates only
// from that block: the malloc, free and alloca it would otherwise call are
// stubs here, never reached.

#include <stdlib.h>
#include <string.h>
#include <math.h>
#undef alloca // <stdlib.h> may define it
#define malloc(sz)  ((void)(sz), (void *)0)
#define free(p)     ((void)(p))
#define alloca(sz)  ((void)(sz), (void *)0)
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb/stb_vorbis.h"
// stb_vorbis leaves one-letter macros behind (its channel tables): out of the unity build.
#undef L
#undef C
#undef R
#undef PLAYBACK_MONO
#undef PLAYBACK_LEFT
#undef PLAYBACK_RIGHT
#undef malloc
#undef free
#undef alloca
#undef CHECK // stb_vorbis's own; tests have one

void *ek_vorbis_open(sp_mem_slice_t file, void *mem, u32 mem_size) {
  if (!file.len || file.len > 0x7FFFFFFFu || !mem) return NULL;
  stb_vorbis_alloc alloc = { .alloc_buffer = mem, .alloc_buffer_length_in_bytes = (int)mem_size };
  int error = 0;
  return stb_vorbis_open_memory(file.data, (int)file.len, &error, &alloc);
}

ek_err_t ek_vorbis_info(sp_mem_slice_t file, ek_arena_t *scratch, ek_audio_info_t *info, u32 *memory) {
  *info = (ek_audio_info_t){0};
  *memory = 0;
  // Open once in a generous block to learn what a decoder really needs.
  u32 probe = (u32)EK_MB(4);
  void *mem = ek_arena_push(scratch, probe, 16);
  stb_vorbis *v = ek_vorbis_open(file, mem, probe);
  if (!v) return EK_ERR_INVALID_DATA;
  stb_vorbis_info vi = stb_vorbis_get_info(v);
  u64 frames = stb_vorbis_stream_length_in_samples(v);
  if (!vi.channels || !vi.sample_rate || !frames) return EK_ERR_INVALID_DATA;
  *info = (ek_audio_info_t){ .channels = EK_MIN((u32)vi.channels, 2u), .rate = vi.sample_rate, .frames = frames };
  // Setup memory stays; temporary memory comes from the block's other end.
  u32 temp = (u32)EK_MAX(vi.setup_temp_memory_required, vi.temp_memory_required);
  *memory = (u32)vi.setup_memory_required + temp + (u32)EK_KB(4);
  return EK_OK;
}

u32 ek_vorbis_read(void *vorbis, s16 *out, u32 frames, u32 channels) {
  u32 got = 0;
  while (got < frames) {
    int n = stb_vorbis_get_samples_short_interleaved(vorbis, (int)channels, out + (u64)got * channels,
                                                     (int)((frames - got) * channels));
    if (n <= 0) break;
    got += (u32)n;
  }
  return got;
}

bool ek_vorbis_seek(void *vorbis, u64 frame) {
  if (!frame) return stb_vorbis_seek_start(vorbis) != 0;
  return frame <= 0xFFFFFFFFu && stb_vorbis_seek(vorbis, (unsigned)frame) != 0;
}
