// The rules for ek games (ek_build_engine.h): the engine's object, shaders,
// fonts and data, and the Linux, Windows and web toolchains.
//
// build.c includes this file; it brings the builder.
#if !defined(EK_BUILD_ENGINE_C)
#define EK_BUILD_ENGINE_C

#include "ek_build.c"
#include "ek_build_engine.h"
#include "../net/ek_serve.c"

typedef struct ek_build_hot_game {
  const ek_build_program_t *program;
  const ek_build_game_t *game;
  ek_build_strs_t objects; // game's own .o/.obj files
  sp_str_t staged;         // Linux: <out>/obj/<name>_hot.so
} ek_build_hot_game_t;

typedef struct {
  sp_str_t dir; // the engine's, from build.c's folder: "ek"
  ek_build_strs_t flags;
  // Worked out once per build.
  u32 planned; // the build it is for
  ek_build_strs_t compile;   // flags for this target and mode
  ek_build_strs_t compile_st; // the web's single-threaded build
  sp_str_t object, object_st;   // the engine's; empty until a game needs it
  sp_str_t vendors, vendors_st; // ek_vendors.c: third-party implementations, compiled once
  sp_str_t wine_lib;
  sp_str_t import_dir; // ARM64 import libraries made from Wine's x64 ones (cross builds); empty: Wine's or the SDK's
  bool ready;
  bool hot; // -hot: hot-reloadable game modules + ek_host
  bool no_avx2; // -no-avx2 or ek_build_engine_avx2(b, false): x86-64 builds for CPUs without AVX2
  bool slang; // -slang: a .slang shader replaces the .bento one of the same name (Bento is the default)
  u8 slangc;  // 0: not looked for yet; 1: found; 2: missing (said once)
  sp_str_t shaderc; // out/tools/ek_shaderc once a build needs it
  sp_str_t host_exe, host_lib, hot_dll_stub;
  sp_da(ek_build_hot_game_t) hot_games;
} ek_build_engine_t;

// The DLLs every Windows program links (all of Windows 10 and later).
static const c8 *const ek_build_windows_libs[] = { "kernel32", "kernelbase", "user32", "gdi32", "shell32", "shcore",
                                                    "dwmapi",   "imm32",      "setupapi", "ole32", "ucrtbase",
                                                    "ws2_32",   "iphlpapi" };

#define EK_BUILD_WARNINGS                                                                                    \
  "-std=c11 -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wdouble-promotion -Wvla "                 \
  "-Wimplicit-fallthrough -Wstrict-prototypes -fno-strict-aliasing -ffp-contract=off"

static bool ek_build_plan_game(ek_build_t *b, const ek_build_program_t *p);
static s32  ek_build_run_game(ek_build_t *b, const ek_build_program_t *p, ek_build_strs_t args);
static bool ek_build_engine_after(ek_build_t *b);
static const ek_build_program_t *ek_build_find_game(ek_build_t *b, sp_str_t name);
static s32  ek_build_cmd_serve(ek_build_t *b, ek_build_strs_t args);
static s32  ek_build_cmd_hot_def(ek_build_t *b, ek_build_strs_t args);
static sp_str_t ek_build_plan_shaderc(ek_build_t *b, ek_build_engine_t *e);

static ek_build_engine_t *ek_build_engine(ek_build_t *b) {
  if (b->engine) return b->engine;
  ek_build_engine_t *e = sp_alloc_type(b->mem, ek_build_engine_t);
  *e = (ek_build_engine_t){ .flags = ek_build_list(b) };
  // This file is <engine>/builder/ek_build_engine.c, as build.c's include named it.
  sp_str_t here = sp_cstr_as_str(__FILE__);
  e->dir = sp_fs_parent_path(sp_fs_parent_path(here));
  if (!e->dir.len) e->dir = EK_S(".");
  b->engine = e;
  b->find = ek_build_find_game;
  b->after = ek_build_engine_after;
  e->hot = ek_build_flag(b, "-hot", "hot-reloadable game module (run watches and rebuilds on save)");
  e->no_avx2 = ek_build_flag(b, "-no-avx2", "x86-64: run on CPUs without AVX2 too (before ~2013); physics is slower");
  e->slang = ek_build_flag(b, "-slang", "compile a .slang shader with slangc where a .bento one has the same name");
  ek_build_command(b, "serve", "serve the web build (-port N, -no-open)", ek_build_cmd_serve);
  ek_build_command(b, "_ek_hot_def", SP_NULLPTR, ek_build_cmd_hot_def);
  return e;
}

void ek_build_engine_avx2(ek_build_t *b, bool on) {
  ek_build_engine(b)->no_avx2 = ek_build_engine(b)->no_avx2 || !on;
}

void ek_build_engine_flags(ek_build_t *b, const c8 *flags) {
  ek_build_push_all(&ek_build_engine(b)->flags, ek_build_words(b, flags));
}

const c8 *ek_build_engine_dir(ek_build_t *b) {
  return ek_build_cstr(b, ek_build_engine(b)->dir);
}

ek_build_program_t *ek_build_game(ek_build_t *b, const ek_build_game_t *game) {
  ek_build_engine(b);
  ek_build_game_t *g = sp_alloc_type(b->mem, ek_build_game_t);
  *g = *game;
  if (!g->source && g->dir) g->source = ek_build_text(b, "{}/main.c", EK_CSTR(g->dir));
  if (!g->source) {
    EK_ERROR(b, "a game needs a dir or a source");
    sp_sys_exit(2);
  }
  if (g->sources[EK_BUILD_MAX - 1u]) { // C drops the initializers past an array's end
    EK_ERROR(b, "{} may list {} sources at most: raise EK_BUILD_MAX", EK_CSTR(g->name ? g->name : "a game"), sp_fmt_uint(EK_BUILD_MAX - 1u));
    sp_sys_exit(2);
  }
  if (!g->name) g->name = ek_build_cstr(b, sp_fs_get_name(sp_cstr_as_str(g->dir ? g->dir : g->source)));
  if (!g->data && g->dir) g->data = ek_build_text(b, "{}/data", EK_CSTR(g->dir));
  if (!g->assets && g->dir) g->assets = ek_build_text(b, "{}/assets", EK_CSTR(g->dir));
  return ek_build_program(b, &(ek_build_program_t){ .name = g->name, .help = g->help, .group = g->group, .sources = { g->source },
    .test = g->test, .plan = ek_build_plan_game, .run = g->run ? g->run : ek_build_run_game, .user = g });
}

static void ek_build_declare_game(ek_build_t *b, const c8 *name, const c8 *path) {
  ek_build_game(b, &(ek_build_game_t){ .name = name, .dir = path });
}

void ek_build_games_in(ek_build_t *b, const c8 *dir) {
  ek_build_engine(b);
  ek_build_each_dir(b, dir, ek_build_declare_game);
}

// A name nobody declared: a folder with a main.c, from where the build was started.
static const ek_build_program_t *ek_build_find_game(ek_build_t *b, sp_str_t name) {
  sp_str_t path = sp_fs_is_absolute(name) ? name : EK_F(b, "{}/{}", EK_STR(b->start_dir), EK_STR(name));
  sp_str_t full = {0};
  if (!ek_build_has_dir(path) || sp_fs_canonicalize_path(b->mem, path, &full) != SP_OK) return SP_NULLPTR;
  if (!ek_build_has_file(EK_F(b, "{}/main.c", EK_STR(full)))) {
    EK_ERROR(b, "{} is a folder, but there is no main.c in it", EK_STR(name));
    b->explained = true;
    return SP_NULLPTR;
  }
  sp_str_t base = sp_fs_get_name(full);
  sp_da_for(b->programs, i) if (sp_str_equal_cstr(base, b->programs[i]->name)) {
    // The same folder named by its path, or another program with a taken name (both would be <out>/<name>).
    const ek_build_game_t *g = b->programs[i]->plan == ek_build_plan_game ? b->programs[i]->user : SP_NULLPTR;
    sp_str_t there = {0};
    if (g && g->dir && sp_fs_canonicalize_path(b->mem, sp_cstr_as_str(g->dir), &there) == SP_OK && sp_str_equal(there, full)) return b->programs[i];
    EK_ERROR(b, "{}: there is already a program called {}", EK_STR(full), EK_STR(base));
    b->explained = true;
    return SP_NULLPTR;
  }
  return ek_build_game(b, &(ek_build_game_t){ .name = ek_build_cstr(b, base), .dir = ek_build_cstr(b, full) });
}

