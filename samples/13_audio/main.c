// Sample 13: audio through ek.h. A WAV and a QOA effect on an effects bus
// (with an echo written as a bus effect), streamed Ogg music on a music bus
// (fades, pause, a low-pass), an arpeggio scheduled to the exact frame, a
// stream the game writes every frame, and a small synthesizer running as a
// generator voice on the audio thread.
//
//   1 jump (WAV)   2 coin (QOA)   3 coin at a random pitch   Q arpeggio, sample-exact
//   M music on/off   P pause music   L low-pass on the music   E echo on the effects
//   T theremin (a stream: the mouse's x is the pitch)   Z S X D C V G B H N J M  synth keys
//   Left/Right pan the effects   Up/Down master volume   Esc quit
//
// A dev UI panel (ek_ui's default skin) does the same with the mouse: the
// sounds, a piano for the synth (hold a key), the music, both buses' volume,
// the low-pass's cutoff, pan and master volume.
//
// The sounds come from samples/13_audio/make_assets.sh (ffmpeg, then ek_audioconv).
#include "ek.h"

// The synth: lane 0 sets the note and the gate, the audio thread reads them
// (atomics; nothing else is shared) and runs a saw through a low-pass with
// an envelope and a little glide.
typedef struct {
  sp_atomic_u32_t freq_bits; // f32 bits
  sp_atomic_u32_t gate;
  f32 phase, freq, env, lp; // the audio thread's own
} synth_t;

static void synth_fn(void *user, f32 *frames, u32 count, u32 rate) {
  synth_t *s = user;
  u32 bits = sp_atomic_u32_load(&s->freq_bits, SP_ATOMIC_RELAXED);
  f32 target;
  EK_MEM_COPY(&target, &bits, sizeof(target));
  bool gate = sp_atomic_u32_load(&s->gate, SP_ATOMIC_RELAXED) != 0;
  if (s->freq == 0.0f) s->freq = target;
  for (u32 i = 0; i < count; i++) {
    s->freq += (target - s->freq) * 0.003f;
    s->env = gate ? s->env + (1.0f - s->env) * 0.004f : s->env * 0.9996f;
    s->phase += s->freq / (f32)rate;
    s->phase -= ek_floorf(s->phase);
    f32 saw = 2.0f * s->phase - 1.0f;
    s->lp += (0.05f + 0.25f * s->env) * (saw - s->lp);
    f32 v = s->lp * s->env * 0.25f;
    frames[i * 2] = v;
    frames[i * 2 + 1] = v;
  }
}

// An echo as a bus effect: a stereo delay line with feedback, run on the
// audio thread over the effects bus.
#define ECHO_FRAMES 14400u // 0.3 s at 48 kHz
typedef struct {
  f32 line[ECHO_FRAMES * 2];
  u32 pos;
} echo_t;

static void echo_fn(void *user, f32 *frames, u32 count, u32 rate) {
  (void)rate;
  echo_t *d = user;
  for (u32 i = 0; i < count; i++) {
    f32 *tap = d->line + d->pos * 2;
    for (u32 c = 0; c < 2; c++) {
      f32 dry = frames[i * 2 + c];
      f32 wet = tap[1 - c]; // ping-pong: the left echo comes back on the right
      frames[i * 2 + c] = dry + 0.45f * wet;
      tap[c] = dry + 0.4f * wet;
    }
    d->pos = (d->pos + 1u) % ECHO_FRAMES;
  }
}

