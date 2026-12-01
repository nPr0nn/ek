// The synthesizer (ek_dsp.h). Lane 0 writes notes into a ring; the audio
// thread starts each on its frame, splitting its blocks there. Patches travel
// like an effect chain's parameters (ek_fx.c).

#define EK_SYNTH_EVENTS 1024u // a power of two
#define EK_SYNTH_STEP 16u     // frames between control changes: filter, LFO, pitch

typedef enum { EK_SYNTH_ON = 0, EK_SYNTH_OFF, EK_SYNTH_ALL_OFF, EK_SYNTH_BEND } ek_synth_op_t;
typedef struct { u64 at; f32 note, value; u32 op; } ek_synth_event_t;

typedef struct {
  f32 note, pitch, velocity, pan[2];
  bool held;
  u64 age; // when it started, in notes
  ek_osc_t osc[2], sub;
  ek_noise_t noise;
  ek_adsr_t amp, env;
  ek_svf_t filter;
  // Its controls: worked out when it starts and on every step of the clock, never where a block happens to begin.
  bool stale;
  f32 step[3], width[2], volume;
  ek_svf_set_t set;
} ek_synth_voice_t;

struct ek_synth {
  f32 rate;
  // Lane 0 to the audio thread.
  ek_synth_event_t events[EK_SYNTH_EVENTS];
  sp_atomic_u32_t write, read;
  ek_synth_patch_t shared[3];
  sp_atomic_u32_t middle;
  u32 mine, theirs;
  sp_atomic_u32_t playing;
  // The audio thread's. Events waiting for their frame, the next one last.
  ek_synth_event_t pending[EK_SYNTH_EVENTS];
  u32 pending_count;
  u64 clock;
  ek_synth_patch_t patch; // what it plays, gliding to the one set
  ek_synth_voice_t voices[EK_SYNTH_VOICES];
  u64 notes;
  f32 lfo, bend, last_pitch;
  // Notes held, for mono: the last one still down takes over when the top one is let go.
  f32 stack[16];
  u32 stack_count;
};

ek_synth_t *ek_synth_create(ek_arena_t *arena, u32 rate) {
  ek_synth_t *s = EK_PUSH(arena, ek_synth_t);
  if (!s) return NULL;
  s->rate = (f32)EK_MAX(rate, 1u);
  ek_synth_patch_t first = ek_synth_preset(0);
  for (u32 i = 0; i < 3u; i++) s->shared[i] = first;
  s->patch = first;
  sp_atomic_u32_store(&s->middle, 1u, SP_ATOMIC_RELAXED);
  s->theirs = 2;
  s->last_pitch = 60.0f;
  return s;
}

void ek_synth_set(ek_synth_t *s, const ek_synth_patch_t *patch) {
  s->shared[s->mine] = *patch;
  s->mine = sp_atomic_u32_exchange(&s->middle, s->mine | EK_FX_FRESH, SP_ATOMIC_ACQ_REL) & 3u;
}

static bool ek_synth_send(ek_synth_t *s, ek_synth_op_t op, f32 note, f32 value, u64 at) {
  u32 w = sp_atomic_u32_load(&s->write, SP_ATOMIC_RELAXED);
  if (w - sp_atomic_u32_load(&s->read, SP_ATOMIC_ACQUIRE) >= EK_SYNTH_EVENTS) return false;
  s->events[w & (EK_SYNTH_EVENTS - 1u)] = (ek_synth_event_t){ at, note, value, (u32)op };
  sp_atomic_u32_store(&s->write, w + 1u, SP_ATOMIC_RELEASE);
  return true;
}

