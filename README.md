# ek

A game engine in C11: 2D and 3D rendering, text, vector graphics, UI, audio and video behind one header, on Linux,
Windows and the web. It is a unity build with no package manager and no installed dependencies beyond clang and a
shader compiler, and it runs every frame on all your cores.

<table>
  <tr>
    <td><img src="media/3d.png" alt="3D scene: lit, shadowed shapes under a spiral of thousands of cubes"></td>
    <td><img src="media/ui.png" alt="An application dashboard made with ek's UI"></td>
  </tr>
  <tr>
    <td><img src="media/game-ui.png" alt="A game menu drawn by the game's own UI skin"></td>
    <td><img src="media/math.png" alt="Typeset LaTeX formulas: an integral, a series and a matrix"></td>
  </tr>
  <tr>
    <td><img src="media/vector.png" alt="Vector shapes, SVG images and colour emoji"></td>
    <td><img src="media/text.png" alt="Text at many sizes, with effects, Arabic and Devanagari"></td>
  </tr>
  <tr>
    <td><img src="media/model.png" alt="A glTF model, the Flight Helmet, lit by the sun and the sky"></td>
    <td><img src="media/image-editor.png" alt="An image editor made with ek: layers, filters, a selection, the history"></td>
  </tr>
</table>

Every image is a screenshot of a program in [`samples/`](samples).

## A game

```c
#include "ek.h"

typedef struct { ek_vec2_t pos; } game_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 720, "hello")) return NULL;
  game_t *g = EK_PUSH(ek_arena(e), game_t);
  g->pos = (ek_vec2_t){ 100, 100 };
  return g;
}

void ek_game_frame(ek_t *e, void *state) {
  game_t *g = state;
  if (ek_key_down(e, EK_KEY_RIGHT)) g->pos.x += 300 * ek_frame_dt(e);
  if (ek_key_down(e, EK_KEY_LEFT)) g->pos.x -= 300 * ek_frame_dt(e);

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(20, 22, 30, 255));
  ek_draw_rect(e, (ek_rect_t){ g->pos.x, g->pos.y, 80, 80 }, EK_COLOR(88, 196, 221, 255));
  ek_draw_text(e, "left and right move it", (ek_vec2_t){ 40, 40 }, 24, EK_WHITE);
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) { (void)e; (void)state; }
```

Save it as `game/main.c`, put the [`ek/`](ek) folder beside it, and describe the build in C too, in `build.c`:

```c
#include "ek/builder/ek_build_engine.c"

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);
  ek_build_game(b, &(ek_build_game_t){ .name = "mygame", .dir = "game" });
  return ek_build_finish(b);
}
```

```sh
clang build.c -o build      # once: it rebuilds itself when build.c changes
./build run                 # the whole engine compiles in about 5 seconds, once
./build run -verification   # with AddressSanitizer and UBSan: finds hidden bugs
./build run -web            # builds for the web, serves it, opens the browser
./build -release            # optimised
./build -windows            # a Windows .exe (from Linux or Windows); -arm64 for Windows on ARM
```

The engine compiles once and your game links it, so after the first build a change takes as long as compiling your
own code. Develop with `-verification`: C hides its worst bugs until a sanitizer points at them. The builder works for any C project, engine or not: [its guide](ek/builder/README.md).

## Try the samples

```sh
git clone https://github.com/nPr0nn/ek.git
cd ek
clang build.c -o build
./build run 25_latex
./build list                # all of them
./build test                # the unit tests
```

You need:

