// The world's storage: the entity table, tables of chunks, and the changes that ek_world_apply makes. Queries are
// ek_world_query.c.
//
// Nothing in the world's memory moves. Lists that grow are doubling blocks (ek_steps_t), and rows live in chunks from
// one pool, so a pointer into a chunk is good until the row itself moves, which only ek_world_apply does.
#include "world/ek_world.h"

#ifndef EK_WORLD_CHUNK_BYTES
  #define EK_WORLD_CHUNK_BYTES 16384u // at most 65536: offsets in a chunk are 16 bits
#endif
#define EK_WORLD_ALIGN 64u         // of a component's array in its chunk
#define EK_WORLD_TABLES 4096u      // sets of components in use at once
#define EK_WORLD_QUERIES 512u
#define EK_WORLD_MASK_WORDS (EK_WORLD_COMPONENTS / 64u)
#define EK_WORLD_COMMAND_BLOCK 65536u
#define EK_WORLD_LANE_BYTES EK_MB(256) // address space for one lane's changes between two applies
#define EK_WORLD_PROMISED 0x80000000u  // in gen: an entity ek_world_apply will make; the low bits are the lane

typedef struct {
  u64 bits[EK_WORLD_MASK_WORDS];
} ek_mask_t;

// A list that grows without moving: blocks of 8, 8, 16, 32, .. items.
typedef struct {
  void *blocks[26];
} ek_steps_t;

typedef struct {
  u8 *chunk; // NULL: not alive (row and table then hold the next free index)
  u32 gen;
  u16 table, row;
} ek_entity_slot_t;

typedef struct {
  ek_mask_t mask;
  u64 hash;
  u32 count;     // rows queries see
  u32 filled;    // and those spawned since the last apply
  u32 per_chunk; // rows
  u32 row_bytes;
  u32 chunk_count, column_count;
  ek_steps_t chunks; // u8 *
  u8 columns[EK_WORLD_COMPONENTS]; // the ids that have data, ascending
  // Where a component's array starts in a chunk; 0: not in this table, or a tag. The u32 before it is its version.
  u16 offsets[EK_WORLD_COMPONENTS];
} ek_table_t;

typedef struct {
  ek_mask_t with, without;
  ek_steps_t tables; // u16
  u32 count;
} ek_query_slot_t;

typedef struct {
  const c8 *name;
  const ek_type_t *type; // NULL: a tag
  u32 size;
  u32 entity_count;      // ek_entity_t fields in it, anywhere
  const u32 *entities;   // their offsets
} ek_component_slot_t;

enum { EK_COMMAND_SPAWN, EK_COMMAND_ADD, EK_COMMAND_REMOVE, EK_COMMAND_DESPAWN, EK_COMMAND_PARENT };

typedef struct {
  u64 order; // ek_lane_order, with the chunk for an item in ek_world_run: what makes the lanes' changes one list
  ek_entity_t entity;
  u32 size;  // of the value after it
  u8 kind, id;
} ek_command_t;

typedef struct ek_command_block ek_command_block_t;
struct ek_command_block {
  ek_command_block_t *next;
  u32 used;
  _Alignas(8) u8 bytes[EK_WORLD_COMMAND_BLOCK - 16u];
};

typedef struct {
  _Alignas(64) ek_arena_t *arena; // the lane's own: made the first time it asks for a change
  ek_command_block_t *first, *last;
  u32 spawned;
  u32 chunk; // in ek_world_run: which of the run's chunks this lane is at, from 1
} ek_world_lane_t;

typedef struct {
  u32 parent, first, last, prev, next; // entity indices; 0: none
} ek_tree_node_t;

struct ek_world {
  ek_arena_t *arena;
  ek_component_slot_t components[EK_WORLD_COMPONENTS];
  u32 component_count; // ids are 1 .. component_count

  ek_entity_slot_t *slots;
  u32 max_entities, used_slots, free_slot, alive;

  ek_steps_t tables; // ek_table_t
  u32 table_count;
  u16 table_map[EK_WORLD_TABLES * 2u]; // by hash; table + 1
  u16 spawned[EK_WORLD_TABLES];        // tables with rows queries don't see yet
  u32 spawned_count;

  u8 *free_chunk; // the first of the free ones; each starts with the next
  u32 chunk_count, free_chunks, max_chunks;
  u64 components_hash; // the same for two worlds whose rows can be copied from one to the other

  u32 version; // what a write puts on its column

  ek_query_slot_t queries[EK_WORLD_QUERIES];
  u32 query_map[EK_WORLD_QUERIES * 2u]; // by hash; query + 1; atomic: lanes look queries up while one adds another
  u32 query_count;
  sp_spin_lock_t query_lock;

  ek_tree_node_t *tree; // one per slot, from the first parent given; NULL until then
  u32 tree_used;        // of tree, cleared
  u32 child_count;
  bool tree_changed;    // since the order below was made
  u32 *tree_order, *tree_levels; // children, parents first; level i is [tree_levels[i], tree_levels[i + 1])
  u32 tree_level_count;
  u32 *moved; // per slot: the last transform pass that moved it
  u32 moved_used, transform_pass, transform_marks[2]; // marks: 3D, 2D