bool ek_synth_note_on(ek_synth_t *s, f32 note, f32 velocity, u64 at) { return ek_synth_send(s, EK_SYNTH_ON, note, velocity, at); }
bool ek_synth_note_off(ek_synth_t *s, f32 note, u64 at) { return ek_synth_send(s, EK_SYNTH_OFF, note, 0.0f, at); }
bool ek_synth_all_off(ek_synth_t *s, u64 at) { return ek_synth_send(s, EK_SYNTH_ALL_OFF, 0.0f, 0.0f, at); }
bool ek_synth_bend(ek_synth_t *s, f32 semitones, u64 at) { return ek_synth_send(s, EK_SYNTH_BEND, 0.0f, semitones, at); }
u32  ek_synth_playing(ek_synth_t *s) { return sp_atomic_u32_load(&s->playing, SP_ATOMIC_RELAXED); }
void ek_synth_start_at(ek_synth_t *s, u64 clock) { s->clock = clock; }

// --- the audio thread ---

// A free voice, or the one missed least: the quietest let go, else the oldest.
static ek_synth_voice_t *ek_synth_take(ek_synth_t *s) {
  ek_synth_voice_t *best = NULL;
  for (u32 i = 0; i < EK_SYNTH_VOICES; i++) {
    ek_synth_voice_t *v = &s->voices[i];
    if (ek_adsr_done(&v->amp)) return v;
    if (!best) best = v;
    else if (v->held != best->held) best = v->held ? best : v;
    else if (!v->held ? v->amp.level < best->amp.level : v->age < best->age) best = v;
  }
  return best;
}

static void ek_synth_start(ek_synth_t *s, f32 note, f32 velocity) {
  const ek_synth_patch_t *p = &s->patch;
  ek_synth_voice_t *v = p->mono ? &s->voices[0] : ek_synth_take(s);
  bool legato = p->mono && v->held && !ek_adsr_done(&v->amp);
  bool fresh = ek_adsr_done(&v->amp);
  v->note = note;
  v->velocity = EK_CLAMP(velocity, 0.0f, 1.0f);
  v->held = true;
  v->age = ++s->notes;
  if (p->glide <= 0.0f || s->notes == 1u) v->pitch = note;
  else if (fresh || !p->mono) v->pitch = s->last_pitch;
  s->last_pitch = note;
  v->stale = true;
  if (legato) return;
  if (fresh) {
    // Each voice's oscillators start where the golden ratio puts them: chords don't beat as one.
    for (u32 k = 0; k < 2u; k++) v->osc[k].phase = ek_osc_wrap((f32)(s->notes & 255u) * 0.618034f + 0.25f * (f32)k);
    v->sub.phase = 0.0f;
    v->filter = (ek_svf_t){0};
    v->noise.state = (u32)s->notes * 2654435761u | 1u;
    f32 side = p->mono ? 0.0f : ((s->notes & 1u) ? 1.0f : -1.0f) * ek_osc_wrap((f32)(s->notes & 255u) * 0.381966f + 0.5f);
    f32 pan = EK_CLAMP(side * p->spread, -1.0f, 1.0f) * 0.25f * EK_PI + 0.25f * EK_PI;
    v->pan[0] = ek_cosf(pan) * 1.41421356f;
    v->pan[1] = ek_sinf(pan) * 1.41421356f;
  }
  ek_adsr_gate(&v->amp, true);
  ek_adsr_gate(&v->env, true);
}

static void ek_synth_release(ek_synth_t *s, f32 note) {
  for (u32 i = 0; i < EK_SYNTH_VOICES; i++) {
    ek_synth_voice_t *v = &s->voices[i];
    if (!v->held || v->note != note) continue;
    v->held = false;
    ek_adsr_gate(&v->amp, false);
    ek_adsr_gate(&v->env, false);
  }
}

