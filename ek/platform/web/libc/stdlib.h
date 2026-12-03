// The part of <stdlib.h> vendored code (stb_image) uses on wasm, where there
// is no libc: declarations only. Definitions: ../ek_libc_shim.c, or wasm
// instructions. Allocation is not here on purpose: vendored code allocates
// through its own macros, from arenas (image/ek_image_codec.c).
#ifndef EK_WEB_STDLIB_H
#define EK_WEB_STDLIB_H
#include <stddef.h>
int abs(int x);
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
#endif