// --- shaders and data ---

static sp_str_t ek_build_slangc(ek_build_t *b) {
  sp_str_t env = sp_os_env_get(EK_S("SLANGC"));
  if (env.len) return env;
  sp_str_t local = ek_build_host() == EK_BUILD_WINDOWS ? EK_S("tools/bin/slangc.exe") : EK_S("tools/bin/slangc");
  (void)b;
  return ek_build_has_file(local) ? local : EK_S("slangc");
}

static bool ek_build_has_shader(ek_build_strs_t files, sp_str_t stem, const c8 *ext) {
  sp_da_for(files, i) if (sp_str_equal(sp_fs_get_stem(files[i]), stem) && sp_str_ends_with(files[i], sp_cstr_as_str(ext))) return true;
  return false;
}

// One .bento through ek_shaderc (SPIR-V, or WGSL for the web); `bindless` is the value of ek_shared's Ek.Bindless,
// or NULL for a shader that doesn't import it.
static void ek_build_add_bento(ek_build_t *b, ek_build_engine_t *e, ek_build_strs_t bento, u64 i, sp_str_t out,
                               const c8 *bindless) {
  bool web = b->target == EK_BUILD_WEB;
  ek_build_job_t s = { .out = out, .args = ek_build_list(b), .inputs = ek_build_list(b), .verb = "shader",
                       .label = bento[i] };
  sp_da_push(s.args, e->shaderc);
  sp_da_push(s.args, bento[i]);
  sp_da_push(s.args, EK_S("-o"));
  sp_da_push(s.args, s.out);
  sp_da_push(s.args, EK_S("--std"));
  sp_da_push(s.args, EK_F(b, "{}/_vendors/shokado/std/std.bento", EK_STR(e->dir)));
  sp_da_push(s.args, EK_S("-I"));
  sp_da_push(s.args, EK_F(b, "{}/shaders", EK_STR(e->dir)));
  if (web) ek_build_push_words(b, &s.args, EK_S("--target wgsl"));
  ek_build_push_all(&s.inputs, bento); // any of them may be imported
  sp_da_push(s.inputs, e->shaderc);
  if (bindless) {
    sp_da_push(s.args, EK_F(b, "--feature=ek_shared::Ek.Bindless={}", EK_CSTR(bindless)));
    sp_da_push(s.inputs, EK_F(b, "{}/shaders/ek_shared.bento", EK_STR(e->dir)));
    sp_da_push(s.inputs, EK_F(b, "{}/shaders/ek_sprite_shared.bento", EK_STR(e->dir)));
    sp_da_push(s.inputs, EK_F(b, "{}/shaders/ek_scene_shared.bento", EK_STR(e->dir)));
  }
  ek_build_add(b, s);
}

// dir's shaders to out_dir: .slang through slangc, .bento through ek_shaderc (SPIR-V, or WGSL on the web). A shader
// written in both is Bento's unless -slang. *_shared files are include-only.
static bool ek_build_add_shaders(ek_build_t *b, ek_build_engine_t *e, sp_str_t dir, sp_str_t out_dir) {
  bool ok = true, web = b->target == EK_BUILD_WEB;
  ek_build_strs_t files = ek_build_dir(b, dir, SP_FS_KIND_FILE, false), slang = ek_build_list(b), bento = ek_build_list(b);
  sp_da_for(files, i) {
    if (sp_str_ends_with(files[i], EK_S(".slang"))) sp_da_push(slang, EK_F(b, "{}/{}", EK_STR(dir), EK_STR(files[i])));
    if (sp_str_ends_with(files[i], EK_S(".bento"))) sp_da_push(bento, EK_F(b, "{}/{}", EK_STR(dir), EK_STR(files[i])));
  }
  sp_da_for(slang, i) {
    sp_str_t stem = sp_fs_get_stem(slang[i]);
    if (sp_str_ends_with(stem, EK_S("_shared"))) continue;
    if (!e->slang && ek_build_has_shader(bento, stem, ".bento")) continue;
    // slangc only for builds that compile Slang: the engine's shaders are all Bento's by default.
    if (!e->slangc) {
      e->slangc = ek_build_need(b, ek_build_cstr(b, ek_build_slangc(b)),
                                "the Slang shader compiler: https://github.com/shader-slang/slang/releases; put it on PATH, in tools/bin/, or in SLANGC")
                    ? 1 : 2;
    }
    if (e->slangc == 2) {
      ok = false;
      continue;
    }
    ek_build_job_t s = { .out = EK_F(b, "{}/{}{}", EK_STR(out_dir), EK_STR(stem), EK_CSTR(web ? ".wgsl" : ".spv")),
                         .args = ek_build_list(b), .inputs = ek_build_list(b), .verb = "shader", .label = slang[i] };
    sp_da_push(s.args, ek_build_slangc(b));
    sp_da_push(s.args, slang[i]);
    ek_build_push_words(b, &s.args, web ? EK_S("-target wgsl -o") : EK_S("-target spirv -fvk-use-entrypoint-name -o"));
    sp_da_push(s.args, s.out);
    ek_build_push_all(&s.inputs, slang); // any of them may be included
    ek_build_add(b, s);
    // A shader with a bindless build (it says EK_BINDLESS): <stem>_bindless.spv too, for devices that have it.
    sp_str_t text = {0};
    if (!web && sp_fs_read(b->mem, slang[i], &text) == SP_OK && sp_str_contains(text, EK_S("EK_BINDLESS"))) {
      ek_build_job_t v = s;
      v.out = EK_F(b, "{}/{}_bindless.spv", EK_STR(out_dir), EK_STR(stem));
      v.args = ek_build_list(b);
      sp_da_push(v.args, ek_build_slangc(b));
      sp_da_push(v.args, slang[i]);
      // 39001: the comparison sampler array is the sampler array seen as another type (ek_shared.slang).
      ek_build_push_words(b, &v.args, EK_S("-DEK_BINDLESS -warnings-disable 39001 -target spirv -fvk-use-entrypoint-name -o"));
      sp_da_push(v.args, v.out);
      ek_build_add(b, v);
    }
  }
  sp_da_for(bento, i) {
    sp_str_t stem = sp_fs_get_stem(bento[i]);
    if (sp_str_ends_with(stem, EK_S("_shared"))) continue;
    bool twin = ek_build_has_shader(slang, stem, ".slang");
    if (twin && e->slang) continue;
    if (!e->shaderc.len) e->shaderc = ek_build_plan_shaderc(b, e);
    // The engine's variants (ek_shared.bento's feature Ek): Bindless false for a shader that imports it, and a
    // <stem>_bindless.spv with it true for one that says Ek.Bindless, as EK_BINDLESS does for Slang. A game's 2D
    // program (it imports ek_sprite_shared, which imports ek_shared) or scene program (ek_scene_shared) gets both too: the
    // renderer picks one.
    sp_str_t text = {0};
    bool read = sp_fs_read(b->mem, bento[i], &text) == SP_OK;
    bool sprite = read && (sp_str_contains(text, EK_S("import ek_sprite_shared;")) ||
                           sp_str_contains(text, EK_S("import ek_scene_shared;"))); // a game's 2D or scene program
    bool shared = read && (sprite || sp_str_contains(text, EK_S("import ek_shared;")));
    ek_build_add_bento(b, e, bento, i, EK_F(b, "{}/{}{}", EK_STR(out_dir), EK_STR(stem), EK_CSTR(web ? ".wgsl" : ".spv")),
                       shared ? "false" : NULL);
    if (!web && shared && (sprite || sp_str_contains(text, EK_S("Ek.Bindless")))) {
      ek_build_add_bento(b, e, bento, i, EK_F(b, "{}/{}_bindless.spv", EK_STR(out_dir), EK_STR(stem)), "true");
    }
  }
  return ok;
}

// --- toolchains ---

static void ek_build_push_dirs(ek_build_t *b, ek_build_engine_t *e, ek_build_strs_t *flags) {
  sp_da_push(*flags, EK_F(b, "-I{}", EK_STR(e->dir)));
  // A system include path, so vendored code doesn't trip our warnings.
  sp_da_push(*flags, EK_S("-isystem"));
  sp_da_push(*flags, EK_F(b, "{}/_vendors", EK_STR(e->dir)));
}