  ek_world_lane_t lanes[EK_LANE_MAX];
};

// ---------------------------------------------------------------------------
// Small parts

static inline bool ek_mask_has(const ek_mask_t *m, u32 id) { return m->bits[id >> 6] >> (id & 63u) & 1u; }
static inline void ek_mask_set(ek_mask_t *m, u32 id) { m->bits[id >> 6] |= 1ull << (id & 63u); }
static inline void ek_mask_clear(ek_mask_t *m, u32 id) { m->bits[id >> 6] &= ~(1ull << (id & 63u)); }
static inline bool ek_mask_same(const ek_mask_t *a, const ek_mask_t *b) { return EK_MEM_EQ(a, b, sizeof(*a)); }

static u64 ek_mask_hash(const ek_mask_t *m, u64 h) {
  for (u32 i = 0; i < EK_WORLD_MASK_WORDS; i++) {
    h = (h ^ m->bits[i]) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 32;
  }
  return h;
}

static inline void *ek_steps_at(const ek_steps_t *s, u32 i, u32 size) {
  if (i < 8u) return (u8 *)s->blocks[0] + (u64)i * size;
  u32 top = 63u - EK_CLZ64(i); // block 1 is [8, 16), 2 is [16, 32)..
  return (u8 *)s->blocks[top - 2u] + (u64)(i - (1u << top)) * size;
}

// Room for item i, which is one past the last.
static void *ek_steps_push(ek_steps_t *s, ek_arena_t *arena, u32 i, u32 size) {
  u32 top = i < 8u ? 0u : 63u - EK_CLZ64(i), block = i < 8u ? 0u : top - 2u, start = i < 8u ? 0u : 1u << top;
  if (!s->blocks[block]) s->blocks[block] = ek_arena_push_array(arena, size, i < 8u ? 8u : 1u << top, 16u);
  return (u8 *)s->blocks[block] + (u64)(i - start) * size;
}

static inline ek_table_t *ek_world_table(const ek_world_t *w, u32 table) { return ek_steps_at(&w->tables, table, sizeof(ek_table_t)); }
static inline u8 *ek_table_chunk(const ek_table_t *t, u32 i) { return *(u8 **)ek_steps_at(&t->chunks, i, sizeof(u8 *)); }
static inline ek_entity_t *ek_chunk_entities(u8 *chunk) { return (ek_entity_t *)(void *)(chunk + EK_WORLD_ALIGN); }

// A column's version. Lanes that write rows of one chunk through ek_world_get store the same number, so relaxed is enough.
static inline u32 *ek_column_version(u8 *column) { return (u32 *)(void *)(column - sizeof(u32)); }
static inline void ek_column_touch(const ek_world_t *w, u8 *column) {
  u32 *version = ek_column_version(column);
  if (sp_atomic_u32_load(version, SP_ATOMIC_RELAXED) != w->version) sp_atomic_u32_store(version, w->version, SP_ATOMIC_RELAXED);
}

static void ek_chunk_touch(const ek_world_t *w, const ek_table_t *t, u8 *chunk) {
  for (u32 i = 0; i < t->column_count; i++) ek_column_touch(w, chunk + t->offsets[t->columns[i]]);
}

// Lane 0's own code: not an item of an assist, nor of ek_world_run.
static inline bool ek_world_narrow(const ek_world_t *w) {
  return ek_lane_idx() == 0 && !w->lanes[0].chunk && !(ek_lane_order() >> 32 & 1u);
}

static inline ek_entity_slot_t *ek_world_slot(const ek_world_t *w, ek_entity_t e) {
  if (e.index >= w->used_slots) return NULL;
  ek_entity_slot_t *slot = &w->slots[e.index];
  return slot->gen == e.gen && slot->chunk ? slot : NULL;
}

// ---------------------------------------------------------------------------
// Chunks and tables

static u8 *ek_world_chunk_take(ek_world_t *w) {
  u8 *chunk = w->free_chunk;
  if (chunk) {
    EK_MEM_COPY(&w->free_chunk, chunk, sizeof(u8 *));
    w->free_chunks--;
    return chunk;
  }
  if (w->chunk_count == w->max_chunks) EK_FATAL("world", "its {} chunks of components are full: ek_world_desc_t.max_bytes", sp_fmt_uint(w->max_chunks));
  w->chunk_count++;
  return ek_arena_push_no_zero(w->arena, EK_WORLD_CHUNK_BYTES, EK_WORLD_ALIGN);
}

static void ek_world_chunk_give(ek_world_t *w, u8 *chunk) {
  EK_MEM_COPY(chunk, &w->free_chunk, sizeof(u8 *));
  w->free_chunk = chunk;
  w->free_chunks++;
}

