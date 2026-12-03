#ifndef EK_BASE_H
#define EK_BASE_H

// sp.h must be the first include of every translation unit: it sets the POSIX
// feature macros before any system header is read. It also gives us u8..u64,
// s8..s64, f32, f64, c8, bool and sp_str_t.
#include "sp/sp.h"

// The only compiler extensions the engine uses live in this file.
#define EK_TYPEOF(x) __typeof__(x)

#define EK_KB(n) ((u64)(n) << 10)
#define EK_MB(n) ((u64)(n) << 20)
#define EK_GB(n) ((u64)(n) << 30)

// Memory primitives for hot paths. The builtins inline small copies, call the
// C library's tuned routines natively, and become memory.copy/memory.fill on
// wasm (bulk memory). sp_mem_copy goes through sp's runtime vtable, an
// indirect call nothing can inline: keep it for cold code.
// Byte counts are u64; size_t is 32 bits on wasm32, where memory is too.
#define EK_MEM_COPY(dst, src, n) __builtin_memcpy((dst), (src), (__SIZE_TYPE__)(n))
#define EK_MEM_SET(dst, byte, n) __builtin_memset((dst), (byte), (__SIZE_TYPE__)(n))
#define EK_MEM_ZERO(dst, n)      __builtin_memset((dst), 0, (__SIZE_TYPE__)(n))
#define EK_PREFETCH(p)           __builtin_prefetch(p) // read soon: any address is fine
#define EK_MEM_MOVE(dst, src, n) __builtin_memmove((dst), (src), (__SIZE_TYPE__)(n)) // overlapping
#define EK_MEM_EQ(a, b, n)       (__builtin_memcmp((a), (b), (__SIZE_TYPE__)(n)) == 0)

// Bit scans of a nonzero u64: trailing and leading zero bits (one instruction).
#define EK_CTZ64(x) ((u32)__builtin_ctzll((unsigned long long)(x)))
#define EK_CLZ64(x) ((u32)__builtin_clzll((unsigned long long)(x)))

// Byte swaps (one instruction), for big-endian file formats: every ek target
// (x86-64, ARM64, wasm32) is little-endian.
#define EK_BSWAP32(x) ((u32)__builtin_bswap32((u32)(x)))
#define EK_BSWAP64(x) ((u64)__builtin_bswap64((u64)(x)))
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
  #error "ek assumes a little-endian target"
#endif

#define EK_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define EK_MIN(a, b) ((a) < (b) ? (a) : (b))
#define EK_MAX(a, b) ((a) > (b) ? (a) : (b))
#define EK_CLAMP(x, lo, hi) EK_MIN(EK_MAX((x), (lo)), (hi))

// Byte counts are u64; count * size goes through here. A division check, not
// __builtin_mul_overflow: that needs a 128-bit multiply from compiler-rt on
// 32-bit targets like wasm32.
static inline bool ek_mul_ok(u64 a, u64 b, u64 *out) {
  if (a != 0 && b > UINT64_MAX / a) return false;
  *out = a * b;
  return true;
}

// Data and IO failures are values that propagate up. Programmer errors are
// EK_ASSERT.
typedef enum {
  EK_OK = 0,
  EK_ERR_NOT_FOUND,
  EK_ERR_IO,
  EK_ERR_INVALID_DATA,
  EK_ERR_UNSUPPORTED,
  EK_ERR_OUT_OF_MEMORY,
  EK_ERR_INVALID_ARGUMENT, // a bad name or path (ek_path_is_portable_name for saves)
  EK_ERR_DENIED,           // the OS refused: permissions, a read-only disk, a file in use
  EK_ERR_BUSY,             // no free slot (EK_IO_SLOTS requests in flight)
} ek_err_t;

const c8 *ek_err_name(ek_err_t err);

void ek_assert_failed(const c8 *file, u32 line, const c8 *expr);

#if defined(EK_DEV)
  #define EK_ASSERT(x) ((x) ? (void)0 : (ek_assert_failed(__FILE__, __LINE__, #x), __builtin_trap()))
#else
  // sizeof keeps variables that only asserts read "used" without evaluating x.
  #define EK_ASSERT(x) ((void)sizeof(x))
#endif

// AddressSanitizer poisoning for memory an arena hands back or takes away.
#if defined(__SANITIZE_ADDRESS__)
  #include <sanitizer/asan_interface.h>
  #define EK_ASAN_POISON(p, n)   __asan_poison_memory_region((p), (n))
  #define EK_ASAN_UNPOISON(p, n) __asan_unpoison_memory_region((p), (n))
#else
  #define EK_ASAN_POISON(p, n)   ((void)(p), (void)(n))
  #define EK_ASAN_UNPOISON(p, n) ((void)(p), (void)(n))
#endif

#endif
