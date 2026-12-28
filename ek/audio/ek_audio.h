#ifndef EK_AUDIO_H
#define EK_AUDIO_H

#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_math.h"
#include "audio/ek_qoa.h"

// Audio (L2): the mixer, sounds and decoders. Pure: no OS calls, so tests mix
// offline and replays mix the same samples.
//
// Two timelines meet here. Lane 0 (the game) writes commands into the
// mixer's ring and reads its status; the audio thread renders: it applies
// the commands queued so far, mixes, and publishes the status. Nothing else
// is shared, and neither side ever waits for the other.

#define EK_MIXER_VOICES       256u  // voices playing at once
#define EK_MIXER_BUSES        32u   // bus 0 is the master
#define EK_MIXER_DECODERS     8u    // voices decoding a streamed sound as they play
#define EK_MIXER_STREAMS      16u   // rings the game pushes PCM into
#define EK_MIXER_BLOCK        512u  // frames mixed in one pass
#define EK_MIXER_WINDOW       1024u // a voice's source window, frames
#define EK_MIXER_COMMANDS     2048u // the command ring; a power of two
#define EK_MIXER_MAX_STEP     64.0f // pitch times rate ratio, at most
#define EK_MIXER_DECLICK      0.005f // seconds: stops, pauses and parameter changes ramp over this
#define EK_AUDIO_DECODER_MEMORY EK_KB(256) // a streamed Vorbis or MP3 voice's decoder memory

// Every callback the audio thread runs: count stereo frames, interleaved, in
// place (a generator gets zeros to fill). It runs on the audio thread: no
// engine calls, no locks, no waiting.
typedef void ek_audio_fn_t(void *user, f32 *frames, u32 count, u32 rate);

// ---------------------------------------------------------------------------
// Sounds: immutable once a play command names them.

typedef enum {
  EK_AUDIO_PCM16 = 0, // decoded: pcm holds the frames
  EK_AUDIO_QOA,       // streamed: file holds a QOA file, decoded while playing
  EK_AUDIO_VORBIS,    // streamed: file holds an Ogg Vorbis file
  EK_AUDIO_MP3,       // streamed: file holds an MP3 file
} ek_audio_codec_t;

typedef struct {
  u32 channels; // 1 or 2 (more are downmixed to stereo)
  u32 rate;
  u64 frames;
} ek_audio_info_t;

// Where an MP3's frames are, for seeks (dr_mp3's seek points).
typedef struct { u64 words[3]; } ek_mp3_seek_t;
typedef struct {
  ek_mp3_seek_t *points;
  u32 count;
} ek_mp3_table_t;

typedef struct {
  ek_audio_codec_t codec;
  ek_audio_info_t info;
  const s16 *pcm;      // EK_AUDIO_PCM16: info.frames x info.channels samples
  sp_mem_slice_t file; // QOA, VORBIS, MP3
  ek_mp3_table_t table; // MP3
} ek_audio_sound_t;

// ---------------------------------------------------------------------------
// Decoders (ek_wav.c, ek_vorbis.c: one per vendored library; ek_qoa.c is ours).

// WAV (dr_wav: integer and float PCM, ADPCM, mu-law, A-law), decoded whole
// into arena as s16. scratch: dr_wav's own memory, during the call.
ek_err_t ek_wav_decode(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, ek_audio_info_t *info, s16 **pcm);
// A 16-bit PCM WAV file of frames (channels interleaved), for dumps and tests.
sp_mem_slice_t ek_wav_encode(ek_arena_t *arena, const s16 *frames, u64 count, u32 channels, u32 rate);

