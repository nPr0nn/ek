// Sample 24: video playback (video.md, phase 4). MPEG-1 video + MP2 audio
// (.mpg) decoded through pl_mpeg (ek/video/ek_mpeg1.c), converted I420 -> RGBA
// wide across lanes, uploaded into an RGBA8_SRGB texture with zero GPU stalls,
// and synced to the mixer's audio clock.
//
// Shows both main-stage playback (ek_draw_video) and a live picture-in-picture
// preview inside the UI panel (ek_ui_image with ek_video_texture).
//
//   Space  play / pause     L  toggle loop     S  stop     R  restart
//   Left / Right  seek -1s / +1s     H  hide/show controls     Esc  quit
//
// The clip comes from samples/24_video/make_assets.sh (procedural ffmpeg .mpg).
#include "ek.h"

typedef struct {
  ek_video_t video;
  f32 volume;
  f32 scrub;
  bool loop;
  bool hide_ui;
  ek_color_t tint;
} video_sample_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 24 video playback", .width = 1280, .height = 720, .resizable = true })) {
    return NULL;
  }
  video_sample_t *s = EK_PUSH(ek_arena(e), video_sample_t);
  s->volume = 0.85f;
  s->loop = true;
  s->tint = EK_WHITE;
  s->video = ek_video_load(e, "data/24_video/demo.mpg");
  if (s->video.v) {
    ek_video_set_volume(e, s->video, s->volume);
    ek_video_play(e, s->video, s->loop);
  }
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  video_sample_t *s = state;
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(0x10, 0x12, 0x18, 255));
  ek_ui_t *ui = ek_ui(e);

  ek_video_info_t info = ek_video_info(e, s->video);

  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_H)) s->hide_ui = !s->hide_ui;
    if (s->video.v) {
      if (ek_key_pressed(e, EK_KEY_SPACE)) {
        if (!info.playing) ek_video_play(e, s->video, s->loop);
        else if (info.paused) ek_video_resume(e, s->video);
        else ek_video_pause(e, s->video);
      }
      if (ek_key_pressed(e, EK_KEY_S)) ek_video_stop(e, s->video);
      if (ek_key_pressed(e, EK_KEY_R)) {
        ek_video_seek(e, s->video, 0.0f);
        ek_video_play(e, s->video, s->loop);
      }
      if (ek_key_pressed(e, EK_KEY_L)) {
        s->loop = !s->loop;
        if (info.playing && !info.paused) ek_video_play(e, s->video, s->loop);
      }
      if (ek_key_repeated(e, EK_KEY_LEFT)) ek_video_seek(e, s->video, EK_MAX(info.time - 1.0f, 0.0f));
      if (ek_key_repeated(e, EK_KEY_RIGHT)) ek_video_seek(e, s->video, info.time + 1.0f);
    }
  }

  ek_window_t win = ek_window(e);
  f32 W = (f32)win.width, H = (f32)win.height;
  f32 ui_scale = ek_ui_scale(ui);
  if (ui_scale <= 0.0f) ui_scale = 1.0f;
  f32 panel_px = s->hide_ui ? 0.0f : (310.0f + 32.0f) * ui_scale;
  f32 stage_w = W > panel_px + 220.0f ? (W - panel_px) : W;

  // Fit the video inside the main stage preserving its aspect ratio.
  if (s->video.v && info.width && info.height) {
    f32 pad = 28.0f * ui_scale;
    f32 bar_space = 48.0f * ui_scale;
    f32 avail_w = EK_MAX(stage_w - pad * 2.0f, 64.0f);
    f32 avail_h = EK_MAX(H - pad * 2.0f - bar_space, 64.0f);
    f32 aspect = (f32)info.width / (f32)info.height;
    f32 vw = avail_w, vh = vw / aspect;
    if (vh > avail_h) {
      vh = avail_h;
      vw = vh * aspect;
    }
    ek_rect_t dst = { (stage_w - vw) * 0.5f, (H - bar_space - vh) * 0.5f, vw, vh };
    // Subtle frame border behind the video.
    ek_draw_rect_pro(e, (ek_rect_t){ dst.x - 4, dst.y - 4, dst.width + 8, dst.height + 8 },
                     &(ek_shape_style_t){ .color = EK_COLOR(0x26, 0x2c, 0x3d, 255), .radius = 8.0f });
    ek_draw_video(e, s->video, dst, s->tint);

    // Bottom progress bar under the video.
    f32 frac = info.duration > 0.0f ? EK_CLAMP(info.time / info.duration, 0.0f, 1.0f) : 0.0f;
    ek_rect_t bar = { dst.x, dst.y + dst.height + 16.0f * ui_scale, dst.width, 8.0f * ui_scale };
    ek_draw_rect_pro(e, bar, &(ek_shape_style_t){ .color = EK_COLOR(0x22, 0x27, 0x36, 255), .radius = 4.0f });
    if (frac > 0.001f) {
      ek_draw_rect_pro(e, (ek_rect_t){ bar.x, bar.y, bar.width * frac, bar.height },
                       &(ek_shape_style_t){ .color = EK_COLOR(0x58, 0xc4, 0xdd, 255), .radius = 4.0f });
    }
  } else {
    ek_draw_text(e, "Could not load data/24_video/demo.mpg — run samples/24_video/make_assets.sh",
                 (ek_vec2_t){ 32.0f, H * 0.5f }, 20.0f, EK_COLOR(0xfc, 0x62, 0x8b, 255));
  }

  // Control panel + live ek_ui_image PiP preview.
  if (!s->hide_ui) {
    info = ek_video_info(e, s->video);
    ek_stats_t st = ek_stats(e);
    f32 max_panel_h = EK_MAX(H / ui_scale - 32.0f, 160.0f);
    EK_UI_BOX(ui, "panel", .width = EK_UI_FIXED(310), .height = EK_UI_FIT(.max = max_panel_h),
              .padding = EK_UI_PAD_XY(14, 14), .gap = 8, .scroll_y = true,
              .direction = EK_UI_COLUMN, .background = EK_COLOR(0x16, 0x19, 0x24, 240), .radius = 10,
              .border = EK_COLOR(0x30, 0x37, 0x4a, 255), .border_width = 1,
              .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP, .offset = { -16, 16 } }) {
      ek_ui_heading(ui, sp_str_lit("Video Playback (pl_mpeg)"));
      if (s->video.v) {
        ek_ui_text_weak(ui, sp_str_lit("Live ek_ui_image preview (ek_video_texture):"));
        ek_ui_image(ui, sp_str_lit("pip"), (ek_ui_image_t){ .texture = ek_video_texture(e, s->video), .tint = s->tint },
                    (ek_vec2_t){ 280.0f, 157.5f }, 6.0f);
      }
      ek_ui_separator(ui);

      EK_UI_ROW(ui) {
        bool active = info.playing && !info.paused;
        if (ek_ui_button_accent(ui, active ? sp_str_lit("Pause") : sp_str_lit("Play")).clicked && s->video.v) {
          if (!info.playing) ek_video_play(e, s->video, s->loop);
          else if (info.paused) ek_video_resume(e, s->video);
          else ek_video_pause(e, s->video);
        }
        if (ek_ui_button(ui, sp_str_lit("Stop")).clicked && s->video.v) ek_video_stop(e, s->video);
        if (ek_ui_button(ui, sp_str_lit("-1s")).clicked && s->video.v) ek_video_seek(e, s->video, EK_MAX(info.time - 1.0f, 0.0f));
        if (ek_ui_button(ui, sp_str_lit("+1s")).clicked && s->video.v) ek_video_seek(e, s->video, info.time + 1.0f);
      }

      f32 max_t = info.duration > 0.0f ? info.duration : 6.0f;
      s->scrub = EK_CLAMP(info.time, 0.0f, max_t);
      if (ek_ui_slider(ui, sp_str_lit("Seek (s)"), &s->scrub, 0.0f, max_t).changed && s->video.v &&
          ek_absf(s->scrub - info.time) > 0.05f) {
        ek_video_seek(e, s->video, s->scrub);
      }
      if (ek_ui_slider(ui, sp_str_lit("Volume"), &s->volume, 0.0f, 1.5f).changed && s->video.v) {
        ek_video_set_volume(e, s->video, s->volume);
      }
      if (ek_ui_checkbox(ui, sp_str_lit("Loop (L)"), &s->loop).changed && s->video.v && info.playing) {
        ek_video_play(e, s->video, s->loop);
      }
      ek_ui_color(ui, sp_str_lit("Tint"), &s->tint);

      ek_ui_separator(ui);
      const char *st_name = info.ended ? "ended" : (!info.playing ? "stopped" : (info.paused ? "paused" : "playing"));
      ek_ui_labelf(ui, "Clip: {}x{} @ {} fps ({})", sp_fmt_uint(info.width), sp_fmt_uint(info.height),
                   sp_fmt_uint((u32)(info.fps + 0.5f)), sp_fmt_cstr(st_name));
      ek_ui_labelf(ui, "Time: {} / {} s", sp_fmt_float((f64)info.time), sp_fmt_float((f64)info.duration));
      ek_ui_labelf(ui, "Audio: {} Hz ({})", sp_fmt_uint(info.audio_rate),
                   sp_fmt_cstr(info.has_audio ? "MP2 stereo" : "none"));
      ek_ui_labelf(ui, "FPS: {}   render: {} ms", sp_fmt_uint((u32)(ek_fps(e) + 0.5f)), sp_fmt_float((f64)st.render_ms));
    }
  }

  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  video_sample_t *s = state;
  if (s && s->video.v) ek_video_unload(e, s->video);
}
