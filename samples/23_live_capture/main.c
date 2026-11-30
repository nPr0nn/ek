// Sample 23: live video capture (video.md, phase 3). Interactive visual +
// audio playground with real-time OBS-style recording:
//   - 4-slot async GPU readback ring (zero GPU stalls)
//   - wide RGBA/BGRA -> I420 conversion across all lanes
//   - dedicated encoder thread fed through a bounded ring
//   - live audio tapped directly from the mixer's output ring
//   - variable frame timing in faststart .mp4 (H.264 + AAC-LC), .mov (H.264 + PCM), or .y4m
//
//   F9 / R  start or stop live recording     Space  pause motion     M  mute synth
//   Click / Drag  spawn glowing particles    H  hide/show control panel   Esc  quit
#include "ek.h"

#define MAX_SPARKS 256u

typedef struct {
  ek_vec2_t pos, vel;
  f32 life, max_life, radius;
  ek_color_t color;
} spark_t;

// Procedural stereo synth running on the audio thread so live capture records
// real mixed audio alongside the animation.
typedef struct {
  sp_atomic_u32_t muted;
  sp_atomic_u32_t pulse_bits; // f32 energy 0..1 back to visuals
  u64 sample;
  f32 phase_lead, phase_bass;
} live_synth_t;

static void live_synth_fn(void *user, f32 *frames, u32 count, u32 rate) {
  live_synth_t *sy = user;
  bool muted = sp_atomic_u32_load(&sy->muted, SP_ATOMIC_RELAXED) != 0u;
  const f32 chords[4][4] = {
    { 220.00f, 261.63f, 329.63f, 440.00f }, // Am
    { 174.61f, 220.00f, 261.63f, 349.23f }, // F
    { 261.63f, 329.63f, 392.00f, 523.25f }, // C
    { 196.00f, 246.94f, 293.66f, 392.00f }, // G
  };
  const f32 basses[4] = { 110.00f, 87.31f, 130.81f, 98.00f };
  f32 inv_rate = 1.0f / (f32)rate;
  f32 peak = 0.0f;
  for (u32 i = 0; i < count; i++) {
    f64 t = (f64)sy->sample * (f64)inv_rate;
    u32 chord = ((u32)(t * 0.5)) & 3u;
    u32 step = ((u32)(t * 8.0)) & 3u;
    f32 step_t = (f32)(t * 8.0 - (f64)(u64)(t * 8.0));
    f32 beat_t = (f32)(t * 2.0 - (f64)(u64)(t * 2.0));
    f32 env_lead = ek_exp2f(-10.0f * step_t);
    f32 env_kick = ek_exp2f(-14.0f * beat_t);

    sy->phase_lead += chords[chord][step] * inv_rate;
    sy->phase_lead -= ek_floorf(sy->phase_lead);
    sy->phase_bass += basses[chord] * inv_rate;
    sy->phase_bass -= ek_floorf(sy->phase_bass);

    f32 lead = (2.0f * ek_absf(2.0f * sy->phase_lead - 1.0f) - 1.0f) * env_lead * 0.16f;
    f32 bass = ek_sinf(sy->phase_bass * 6.2831853f) * (0.45f + 0.55f * env_kick) * 0.22f;
    f32 kick = ek_sinf(beat_t * 6.2831853f * (120.0f - 85.0f * beat_t)) * env_kick * 0.20f;
    f32 l = muted ? 0.0f : (lead * 0.85f + bass * 0.65f + kick);
    f32 r = muted ? 0.0f : (lead * 0.55f + bass * 0.90f + kick);
    frames[i * 2u] = l;
    frames[i * 2u + 1u] = r;
    f32 mag = EK_MAX(ek_absf(l), ek_absf(r));
    if (mag > peak) peak = mag;
    sy->sample++;
  }
  u32 pbits = 0;
  EK_MEM_COPY(&pbits, &peak, sizeof(pbits));
  sp_atomic_u32_store(&sy->pulse_bits, pbits, SP_ATOMIC_RELAXED);
}

