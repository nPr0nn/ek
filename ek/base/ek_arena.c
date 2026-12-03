// Commit in 64 KB steps: a multiple of every page size we target (4 KB, 16 KB,
// 64 KB, and wasm's 64 KB pages), and few enough syscalls.
#define EK_ARENA_COMMIT_STEP EK_KB(64)
// Every block starts with its header; positions inside a block start after it.
#define EK_ARENA_HEADER ((u64)((sizeof(ek_arena_t) + 15) & ~(u64)15))

static bool ek_align_up_ok(u64 x, u64 align, u64 *out) {
  if (x > UINT64_MAX - (align - 1u)) return false;
  *out = (x + align - 1u) & ~(align - 1u);
  return true;
}

static u64 ek_align_up(u64 x, u64 align) {
  u64 out = 0;
  if (!ek_align_up_ok(x, align, &out)) EK_FATAL("arena", "alignment of {} bytes overflows", sp_fmt_uint(x));
  return out;
}

// One reservation with its first commit step and a fresh header.
static ek_arena_t *ek_arena_block_new(u64 reserve) {
  if (!ek_align_up_ok(EK_MAX(reserve, EK_ARENA_COMMIT_STEP), EK_ARENA_COMMIT_STEP, &reserve)) return NULL;
  u8 *base = ek_platform_vm_reserve(reserve);
  if (!base) return NULL;
  if (!ek_platform_vm_commit(base, EK_ARENA_COMMIT_STEP)) {
    ek_platform_vm_release(base, reserve);
    return NULL;
  }
  ek_arena_t *block = (ek_arena_t *)base;
  *block = (ek_arena_t){
    .current = block,
    .reserved = reserve,
    .committed = EK_ARENA_COMMIT_STEP,
    .pos = EK_ARENA_HEADER,
  };
  EK_ASAN_POISON(base + block->pos, block->committed - block->pos);
  return block;
}

static void ek_arena_block_free(ek_arena_t *block) {
  u64 reserved = block->reserved;
  EK_ASAN_UNPOISON(block, block->committed);
  ek_platform_vm_release(block, reserved);
}

ek_arena_t *ek_arena_create_pro(u64 reserve, u64 block_size) {
  ek_arena_t *arena = ek_arena_block_new(reserve);
  if (!arena) {
    EK_LOG(EK_LOG_ERROR, "arena", "could not reserve {} bytes", sp_fmt_uint(reserve));
    return NULL;
  }
  arena->block_size = block_size;
  return arena;
}

ek_arena_t *ek_arena_create(u64 reserve) {
  u64 limit = ek_platform_vm_reserve_limit();
  return reserve <= limit ? ek_arena_create_pro(reserve, 0) : ek_arena_create_pro(limit, limit);
}

void ek_arena_destroy(ek_arena_t *arena) {
  ek_arena_t *block = arena->current;
  while (block != arena) {
    ek_arena_t *prev = block->prev;
    ek_arena_block_free(block);
    block = prev;
  }
  ek_arena_block_free(arena);
}

// must: running out is fatal; else NULL, and nothing changed.
static void *ek_arena_push_impl(ek_arena_t *arena, u64 size, u64 align, bool zero, bool must) {
  EK_ASSERT(align != 0 && (align & (align - 1)) == 0);

  ek_arena_t *block = arena->current;
  u64 start = ek_align_up(block->pos, align);
  if (start > block->reserved || size > block->reserved - start) {
    if (!arena->block_size) {
      if (!must) return NULL;
      EK_FATAL("arena", "out of reserved space: {} bytes wanted, {} of {} used",
               sp_fmt_uint(size), sp_fmt_uint(block->pos), sp_fmt_uint(block->reserved));
    }
    // A push bigger than a block gets a block of its own size.
    u64 need = ek_align_up(EK_ARENA_HEADER, align) + size;
    if (need < size && !must) return NULL;
    if (need < size) EK_FATAL("arena", "push of {} bytes overflows", sp_fmt_uint(size));
    ek_arena_t *next = ek_arena_block_new(EK_MAX(arena->block_size, need));
    if (!next && !must) return NULL;
    if (!next) EK_FATAL("arena", "out of memory chaining a block for {} bytes", sp_fmt_uint(size));
    next->prev = block;
    next->base = block->base + block->reserved;
    arena->current = next;
    block = next;
    start = ek_align_up(block->pos, align);
  }
  u64 end = start + size;

  u8 *base = (u8 *)block;
  if (end > block->committed) {
    u64 commit_end = EK_MIN(ek_align_up(end, EK_ARENA_COMMIT_STEP), block->reserved);
    if (!ek_platform_vm_commit(base + block->committed, commit_end - block->committed)) {
      if (!must) return NULL;
      EK_FATAL("arena", "out of memory committing {} bytes", sp_fmt_uint(commit_end - block->committed));
    }
    EK_ASAN_POISON(base + block->committed, commit_end - block->committed);
    block->committed = commit_end;
  }

  block->pos = end;
  EK_ASAN_UNPOISON(base + start, size);
  // Popped memory is dirty, so zero every push rather than tracking which pages
  // are still fresh from the OS.
  if (zero) EK_MEM_ZERO(base + start, size);
  return base + start;
}

