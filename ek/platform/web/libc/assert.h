// The part of <assert.h> vendored code (stb_vorbis) uses on wasm: a failed
// assertion traps, as EK_ASSERT does.
#ifndef EK_WEB_ASSERT_H
#define EK_WEB_ASSERT_H
#define assert(x) ((x) ? (void)0 : __builtin_trap())
#endif
