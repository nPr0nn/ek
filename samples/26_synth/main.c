// Sample 26: the DSP kit. A synthesizer played from the keyboard, the mouse
// or a 16-step sequencer that lands on the frame, through a chain of effects,
// with a scope, a spectrum and recording to MP3.
//
//   Z S X D C V G B H N J M   an octave of keys   Q 2 W 3 E R 5 T 6 Y 7 U   the next one
//   Space the sequencer   Left/Right the preset   F a flood of 300 voices   F5 record   Esc quit
#include "ek.h"

#define STEPS 16u
#define ROWS 8u
#define KEYS 24u
#define FX 6u
#define FLOOD 300u
#define SCOPE 2048u
#define TAP 8192u             // a power of two, over SCOPE by more than a mixing period
#define TAKE (48000u * 60u)   // frames: a minute at 48 kHz

// What lane 0 and the audio thread share besides the kit's own structs.
typedef struct {
  ek_fx_t *fx;
  sp_atomic_u32_t ring[TAP]; // the mix, mono, f32 bits
  sp_atomic_u32_t at;
  sp_atomic_u32_t take;      // the recording's number; 0: none
  sp_atomic_u32_t taken;     // frames recorded
  f32 *frames;               // the recording: read once it has stopped
  u32 current, n, w;         // the audio thread's
} tap_t;

// The bus's effect: the chain, then a copy of what comes out.
static void tap_fn(void *user, f32 *frames, u32 count, u32 rate) {
  tap_t *t = user;
  ek_fx_process(t->fx, frames, count, rate);
  for (u32 i = 0; i < count; i++) {
    f32 x = (frames[i * 2] + frames[i * 2 + 1]) * 0.5f;
    u32 bits;
    EK_MEM_COPY(&bits, &x, sizeof(bits));
    sp_atomic_u32_store(&t->ring[t->w++ & (TAP - 1u)], bits, SP_ATOMIC_RELAXED);
  }
  sp_atomic_u32_store(&t->at, t->w, SP_ATOMIC_RELEASE);
  u32 take = sp_atomic_u32_load(&t->take, SP_ATOMIC_ACQUIRE);
  if (take != t->current) {
    t->current = take;
    if (take) t->n = 0;
  }
  if (!take) return;
  u32 n = EK_MIN(count, TAKE - t->n);
  EK_MEM_COPY(t->frames + t->n * 2u, frames, n * 2u * sizeof(f32));
  t->n += n;
  sp_atomic_u32_store(&t->taken, t->n, SP_ATOMIC_RELEASE);
}

typedef struct {
  ek_synth_t *synth;
  ek_synth_patch_t patch;
  u32 preset;
  ek_voice_t voice;
  ek_bus_t bus;
  ek_fx_params_t fx[FX];
  bool fx_on[FX];
  tap_t *tap;
  // The sequencer.
  bool steps[ROWS][STEPS];
  bool playing;
  f32 bpm;
  u64 next;        // the next step's frame
  u32 step;        // its number
  u32 shown;       // the step sounding
  u64 heard[STEPS];
  bool held[KEYS]; // keys sounding
  ek_voice_t flood[FLOOD];
  u64 flood_end;
  // Recording.
  bool recording;
  u32 takes, wait;
  ek_request_t save;
  f32 wave[SCOPE];
  f32 bins[SCOPE / 2u];
  f32 bars[96];
} synth_t;