// Linux: X11, Wayland, Vulkan, PipeWire and ALSA, all loaded at runtime. Nothing beyond the C library's headers is
// needed: X11's headers and Vulkan's are in ek/_vendors, the rest is declared where it is used.
static bool ek_build_plan_linux(ek_build_t *b, ek_build_engine_t *e) {
  if (ek_build_host() != EK_BUILD_LINUX) {
    EK_ERROR(b, "Linux builds are made on Linux");
    return false;
  }
  // _DEFAULT_SOURCE: glibc hides MAP_ANONYMOUS and madvise under strict -std=c11.
  ek_build_push_words(b, &e->compile, EK_S("-D_DEFAULT_SOURCE -DEK_PLATFORM_LINUX -DEK_WSI_X11 -DEK_WSI_WAYLAND -DEK_GPU_VULKAN -DEK_VIDEO_H264 "
                                                "-DEK_AUDIO_PIPEWIRE -DEK_AUDIO_ALSA"));
  ek_build_push_dirs(b, e, &e->compile);
  bool gcc = ek_build_is_gcc(b);
  if (gcc) sp_da_push(e->compile, EK_S("-Wno-missing-braces")); // it warns about { 0 } inside a larger initializer
  const c8 *const modes[EK_BUILD_MODES] = {
    [EK_BUILD_DEFAULT] = "-g -O0 -DEK_DEV",
    [EK_BUILD_VERIFICATION] = gcc ? "-g1 -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -DEK_DEV"
                                  : "-gline-tables-only -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -DEK_DEV",
    [EK_BUILD_RELEASE] = "-O2",
    [EK_BUILD_TSAN] = gcc ? "-g1 -O1 -fno-omit-frame-pointer -fsanitize=thread -DEK_DEV"
                          : "-gline-tables-only -O1 -fno-omit-frame-pointer -fsanitize=thread -DEK_DEV",
  };
  ek_build_push_words(b, &e->compile, sp_cstr_as_str(modes[b->mode]));
  return true;
}

// Windows: Win32 and Vulkan, for x64 or ARM64 (-arm64), from Linux or from Windows. The toolchain is clang
// (--target=<arch>-pc-windows-msvc) and lld-link. On Linux the headers and import libraries are Wine's (nothing to
// download); Wine has no ARM64 ones, so those are made from its x64 libraries' export lists (the same names) with
// llvm-dlltool. On Windows they are the Windows SDK's, as a developer prompt (or clang-cl's own lookup) sets them up.
// There is no C runtime startup code (ek_win32_nocrt.c); the C library functions the compiler calls come from
// ucrtbase.dll, part of every Windows 10/11. Without a CRT there are no stack probes (__chkstk), so every thread's
// stack is committed in full (/stack). Release builds are window programs, the others console programs, unless the
// game says otherwise (ek_build_windows_t.console).
static bool ek_build_plan_windows_imports(ek_build_t *b, ek_build_engine_t *e);

static bool ek_build_plan_windows(ek_build_t *b, ek_build_engine_t *e) {
  if (ek_build_is_gcc(b)) {
    EK_ERROR(b, "Windows builds need clang (not {}); drop -cc", EK_STR(b->cc));
    return false;
  }
  sp_str_t inc = sp_os_env_get(EK_S("WINE_INC"));
  e->wine_lib = sp_os_env_get(EK_S("WINE_LIB"));
  // Arch's and Fedora's place, or Debian's and Ubuntu's (packages libwine-dev and wine64-tools).
  if (!inc.len) inc = ek_build_has_dir(EK_S("/usr/include/wine/windows")) ? EK_S("/usr/include/wine") : EK_S("/usr/include/wine/wine");
  sp_str_t debian = EK_S("/usr/lib/x86_64-linux-gnu/wine/x86_64-windows");
  if (!e->wine_lib.len) e->wine_lib = ek_build_has_dir(debian) ? debian : EK_S("/usr/lib/wine/x86_64-windows");
  bool cross = ek_build_host() != EK_BUILD_WINDOWS;
  bool arm64 = b->arch == EK_BUILD_ARM64;
  if (cross && (!ek_build_has_dir(EK_F(b, "{}/windows", EK_STR(inc))) || !ek_build_has_file(EK_F(b, "{}/libkernel32.a", EK_STR(e->wine_lib))))) {
    EK_ERROR(b, "Windows builds need Wine's development files, and they aren't in {} and {}", EK_STR(inc), EK_STR(e->wine_lib));
    EK_SAY(b, "  install Wine (with its headers), or say where they are with WINE_INC and WINE_LIB");
    return false;
  }
  // Windows 10 APIs; UTF-16 ("W") functions by default; no min/max macros.
  ek_build_push_words(b, &e->compile, arm64 ? EK_S("--target=aarch64-pc-windows-msvc") : EK_S("--target=x86_64-pc-windows-msvc"));
  ek_build_push_words(b, &e->compile, EK_S("-mno-stack-arg-probe -DEK_PLATFORM_WIN32 -DEK_WSI_WIN32 "
    "-DEK_GPU_VULKAN -DEK_VIDEO_H264 -DEK_AUDIO_WASAPI -DEK_WIN32_NOCRT -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DUNICODE -D_UNICODE "
    "-DNOMINMAX -DWIN32_LEAN_AND_MEAN"));
  ek_build_push_dirs(b, e, &e->compile);
  if (cross) {
    // clang's own headers first (stdatomic.h, intrinsics), then Wine's C runtime and Windows headers.
    sp_str_t dirs[3] = { EK_F(b, "{}/include", EK_CSTR(ek_build_capture(b, "clang -print-resource-dir"))),
                         EK_F(b, "{}/msvcrt", EK_STR(inc)), EK_F(b, "{}/windows", EK_STR(inc)) };
    sp_da_push(e->compile, EK_S("-nostdinc"));
    for (u32 i = 0; i < 3; i++) {
      sp_da_push(e->compile, EK_S("-isystem"));
      sp_da_push(e->compile, dirs[i]);
    }
    // Wine 9's winnt.h (Ubuntu 24.04) defines a function clang has built in for ARM64, an error. Nothing calls it: another name.
    if (arm64) sp_da_push(e->compile, EK_S("-D_InterlockedCompareExchange128=ek_wine_compare_exchange_128"));
  }
  const c8 *const modes[EK_BUILD_MODES] = { "-g -gcodeview -O0 -DEK_DEV", "-gline-tables-only -gcodeview -O1 -fno-omit-frame-pointer -DEK_DEV",
                                            "-O2 -g -gcodeview", "" };
  ek_build_push_words(b, &e->compile, sp_cstr_as_str(modes[b->mode]));
  e->import_dir = (sp_str_t){0};
  if (cross && arm64) return ek_build_plan_windows_imports(b, e);
  return true;
}

// ARM64 import libraries for a cross build: each DLL's exports, as Wine's x64 import library lists them (a function
// has a symbol and an __imp_ pointer, data only the pointer), into a .def that llvm-dlltool turns into a library.
static bool ek_build_plan_windows_imports(ek_build_t *b, ek_build_engine_t *e) {
  if (!ek_build_need(b, "llvm-nm", "it comes with LLVM") || !ek_build_need(b, "llvm-dlltool", "it comes with LLVM")) return false;
  e->import_dir = EK_F(b, "{}/obj/imports", EK_STR(b->out));
  sp_fs_create_dir(e->import_dir);
  for (u32 k = 0; k < sizeof(ek_build_windows_libs) / sizeof(ek_build_windows_libs[0]); k++) {
    const c8 *lib = ek_build_windows_libs[k];
    sp_str_t x64 = EK_F(b, "{}/lib{}.a", EK_STR(e->wine_lib), EK_CSTR(lib));
    sp_str_t symbols = sp_cstr_as_str(ek_build_capture(b, ek_build_text(b, "llvm-nm --defined-only {}", sp_fmt_str(x64))));
    if (!symbols.len) {
      EK_ERROR(b, "couldn't read the exports of {}", EK_STR(x64));
      return false;
    }
    // The .def is shorter than the listing: one buffer holds it.
    u64 cap = 64u + symbols.len * 2u, len = 0;
    c8 *def = sp_alloc(b->mem, cap);
    sp_str_t head = EK_F(b, "LIBRARY {}.dll\nEXPORTS\n", EK_CSTR(lib));
    sp_mem_copy(def, head.data, head.len);
    len = head.len;
    sp_str_t listing = EK_F(b, "{}\n", EK_STR(symbols)), line = {0};
    sp_str_split_it_t it = sp_str_split_it(symbols, '\n');
    while (sp_str_split_it_next(&it, &line)) {
      line = sp_str_trim(line);
      if (line.len < 12 || line.data[8] != ' ' || line.data[10] != ' ') continue; // "00000000 T name"
      c8 type = line.data[9];
      sp_str_t name = sp_str_sub(line, 11, (s32)line.len - 11);
      bool data = false;
      if (type == 'I' && sp_str_starts_with(name, EK_S("__imp_"))) { // a pointer: data when no function has its name
        name = sp_str_sub(name, 6, (s32)name.len - 6);
        if (sp_str_starts_with(name, EK_S("__wine"))) continue;
        if (sp_str_contains(listing, EK_F(b, " T {}\n", EK_STR(name)))) continue;
        data = true;
      } else if (type != 'T') {
        continue;
      }
      if (len + name.len + 8u > cap) break;
      def[len++] = ' ';
      sp_mem_copy(def + len, name.data, name.len);
      len += name.len;
      if (data) {
        sp_mem_copy(def + len, " DATA", 5);
        len += 5;
      }
      def[len++] = '\n';
    }
    sp_str_t def_path = EK_F(b, "{}/{}.def", EK_STR(e->import_dir), EK_CSTR(lib));
    ek_build_write_if_changed(b, def_path, (sp_str_t){ def, (u32)len });
    ek_build_job_t job = { .verb = "import library", .out = EK_F(b, "{}/{}.lib", EK_STR(e->import_dir), EK_CSTR(lib)),
                           .inputs = ek_build_list(b), .args = ek_build_words(b, "llvm-dlltool -m arm64 -d") };
    sp_da_push(job.inputs, def_path);
    sp_da_push(job.args, def_path);
    sp_da_push(job.args, EK_S("-l"));
    sp_da_push(job.args, job.out);
    ek_build_add(b, job);
  }
  return true;
}

