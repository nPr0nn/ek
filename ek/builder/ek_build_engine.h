#ifndef EK_BUILD_ENGINE_H
#define EK_BUILD_ENGINE_H

// Building ek games, for Linux, Windows and the web, on top of ek_build.h:
//
//   #include "ek/builder/ek_build_engine.c"
//
//   int main(int argc, char **argv) {
//     ek_build_t *b = ek_build_start(argc, argv);
//     ek_build_game(b, &(ek_build_game_t){ .dir = "game" });   // game/main.c, game/data/, game/*.slang
//     return ek_build_finish(b);
//   }
//
//   ./build run          ./build run -web          ./build -windows -release
//
// The engine compiles once per target and mode into one object, which every
// game links. A game that includes ek_engine.c itself is built alone.

#include "ek_build.h"

// A game, sample or test. At least dir or source; the rest has defaults.
typedef struct {
  const c8 *name;   // the folder's name
  const c8 *dir;    // its folder: main.c, data/ and shaders (*.slang)
  const c8 *source; // dir/main.c; it may include the game's other .c files
  const c8 *sources[EK_BUILD_MAX]; // more .c files, compiled on their own
  const c8 *data;   // dir/data; copied to <out>/data/<name>/
  const c8 *flags;  // compiling the game: "-Igame/include"
  const c8 *libs;   // linking it
  const c8 *group;  // see ek_build_program_t
  const c8 *help;
  bool test;
  ek_build_run_fn *run; // instead of the builder's
} ek_build_game_t;

ek_build_program_t *ek_build_game(ek_build_t *b, const ek_build_game_t *game);
// Every folder in dir that has a main.c.
void                ek_build_games_in(ek_build_t *b, const c8 *dir);
// Defines for the engine and every game: "-DEK_NO_VIDEO -DEK_NO_MATH" (what there is: ek/ek_engine.c).
void                ek_build_engine_flags(ek_build_t *b, const c8 *flags);
// The engine's folder (ek), from build.c's.
const c8           *ek_build_engine_dir(ek_build_t *b);
// Serves the web build and opens path ("?sample=x") in the browser. Never returns, unless it can't.
s32                 ek_build_serve(ek_build_t *b, const c8 *path);

#endif