static const s32 row_notes[ROWS] = { 81, 79, 76, 74, 72, 69, 67, 64 }; // A minor pentatonic, high to low

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 800, "ek 26 synth")) return NULL;
  ek_save_set_app(e, "ek", "26_synth");
  u32 rate = ek_audio_rate(e);
  synth_t *s = EK_PUSH(ek_arena(e), synth_t);
  s->bpm = 112.0f;
  s->synth = ek_synth_create(ek_arena(e), rate);
  s->patch = ek_synth_preset(0);
  s->fx[0] = (ek_fx_params_t){ .kind = EK_FX_EQ };
  s->fx[1] = (ek_fx_params_t){ .kind = EK_FX_DRIVE, .off = true, .drive = { 12.0f, 8000.0f } };
  s->fx[2] = (ek_fx_params_t){ .kind = EK_FX_CHORUS, .mix = 0.4f, .chorus = { 0.8f, 0.003f, 0.015f, 0.0f } };
  s->fx[3] = (ek_fx_params_t){ .kind = EK_FX_DELAY, .mix = 0.25f, .delay = { 0.402f, 0.4f, 0.3f, true } };
  s->fx[4] = (ek_fx_params_t){ .kind = EK_FX_REVERB, .mix = 0.25f, .reverb = { 2.0f, 1.0f, 0.4f, 0.02f, 1.0f } };
  s->fx[5] = (ek_fx_params_t){ .kind = EK_FX_COMPRESSOR, .mix = 1.0f, .compressor = { -18.0f, 4.0f, 0.005f, 0.12f, 4.0f } };
  for (u32 i = 0; i < FX; i++) s->fx_on[i] = !s->fx[i].off;
  s->tap = EK_PUSH(ek_arena(e), tap_t);
  ek_arena_t *take = ek_arena_create(TAKE * 2u * sizeof(f32) + EK_MB(1));
  s->tap->frames = EK_PUSH_ARRAY_NO_ZERO(take, f32, TAKE * 2u);
  s->tap->fx = ek_fx_create(ek_arena(e), s->fx, FX, rate);
  s->bus = ek_bus_create(e, (ek_bus_t){0});
  ek_bus_set_effect(e, s->bus, tap_fn, s->tap);
  // It matters more than any sound effect: never the one that gives way.
  s->voice = ek_synth_play(e, s->synth, &(ek_play_t){ .bus = s->bus, .priority = 10 });
  const struct { u8 row, step; } notes[] = { { 5, 0 }, { 4, 2 }, { 2, 3 }, { 0, 6 }, { 2, 8 }, { 3, 10 }, { 4, 11 }, { 7, 14 }, { 5, 8 }, { 7, 0 } };
  for (u32 i = 0; i < EK_ARRAY_COUNT(notes); i++) s->steps[notes[i].row][notes[i].step] = true;
  return s;
}

static void synth_preset(synth_t *s, u32 preset) {
  s->preset = preset % EK_SYNTH_PRESETS;
  s->patch = ek_synth_preset(s->preset);
  ek_synth_set(s->synth, &s->patch);
}

static void synth_toggle(ek_t *e, synth_t *s) {
  s->playing = !s->playing;
  if (s->playing) {
    s->next = ek_audio_clock(e) + ek_audio_rate(e) / 10u;
    s->step = 0;
    EK_MEM_ZERO(s->heard, sizeof(s->heard));
  } else {
    ek_synth_all_off(s->synth, s->next);
  }
}

// Notes are sent 100 ms before their frame: a slow frame of the game's isn't heard.
static void synth_sequence(ek_t *e, synth_t *s) {
  if (!s->playing) return;
  u64 clock = ek_audio_clock(e), ahead = ek_audio_rate(e) / 10u;
  if (s->next + ahead < clock) s->next = clock; // a long stop: carry on from here
  u64 length = (u64)((f32)ek_audio_rate(e) * 60.0f / (s->bpm * 4.0f));
  while (s->next < clock + ahead) {
    for (u32 row = 0; row < ROWS; row++) {
      if (!s->steps[row][s->step]) continue;
      f32 note = (f32)row_notes[row] - 12.0f;
      ek_synth_note_on(s->synth, note, s->step % 4u == 0 ? 0.9f : 0.65f, s->next);
      ek_synth_note_off(s->synth, note, s->next + length * 9u / 10u);
    }
    s->heard[s->step] = s->next;
    s->step = (s->step + 1u) % STEPS;
    s->next += length;
  }
  u64 last = 0;
  for (u32 i = 0; i < STEPS; i++) {
    if (s->heard[i] <= clock && s->heard[i] > last) {
      last = s->heard[i];
      s->shown = i;
    }
  }
}

static void synth_key(synth_t *s, u32 key, bool down) {
  if (s->held[key] == down) return;
  s->held[key] = down;
  if (down) ek_synth_note_on(s->synth, 60.0f + (f32)key, 0.8f, 0);
  else ek_synth_note_off(s->synth, 60.0f + (f32)key, 0);
}