// Web: wasm32 and WebGPU, with our own JS layer (no Emscripten). Per game two builds: <name>.wasm, threaded (lanes on
// web workers; shared memory, so the page must be cross-origin isolated), and <name>-st.wasm, single-threaded, which
// the page loads otherwise. No libc: sp.h brings mem*, ek_libc_shim.c the rest, and undefined functions (libm, sp's
// WASI calls) become imports the JS side answers.
static bool ek_build_plan_web(ek_build_t *b, ek_build_engine_t *e) {
  if (ek_build_is_gcc(b)) {
    EK_ERROR(b, "web builds need clang (not {}); drop -cc", EK_STR(b->cc));
    return false;
  }
  ek_build_push_words(b, &e->compile, EK_S("--target=wasm32 -mbulk-memory -DEK_PLATFORM_WEB -DEK_GPU_WEBGPU -DEK_AUDIO_WEB"));
  ek_build_push_dirs(b, e, &e->compile);
  sp_da_push(e->compile, EK_S("-isystem"));
  sp_da_push(e->compile, EK_F(b, "{}/platform/web/libc", EK_STR(e->dir)));
  const c8 *const modes[EK_BUILD_MODES] = { "-g -O0 -DEK_DEV", "-gline-tables-only -O1 -DEK_DEV", "-O2", "" };
  ek_build_push_words(b, &e->compile, sp_cstr_as_str(modes[b->mode]));
  ek_build_push_all(&e->compile_st, e->compile);
  sp_da_push(e->compile, EK_S("-matomics"));
  ek_build_add_copy(b, EK_F(b, "{}/platform/web/index.html", EK_STR(e->dir)), EK_F(b, "{}/index.html", EK_STR(b->out)));
  ek_build_add_copy_dir(b, EK_F(b, "{}/platform/web/js", EK_STR(e->dir)), EK_F(b, "{}/js", EK_STR(b->out)));
  ek_build_add_copy_dir(b, EK_F(b, "{}/gpu/webgpu/js", EK_STR(e->dir)), EK_F(b, "{}/js", EK_STR(b->out)));
  return true;
}

// What the steps run, checked before any of them does: all that is missing is said at once.
static bool ek_build_engine_tools(ek_build_t *b) {
  bool ok = true;
  if (b->target == EK_BUILD_WEB) ok = ek_build_need(b, "wasm-ld", "it comes with LLVM's lld (often a package called lld)") && ok;
  if (b->target == EK_BUILD_WINDOWS) {
    ok = ek_build_need(b, "lld-link", "it comes with LLVM's lld (often a package called lld)") && ok;
    ok = ek_build_need(b, "llvm-rc", "it comes with LLVM") && ok;
    if (ek_build_engine(b)->hot) ok = ek_build_need(b, "llvm-nm", "it comes with LLVM") && ok;
  }
  return ok;
}

// What every game of this build shares.
static bool ek_build_plan_engine(ek_build_t *b, ek_build_engine_t *e) {
  if (e->planned == b->builds) return e->ready;
  e->planned = b->builds;
  e->object = e->object_st = e->vendors = e->vendors_st = (sp_str_t){0};
  e->host_exe = e->host_lib = e->hot_dll_stub = (sp_str_t){0};
  e->hot_games = sp_da_new(b->mem, ek_build_hot_game_t);
  if (e->hot && b->target == EK_BUILD_WEB) {
    EK_ERROR(b, "-hot (hot reload) is for Linux and Windows desktop builds only");
    e->ready = false;
    return false;
  }
  e->compile = ek_build_words(b, EK_BUILD_WARNINGS);
  e->compile_st = ek_build_words(b, EK_BUILD_WARNINGS);
  e->ready = b->target == EK_BUILD_LINUX ? ek_build_plan_linux(b, e) : b->target == EK_BUILD_WINDOWS ? ek_build_plan_windows(b, e)
                                                                                                    : ek_build_plan_web(b, e);
  e->ready = e->ready && ek_build_engine_tools(b);
  if (!e->ready) return false;
  // x86-64 builds assume AVX2 (Intel since 2013, AMD since 2015): the physics solver runs 8 wide, which other engines pick at run
  // time. A program built so stops on an older CPU at its first instruction, with no message: games that must run
  // there say -no-avx2 or ek_build_engine_avx2(b, false). Same results either way.
  bool x64 = (b->target == EK_BUILD_LINUX && ek_build_host_arch() == EK_BUILD_X64) ||
             (b->target == EK_BUILD_WINDOWS && b->arch == EK_BUILD_X64);
  if (x64 && !e->no_avx2) sp_da_push(e->compile, EK_S("-mavx2"));
  ek_build_strs_t *lists[2] = { &e->compile, &e->compile_st };
  for (u32 i = 0; i < 2; i++) {
    ek_build_push_all(lists[i], e->flags);
    ek_build_push_common(b, lists[i]);
  }
  if (!ek_build_add_shaders(b, e, EK_F(b, "{}/shaders", EK_STR(e->dir)), EK_F(b, "{}/data/shaders", EK_STR(b->out)))) return false;
  ek_build_add_copy_dir(b, EK_F(b, "{}/_vendors/fonts", EK_STR(e->dir)), EK_F(b, "{}/data/fonts", EK_STR(b->out))); // with their licences
  return true;
}

// --- a game ---

// A source that includes ek_engine.c is a whole program; others link the engine's object. core (may be null): it also
// defines EK_CORE_ONLY, and then links no vendored libraries (their adapters need the parts it leaves out).
static bool ek_build_is_unity(ek_build_t *b, sp_str_t source, bool *core) {
  if (core) *core = false;
  sp_str_t text = {0}, line = {0};
  if (sp_fs_read(b->mem, source, &text) != SP_OK) return false;
  sp_str_split_it_t it = sp_str_split_it(text, '\n');
  while (sp_str_split_it_next(&it, &line)) {
    if (core && sp_str_starts_with(line, EK_S("#define EK_CORE_ONLY"))) *core = true;
    if (sp_str_starts_with(line, EK_S("#include")) && sp_str_contains(line, EK_S("ek_engine.c"))) return true;
  }
  return false;
}

