# The builder

A small build system in C for any C project. What there is to build is said in C, in a `build.c` at the root of the
project; clang is the only thing it needs.

```sh
clang build.c -o build      # once: it rebuilds itself when build.c or the builder changes
./build                     # build what changed
./build run hello a b       # build one program and run it
./build run hello -- -v     # after --, every argument is the program's
./build test                # build and run the tests
./build list                # what there is
./build clean               # ./build clean all
./build help
```

## An ek game

Put the engine's folder, `ek/`, beside your game:

```
mygame/
  build.c
  ek/               the engine: copy it, link it, or keep it as a submodule
  game/
    main.c          includes ek.h; may include the game's other .c files
    data/           copied to <out>/data/mygame/
    water.slang     compiled to <out>/data/water.spv (or .wgsl)
    fog.bento       compiled to <out>/data/fog.spv (fog.wgsl on the web) by ek_shaderc
```

```c
#include "ek/builder/ek_build_engine.c"

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);
  ek_build_engine_flags(b, "-DEK_NO_VIDEO");          // parts left out (ek/ek_engine.c says which there are)
  ek_build_engine_avx2(b, false);                     // x86-64: run on CPUs without AVX2 too (AVX2 is the default)
  ek_build_game(b, &(ek_build_game_t){ .name = "mygame", .dir = "game" });
  return ek_build_finish(b);
}
```

```sh
./build run                 # -O0: quick to compile (the engine takes about 5 s, once)
./build run -hot            # hot-reloadable game module: watches sources, shaders, assets and data on save
./build run -verification   # -O1, AddressSanitizer, UBSan: finds hidden bugs
./build run -web            # builds for the web, serves it, opens the browser
./build run -windows        # Wine, on Linux
./build -windows -arm64     # Windows on ARM: out/windows-arm64/
./build -release            # out/linux-release/
./build -release -no-avx2   # x86-64 builds assume AVX2 (CPUs since ~2013); this one runs on older ones too
./build -slang              # a .slang shader (slangc) replaces the .bento one (ek_shaderc) of the same name
```