// Where every array goes with n rows in a chunk; the bytes used.
static u32 ek_table_layout(const ek_world_t *w, ek_table_t *t, u32 n) {
  u32 at = EK_WORLD_ALIGN + n * (u32)sizeof(ek_entity_t);
  for (u32 i = 0; i < t->column_count; i++) {
    at = (u32)ek_align_up(at + sizeof(u32), EK_WORLD_ALIGN);
    t->offsets[t->columns[i]] = (u16)at;
    at += n * w->components[t->columns[i]].size;
    if (at > EK_WORLD_CHUNK_BYTES) return at;
  }
  return at;
}

static void ek_query_match(ek_world_t *w, ek_query_slot_t *q, u32 table) {
  const ek_table_t *t = ek_world_table(w, table);
  for (u32 i = 0; i < EK_WORLD_MASK_WORDS; i++) {
    if ((t->mask.bits[i] & q->with.bits[i]) != q->with.bits[i] || (t->mask.bits[i] & q->without.bits[i])) return;
  }
  *(u16 *)ek_steps_push(&q->tables, w->arena, q->count, sizeof(u16)) = (u16)table;
  q->count++;
}

// UINT32_MAX: there are too many already, or such a row is bigger than a chunk (what a damaged file may ask for).
static u32 ek_world_table_try(ek_world_t *w, const ek_mask_t *mask) {
  u64 hash = ek_mask_hash(mask, 0);
  u32 at = (u32)hash & (EK_WORLD_TABLES * 2u - 1u);
  for (; w->table_map[at]; at = (at + 1u) & (EK_WORLD_TABLES * 2u - 1u)) {
    const ek_table_t *t = ek_world_table(w, w->table_map[at] - 1u);
    if (t->hash == hash && ek_mask_same(&t->mask, mask)) return w->table_map[at] - 1u;
  }

  if (w->table_count == EK_WORLD_TABLES) return UINT32_MAX;
  u32 table = w->table_count;
  ek_table_t *t = ek_steps_push(&w->tables, w->arena, table, sizeof(ek_table_t));
  // ek_world_cut may have given it back before: its list of chunks is worth keeping.
  *t = (ek_table_t){ .mask = *mask, .hash = hash, .chunks = t->chunks };
  u32 row = sizeof(ek_entity_t);
  for (u32 id = 1; id <= w->component_count; id++) {
    if (!ek_mask_has(mask, id) || !w->components[id].size) continue;
    t->columns[t->column_count++] = (u8)id;
    row += w->components[id].size;
  }
  u32 n = (EK_WORLD_CHUNK_BYTES - EK_WORLD_ALIGN) / row;
  while (n && ek_table_layout(w, t, n) > EK_WORLD_CHUNK_BYTES) n--;
  if (!n) return UINT32_MAX;
  t->per_chunk = n;
  t->row_bytes = row;

  w->table_map[at] = (u16)(table + 1u);
  w->table_count++;
  for (u32 i = 0; i < w->query_count; i++) ek_query_match(w, &w->queries[i], table);
  return table;
}

static u32 ek_world_table_for(ek_world_t *w, const ek_mask_t *mask) {
  u32 table = ek_world_table_try(w, mask);
  if (table != UINT32_MAX) return table;
  if (w->table_count == EK_WORLD_TABLES) {
    EK_FATAL("world", "more than {} different sets of components: use fields for what changes often, not tags", sp_fmt_uint(EK_WORLD_TABLES));
  }
  EK_FATAL("world", "an entity's components take more than a chunk ({} bytes) together: keep big data elsewhere and a handle here",
           sp_fmt_uint(EK_WORLD_CHUNK_BYTES));
}

// A new last row, not written.
static u8 *ek_table_push(ek_world_t *w, u32 table, u32 *row) {
  ek_table_t *t = ek_world_table(w, table);
  u32 in_last = t->filled - (t->chunk_count ? (t->chunk_count - 1u) * t->per_chunk : 0u);
  u8 *chunk;
  if (!t->chunk_count || in_last == t->per_chunk) {
    chunk = ek_world_chunk_take(w);
    *(u8 **)ek_steps_push(&t->chunks, w->arena, t->chunk_count, sizeof(u8 *)) = chunk;
    t->chunk_count++;
    in_last = 0;
    for (u32 i = 0; i < t->column_count; i++) *ek_column_version(chunk + t->offsets[t->columns[i]]) = 0;
  } else {
    chunk = ek_table_chunk(t, t->chunk_count - 1u);
  }
  t->filled++;
  *row = in_last;
  return chunk;
}

// Components are mostly 4 to 64 bytes: a call for each costs more than the copy.
static inline void ek_world_copy(u8 *dst, const u8 *src, u32 size) {
  switch (size) {
    case 4: EK_MEM_COPY(dst, src, 4); break;
    case 8: EK_MEM_COPY(dst, src, 8); break;
    case 12: EK_MEM_COPY(dst, src, 12); break;
    case 16: EK_MEM_COPY(dst, src, 16); break;
    case 24: EK_MEM_COPY(dst, src, 24); break;
    case 32: EK_MEM_COPY(dst, src, 32); break;
    case 64: EK_MEM_COPY(dst, src, 64); break;
    default: EK_MEM_COPY(dst, src, size); break;
  }
}

