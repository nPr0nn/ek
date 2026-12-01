// The builder as one unity: build.c includes this file (or ek_build_engine.c,
// which includes it). See ek_build.h.
#if !defined(EK_BUILD_C)
#define EK_BUILD_C

#if !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#define SP_IMPLEMENTATION
#include "ek_build.h"
#include "ek_build_internal.h"

const c8 *const ek_build_target_names[EK_BUILD_TARGETS] = { "linux", "windows", "web" };
const c8 *const ek_build_mode_names[EK_BUILD_MODES] = { "default", "verification", "release", "tsan" };

#include "ek_build_util.c"
#include "ek_build_say.c"
#include "ek_build_state.c"
#include "ek_build_steps.c"
#include "ek_build_programs.c"
#include "ek_build_cli.c"

#endif
