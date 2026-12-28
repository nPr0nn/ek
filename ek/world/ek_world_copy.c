// Copies of entities and of whole worlds: clones, snapshots (raw rows, for this run) and saves (through reflection).

// ---------------------------------------------------------------------------
// Giving back

static void ek_table_resize(ek_world_t *w, ek_table_t *t, u32 rows) {
  u32 chunks = (rows + t->per_chunk - 1u) / t->per_chunk;
  while (t->chunk_count > chunks) ek_world_chunk_give(w, ek_table_chunk(t, --t->chunk_count));
  while (t->chunk_count < chunks) *(u8 **)ek_steps_push(&t->chunks, w->arena, t->chunk_count++, sizeof(u8 *)) = ek_world_chunk_take(w);
  t->count = t->filled = rows;
}

// Only the first n tables stay. Tables are in the order their sets were first used, and rows come in that order.
static void ek_world_cut(ek_world_t *w, u32 n) {
  if (n == w->table_count) return;
  for (u32 i = n; i < w->table_count; i++) ek_table_resize(w, ek_world_table(w, i), 0);
  w->table_count = n;
  for (u32 i = 0; i < w->query_count; i++) {
    ek_query_slot_t *q = &w->queries[i];
    while (q->count && ek_query_table(q, q->count - 1u) >= n) q->count--;
  }
  EK_MEM_ZERO(w->table_map, sizeof(w->table_map));
  for (u32 i = 0; i < n; i++) {
    u32 at = (u32)ek_world_table(w, i)->hash & (EK_WORLD_TABLES * 2u - 1u);
    while (w->table_map[at]) at = (at + 1u) & (EK_WORLD_TABLES * 2u - 1u);
    w->table_map[at] = (u16)(i + 1u);
  }
}

static void ek_world_drop_changes(ek_world_t *w) {
  for (u32 i = 0; i < EK_LANE_MAX; i++) w->lanes[i].last = NULL, w->lanes[i].spawned = 0;
  w->spawned_count = 0;
}

static void ek_world_slot_free(ek_world_t *w, u32 index, u32 gen) {
  w->slots[index] = (ek_entity_slot_t){ .gen = gen, .table = (u16)(w->free_slot >> 16), .row = (u16)w->free_slot };
  w->free_slot = index;
}

void ek_world_clear(ek_world_t *w) {
  EK_ASSERT(ek_world_narrow(w));
  ek_world_drop_changes(w);
  ek_world_cut(w, 0);
  w->free_slot = w->alive = 0;
  for (u32 i = w->used_slots; i-- > 1u;) { // from the end: the first free one is the lowest
    u32 gen = w->slots[i].gen + (w->slots[i].chunk ? 1u : 0u);
    ek_world_slot_free(w, i, gen >= EK_WORLD_PROMISED ? 1u : gen);
  }
  w->tree_used = w->child_count = 0;
  w->tree_changed = true;
}

// ---------------------------------------------------------------------------
// Clones

// The next one down the family of root, parents before children; 0: that was the last.
static u32 ek_tree_walk(const ek_world_t *w, u32 root, u32 at) {
  if (at >= w->tree_used) return 0;
  if (w->tree[at].first) return w->tree[at].first;
  for (; at != root; at = w->tree[at].parent) {
    if (w->tree[at].next) return w->tree[at].next;
  }
  return 0;
}

typedef struct {
  u32 from; // its index in the world it comes from
  ek_entity_t made;
} ek_world_cloned_t;

static const ek_world_cloned_t *ek_world_cloned(const ek_world_cloned_t *map, u32 cap, u32 index) {
  u32 at = index * 0x9E3779B1u & (cap - 1u);
  while (map[at].from && map[at].from != index) at = (at + 1u) & (cap - 1u);
  return &map[at];
}

