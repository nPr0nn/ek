#ifndef EK_HANDLE_H
#define EK_HANDLE_H

#include "base/ek_arena.h"

// Generational handles: a u32 holding a slot index (low 20 bits) and the
// slot's generation (high 12 bits). Generations start at 1, so 0 is the null
// handle. Freeing a slot bumps its generation, which turns every copy of the
// old handle stale instead of letting it read whatever reuses the slot.
//
// A pool only hands out slot indices; the owner keeps the data in its own
// fixed array of the same capacity. Typed handles wrap the u32:
//   typedef struct { u32 v; } ek_gpu_pipeline_h;

#define EK_HANDLE_INDEX_BITS 20u
#define EK_HANDLE_INDEX_MASK ((1u << EK_HANDLE_INDEX_BITS) - 1u)
#define EK_HANDLE_GEN_MAX    ((1u << (32u - EK_HANDLE_INDEX_BITS)) - 1u)
#define EK_HANDLE_MAX_SLOTS  (EK_HANDLE_INDEX_MASK + 1u)

typedef struct {
  u32 *generations; // per slot
  u32 *free_slots;  // stack of freed slot indices
  u32  free_count;
  u32  used_slots;  // slots below this have been handed out at least once
  u32  capacity;
} ek_pool_t;

void ek_pool_init(ek_pool_t *pool, ek_arena_t *arena, u32 capacity);
u32  ek_pool_alloc(ek_pool_t *pool); // 0 when the pool is full
void ek_pool_free(ek_pool_t *pool, u32 handle);
bool ek_pool_alive(const ek_pool_t *pool, u32 handle);

static inline u32 ek_handle_index(u32 handle) {
  return handle & EK_HANDLE_INDEX_MASK;
}

#endif
