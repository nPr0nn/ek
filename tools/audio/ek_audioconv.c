// Audio conversion through the engine's own decoders and encoders, until
// ek_cook does this for asset folders:
//
//   out/tools/ek_audioconv in.(wav|qoa|ogg|mp3) out.(qoa|wav|mp3) [kbps[v]]
//
// QOA is the format to ship: a fifth of 16-bit PCM, decoded in parallel at
// load and cheaply while streaming. More than two channels are folded to stereo.
#define EK_BASE_ONLY
#include "ek_engine.c"

int main(int argc, char **argv) {
  if (argc != 3 && argc != 4) {
    EK_LOG(EK_LOG_ERROR, "audioconv", "usage: ek_audioconv in.(wav|qoa|ogg|mp3) out.(qoa|wav|mp3) [kbps, with a v after it for a variable rate]");
    return 2;
  }
  ek_arena_t *arena = ek_arena_create(EK_GB(4));
  sp_str_t in = sp_cstr_as_str(argv[1]), out = sp_cstr_as_str(argv[2]);
  sp_mem_slice_t file;
  ek_err_t err = ek_platform_file_read(NULL, arena, in, &file);
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "audioconv", "{}: {}", sp_fmt_str(in), sp_fmt_cstr(ek_err_name(err)));
    return 1;
  }
  ek_audio_info_t info = {0};
  s16 *pcm = NULL;
  if (file.len >= 4 && EK_MEM_EQ(file.data, "qoaf", 4)) {
    err = ek_qoa_info(file, &info);
    if (err == EK_OK) {
      pcm = ek_arena_push(arena, (u64)ek_qoa_frame_count(&info) * EK_QOA_FRAME * info.channels * sizeof(s16), 16);
      err = ek_qoa_decode_frames(file, &info, 0, ek_qoa_frame_count(&info), pcm);
    }
  } else if (file.len >= 4 && EK_MEM_EQ(file.data, "OggS", 4)) {
    u32 memory = 0;
    err = ek_vorbis_info(file, arena, &info, &memory);
    void *v = err == EK_OK ? ek_vorbis_open(file, ek_arena_push(arena, memory, 16), memory) : NULL;
    if (v) {
      pcm = ek_arena_push(arena, info.frames * info.channels * sizeof(s16), 16);
      info.frames = ek_vorbis_read(v, pcm, (u32)info.frames, info.channels);
    } else if (err == EK_OK) {
      err = EK_ERR_INVALID_DATA;
    }
  } else if (!(file.len >= 4 && EK_MEM_EQ(file.data, "RIFF", 4)) && ek_mp3_is(file)) {
    err = ek_mp3_info(arena, file, &info);
    void *d = err == EK_OK ? ek_mp3_open(file, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16)) : NULL;
    if (d) {
      pcm = ek_arena_push(arena, info.frames * info.channels * sizeof(s16), 16);
      info.frames = ek_mp3_read(d, pcm, (u32)info.frames);
    }
  } else {
    err = ek_wav_decode(arena, arena, file, &info, &pcm);
  }
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "audioconv", "{}: {}", sp_fmt_str(in), sp_fmt_cstr(ek_err_name(err)));
    return 1;
  }
  ek_audio_encode_t how = { .format = ek_path_has_ext(out, sp_str_lit(".qoa"))   ? EK_AUDIO_FORMAT_QOA
                                      : ek_path_has_ext(out, sp_str_lit(".mp3")) ? EK_AUDIO_FORMAT_MP3
                                                                                  : EK_AUDIO_FORMAT_WAV };
  if (argc == 4) {
    sp_str_t k = sp_cstr_as_str(argv[3]);
    how.vbr = k.len && k.data[k.len - 1u] == 'v';
    if (!sp_parse_u32_ex(sp_str_sub(k, 0, (s32)k.len - (how.vbr ? 1 : 0)), &how.kbps)) {
      EK_LOG(EK_LOG_ERROR, "audioconv", "{}: not a bit rate (like 192, or 192v)", sp_fmt_str(k));
      return 2;
    }
  }
  sp_mem_slice_t encoded = ek_pcm_encode(arena, arena, pcm, info.frames, info.channels, info.rate, &how);
  err = encoded.len ? ek_platform_file_write_atomic(NULL, arena, out, encoded) : EK_ERR_INVALID_DATA;
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "audioconv", "{}: {}", sp_fmt_str(out), sp_fmt_cstr(ek_err_name(err)));
    return 1;
  }
  EK_LOG(EK_LOG_INFO, "audioconv", "{} -> {}: {} frames, {} Hz, {} channels, {} KB -> {} KB", sp_fmt_str(in),
         sp_fmt_str(out), sp_fmt_uint(info.frames), sp_fmt_uint(info.rate), sp_fmt_uint(info.channels),
         sp_fmt_uint(file.len / 1024), sp_fmt_uint(encoded.len / 1024));
  return 0;
}