ek_entity_t ek_world_clone(ek_world_t *w, const ek_world_t *from, ek_entity_t e) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_clone is lane 0's");
  EK_ASSERT(w->components_hash == from->components_hash && "worlds with different components");
  if (!ek_world_slot(from, e)) return (ek_entity_t){0};
  u32 n = 0, cap = 2;
  for (u32 at = e.index; at; at = ek_tree_walk(from, e.index, at)) n++;
  while (cap < n * 2u) cap *= 2u;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_world_cloned_t *map = EK_PUSH_ARRAY(scratch.arena, ek_world_cloned_t, cap);
  for (u32 at = e.index; at; at = ek_tree_walk(from, e.index, at)) {
    const ek_entity_slot_t *slot = &from->slots[at];
    const ek_table_t *t = ek_world_table(from, slot->table);
    u32 table = from == w ? slot->table : ek_world_table_for(w, &t->mask);
    ek_world_unseen(w, table);
    ek_entity_t made = ek_world_slot_take(w);
    ek_world_place(w, made, table);
    const ek_entity_slot_t *to = &w->slots[made.index];
    for (u32 i = 0; i < t->column_count; i++) {
      u32 id = t->columns[i];
      ek_world_write(w, ek_world_table(w, table), to->chunk, to->row, id, slot->chunk + t->offsets[id] + (u64)slot->row * w->components[id].size);
    }
    *(ek_world_cloned_t *)ek_world_cloned(map, cap, at) = (ek_world_cloned_t){ at, made };
  }
  for (u32 at = e.index; at; at = ek_tree_walk(from, e.index, at)) {
    ek_entity_t made = ek_world_cloned(map, cap, at)->made;
    if (at != e.index) ek_world_set_parent(w, made, ek_world_cloned(map, cap, from->tree[at].parent)->made);
    const ek_entity_slot_t *slot = &w->slots[made.index];
    const ek_table_t *t = ek_world_table(w, slot->table);
    for (u32 i = 0; i < t->column_count; i++) {
      const ek_component_slot_t *c = &w->components[t->columns[i]];
      u8 *value = slot->chunk + t->offsets[t->columns[i]] + (u64)slot->row * c->size;
      for (u32 k = 0; k < c->entity_count; k++) {
        ek_entity_t field;
        EK_MEM_COPY(&field, value + c->entities[k], sizeof(field));
        const ek_world_cloned_t *copy = ek_world_cloned(map, cap, field.index);
        if (field.index && copy->from && ek_world_slot(from, field)) field = copy->made;
        else if (from != w) field = (ek_entity_t){0};
        EK_MEM_COPY(value + c->entities[k], &field, sizeof(field));
      }
    }
  }
  ek_entity_t made = ek_world_cloned(map, cap, e.index)->made;
  ek_temp_end(scratch);
  return made;
}

// ---------------------------------------------------------------------------
// Snapshots: the header, a slot's generation and next free one each, the tree, the tables, and their rows chunk by
// chunk (entities, then each column). No pointers: where rows are follows from their entities.

#define EK_WORLD_SNAPSHOT 0x31534B45u // "EKS1"

typedef struct {
  u32 magic, used_slots, free_slot, alive, table_count, tree_used, child_count, zero;
  u64 components_hash, size;
} ek_world_snapshot_t;

typedef struct { u32 gen, next; } ek_snapshot_slot_t;

typedef struct {
  ek_mask_t mask;
  u64 rows; // where they are in the block
  u32 count, zero;
} ek_snapshot_table_t;

typedef struct {
  u8 *bytes;
  const ek_snapshot_table_t *tables;
  bool restore;
} ek_world_copying_t;

