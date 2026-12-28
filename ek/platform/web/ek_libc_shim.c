// The few libc functions sp.h and vendored code call on wasm, where there is
// no libc. sp.h brings its own memcpy, memmove, memset and memcmp; libm calls
// (sinf, ...) become imports that js/ek_platform.js answers from Math.
// Toolchain glue, like the Win32 no-CRT file: it may use what the compiler
// offers (__int128, __builtin_memcpy) outside ek_base.h's macros.

#include "platform/web/libc/math.h"

__SIZE_TYPE__ strlen(const char *s);
__SIZE_TYPE__ strlen(const char *s) {
  const char *end = s;
  while (*end) end++;
  return (__SIZE_TYPE__)(end - s);
}

int abs(int x);
int abs(int x) {
  return x < 0 ? -x : x;
}

int strncmp(const char *a, const char *b, __SIZE_TYPE__ n);
int strncmp(const char *a, const char *b, __SIZE_TYPE__ n) {
  for (; n; n--, a++, b++) {
    if (*a != *b || !*a) return (unsigned char)*a - (unsigned char)*b;
  }
  return 0;
}

int strcmp(const char *a, const char *b);
int strcmp(const char *a, const char *b) {
  for (; *a == *b && *a; a++, b++) {}
  return (unsigned char)*a - (unsigned char)*b;
}

// stb_vorbis sorts its codebooks: a heapsort (no recursion, no allocation).
static void ek_shim_swap(unsigned char *a, unsigned char *b, __SIZE_TYPE__ size) {
  for (__SIZE_TYPE__ i = 0; i < size; i++) {
    unsigned char t = a[i];
    a[i] = b[i];
    b[i] = t;
  }
}

static void ek_shim_sift(unsigned char *base, __SIZE_TYPE__ root, __SIZE_TYPE__ count, __SIZE_TYPE__ size,
                         int (*compare)(const void *, const void *)) {
  for (;;) {
    __SIZE_TYPE__ child = root * 2 + 1;
    if (child >= count) return;
    if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0) child++;
    if (compare(base + root * size, base + child * size) >= 0) return;
    ek_shim_swap(base + root * size, base + child * size, size);
    root = child;
  }
}

void qsort(void *base, __SIZE_TYPE__ count, __SIZE_TYPE__ size, int (*compare)(const void *, const void *));
void qsort(void *base, __SIZE_TYPE__ count, __SIZE_TYPE__ size, int (*compare)(const void *, const void *)) {
  unsigned char *b = base;
  if (count < 2) return;
  for (__SIZE_TYPE__ i = count / 2; i-- > 0;) ek_shim_sift(b, i, count, size, compare);
  for (__SIZE_TYPE__ end = count - 1; end > 0; end--) {
    ek_shim_swap(b, b + end * size, size);
    ek_shim_sift(b, 0, end, size, compare);
  }
}

// x * 2^e, in steps that stay inside double's exponent range.
double ldexp(double x, int e) {
  while (e > 1000) {
    x *= 0x1p1000;
    e -= 1000;
  }
  while (e < -1000) {
    x *= 0x1p-1000;
    e += 1000;
  }
  unsigned long long bits = (unsigned long long)(e + 1023) << 52; // 2^e, a normal double for |e| <= 1000
  double scale;
  __builtin_memcpy(&scale, &bits, sizeof(scale));
  return x * scale;
}

float expf(float x);
float exp2f(float x);
float exp2f(float x) {
  // expf is an import (Math.exp). Not powf(2, x): clang turns that back into exp2f.
  return expf(x * 0.693147181f);
}

// compiler-rt's 128-bit multiply. clang calls it on wasm32 for a 64-bit
// multiply-high, which is how it divides a u64 by a constant. Built from
// 32-bit halves, so it never calls itself.
__int128 __multi3(__int128 a, __int128 b);
__int128 __multi3(__int128 a, __int128 b) {
  unsigned long long al = (unsigned long long)a, ah = (unsigned long long)((unsigned __int128)a >> 64);
  unsigned long long bl = (unsigned long long)b, bh = (unsigned long long)((unsigned __int128)b >> 64);
  unsigned long long a0 = al & 0xFFFFFFFFu, a1 = al >> 32, b0 = bl & 0xFFFFFFFFu, b1 = bl >> 32;
  unsigned long long p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
  unsigned long long mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
  unsigned long long lo = (p00 & 0xFFFFFFFFu) | (mid << 32);
  unsigned long long hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32) + al * bh + ah * bl;
  return (__int128)(((unsigned __int128)hi << 64) | lo);
}

// Its 128-bit shifts, by 0 to 127, in halves for the same reason.
__int128 __ashlti3(__int128 a, int by);
__int128 __ashlti3(__int128 a, int by) {
  unsigned long long lo = (unsigned long long)a, hi = (unsigned long long)((unsigned __int128)a >> 64);
  if (by >= 64) hi = lo << (by - 64), lo = 0;
  else if (by) hi = hi << by | lo >> (64 - by), lo <<= by;
  return (__int128)(((unsigned __int128)hi << 64) | lo);
}

__int128 __lshrti3(__int128 a, int by);
__int128 __lshrti3(__int128 a, int by) {
  unsigned long long lo = (unsigned long long)a, hi = (unsigned long long)((unsigned __int128)a >> 64);
  if (by >= 64) lo = hi >> (by - 64), hi = 0;
  else if (by) lo = lo >> by | hi << (64 - by), hi >>= by;
  return (__int128)(((unsigned __int128)hi << 64) | lo);
}