// The table's last row moves into the hole.
static void ek_table_remove(ek_world_t *w, u32 table, u8 *chunk, u32 row) {
  ek_table_t *t = ek_world_table(w, table);
  EK_ASSERT(t->filled == t->count && "rows only go in ek_world_apply");
  u32 last = t->filled - 1u - (t->chunk_count - 1u) * t->per_chunk;
  u8 *last_chunk = ek_table_chunk(t, t->chunk_count - 1u);
  if (last_chunk != chunk || last != row) {
    ek_entity_t moved = ek_chunk_entities(last_chunk)[last];
    ek_chunk_entities(chunk)[row] = moved;
    w->slots[moved.index].chunk = chunk;
    w->slots[moved.index].row = (u16)row;
    for (u32 i = 0; i < t->column_count; i++) {
      u32 id = t->columns[i], size = w->components[id].size;
      u8 *column = chunk + t->offsets[id];
      ek_world_copy(column + (u64)row * size, last_chunk + t->offsets[id] + (u64)last * size, size);
      ek_column_touch(w, column);
    }
  }
  t->filled--;
  t->count--;
  if (last == 0) {
    ek_world_chunk_give(w, last_chunk);
    t->chunk_count--;
  }
}

// ---------------------------------------------------------------------------
// Entities

static ek_entity_t ek_world_slot_take(ek_world_t *w) {
  u32 index = w->free_slot;
  if (index) {
    w->free_slot = (u32)w->slots[index].table << 16 | w->slots[index].row;
  } else {
    if (w->used_slots == w->max_entities) {
      EK_FATAL("world", "more than {} entities: ek_world_desc_t.max_entities", sp_fmt_uint(w->max_entities - 1u));
    }
    index = w->used_slots++;
    w->slots[index] = (ek_entity_slot_t){ .gen = 1 };
  }
  w->alive++;
  return (ek_entity_t){ index, w->slots[index].gen };
}

static void ek_world_slot_give(ek_world_t *w, u32 index) {
  ek_entity_slot_t *slot = &w->slots[index];
  slot->chunk = NULL;
  slot->gen = slot->gen + 1u >= EK_WORLD_PROMISED ? 1u : slot->gen + 1u;
  slot->table = (u16)(w->free_slot >> 16);
  slot->row = (u16)w->free_slot;
  w->free_slot = index;
  w->alive--;
}

static void ek_world_place(ek_world_t *w, ek_entity_t e, u32 table) {
  u32 row;
  u8 *chunk = ek_table_push(w, table, &row);
  ek_chunk_entities(chunk)[row] = e;
  w->slots[e.index].chunk = chunk;
  w->slots[e.index].table = (u16)table;
  w->slots[e.index].row = (u16)row;
}

static void ek_world_write(ek_world_t *w, const ek_table_t *t, u8 *chunk, u32 row, u32 id, const void *value) {
  u32 size = w->components[id].size;
  if (!size) return;
  u8 *column = chunk + t->offsets[id];
  if (value) ek_world_copy(column + (u64)row * size, value, size);
  else EK_MEM_ZERO(column + (u64)row * size, size);
  ek_column_touch(w, column);
}

// Its components become those of table; the ones it didn't have are left for the caller to write.
static void ek_world_move(ek_world_t *w, ek_entity_t e, u32 table) {
  ek_entity_slot_t *slot = &w->slots[e.index];
  if (slot->table == table) return;
  u32 from_table = slot->table, from_row = slot->row;
  u8 *from_chunk = slot->chunk;
  const ek_table_t *from = ek_world_table(w, from_table), *to = ek_world_table(w, table);
  ek_world_place(w, e, table);
  ek_world_table(w, table)->count++;
  for (u32 i = 0; i < to->column_count; i++) {
    u32 id = to->columns[i], size = w->components[id].size;
    if (!from->offsets[id]) continue;
    u8 *column = slot->chunk + to->offsets[id];
    ek_world_copy(column + (u64)slot->row * size, from_chunk + from->offsets[id] + (u64)from_row * size, size);
    ek_column_touch(w, column);
  }
  ek_table_remove(w, from_table, from_chunk, from_row);
}

static void ek_tree_unlink(ek_world_t *w, u32 child);

static void ek_world_kill_one(ek_world_t *w, u32 index) {
  if (w->tree && index < w->tree_used && w->tree[index].parent) ek_tree_unlink(w, index);
  const ek_entity_slot_t *slot = &w->slots[index];
  ek_table_remove(w, slot->table, slot->chunk, slot->row);
  ek_world_slot_give(w, index);
}

// Children first, without recursion: down to a leaf, take it, and look again from its parent.
static void ek_world_kill(ek_world_t *w, u32 index) {
  for (u32 at = index;;) {
    u32 child = w->tree && at < w->tree_used ? w->tree[at].first : 0;
    if (child) {
      at = child;
      continue;
    }
    u32 parent = at == index ? 0 : w->tree[at].parent;
    ek_world_kill_one(w, at);
    if (!parent) return;
    at = parent;
  }
}

