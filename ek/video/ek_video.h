#ifndef EK_VIDEO_H
#define EK_VIDEO_H

#include "base/ek_arena.h"
#include "base/ek_math.h"

// Video, the L2 service (docs/plans/video.md): the pieces that turn
// frames and sound into a movie file and back. Pure: no GPU, no OS; the API
// layer reads the frames back and writes the file.
//   - colour: RGBA8 (sRGB) to YUV 4:2:0 (BT.709, limited range), what every player expects
//   - H.264 encoding through minih264e (one adapter file, ek_h264.c)
//   - AAC-LC audio encoding (our own deterministic encoder, ek_aac.c)
//   - an MP4 / QuickTime writer (ISO base media file format, faststart moov-before-mdat)

// ---------------------------------------------------------------------------
// Colour

// Rows [row0, row1) of an RGBA8 or BGRA8 image (stride bytes per row, 0: w * 4)
// into I420 planes (BT.709, limited range): y is w x h, u and v (w + 1) / 2 x
// (h + 1) / 2. Even rows only start a chroma row: give row ranges in pairs.
void ek_video_rgba_to_i420(const u8 *rgba, u32 stride, u32 w, u32 h, u8 *y, u8 *u, u8 *v, u32 row0, u32 row1);
void ek_video_bgra_to_i420(const u8 *bgra, u32 stride, u32 w, u32 h, u8 *y, u8 *u, u8 *v, u32 row0, u32 row1);
// Rows [row0, row1) of I420 planes (BT.601, limited range — MPEG-1) into packed
// RGBA8 (sRGB, alpha 255). Safe to run across lanes on disjoint row ranges.
void ek_video_i420_to_rgba(const u8 *y, u32 y_stride, const u8 *cb, u32 cb_stride, const u8 *cr, u32 cr_stride,
                           u32 w, u32 h, u8 *rgba, u32 row0, u32 row1);

// ---------------------------------------------------------------------------
// H.264 (ek_h264.c over minih264e: constrained baseline profile, P frames, CAVLC)

typedef struct ek_h264 ek_h264_t;

typedef struct {
  u32 width, height;  // even (any even size, including 1920x1080)
  u32 quality;        // 1..100 (a constant quantizer: 100 is 10, 1 is 51); 0 counts as 70
  u32 key_every;      // frames between key frames; 0: two seconds' worth at fps
  f32 fps;            // for key_every's default; 0 counts as 60
  u32 speed;          // 1 (best/slowest) .. 10 (fastest); 0 counts as 5
} ek_h264_desc_t;

// The encoder's memory (a few times a frame) from arena. NULL when the size isn't even or it won't start.
ek_h264_t *ek_h264_create(ek_arena_t *arena, const ek_h264_desc_t *desc);
// One I420 frame (planes as ek_video_rgba_to_i420 makes them): its NAL units
// in Annex B form (start codes), valid until the next call. key: it starts
// with an IDR (and carries the SPS and PPS).
bool ek_h264_encode(ek_h264_t *h, u8 *y, u8 *u, u8 *v, sp_mem_slice_t *out, bool *key);

// ---------------------------------------------------------------------------
// AAC-LC audio encoder (ek_aac.c: our own deterministic MPEG-4 AAC-LC encoder)

#define EK_AAC_FRAME_SAMPLES 1024u

typedef struct ek_aac ek_aac_t;

typedef struct {
  u32 sample_rate; // 48000 (also supports standard MPEG-4 rates)
  u32 channels;    // 1 or 2
  u32 bitrate;     // bits/s; 0: 192000 for stereo, 96000 for mono
} ek_aac_desc_t;

ek_aac_t *ek_aac_create(ek_arena_t *arena, const ek_aac_desc_t *desc);
// Writes MPEG-4 AudioSpecificConfig (2 bytes) into out; returns length (2, or 0 on error).
u32       ek_aac_config(const ek_aac_t *aac, u8 out[8]);
// Encodes one frame of EK_AAC_FRAME_SAMPLES (1024) interleaved s16 PCM frames
// into a raw AAC-LC access unit (valid until the next call).
bool      ek_aac_encode(ek_aac_t *aac, const s16 *pcm, sp_mem_slice_t *out);

// ---------------------------------------------------------------------------
// MP4 / QuickTime files: built in memory (samples appended as they come),
// written faststart (ftyp, moov, mdat) so players and browsers stream immediately.

