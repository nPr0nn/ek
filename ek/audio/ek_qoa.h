#ifndef EK_QOA_H
#define EK_QOA_H

#include "base/ek_base.h"
#include "base/ek_arena.h"

// QOA, the "Quite OK Audio" format (qoaformat.org): lossy 16-bit PCM at 3.2
// bits a sample, 1 to 8 channels, 1 to 16 777 215 Hz. Ours, pure (L2): written
// from the specification, byte for byte what the reference encoder writes and
// sample for sample what its decoder reads, but bounds-checked on every read,
// free of undefined behaviour on hostile files, and able to read streaming
// files (a file header of 0 samples) as well.
//
// A file is an 8-byte header ("qoaf", samples per channel) and frames. A frame
// is an 8-byte header (channels, rate, samples, size), each channel's 16-byte
// LMS state, then slices of 20 samples, 8 bytes each, interleaved by channel.
// Every frame but the last holds EK_QOA_FRAME samples per channel, so frames
// sit at fixed offsets and decode on their own: on any lane, from any frame.
// All values are big-endian.

#define EK_QOA_SLICE_LEN       20u
#define EK_QOA_SLICES_PER_FRAME 256u
#define EK_QOA_FRAME           5120u // samples per channel in a full frame (EK_QOA_SLICES_PER_FRAME * EK_QOA_SLICE_LEN)
#define EK_QOA_MAX_CHANNELS    8u
#define EK_QOA_MAX_RATE        0xFFFFFFu
#define EK_QOA_HEADER_SIZE     8u  // the file header
#define EK_QOA_MIN_FILE_SIZE   16u // the file header and one frame header
// Bytes of a frame of `slices` slices per channel.
#define EK_QOA_FRAME_SIZE(channels, slices) (8u + 16u * (u64)(channels) + 8u * (u64)(slices) * (u64)(channels))

// A channel's predictor: the last 4 samples (most recent last) and their weights.
typedef struct {
  s32 history[4];
  s32 weights[4];
} ek_qoa_lms_t;

// A stream being encoded or decoded. samples is per channel; 0 marks a
// streaming file, whose frames may change channels and rate.
typedef struct {
  u32 channels;
  u32 rate;
  u32 samples;
  ek_qoa_lms_t lms[EK_QOA_MAX_CHANNELS];
} ek_qoa_desc_t;

// One frame's header.
typedef struct {
  u32 channels;
  u32 rate;
  u32 samples; // per channel, 1 to EK_QOA_FRAME
  u32 size;    // bytes, header included
} ek_qoa_frame_t;

// Whole files. ek_qoa_encode returns the file in arena (empty on bad arguments
// or no memory). ek_qoa_decode puts the samples, interleaved, in arena and
// fills desc (desc->samples: the samples per channel decoded, streaming files
// included). A streaming file whose frames change channels or rate decodes
// frame by frame only: EK_ERR_UNSUPPORTED here.
sp_mem_slice_t ek_qoa_encode(ek_arena_t *arena, const s16 *samples, u64 count, u32 channels, u32 rate);
ek_err_t       ek_qoa_decode(ek_arena_t *arena, sp_mem_slice_t file, ek_qoa_desc_t *desc, s16 **samples);

// Frame by frame (streaming, seeking). Encoding: set channels, rate and samples
// (0 for a stream of unknown length), call ek_qoa_encode_start, write the
// header, then frames of up to EK_QOA_FRAME samples per channel (all but the
// last full). Each call returns the bytes written to out, 0 if out_cap is short
// or the arguments are wrong.
void ek_qoa_encode_start(ek_qoa_desc_t *desc);
u64  ek_qoa_encode_header(const ek_qoa_desc_t *desc, u8 *out, u64 out_cap);
u64  ek_qoa_encode_frame(ek_qoa_desc_t *desc, const s16 *samples, u32 count, u8 *out, u64 out_cap);
u64  ek_qoa_max_frame_size(u32 channels);

// Decoding: ek_qoa_decode_header reads the file header and the first frame's
// (channels and rate); the first frame starts EK_QOA_HEADER_SIZE bytes in.
// ek_qoa_read_frame_header checks a frame's header against itself and the
// bytes there. ek_qoa_decode_frame decodes the frame at the start of bytes into
// out (frame->samples * frame->channels samples, interleaved; out_cap counts
// samples) and leaves the next frame frame->size bytes on. In a file with a
// sample count, every frame must match desc's channels and rate; in a stream,
// desc takes the frame's.
ek_err_t ek_qoa_decode_header(sp_mem_slice_t file, ek_qoa_desc_t *desc);
ek_err_t ek_qoa_read_frame_header(sp_mem_slice_t bytes, ek_qoa_frame_t *frame);
ek_err_t ek_qoa_decode_frame(ek_qoa_desc_t *desc, sp_mem_slice_t bytes, s16 *out, u64 out_cap, ek_qoa_frame_t *frame);

#endif
