// A plain C project: no engine. ek/ is a copy or a link of the engine's folder
// (only ek/builder and ek/_vendors/sp are needed).
#include "ek/builder/ek_build.c"

static s32 say(ek_build_t *b, ek_build_strs_t args) {
  (void)b;
  sp_da_for(args, i) sp_log("said {}", sp_fmt_str(args[i]));
  return 7;
}

static s32 verified(ek_build_t *b, ek_build_strs_t args) {
  if (ek_build_mode(b) != EK_BUILD_VERIFICATION) return ek_build_rerun(b, EK_BUILD_VERIFICATION);
  return ek_build_make(b, "hello") && sp_da_size(args) == 1 ? 5 : 1;
}

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);
  bool loud = ek_build_flag(b, "-loud", "shout");

  // A generated header: any command can be a step.
  const c8 *generated = ek_build_out(b, "gen/version.h");
  ek_build_step(b, &(ek_build_step_t){ .output = generated, .args = { "cp", "src/version.in", generated }, .inputs = { "src/version.in" } });

  ek_build_library(b, &(ek_build_program_t){ .name = "greet", .sources = { "src/greet.c" }, .flags = "-Wall", .group = "libs" });
  ek_build_program(b, &(ek_build_program_t){
    .name = "hello", .sources = { "src/main.c" }, .uses = { "greet" },
    .flags = ek_build_text(b, "-Wall -I{} {}", sp_fmt_cstr(ek_build_out(b, "gen")), sp_fmt_cstr(loud ? "-DLOUD" : "")),
  });
  ek_build_program(b, &(ek_build_program_t){ .name = "check", .sources = { "src/check.c" }, .uses = { "greet" }, .test = true });
  ek_build_command(b, "say", "says what it is given", say);
  ek_build_command(b, "verified", "a command that needs a mode", verified);
  return ek_build_finish(b);
}