static void ek_world_copy_rows(void *ctx, ek_rows_t *r) {
  const ek_world_copying_t *c = ctx;
  ek_world_t *w = r->world;
  const ek_table_t *t = ek_world_table(w, r->table);
  u32 in_table = r->chunk_next - 1u;
  u8 *at = c->bytes + c->tables[r->table].rows + (u64)in_table * t->per_chunk * t->row_bytes;
  ek_entity_t *entities = ek_chunk_entities(r->chunk);
  u64 size = (u64)r->count * sizeof(ek_entity_t);
  if (c->restore) EK_MEM_COPY(entities, at, size);
  else EK_MEM_COPY(at, entities, size);
  at += size;
  for (u32 i = 0; i < t->column_count; i++, at += size) {
    u8 *column = r->chunk + t->offsets[t->columns[i]];
    size = (u64)r->count * w->components[t->columns[i]].size;
    if (c->restore) EK_MEM_COPY(column, at, size);
    else EK_MEM_COPY(at, column, size);
  }
  if (!c->restore) return;
  for (u32 i = 0; i < t->column_count; i++) *ek_column_version(r->chunk + t->offsets[t->columns[i]]) = w->version;
  for (u32 i = 0; i < r->count; i++) { // each row's slot is its own: no two lanes write one
    ek_entity_slot_t *slot = &w->slots[entities[i].index];
    slot->chunk = r->chunk;
    slot->table = (u16)r->table;
    slot->row = (u16)i;
  }
}

sp_mem_slice_t ek_world_snapshot(ek_arena_t *arena, ek_world_t *w) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_snapshot is lane 0's");
  bool pending = w->spawned_count != 0;
  for (u32 i = 0; i < EK_LANE_MAX; i++) pending |= w->lanes[i].last != NULL;
  EK_ASSERT(!pending && "ek_world_apply first: changes that wait are not in a snapshot");
  (void)pending;
  ek_world_snapshot_t h = { .magic = EK_WORLD_SNAPSHOT, .used_slots = w->used_slots, .free_slot = w->free_slot, .alive = w->alive,
                            .table_count = w->table_count, .tree_used = w->child_count ? w->tree_used : 0, .child_count = w->child_count,
                            .components_hash = w->components_hash };
  u64 slots = sizeof(h), tree = slots + (u64)h.used_slots * sizeof(ek_snapshot_slot_t);
  u64 tables = ek_align_up(tree + (u64)h.tree_used * sizeof(ek_tree_node_t), 8u);
  h.size = tables + (u64)h.table_count * sizeof(ek_snapshot_table_t);
  for (u32 i = 0; i < w->table_count; i++) h.size += (u64)ek_world_table(w, i)->count * ek_world_table(w, i)->row_bytes;
  u8 *out = ek_arena_push_no_zero(arena, h.size, 8u);
  EK_MEM_COPY(out, &h, sizeof(h));
  ek_snapshot_slot_t *out_slots = (ek_snapshot_slot_t *)(void *)(out + slots);
  for (u32 i = 0; i < h.used_slots; i++) {
    const ek_entity_slot_t *s = &w->slots[i];
    out_slots[i] = (ek_snapshot_slot_t){ s->gen, s->chunk ? 0u : (u32)s->table << 16 | s->row };
  }
  u64 tree_bytes = (u64)h.tree_used * sizeof(ek_tree_node_t);
  if (tree_bytes) EK_MEM_COPY(out + tree, w->tree, tree_bytes);
  EK_MEM_ZERO(out + tree + tree_bytes, tables - tree - tree_bytes);
  ek_snapshot_table_t *out_tables = (ek_snapshot_table_t *)(void *)(out + tables);
  u64 rows = tables + (u64)h.table_count * sizeof(ek_snapshot_table_t);
  for (u32 i = 0; i < w->table_count; i++) {
    const ek_table_t *t = ek_world_table(w, i);
    out_tables[i] = (ek_snapshot_table_t){ .mask = t->mask, .rows = rows, .count = t->count };
    rows += (u64)t->count * t->row_bytes;
  }
  ek_world_copying_t copy = { out, out_tables, false };
  ek_world_run(w, (ek_query_t){0}, ek_world_copy_rows, &copy);
  return (sp_mem_slice_t){ out, h.size };
}