- **clang**, and **[slangc](https://github.com/shader-slang/slang/releases)** (the Slang shader compiler) on `PATH`
  or in `tools/bin/`;
- **Linux:** nothing else to build (the headers ek needs are in `ek/_vendors` or declared where they are used); to
  run, a GPU driver with Vulkan 1.3. X11 or Wayland, Vulkan, PipeWire or ALSA are loaded when the program starts;
- **for the web:** `wasm-ld` (part of LLVM's lld), and a browser with WebGPU;
- **for Windows, from Linux:** `lld-link`, `llvm-rc` and, for ARM64, `llvm-dlltool` (LLVM), and Wine's development
  files;
- **on Windows:** LLVM (clang, lld, llvm-rc) and the Windows SDK (Visual Studio's Build Tools); `clang build.c -o
  build.exe`, then the same commands.

## What is in it

| | |
| - | - |
| **2D** | sprites, textures, render targets, cameras, layers, blend modes, a letterboxed canvas; order is the program's on any number of cores |
| **3D** | glTF-style PBR materials, cascaded and local-light shadows, image-based lighting, instancing, MSAA, HDR tonemapping; cooked glTF models |
| **Vector** | shapes with outlines, gradients, dashes and joins; SVG; paths exact at any zoom; morphs between any two shapes |
| **Text** | shaping, bidirectional text, fallback fonts, colour emoji; atlas, distance fields, or curves straight on the GPU |
| **Math** | LaTeX formulas typeset with TeX's rules; formulas that write themselves and morph into each other |
| **UI** | immediate mode, with layout, docking, tables, forms, charts, text editing, themes and skins; mouse, keyboard, gamepad and touch |
| **Animation** | easings, tweens and timelines as pure functions of time |
| **Images** | load, make, resize, adjust, blur, outline, draw shapes and text on, palettes and dither, pack sprite sheets; PNG, JPEG, BMP, QOI and GIF out; all in linear light, split across cores, the same bytes everywhere |
| **Audio** | our mixer: buses, effects, streaming, sample-exact scheduling; WAV, QOA, Ogg and MP3, saving WAV, QOA and MP3 with our own encoder; oscillators, filters, effects and a 32-voice synthesizer to build sound in code |
| **Video** | recording to `.mp4` (H.264 and AAC) while you play or offline from a replay; `.mpg` playback |
| **Input** | keyboard, mouse, text and IME, gamepads with motion, rumble and lights |
| **Files** | packaged data, atomic saves (IndexedDB on the web), async requests |
| **Testing** | recorded or scripted input replays exactly: same pixels, same sound; headless runs and screenshots |

| Platform | Window | Graphics | State |
| -------- | ------ | -------- | ----- |
| Linux | Wayland, X11 | Vulkan 1.3 | the main platform; native Wayland on Wayland desktops (`EK_WINDOWING=x11` for XWayland) |
| Windows 10+ | Win32 | Vulkan 1.3 | x64 and ARM64; cross-built on Linux and tested under Wine (x64); building on Windows is new and untested on a real PC |
| Web | canvas | WebGPU | threads on web workers, with a single-threaded fallback |

ek is young and its API still changes. There is no physics, skeletal animation, scene system or hot reload yet.

## How it is built

- **All cores, always.** A frame runs the same code on every core, meeting at barriers; it narrows to one only
  where it must. The result is the same on any number of them.
- **Arenas only.** No `malloc` or `free` in the engine: every allocation belongs to an arena with a clear lifetime.
- **Explicit context.** No globals: calls take an `ek_t *`. Plain structs, one flat `ek_` namespace.
- **Own code first.** Windowing, input, the UI, the mixer, the AAC and MP3 encoders and the build system are ours;
  dependencies are single files, vendored and pinned.

```
ek/            the engine: all a game needs
  ek.h         the API
  ek_engine.c  the unity root, and the list of parts you can leave out
  builder/     the build system
  shaders/     Slang sources
  _vendors/     third-party code and fonts
samples/       small programs, one per feature
tests/         unit tests, replays, builder checks
tools/         asset cooker, web server, demo renderer
build.c        what there is to build here
```

To strip it, build with `-DEK_NO_VIDEO` or `-DEK_NO_LATEX` and delete those folders; the top of
[`ek/ek_engine.c`](ek/ek_engine.c) says which.

## Licence

ek is under the [MIT licence](LICENSE).

Third-party code and fonts keep their own licences, listed in [`ek/_vendors/VENDORS.md`](ek/_vendors/VENDORS.md). The
built-in fonts are Noto (SIL Open Font License) and Latin Modern Math (GUST Font License). The emoji used as test
data are [Twemoji](tests/data/twemoji/README.md) (CC BY 4.0): they don't ship with games.