typedef struct {
  ek_sound_t jump, coin, music;
  ek_bus_t sfx, music_bus;
  ek_voice_t music_voice;
  bool lowpass, echo_on;
  f32 pan, volume;
  f32 cutoff, music_volume, sfx_volume; // the panel's
  echo_t *echo;
  synth_t *synth;
  ek_voice_t synth_voice;
  ek_key_t synth_key;
  ek_stream_t theremin;
  ek_voice_t theremin_voice;
  bool theremin_on;
  f64 theremin_phase;
  f32 theremin_freq;
  ek_rng_t rng;
} audio_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1100, 620, "ek 13 audio")) return NULL;
  audio_t *s = EK_PUSH(ek_arena(e), audio_t);
  s->volume = s->music_volume = s->sfx_volume = 1.0f;
  s->cutoff = 600.0f;
  s->rng = ek_rng_seed(13, 0);
  s->sfx = ek_bus_create(e, (ek_bus_t){0});
  s->music_bus = ek_bus_create(e, (ek_bus_t){0});
  s->jump = ek_sound_load(e, "data/13_audio/jump.wav");
  s->coin = ek_sound_load(e, "data/13_audio/coin.qoa");
  s->music = ek_sound_load_pro(e, "data/13_audio/music.ogg", &(ek_sound_desc_t){ .stream = true });
  s->echo = EK_PUSH(ek_arena(e), echo_t);
  s->synth = EK_PUSH(ek_arena(e), synth_t);
  // The synth plays from the start; its gate decides when it sounds.
  s->synth_voice = ek_audio_play_fn(e, synth_fn, s->synth, NULL);
  s->theremin = ek_stream_create(e, 1, 22050, 4096); // its own rate: the mixer resamples
  return s;
}

static void audio_play_sfx(ek_t *e, audio_t *s, ek_sound_t sound, f32 pitch) {
  ek_sound_play_pro(e, sound, &(ek_play_t){ .bus = s->sfx, .pan = s->pan, .pitch = pitch });
}

static void audio_synth_note(audio_t *s, u32 note) {
  f32 freq = 261.63f * ek_powf(2.0f, (f32)note / 12.0f);
  u32 bits;
  EK_MEM_COPY(&bits, &freq, sizeof(bits));
  sp_atomic_u32_store(&s->synth->freq_bits, bits, SP_ATOMIC_RELAXED);
}

// piano: the panel's key pressed this frame (-1: none); held: one is held.
static void audio_synth_keys(ek_t *e, audio_t *s, s32 piano, bool piano_held) {
  // Z..M on a QWERTY keyboard's bottom rows, like a piano: C4 up to B4.
  const ek_key_t keys[12] = { EK_KEY_Z, EK_KEY_S, EK_KEY_X, EK_KEY_D, EK_KEY_C, EK_KEY_V,
                                     EK_KEY_G, EK_KEY_B, EK_KEY_H, EK_KEY_N, EK_KEY_J, EK_KEY_M };
  for (u32 i = 0; i < 12; i++) {
    if (!ek_key_pressed(e, keys[i])) continue;
    audio_synth_note(s, i);
    s->synth_key = keys[i];
  }
  if (piano >= 0) audio_synth_note(s, (u32)piano);
  bool held = (s->synth_key && ek_key_down(e, s->synth_key)) || piano_held;
  sp_atomic_u32_store(&s->synth->gate, held ? 1u : 0u, SP_ATOMIC_RELAXED);
}

// Keeps the theremin's ring about 80 ms ahead with a sine at the mouse's pitch.
static void audio_theremin(ek_t *e, audio_t *s) {
  if (!s->theremin_on) return;
  f32 x = EK_CLAMP(ek_mouse_pos(e).x / (f32)EK_MAX(ek_screen_width(e), 1u), 0.0f, 1.0f);
  f32 target = 220.0f * ek_powf(4.0f, x);
  f32 frames[2048];
  u32 ahead = 4096 - ek_stream_space(e, s->theremin);
  u32 want = ahead < 1764 ? EK_MIN(1764u - ahead, 2048u) : 0; // 80 ms at 22050 Hz
  for (u32 i = 0; i < want; i++) {
    s->theremin_freq += (target - s->theremin_freq) * 0.002f;
    s->theremin_phase += (f64)s->theremin_freq / 22050.0;
    s->theremin_phase -= ek_floor(s->theremin_phase);
    frames[i] = 0.3f * ek_sinf((f32)s->theremin_phase * 6.2831853f);
  }
  ek_stream_write(e, s->theremin, frames, want);
}