void ek_world_restore(ek_world_t *w, sp_mem_slice_t snapshot) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_restore is lane 0's");
  u8 *in = snapshot.data;
  const ek_world_snapshot_t *h = (const ek_world_snapshot_t *)(const void *)in;
  EK_ASSERT(snapshot.len >= sizeof(*h) && h->magic == EK_WORLD_SNAPSHOT && h->size == snapshot.len && "not a snapshot of a world");
  EK_ASSERT(h->components_hash == w->components_hash && "a snapshot of a world with other components");
  if (h->used_slots > w->max_entities) EK_FATAL("world", "a snapshot with more entities than ek_world_desc_t.max_entities here");
  ek_world_drop_changes(w);
  const ek_snapshot_slot_t *slots = (const ek_snapshot_slot_t *)(const void *)(in + sizeof(*h));
  const u8 *tree = (const u8 *)(slots + h->used_slots);
  const ek_snapshot_table_t *tables = (const ek_snapshot_table_t *)(const void *)(in + ek_align_up((u64)(tree - in) + (u64)h->tree_used * sizeof(ek_tree_node_t), 8u));

  // The tables they have in common stay; what this world made since goes, so that they come in the order they had.
  u32 same = 0, most = EK_MIN(w->table_count, h->table_count);
  while (same < most && ek_mask_same(&ek_world_table(w, same)->mask, &tables[same].mask)) same++;
  ek_world_cut(w, same);
  for (u32 i = same; i < h->table_count; i++) ek_world_table_for(w, &tables[i].mask);
  for (u32 i = 0; i < h->table_count; i++) { // first those that give chunks, so that no more are in use than before
    if (tables[i].count < ek_world_table(w, i)->count) ek_table_resize(w, ek_world_table(w, i), tables[i].count);
  }
  for (u32 i = 0; i < h->table_count; i++) ek_table_resize(w, ek_world_table(w, i), tables[i].count);

  w->used_slots = h->used_slots;
  w->free_slot = h->free_slot;
  w->alive = h->alive;
  for (u32 i = 0; i < h->used_slots; i++) {
    w->slots[i] = (ek_entity_slot_t){ .gen = slots[i].gen, .table = (u16)(slots[i].next >> 16), .row = (u16)slots[i].next };
  }
  ek_world_copying_t copy = { in, tables, true };
  ek_world_run(w, (ek_query_t){0}, ek_world_copy_rows, &copy);

  if (h->tree_used) {
    if (!w->tree) w->tree = EK_PUSH_ARRAY_NO_ZERO(w->arena, ek_tree_node_t, w->max_entities);
    EK_MEM_COPY(w->tree, tree, (u64)h->tree_used * sizeof(ek_tree_node_t));
  }
  w->tree_used = h->tree_used;
  w->child_count = h->child_count;
  w->tree_changed = true;
}

// ---------------------------------------------------------------------------
// Saves: one struct made up for the world, for ek_reflect_save. Its fields are arrays: every entity, and for each
// component the entities that have it (their places in the first array, going up) and their values.
//
//   entities: [{ index, gen, parent }], place_t@: [0, 1, 5], place_t: [{ .. }, { .. }, { .. }], frozen@: [1]

typedef struct {
  u32 index, gen, parent; // parent: its place in the list, from 1; before its children's
} ek_world_saved_t;
EK_REFLECT(ek_world_saved_t, EK_FIELD(u32, index), EK_FIELD(u32, gen), EK_FIELD(u32, parent));

typedef struct {
  ek_type_t type;
  ek_field_t fields[2u + 2u * EK_WORLD_COMPONENTS];
  u64 size;
  u32 entities, count;                                             // where they start, how many
  u32 next_gen;                                                    // where: a generation no entity has had
  u32 lists[EK_WORLD_COMPONENTS], values[EK_WORLD_COMPONENTS];     // where; values 0: none
  u32 counts[EK_WORLD_COMPONENTS];
} ek_world_layout_t;

