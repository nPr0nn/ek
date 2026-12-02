// A game's whole build: one folder, with the engine beside it.
#include "ek/builder/ek_build_engine.c"

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);
  ek_build_engine_flags(b, "-DEK_NO_VIDEO -DEK_NO_LATEX");
  ek_build_game(b, &(ek_build_game_t){
    .name = "mygame",
    .dir = "game",
    .windows = { .icon = "game/icon.png", .version = "1.2.3", .company = "Test Co", .description = "My Game",
                 .console = EK_BUILD_CONSOLE_NEVER },
  });
  return ek_build_finish(b);
}