// The game's objects (and the engine's, and the vendored libraries'). suffix: "-st" for the web's single-threaded build.
static ek_build_strs_t ek_build_game_objects(ek_build_t *b, ek_build_engine_t *e, const ek_build_game_t *g, bool st) {
  const c8 *ext = b->target == EK_BUILD_WINDOWS ? ".obj" : ".o";
  ek_build_strs_t base = st ? e->compile_st : e->compile, flags = ek_build_list(b), objects = ek_build_list(b);
  bool core, unity = ek_build_is_unity(b, sp_cstr_as_str(g->source), &core);
  sp_str_t *vendors = st ? &e->vendors_st : &e->vendors;
  core = core && unity;
  if (!core && !vendors->len) {
    *vendors = ek_build_add_compile(b, EK_F(b, "{}/ek_vendors.c", EK_STR(e->dir)), st ? EK_S("ek_vendors-st") : EK_S("ek_vendors"), base, ext);
  }
  if (!core) sp_da_push(objects, *vendors);
  if (!unity) {
    sp_str_t *object = st ? &e->object_st : &e->object;
    if (!object->len) {
      ek_build_strs_t engine_flags = ek_build_list(b);
      ek_build_push_all(&engine_flags, base);
      sp_da_push(engine_flags, EK_S("-DEK_VENDORS_SEPARATE"));
      *object = ek_build_add_compile(b, EK_F(b, "{}/ek_engine.c", EK_STR(e->dir)), st ? EK_S("ek_engine-st") : EK_S("ek_engine"), engine_flags, ext);
    }
    sp_da_push(objects, *object);
  }
  ek_build_push_all(&flags, base);
  if (unity && !core) sp_da_push(flags, EK_S("-DEK_VENDORS_SEPARATE"));
  ek_build_push_all(&flags, ek_build_words(b, g->flags));
  sp_str_t name = EK_F(b, "{}{}", EK_CSTR(g->name), EK_CSTR(st ? "-st" : ""));
  sp_da_push(objects, ek_build_add_compile(b, sp_cstr_as_str(g->source), name, flags, ext));
  for (u32 i = 0; i < EK_BUILD_MAX && g->sources[i]; i++) {
    sp_str_t part = EK_F(b, "{}.{}", EK_STR(name), sp_fmt_uint(i));
    sp_da_push(objects, ek_build_add_compile(b, sp_cstr_as_str(g->sources[i]), part, flags, ext));
  }
  return objects;
}

static void ek_build_link_linux(ek_build_t *b, const ek_build_program_t *p, const ek_build_game_t *g, ek_build_strs_t objects) {
  const c8 *const sanitizers[EK_BUILD_MODES] = { "", "-fsanitize=address,undefined", "", "-fsanitize=thread" };
  ek_build_job_t s = { .verb = "link", .out = ek_build_program_path(b, p), .args = ek_build_list(b), .inputs = objects };
  sp_da_push(s.args, b->cc);
  if (ek_build_is_file("/usr/bin/ld.lld")) sp_da_push(s.args, EK_S("-fuse-ld=lld"));
  ek_build_push_words(b, &s.args, sp_cstr_as_str(sanitizers[b->mode]));
  ek_build_push_all(&s.args, objects);
  sp_da_push(s.args, EK_S("-o"));
  sp_da_push(s.args, s.out);
  ek_build_push_words(b, &s.args, EK_S("-ldl -lpthread -lm"));
  ek_build_push_all(&s.args, ek_build_words(b, g->libs));
  ek_build_add(b, s);
}

// "1.2.3" into its first four numbers (missing ones are 0).
static void ek_build_version_numbers(const c8 *version, u32 out[4]) {
  for (u32 i = 0; i < 4; i++) out[i] = 0;
  u32 n = 0;
  for (const c8 *c = version; *c && n < 4; c++) {
    if (*c >= '0' && *c <= '9') out[n] = out[n] * 10u + (u32)(*c - '0');
    else if (*c == '.') n++;
    else break;
  }
}

// A string for the resource compiler: quoted, its own quotes left out.
static sp_str_t ek_build_rc_string(ek_build_t *b, const c8 *name, const c8 *value) {
  u32 len = 0;
  while (value[len]) len++;
  c8 *kept = sp_alloc(b->mem, len + 1u);
  u32 n = 0;
  for (u32 i = 0; i < len; i++) {
    if (value[i] != '"' && value[i] != '\\') kept[n++] = value[i];
  }
  return EK_F(b, "-D{}=\"{}\"", EK_CSTR(name), EK_STR(((sp_str_t){ kept, n })));
}

// The game's icon as a .ico: a .ico as it is, a .png inside one (Windows Vista and later read PNG icons).
static sp_str_t ek_build_windows_icon(ek_build_t *b, const ek_build_program_t *p, const c8 *icon) {
  sp_str_t path = sp_cstr_as_str(icon);
  if (!ek_build_has_file(path)) {
    EK_ERROR(b, "{}: its icon {} isn't there", EK_CSTR(p->name), EK_STR(path));
    return (sp_str_t){0};
  }
  if (!sp_str_ends_with(path, EK_S(".png"))) return path;
  sp_str_t png = {0};
  if (sp_fs_read(b->mem, path, &png) != SP_OK || png.len < 24 || (u8)png.data[0] != 0x89 || png.data[1] != 'P') {
    EK_ERROR(b, "{}: its icon {} isn't a PNG", EK_CSTR(p->name), EK_STR(path));
    return (sp_str_t){0};
  }
  const u8 *d = (const u8 *)png.data;
  u32 width = (u32)d[16] << 24 | (u32)d[17] << 16 | (u32)d[18] << 8 | d[19];
  u32 height = (u32)d[20] << 24 | (u32)d[21] << 16 | (u32)d[22] << 8 | d[23];
  u8 head[22] = { 0, 0, 1, 0, 1, 0, // reserved, type 1 (icon), one image
                  (u8)(width >= 256 ? 0 : width), (u8)(height >= 256 ? 0 : height), 0, 0, 1, 0, 32, 0 };
  u32 size = png.len, offset = 22;
  for (u32 i = 0; i < 4; i++) {
    head[14 + i] = (u8)(size >> (8 * i));
    head[18 + i] = (u8)(offset >> (8 * i));
  }
  c8 *ico = sp_alloc(b->mem, 22u + png.len);
  sp_mem_copy(ico, head, 22);
  sp_mem_copy(ico + 22, png.data, png.len);
  sp_str_t out = EK_F(b, "{}/obj/{}.ico", EK_STR(b->out), EK_CSTR(p->name));
  ek_build_write_if_changed(b, out, (sp_str_t){ .data = ico, .len = 22u + png.len });
  return out;
}