// 300 tones at once, for a third of a second: more than there are voices. The oldest give way; the synthesizer doesn't.
static void blip_fn(void *user, f32 *frames, u32 count, u32 rate) {
  (void)user;
  for (u32 i = 0; i < count; i++) {
    f32 x = 0.002f * ek_sinf((f32)(i % rate) * 0.08f);
    frames[i * 2] = frames[i * 2 + 1] = x;
  }
}

static void synth_flood(ek_t *e, synth_t *s) {
  u32 started = 0;
  for (u32 i = 0; i < FLOOD; i++) {
    ek_voice_stop(e, s->flood[i]);
    s->flood[i] = ek_audio_play_fn(e, blip_fn, NULL, &(ek_play_t){ .priority = i < 250u ? 0 : 1 });
    started += s->flood[i].v != 0;
  }
  s->flood_end = ek_audio_clock(e) + ek_audio_rate(e) / 3u;
  EK_LOG(EK_LOG_INFO, "synth", "{} of 300 voices started", sp_fmt_uint(started));
}

static void synth_record(synth_t *s) {
  s->recording = !s->recording;
  if (s->recording) s->takes++;
  else s->wait = 2; // frames: the audio thread is done with it by then
  sp_atomic_u32_store(&s->tap->take, s->recording ? s->takes : 0u, SP_ATOMIC_RELEASE);
}

static void synth_save(ek_t *e, synth_t *s, ek_ui_t *ui) {
  u32 frames = sp_atomic_u32_load(&s->tap->taken, SP_ATOMIC_ACQUIRE);
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  sp_mem_slice_t mp3 = ek_audio_encode(e, arena, s->tap->frames, frames, 2, ek_audio_rate(e), &(ek_audio_encode_t){ .format = EK_AUDIO_FORMAT_MP3, .kbps = 192 });
  if (mp3.len) {
    s->save = ek_save_write(e, "take.mp3", mp3.data, mp3.len);
    ek_request_free(e, s->save);
    c8 text[96];
    sp_str_t t = sp_fmt_buf(text, sizeof(text), "Saved take.mp3: {} s, {} KB", sp_fmt_uint(frames / ek_audio_rate(e)), sp_fmt_uint((u32)(mp3.len / 1024u))).value;
    ek_ui_toast(ui, t, EK_UI_TONE_GOOD);
    EK_LOG(EK_LOG_INFO, "synth", "take.mp3: {} frames, {} bytes", sp_fmt_uint(frames), sp_fmt_uint((u32)mp3.len));
  }
  ek_arena_destroy(arena);
}

// --- the panels ---

static bool knob(ek_ui_t *ui, const char *label, f32 *value, f32 min, f32 max) {
  return ek_ui_slider(ui, sp_cstr_as_str(label), value, min, max).changed;
}

// The same, shown in thousandths (milliseconds) or thousands (kilohertz).
static bool knob_scaled(ek_ui_t *ui, const char *label, f32 *value, f32 min, f32 max, f32 scale) {
  f32 v = *value * scale;
  if (!knob(ui, label, &v, min * scale, max * scale)) return false;
  *value = v / scale;
  return true;
}