static void audio_arpeggio(ek_t *e, audio_t *s) {
  // Four coins a sixteenth apart at 120 BPM, each on its exact frame. 50 ms
  // ahead of the clock, so the first lands in time too.
  u64 beat = ek_audio_rate(e) / 8u;
  u64 at = ek_audio_clock(e) + ek_audio_rate(e) / 20u;
  const f32 steps[4] = { 0, 3, 7, 12 };
  for (u32 i = 0; i < 4; i++) {
    ek_sound_play_pro(e, s->coin, &(ek_play_t){ .bus = s->sfx, .at = at + i * beat, .pitch = ek_powf(2.0f, steps[i] / 12.0f) });
  }
}

static void audio_music(ek_t *e, audio_t *s) {
  if (ek_voice_playing(e, s->music_voice) || ek_voice_paused(e, s->music_voice)) {
    ek_voice_fade_out(e, s->music_voice, 1.0f);
    s->music_voice = (ek_voice_t){0};
  } else {
    s->music_voice = ek_sound_play_pro(e, s->music, &(ek_play_t){ .bus = s->music_bus, .loop = true, .fade_in = 1.0f, .volume = 0.8f });
  }
}

static void audio_pause(ek_t *e, audio_t *s) {
  if (ek_voice_paused(e, s->music_voice)) ek_voice_resume(e, s->music_voice);
  else ek_voice_pause(e, s->music_voice);
}

static void audio_lowpass(ek_t *e, audio_t *s) {
  ek_bus_set_lowpass(e, s->music_bus, s->lowpass ? s->cutoff : 0.0f);
}

static void audio_echo(ek_t *e, audio_t *s) {
  ek_bus_set_effect(e, s->sfx, s->echo_on ? echo_fn : NULL, s->echo);
}

static void audio_theremin_toggle(ek_t *e, audio_t *s) {
  s->theremin_on = !s->theremin_on;
  if (s->theremin_on) {
    s->theremin_freq = 220.0f;
    s->theremin_voice = ek_stream_play(e, s->theremin, NULL);
  } else {
    ek_voice_stop(e, s->theremin_voice);
  }
}