static void ek_build_link_windows(ek_build_t *b, ek_build_engine_t *e, const ek_build_program_t *p, const ek_build_game_t *g, ek_build_strs_t inputs) {
  const ek_build_windows_t *w = &g->windows;
  // The version resource (and the icon).
  sp_str_t rc_file = EK_F(b, "{}/platform/win32/ek_win32.rc", EK_STR(e->dir)), manifest = EK_F(b, "{}/platform/win32/ek_win32.manifest", EK_STR(e->dir));
  const c8 *version = w->version ? w->version : "0.1.0";
  u32 v[4];
  ek_build_version_numbers(version, v);
  ek_build_job_t rc = { .out = EK_F(b, "{}/obj/{}.res", EK_STR(b->out), EK_CSTR(p->name)), .inputs = ek_build_list(b),
                        .args = ek_build_words(b, ek_build_text(b, "llvm-rc /nologo -DEK_RC_MAJOR={} -DEK_RC_MINOR={} -DEK_RC_PATCH={} -DEK_RC_BUILD={}",
                                                                sp_fmt_uint(v[0]), sp_fmt_uint(v[1]), sp_fmt_uint(v[2]), sp_fmt_uint(v[3]))) };
  sp_da_push(rc.args, ek_build_rc_string(b, "EK_RC_VERSION", version));
  sp_da_push(rc.args, ek_build_rc_string(b, "EK_RC_COMPANY", w->company ? w->company : "ek"));
  sp_da_push(rc.args, ek_build_rc_string(b, "EK_RC_PRODUCT", w->product ? w->product : p->name));
  sp_da_push(rc.args, ek_build_rc_string(b, "EK_RC_DESCRIPTION", w->description ? w->description : p->name));
  sp_da_push(rc.args, ek_build_rc_string(b, "EK_RC_COPYRIGHT", w->copyright ? w->copyright : ""));
  sp_da_push(rc.args, EK_F(b, "-DEK_RC_NAME={}", EK_CSTR(p->name)));
  if (w->icon) {
    sp_str_t icon = ek_build_windows_icon(b, p, w->icon);
    if (icon.len) {
      sp_str_t full = sp_str_starts_with(icon, EK_S("/")) || (icon.len > 1 && icon.data[1] == ':') ? icon : EK_F(b, "{}/{}", EK_STR(b->root), EK_STR(icon));
      sp_da_push(rc.args, ek_build_rc_string(b, "EK_RC_ICON", ek_build_cstr(b, full)));
      sp_da_push(rc.inputs, icon);
    }
  }
  sp_da_push(rc.args, EK_S("/fo"));
  sp_da_push(rc.args, rc.out);
  sp_da_push(rc.args, rc_file);
  sp_da_push(rc.inputs, rc_file);
  ek_build_add(b, rc);
  sp_da_push(inputs, rc.out);

  bool arm64 = b->arch == EK_BUILD_ARM64;
  ek_build_job_t s = { .verb = "link", .out = ek_build_program_path(b, p), .inputs = inputs,
    .args = ek_build_words(b, "lld-link /nologo /entry:ek_win32_entry /nodefaultlib /stack:0x200000,0x200000 /dynamicbase "
                              "/highentropyva /nxcompat /release /brepro /opt:ref /pdbaltpath:%_PDB% /manifest:embed /debug:full") };
  sp_da_push(s.args, arm64 ? EK_S("/machine:arm64") : EK_S("/machine:x64"));
  sp_da_push(s.args, EK_F(b, "/manifestinput:{}", EK_STR(manifest)));
  if (b->mode == EK_BUILD_RELEASE) sp_da_push(s.args, EK_S("/opt:icf"));
  bool console = w->console == EK_BUILD_CONSOLE_ALWAYS ||
                 (w->console == EK_BUILD_CONSOLE_DEFAULT && (b->mode != EK_BUILD_RELEASE || p->test));
  sp_da_push(s.args, console ? EK_S("/subsystem:console,10.0") : EK_S("/subsystem:windows,10.0"));
  sp_da_push(s.args, EK_F(b, "/out:{}", EK_STR(s.out)));
  sp_da_push(s.args, EK_F(b, "/pdb:{}/{}.pdb", EK_STR(b->out), EK_CSTR(p->name)));
  ek_build_push_all(&s.args, inputs);
  bool cross = ek_build_host() != EK_BUILD_WINDOWS;
  for (u32 k = 0; k < sizeof(ek_build_windows_libs) / sizeof(ek_build_windows_libs[0]); k++) {
    const c8 *lib = ek_build_windows_libs[k];
    if (e->import_dir.len) {
      sp_str_t path = EK_F(b, "{}/{}.lib", EK_STR(e->import_dir), EK_CSTR(lib));
      sp_da_push(s.args, path);
      sp_da_push(s.inputs, path);
    }
    else if (cross) sp_da_push(s.args, EK_F(b, "{}/lib{}.a", EK_STR(e->wine_lib), EK_CSTR(lib)));
    else if (sp_cstr_equal(lib, "ucrtbase")) sp_da_push(s.args, EK_S("ucrt.lib"));
    else if (sp_cstr_equal(lib, "kernelbase")) sp_da_push(s.args, EK_S("synchronization.lib"));
    else sp_da_push(s.args, EK_F(b, "{}.lib", EK_CSTR(lib)));
  }
  ek_build_push_all(&s.args, ek_build_words(b, g->libs));
  sp_da_push(s.inputs, manifest);
  ek_build_add(b, s);
}

#define EK_BUILD_WEB_PAGES "256"       // the threaded build's first memory: 64 KB pages, 16 MB
#define EK_BUILD_WEB_PAGES_MAX "32768" // 2 GB; the page tries smaller maximums if refused

static void ek_build_link_web(ek_build_t *b, const ek_build_program_t *p, const ek_build_game_t *g, ek_build_strs_t objects, bool st) {
  // --stack-first: the main thread's stack sits below the data, so overflowing it traps at address 0 instead of
  // corrupting statics.
  ek_build_job_t s = { .verb = "link", .out = EK_F(b, "{}/{}{}.wasm", EK_STR(b->out), EK_CSTR(p->name), EK_CSTR(st ? "-st" : "")), .inputs = objects,
    .args = ek_build_words(b, "clang --target=wasm32 -nostdlib -Wl,--no-entry -Wl,--allow-undefined -Wl,-z,stack-size=1048576 -Wl,--stack-first") };
  // Threaded: one shared memory imported from the page, and the exports a worker needs to set itself up.
  if (!st) ek_build_push_words(b, &s.args, EK_S("-Wl,--shared-memory -Wl,--import-memory -Wl,--initial-memory=16777216 "
                                                "-Wl,--max-memory=2147483648 -Wl,--export=__wasm_init_tls -Wl,--export=__stack_pointer"));
  if (p->test) sp_da_push(s.args, EK_S("-Wl,--export=main"));
  ek_build_push_all(&s.args, objects);
  ek_build_push_all(&s.args, ek_build_words(b, g->libs));
  sp_da_push(s.args, EK_S("-o"));
  sp_da_push(s.args, s.out);
  ek_build_add(b, s);
}

// A build-time program for this machine whatever the build is for (out/tools/NAME), one clang call over the engine's
// core (EK_CORE_ONLY) and what only it links. Unoptimised: these compile in seconds and run in milliseconds.
static sp_str_t ek_build_plan_host_tool(ek_build_t *b, ek_build_engine_t *e, const c8 *name, sp_str_t source, ek_build_strs_t flags) {
  bool windows = ek_build_host() == EK_BUILD_WINDOWS;
  sp_str_t out = EK_F(b, "out/tools/{}{}", EK_CSTR(name), EK_CSTR(windows ? ".exe" : ""));
  ek_build_job_t s = { .verb = "compile", .out = out, .inputs = ek_build_list(b), .depfile = EK_F(b, "{}.d", EK_STR(out)),
                       .color = true, .label = source, .args = ek_build_list(b) };
  sp_da_push(s.args, b->cc);
  ek_build_push_words(b, &s.args, EK_S(EK_BUILD_WARNINGS " -O0 -g"));
  ek_build_push_words(b, &s.args, windows ? EK_S("-DEK_PLATFORM_WIN32 -DEK_WSI_WIN32 -DEK_GPU_VULKAN -DUNICODE -D_UNICODE -DNOMINMAX")
                                          : EK_S("-D_DEFAULT_SOURCE -DEK_PLATFORM_LINUX -DEK_WSI_X11 -DEK_WSI_WAYLAND -DEK_GPU_VULKAN"));
  ek_build_push_dirs(b, e, &s.args);
  ek_build_push_all(&s.args, flags);
  if (b->ci) sp_da_push(s.args, EK_S("-Werror"));
  // -MD, not -MMD: vendored code is on the -isystem path (Shokado, cgltf), and a patch to it must rebuild the tool.
  sp_da_push(s.args, EK_S("-MD"));
  sp_da_push(s.args, EK_S("-MF"));
  sp_da_push(s.args, s.depfile);
  sp_da_push(s.args, source);
  sp_da_push(s.args, EK_S("-o"));
  sp_da_push(s.args, out);
  if (!windows) ek_build_push_words(b, &s.args, EK_S("-ldl -lpthread -lm"));
  sp_da_push(s.inputs, source);
  ek_build_add(b, s);
  return out;
}

// The cooker (ek/cook/ek_cook.c): cgltf, which never reaches a game. It compiles in about half a second, and cooks
// the 7 MB Flight Helmet in 29 ms (18 at -O2, which took 4.7 s to build).
static sp_str_t ek_build_plan_cooker(ek_build_t *b, ek_build_engine_t *e) {
  return ek_build_plan_host_tool(b, e, "ek_cook", EK_F(b, "{}/cook/ek_cook.c", EK_STR(e->dir)), ek_build_list(b));
}

// The shader compiler for .bento (ek/shaders/ek_shaderc.c): Shokado, which never reaches a game either. Shokado's
// sources include their headers by bare name, hence its folders on the system include path.
static sp_str_t ek_build_plan_shaderc(ek_build_t *b, ek_build_engine_t *e) {
  ek_build_strs_t flags = ek_build_list(b);
  const c8 *const dirs[] = { "lib/shokado", "lib/bento", "bin" };
  SP_CARR_FOR(dirs, i) {
    sp_da_push(flags, EK_S("-isystem"));
    sp_da_push(flags, EK_F(b, "{}/_vendors/shokado/src/{}", EK_STR(e->dir), EK_CSTR(dirs[i])));
  }
  return ek_build_plan_host_tool(b, e, "ek_shaderc", EK_F(b, "{}/shaders/ek_shaderc.c", EK_STR(e->dir)), flags);
}