// ---------------------------------------------------------------------------
// Changes, as they are asked for

static void *ek_world_command(ek_world_t *w, u8 kind, ek_entity_t e, u32 id, u32 size) {
  ek_world_lane_t *lane = &w->lanes[ek_lane_idx()];
  u32 need = (u32)ek_align_up(sizeof(ek_command_t) + size, 8u);
  if (!lane->last || lane->last->used + need > sizeof(lane->last->bytes)) {
    ek_command_block_t *block = lane->last ? lane->last->next : lane->first;
    if (!block) {
      if (!lane->arena) lane->arena = ek_arena_create(EK_WORLD_LANE_BYTES);
      if (!lane->arena) EK_FATAL("world", "no memory for a lane's changes");
      block = EK_PUSH(lane->arena, ek_command_block_t);
      if (lane->last) lane->last->next = block;
      else lane->first = block;
    }
    block->used = 0;
    lane->last = block;
  }
  ek_command_t *c = (ek_command_t *)(void *)(lane->last->bytes + lane->last->used);
  lane->last->used += need;
  // By chunk, not by item: items are bigger with fewer lanes, and which changes merge must not depend on that.
  u64 order = ek_lane_order();
  if (lane->chunk) order = (order & ~0xFFFFFFFFull) | (lane->chunk - 1u);
  *c = (ek_command_t){ .order = order, .entity = e, .size = size, .kind = kind, .id = (u8)id };
  return c + 1;
}

static void ek_world_check_value(const ek_world_t *w, u32 id, u32 size) {
  EK_ASSERT(id && id <= w->component_count && "not one of this world's components");
  EK_ASSERT(w->components[id].size == size && "another list of components than the world's, or a tag used as a component");
  (void)w, (void)id, (void)size;
}

void ek_world_add_pro(ek_world_t *w, ek_entity_t e, ek_component_value_t value) {
  ek_world_check_value(w, value.id, value.size);
  void *to = ek_world_command(w, EK_COMMAND_ADD, e, value.id, value.size);
  if (value.value) EK_MEM_COPY(to, value.value, value.size);
  else EK_MEM_ZERO(to, value.size);
}

void ek_world_remove_id(ek_world_t *w, ek_entity_t e, u32 id) {
  EK_ASSERT(id && id <= w->component_count);
  ek_world_command(w, EK_COMMAND_REMOVE, e, id, 0);
}

void ek_world_despawn(ek_world_t *w, ek_entity_t e) { ek_world_command(w, EK_COMMAND_DESPAWN, e, 0, 0); }

static u32 ek_world_table_of(ek_world_t *w, const ek_component_value_t *values, u32 count) {
  ek_mask_t mask = {0};
  for (u32 i = 0; i < count; i++) {
    ek_world_check_value(w, values[i].id, values[i].size);
    EK_ASSERT(!ek_mask_has(&mask, values[i].id) && "a component given twice");
    ek_mask_set(&mask, values[i].id);
  }
  return ek_world_table_for(w, &mask);
}

// Rows that queries see from the next apply on.
static void ek_world_unseen(ek_world_t *w, u32 table) {
  const ek_table_t *t = ek_world_table(w, table);
  if (t->filled == t->count) w->spawned[w->spawned_count++] = (u16)table;
}

ek_entity_t ek_world_spawn_pro(ek_world_t *w, const ek_component_value_t *values, u32 count) {
  if (!ek_world_narrow(w)) {
    u32 lane = ek_lane_idx();
    ek_entity_t e = { w->lanes[lane].spawned++, EK_WORLD_PROMISED | lane };
    ek_world_command(w, EK_COMMAND_SPAWN, e, 0, 0);
    for (u32 i = 0; i < count; i++) ek_world_add_pro(w, e, values[i]);
    return e;
  }
  u32 table = ek_world_table_of(w, values, count);
  ek_world_unseen(w, table);
  ek_entity_t e = ek_world_slot_take(w);
  ek_world_place(w, e, table);
  const ek_table_t *t = ek_world_table(w, table);
  const ek_entity_slot_t *slot = &w->slots[e.index];
  for (u32 i = 0; i < count; i++) ek_world_write(w, t, slot->chunk, slot->row, values[i].id, values[i].value);
  return e;
}