typedef struct {
  live_synth_t *synth;
  ek_voice_t synth_voice;
  spark_t sparks[MAX_SPARKS];
  u32 next_spark;
  ek_rng_t rng;
  f32 anim_t;
  bool paused, muted, hide_ui;
  // Capture settings
  u32 format_idx; // 0: .mp4 (H.264+AAC), 1: .mov (H.264+PCM), 2: .y4m
  f32 quality;    // 40..95
  f32 speed;      // 1..10
  bool record_audio;
  u32 clip_number;
  c8 last_path[256];
} live_cap_t;

static void spawn_spark(live_cap_t *s, ek_vec2_t pos, f32 speed_mul) {
  const ek_color_t palette[4] = {
    { 0x58, 0xc4, 0xdd, 255 },
    { 0xfc, 0x62, 0x8b, 255 },
    { 0xf5, 0xc5, 0x42, 255 },
    { 0x83, 0xc1, 0x67, 255 },
  };
  spark_t *p = &s->sparks[s->next_spark++ % MAX_SPARKS];
  f32 ang = ek_rng_f32(&s->rng) * 6.2831853f;
  f32 spd = (80.0f + ek_rng_f32(&s->rng) * 260.0f) * speed_mul;
  *p = (spark_t){
    .pos = pos,
    .vel = { ek_cosf(ang) * spd, ek_sinf(ang) * spd },
    .life = 0.0f,
    .max_life = 0.7f + ek_rng_f32(&s->rng) * 0.9f,
    .radius = 4.0f + ek_rng_f32(&s->rng) * 10.0f,
    .color = palette[ek_rng_u32(&s->rng) & 3u],
  };
}