// QOA as sounds (the codec: ek_qoa.h). Frames of EK_QOA_FRAME samples per
// channel decode independently, so a range of them decodes on any lane. Up to
// 2 channels (the mixer's); streaming files too.
ek_err_t ek_qoa_info(sp_mem_slice_t file, ek_audio_info_t *info);
u32      ek_qoa_frame_count(const ek_audio_info_t *info);
// Decodes QOA frames [first, first + count) to out (info->channels samples
// per frame, starting at frame first * EK_QOA_FRAME).
ek_err_t ek_qoa_decode_frames(sp_mem_slice_t file, const ek_audio_info_t *info, u32 first, u32 count, s16 *out);

// Ogg Vorbis (stb_vorbis). mem is the decoder's whole memory: no other
// allocation. ek_vorbis_info says how much a decoder of this file needs.
ek_err_t ek_vorbis_info(sp_mem_slice_t file, ek_arena_t *scratch, ek_audio_info_t *info, u32 *memory);
void    *ek_vorbis_open(sp_mem_slice_t file, void *mem, u32 mem_size); // NULL: not Vorbis, or mem too small
// Frames into out (channels interleaved, 1 or 2; more are downmixed); fewer at the end.
u32      ek_vorbis_read(void *vorbis, s16 *out, u32 frames, u32 channels);
bool     ek_vorbis_seek(void *vorbis, u64 frame);

// MP3 (dr_mp3: layers I to III, MPEG 1, 2 and 2.5). A decoder lives in
// EK_MP3_MEMORY bytes of mem and allocates nothing. The encoder's delay and
// padding are cut when the file says how long they are (a LAME tag).
#define EK_MP3_MEMORY EK_KB(48)
bool           ek_mp3_is(sp_mem_slice_t file); // by its first bytes
ek_err_t       ek_mp3_info(ek_arena_t *scratch, sp_mem_slice_t file, ek_audio_info_t *info);
// At most count points spread over the file: a seek decodes from the nearest one before. Without a table seeks
// decode from the start.
ek_mp3_table_t ek_mp3_seek_table(ek_arena_t *arena, ek_arena_t *scratch, sp_mem_slice_t file, u32 count);
void          *ek_mp3_open(sp_mem_slice_t file, const ek_mp3_table_t *table, void *mem); // table: NULL for none
u32            ek_mp3_read(void *mp3, s16 *out, u32 frames); // channels: the file's
bool           ek_mp3_seek(void *mp3, u64 frame);

// The encoder, ours (ek_mp3_encode.c). Rates: 44.1, 48 and 32 kHz, and their halves and quarters. A constant bit
// rate, or with vbr a quality: each frame takes what it needs (about kbps on average for usual music). The file says
// how much to cut at its ends, so it plays gapless. Empty when it can't (the rate, no memory).
typedef struct {
  u32 kbps; // 0: 192. Constant rates: 32 to 320 (8 to 160 below 32 kHz), the next one up
  bool vbr;
} ek_mp3_desc_t;
sp_mem_slice_t ek_mp3_encode(ek_arena_t *arena, ek_arena_t *scratch, const s16 *frames, u64 count, u32 channels, u32 rate,
                             const ek_mp3_desc_t *desc);

// Samples into a file. MP3 at a rate it doesn't have is resampled (to the next rate up). Empty when it can't.
typedef enum { EK_AUDIO_FORMAT_WAV = 0, EK_AUDIO_FORMAT_QOA, EK_AUDIO_FORMAT_MP3 } ek_audio_format_kind_t;
typedef struct {
  ek_audio_format_kind_t format;
  u32 kbps; // MP3: 0: 192
  bool vbr; // MP3: each frame takes what it needs, about kbps on average
} ek_audio_encode_t;
sp_mem_slice_t ek_pcm_encode(ek_arena_t *arena, ek_arena_t *scratch, const s16 *frames, u64 count, u32 channels, u32 rate,
                             const ek_audio_encode_t *how);