typedef struct ek_mp4 ek_mp4_t;

typedef enum {
  EK_MP4_AUDIO_NONE = 0,
  EK_MP4_AUDIO_PCM, // 16-bit LE PCM ('sowt', QuickTime .mov)
  EK_MP4_AUDIO_AAC, // AAC-LC raw frames ('mp4a' + 'esds', .mp4 and .mov)
} ek_mp4_audio_codec_t;

typedef struct {
  bool quicktime;                    // .mov vs .mp4
  u32 width, height;
  u32 audio_rate;                    // 0: no sound track
  u32 audio_channels;                // 1 or 2
  ek_mp4_audio_codec_t audio_codec;  // 0: PCM when quicktime && audio_rate, else AAC when audio_rate
  u8 aac_config[8];                  // AudioSpecificConfig for EK_MP4_AUDIO_AAC
  u32 aac_config_len;
  u32 aac_delay;                     // priming samples to skip via edts/elst (e.g. 1024 for AAC-LC)
} ek_mp4_desc_t;

// A writer whose data lives in its own non-chaining arenas (desktop).
ek_mp4_t *ek_mp4_create(const ek_mp4_desc_t *desc);
void      ek_mp4_destroy(ek_mp4_t *m);
// A frame of H.264 (Annex B, from ek_h264_encode) shown for seconds.
bool      ek_mp4_video(ek_mp4_t *m, sp_mem_slice_t annex_b, f64 seconds, bool key);
// Uncompressed interleaved s16 PCM sound (EK_MP4_AUDIO_PCM).
bool      ek_mp4_audio(ek_mp4_t *m, const s16 *pcm, u64 frames);
// One coded AAC-LC access unit covering `samples` PCM frames (EK_MP4_AUDIO_AAC).
bool      ek_mp4_audio_aac(ek_mp4_t *m, sp_mem_slice_t aac_frame, u32 samples);
// The whole file, in order (ftyp, moov, mdat), through write; false if write
// fails or there is no video frame / parameter sets.
typedef bool ek_mp4_write_fn(void *user, const void *data, u64 len);
bool      ek_mp4_finish(ek_mp4_t *m, ek_mp4_write_fn *write, void *user);
u64       ek_mp4_video_frames(const ek_mp4_t *m);

// ---------------------------------------------------------------------------
// MPEG-1 + MP2 playback decoder (ek_mpeg1.c over vendored pl_mpeg.h)

typedef struct ek_mpeg1 ek_mpeg1_t;

typedef struct {
  u32 width, height;
  f64 fps;
  f64 duration;     // seconds (0 if unknown)
  u32 audio_rate;   // 0 if no audio track
  bool has_video;
  bool has_audio;
} ek_mpeg1_info_t;

typedef struct {
  const u8 *y, *cb, *cr;
  u32 y_stride, cb_stride, cr_stride;
  u32 width, height;
  f64 pts; // presentation timestamp, seconds
} ek_mpeg1_frame_t;

#define EK_MPEG1_AUDIO_SAMPLES 1152u

typedef struct {
  const f32 *interleaved; // EK_MPEG1_AUDIO_SAMPLES stereo f32 frames
  u32 count;
  f64 pts;
} ek_mpeg1_audio_t;

// Opens an MPEG-PS (.mpg) buffer held in memory (caller keeps `bytes` alive
// until ek_mpeg1_destroy). Allocates exclusively from its own arena.
ek_mpeg1_t     *ek_mpeg1_open(sp_mem_slice_t bytes);
void            ek_mpeg1_destroy(ek_mpeg1_t *m);
ek_mpeg1_info_t ek_mpeg1_info(const ek_mpeg1_t *m);
void            ek_mpeg1_set_loop(ek_mpeg1_t *m, bool loop);
bool            ek_mpeg1_has_ended(const ek_mpeg1_t *m);
void            ek_mpeg1_rewind(ek_mpeg1_t *m);
bool            ek_mpeg1_seek(ek_mpeg1_t *m, f64 seconds, bool exact);
// Decodes the next video or audio frame; pointers stay valid until the next call.
bool            ek_mpeg1_decode_video(ek_mpeg1_t *m, ek_mpeg1_frame_t *out);
bool            ek_mpeg1_decode_audio(ek_mpeg1_t *m, ek_mpeg1_audio_t *out);

#endif
