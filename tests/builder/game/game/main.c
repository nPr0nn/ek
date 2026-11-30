#include "ek.h"

void *ek_game_init(ek_t *e) {
  ek_window_open(e, 640, 360, "my game");
  sp_mem_slice_t text = {0};
  if (ek_data_read(e, ek_arena(e), "data/mygame/hello.txt", &text) != EK_OK) ek_quit(e);
  else EK_LOG(EK_LOG_WARN, "game", "read {} bytes", sp_fmt_uint(text.len));
  return ek_arena(e);
}

void ek_game_frame(ek_t *e, void *state) {
  (void)state;
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(20, 22, 30, 255));
  ek_draw_rect(e, (ek_rect_t){ 100, 100, 200, 120 }, EK_WHITE);
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