static void synth_patch(synth_t *s, ek_ui_t *ui) {
  const char *waves[] = { "Sine", "Triangle", "Saw", "Pulse" };
  const char *filters[] = { "Low", "High", "Band", "Notch" };
  ek_synth_patch_t *p = &s->patch;
  bool changed = false;
  for (u32 k = 0; k < 2u; k++) {
    ek_ui_heading(ui, k ? sp_str_lit("Oscillator 2") : sp_str_lit("Oscillator 1"));
    ek_ui_form_begin(ui, k ? sp_str_lit("osc2") : sp_str_lit("osc1"));
    u32 wave = (u32)p->osc[k].wave;
    const char *labels[2][5] = { { "Wave##1", "Level##1", "Octave##1", "Detune##1", "Width##1" }, { "Wave##2", "Level##2", "Octave##2", "Detune##2", "Width##2" } };
    if (ek_ui_dropdown(ui, sp_cstr_as_str(labels[k][0]), waves, 4, &wave).changed) changed = true;
    p->osc[k].wave = (ek_osc_wave_t)wave;
    changed |= knob(ui, labels[k][1], &p->osc[k].level, 0, 1);
    if (knob(ui, labels[k][2], &p->osc[k].octave, -2, 2)) {
      p->osc[k].octave = ek_floorf(p->osc[k].octave + 0.5f);
      changed = true;
    }
    changed |= knob(ui, labels[k][3], &p->osc[k].detune, -12, 12);
    if (p->osc[k].wave == EK_OSC_PULSE) changed |= knob(ui, labels[k][4], &p->osc[k].width, 0.02f, 0.98f);
    ek_ui_form_end(ui);
  }
  ek_ui_heading(ui, sp_str_lit("Filter"));
  EK_UI_FORM(ui, "filter") {
    u32 kind = (u32)p->filter;
    if (ek_ui_dropdown(ui, sp_str_lit("Kind"), filters, 4, &kind).changed) changed = true;
    p->filter = (ek_pass_t)kind;
    f32 octave = ek_log2f(EK_MAX(p->cutoff, 20.0f));
    if (knob(ui, "Cutoff (octaves)", &octave, 4.5f, 14.3f)) {
      p->cutoff = ek_exp2f(octave);
      changed = true;
    }
    changed |= knob(ui, "Resonance", &p->resonance, 0, 1);
    changed |= knob(ui, "Envelope", &p->env_amount, -6, 6);
    changed |= knob(ui, "Follow", &p->key_track, 0, 1);
  }
  ek_ui_heading(ui, sp_str_lit("Envelopes"));
  EK_UI_FORM(ui, "env") {
    changed |= knob(ui, "Attack", &p->amp.attack, 0, 2);
    changed |= knob(ui, "Decay", &p->amp.decay, 0, 3);
    changed |= knob(ui, "Sustain", &p->amp.sustain, 0, 1);
    changed |= knob(ui, "Release", &p->amp.release, 0, 3);
    changed |= knob(ui, "Filter attack", &p->env.attack, 0, 2);
    changed |= knob(ui, "Filter decay", &p->env.decay, 0, 3);
    changed |= knob(ui, "Filter sustain", &p->env.sustain, 0, 1);
  }
  ek_ui_heading(ui, sp_str_lit("The rest"));
  EK_UI_FORM(ui, "rest") {
    changed |= knob(ui, "Sub", &p->sub, 0, 1);
    changed |= knob(ui, "Noise", &p->noise, 0, 1);
    changed |= knob(ui, "LFO (Hz)", &p->lfo_hz, 0, 12);
    changed |= knob(ui, "LFO pitch", &p->lfo_pitch, 0, 2);
    changed |= knob(ui, "LFO cutoff", &p->lfo_cutoff, 0, 2);
    changed |= knob(ui, "Glide", &p->glide, 0, 0.5f);
    changed |= knob(ui, "Spread", &p->spread, 0, 1);
    changed |= knob(ui, "Volume", &p->volume, 0.01f, 0.6f);
    EK_UI_FORM_ROW(ui, "One voice") changed |= ek_ui_checkbox(ui, sp_str_lit("##mono"), &p->mono).changed;
  }
  if (changed) ek_synth_set(s->synth, p);
}

