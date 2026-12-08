#ifndef EK_PLATFORM_AUDIO_H
#define EK_PLATFORM_AUDIO_H

#include "platform/ek_platform.h"

// The audio device every backend shares (ek_platform.h has the calls). Each
// platform keeps two ek_audio_device_t in its platform struct, the output and
// the input, and returns them from ek_platform_audio_device;
// ek_platform_audio.c tries the backends the build has (EK_AUDIO_* defines)
// in order, the null device last. A backend without input returns false from
// open when d->input is set.

typedef struct ek_audio_device ek_audio_device_t;

typedef struct {
  const c8 *name;
  // Opens the device (state fresh from d->arena into d->state), fills
  // d->format and starts d->thread. False: nothing
  // left running, the next backend is tried.
  bool (*open)(ek_audio_device_t *d);
  // Stops the thread (d->quit is set already) and closes the device.
  void (*close)(ek_audio_device_t *d);
  // Optional: the inputs it can open, at most max; -1 when it can't list them now.
  s32 (*inputs)(ek_audio_input_t *out, u32 max);
} ek_audio_backend_t;

struct ek_audio_device {
  ek_platform_t *p;
  ek_arena_t *arena; // the backends' state, made on first open
  ek_audio_desc_t desc;
  bool input;        // a source: callback gets what the device heard
  ek_audio_format_t format;
  const ek_audio_backend_t *backend; // NULL: closed
  ek_thread_t thread;
  sp_atomic_u32_t quit;
  void *state; // the backend's
};

ek_audio_device_t *ek_platform_audio_device(ek_platform_t *p, bool input);

// The callback for count frames, into frames (stereo floats).
static inline void ek_audio_device_pull(ek_audio_device_t *d, f32 *frames, u32 count) {
  d->desc.callback(d->desc.user, frames, count);
}

// An input's callback, with count frames it heard (desc.channels floats each).
static inline void ek_audio_device_push(ek_audio_device_t *d, f32 *frames, u32 count) {
  d->desc.callback(d->desc.user, frames, count);
}

static inline s16 ek_audio_to_s16(f32 v) {
  v = EK_CLAMP(v, -1.0f, 1.0f) * 32767.0f;
  return (s16)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

#endif