static void ek_synth_event(ek_synth_t *s, const ek_synth_event_t *e) {
  switch ((ek_synth_op_t)e->op) {
    case EK_SYNTH_ON:
      if (s->stack_count < EK_ARRAY_COUNT(s->stack)) s->stack[s->stack_count++] = e->note;
      ek_synth_start(s, e->note, e->value);
      break;
    case EK_SYNTH_OFF: {
      u32 n = 0;
      for (u32 i = 0; i < s->stack_count; i++) if (s->stack[i] != e->note) s->stack[n++] = s->stack[i];
      s->stack_count = n;
      ek_synth_voice_t *v = &s->voices[0];
      if (s->patch.mono && n && v->held && v->note == e->note) {
        v->note = s->stack[n - 1u];
        s->last_pitch = v->note;
        if (s->patch.glide <= 0.0f) v->pitch = v->note;
      } else {
        ek_synth_release(s, e->note);
      }
      break;
    }
    case EK_SYNTH_ALL_OFF:
      s->stack_count = 0;
      for (u32 i = 0; i < EK_SYNTH_VOICES; i++) {
        s->voices[i].held = false;
        ek_adsr_gate(&s->voices[i].amp, false);
        ek_adsr_gate(&s->voices[i].env, false);
      }
      break;
    case EK_SYNTH_BEND: s->bend = e->value; break;
  }
}

// A voice's controls, for the frames up to the next step.
static void ek_synth_control(ek_synth_t *s, ek_synth_voice_t *v) {
  const ek_synth_patch_t *p = &s->patch;
  f32 lfo = ek_sinf(s->lfo * 2.0f * EK_PI);
  ek_adsr_set(&v->amp, &p->amp, s->rate);
  ek_adsr_set(&v->env, &p->env, s->rate);
  if (p->glide > 0.0f) ek_glide_next(&v->pitch, v->note, ek_glide(p->glide * 0.5f, s->rate / (f32)EK_SYNTH_STEP));
  f32 pitch = v->pitch + s->bend + lfo * p->lfo_pitch;
  for (u32 k = 0; k < 2u; k++) {
    v->step[k] = ek_note_hz(pitch + p->osc[k].octave * 12.0f + p->osc[k].detune) / s->rate;
    v->width[k] = EK_CLAMP((p->osc[k].width > 0.0f ? p->osc[k].width : 0.5f) + lfo * p->lfo_width, 0.02f, 0.98f);
  }
  v->step[2] = ek_note_hz(pitch - 12.0f) / s->rate;
  f32 octaves = p->env_amount * v->env.level + p->key_track * (v->pitch - 60.0f) / 12.0f + lfo * p->lfo_cutoff;
  v->set = ek_svf_make((p->cutoff > 0.0f ? p->cutoff : 20000.0f) * ek_exp2f(EK_CLAMP(octaves, -12.0f, 12.0f)), p->resonance, s->rate);
  v->volume = (p->volume > 0.0f ? p->volume : 0.25f) * v->velocity;
  v->stale = false;
}

static void ek_synth_voice(ek_synth_t *s, ek_synth_voice_t *v, f32 *frames, u32 count) {
  const ek_synth_patch_t *p = &s->patch;
  if (v->stale) ek_synth_control(s, v);
  for (u32 i = 0; i < count; i++) {
    f32 x = 0.0f;
    if (p->osc[0].level > 0.0f) x += p->osc[0].level * ek_osc_next(&v->osc[0], p->osc[0].wave, v->step[0], v->width[0]);
    if (p->osc[1].level > 0.0f) x += p->osc[1].level * ek_osc_next(&v->osc[1], p->osc[1].wave, v->step[1], v->width[1]);
    if (p->sub > 0.0f) x += p->sub * ek_osc_next(&v->sub, EK_OSC_SINE, v->step[2], 0.0f);
    if (p->noise > 0.0f) x += p->noise * ek_noise_white(&v->noise);
    ek_adsr_next(&v->env);
    x = ek_svf_next(&v->filter, v->set, p->filter, x) * ek_adsr_next(&v->amp) * v->volume;
    frames[i * 2u] += x * v->pan[0];
    frames[i * 2u + 1u] += x * v->pan[1];
  }
}