ek_rows_t ek_world_spawn_many_pro(ek_world_t *w, u32 n, const ek_component_value_t *values, u32 count) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_spawn_many is lane 0's");
  u32 table = ek_world_table_of(w, values, count);
  ek_table_t *t = ek_world_table(w, table);
  ek_rows_t r = { .world = w, .offsets = t->offsets, .query = UINT32_MAX, .table = table, .left = n,
                  .chunk_next = t->filled / t->per_chunk, .first = t->filled % t->per_chunk };
  if (n) ek_world_unseen(w, table);
  for (u32 done = 0; done < n;) {
    u32 row;
    u8 *chunk = ek_table_push(w, table, &row);
    u32 rows = EK_MIN(n - done, t->per_chunk - row);
    t->filled += rows - 1u;
    for (u32 i = 0; i < rows; i++) {
      ek_entity_t e = ek_world_slot_take(w);
      ek_chunk_entities(chunk)[row + i] = e;
      ek_entity_slot_t *slot = &w->slots[e.index];
      slot->chunk = chunk;
      slot->table = (u16)table;
      slot->row = (u16)(row + i);
    }
    for (u32 v = 0; v < count; v++) {
      u32 id = values[v].id, size = w->components[id].size;
      if (!size) continue;
      u8 *column = chunk + t->offsets[id], *to = column + (u64)row * size;
      if (!values[v].value) EK_MEM_ZERO(to, (u64)rows * size);
      else for (u32 i = 0; i < rows; i++) ek_world_copy(to + (u64)i * size, values[v].value, size);
      ek_column_touch(w, column);
    }
    done += rows;
  }
  return r;
}

// ---------------------------------------------------------------------------
// Changes, as they happen

typedef struct {
  ek_command_block_t *block, *last;
  u32 at;
} ek_command_cursor_t;

static ek_command_t *ek_command_peek(ek_command_cursor_t *c) {
  while (c->block && c->at == c->block->used) {
    if (c->block == c->last) return NULL;
    c->block = c->block->next;
    c->at = 0;
  }
  return c->block ? (ek_command_t *)(void *)(c->block->bytes + c->at) : NULL;
}

static void ek_command_skip(ek_command_cursor_t *c, const ek_command_t *command) {
  c->at += (u32)ek_align_up(sizeof(ek_command_t) + command->size, 8u);
}

typedef struct {
  ek_entity_t *made[EK_LANE_MAX]; // what became of each lane's promises
  u32 count[EK_LANE_MAX];
} ek_world_promises_t;

static ek_entity_t ek_world_resolve(const ek_world_promises_t *p, ek_entity_t e) {
  if (!(e.gen & EK_WORLD_PROMISED)) return e;
  u32 lane = e.gen & ~EK_WORLD_PROMISED;
  return lane < EK_LANE_MAX && e.index < p->count[lane] ? p->made[lane][e.index] : (ek_entity_t){0};
}

static void ek_tree_set_parent(ek_world_t *w, ek_entity_t child, ek_entity_t parent);

// Every change that follows for one entity, so that it moves once however many there are. Returns how many.
static u32 ek_world_apply_entity(ek_world_t *w, ek_world_promises_t *promises, ek_command_cursor_t *cursor) {
  const ek_command_t *command = ek_command_peek(cursor);
  ek_entity_t key = command->entity, e;
  u64 order = command->order;
  bool made = command->kind == EK_COMMAND_SPAWN;
  if (made) {
    e = ek_world_slot_take(w);
    promises->made[key.gen & ~EK_WORLD_PROMISED][key.index] = e;
    ek_command_skip(cursor, command);
  } else {
    e = ek_world_resolve(promises, key);
  }
  bool alive = made || ek_world_slot(w, e), despawn = false, has_parent = false;
  u32 count = made ? 1u : 0u;
  ek_entity_t parent = {0};
  ek_mask_t mask = {0};
  if (alive && !made) mask = ek_world_table(w, w->slots[e.index].table)->mask;

  ek_command_cursor_t end = *cursor;
  bool values = false;
  while (!despawn && (command = ek_command_peek(&end)) && command->order == order && ek_entity_same(command->entity, key) &&
         command->kind != EK_COMMAND_SPAWN) {
    if (command->kind == EK_COMMAND_ADD) ek_mask_set(&mask, command->id), values = true;
    else if (command->kind == EK_COMMAND_REMOVE) {
      ek_mask_clear(&mask, command->id);
      // Its children may have been placed by what is going.
      if (alive && e.index < w->tree_used && w->tree[e.index].first) w->tree_changed = true;
    }
    else if (command->kind == EK_COMMAND_DESPAWN) despawn = true;
    else {
      EK_MEM_COPY(&parent, command + 1, sizeof(parent));
      has_parent = true;
    }
    ek_command_skip(&end, command);
    count++;
  }

  if (made) {
    u32 table = ek_world_table_for(w, &mask);
    ek_world_place(w, e, table);
    ek_world_table(w, table)->count++;
  } else if (alive && !despawn && !ek_mask_same(&mask, &ek_world_table(w, w->slots[e.index].table)->mask)) {
    ek_world_move(w, e, ek_world_table_for(w, &mask));
  }
  if (alive && values && !despawn) {
    const ek_entity_slot_t *slot = &w->slots[e.index];
    const ek_table_t *t = ek_world_table(w, slot->table);
    for (ek_command_cursor_t c = *cursor; c.block != end.block || c.at != end.at;) {
      command = ek_command_peek(&c);
      if (command->kind == EK_COMMAND_ADD && ek_mask_has(&mask, command->id)) {
        ek_world_write(w, t, slot->chunk, slot->row, command->id, command + 1);
        const ek_component_slot_t *component = &w->components[command->id];
        u8 *value = slot->chunk + t->offsets[command->id] + (u64)slot->row * component->size;
        for (u32 i = 0; i < component->entity_count; i++) {
          ek_entity_t field;
          EK_MEM_COPY(&field, value + component->entities[i], sizeof(field));
          field = ek_world_resolve(promises, field);
          EK_MEM_COPY(value + component->entities[i], &field, sizeof(field));
        }
      }
      ek_command_skip(&c, command);
      if (c.block != end.block) ek_command_peek(&c); // on to the next block, as end did
    }
  }
  *cursor = end;
  if (alive && despawn) ek_world_kill(w, e.index);
  else if (alive && has_parent) ek_tree_set_parent(w, e, ek_world_resolve(promises, parent));
  return count;
}