static void synth_effects(synth_t *s, ek_ui_t *ui) {
  const char *names[FX] = { "Equaliser", "Drive", "Chorus", "Delay", "Reverb", "Compressor" };
  for (u32 i = 0; i < FX; i++) {
    ek_fx_params_t *p = &s->fx[i];
    bool changed = false;
    if (ek_ui_toggle(ui, sp_cstr_as_str(names[i]), &s->fx_on[i]).changed) {
      p->off = !s->fx_on[i];
      changed = true;
    }
    ek_ui_disabled_push(ui, p->off);
    c8 form[16];
    ek_ui_form_begin(ui, sp_fmt_buf(form, sizeof(form), "fx{}", sp_fmt_uint(i)).value);
    switch (p->kind) {
      case EK_FX_EQ:
        changed |= knob(ui, "Low (dB)", &p->eq.low_db, -18, 18);
        changed |= knob(ui, "Middle (dB)", &p->eq.mid_db, -18, 18);
        changed |= knob(ui, "High (dB)", &p->eq.high_db, -18, 18);
        break;
      case EK_FX_DRIVE:
        changed |= knob(ui, "Gain (dB)", &p->drive.gain_db, 1, 40);
        changed |= knob_scaled(ui, "Tone (kHz)", &p->drive.tone_hz, 500, 16000, 0.001f);
        break;
      case EK_FX_CHORUS:
        changed |= knob(ui, "Speed (Hz)", &p->chorus.hz, 0.05f, 6);
        changed |= knob_scaled(ui, "Depth (ms)", &p->chorus.depth, 0.0002f, 0.01f, 1000);
        changed |= knob(ui, "Feedback##chorus", &p->chorus.feedback, -0.9f, 0.9f);
        break;
      case EK_FX_DELAY:
        changed |= knob(ui, "Time (s)", &p->delay.seconds, 0.02f, 1);
        changed |= knob(ui, "Feedback##delay", &p->delay.feedback, 0.01f, 0.95f);
        changed |= knob(ui, "Mix##delay", &p->mix, 0.01f, 1);
        break;
      case EK_FX_REVERB:
        changed |= knob(ui, "Length (s)", &p->reverb.seconds, 0.2f, 12);
        changed |= knob(ui, "Damping", &p->reverb.damp, 0.01f, 0.95f);
        changed |= knob(ui, "Mix##reverb", &p->mix, 0.01f, 1);
        break;
      case EK_FX_COMPRESSOR:
        changed |= knob(ui, "Threshold (dB)", &p->compressor.threshold_db, -48, -1);
        changed |= knob(ui, "Ratio", &p->compressor.ratio, 1, 20);
        changed |= knob(ui, "Makeup (dB)", &p->compressor.makeup_db, 0, 18);
        break;
      case EK_FX_NONE:
      case EK_FX_FILTER:
      default: break;
    }
    ek_ui_form_end(ui);
    ek_ui_disabled_pop(ui);
    if (changed) ek_fx_set(s->tap->fx, i, p);
  }
}

static void synth_grid(synth_t *s, ek_ui_t *ui) {
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  for (u32 row = 0; row < ROWS; row++) {
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .height = EK_UI_GROW(), .gap = 4) {
      for (u32 k = 0; k < STEPS; k++) {
        bool on = s->steps[row][k], now = s->playing && s->shown == k;
        ek_color_t color = on ? ek_ui_chart_color(row) : k % 4u == 0 ? th->button : th->field;
        c8 key[16];
        ek_ui_box_t *box = ek_ui_box_begin(ui, sp_fmt_buf(key, sizeof(key), "s{}.{}", sp_fmt_uint(row), sp_fmt_uint(k)).value,
          &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW(), .background = now ? ek_ui_mix(color, th->text, on ? 0.45f : 0.15f) : color,
                               .radius = 4, .flags = EK_UI_CLICKABLE | EK_UI_HOT_EFFECTS });
        if (ek_ui_signal(ui, box).pressed) s->steps[row][k] = !on;
        ek_ui_box_end(ui);
      }
    }
  }
}

// Two octaves; the black keys lie over the gaps between white ones.
static void synth_piano(synth_t *s, ek_ui_t *ui, bool *down) {
  const s32 white_note[7] = { 0, 2, 4, 5, 7, 9, 11 };
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .height = EK_UI_FIXED(120), .gap = 2) {
    for (u32 w = 0; w < 14u; w++) {
      u32 key = w / 7u * 12u + (u32)white_note[w % 7u];
      c8 name[16];
      ek_ui_box_t *box = ek_ui_box_begin(ui, sp_fmt_buf(name, sizeof(name), "k{}", sp_fmt_uint(key)).value,
        &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW(), .radii = { 0, 0, 5, 5 }, .flags = EK_UI_CLICKABLE,
                             .background = s->held[key] ? EK_COLOR(150, 195, 250, 255) : EK_COLOR(232, 232, 226, 255) });
      down[key] |= ek_ui_signal(ui, box).down;
      u32 in = w % 7u;
      if (in != 2u && in != 6u) { // a black key to its right
        c8 black[16];
        ek_ui_box_t *b = ek_ui_box_begin(ui, sp_fmt_buf(black, sizeof(black), "k{}", sp_fmt_uint(key + 1u)).value,
          &(ek_ui_box_desc_t){ .width = EK_UI_PERCENT(0.6f), .height = EK_UI_FIXED(74), .radii = { 0, 0, 4, 4 }, .flags = EK_UI_CLICKABLE,
                               .background = s->held[key + 1u] ? EK_COLOR(70, 130, 210, 255) : EK_COLOR(28, 30, 36, 255),
                               .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_CENTER_TOP, .to = EK_UI_RIGHT_TOP, .offset = { 1, 0 }, .z = 1 } });
        down[key + 1u] |= ek_ui_signal(ui, b).down;
        ek_ui_box_end(ui);
      }
      ek_ui_box_end(ui);
    }
  }
}