// A font drawn as text (ek/text/ek_grid_font.h): name.ttf, and cuts for one and a half and two and a half times its size,
// name-3.ttf and name-5.ttf.
static void ek_build_cook_font(ek_build_t *b, const ek_build_program_t *p, sp_str_t cooker, sp_str_t source, sp_str_t stem) {
  static const c8 *const cuts[][2] = { { "2", "" }, { "3", "-3" }, { "5", "-5" } };
  SP_CARR_FOR(cuts, i) {
    ek_build_job_t s = { .verb = "cook", .label = source, .inputs = ek_build_list(b), .args = ek_build_list(b),
                         .out = EK_F(b, "{}/data/{}/{}{}.ttf", EK_STR(b->out), EK_CSTR(p->name), EK_STR(stem), EK_CSTR(cuts[i][1])) };
    const sp_str_t args[] = { cooker, EK_S("font"), source, s.out, sp_cstr_as_str(cuts[i][0]) };
    SP_CARR_FOR(args, k) sp_da_push(s.args, args[k]);
    sp_da_push(s.inputs, cooker);
    sp_da_push(s.inputs, source);
    ek_build_add(b, s);
  }
}

// A game's assets: each glTF (.gltf, with the buffers and images beside it; .glb) cooked to .ekmodel at the same
// place inside the game's data, each .grid to fonts. Other files there are left alone (sources of what is in data/).
static void ek_build_cook_assets(ek_build_t *b, ek_build_engine_t *e, const ek_build_program_t *p, sp_str_t assets) {
  ek_build_strs_t files = ek_build_dir(b, assets, SP_FS_KIND_FILE, true);
  sp_str_t cooker = {0};
  sp_da_for(files, i) {
    sp_str_t rel = files[i];
    bool gltf = sp_str_ends_with(rel, EK_S(".gltf")), glb = sp_str_ends_with(rel, EK_S(".glb"));
    bool font = sp_str_ends_with(rel, EK_S(".grid"));
    if (!gltf && !glb && !font) continue;
    if (!cooker.len) cooker = ek_build_plan_cooker(b, e);
    sp_str_t source = EK_F(b, "{}/{}", EK_STR(assets), EK_STR(rel));
    if (font) {
      ek_build_cook_font(b, p, cooker, source, sp_str_sub(rel, 0, (s32)rel.len - 5));
      continue;
    }
    sp_str_t stem = sp_str_sub(rel, 0, (s32)rel.len - (gltf ? 5 : 4));
    ek_build_job_t s = { .verb = "cook", .label = source, .inputs = ek_build_list(b),
                         .out = EK_F(b, "{}/data/{}/{}.ekmodel", EK_STR(b->out), EK_CSTR(p->name), EK_STR(stem)) };
    s.args = ek_build_list(b);
    sp_da_push(s.args, cooker);
    sp_da_push(s.args, EK_S("model"));
    sp_da_push(s.args, source);
    sp_da_push(s.args, s.out);
    sp_da_push(s.inputs, cooker);
    // What a .gltf reads sits beside it: any file of its folder counts.
    sp_str_t dir = sp_fs_parent_path(source);
    ek_build_strs_t near = ek_build_dir(b, dir, SP_FS_KIND_FILE, false);
    sp_da_for(near, k) sp_da_push(s.inputs, EK_F(b, "{}/{}", EK_STR(dir), EK_STR(near[k])));
    ek_build_add(b, s);
  }
}

#include "ek_build_hot.c"

static bool ek_build_plan_game(ek_build_t *b, const ek_build_program_t *p) {
  ek_build_engine_t *e = ek_build_engine(b);
  const ek_build_game_t *g = p->user;
  if (!ek_build_plan_engine(b, e)) return false;
  if (!ek_build_is_file(g->source)) {
    EK_ERROR(b, "{}: {} isn't there", EK_CSTR(p->name), EK_CSTR(g->source));
    return false;
  }
  if (e->hot && !p->test && !ek_build_is_unity(b, sp_cstr_as_str(g->source), SP_NULLPTR)) {
    ek_build_hot_plan_game(b, e, p, g);
  } else {
    ek_build_strs_t objects = ek_build_game_objects(b, e, g, false);
    switch (b->target) {
      case EK_BUILD_LINUX: ek_build_link_linux(b, p, g, objects); break;
      case EK_BUILD_WINDOWS: ek_build_link_windows(b, e, p, g, objects); break;
      default:
        ek_build_link_web(b, p, g, objects, false);
        // A test runs threaded, in Node.
        if (!p->test) ek_build_link_web(b, p, g, ek_build_game_objects(b, e, g, true), true);
        break;
    }
  }
  if (g->dir && !ek_build_add_shaders(b, e, sp_cstr_as_str(g->dir), EK_F(b, "{}/data", EK_STR(b->out)))) return false;
  for (u32 i = 0; i < EK_BUILD_MAX && g->shaders[i]; i++) {
    sp_str_t dir = sp_cstr_as_str(g->shaders[i]);
    if (!ek_build_is_dir(g->shaders[i])) {
      EK_ERROR(b, "{}: the shader folder {} isn't there", EK_CSTR(p->name), EK_STR(dir));
      return false;
    }
    if (!ek_build_add_shaders(b, e, dir, EK_F(b, "{}/data/{}", EK_STR(b->out), EK_STR(sp_fs_get_name(dir))))) return false;
  }
  if (g->data && ek_build_is_dir(g->data)) ek_build_add_copy_dir(b, sp_cstr_as_str(g->data), EK_F(b, "{}/data/{}", EK_STR(b->out), EK_CSTR(p->name)));
  if (g->assets && ek_build_is_dir(g->assets)) ek_build_cook_assets(b, e, p, sp_cstr_as_str(g->assets));
  return true;
}

// The page reads these: the games there are, the files to preload, and what the wasm files were linked with.
static bool ek_build_engine_after(ek_build_t *b) {
  ek_build_engine_t *e = ek_build_engine(b);
  if (!ek_build_hot_publish(b, e)) return false;
  if (b->target != EK_BUILD_WEB || e->planned != b->builds) return true;
  sp_io_dyn_mem_writer_t samples, manifest;
  sp_io_dyn_mem_writer_init(b->mem, &samples);
  sp_io_dyn_mem_writer_init(b->mem, &manifest);
  sp_da_for(b->programs, i) {
    const ek_build_program_t *p = b->programs[i];
    if (p->plan != ek_build_plan_game || p->test || !ek_build_has_file(ek_build_program_path(b, p))) continue;
    sp_fmt_io(&samples.base, "{}\n", EK_CSTR(p->name));
  }
  ek_build_strs_t data = ek_build_dir(b, EK_F(b, "{}/data", EK_STR(b->out)), SP_FS_KIND_FILE, true);
  sp_da_for(data, i) if (!sp_str_equal_cstr(data[i], "manifest.txt")) sp_fmt_io(&manifest.base, "data/{}\n", EK_STR(data[i]));
  return ek_build_write_if_changed(b, EK_F(b, "{}/samples.txt", EK_STR(b->out)), sp_io_dyn_mem_writer_as_str(&samples)) &&
         ek_build_write_if_changed(b, EK_F(b, "{}/data/manifest.txt", EK_STR(b->out)), sp_io_dyn_mem_writer_as_str(&manifest)) &&
         ek_build_write_if_changed(b, EK_F(b, "{}/js/ek_build.js", EK_STR(b->out)),
           EK_S("// Written by ek_build_engine.c: what the wasm files were linked with.\n"
                "export const BUILD = { memoryPages: { initial: " EK_BUILD_WEB_PAGES ", maximum: " EK_BUILD_WEB_PAGES_MAX " } };\n"));
}

// --- running ---