// A streamed sound's decoder, as a voice plays it. Lane 0 prepares it (Vorbis
// opens there: its setup is the slow part), the audio thread reads it.
typedef struct {
  const ek_audio_sound_t *sound;
  u64 next;          // the frame the next read returns
  void *vorbis;      // Vorbis: the open decoder, in mem
  void *mp3;         // MP3: the same
  u8 *mem;           // EK_AUDIO_DECODER_MEMORY
  u32 qoa_frame;     // QOA: the frame in samples (EK_QOA_FRAME + 1: none)
  u32 qoa_have;      // its frames
  s16 *qoa_samples;  // EK_QOA_FRAME x 2
} ek_audio_decoder_t;

bool ek_audio_decoder_start(ek_audio_decoder_t *d, const ek_audio_sound_t *sound); // lane 0; false: can't decode
u32  ek_audio_decoder_read(ek_audio_decoder_t *d, s16 *out, u32 frames); // channels: the sound's; fewer at the end
bool ek_audio_decoder_seek(ek_audio_decoder_t *d, u64 frame);

// ---------------------------------------------------------------------------
// Commands (lane 0 → audio thread).

typedef enum {
  EK_MIX_NOP = 0,
  EK_MIX_PLAY,         // a voice: slot, handle, source, params
  EK_MIX_STOP,         // fades out over ramp frames (0: the declick time), then ends
  EK_MIX_PAUSE,
  EK_MIX_RESUME,
  EK_MIX_GAIN,         // value, over ramp frames (0: the declick time)
  EK_MIX_PAN,
  EK_MIX_PITCH,
  EK_MIX_LOOP,         // value != 0
  EK_MIX_SEEK,         // frame
  EK_MIX_BUS,          // bus slot: parent (value), made alive
  EK_MIX_BUS_GAIN,     // value, over ramp frames
  EK_MIX_BUS_MUTE,     // value != 0
  EK_MIX_BUS_LOWPASS,  // value hz (0: off)
  EK_MIX_BUS_EFFECT,   // fn, user
  EK_MIX_BUS_REMOVE,   // its voices move to the master; its children too
  EK_MIX_STREAM,       // a pushed stream's ring: slot, data, capacity, channels, rate
  EK_MIX_RELEASE,      // sound or stream gone: voices playing it end now, no fade
  EK_MIX_SPACE,        // play.params' space_*: a positional voice moved; fades under way keep their length
  EK_MIX_DETACH_GAME_CBS, // hot reload: stop game-supplied fn voices and clear game bus effects
} ek_mix_op_t;

typedef enum {
  EK_MIX_SOURCE_SOUND = 0, // an in-memory or streamed sound
  EK_MIX_SOURCE_STREAM,    // a ring the game pushes into
  EK_MIX_SOURCE_FN,        // a callback that generates
} ek_mix_source_t;

typedef struct {
  f32 gain, pan, pitch;
  bool loop;
  bool paused;
  u16 bus;
  u64 start;       // frame of the sound to start at
  u64 loop_start;  // frames; loop_end 0: the sound's end
  u64 loop_end;
  u64 at;          // the mixer clock frame to start at; 0 (or past): the next period
  u32 fade_in;     // frames
  bool spatial;    // the three below count
  f32 space_gain, space_pan, space_pitch; // where it is heard from (EK_MIX_SPACE moves it)
  s32 priority;    // lane 0's: who gives way
} ek_mix_play_t;

typedef struct {
  u8 op;            // ek_mix_op_t
  u8 source;        // ek_mix_source_t, for PLAY and RELEASE
  u16 slot;         // voice, bus or stream slot
  u32 handle;       // the voice's handle (status reports it), or the bus's parent
  f32 value;
  u32 ramp;         // frames
  u64 frame;
  union {
    struct {
      const ek_audio_sound_t *sound;
      ek_audio_decoder_t *decoder; // streamed sounds: prepared by lane 0
      u32 stream;                  // EK_MIX_SOURCE_STREAM
      ek_audio_fn_t *fn;           // EK_MIX_SOURCE_FN
      void *user;
      bool game_cb;
      ek_mix_play_t params;
    } play;
    struct {
      ek_audio_fn_t *fn;
      void *user;
      bool game_cb;
    } effect;
    struct {
      f32 *data;
      u32 capacity; // frames
      u32 channels;
      u32 rate;
    } stream;
    const void *release; // the ek_audio_sound_t, or the stream's data
  };
} ek_mix_cmd_t;