// What can glide does; waves and kinds change at once.
static void ek_synth_glide(ek_synth_t *s) {
  const ek_synth_patch_t *to = &s->shared[s->theirs];
  ek_synth_patch_t was = s->patch; // the patch, with the gliding values where they were
  s->patch = *to;
  f32 k = ek_glide(0.01f, s->rate / (f32)EK_SYNTH_STEP);
#define EK_SYNTH_GLIDE(f) (s->patch.f = ek_glide_next(&was.f, to->f, k))
  for (u32 i = 0; i < 2u; i++) {
    EK_SYNTH_GLIDE(osc[i].level);
    EK_SYNTH_GLIDE(osc[i].detune);
    EK_SYNTH_GLIDE(osc[i].width);
  }
  EK_SYNTH_GLIDE(sub);
  EK_SYNTH_GLIDE(noise);
  EK_SYNTH_GLIDE(cutoff);
  EK_SYNTH_GLIDE(resonance);
  EK_SYNTH_GLIDE(env_amount);
  EK_SYNTH_GLIDE(volume);
#undef EK_SYNTH_GLIDE
}

void ek_synth_process(void *user, f32 *frames, u32 count, u32 rate) {
  ek_synth_t *s = user;
  (void)rate; // it was made for it
  if (sp_atomic_u32_load(&s->middle, SP_ATOMIC_RELAXED) & EK_FX_FRESH) {
    s->theirs = sp_atomic_u32_exchange(&s->middle, s->theirs, SP_ATOMIC_ACQ_REL) & 3u;
  }
  u32 r = sp_atomic_u32_load(&s->read, SP_ATOMIC_RELAXED);
  u32 w = sp_atomic_u32_load(&s->write, SP_ATOMIC_ACQUIRE);
  while (r != w && s->pending_count < EK_SYNTH_EVENTS) { // into order; those for the same frame as they came
    ek_synth_event_t e = s->events[r++ & (EK_SYNTH_EVENTS - 1u)];
    e.at = EK_MAX(e.at, s->clock);
    u32 i = s->pending_count++;
    for (; i && s->pending[i - 1u].at <= e.at; i--) s->pending[i] = s->pending[i - 1u];
    s->pending[i] = e;
  }
  sp_atomic_u32_store(&s->read, r, SP_ATOMIC_RELEASE);
  while (count) {
    // Every event that is due; then up to the next one, or a control step (on the clock's own grid: the same sound
    // whatever sizes the blocks come in).
    while (s->pending_count && s->pending[s->pending_count - 1u].at <= s->clock) ek_synth_event(s, &s->pending[--s->pending_count]);
    u32 n = EK_SYNTH_STEP - (u32)(s->clock & (EK_SYNTH_STEP - 1u));
    if (s->pending_count) n = (u32)EK_MIN((u64)n, s->pending[s->pending_count - 1u].at - s->clock);
    n = EK_MIN(n, count);
    if (!(s->clock & (EK_SYNTH_STEP - 1u))) {
      ek_synth_glide(s);
      s->lfo = ek_osc_wrap(s->lfo + s->patch.lfo_hz * (f32)EK_SYNTH_STEP / s->rate);
      for (u32 i = 0; i < EK_SYNTH_VOICES; i++) s->voices[i].stale = true;
    }
    for (u32 i = 0; i < EK_SYNTH_VOICES; i++) {
      if (!ek_adsr_done(&s->voices[i].amp)) ek_synth_voice(s, &s->voices[i], frames, n);
    }
    frames += n * 2u;
    count -= n;
    s->clock += n;
  }
  u32 playing = 0;
  for (u32 i = 0; i < EK_SYNTH_VOICES; i++) playing += !ek_adsr_done(&s->voices[i].amp);
  sp_atomic_u32_store(&s->playing, playing, SP_ATOMIC_RELAXED);
}

// --- presets ---

const char *ek_synth_preset_name(u32 index) {
  const char *names[EK_SYNTH_PRESETS] = { "Keys", "Bass", "Pad", "Pluck", "Lead", "Bell", "Wind" };
  return names[index % EK_SYNTH_PRESETS];
}