static u32 ek_world_layout_add(ek_world_layout_t *l, const c8 *name, const ek_type_t *type, u32 count) {
  u64 at = ek_align_up(l->size, type->align);
  l->size = at + (u64)count * type->size;
  l->fields[l->type.count++] = (ek_field_t){ .name = name, .type = type, .offset = (u32)at, .count = count };
  l->type.align = EK_MAX(l->type.align, type->align);
  return (u32)at;
}

// With entities and counts set. False: more than such a save can hold.
static bool ek_world_layout_make(ek_arena_t *arena, const ek_world_t *w, ek_world_layout_t *l) {
  l->type = (ek_type_t){ .name = "ek_world_t", .kind = EK_TYPE_STRUCT, .align = 4u, .fields = l->fields };
  l->next_gen = ek_world_layout_add(l, "next_gen", EK_TYPE(u32), 1);
  if (l->count) l->entities = ek_world_layout_add(l, "entities", EK_TYPE(ek_world_saved_t), l->count);
  for (u32 id = 1; id <= w->component_count; id++) {
    const ek_component_slot_t *c = &w->components[id];
    if (!l->counts[id]) continue;
    u32 len = sp_cstr_len(c->name);
    c8 *list = EK_PUSH_ARRAY(arena, c8, len + 2u);
    EK_MEM_COPY(list, c->name, len);
    list[len] = '@';
    l->lists[id] = ek_world_layout_add(l, list, EK_TYPE(u32), l->counts[id]);
    if (c->size) l->values[id] = ek_world_layout_add(l, c->name, c->type, l->counts[id]);
    if (l->size > EK_GB(2)) return false;
  }
  l->size = ek_align_up(l->size, l->type.align);
  l->type.size = (u32)l->size;
  return true;
}

sp_mem_slice_t ek_world_save(ek_arena_t *arena, ek_world_t *w, u32 version) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_save is lane 0's");
  ek_temp_t scratch = ek_scratch_begin(arena);
  ek_world_layout_t *l = EK_PUSH(scratch.arena, ek_world_layout_t);
  for (u32 i = 0; i < w->table_count; i++) {
    const ek_table_t *t = ek_world_table(w, i);
    l->count += t->count;
    for (u32 id = 1; id <= w->component_count; id++) l->counts[id] += ek_mask_has(&t->mask, id) ? t->count : 0u;
  }
  sp_mem_slice_t out = {0};
  bool fits = ek_world_layout_make(scratch.arena, w, l) && l->size <= EK_REFLECT_MOST;
  // An arena of its own: this can be far bigger than scratch is meant for.
  ek_arena_t *own = fits ? ek_arena_create(l->size + (u64)(l->count + w->used_slots) * sizeof(u32) + EK_MB(1)) : NULL;
  if (!own) {
    EK_LOG(EK_LOG_ERROR, "world", "not saved: its components take {} bytes, a save holds {}", sp_fmt_uint(l->size), sp_fmt_uint(EK_REFLECT_MOST));
    ek_temp_end(scratch);
    return out;
  }
  u8 *value = ek_arena_push(own, l->size, EK_WORLD_ALIGN);

  // The order: those without parents table by table, then down the tree level by level, brothers as they came.
  u32 *order = EK_PUSH_ARRAY_NO_ZERO(own, u32, l->count), *place = EK_PUSH_ARRAY(own, u32, w->used_slots), n = 0;
  if (w->tree_changed) {
    ek_tree_sort(w);
    w->tree_changed = true; // the transforms haven't seen it
  }
  for (u32 i = 0; i < w->table_count; i++) {
    const ek_table_t *t = ek_world_table(w, i);
    for (u32 row = 0; row < t->count; row++) {
      u32 index = ek_chunk_entities(ek_table_chunk(t, row / t->per_chunk))[row % t->per_chunk].index;
      if (index >= w->tree_used || !w->tree[index].parent) order[n++] = index;
    }
  }
  if (w->tree_level_count) EK_MEM_COPY(order + n, w->tree_order, (u64)w->tree_levels[w->tree_level_count] * sizeof(u32));

  u32 next_gen = 1, at[EK_WORLD_COMPONENTS] = {0};
  for (u32 i = 1; i < w->used_slots; i++) next_gen = EK_MAX(next_gen, w->slots[i].gen + 1u);
  if (next_gen >= EK_WORLD_PROMISED) next_gen = 1;
  EK_MEM_COPY(value + l->next_gen, &next_gen, sizeof(u32));
  ek_world_saved_t *entities = (ek_world_saved_t *)(void *)(value + l->entities);
  for (u32 i = 0; i < l->count; i++) {
    u32 index = order[i];
    const ek_entity_slot_t *slot = &w->slots[index];
    const ek_table_t *t = ek_world_table(w, slot->table);
    place[index] = i + 1u;
    entities[i] = (ek_world_saved_t){ index, slot->gen, index < w->tree_used ? place[w->tree[index].parent] : 0u };
    for (u32 word = 0; word < EK_WORLD_MASK_WORDS; word++) {
      for (u64 bits = t->mask.bits[word]; bits; bits &= bits - 1u) {
        u32 id = word * 64u + (u32)EK_CTZ64(bits), size = w->components[id].size, k = at[id]++;
        ((u32 *)(void *)(value + l->lists[id]))[k] = i;
        if (size) ek_world_copy(value + l->values[id] + (u64)k * size, slot->chunk + t->offsets[id] + (u64)slot->row * size, size);
      }
    }
  }
  out = ek_reflect_save(arena, &l->type, value, version);
  ek_arena_destroy(own);
  ek_temp_end(scratch);
  return out;
}

