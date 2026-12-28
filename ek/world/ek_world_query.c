// Queries: which tables have what is asked for, remembered per question, and going over their rows.

static u32 ek_world_query(ek_world_t *w, const ek_query_t *q) {
  ek_mask_t with = {0}, without = {0};
  for (u32 i = 0; i < EK_ARRAY_COUNT(q->with) && q->with[i]; i++) ek_mask_set(&with, q->with[i]);
  for (u32 i = 0; i < EK_ARRAY_COUNT(q->without) && q->without[i]; i++) ek_mask_set(&without, q->without[i]);
  u32 start = (u32)ek_mask_hash(&without, ek_mask_hash(&with, 1)) & (EK_WORLD_QUERIES * 2u - 1u);
  for (u32 locked = 0;; locked++) {
    u32 at = start, slot;
    while ((slot = sp_atomic_u32_load(&w->query_map[at], SP_ATOMIC_ACQUIRE))) {
      const ek_query_slot_t *s = &w->queries[slot - 1u];
      if (ek_mask_same(&s->with, &with) && ek_mask_same(&s->without, &without)) break;
      at = (at + 1u) & (EK_WORLD_QUERIES * 2u - 1u);
    }
    if (slot) {
      if (locked) sp_spin_unlock(&w->query_lock);
      return slot - 1u;
    }
    if (!locked) { // a new one: look again with the lock, another lane may have made it
      sp_spin_lock(&w->query_lock);
      continue;
    }
    if (w->query_count == EK_WORLD_QUERIES) EK_FATAL("world", "more than {} different queries", sp_fmt_uint(EK_WORLD_QUERIES));
    u32 query = w->query_count;
    w->queries[query].with = with;
    w->queries[query].without = without;
    for (u32 i = 0; i < w->table_count; i++) ek_query_match(w, &w->queries[query], i);
    w->query_count++;
    sp_atomic_u32_store(&w->query_map[at], query + 1u, SP_ATOMIC_RELEASE);
    sp_spin_unlock(&w->query_lock);
    return query;
  }
}

static inline u32 ek_query_table(const ek_query_slot_t *q, u32 i) { return *(u16 *)ek_steps_at(&q->tables, i, sizeof(u16)); }

ek_rows_t ek_world_rows(ek_world_t *w, ek_query_t q) { return (ek_rows_t){ .world = w, .query = ek_world_query(w, &q) }; }

bool ek_rows_next(ek_rows_t *r) {
  const ek_world_t *w = r->world;
  if (r->count) r->first = 0; // but for ek_world_spawn_many's first chunk, rows start at a chunk's first
  while (!r->left) {
    r->count = 0;
    if (r->query == UINT32_MAX || r->table_next == w->queries[r->query].count) return false;
    r->table = ek_query_table(&w->queries[r->query], r->table_next++);
    const ek_table_t *t = ek_world_table(w, r->table);
    r->left = t->count;
    r->offsets = t->offsets;
    r->chunk_next = 0;
  }
  const ek_table_t *t = ek_world_table(w, r->table);
  r->chunk = ek_table_chunk(t, r->chunk_next++);
  r->count = EK_MIN(r->left, t->per_chunk - r->first);
  r->left -= r->count;
  r->entities = ek_chunk_entities(r->chunk) + r->first;
  return true;
}

u32 ek_world_count(ek_world_t *w, ek_query_t q) {
  const ek_query_slot_t *slot = &w->queries[ek_world_query(w, &q)];
  u32 n = 0;
  for (u32 i = 0; i < slot->count; i++) n += ek_world_table(w, ek_query_table(slot, i))->count;
  return n;
}

const void *ek_rows_read_pro(const ek_rows_t *r, u32 id, u32 size) {
  ek_world_check_value(r->world, id, size);
  u32 offset = r->offsets[id];
  return offset ? r->chunk + offset + (u64)r->first * size : NULL;
}

void *ek_rows_write_pro(ek_rows_t *r, u32 id, u32 size) {
  ek_world_check_value(r->world, id, size);
  u32 offset = r->offsets[id];
  if (!offset) return NULL;
  ek_column_touch(r->world, r->chunk + offset);
  return r->chunk + offset + (u64)r->first * size;
}

bool ek_rows_has_id(const ek_rows_t *r, u32 id) { return ek_mask_has(&ek_world_table(r->world, r->table)->mask, id); }

u32 ek_world_mark(ek_world_t *w) {
  EK_ASSERT(ek_world_narrow(w));
  return w->version++;
}

bool ek_rows_changed_id(const ek_rows_t *r, u32 id, u32 mark) {
  u32 offset = r->offsets[id];
  return offset && sp_atomic_u32_load(ek_column_version(r->chunk + offset), SP_ATOMIC_RELAXED) > mark;
}

// ---------------------------------------------------------------------------
// On every lane

typedef struct {
  ek_world_t *world;
  ek_rows_fn_t *fn;
  void *ctx;
  u32 query, grain, chunks;
  const u32 *starts; // the chunks before each of the query's tables
} ek_world_run_t;

static void ek_world_run_item(void *ctx, u64 item) {
  const ek_world_run_t *run = ctx;
  ek_world_t *w = run->world;
  u32 lane = ek_lane_idx();
  const ek_query_slot_t *q = &w->queries[run->query];
  u32 chunk = (u32)item * run->grain, end = EK_MIN(chunk + run->grain, run->chunks);
  u32 lo = 0, hi = q->count; // the last table that starts at or before chunk
  while (hi - lo > 1u) {
    u32 mid = lo + (hi - lo) / 2u;
    if (run->starts[mid] <= chunk) lo = mid;
    else hi = mid;
  }
  for (u32 i = lo; chunk < end; i++) {
    u32 table = ek_query_table(q, i);
    const ek_table_t *t = ek_world_table(w, table);
    u32 in_table = chunk - run->starts[i];
    ek_rows_t r = { .world = w, .offsets = t->offsets, .query = UINT32_MAX, .table = table, .chunk_next = in_table };
    for (; chunk < end && in_table * t->per_chunk < t->count; chunk++, in_table++) {
      w->lanes[lane].chunk = chunk + 1u;
      r.left = EK_MIN(t->count - in_table * t->per_chunk, t->per_chunk);
      ek_rows_next(&r);
      run->fn(run->ctx, &r);
    }
  }
  w->lanes[lane].chunk = 0;
}

void ek_world_run(ek_world_t *w, ek_query_t q, ek_rows_fn_t *fn, void *ctx) {
  u32 query = ek_world_query(w, &q);
  if (!ek_world_narrow(w)) { // an item already: its lane goes over all of them
    for (ek_rows_t r = { .world = w, .query = query }; ek_rows_next(&r);) fn(ctx, &r);
    return;
  }
  const ek_query_slot_t *slot = &w->queries[query];
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u32 *starts = EK_PUSH_ARRAY(scratch.arena, u32, slot->count), chunks = 0;
  for (u32 i = 0; i < slot->count; i++) {
    const ek_table_t *t = ek_world_table(w, ek_query_table(slot, i));
    starts[i] = chunks;
    chunks += (t->count + t->per_chunk - 1u) / t->per_chunk;
  }
  // Eight bites a lane: enough to even out chunks that cost more, few enough that taking one costs nothing.
  u32 grain = EK_MAX(chunks / (ek_lane_count() * 8u), 1u);
  ek_world_run_t run = { w, fn, ctx, query, grain, chunks, starts };
  if (chunks == 1u) ek_world_run_item(&run, 0); // not worth waking the others
  else ek_lane_assist(ek_world_run_item, &run, (chunks + grain - 1u) / grain);
  ek_temp_end(scratch);
}