// The dev panel. Returns the piano key pressed this frame (-1: none) and
// whether one is held.
static s32 audio_panel(ek_t *e, audio_t *s, bool *piano_held) {
  ek_ui_t *ui = ek_ui(e);
  s32 piano = -1;
  *piano_held = false;
  f32 width = 380.0f, right = (f32)ek_window(e).width / ek_ui_scale(ui);
  EK_UI_WINDOW(ui, "Mixer", .pos = { right - width - 12.0f, 12.0f }, .width = width, .icon = EK_UI_ICON_PLAY) {
    ek_ui_heading(ui, sp_str_lit("Sounds"));
    EK_UI_ROW(ui) {
      if (ek_ui_button(ui, sp_str_lit("Jump")).clicked) audio_play_sfx(e, s, s->jump, 1.0f);
      if (ek_ui_button(ui, sp_str_lit("Coin")).clicked) audio_play_sfx(e, s, s->coin, 1.0f);
      if (ek_ui_button(ui, sp_str_lit("Random pitch")).clicked) {
        audio_play_sfx(e, s, s->coin, ek_powf(2.0f, (f32)ek_rng_range(&s->rng, -12, 12) / 12.0f));
      }
      if (ek_ui_button(ui, sp_str_lit("Arpeggio")).clicked) audio_arpeggio(e, s);
    }
    ek_ui_heading(ui, sp_str_lit("Synth"));
    const char *names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    for (u32 row = 0; row < 2; row++) { // hold a key: the note sounds while it is down
      EK_UI_ROW(ui) {
        for (u32 i = row * 6u; i < row * 6u + 6u; i++) {
          ek_ui_signal_t key = ek_ui_button(ui, sp_cstr_as_str(names[i]));
          if (key.pressed) piano = (s32)i;
          *piano_held = *piano_held || key.down;
        }
      }
    }
    if (ek_ui_toggle(ui, sp_str_lit("Theremin (the mouse's x is the pitch)"), &s->theremin_on).changed) {
      s->theremin_on = !s->theremin_on; // the toggle flipped it; the function flips and starts or stops
      audio_theremin_toggle(e, s);
    }
    ek_ui_heading(ui, sp_str_lit("Music"));
    EK_UI_ROW(ui) {
      bool on = ek_voice_playing(e, s->music_voice) || ek_voice_paused(e, s->music_voice);
      if (ek_ui_button(ui, on ? sp_str_lit("Stop") : sp_str_lit("Play")).clicked) audio_music(e, s);
      ek_ui_disabled_push(ui, !on);
      if (ek_ui_button(ui, ek_voice_paused(e, s->music_voice) ? sp_str_lit("Resume") : sp_str_lit("Pause")).clicked) audio_pause(e, s);
      ek_ui_disabled_pop(ui);
    }
    EK_UI_FORM(ui, "mix") {
      if (ek_ui_slider(ui, sp_str_lit("Music volume"), &s->music_volume, 0.0f, 1.0f).changed) {
        ek_bus_set_volume(e, s->music_bus, s->music_volume);
      }
      EK_UI_FORM_ROW(ui, "Low-pass") {
        if (ek_ui_checkbox(ui, sp_str_lit("##lowpass"), &s->lowpass).changed) audio_lowpass(e, s);
      }
      if (ek_ui_slider(ui, sp_str_lit("Cutoff (Hz)"), &s->cutoff, 100.0f, 5000.0f).changed && s->lowpass) audio_lowpass(e, s);
      if (ek_ui_slider(ui, sp_str_lit("Effects volume"), &s->sfx_volume, 0.0f, 1.0f).changed) ek_bus_set_volume(e, s->sfx, s->sfx_volume);
      EK_UI_FORM_ROW(ui, "Echo") {
        if (ek_ui_checkbox(ui, sp_str_lit("##echo"), &s->echo_on).changed) audio_echo(e, s);
      }
      ek_ui_slider(ui, sp_str_lit("Effects pan"), &s->pan, -1.0f, 1.0f);
      if (ek_ui_slider(ui, sp_str_lit("Master volume"), &s->volume, 0.0f, 1.0f).changed) ek_audio_set_volume(e, s->volume);
    }
  }
  return piano;
}