// What the file says about each entity holds together, and the world has room for it. masks: each one's components.
static bool ek_world_load_check(ek_world_t *w, ek_arena_t *arena, const ek_world_layout_t *l, const u8 *value, ek_mask_t *masks) {
  const ek_world_saved_t *entities = (const ek_world_saved_t *)(const void *)(value + l->entities);
  u64 *used = EK_PUSH_ARRAY(arena, u64, w->max_entities / 64u + 1u);
  for (u32 i = 0; i < l->count; i++) {
    ek_world_saved_t e = entities[i];
    if (!e.index || e.index >= w->max_entities || !e.gen || e.gen >= EK_WORLD_PROMISED || e.parent > i) return false;
    if (used[e.index / 64u] >> (e.index % 64u) & 1u) return false;
    used[e.index / 64u] |= 1ull << (e.index % 64u);
  }
  for (u32 id = 1; id <= w->component_count; id++) {
    const u32 *list = (const u32 *)(const void *)(value + l->lists[id]);
    for (u32 k = 0; k < l->counts[id]; k++) {
      if (list[k] >= l->count || (k && list[k] <= list[k - 1u])) return false;
      ek_mask_set(&masks[list[k]], id);
    }
  }
  u32 *rows = EK_PUSH_ARRAY(arena, u32, EK_WORLD_TABLES);
  u64 chunks = 0;
  for (u32 i = 0; i < l->count; i++) {
    u32 table = ek_world_table_try(w, &masks[i]);
    if (table == UINT32_MAX) return false;
    if (rows[table]++ % ek_world_table(w, table)->per_chunk == 0) chunks++;
  }
  return chunks <= w->max_chunks;
}