The engine compiles once per target and mode; after that a change to the game takes as long as compiling the game.
`.sources` adds `.c` files compiled on their own, `.flags` and `.libs` add compile and link flags, `.data` names
another data folder. `assets/` (or `.assets`) holds sources the build cooks into the data: glTF models (`.gltf` with
its buffers and images beside it, or `.glb`) become `.ekmodel` at the same place (`game/assets/ship/ship.gltf` →
`data/mygame/ship/ship.ekmodel`), with the cooker (`ek/cook/ek_cook.c`) built for this machine whatever the
target; letters drawn as text (`.grid`, `ek/text/ek_grid_font.h`) become `.ttf`. Shaders are Slang (`.slang`, through `slangc`) or Bento (`.bento`, through `ek_shaderc`, `ek/shaders/ek_shaderc.c`,
built for this machine like the cooker; Shokado's compiler, so no download: SPIR-V for Vulkan, WGSL for the web). Where a shader is written in both, the `.bento` is built (`-slang`: the `.slang`). A build needs slangc only when it compiles a `.slang`. `.windows` is what a Windows `.exe` says about itself:

```c
ek_build_game(b, &(ek_build_game_t){
  .name = "mygame", .dir = "game",
  .windows = { .icon = "game/icon.png",  // or a .ico; the .exe's icon and its window's
               .version = "1.2.0", .company = "Me", .product = "My Game", .description = "My Game",
               .copyright = "(c) 2026 Me",
               .console = EK_BUILD_CONSOLE_NEVER },  // _DEFAULT: a console but in -release; _ALWAYS
});
``` The engine can also live elsewhere: include it by its path (`"../ek-engine/ek/builder/..."`).

## Any C project

Only `ek/builder` and `ek/_vendors/sp` are needed.

```c
#include "ek/builder/ek_build.c"

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);
  ek_build_library(b, &(ek_build_program_t){ .name = "util", .sources = { "util/a.c", "util/b.c" }, .flags = "-Wall" });
  ek_build_program(b, &(ek_build_program_t){ .name = "hello", .sources = { "main.c" }, .uses = { "util" },
                                             .flags = "-Wall -Iutil", .libs = "-lm" });
  ek_build_program(b, &(ek_build_program_t){ .name = "tests", .sources = { "tests.c" }, .uses = { "util" }, .test = true });
  return ek_build_finish(b);
}
```

Programs like these build for the machine you are on.

## Recipes

A program's fields (`ek_build.h` has them all):

| Field | Does |
| ----- | ---- |
| `.group = "tools"` | built by name, or with the group (`./build tools`), not by a plain `./build` |
| `.test = true` | `./build test` runs it |
| `.out_dir = "bin"` | where it goes, instead of `out/<target>` |
| `.plain = true` | only your flags: no `-O` or sanitizers from the mode |

A generated file, or any other command, is a step. Every compile waits for the project's own steps, so a generated
header is there when it is included:

```c
const c8 *out = ek_build_out(b, "gen/version.h");     // out/linux/gen/version.h
ek_build_step(b, &(ek_build_step_t){ .output = out, .args = { "python3", "version.py", out }, .inputs = { "version.py" } });
```

Files to copy, an option and a command of your own:

```c
ek_build_copy_dir(b, "assets", ek_build_out(b, "assets"));
if (ek_build_flag(b, "-profile", "with the profiler")) ...            // ./build -profile
ek_build_command(b, "deploy", "uploads the release build", deploy);   // ./build deploy staging

static s32 deploy(ek_build_t *b, ek_build_strs_t args) {
  if (!ek_build_make(b, "hello")) return 1;                           // builds first
  return ek_build_exec(b, "rsync -r out/linux-release/ server:", NULL);
}
```

`ek_build_target(b)`, `ek_build_mode(b)`, `ek_build_host()` and `ek_build_capture(b, "pkg-config --cflags x")` are
for build descriptions that differ by platform. A kind of program the builder doesn't know gets a `.plan` of its own
(a function that adds its steps) and a `.run`; `ek_build_engine.c` is nothing but that, so read it as the example.

## Modes

| | Flags | For |
| - | - | - |
| (nothing) | `-O0` | trying things: quick to compile |
| `-verification` | `-O1`, AddressSanitizer, UBSan | developing: finds bad memory use and undefined behaviour. Run your tests with it |
| `-release` | `-O2` | players |
| `-tsan` | `-O1`, ThreadSanitizer | finding data races (Linux) |

Each has its own folder (`out/linux`, `out/linux-verification`, ...), so switching rebuilds nothing. A command that
needs one mode starts with `if (ek_build_mode(b) != m) return ek_build_rerun(b, m);`.

## What it says

The builder always answers: a loading bar while steps run (a line every ten seconds when it isn't a terminal), what
was done or that all was up to date, how the program it ran ended, and for a name or an option it doesn't know, the
closest ones. A tool that isn't installed is named before anything is built, with where to get it:
`ek_build_need(b, "python3", "it makes the version header")` does that for yours. Ctrl+C stops a build cleanly; the
next one carries on. Messages go to standard error, so `./build run hello | sort` sorts only the program's output;
`NO_COLOR` turns colours off.

## What is up to date

A step runs again when its command, the compiler's version, the contents of anything it read (headers too) or its
output aren't what they were. Times don't matter: touching a file rebuilds nothing. `./build -v` says why each step
runs, `-force` runs them all. The state is in `out/<target>/build.txt`.

Steps run on a quarter of the cores (`-j N`) at low priority, so the machine stays usable. `compile_commands.json` is
written for editors.

Limits: clang by default (`-cc gcc` works on Linux desktop; Windows and web builds need clang); a string of flags is split at spaces (no quoting: give paths with spaces through `.sources` or a
step's `.args`); building on Windows (with LLVM and the Windows SDK) runs under Wine but is untested on a real PC.

## The files

| File | Holds |
| ---- | ----- |
| `ek_build.h` | the API |
| `ek_build_engine.h`, `.c` | ek games: toolchains, shaders, the web page, Wine |
| `ek_build.c` | the unity: includes the rest |
| `ek_build_programs.c` | programs, libraries and steps into a build |
| `ek_build_steps.c` | running steps side by side |
| `ek_build_state.c` | what is up to date |
| `ek_build_say.c` | messages, the loading bar, suggestions |
| `ek_build_cli.c` | options, commands, rebuilding itself |
| `ek_build_util.c` | strings, files, processes |
| `ek_build_internal.h` | for `.plan` functions |

`tests/builder/run.sh` checks all this on two small projects, which are also examples to copy.
