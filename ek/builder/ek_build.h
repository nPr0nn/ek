#ifndef EK_BUILD_H
#define EK_BUILD_H

// A small build system in C, for any C project. The build description is a C
// program, build.c, that says what there is to build:
//
//   #include "ek/builder/ek_build.c"
//
//   int main(int argc, char **argv) {
//     ek_build_t *b = ek_build_start(argc, argv);
//     ek_build_program(b, &(ek_build_program_t){ .name = "hello", .sources = { "main.c", "util.c" }, .flags = "-Wall", .libs = "-lm" });
//     return ek_build_finish(b);
//   }
//
//   clang build.c -o build        once; it rebuilds itself when build.c (or the builder) changes
//   ./build                       build what changed
//   ./build run hello             build and run
//   ./build help                  the rest
//
// For ek games include "ek/builder/ek_build_engine.c" instead and declare
// games (ek_build_engine.h). README.md in this folder is the guide.
//
// How it works: what is declared becomes a list of steps (compile, link, any
// command, copies), each with its inputs. A step is up to date when its
// command, the compiler's version, the contents of every input (headers too:
// the compiler's depfiles say which) and its output are what they were. Times
// and sizes only skip hashing a file again. This is kept in <out>/build.txt,
// appended as steps start and end, so an interrupted build picks up where it
// stopped. Steps run side by side at low priority.
//
// Strings are C strings; a list in one string ("-Wall -O2") is split at
// spaces, lists in arrays are taken as they are. Paths are relative to the
// folder build.c is in. It needs only clang, sp.h and this folder. Tools
// code: never part of a game.

#if defined(__has_include) && __has_include(<sp/sp.h>)
#include <sp/sp.h>
#else
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#include "../_vendors/sp/sp.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif

typedef enum { EK_BUILD_LINUX, EK_BUILD_WINDOWS, EK_BUILD_WEB, EK_BUILD_TARGETS } ek_build_target_t;
// The processor, for Windows builds (others build for the machine's own): -x64, -arm64 (Windows on ARM).
typedef enum { EK_BUILD_X64, EK_BUILD_ARM64, EK_BUILD_ARCHES } ek_build_arch_t;

typedef enum {
  EK_BUILD_DEFAULT,      // -O0: quick to compile
  EK_BUILD_VERIFICATION, // -O1, AddressSanitizer and UBSan (where the target has them): finds hidden bugs
  EK_BUILD_RELEASE,      // -O2
  EK_BUILD_TSAN,         // -O1, ThreadSanitizer (Linux)
  EK_BUILD_MODES,
} ek_build_mode_t;

#define EK_BUILD_MAX 512u // entries in a list given as an array

typedef struct ek_build ek_build_t;
typedef struct ek_build_program ek_build_program_t;
typedef sp_da(sp_str_t) ek_build_strs_t;

// How a program is built (adds its steps) and run; NULL: the builder's own.
typedef bool ek_build_plan_fn(ek_build_t *b, const ek_build_program_t *p);
typedef s32  ek_build_run_fn(ek_build_t *b, const ek_build_program_t *p, ek_build_strs_t args);
// A command of your own: ./build <name> args...
typedef s32  ek_build_command_fn(ek_build_t *b, ek_build_strs_t args);

// Something to build. With the builder's own plan: sources compiled with
// clang (-std and warnings are yours to give) and linked, for this machine
// only: other targets skip it.
struct ek_build_program {
  const c8 *name;
  const c8 *help;     // for ./build list
  const c8 *group;    // not built by a plain ./build: only by name, or by its group's (./build tools)
  const c8 *sources[EK_BUILD_MAX];
  const c8 *flags;    // compiling: "-Wall -Iinclude"
  const c8 *libs;     // linking: "-lm"
  const c8 *uses[8];  // libraries declared with ek_build_library
  const c8 *out_dir;  // where it goes; NULL: the build's folder (out/linux)
  bool plain;         // only these flags: no optimisation or sanitizers from the mode
  bool test;          // ./build test runs it; a plain ./build builds it
  bool library;       // ek_build_library sets it
  ek_build_plan_fn *plan;
  ek_build_run_fn *run;
  const void *user;
};

// One command that makes one file. Add steps before ek_build_finish (every
// build runs them when they are out of date), or from a plan.
typedef struct {
  const c8 *output;
  const c8 *args[EK_BUILD_MAX];   // the command; none: output is a copy of inputs[0]
  const c8 *inputs[EK_BUILD_MAX]; // what it reads; other steps' outputs are waited for
  const c8 *depfile;              // what else it read, in make's format, written by the command
} ek_build_step_t;

// --- declaring ---

// Reads the options, changes to build.c's folder, and rebuilds this program
// when its source changed (then it runs the new one and exits).
#define ek_build_start(argc, argv) ek_build_start_from(__FILE__, argc, argv)
ek_build_t *ek_build_start_from(const c8 *file, int argc, char **argv);
// Does what the command line asks. The process's exit code.
s32         ek_build_finish(ek_build_t *b);

ek_build_program_t *ek_build_program(ek_build_t *b, const ek_build_program_t *program);
ek_build_program_t *ek_build_library(ek_build_t *b, const ek_build_program_t *library); // static
void        ek_build_command(ek_build_t *b, const c8 *name, const c8 *help, ek_build_command_fn *fn);
// An option of your own: was -name given? (Between start and finish.)
bool        ek_build_flag(ek_build_t *b, const c8 *name, const c8 *help);
void        ek_build_step(ek_build_t *b, const ek_build_step_t *step);
void        ek_build_copy(ek_build_t *b, const c8 *from, const c8 *to);
void        ek_build_copy_dir(ek_build_t *b, const c8 *from, const c8 *to); // everything under from
// A folder's programs: calls declare for each folder in dir that has a main.c.
void        ek_build_each_dir(ek_build_t *b, const c8 *dir, void (*declare)(ek_build_t *b, const c8 *name, const c8 *path));

// --- asking ---

ek_build_target_t ek_build_target(const ek_build_t *b);
ek_build_target_t ek_build_host(void);
ek_build_arch_t   ek_build_arch(const ek_build_t *b);
ek_build_arch_t   ek_build_host_arch(void);
ek_build_mode_t   ek_build_mode(const ek_build_t *b);
const c8         *ek_build_cc(const ek_build_t *b);
const c8         *ek_build_out(ek_build_t *b, const c8 *path); // "out/linux/<path>"
const c8         *ek_build_text(ek_build_t *b, const c8 *fmt, ...); // formatted with sp_fmt; lives as long as the build
bool              ek_build_is_file(const c8 *path);
bool              ek_build_is_dir(const c8 *path);

// --- doing (in commands, and in runs) ---

// The same command line again in another mode, for a command that needs one: if (ek_build_mode(b) != m) return
// ek_build_rerun(b, m). Everything is declared afresh for it.
s32  ek_build_rerun(ek_build_t *b, ek_build_mode_t mode);
// Is a tool there (on PATH, or at a path)? If not, says so, with a hint on how to get it.
bool ek_build_need(ek_build_t *b, const c8 *tool, const c8 *hint);
// Builds the programs named ("" or NULL: what a plain ./build does). Names are separated by spaces.
bool ek_build_make(ek_build_t *b, const c8 *names);
// Runs a command on this terminal. Its exit code. env: "KEY=VALUE KEY2=VALUE2" added to the environment, or NULL.
s32  ek_build_exec(ek_build_t *b, const c8 *command, const c8 *env);
// A command's output, trimmed; empty when it fails.
const c8 *ek_build_capture(ek_build_t *b, const c8 *command);

#endif