// The list says which entities come next, and they are anywhere in memory: load their slots 16 changes ahead and their
// rows 8 ahead. Half the time of 100k adds to random entities (world_bench).
typedef struct {
  ek_command_cursor_t at;
  u32 next[8], n;
} ek_world_ahead_t;

static void ek_world_look_ahead(const ek_world_t *w, ek_world_ahead_t *a) {
  const ek_command_t *c = ek_command_peek(&a->at);
  u32 index = 0;
  if (c) {
    if (!(c->entity.gen & EK_WORLD_PROMISED) && c->entity.index < w->used_slots) index = c->entity.index;
    EK_PREFETCH(&w->slots[index]);
    ek_command_skip(&a->at, c);
  }
  u32 soon = a->next[a->n % 8u];
  a->next[a->n++ % 8u] = index;
  const ek_entity_slot_t *slot = &w->slots[soon];
  if (!soon || !slot->chunk) return;
  EK_PREFETCH(&ek_chunk_entities(slot->chunk)[slot->row]);
  const ek_table_t *t = ek_world_table(w, slot->table);
  for (u32 i = 0; i < t->column_count; i++) {
    EK_PREFETCH(slot->chunk + t->offsets[t->columns[i]] + (u64)slot->row * w->components[t->columns[i]].size);
  }
}

void ek_world_apply(ek_world_t *w) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_apply is lane 0's, outside assists");
  for (u32 i = 0; i < w->spawned_count; i++) {
    ek_table_t *t = ek_world_table(w, w->spawned[i]);
    // Marks taken since they were spawned were taken by who couldn't see them: to queries they change now.
    for (u32 c = t->count / t->per_chunk; c < t->chunk_count; c++) ek_chunk_touch(w, t, ek_table_chunk(t, c));
    t->count = t->filled;
  }
  w->spawned_count = 0;

  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_world_promises_t *promises = EK_PUSH(scratch.arena, ek_world_promises_t);
  ek_command_cursor_t cursors[EK_LANE_MAX];
  ek_world_ahead_t *ahead = EK_PUSH_ARRAY(scratch.arena, ek_world_ahead_t, EK_LANE_MAX);
  u32 busy[EK_LANE_MAX], count = 0;
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    ek_world_lane_t *lane = &w->lanes[i];
    if (!lane->last) continue;
    promises->made[i] = EK_PUSH_ARRAY(scratch.arena, ek_entity_t, lane->spawned);
    promises->count[i] = lane->spawned;
    cursors[i] = (ek_command_cursor_t){ .block = lane->first, .last = lane->last };
    ahead[i].at = cursors[i];
    for (u32 k = 0; k < 16u; k++) ek_world_look_ahead(w, &ahead[i]);
    busy[count++] = i;
  }
  // Each lane's list is in order already: take the lane that is furthest behind, and all it has of that item.
  while (count) {
    u32 best = 0;
    u64 order = UINT64_MAX;
    for (u32 i = 0; i < count;) {
      const ek_command_t *c = ek_command_peek(&cursors[busy[i]]);
      if (!c) {
        busy[i] = busy[--count];
        continue;
      }
      if (c->order < order) order = c->order, best = busy[i];
      i++;
    }
    if (!count) break;
    const ek_command_t *c;
    while ((c = ek_command_peek(&cursors[best])) && c->order == order) {
      for (u32 done = ek_world_apply_entity(w, promises, &cursors[best]); done; done--) ek_world_look_ahead(w, &ahead[best]);
    }
  }
  ek_temp_end(scratch);
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    w->lanes[i].last = NULL;
    w->lanes[i].spawned = 0;
  }
}

// ---------------------------------------------------------------------------
// Reading one entity

bool ek_world_alive(const ek_world_t *w, ek_entity_t e) { return ek_world_slot(w, e) != NULL; }

const void *ek_world_read_pro(const ek_world_t *w, ek_entity_t e, u32 id, u32 size) {
  ek_world_check_value(w, id, size);
  const ek_entity_slot_t *slot = ek_world_slot(w, e);
  if (!slot) return NULL;
  u32 offset = ek_world_table(w, slot->table)->offsets[id];
  return offset ? slot->chunk + offset + (u64)slot->row * size : NULL;
}