// The discrete GPU's PCI vendor on a Linux machine with two (0: one GPU, or not Linux): the card the firmware didn't
// boot the display on (/sys/class/drm/cardN/device/boot_vga 0).
static u32 ek_build_discrete_gpu(ek_build_t *b) {
  if (ek_build_host() != EK_BUILD_LINUX) return 0;
  u32 cards = 0, discrete = 0;
  for (u32 n = 0; n < 8; n++) {
    sp_str_t vendor = {0}, boot = {0};
    if (sp_fs_read(b->mem, EK_F(b, "/sys/class/drm/card{}/device/vendor", sp_fmt_uint(n)), &vendor) != SP_OK) continue;
    cards++;
    sp_fs_read(b->mem, EK_F(b, "/sys/class/drm/card{}/device/boot_vga", sp_fmt_uint(n)), &boot);
    if (!sp_str_starts_with(sp_str_trim(boot), EK_S("1"))) {
      sp_str_t v = sp_str_trim(vendor);
      u32 id = 0;
      for (u32 i = 2; i < v.len; i++) { // "0x10de"
        c8 c = v.data[i];
        id = id * 16u + (u32)(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
      }
      discrete = id;
    }
  }
  return cards >= 2 ? discrete : 0;
}

// Opens the page. On a Linux machine with two GPUs, Chromium composites pages on the one driving the display (the
// integrated GPU), and a WebGPU canvas can only be drawn from that GPU: the page falls back to it, whatever it asks
// for. So there the builder starts a Chromium of its own on the discrete GPU (PRIME offload,
// its own profile in out/browser so that it is a new instance the environment reaches), with the flags WebGPU needs
// on Linux. Elsewhere, or without Chromium, the system's browser.
static void ek_build_open_page(ek_build_t *b, sp_str_t url) {
  u32 gpu = ek_build_discrete_gpu(b);
  const c8 *browsers[] = { "chromium", "google-chrome-stable", "google-chrome", "chromium-browser" };
  const c8 *browser = SP_NULLPTR;
  for (u32 i = 0; gpu && !browser && i < sp_carr_len(browsers); i++) {
    if (ek_build_on_path(b, sp_cstr_as_str(browsers[i]))) browser = browsers[i];
  }
  if (!browser) {
    if (gpu) EK_SAY(b, "Two GPUs and no Chromium found: the browser may run the page on the integrated GPU (the page says so)");
    ek_build_strs_t args = ek_build_words(b, ek_build_host() == EK_BUILD_WINDOWS ? "rundll32 url.dll,FileProtocolHandler" : "xdg-open");
    sp_da_push(args, url);
    ek_build_spawn(b, args);
    return;
  }
  bool nvidia = gpu == 0x10deu;
  ek_build_strs_t args = ek_build_words(b, browser);
  sp_da_push(args, EK_F(b, "--user-data-dir={}/out/browser", EK_STR(b->root)));
  ek_build_push_words(b, &args, EK_S("--no-first-run --no-default-browser-check --ozone-platform=x11 "
                                     "--enable-features=Vulkan --use-angle=vulkan --enable-unsafe-webgpu --new-window"));
  sp_da_push(args, url);
  sp_ps_config_t config = ek_build_ps(b, args);
  config.io = (sp_ps_io_config_t)SP_PS_NO_STDIO;
  if (nvidia) {
    config.env.extra[0] = (sp_env_var_t){ EK_S("__NV_PRIME_RENDER_OFFLOAD"), EK_S("1") };
    config.env.extra[1] = (sp_env_var_t){ EK_S("__GLX_VENDOR_LIBRARY_NAME"), EK_S("nvidia") };
    config.env.extra[2] = (sp_env_var_t){ EK_S("__VK_LAYER_NV_optimus"), EK_S("NVIDIA_only") };
  } else {
    config.env.extra[0] = (sp_env_var_t){ EK_S("DRI_PRIME"), EK_S("1") };
  }
  EK_SAY(b, "Opening it in {} on the {} GPU, in a window of its own (profile out/browser): with two GPUs, a browser "
            "started otherwise runs WebGPU pages on the integrated one", EK_CSTR(browser), EK_CSTR(nvidia ? "NVIDIA" : "discrete"));
  sp_ps_create(b->mem, config);
}

s32 ek_build_serve(ek_build_t *b, const c8 *path) {
  ek_serve_t *server = SP_NULLPTR;
  ek_serve_desc_t desc = { .root = b->out, .port = b->port, .port_tries = b->port ? 0 : 16, .quiet = !b->verbose };
  ek_serve_err_t err = ek_serve_open(&desc, &server);
  if (err != EK_SERVE_OK) {
    EK_ERROR(b, "can't serve {}: {}", EK_STR(b->out), EK_CSTR(err == EK_SERVE_ERR_LISTEN ? "no free port (-port N picks one)" : "build it first"));
    return 1;
  }
  sp_str_t url = EK_F(b, "http://localhost:{}/{}", sp_fmt_uint(ek_serve_port(server)), EK_CSTR(path ? path : ""));
  EK_SAY(b, "Serving {} at {} (Ctrl+C stops)", EK_STR(b->out), EK_STR(url));
  if (!b->no_open) ek_build_open_page(b, url);
  ek_serve_run(server);
  return 0;
}

static s32 ek_build_cmd_serve(ek_build_t *b, ek_build_strs_t args) {
  (void)args;
  b->target = EK_BUILD_WEB;
  b->out = ek_build_out_dir(b, b->target, b->arch, b->mode);
  return ek_build_serve(b, SP_NULLPTR);
}

// Under Wine, in a prefix of our own (out/wineprefix), never ~/.wine.
static s32 ek_build_run_wine(ek_build_t *b, ek_build_strs_t args) {
  if (!ek_build_need(b, "wine", "Windows programs run under it here")) return 127;
  sp_str_t prefix = sp_os_env_get(EK_S("EK_WINEPREFIX")), debug = sp_os_env_get(EK_S("WINEDEBUG"));
  if (!prefix.len) prefix = EK_F(b, "{}/out/wineprefix", EK_STR(b->root));
  if (!ek_build_has_dir(prefix)) {
    EK_SAY(b, "Creating a Wine prefix in {}: this happens once and takes a moment", EK_STR(prefix));
    sp_ps_config_t config = { .command = EK_S("wineboot"), .args = { EK_S("--init") }, .io = SP_PS_NO_STDIO };
    config.env.extra[0] = (sp_env_var_t){ EK_S("WINEPREFIX"), prefix };
    config.env.extra[1] = (sp_env_var_t){ EK_S("WINEDEBUG"), EK_S("-all") };
    config.env.extra[2] = (sp_env_var_t){ EK_S("WINEDLLOVERRIDES"), EK_S("mscoree,mshtml=") }; // no Mono or Gecko install prompts
    sp_ps_t ps = sp_ps_create(b->mem, config);
    sp_ps_wait(&ps);
  }
  sp_ps_config_t config = { .command = EK_S("wine"), .dyn_args = args, .cwd = b->start_dir };
  config.env.extra[0] = (sp_env_var_t){ EK_S("WINEPREFIX"), prefix };
  config.env.extra[1] = (sp_env_var_t){ EK_S("WINEDEBUG"), debug.len ? debug : EK_S("-all") };
  sp_ps_t ps = sp_ps_create(b->mem, config);
  ek_build_catch_interrupt(true);
  s32 code = ps.os ? sp_ps_wait(&ps).exit_code : 127;
  ek_build_catch_interrupt(false);
  return code < 0 ? 128 - code : code;
}

static s32 ek_build_run_game(ek_build_t *b, const ek_build_program_t *p, ek_build_strs_t args) {
  ek_build_engine_t *e = ek_build_engine(b);
  const ek_build_game_t *g = p->user;
  if (b->target == EK_BUILD_WEB) {
    // Arguments (EK_PERF=1) become the page's query: there they are its environment variables.
    sp_str_t query = EK_F(b, "?sample={}", EK_CSTR(p->name));
    sp_da_for(args, i) query = EK_F(b, "{}&{}", EK_STR(query), EK_STR(args[i]));
    return ek_build_serve(b, ek_build_cstr(b, query));
  }
  if (b->target == EK_BUILD_WINDOWS && b->arch != ek_build_host_arch()) {
    EK_ERROR(b, "{} is built for {} Windows, and this machine can't run it: copy {} to such a PC", EK_CSTR(p->name),
             EK_CSTR(b->arch == EK_BUILD_ARM64 ? "ARM64" : "x64"), EK_STR(b->out));
    return 1;
  }
  if (e->hot) {
    if (p->test || ek_build_is_unity(b, sp_cstr_as_str(g->source), SP_NULLPTR)) {
      EK_ERROR(b, "{} includes ek_engine.c directly and can't be hot-reloaded", EK_CSTR(p->name));
      return 1;
    }
    return ek_build_run_hot(b, e, p, g, args);
  }
  ek_build_strs_t command = ek_build_list(b);
  sp_da_push(command, EK_F(b, "{}/{}", EK_STR(b->root), EK_STR(ek_build_program_path(b, p))));
  ek_build_push_all(&command, args);
  if (b->target == EK_BUILD_WINDOWS && ek_build_host() != EK_BUILD_WINDOWS) return ek_build_run_wine(b, command);
  return ek_build_exec_args(b, command, SP_NULLPTR, b->start_dir);
}

#endif