static void toggle_capture(ek_t *e, live_cap_t *s) {
  if (ek_capturing(e)) {
    ek_capture_stop(e);
    return;
  }
  const char *const exts[3] = { "mp4", "mov", "y4m" };
  s->clip_number++;
  sp_str_r pr = sp_fmt_buf(s->last_path, sizeof(s->last_path) - 1u, "live_capture_{}.{}",
                           sp_fmt_uint(s->clip_number), sp_fmt_cstr(exts[s->format_idx % 3u]));
  if (pr.err) return;
  s->last_path[pr.value.len] = '\0';
  ek_capture_t opts = {
    .quality = (u32)(s->quality + 0.5f),
    .speed = (u32)(s->speed + 0.5f),
    .no_audio = !s->record_audio,
  };
  ek_capture_start(e, s->last_path, &opts);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 23 live capture", .width = 1280, .height = 720, .resizable = true })) {
    return NULL;
  }
  live_cap_t *s = EK_PUSH(ek_arena(e), live_cap_t);
  s->rng = ek_rng_seed(23, 0);
  s->quality = 75.0f;
  s->speed = 7.0f;
  s->record_audio = true;
  s->synth = EK_PUSH(ek_arena(e), live_synth_t);
  s->synth_voice = ek_audio_play_fn(e, live_synth_fn, s->synth, NULL);
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  live_cap_t *s = state;
  f32 dt = ek_frame_dt(e);
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(0x10, 0x13, 0x1c, 255));
  ek_ui_t *ui = ek_ui(e);

  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_F9) || ek_key_pressed(e, EK_KEY_R)) toggle_capture(e, s);
    if (ek_key_pressed(e, EK_KEY_SPACE)) s->paused = !s->paused;
    if (ek_key_pressed(e, EK_KEY_M)) s->muted = !s->muted;
    if (ek_key_pressed(e, EK_KEY_H)) s->hide_ui = !s->hide_ui;
  }
  sp_atomic_u32_store(&s->synth->muted, s->muted ? 1u : 0u, SP_ATOMIC_RELAXED);
  if (!s->paused) s->anim_t += dt;

  // Interactive sparks on click/drag outside the UI panel.
  if (!ek_ui_wants_mouse(ui) && ek_mouse_down(e, EK_MOUSE_LEFT)) {
    ek_vec2_t mp = ek_mouse_pos(e);
    for (u32 i = 0; i < 3u; i++) spawn_spark(s, mp, 1.0f);
  }

  ek_window_t win = ek_window(e);
  f32 W = (f32)win.width, H = (f32)win.height;
  ek_vec2_t center = { W * 0.40f, H * 0.50f };
  f32 scale = EK_MIN(W, H) / 720.0f;

  // Audio-reactive pulse from the synth thread + mixer peak.
  u32 pbits = sp_atomic_u32_load(&s->synth->pulse_bits, SP_ATOMIC_RELAXED);
  f32 pulse = 0.0f;
  EK_MEM_COPY(&pulse, &pbits, sizeof(pulse));
  ek_vec2_t peak = ek_audio_peak(e);
  f32 energy = EK_CLAMP(EK_MAX(pulse, EK_MAX(peak.x, peak.y)) * 2.0f, 0.0f, 1.0f);

  // Background concentric rings + orbiting neon shapes (visually stresses H.264 motion).
  for (u32 r = 0; r < 6u; r++) {
    f32 rad = (65.0f + (f32)r * 46.0f + energy * 18.0f) * scale;
    u8 a = (u8)(90u - r * 11u);
    ek_draw_ring(e, center, rad - 2.0f * scale, rad, 0.0f, 360.0f, EK_COLOR(0x3a, 0x62, 0x98, a));
  }
  // Audio waveform ribbon across the bottom of the stage.
  ek_vec2_t wave[48];
  for (u32 i = 0; i < 48u; i++) {
    f32 u = (f32)i / 47.0f;
    f32 amp = (14.0f + energy * 48.0f) * scale * ek_sinf(u * EK_PI);
    f32 y = H * 0.84f + ek_sinf(u * 18.0f - s->anim_t * 7.0f) * amp;
    wave[i] = (ek_vec2_t){ W * 0.06f + u * W * 0.68f, y };
  }
  ek_draw_lines_pro(e, wave, 48u, 3.5f * scale, false, &(ek_shape_style_t){
    .color = EK_COLOR(0x58, 0xc4, 0xdd, 220), .color2 = EK_COLOR(0xfc, 0x62, 0x8b, 220),
    .gradient = EK_GRADIENT_LINEAR, .angle = 0.0f, .cap = EK_CAP_ROUND, .join = EK_JOIN_ROUND,
  });

  // 16 orbiting gems + connecting spokes.
  for (u32 i = 0; i < 16u; i++) {
    f32 a = s->anim_t * (0.7f + (f32)(i & 3u) * 0.25f) + (f32)i * (6.2831853f / 16.0f);
    f32 orbit = (110.0f + (f32)(i % 4u) * 58.0f + ek_sinf(s->anim_t * 2.5f + (f32)i) * 14.0f) * scale;
    ek_vec2_t p = { center.x + ek_cosf(a) * orbit, center.y + ek_sinf(a) * orbit };
    ek_color_t col = ek_tween_color(EK_COLOR(0x58, 0xc4, 0xdd, 255), EK_COLOR(0xfc, 0x62, 0x8b, 255),
                                    0.5f + 0.5f * ek_sinf(s->anim_t * 1.3f + (f32)i * 0.5f));
    ek_draw_line_pro(e, center, p, 1.5f * scale, &(ek_shape_style_t){ .color = EK_COLOR(col.r, col.g, col.b, 45) });
    ek_draw_ngon_pro(e, p, 5u + (i % 3u), (14.0f + energy * 9.0f) * scale,
                     &(ek_shape_style_t){ .color = col, .rotation = s->anim_t * 60.0f + (f32)i * 22.0f });
  }
  // Centre pulsing core.
  ek_draw_circle_pro(e, center, (42.0f + energy * 24.0f) * scale, &(ek_shape_style_t){
    .color = EK_COLOR(0xf5, 0xc5, 0x42, 255), .color2 = EK_COLOR(0xfc, 0x62, 0x8b, 255),
    .gradient = EK_GRADIENT_RADIAL, .softness = 3.0f,
  });

  // Update & draw interactive sparks.
  for (u32 i = 0; i < MAX_SPARKS; i++) {
    spark_t *p = &s->sparks[i];
    if (p->max_life <= 0.0f || p->life >= p->max_life) continue;
    p->life += dt;
    if (p->life >= p->max_life) continue;
    p->pos.x += p->vel.x * dt;
    p->pos.y += p->vel.y * dt;
    p->vel.x *= ek_exp2f(-2.2f * dt);
    p->vel.y *= ek_exp2f(-2.2f * dt);
    f32 k = EK_CLAMP(1.0f - p->life / p->max_life, 0.0f, 1.0f);
    ek_color_t c = p->color;
    c.a = (u8)(k * 255.0f);
    ek_draw_circle(e, p->pos, p->radius * k, c);
  }

  // On-canvas REC indicator (top-left, visible in live session).
  ek_capture_stats_t cs = ek_capture_stats(e);
  if (cs.active) {
    bool blink = ((u32)(cs.seconds * 2.0)) % 2u == 0u;
    ek_draw_rect_pro(e, (ek_rect_t){ 20, 20, 210, 38 }, &(ek_shape_style_t){
      .color = EK_COLOR(0x18, 0x10, 0x16, 215), .radius = 8.0f, .outline = 0.0f,
    });
    ek_draw_circle(e, (ek_vec2_t){ 40, 39 }, 7.0f, blink ? EK_COLOR(0xf2, 0x38, 0x47, 255) : EK_COLOR(0x90, 0x20, 0x2a, 255));
    ek_draw_textf(e, (ek_vec2_t){ 56, 30 }, 18.0f, EK_WHITE, "REC  {}s  {}f",
                  sp_fmt_uint((u32)cs.seconds), sp_fmt_uint(cs.frames));
  }

  // Control & telemetry panel.
  if (!s->hide_ui) {
    ek_stats_t st = ek_stats(e);
    EK_UI_BOX(ui, "panel", .width = EK_UI_FIXED(310), .padding = EK_UI_PAD_XY(14, 14), .gap = 8,
              .direction = EK_UI_COLUMN, .background = EK_COLOR(0x16, 0x19, 0x24, 235), .radius = 10,
              .border = EK_COLOR(0x30, 0x37, 0x4a, 255), .border_width = 1,
              .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP, .offset = { -16, 16 } }) {
      ek_ui_heading(ui, sp_str_lit("Live Video Capture"));
      ek_ui_text_weak(ui, sp_str_lit("Async 4-slot GPU readback ring, wide YUV on lanes, dedicated encoder thread & live audio tap."));
      ek_ui_separator(ui);

      if (ek_ui_button_accent(ui, cs.active ? sp_str_lit("Stop Recording (F9)") : sp_str_lit("Start Recording (F9)")).clicked) {
        toggle_capture(e, s);
      }

      const char *const formats[3] = { ".mp4 (H.264 + AAC)", ".mov (H.264 + PCM)", ".y4m (Raw I420)" };
      ek_ui_dropdown(ui, sp_str_lit("Format"), formats, 3, &s->format_idx);
      ek_ui_slider(ui, sp_str_lit("Quality"), &s->quality, 40.0f, 95.0f);
      ek_ui_slider(ui, sp_str_lit("Encoder Speed"), &s->speed, 1.0f, 10.0f);
      ek_ui_checkbox(ui, sp_str_lit("Record Live Audio"), &s->record_audio);
      ek_ui_checkbox(ui, sp_str_lit("Mute Synth (M)"), &s->muted);
      ek_ui_checkbox(ui, sp_str_lit("Pause Motion (Space)"), &s->paused);

      ek_ui_separator(ui);
      ek_ui_labelf(ui, "FPS: {}   game: {} ms   render: {} ms",
                   sp_fmt_uint((u32)(ek_fps(e) + 0.5f)), sp_fmt_float((f64)st.game_ms), sp_fmt_float((f64)st.render_ms));
      if (cs.active) {
        const char *enc_name = cs.hw_encode ? "HW Vulkan Video" : (cs.live ? "SW live async" : "SW offline");
        ek_ui_labelf(ui, "Encoder: {}   {}x{}", sp_fmt_cstr(enc_name),
                     sp_fmt_uint(cs.width), sp_fmt_uint(cs.height));
        ek_ui_labelf(ui, "Frames: {}   Dropped: {}", sp_fmt_uint(cs.frames), sp_fmt_uint(cs.dropped));
        ek_ui_labelf(ui, "Audio frames: {}", sp_fmt_uint(cs.audio_frames));
      } else if (s->last_path[0]) {
        ek_ui_labelf(ui, "Last clip: {}", sp_fmt_cstr(s->last_path));
      } else {
        ek_ui_text_weak(ui, sp_str_lit("Press F9 or click Start. Drag on the canvas to spawn particles."));
      }
    }
  }

  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
