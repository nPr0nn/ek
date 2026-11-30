// The part of <string.h> vendored code uses on wasm (see stdlib.h here).
// sp.h defines memcpy, memmove, memset and memcmp; ../ek_libc_shim.c the rest.
#ifndef EK_WEB_STRING_H
#define EK_WEB_STRING_H
#include <stddef.h>
void *memcpy(void *restrict dst, const void *restrict src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
#endif