static void draw_scope(ek_t *e, const ek_ui_draw_item_t *item, void *user) {
  const synth_t *s = user;
  ek_rect_t r = item->rect;
  // From where the wave crosses zero upwards, so it stands still.
  u32 from = 0;
  while (from + 1u < SCOPE / 2u && !(s->wave[from] <= 0.0f && s->wave[from + 1u] > 0.0f)) from++;
  ek_vec2_t points[257];
  for (u32 i = 0; i < 257u; i++) {
    f32 x = s->wave[EK_MIN(from + i * 4u, SCOPE - 1u)];
    points[i] = (ek_vec2_t){ r.x + r.width * (f32)i / 256.0f, r.y + r.height * (0.5f - 0.48f * EK_CLAMP(x * 1.5f, -1.0f, 1.0f)) };
  }
  ek_draw_lines(e, points, 257, 1.5f * item->scale, EK_COLOR(120, 220, 170, 255));
}

static void draw_spectrum(ek_t *e, const ek_ui_draw_item_t *item, void *user) {
  const synth_t *s = user;
  ek_rect_t r = item->rect;
  u32 n = EK_ARRAY_COUNT(s->bars);
  f32 w = r.width / (f32)n;
  for (u32 i = 0; i < n; i++) {
    f32 h = r.height * s->bars[i];
    if (h < 0.5f) continue;
    ek_draw_rect(e, (ek_rect_t){ r.x + (f32)i * w, r.y + r.height - h, EK_MAX(w - 1.0f, 1.0f), h }, ek_ui_chart_color(0));
  }
}

static void synth_look(ek_t *e, synth_t *s) {
  ek_temp_t t = ek_scratch_begin(NULL);
  f32 *scratch = EK_PUSH_ARRAY(t.arena, f32, SCOPE * 2u);
  u32 at = sp_atomic_u32_load(&s->tap->at, SP_ATOMIC_ACQUIRE);
  for (u32 i = 0; i < SCOPE; i++) {
    u32 bits = sp_atomic_u32_load(&s->tap->ring[(at - SCOPE + i) & (TAP - 1u)], SP_ATOMIC_RELAXED);
    EK_MEM_COPY(&s->wave[i], &bits, sizeof(bits));
  }
  ek_spectrum(s->wave, SCOPE, scratch, s->bins);
  // A bar a tenth of an octave, from 30 Hz; 72 dB high; falling slowly.
  u32 n = EK_ARRAY_COUNT(s->bars);
  f32 per = (f32)ek_audio_rate(e) / (f32)SCOPE;
  for (u32 i = 0; i < n; i++) {
    u32 a = (u32)(30.0f * ek_exp2f((f32)i * 0.1f) / per), b = (u32)(30.0f * ek_exp2f((f32)(i + 1u) * 0.1f) / per);
    f32 top = 0;
    for (u32 k = a; k <= b && k < SCOPE / 2u; k++) top = EK_MAX(top, s->bins[k]);
    f32 want = EK_CLAMP(1.0f + ek_gain_db(top) / 72.0f, 0.0f, 1.0f);
    s->bars[i] = EK_MAX(want, s->bars[i] - ek_frame_dt(e) * 1.5f);
  }
  ek_temp_end(t);
}

