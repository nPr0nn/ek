#ifndef EK_DSP_H
#define EK_DSP_H

#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_math.h"

// Building blocks for sound (L2, pure): oscillators, envelopes, filters,
// delays, effects, a synthesizer, an FFT. Plain structs the caller keeps,
// valid when zeroed; processing allocates nothing, so all of it runs on the
// audio thread (ek_audio_fn_t) or anywhere else. The same samples on every
// platform. Stereo frames are interleaved; times are seconds, levels 1 = full
// scale.
//
//   static void beep(void *user, f32 *frames, u32 count, u32 rate) {
//     ek_osc_t *o = user;
//     for (u32 i = 0; i < count; i++) frames[i * 2] = frames[i * 2 + 1] = 0.2f * ek_osc_next(o, EK_OSC_SAW, 220.0f / (f32)rate, 0);
//   }

// --- numbers ---

f32 ek_note_hz(f32 note);    // 69 is the A above middle C, 440 Hz; fractions between
f32 ek_db_gain(f32 db);      // -6 dB is about a half
f32 ek_gain_db(f32 gain);    // -120 at the least
// A value that glides: each call goes k of the way; k for a glide that has done 63% in seconds.
f32 ek_glide(f32 seconds, f32 rate);
static inline f32 ek_glide_next(f32 *value, f32 target, f32 k) {
  f32 d = (target - *value) * k;
  *value = ek_absf(d) < 1e-12f ? target : *value + d; // arrives: what shrinks forever gets slow to multiply
  return *value;
}
f32 ek_soft_clip(f32 x); // tanh's shape: small signals as they are, never past 1

// --- sources ---

typedef enum { EK_OSC_SINE = 0, EK_OSC_TRIANGLE, EK_OSC_SAW, EK_OSC_PULSE, EK_OSC_WAVES } ek_osc_wave_t;
typedef struct { f32 phase; } ek_osc_t; // 0..1
// The next sample. step: hertz over the sample rate. width: a pulse's (0: a half). Corners are rounded by a
// polynomial (PolyBLEP, PolyBLAMP), so what would alias stays far below the tone.
f32 ek_osc_next(ek_osc_t *o, ek_osc_wave_t wave, f32 step, f32 width);

typedef struct { u32 state; f32 pink[7]; } ek_noise_t;
f32 ek_noise_white(ek_noise_t *n); // -1..1, the same energy at every frequency
f32 ek_noise_pink(ek_noise_t *n);  // 3 dB less an octave: rain, wind, surf

// An envelope with exponential segments. A gate that opens again goes on from where it is: no click.
typedef struct { f32 attack, decay, sustain, release; } ek_adsr_params_t; // seconds, the sustain level 0..1
typedef struct { f32 level; u32 stage; f32 k[3], sustain; } ek_adsr_t;    // stage: 0 done, 1 attack, 2 decay, 3 release
void ek_adsr_set(ek_adsr_t *a, const ek_adsr_params_t *p, f32 rate);
void ek_adsr_gate(ek_adsr_t *a, bool open);
f32  ek_adsr_next(ek_adsr_t *a);
static inline bool ek_adsr_done(const ek_adsr_t *a) { return a->stage == 0; }

// --- filters ---

typedef enum {
  EK_PASS_LOW = 0, EK_PASS_HIGH, EK_PASS_BAND, EK_PASS_NOTCH, // all pass below, above, around, not around hz
  EK_PASS_PEAK, EK_PASS_LOW_SHELF, EK_PASS_HIGH_SHELF,          // gain_db around, below, above
} ek_pass_t;

// Two poles (the RBJ cookbook): equalisers, fixed filters. Two channels.
typedef struct { f32 b0, b1, b2, a1, a2, z[2][2]; } ek_biquad_t;
void ek_biquad_set(ek_biquad_t *f, ek_pass_t kind, f32 hz, f32 q, f32 gain_db, f32 rate); // q 0: 0.707
f32  ek_biquad_next(ek_biquad_t *f, u32 channel, f32 x);
void ek_biquad_process(ek_biquad_t *f, f32 *frames, u32 count); // stereo, in place
f32  ek_biquad_gain(const ek_biquad_t *f, f32 hz, f32 rate);    // its gain there: curves for an equaliser's panel

// A state-variable filter (Zavalishin's): stays stable while cutoff and resonance move on every sample.
typedef struct { f32 a, b; } ek_svf_t;
typedef struct { f32 g, k, a1; } ek_svf_set_t;
ek_svf_set_t ek_svf_make(f32 hz, f32 resonance, f32 rate); // resonance 0..1 (1 rings on)
f32 ek_svf_next(ek_svf_t *f, ek_svf_set_t set, ek_pass_t kind, f32 x); // LOW, HIGH, BAND or NOTCH

// --- delays ---

typedef struct { f32 *data; u32 mask, at; } ek_delay_line_t;
void ek_delay_line_init(ek_delay_line_t *d, ek_arena_t *arena, u32 frames); // up to frames back (rounded up)
static inline void ek_delay_line_write(ek_delay_line_t *d, f32 x) {
  d->at = (d->at + 1u) & d->mask;
  d->data[d->at] = ek_absf(x) < 1e-15f ? 0.0f : x; // numbers that small are slow to add
}
// What was written back frames ago (0: the last), between samples too.
static inline f32 ek_delay_line_read(const ek_delay_line_t *d, f32 back) {
  u32 i = (u32)back;
  f32 t = back - (f32)i, a = d->data[(d->at - i) & d->mask], b = d->data[(d->at - i - 1u) & d->mask];
  return a + (b - a) * t;
}

