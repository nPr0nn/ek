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
//   ./build run          ./build run -web          ./build -windows -release          ./build -windows -arm64
//
// The engine compiles once per target and mode into one object, which every
// game links. A game that includes ek_engine.c itself is built alone.

#include "ek_build.h"

// Windows executables: what Explorer and Task Manager show, and how they start. Every field may stay zero.
typedef enum {
  EK_BUILD_CONSOLE_DEFAULT, // a console window in every mode but -release
  EK_BUILD_CONSOLE_ALWAYS,  // a console program (its logs show where it starts)
  EK_BUILD_CONSOLE_NEVER,   // a window program in every mode (logs still reach a console it was started from)
} ek_build_console_t;

typedef struct {
  const c8 *icon;        // a .ico, or a .png (square, 256x256 is best): the program's icon and its window's
  const c8 *version;     // "1.2.3" (up to four numbers): the file and product version; default "0.1.0"
  const c8 *company;     // default "ek"
  const c8 *product;     // default the game's name
  const c8 *description; // what Task Manager lists; default the game's name
  const c8 *copyright;
  ek_build_console_t console;
} ek_build_windows_t;

// A game, sample or test. At least dir or source; the rest has defaults.
typedef struct {
  const c8 *name;   // the folder's name
  const c8 *dir;    // its folder: main.c, data/ and shaders (*.bento, *.slang)
  const c8 *source; // dir/main.c; it may include the game's other .c files
  const c8 *sources[EK_BUILD_MAX]; // more .c files, compiled on their own
  const c8 *shaders[EK_BUILD_MAX]; // more folders of shaders (an engine extension's): each folder's go to
                                   // <out>/data/<the folder's name>/. In a folder called shaders they sit beside the
                                   // engine's own (data/shaders/): prefix their names
  const c8 *data;   // dir/data; copied to <out>/data/<name>/
  const c8 *assets; // dir/assets; cooked into <out>/data/<name>/ (glTF: .gltf with its files, .glb -> .ekmodel,
                    // at the same place inside; letters drawn as text: .grid -> .ttf), not copied
  const c8 *flags;  // compiling the game: "-Igame/include"
  const c8 *libs;   // linking it
  const c8 *group;  // see ek_build_program_t
  const c8 *help;
  bool test;
  ek_build_run_fn *run; // instead of the builder's
  ek_build_windows_t windows;
} ek_build_game_t;

ek_build_program_t *ek_build_game(ek_build_t *b, const ek_build_game_t *game);
// Every folder in dir that has a main.c.
void                ek_build_games_in(ek_build_t *b, const c8 *dir);
// Defines for the engine and every game: "-DEK_NO_VIDEO -DEK_NO_LATEX" (what there is: ek/ek_engine.c).
void                ek_build_engine_flags(ek_build_t *b, const c8 *flags);
// x86-64 builds (Linux, Windows x64) use AVX2 unless a game's build.c says false here (or the command line says
// -no-avx2): then they run on CPUs from before ~2013 too, the physics solver 4 wide. Results are the same.
void                ek_build_engine_avx2(ek_build_t *b, bool on);
// The engine's folder (ek), from build.c's.
const c8           *ek_build_engine_dir(ek_build_t *b);
// Serves the web build and opens path ("?sample=x") in the browser. Never returns, unless it can't.
s32                 ek_build_serve(ek_build_t *b, const c8 *path);

#endif
