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
./build run -hot            # hot reload: save main.c and the running game picks it up
```

The engine compiles once and your game links it, so after the first build a change takes as long as compiling your
own code. Develop with `-verification`: C hides its worst bugs until a sanitizer points at them. The builder works for any C project, engine or not: [its guide](ek/builder/README.md).

**[HOW_TO_USE.md](HOW_TO_USE.md)** teaches the engine: how a game is put together, the rules it lives by (lanes,
arenas, handles, units) and every function in `ek.h`.

## Run the samples

```sh
git clone https://github.com/nPr0nn/ek.git
cd ek
clang build.c -o build        # once: the build system is a C program; it rebuilds itself when build.c changes
./build run 05_shapes         # build one sample and run it
```

`./build` with nothing after it builds every sample; a name builds that one only. The first build compiles the
engine once (a few seconds); after that only what changed is rebuilt.

| Command | What it does |
| ------- | ------------ |
| `./build list` | every sample, test and tool there is to build, with a line on each |
| `./build run 05_shapes` | build and run a sample (`run path/to/game` runs any folder with a `main.c`) |
| `./build run 05_shapes -- --flag` | arguments after `--` go to the program |
| `./build 05_shapes 14_shapes` | build these only, without running them |
| `./build run -verification 05_shapes` | with AddressSanitizer and UBSan (`-O1`): use it while developing |
| `./build run -release 09_stress` | optimised (`-O2`): for measuring speed |
| `./build run -web 05_shapes` | build for the web, serve it on localhost and open the browser |
| `./build -windows` | Windows `.exe` files (cross-built from Linux); `-arm64` for Windows on ARM |
| `./build run -hot 05_shapes` | hot reload: edit the sample's `main.c` or a shader and the running program picks it up |
| `./build test` | the unit tests; `./build check` adds the scripted replay checks |
| `./build help` | every command and option |

Programs land in `out/<target>[-<mode>]/<name>`: `out/linux/05_shapes`, `out/linux-verification/05_shapes`,
`out/linux-release/05_shapes`, `out/windows/05_shapes.exe`. A sample's `data/` folder is copied to
`out/<target>/data/<name>/`, so run them from the repository's root (or with `./build run`).

Environment variables change how a program runs, on any sample:

```sh
EK_PERF=1 ./build run -release 09_stress           # log fps and per-phase times every 2 s
EK_HEADLESS=1 EK_QUIT_AFTER=120 out/linux/05_shapes # no window, 120 frames, exit 0: a smoke test
EK_HEADLESS=1 EK_SCREENSHOT=60:shot.png EK_QUIT_AFTER=61 out/linux/14_shapes   # a PNG of frame 60
EK_RECORD=session.ekin out/linux/22_motion          # record your input; EK_REPLAY=session.ekin plays it back
EK_LANES=1 out/linux/05_shapes                      # one core instead of all of them: the same picture
./build run -web 05_shapes EK_PERF=1                # on the web they are the page's query: ?EK_PERF=1
```

[HOW_TO_USE.md](HOW_TO_USE.md#environment-variables) lists them all.

### The samples

Each is one `main.c` in [`samples/`](samples); its first lines list its keys. Esc quits all of them.

| Sample | What it shows |
| ------ | ------------- |
| `01_window` | every window request on a key (fullscreen, maximize, minimize, sizes, limits, titles, clipboard) and every window event logged |
| `02_triangle` | a triangle from a Slang shader, straight on the GPU layer below `ek.h` |
| `03_keyboard` | a keyboard tester: key events with modifiers and repeats, typed text with its codepoints |
| `04_mouse` | a mouse tester: position, buttons, wheel, cursor shapes, hidden cursor, relative mode |
| `05_shapes` | the basic drawing API: rects, quads, translucency, particles drawn from every core |
| `06_gamepad` | a gamepad tester: sticks, triggers, buttons with each pad's own labels, motion, touchpad, rumble, light bar |
| `07_timing` | fixed timesteps with and without interpolation, frame pacing, present modes, random numbers, a dev UI panel |
| `08_sprites` | pixel art on a letterboxed 320x180 canvas: sprite sheets, a following camera, depth sorting, blend modes, a minimap render target |
| `09_stress` | the 2D renderer under load: up to millions of bouncing sprites, sorted, rotated, many textures (`EK_PERF=1`) |
| `10_text` | fonts, sizes, wrapping, alignment, Arabic and Devanagari, mixed directions, atlas text against GPU curves under a zooming camera |
| `11_platform` | monitors, window icon, opacity, position and focus, key labels in your layout, a text field with IME, file drops, links, idle waiting |
| `12_files` | saves that survive restarts, listing and deleting saves, packaged data read in the background, paths, the file system |
| `13_audio` | WAV, QOA and streamed Ogg on buses, fades, low-pass, an echo effect, sample-exact scheduling, a theremin stream, a synth |
| `14_shapes` | vector shapes: rounded and outlined rects, gradients, soft shadows, rings, arcs, polygons, dashed lines, splines; zoom with the wheel |
| `15_vector` | paths from curves and SVG path data, joins, marching ants, textured shapes, SVG images, colour emoji |
| `16_ui` | the UI as a developer tool: menus, toolbar, docking, every widget, text editing, trees, tables, modals, the file dialog |
| `17_game_ui` | the same UI redrawn as a game menu by a theme and a skin function, made for a gamepad |
| `18_3d` | the 3D renderer: PBR materials, sun shadows, point and spot lights, sky lighting, glass, instancing, mouse picking |
| `20_system_monitor` | a system monitor app: processes, CPU, memory, network and disks in docked windows with live plots |
| `21_ui_apps` | an app made with the UI: a dashboard with charts and tables, an inbox, a component gallery, settings, a command palette (Ctrl+K) |
| `22_motion` | animation as a function of time: text that writes itself, shape and word morphs, staggered motion, every easing curve; scrub it |
| `23_live_capture` | recording to `.mp4` while you play (F9), with sound, without stalling the game |
| `24_video` | `.mpg` video playback with sound, on the stage and inside a UI panel |
| `25_latex` | LaTeX formulas typeset and morphed into each other, shapes into text into math, 3D meshes into 2D outlines, a live editor |
| `26_synth` | the DSP kit: a synthesizer on the keyboard, a step sequencer, effects, scope and spectrum, recording to MP3 |
| `27_image_editor` | an image editor: layers, brushes, selections, filters, history, PNG/JPEG/GIF/QOI out; drop an image on it |
| `28_model` | a cooked glTF model (the Flight Helmet) with all its material maps, under the sun and the sky |
| `29_physics_2d` | 2D rigid-body physics: Box2D's samples, one per file, in a browser like Box2D's app (`[` `]` change demo) |
| `30_network` | Networking: host a table or join one with its code; everyone's cursor on every screen, round trips measured; `--self-test` and a two-process echo for the checks |
| `31_pixel_splats` | Pixel-art splats: a low-poly island turned into 58k surface discs, sorted on the GPU (compute) or across lanes, drawn small and scaled up through a game shader (`pixel_art.bento`: a median-cut palette, dither, ink outlines) |
| `32_grass` | Fields of grass: rolling hills under a low sun, ~150k blades made on the GPU from their index alone (clumps, Bézier spines, gusts of wind, light through the blades) by the game's own scene programs (`grass.bento`, `terrain.bento`), lit with the scene's shadows, sky and fog |
| `33_fluids` | 2D fluids on compute shaders, in five scenes (Tab): a cave of water two ways, a grid (Eulerian: MAC grid, pressure split into an exact hydrostatic part and a solved remainder, volume of fluid kept exactly) or particles (SPH, each bin gathering its neighbours); a harbour where crates, barrels, planks and a boat float and stones sink (`ek_phys2d` bodies, pushed by the water's pressure read back from the GPU, pushing it in turn; grab and drop them); smoke rising from vents; fire burning fuel into heat and soot; a wind tunnel shedding vortices. Dark pixel art with glowing water, flames and embers, or the fluid's density, velocity, pressure, vorticity and temperature with arrows; pour, push, build and dig with the mouse. `--bench` times the solvers' steps |
| `34_radiance_cascades` | 2D global illumination on compute shaders, by a holographic solver and radiance cascades mixed (G switches): coloured lamps, spotlights and lasers to drag, walls to draw that cast soft shadows and bounce coloured light, sky and sun; caustics traced on the lanes through glass, lenses, prisms (a rainbow by dispersion) and mirrors (a nephroid in a ring); fog, smoke and beam splitters. Eleven scenes (Tab); GPU time a stage in the panel, `--bench` and `--check` (headless); debug views of the fluence, one cascade level, the distance field and the caustics; probes and their intervals drawn at the mouse; the bilinear fix on and off |
| `35_game_kit` | What most 2D games write again: actions bound to keys and pads and bound again while it runs (Tab, kept in a save), an autotiled cave to run about in, sprite-sheet clips, dust, sparks, a flame, a trail, and a crystal whose hum pans and fades as you move |
| `36_reflect` | One description of a struct and what comes with it: a panel that edits it, saves newer versions still read, JSON to copy and paste, undo; built with `-hot`, the state survives changes to its structs |
| `37_world` | Entities and components: stations cloned from a prefab, their guns as children, shoot rocks that break apart, every system on every core; hold R to go back in time (a snapshot every other tick), F5 and F9 to save and load the world |

Samples `01` to `04` test the layers under `ek.h` and include the engine's source themselves; the rest use `ek.h`
only, like a game.

### What you need

- **clang**; the engine's shaders are Bento's, compiled by our own `ek_shaderc`. **[slangc](https://github.com/shader-slang/slang/releases)**
  (the Slang shader compiler, on `PATH` or in `tools/bin/`) only for `./build -slang` or a game's own `.slang` shaders;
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
| **Physics** | 2D rigid bodies, shapes, joints, sensors and queries: a port of Box2D, deterministic on any number of cores |
| **Input** | keyboard, mouse, text and IME, gamepads with motion, rumble and lights |
| **Files** | packaged data, atomic saves (IndexedDB on the web), async requests |
| **Testing** | recorded or scripted input replays exactly: same pixels, same sound; headless runs and screenshots |

| Platform | Window | Graphics | State |
| -------- | ------ | -------- | ----- |
| Linux | Wayland, X11 | Vulkan 1.3 | the main platform; native Wayland on Wayland desktops (`EK_WINDOWING=x11` for XWayland) |
| Windows 10+ | Win32 | Vulkan 1.3 | x64 and ARM64; cross-built on Linux and tested under Wine (x64); building on Windows is new and untested on a real PC |
| Web | canvas | WebGPU | threads on web workers, with a single-threaded fallback |

ek is young and its API still changes. There is no 3D physics, skeletal animation or scene system yet.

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
HOW_TO_USE.md  the guide to the engine and its API
tests/         unit tests, replays, builder checks
tools/         asset cooker, web server, demo renderer
build.c        what there is to build here
```

To strip it, build with `-DEK_NO_VIDEO`, `-DEK_NO_LATEX` or `-DEK_NO_WORLD` and delete those folders; the top of
[`ek/ek_engine.c`](ek/ek_engine.c) says which.

## Licence

ek is under the [MIT licence](LICENSE).

Third-party code and fonts keep their own licences, listed in [`ek/_vendors/VENDORS.md`](ek/_vendors/VENDORS.md). The
built-in fonts are Noto (SIL Open Font License) and Latin Modern Math (GUST Font License). The emoji used as test
data are [Twemoji](tests/data/twemoji/README.md) (CC BY 4.0): they don't ship with games.