ek_synth_patch_t ek_synth_preset(u32 index) {
  switch (index % EK_SYNTH_PRESETS) {
    case 1: return (ek_synth_patch_t){ .osc = { { EK_OSC_SAW, 0.7f, -1, 0, 0 }, { EK_OSC_PULSE, 0.5f, -1, 0.08f, 0.4f } }, .sub = 0.6f,
      .amp = { 0.004f, 0.4f, 0.7f, 0.12f }, .env = { 0.002f, 0.35f, 0.1f, 0.15f }, .cutoff = 180, .resonance = 0.45f, .env_amount = 3.5f,
      .key_track = 0.4f, .glide = 0.05f, .volume = 0.3f, .mono = true };
    case 2: return (ek_synth_patch_t){ .osc = { { EK_OSC_SAW, 0.5f, 0, -0.07f, 0 }, { EK_OSC_SAW, 0.5f, 0, 0.07f, 0 } }, .sub = 0.2f,
      .amp = { 0.7f, 1.0f, 0.8f, 1.6f }, .env = { 1.2f, 2.0f, 0.5f, 1.5f }, .cutoff = 500, .resonance = 0.15f, .env_amount = 2.0f,
      .key_track = 0.3f, .lfo_hz = 0.25f, .lfo_cutoff = 0.35f, .spread = 0.8f, .volume = 0.18f };
    case 3: return (ek_synth_patch_t){ .osc = { { EK_OSC_PULSE, 0.6f, 0, 0, 0.3f }, { EK_OSC_SAW, 0.4f, 1, 0.04f, 0 } },
      .amp = { 0.002f, 0.5f, 0.0f, 0.3f }, .env = { 0.001f, 0.18f, 0.0f, 0.2f }, .cutoff = 350, .resonance = 0.35f, .env_amount = 4.0f,
      .key_track = 0.6f, .spread = 0.5f, .volume = 0.28f };
    case 4: return (ek_synth_patch_t){ .osc = { { EK_OSC_SAW, 0.6f, 0, 0, 0 }, { EK_OSC_PULSE, 0.4f, 0, 0.1f, 0.35f } },
      .amp = { 0.01f, 0.2f, 0.8f, 0.2f }, .env = { 0.01f, 0.4f, 0.5f, 0.2f }, .cutoff = 1500, .resonance = 0.3f, .env_amount = 1.5f,
      .key_track = 0.5f, .lfo_hz = 5.2f, .lfo_pitch = 0.12f, .glide = 0.06f, .volume = 0.22f, .mono = true };
    case 5: return (ek_synth_patch_t){ .osc = { { EK_OSC_SINE, 0.7f, 0, 0, 0 }, { EK_OSC_SINE, 0.35f, 1, 7.02f, 0 } },
      .amp = { 0.002f, 1.8f, 0.0f, 1.2f }, .env = { 0.001f, 0.6f, 0.0f, 0.5f }, .cutoff = 4000, .env_amount = 2.0f, .key_track = 0.5f,
      .spread = 0.7f, .volume = 0.3f };
    case 6: return (ek_synth_patch_t){ .osc = { { EK_OSC_SINE, 0.0f, 0, 0, 0 }, { EK_OSC_SINE, 0.0f, 0, 0, 0 } }, .noise = 0.9f,
      .amp = { 0.8f, 1.0f, 0.8f, 1.2f }, .env = { 1.0f, 1.0f, 0.6f, 1.0f }, .filter = EK_PASS_BAND, .cutoff = 500, .resonance = 0.9f,
      .env_amount = 0.5f, .key_track = 1.0f, .lfo_hz = 0.3f, .lfo_cutoff = 0.4f, .spread = 0.6f, .volume = 0.4f };
    default: return (ek_synth_patch_t){ .osc = { { EK_OSC_TRIANGLE, 0.7f, 0, 0, 0 }, { EK_OSC_PULSE, 0.25f, 0, 0.05f, 0.4f } }, .sub = 0.1f,
      .amp = { 0.005f, 0.9f, 0.25f, 0.35f }, .env = { 0.002f, 0.4f, 0.2f, 0.3f }, .cutoff = 900, .resonance = 0.1f, .env_amount = 2.5f,
      .key_track = 0.7f, .spread = 0.3f, .volume = 0.28f };
  }
}