// --- effects on a bus ---

// A chain of effects that is an ek_audio_fn_t: ek_bus_set_effect(e, bus, ek_fx_process, fx). Lane 0 changes
// parameters whenever it likes (ek_fx_set): a whole set goes over at once, without locks, and the sound glides to
// it, so sliders don't click. Zeroed fields are the defaults.
typedef enum {
  EK_FX_NONE = 0, EK_FX_FILTER, EK_FX_EQ, EK_FX_DRIVE, EK_FX_CHORUS, EK_FX_DELAY, EK_FX_REVERB, EK_FX_COMPRESSOR,
} ek_fx_kind_t;

typedef struct {
  ek_fx_kind_t kind; // fixed when the chain is made
  bool off;          // fades out of the chain
  f32 mix;           // 0: the kind's usual (1; 0.5 chorus, 0.3 delay and reverb). How much of the effect is heard
  union {
    struct { ek_pass_t kind; f32 hz, q, gain_db; } filter;             // 1000 Hz, 0.707
    struct { f32 low_db, mid_db, high_db, low_hz, mid_hz, high_hz; } eq;      // 200, 1000, 5000 Hz
    struct { f32 gain_db, tone_hz; } drive;                                   // 12 dB into a soft clip, then a low-pass (12 kHz)
    struct { f32 hz, depth, seconds, feedback; } chorus;                      // 0.8 Hz, 0.003, 0.015 s; short times and feedback flange
    struct { f32 seconds, feedback, damp; bool ping_pong; } delay;            // 0.35 s, 0.4, 0.3; up to 2 s
    struct { f32 seconds, size, damp, predelay, width; } reverb;              // 2 s, 1, 0.4, 0.02 s, 1
    struct { f32 threshold_db, ratio, attack, release, makeup_db; } compressor; // -18 dB, 4, 0.005, 0.12 s; ratio 100: a limiter
  };
} ek_fx_params_t;

#define EK_FX_MAX 8u
typedef struct ek_fx ek_fx_t;
ek_fx_t *ek_fx_create(ek_arena_t *arena, const ek_fx_params_t *params, u32 count, u32 rate); // rate: ek_audio_rate
void     ek_fx_set(ek_fx_t *fx, u32 index, const ek_fx_params_t *params); // lane 0
void     ek_fx_get(const ek_fx_t *fx, u32 index, ek_fx_params_t *params); // what was set last
void     ek_fx_process(void *fx, f32 *frames, u32 count, u32 rate);

// --- a synthesizer ---

// Two oscillators, a sub and noise, through a filter with its own envelope, an LFO, glide: 32 voices of it. Notes
// are commands stamped with the frame they start on, so a sequencer is exact to the sample. Play it as a generator
// with ek_synth_play (or call ek_synth_process yourself, offline).
#define EK_SYNTH_VOICES 32u

typedef struct {
  struct { ek_osc_wave_t wave; f32 level, octave, detune, width; } osc[2]; // detune in semitones
  f32 sub, noise;                 // levels: a sine an octave down, white noise
  ek_adsr_params_t amp, env;      // loudness; the filter's
  ek_pass_t filter;        // LOW, HIGH, BAND or NOTCH
  f32 cutoff, resonance;          // Hz (0: 20000), 0..1
  f32 env_amount, key_track;      // octaves the envelope opens the filter; 0..1 follows the note
  f32 lfo_hz, lfo_pitch, lfo_cutoff, lfo_width; // semitones, octaves, 0..0.5
  f32 glide;                      // seconds from one note to the next
  f32 spread;                     // 0..1: voices across the stereo field
  f32 volume;                     // 0: 0.25
  bool mono;                      // one voice: a new note takes it over (legato when the last is held)
} ek_synth_patch_t;

typedef struct ek_synth ek_synth_t;
ek_synth_t *ek_synth_create(ek_arena_t *arena, u32 rate);
void        ek_synth_set(ek_synth_t *s, const ek_synth_patch_t *patch); // lane 0; sounding notes change too
// Lane 0. at: the ek_audio_clock frame (0, or past: as soon as it can). False when too many wait (1024).
bool        ek_synth_note_on(ek_synth_t *s, f32 note, f32 velocity, u64 at); // velocity 0..1
bool        ek_synth_note_off(ek_synth_t *s, f32 note, u64 at);
bool        ek_synth_all_off(ek_synth_t *s, u64 at);
bool        ek_synth_bend(ek_synth_t *s, f32 semitones, u64 at);
u32         ek_synth_playing(ek_synth_t *s); // voices sounding
void        ek_synth_start_at(ek_synth_t *s, u64 clock); // the clock frame its first sample is (before it plays)
void        ek_synth_process(void *synth, f32 *frames, u32 count, u32 rate); // adds to frames

// A few patches to start from: keys, bass, pad, pluck, lead, bell, wind.
#define EK_SYNTH_PRESETS 7u
ek_synth_patch_t ek_synth_preset(u32 index);
const char      *ek_synth_preset_name(u32 index);

// --- looking at sound ---

// The FFT of n complex values (re, im interleaved), in place; n a power of two.
void ek_fft(f32 *values, u32 n);
// Magnitudes (1: a full-scale sine) of count mono samples, a power of two up to 8192, Hann windowed, into
// count / 2 bins. scratch: 2 x count values.
void ek_spectrum(const f32 *samples, u32 count, f32 *scratch, f32 *out);

#endif
