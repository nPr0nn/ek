// The qoa.h adapter (ek_audio.h): the only file that includes it. We use its
// frame API, which never allocates; QOA_MALLOC is a stub that is never reached.

#define QOA_IMPLEMENTATION
#define QOA_NO_STDIO
#define QOA_MALLOC(sz) ((void)(sz), (void *)0)
#define QOA_FREE(p)    ((void)(p))
#include "qo/qoa.h"

_Static_assert(QOA_FRAME_LEN == EK_QOA_FRAME, "QOA frame length");

ek_err_t ek_qoa_info(sp_mem_slice_t file, ek_audio_info_t *info) {
  *info = (ek_audio_info_t){0};
  if (file.len < QOA_MIN_FILESIZE || file.len > 0x7FFFFFFFu) return EK_ERR_INVALID_DATA;
  qoa_desc desc = {0};
  if (!qoa_decode_header(file.data, (int)file.len, &desc)) return EK_ERR_INVALID_DATA;
  if (!desc.channels || !desc.samplerate || !desc.samples) return EK_ERR_INVALID_DATA;
  if (desc.channels > 2) return EK_ERR_UNSUPPORTED;
  *info = (ek_audio_info_t){ .channels = desc.channels, .rate = desc.samplerate, .frames = desc.samples };
  return EK_OK;
}

u32 ek_qoa_frame_count(const ek_audio_info_t *info) {
  return (u32)((info->frames + EK_QOA_FRAME - 1) / EK_QOA_FRAME);
}

ek_err_t ek_qoa_decode_frames(sp_mem_slice_t file, const ek_audio_info_t *info, u32 first, u32 count, s16 *out) {
  // Every frame but the last is full (256 slices per channel), so frame i
  // starts at a fixed offset after the 8-byte file header.
  u64 frame_size = QOA_FRAME_SIZE(info->channels, QOA_SLICES_PER_FRAME);
  qoa_desc desc = { .channels = info->channels, .samplerate = info->rate, .samples = (unsigned)info->frames };
  for (u32 f = first; f < first + count; f++) {
    u64 offset = 8 + (u64)f * frame_size;
    if (offset >= file.len) return EK_ERR_INVALID_DATA;
    u64 size = EK_MIN(frame_size, file.len - offset);
    unsigned len = 0;
    if (!qoa_decode_frame(file.data + offset, (unsigned)size, &desc, out + (u64)(f - first) * EK_QOA_FRAME * info->channels,
                          &len)) {
      return EK_ERR_INVALID_DATA;
    }
    u64 expect = EK_MIN((u64)EK_QOA_FRAME, info->frames - (u64)f * EK_QOA_FRAME);
    if (len != expect) return EK_ERR_INVALID_DATA;
  }
  return EK_OK;
}

sp_mem_slice_t ek_qoa_encode(ek_arena_t *arena, const s16 *frames, u64 count, u32 channels, u32 rate) {
  if (!count || count > 0xFFFFFFFFu || !channels || channels > 2 || !rate || rate > 0xFFFFFFu) return (sp_mem_slice_t){0};
  qoa_desc desc = { .channels = channels, .samplerate = rate, .samples = (unsigned)count };
  u64 frame_count = (count + EK_QOA_FRAME - 1) / EK_QOA_FRAME;
  u64 bytes = 8 + frame_count * QOA_FRAME_SIZE(channels, QOA_SLICES_PER_FRAME);
  u8 *out = ek_arena_push(arena, bytes, 16);
  if (!out) return (sp_mem_slice_t){0};
  for (u32 c = 0; c < channels; c++) { // qoa_encode's starting state: weights {0, 0, -1, 2}, no history
    desc.lms[c] = (qoa_lms_t){ .weights = { 0, 0, -(1 << 13), 1 << 14 } };
  }
  u64 p = qoa_encode_header(&desc, out);
  for (u64 i = 0; i < count; i += EK_QOA_FRAME) {
    u32 len = (u32)EK_MIN((u64)EK_QOA_FRAME, count - i);
    p += qoa_encode_frame(frames + i * channels, &desc, len, out + p);
  }
  return (sp_mem_slice_t){ .data = out, .len = p };
}