void ek_game_frame(ek_t *e, void *state) {
  synth_t *s = state;
  if (!s) return;
  const ek_key_t keys[KEYS] = { EK_KEY_Z, EK_KEY_S, EK_KEY_X, EK_KEY_D, EK_KEY_C, EK_KEY_V, EK_KEY_G, EK_KEY_B, EK_KEY_H, EK_KEY_N, EK_KEY_J, EK_KEY_M,
                                EK_KEY_Q, EK_KEY_2, EK_KEY_W, EK_KEY_3, EK_KEY_E, EK_KEY_R, EK_KEY_5, EK_KEY_T, EK_KEY_6, EK_KEY_Y, EK_KEY_7, EK_KEY_U };
  bool down[KEYS];
  for (u32 i = 0; i < KEYS; i++) down[i] = ek_key_down(e, keys[i]);
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (ek_key_pressed(e, EK_KEY_SPACE)) synth_toggle(e, s);
  if (ek_key_pressed(e, EK_KEY_F)) synth_flood(e, s);
  if (ek_key_pressed(e, EK_KEY_F5)) synth_record(s);
  if (ek_key_pressed(e, EK_KEY_RIGHT)) synth_preset(s, s->preset + 1u);
  if (ek_key_pressed(e, EK_KEY_LEFT)) synth_preset(s, s->preset + EK_SYNTH_PRESETS - 1u);
  if (s->flood_end && ek_audio_clock(e) >= s->flood_end) {
    for (u32 i = 0; i < FLOOD; i++) ek_voice_stop(e, s->flood[i]);
    s->flood_end = 0;
  }
  synth_look(e, s);

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  ek_ui_t *ui = ek_ui(e);
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  EK_UI_BOX(ui, "root", .width = EK_UI_PERCENT(1), .height = EK_UI_PERCENT(1), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(12), .gap = 10,
            .floating = { .kind = EK_UI_FLOAT_SCREEN }) {
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 10) {
      ek_ui_title(ui, sp_str_lit("Synth"));
      if (ek_ui_button_icon(ui, sp_str_lit("play"), s->playing ? EK_UI_ICON_STOP : EK_UI_ICON_PLAY, s->playing ? sp_str_lit("Stop") : sp_str_lit("Play")).clicked) synth_toggle(e, s);
      if (ek_ui_button(ui, s->recording ? sp_str_lit("Stop recording##rec") : sp_str_lit("Record MP3##rec")).clicked) synth_record(s);
      if (ek_ui_button(ui, sp_str_lit("Clear steps")).clicked) EK_MEM_ZERO(s->steps, sizeof(s->steps));
      if (s->recording) ek_ui_badge(ui, sp_str_lit("recording"), EK_UI_TONE_BAD);
      ek_ui_spacer(ui);
      ek_ui_labelf(ui, "voices: {}", sp_fmt_uint(ek_synth_playing(s->synth)));
      EK_UI_BOX(ui, "tempo", .width = EK_UI_FIXED(260)) ek_ui_slider(ui, sp_str_lit("Tempo"), &s->bpm, 50, 200);
    }
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 4) {
      const char *names[EK_SYNTH_PRESETS];
      for (u32 i = 0; i < EK_SYNTH_PRESETS; i++) names[i] = ek_synth_preset_name(i);
      u32 preset = s->preset;
      if (ek_ui_segmented(ui, sp_str_lit("preset"), names, EK_SYNTH_PRESETS, &preset).changed) synth_preset(s, preset);
    }
    EK_UI_BOX(ui, "middle", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .gap = 10) {
      ek_ui_scroll_begin(ui, sp_str_lit("patch"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(290), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN,
        .gap = 6, .padding = EK_UI_PAD(10), .background = th->background, .radius = 6, .scroll_y = true });
      synth_patch(s, ui);
      ek_ui_scroll_end(ui);
      EK_UI_BOX(ui, "center", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 10) {
        EK_UI_BOX(ui, "grid", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 4) synth_grid(s, ui);
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 10) {
          EK_UI_BOX(ui, "scope", .width = EK_UI_GROW(), .height = EK_UI_FIXED(110), .background = th->field, .radius = 6, .draw = draw_scope, .user = s) {}
          EK_UI_BOX(ui, "spectrum", .width = EK_UI_GROW(), .height = EK_UI_FIXED(110), .background = th->field, .radius = 6, .draw = draw_spectrum, .user = s) {}
        }
      }
      ek_ui_scroll_begin(ui, sp_str_lit("effects"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(290), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN,
        .gap = 6, .padding = EK_UI_PAD(10), .background = th->background, .radius = 6, .scroll_y = true });
      synth_effects(s, ui);
      ek_ui_scroll_end(ui);
    }
    synth_piano(s, ui, down);
  }
  for (u32 i = 0; i < KEYS; i++) synth_key(s, i, down[i]);
  synth_sequence(e, s);
  if (s->recording && sp_atomic_u32_load(&s->tap->taken, SP_ATOMIC_ACQUIRE) >= TAKE) synth_record(s);
  if (s->wait && --s->wait == 0) synth_save(e, s, ui);
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
