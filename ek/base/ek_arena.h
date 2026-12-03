#ifndef EK_ARENA_H
#define EK_ARENA_H

#include "base/ek_base.h"
#include "base/ek_log.h"

// A linear allocator. Memory comes back zeroed and pointers never move.
//
// Where the platform can reserve address space cheaply (desktop, consoles),
// an arena is one reservation whose pages are committed as it grows. Where it
// can't (wasm), it chains blocks: a push that doesn't fit starts a new block.
// Either way the arena is one position space: ek_arena_pos and ek_temp_t
// work across blocks, and popping back frees the blocks above.
//
// The first block's header is the arena itself.
typedef struct ek_arena ek_arena_t;
struct ek_arena {
  ek_arena_t *current; // the block pushes go to (read from the first block only)
  ek_arena_t *prev;    // the block before this one
  u64 base;            // where this block starts in the arena's position space
  u64 reserved;        // bytes of address space in this block, header included
  u64 committed;       // bytes of this block backed by memory
  u64 pos;             // next free byte in this block
  u64 block_size;      // reservation of each chained block; 0: one reservation, never chains
};

// Marks a position to roll back to: the scope for temporaries.
typedef struct {
  ek_arena_t *arena;
  u64 pos;
} ek_temp_t;

// reserve is how far the arena may grow. Above the platform's cheap
// reservation size, the arena chains blocks of that size instead. NULL (and
// an error log) when the memory can't be had.
ek_arena_t *ek_arena_create(u64 reserve);
// block_size 0: one reservation of reserve bytes. Otherwise a first block of
// reserve bytes, then chained blocks of block_size (or larger, for big pushes).
ek_arena_t *ek_arena_create_pro(u64 reserve, u64 block_size);
void        ek_arena_destroy(ek_arena_t *arena);

// Zeroed memory. Running out of a single reservation is fatal: size
// reservations generously, they cost address space, not memory.
void *ek_arena_push(ek_arena_t *arena, u64 size, u64 align);
void *ek_arena_push_array(ek_arena_t *arena, u64 size, u64 count, u64 align);
// Not zeroed (dev builds: popped memory reads 0xDD): only for big buffers
// whose every byte is written before it is read, where zeroing would cost
// more than the work (the 3D renderer's sort keys: megabytes a frame).
void *ek_arena_push_no_zero(ek_arena_t *arena, u64 size, u64 align);
void *ek_arena_push_array_no_zero(ek_arena_t *arena, u64 size, u64 count, u64 align);
u64   ek_arena_pos(ek_arena_t *arena);
// For sizes that come from data (a file's header): NULL when they don't fit, where the others stop the program.
void *ek_arena_try_push(ek_arena_t *arena, u64 size, u64 align, bool zero);
void  ek_arena_pop_to(ek_arena_t *arena, u64 pos);
void  ek_arena_clear(ek_arena_t *arena);
// Single-block arena snapshot & in-place restore (live loop in desktop dev builds; preserves pointers).
bool  ek_arena_snapshot(ek_arena_t *arena, ek_arena_t *dst, u64 *out_pos, u8 **out_bytes, u64 *out_len);
bool  ek_arena_restore(ek_arena_t *arena, u64 pos, const u8 *bytes, u64 len);

// A null-terminated copy of s, for the OS calls that need one.
c8 *ek_arena_cstr(ek_arena_t *arena, sp_str_t s);

ek_temp_t ek_temp_begin(ek_arena_t *arena);
void      ek_temp_end(ek_temp_t temp);

#define EK_PUSH(arena, T)          ((T *)ek_arena_push((arena), sizeof(T), _Alignof(T)))
#define EK_PUSH_ARRAY(arena, T, n) ((T *)ek_arena_push_array((arena), sizeof(T), (n), _Alignof(T)))
#define EK_PUSH_ARRAY_NO_ZERO(arena, T, n) ((T *)ek_arena_push_array_no_zero((arena), sizeof(T), (n), _Alignof(T)))

#endif