void *ek_world_get_pro(ek_world_t *w, ek_entity_t e, u32 id, u32 size) {
  ek_world_check_value(w, id, size);
  const ek_entity_slot_t *slot = ek_world_slot(w, e);
  if (!slot) return NULL;
  u32 offset = ek_world_table(w, slot->table)->offsets[id];
  if (!offset) return NULL;
  ek_column_touch(w, slot->chunk + offset);
  return slot->chunk + offset + (u64)slot->row * size;
}

bool ek_world_has_id(const ek_world_t *w, ek_entity_t e, u32 id) {
  const ek_entity_slot_t *slot = ek_world_slot(w, e);
  return slot && ek_mask_has(&ek_world_table(w, slot->table)->mask, id);
}

// ---------------------------------------------------------------------------
// The world

// Offsets of the ek_entity_t fields in a type, arrays and nested structs too. NULL out: only counts.
static u32 ek_world_entity_fields(const ek_type_t *type, u32 offset, u32 *out, u32 n, u32 depth) {
  if (sp_str_equal(sp_cstr_as_str(type->name), sp_str_lit("ek_entity_t"))) {
    if (out) out[n] = offset;
    return n + 1u;
  }
  EK_ASSERT(depth < 16u && "a component nested this deep");
  if (type->kind != EK_TYPE_STRUCT || depth >= 16u) return n;
  for (u32 f = 0; f < type->count; f++) {
    const ek_field_t *field = &type->fields[f];
    const ek_type_t *of = ek_field_type(field);
    if (of->kind != EK_TYPE_STRUCT) continue;
    for (u32 i = 0; i < field->count; i++) n = ek_world_entity_fields(of, offset + field->offset + i * of->size, out, n, depth + 1u);
  }
  return n;
}

ek_world_t *ek_world_create(const ek_world_desc_t *desc) {
  EK_ASSERT(desc->components.count && desc->components.count < EK_WORLD_COMPONENTS);
  _Static_assert(EK_WORLD_CHUNK_BYTES <= 65536u, "offsets in a chunk are 16 bits");
  u32 max_entities = (desc->max_entities ? desc->max_entities : 65536u) + 1u; // index 0 is nobody
  u64 bytes = desc->max_bytes ? desc->max_bytes : EK_GB(1);
  ek_arena_t *arena = ek_arena_create(bytes + (u64)max_entities * 48u + EK_MB(16));
  if (!arena) return NULL;
  ek_world_t *w = ek_arena_push(arena, sizeof(ek_world_t), 64u);
  w->arena = arena;
  w->version = 1;
  w->max_entities = max_entities;
  u64 max_chunks = bytes / EK_WORLD_CHUNK_BYTES;
  w->max_chunks = (u32)EK_MIN(max_chunks, (u64)UINT32_MAX);
  w->used_slots = 1;
  w->slots = EK_PUSH_ARRAY_NO_ZERO(arena, ek_entity_slot_t, max_entities);
  w->slots[0] = (ek_entity_slot_t){0};

  w->component_count = desc->components.count;
  for (u32 id = 1; id <= w->component_count; id++) {
    const ek_component_t *from = &desc->components.items[id - 1u];
    ek_component_slot_t *c = &w->components[id];
    // Copies: a hot reload unloads the code the descriptions are in.
    c->name = ek_arena_cstr(arena, sp_cstr_as_str(from->name));
    u64 hash = from->type_fn ? ek_type_hash(from->type_fn()) ^ from->type_fn()->size : 0;
    for (const c8 *s = c->name; *s; s++) hash = (hash ^ (u8)*s) * 0x100000001B3ull;
    w->components_hash = (w->components_hash ^ hash) * 0x9E3779B97F4A7C15ull;
    if (!from->type_fn) continue;
    c->type = ek_type_clone(arena, from->type_fn());
    c->size = c->type->size;
    EK_ASSERT(c->type->align <= EK_WORLD_ALIGN);
    c->entity_count = ek_world_entity_fields(c->type, 0, NULL, 0, 0);
    u32 *fields = EK_PUSH_ARRAY(arena, u32, c->entity_count);
    ek_world_entity_fields(c->type, 0, fields, 0, 0);
    c->entities = fields;
  }
  return w;
}

void ek_world_destroy(ek_world_t *w) {
  if (!w) return;
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    if (w->lanes[i].arena) ek_arena_destroy(w->lanes[i].arena);
  }
  ek_arena_destroy(w->arena);
}

ek_world_info_t ek_world_info(const ek_world_t *w) {
  u32 chunks = w->chunk_count - w->free_chunks;
  return (ek_world_info_t){ .entities = w->alive, .tables = w->table_count, .chunks = chunks, .queries = w->query_count,
                            .bytes = (u64)chunks * EK_WORLD_CHUNK_BYTES };
}
