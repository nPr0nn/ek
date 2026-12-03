#ifndef EK_BUILD_INTERNAL_H
#define EK_BUILD_INTERNAL_H

// The builder's own types and the calls plans are written with. Extensions
// (ek_build_engine.c) use them too; a build.c rarely needs to.

#include "ek_build.h"

// Shorthand for the builder's files.
#define EK_S(lit) sp_str_lit(lit)
#define EK_STR(s) sp_fmt_str(s)
#define EK_CSTR(s) sp_fmt_cstr(s)
#define EK_F(b, ...) (sp_fmt((b)->mem, __VA_ARGS__).value)
// Messages (ek_build_say.c): everything the builder says goes through these, so the loading bar stays whole.
#define EK_SAY(b, ...) ek_build_say((b), EK_BUILD_PLAIN, EK_F((b), __VA_ARGS__))
#define EK_ERROR(b, ...) ek_build_say((b), EK_BUILD_BAD, EK_F((b), __VA_ARGS__))

typedef enum { EK_BUILD_PLAIN, EK_BUILD_GOOD, EK_BUILD_BAD, EK_BUILD_DIM } ek_build_tone_t;

typedef enum { EK_STEP_WAITING, EK_STEP_RUNNING, EK_STEP_DONE, EK_STEP_FAILED, EK_STEP_SKIPPED } ek_build_state_t;

typedef struct {
  sp_str_t out;           // the file it makes, and its name in the database
  ek_build_strs_t args;   // the command; empty: copy the one input to out
  ek_build_strs_t inputs; // known beforehand
  sp_da(u32) after;       // steps whose output it reads
  sp_str_t depfile;       // what else it read, written by the compiler
  const c8 *verb;         // what it says it is doing: "compile"
  sp_str_t label;         // and to what; NULL and empty: worked out from the command
  bool color;             // takes -fcolor-diagnostics
  ek_build_state_t state;
  sp_ps_t ps;
  sp_sys_fd_t log_fd;
  sp_str_t log_path;
  sp_tm_epoch_t started;
  sp_tm_point_t timer;
} ek_build_job_t;

// What a step was made from, the last time it succeeded.
typedef struct {
  u64 command; // the command's and the compiler's hash; 0: not to be trusted
  u64 output;  // the output's contents
  ek_build_strs_t deps;
  sp_da(u64) hashes; // the deps' contents
} ek_build_record_t;

typedef struct {
  u64 hash;
  s64 size, sec, nsec;
  bool exists;
  bool seen; // looked at since it last could have changed
} ek_build_file_t;

typedef struct {
  const c8 *name, *help;
  ek_build_command_fn *fn;
} ek_build_command_t;

typedef struct {
  const c8 *name, *help;
} ek_build_flag_t;

struct ek_build {
  sp_mem_t mem;
  // The command line.
  int argc;
  char **argv;
  ek_build_target_t target;
  ek_build_arch_t arch;
  ek_build_mode_t mode;
  sp_str_t cc; // compiler executable ("clang" by default; -cc picks another)
  u32 jobs, port;
  bool ci, verbose, no_open, force;
  ek_build_strs_t words;   // the command, names and unclaimed options, in order
  ek_build_strs_t rest;    // after --
  ek_build_strs_t defines; // -D
  sp_da(ek_build_flag_t) flags; // ek_build_flag's, for help
  // Where.
  sp_str_t root, start_dir, exe;
  sp_str_t me; // the program's name: "build"
  sp_str_t out; // out/linux
  // The terminal.
  bool color, live; // live: there is a loading bar
  bool bar_shown;
  sp_tm_point_t bar_drawn, said;
  bool explained; // why a name wasn't found has been said
  // What there is.
  sp_da(ek_build_program_t *) programs;
  sp_da(ek_build_command_t) commands;
  sp_da(ek_build_job_t) declared; // steps added outside plans
  // Extensions: a name nobody declared (NULL: not known), and a last step after a build that worked.
  const ek_build_program_t *(*find)(ek_build_t *b, sp_str_t name);
  bool (*after)(ek_build_t *b);
  void *engine; // ek_build_engine.c's
  // The build under way.
  bool planning;
  u32 builds; // ek_build_make calls so far
  sp_str_t compiler; // its version, part of every step's command
  sp_da(ek_build_job_t) jobs_list;
  u32 own_steps; // the first ones, from declared
  sp_str_ht(ek_build_record_t) records;
  sp_str_ht(ek_build_file_t) files;
  bool loaded;
  u32 built, failed;
  bool interrupted;
};

// ek_build_util.c
void            ek_build_push_words(ek_build_t *b, ek_build_strs_t *list, sp_str_t words);
ek_build_strs_t ek_build_words(ek_build_t *b, const c8 *text);
ek_build_strs_t ek_build_list(ek_build_t *b);
void            ek_build_push_all(ek_build_strs_t *list, ek_build_strs_t more);
bool            ek_build_has_file(sp_str_t path);
bool            ek_build_has_dir(sp_str_t path);
// A folder's names of one kind, or with recurse the paths of everything of that kind under it; sorted.
ek_build_strs_t ek_build_dir(ek_build_t *b, sp_str_t dir, sp_fs_kind_t kind, bool recurse);
bool            ek_build_write(sp_str_t path, sp_str_t content);
bool            ek_build_write_if_changed(ek_build_t *b, sp_str_t path, sp_str_t content);
sp_err_t        ek_build_move(sp_str_t from, sp_str_t to);
const c8       *ek_build_cstr(ek_build_t *b, sp_str_t s);
s32             ek_build_exec_args(ek_build_t *b, ek_build_strs_t args, const c8 *env, sp_str_t cwd);
void            ek_build_spawn(ek_build_t *b, ek_build_strs_t args); // and don't wait

// ek_build_say.c
void ek_build_say(ek_build_t *b, ek_build_tone_t tone, sp_str_t text);

// ek_build_state.c
ek_build_file_t *ek_build_file(ek_build_t *b, sp_str_t path);
void             ek_build_file_forget(ek_build_t *b, sp_str_t path);

// ek_build_steps.c
u32      ek_build_add(ek_build_t *b, ek_build_job_t job);
void     ek_build_add_copy(ek_build_t *b, sp_str_t from, sp_str_t to);
void     ek_build_add_copy_dir(ek_build_t *b, sp_str_t from, sp_str_t to);
// The source compiled to <out>/obj/<name><suffix>; returns that path.
sp_str_t ek_build_add_compile(ek_build_t *b, sp_str_t source, sp_str_t name, ek_build_strs_t flags, const c8 *suffix);
// The flags every compile takes: -Werror with -ci, then the command line's -D.
void     ek_build_push_common(ek_build_t *b, ek_build_strs_t *flags);

// ek_build_programs.c
const ek_build_program_t *ek_build_find(ek_build_t *b, sp_str_t name);
sp_str_t ek_build_program_path(ek_build_t *b, const ek_build_program_t *p);
bool     ek_build_is_gcc(const ek_build_t *b);

extern const c8 *const ek_build_target_names[EK_BUILD_TARGETS];
extern const c8 *const ek_build_mode_names[EK_BUILD_MODES];

#endif
