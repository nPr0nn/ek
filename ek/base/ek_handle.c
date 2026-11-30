void ek_pool_init(ek_pool_t *pool, ek_arena_t *arena, u32 capacity) {
  EK_ASSERT(capacity > 0 && capacity <= EK_HANDLE_MAX_SLOTS);
  *pool = (ek_pool_t){
    .generations = EK_PUSH_ARRAY(arena, u32, capacity),
    .free_slots = EK_PUSH_ARRAY(arena, u32, capacity),
    .capacity = capacity,
  };
}

u32 ek_pool_alloc(ek_pool_t *pool) {
  u32 index;
  if (pool->free_count > 0) {
    index = pool->free_slots[--pool->free_count];
  } else if (pool->used_slots < pool->capacity) {
    index = pool->used_slots++;
    pool->generations[index] = 1;
  } else {
    return 0;
  }
  return (pool->generations[index] << EK_HANDLE_INDEX_BITS) | index;
}

bool ek_pool_alive(const ek_pool_t *pool, u32 handle) {
  u32 index = ek_handle_index(handle);
  return handle != 0 && index < pool->used_slots &&
         pool->generations[index] == handle >> EK_HANDLE_INDEX_BITS;
}

void ek_pool_free(ek_pool_t *pool, u32 handle) {
  EK_ASSERT(ek_pool_alive(pool, handle));
  if (!ek_pool_alive(pool, handle)) return; // double free in release: ignore, never corrupt the free list

  u32 index = ek_handle_index(handle);
  u32 gen = pool->generations[index];
  pool->generations[index] = gen == EK_HANDLE_GEN_MAX ? 1 : gen + 1;
  pool->free_slots[pool->free_count++] = index;
}