void ek_game_frame(ek_t *e, void *state) {
  audio_t *s = state;
  if (!s) return;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (ek_key_pressed(e, EK_KEY_1)) audio_play_sfx(e, s, s->jump, 1.0f);
  if (ek_key_pressed(e, EK_KEY_2)) audio_play_sfx(e, s, s->coin, 1.0f);
  if (ek_key_pressed(e, EK_KEY_3)) audio_play_sfx(e, s, s->coin, ek_powf(2.0f, (f32)ek_rng_range(&s->rng, -12, 12) / 12.0f));
  if (ek_key_pressed(e, EK_KEY_Q)) audio_arpeggio(e, s);
  if (ek_key_pressed(e, EK_KEY_M)) audio_music(e, s);
  if (ek_key_pressed(e, EK_KEY_P)) audio_pause(e, s);
  if (ek_key_pressed(e, EK_KEY_L)) {
    s->lowpass = !s->lowpass;
    audio_lowpass(e, s);
  }
  if (ek_key_pressed(e, EK_KEY_E)) {
    s->echo_on = !s->echo_on;
    audio_echo(e, s);
  }
  if (ek_key_pressed(e, EK_KEY_T)) audio_theremin_toggle(e, s);
  if (ek_key_repeated(e, EK_KEY_LEFT)) s->pan = EK_MAX(s->pan - 0.25f, -1.0f);
  if (ek_key_repeated(e, EK_KEY_RIGHT)) s->pan = EK_MIN(s->pan + 0.25f, 1.0f);
  if (ek_key_repeated(e, EK_KEY_UP) || ek_key_repeated(e, EK_KEY_DOWN)) {
    s->volume = EK_CLAMP(s->volume + (ek_key_repeated(e, EK_KEY_UP) ? 0.1f : -0.1f), 0.0f, 1.0f);
    ek_audio_set_volume(e, s->volume);
  }

  const ek_color_t head = EK_COLOR(255, 200, 120, 255), text = EK_COLOR(215, 220, 230, 255),
                   dim = EK_COLOR(150, 155, 170, 255);
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(20, 22, 28, 255));
  bool piano_held;
  s32 piano = audio_panel(e, s, &piano_held);
  audio_synth_keys(e, s, piano, piano_held);
  audio_theremin(e, s);
  ek_draw_text_pro(e, sp_str_lit("Audio"), (ek_vec2_t){ 40, 24 },
                   &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = 32 });
  f32 y = 84;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 15, dim, "{} Hz, clock {} frames ({} s)", sp_fmt_uint(ek_audio_rate(e)),
                sp_fmt_uint(ek_audio_clock(e)), sp_fmt_float((f64)ek_audio_clock(e) / (f64)ek_audio_rate(e)));
  y += 34;

  // Level meters: the loudest sample of the last mix, per side.
  ek_vec2_t peak = ek_audio_peak(e);
  for (u32 c = 0; c < 2; c++) {
    f32 level = c ? peak.y : peak.x;
    ek_draw_rect(e, (ek_rect_t){ 40, y + (f32)c * 18, 400, 12 }, EK_COLOR(40, 44, 54, 255));
    ek_draw_rect(e, (ek_rect_t){ 40, y + (f32)c * 18, 400 * EK_MIN(level, 1.0f), 12 },
                 level > 0.95f ? EK_COLOR(240, 90, 80, 255) : EK_COLOR(110, 210, 140, 255));
  }
  ek_draw_textf(e, (ek_vec2_t){ 452, y + 4 }, 14, dim, "master {}%", sp_fmt_uint((u32)(s->volume * 100.0f + 0.5f)));
  y += 56;

  ek_sound_info_t music = ek_sound_info(e, s->music);
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 18, head, "Music (streamed Ogg Vorbis, {} s)", sp_fmt_float((f64)music.seconds));
  y += 28;
  f32 t = ek_voice_time(e, s->music_voice);
  const char *state_text = ek_voice_playing(e, s->music_voice) ? "playing" : ek_voice_paused(e, s->music_voice) ? "paused" : "stopped";
  ek_draw_rect(e, (ek_rect_t){ 40, y, 400, 8 }, EK_COLOR(40, 44, 54, 255));
  if (music.seconds > 0.0f) ek_draw_rect(e, (ek_rect_t){ 40, y, 400 * t / music.seconds, 8 }, EK_COLOR(120, 170, 255, 255));
  ek_draw_textf(e, (ek_vec2_t){ 452, y - 4 }, 15, text, "{}  {} s{}", sp_fmt_cstr(state_text), sp_fmt_float((f64)t),
                sp_fmt_cstr(s->lowpass ? "   low-pass" : ""));
  y += 40;

  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 18, head, "Effects bus");
  y += 28;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 15, text, "pan {}   echo {}", sp_fmt_float((f64)s->pan),
                sp_fmt_cstr(s->echo_on ? "on" : "off"));
  y += 40;

  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 18, head, "Made in code");
  y += 28;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 15, text, "synth {}   theremin {}{}",
                sp_fmt_cstr(sp_atomic_u32_load(&s->synth->gate, SP_ATOMIC_RELAXED) ? "note on" : "idle"),
                sp_fmt_cstr(s->theremin_on ? "on, " : "off"),
                sp_fmt_cstr(s->theremin_on ? "move the mouse across the window" : ""));
  y += 56;

  const char *help[] = {
    "1 jump (WAV)    2 coin (QOA)    3 coin at a random pitch    Q arpeggio, scheduled to the frame",
    "M music on/off    P pause music    L low-pass on the music    E echo on the effects",
    "T theremin (a stream the game writes)    Z S X D C V G B H N J M  play the synth",
    "Left/Right pan the effects    Up/Down master volume    Esc quit",
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(help); i++) {
    ek_draw_textf(e, (ek_vec2_t){ 40, y }, 15, dim, "{}", sp_fmt_cstr(help[i]));
    y += 24;
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