void *ek_arena_push(ek_arena_t *arena, u64 size, u64 align) {
  return ek_arena_push_impl(arena, size, align, true, true);
}

void *ek_arena_try_push(ek_arena_t *arena, u64 size, u64 align, bool zero) {
  return ek_arena_push_impl(arena, size, align, zero, false);
}

void *ek_arena_push_no_zero(ek_arena_t *arena, u64 size, u64 align) {
  return ek_arena_push_impl(arena, size, align, false, true);
}

static u64 ek_arena_array_bytes(u64 size, u64 count) {
  u64 total = 0;
  if (!ek_mul_ok(size, count, &total)) {
    EK_FATAL("arena", "array size overflows: {} x {} bytes", sp_fmt_uint(count), sp_fmt_uint(size));
  }
  return total;
}

void *ek_arena_push_array(ek_arena_t *arena, u64 size, u64 count, u64 align) {
  return ek_arena_push_impl(arena, ek_arena_array_bytes(size, count), align, true, true);
}

void *ek_arena_push_array_no_zero(ek_arena_t *arena, u64 size, u64 count, u64 align) {
  return ek_arena_push_impl(arena, ek_arena_array_bytes(size, count), align, false, true);
}

u64 ek_arena_pos(ek_arena_t *arena) {
  return arena->current->base + arena->current->pos;
}

void ek_arena_pop_to(ek_arena_t *arena, u64 pos) {
  EK_ASSERT(pos <= ek_arena_pos(arena));

  // Blocks that start at or above pos hold nothing to keep.
  ek_arena_t *block = arena->current;
  while (block != arena && block->base >= pos) {
    ek_arena_t *prev = block->prev;
    ek_arena_block_free(block);
    block = prev;
  }
  arena->current = block;

  u64 local = EK_MAX(pos - EK_MIN(pos, block->base), EK_ARENA_HEADER);
  if (local >= block->pos) return;

  u8 *base = (u8 *)block;
#if defined(EK_DEV)
  // Use-after-pop reads 0xDD instead of plausible old data. Alignment padding
  // inside the range is still poisoned, so open it up for the fill.
  EK_ASAN_UNPOISON(base + local, block->pos - local);
  EK_MEM_SET(base + local, 0xDD, block->pos - local);
#endif
  EK_ASAN_POISON(base + local, block->pos - local);
  block->pos = local;
}

void ek_arena_clear(ek_arena_t *arena) {
  ek_arena_pop_to(arena, 0);
}

bool ek_arena_snapshot(ek_arena_t *arena, ek_arena_t *dst, u64 *out_pos, u8 **out_bytes, u64 *out_len) {
  if (!arena || !dst || arena->current != arena || arena->block_size != 0) return false;
  u64 pos = arena->pos;
  if (pos < EK_ARENA_HEADER) return false;
  u64 len = pos - EK_ARENA_HEADER;
  u8 *copy = len ? ek_arena_push_no_zero(dst, len, 16) : NULL;
  if (len) {
    // Unpoison alignment padding inside [EK_ARENA_HEADER, pos) so ASan allows copying the whole range.
    EK_ASAN_UNPOISON((u8 *)arena + EK_ARENA_HEADER, len);
    EK_MEM_COPY(copy, (u8 *)arena + EK_ARENA_HEADER, len);
  }
  *out_pos = pos;
  *out_bytes = copy;
  *out_len = len;
  return true;
}

bool ek_arena_restore(ek_arena_t *arena, u64 pos, const u8 *bytes, u64 len) {
  if (!arena || arena->current != arena || arena->block_size != 0) return false;
  if (pos < EK_ARENA_HEADER || pos - EK_ARENA_HEADER != len || pos > arena->reserved) return false;
  u8 *base = (u8 *)arena;
  if (pos > arena->committed) {
    u64 commit_end = EK_MIN(ek_align_up(pos, EK_ARENA_COMMIT_STEP), arena->reserved);
    if (!ek_platform_vm_commit(base + arena->committed, commit_end - arena->committed)) return false;
    arena->committed = commit_end;
  }
  if (len) {
    EK_ASAN_UNPOISON(base + EK_ARENA_HEADER, len);
    EK_MEM_COPY(base + EK_ARENA_HEADER, bytes, len);
  }
  arena->pos = pos;
  EK_ASAN_POISON(base + pos, arena->committed - pos);
  return true;
}

c8 *ek_arena_cstr(ek_arena_t *arena, sp_str_t s) {
  c8 *out = ek_arena_push(arena, (u64)s.len + 1, 1);
  if (s.len) sp_mem_copy(out, s.data, s.len);
  return out;
}

ek_temp_t ek_temp_begin(ek_arena_t *arena) {
  return (ek_temp_t){ .arena = arena, .pos = ek_arena_pos(arena) };
}

void ek_temp_end(ek_temp_t temp) {
  ek_arena_pop_to(temp.arena, temp.pos);
}