// A ring the game pushes PCM into.
typedef struct {
  f32 *data;
  u32 capacity; // frames, a power of two
  u32 channels;
  u32 rate;
  sp_atomic_u32_t write; // frames ever written (lane 0)
  sp_atomic_u32_t read;  // frames ever read (audio thread)
} ek_mix_stream_t;

// ---------------------------------------------------------------------------
// Positional sound (ek_spatial.c): how a source at a point sounds to a
// listener. World units are the game's: metres in 3D, pixels in 2D (z 0; the
// zeroed listener looks down -Z with +X to the right, so a 2D game sets only
// its position, and distances in pixels).

typedef struct {
  ek_vec3_t position;
  ek_vec3_t forward, up;  // zero: down -Z, +Y up
  ek_vec3_t velocity;     // units a second, for doppler
  f32 speed_of_sound;     // units a second; 0: 343 (metres)
} ek_listener_t;

typedef enum {
  EK_FALLOFF_INVERSE = 0, // half as loud at twice the distance, down to silence at range
  EK_FALLOFF_LINEAR,
} ek_falloff_t;

typedef struct {
  ek_vec3_t position;
  ek_vec3_t velocity;     // for doppler
  f32 full_distance;      // full volume up to here; 0: 1
  f32 range;              // silent from here on; 0: 50
  ek_falloff_t falloff;
  f32 doppler;            // 0: none; 1: as in air
} ek_spatial_t;

typedef struct { f32 gain, pan, pitch; } ek_spatial_mix_t; // multiply, add, multiply the voice's own
ek_spatial_mix_t ek_spatial_mix(const ek_listener_t *listener, const ek_spatial_t *source);

// ---------------------------------------------------------------------------
// The mixer.

typedef struct ek_mixer ek_mixer_t;

ek_mixer_t *ek_mixer_create(ek_arena_t *arena, u32 rate);
u32         ek_mixer_rate(const ek_mixer_t *m);

// The audio thread (or lane 0 when it mixes offline): applies the commands
// published so far, then writes count stereo frames (interleaved) to out.
void ek_mixer_render(ek_mixer_t *m, f32 *out, u32 count);

// Lane 0. Queues a command; false when the ring is full (it is dropped).
// Nothing reaches the audio thread before ek_mixer_publish, so one frame's
// commands start in one period.
bool ek_mixer_push(ek_mixer_t *m, const ek_mix_cmd_t *cmd);
void ek_mixer_publish(ek_mixer_t *m);
// Commands pushed so far (published or not): a RELEASE pushed when this said
// n is done once ek_mixer_applied passes n.
u32  ek_mixer_pushed(const ek_mixer_t *m);
u32  ek_mixer_applied(ek_mixer_t *m);

// The game's ring for a stream slot (it writes data and the write index).
ek_mix_stream_t *ek_mixer_stream(ek_mixer_t *m, u32 slot);

// Status, any thread: the handle of the last voice that ended in a slot, a
// voice's position (frames of its source), the clock (frames mixed), and the
// last period's peak per channel.
u32 ek_mixer_voice_ended(ek_mixer_t *m, u32 slot);
u64 ek_mixer_voice_frame(ek_mixer_t *m, u32 slot);
u64 ek_mixer_clock(ek_mixer_t *m);
f32 ek_mixer_peak(ek_mixer_t *m, u32 channel);

// Constant-power panning with unity at the centre, for mono sources: the
// gains of left and right.
void ek_mixer_pan_mono(f32 pan, f32 *left, f32 *right);

#endif
