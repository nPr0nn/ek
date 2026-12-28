// 1500 textures made, written, drawn and unloaded in one frame, three times: more than the frames in flight can hold,
// and the frame's own commands use every one. The validation layer (dev builds) says so if one is freed too early.
#include "ek.h"

#define UNLOAD_COUNT 1500u

void *ek_game_init(ek_t *e) {
  return ek_window_open(e, 640, 360, "unload") ? ek_arena(e) : NULL;
}

void ek_game_frame(ek_t *e, void *state) {
  if (!state) return;
  u64 frame = ek_frame_index(e);
  bool burst = frame == 5 || frame == 6 || frame == 20;
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_texture_t *textures = EK_PUSH_ARRAY(t.arena, ek_texture_t, UNLOAD_COUNT);
  ek_image_t image = { .rgba = EK_PUSH_ARRAY(t.arena, u8, 64u * 64u * 4u), .width = 64, .height = 64 };
  u32 written = 0;
  for (u32 i = 0; burst && i < UNLOAD_COUNT; i++) textures[i] = ek_texture_create(e, 64, 64, NULL);
  ek_draw_begin(e);
  for (u32 i = 0; burst && i < UNLOAD_COUNT; i++) {
    written += ek_texture_update_rect(e, textures[i], image, (ek_image_rect_t){ 0, 0, 8, 8 });
    ek_draw_texture(e, textures[i], (ek_vec2_t){ (f32)(i % 40u) * 16.0f, (f32)(i / 40u) * 8.0f }, EK_WHITE);
  }
  ek_draw_end(e);
  for (u32 i = 0; burst && i < UNLOAD_COUNT; i++) ek_texture_unload(e, textures[i]);
  ek_temp_end(t);
  if (burst) EK_LOG(EK_LOG_INFO, "unload", "{} textures written, drawn and unloaded", sp_fmt_uint(written));
  if (frame == 60) ek_quit(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