static void ek_world_load_fill(ek_world_t *w, const ek_world_layout_t *l, u8 *value, const ek_mask_t *masks) {
  const ek_world_saved_t *entities = (const ek_world_saved_t *)(const void *)(value + l->entities);
  u32 next_gen;
  EK_MEM_COPY(&next_gen, value + l->next_gen, sizeof(u32));
  if (!next_gen || next_gen >= EK_WORLD_PROMISED) next_gen = 1;
  ek_world_clear(w);
  w->used_slots = 1;
  for (u32 i = 0; i < l->count; i++) w->used_slots = EK_MAX(w->used_slots, entities[i].index + 1u);
  EK_MEM_ZERO(w->slots, (u64)w->used_slots * sizeof(ek_entity_slot_t));
  for (u32 i = 0; i < l->count; i++) {
    ek_entity_t e = { entities[i].index, entities[i].gen };
    w->slots[e.index].gen = e.gen;
    u32 table = ek_world_table_for(w, &masks[i]);
    ek_world_place(w, e, table);
    ek_world_table(w, table)->count++;
  }
  w->alive = l->count;
  w->free_slot = 0;
  for (u32 i = w->used_slots; i-- > 1u;) {
    if (!w->slots[i].chunk) ek_world_slot_free(w, i, next_gen);
  }
  for (u32 id = 1; id <= w->component_count; id++) {
    const ek_component_slot_t *c = &w->components[id];
    const u32 *list = (const u32 *)(const void *)(value + l->lists[id]);
    for (u32 k = 0; c->size && k < l->counts[id]; k++) {
      u8 *from = value + l->values[id] + (u64)k * c->size;
      for (u32 f = 0; f < c->entity_count; f++) { // whoever was gone already is nobody now
        ek_entity_t field;
        EK_MEM_COPY(&field, from + c->entities[f], sizeof(field));
        if (!ek_world_slot(w, field)) EK_MEM_ZERO(from + c->entities[f], sizeof(field));
      }
      const ek_entity_slot_t *slot = &w->slots[entities[list[k]].index];
      ek_world_write(w, ek_world_table(w, slot->table), slot->chunk, slot->row, id, from);
    }
  }
  for (u32 i = 0; i < l->count; i++) {
    if (entities[i].parent) ek_tree_link(w, entities[i].index, entities[entities[i].parent - 1u].index);
  }
}

ek_err_t ek_world_load(ek_world_t *w, sp_mem_slice_t bytes, u32 *version) {
  EK_ASSERT(ek_world_narrow(w) && "ek_world_load is lane 0's");
  ek_temp_t scratch = ek_scratch_begin(NULL);
  const ek_type_t *saved = ek_reflect_saved_type(scratch.arena, bytes);
  ek_world_layout_t *l = EK_PUSH(scratch.arena, ek_world_layout_t);
  bool good = saved != NULL;
  const ek_field_t *f = good ? ek_type_field(saved, sp_str_lit("entities")) : NULL;
  if (f) l->count = f->count;
  good = good && l->count < w->max_entities;
  for (u32 id = 1; good && id <= w->component_count; id++) {
    sp_str_t name = sp_cstr_as_str(w->components[id].name);
    for (u32 i = 0; i < saved->count; i++) {
      sp_str_t has = sp_cstr_as_str(saved->fields[i].name);
      if (has.len != name.len + 1u || has.data[name.len] != '@' || !sp_str_starts_with(has, name)) continue;
      l->counts[id] = saved->fields[i].count;
      good = l->counts[id] <= l->count;
    }
  }
  good = good && ek_world_layout_make(scratch.arena, w, l);
  ek_arena_t *own = good ? ek_arena_create(l->size + (u64)l->count * sizeof(ek_mask_t) + w->max_entities / 8u + EK_MB(1)) : NULL;
  good = good && own;
  if (good) {
    u8 *value = ek_arena_push(own, l->size, EK_WORLD_ALIGN);
    ek_mask_t *masks = EK_PUSH_ARRAY(own, ek_mask_t, l->count);
    u32 its = 0;
    good = ek_reflect_load(&l->type, value, bytes, &its) == EK_OK && ek_world_load_check(w, own, l, value, masks);
    if (good) ek_world_load_fill(w, l, value, masks);
    if (good && version) *version = its;
  }
  if (own) ek_arena_destroy(own);
  ek_temp_end(scratch);
  return good ? EK_OK : EK_ERR_INVALID_DATA;
}
