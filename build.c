// What there is to build in this repo. The build system is ek/builder: its
// README.md says how to use it, here and in your own games.
//
//   clang build.c -o build      once; then ./build help
//   ./build run 25_latex         ./build run -web 25_latex         ./build run path/to/game
#include "ek/builder/ek_build_engine.c"

#define WARNINGS                                                                                             \
  "-std=c11 -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wdouble-promotion -Wvla "                 \
  "-Wimplicit-fallthrough -Wstrict-prototypes -fno-strict-aliasing -D_DEFAULT_SOURCE -O2 -g -Iek -isystem ek/_vendors "

// The tools' programs: they use the full sp.h and libc, and never ship.
static void tool(ek_build_t *b, const c8 *name, const c8 *help, const c8 *source, const c8 *flags, const c8 *libs) {
  ek_build_program(b, &(ek_build_program_t){ .name = name, .help = help, .group = "tools", .sources = { source },
    .flags = ek_build_text(b, "{}{}", sp_fmt_cstr(WARNINGS), sp_fmt_cstr(flags)), .libs = libs, .out_dir = "out/tools", .plain = true });
}

// The unit tests: as a program, under Wine, or as threaded wasm in Node.
static s32 run_tests(ek_build_t *b, const ek_build_program_t *p, ek_build_strs_t args) {
  if (ek_build_target(b) != EK_BUILD_WEB) return ek_build_run_game(b, p, args);
  if (!ek_build_need(b, "node", "the web build's tests run in Node.js")) return 127;
  s32 page = ek_build_exec(b, "node tests/web/gpu_open.mjs", NULL); // the page's own part: which GPU it opens
  if (page) return page;
  return ek_build_exec(b, ek_build_text(b, "node tests/wasm_threads/run_tests.mjs {}", sp_fmt_cstr(ek_build_out(b, ""))), NULL);
}

// Everything, the unit tests, then the automation checks, with the sanitizers (-verification). "All lanes" there is what EK_LANES says, 2 if it doesn't:
// the machine stays usable.
static s32 check(ek_build_t *b, ek_build_strs_t args) {
  (void)args;
  if (ek_build_target(b) != EK_BUILD_LINUX) {
    sp_log_err("check runs on Linux builds only");
    return 2;
  }
  if (ek_build_mode(b) != EK_BUILD_VERIFICATION) return ek_build_rerun(b, EK_BUILD_VERIFICATION);
  if (!ek_build_make(b, NULL)) return 1;
  s32 code = ek_build_exec(b, ek_build_out(b, "ek_tests"), NULL);
  if (code) return code;
  bool lanes = sp_os_env_get(sp_str_lit("EK_LANES")).len > 0;
  return ek_build_exec(b, "nice -n 15 tests/automation/run.sh", lanes ? NULL : "EK_LANES=2");
}

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);

  ek_build_game(b, &(ek_build_game_t){ .name = "ek_tests", .source = "tests/ek_tests.c", .test = true, .run = run_tests });
  if (ek_build_target(b) == EK_BUILD_LINUX) ek_build_game(b, &(ek_build_game_t){ .name = "test_unload", .source = "tests/automation/unload.c" }); // run.sh's
  ek_build_games_in(b, "samples");
  ek_build_games_in(b, "games");
  ek_build_games_in(b, "apps");
  ek_build_copy_dir(b, "tests/data", ek_build_out(b, "data/tests")); // Twemoji, test sounds: for samples that show them

  // The tools are for this machine: the base layer and pure services (EK_BASE_ONLY) with its platform's defines.
  bool linux_host = ek_build_host() == EK_BUILD_LINUX;
  const c8 *engine = linux_host ? "-DEK_PLATFORM_LINUX -DEK_WSI_X11 -DEK_WSI_WAYLAND -DEK_GPU_VULKAN"
                                : "-DEK_PLATFORM_WIN32 -DEK_WSI_WIN32 -DEK_GPU_VULKAN -DUNICODE -D_UNICODE -DNOMINMAX";
  const c8 *libs = linux_host ? "-ldl -lpthread -lm" : "";
  tool(b, "ek_serve", "serves a web build", "tools/serve/ek_serve.c", "", "");
  tool(b, "ek_audioconv", "WAV, QOA and Ogg to QOA or WAV", "tools/audio/ek_audioconv.c", engine, libs);
  tool(b, "ui_bench", "times the UI's build and layout", "tools/testing/ui_bench.c", engine, libs);
  tool(b, "codec_bench", "times our codecs' encoding and decoding", "tools/testing/codec_bench.c", engine, libs);
  tool(b, "world_bench", "times entities and components", "tools/testing/world_bench.c", engine, libs);
  tool(b, "font_bench", "times the font reader; hashes of its answers", "tools/testing/font_bench.c", engine, libs);
  if (linux_host) { // they drive Linux: X11 windows, and a uinput gamepad
    tool(b, "xdrive", "drives X11 windows (tests)", "tools/testing/xdrive.c", "", "-lX11 -lXtst");
    tool(b, "padsim", "a virtual gamepad (tests)", "tools/testing/padsim.c", "", "");
  }

  ek_build_command(b, "check", "everything: the build, the unit tests, the automation checks", check);
  return ek_build_finish(b);
}
