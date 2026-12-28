// The world: random changes against a model that is a plain array, the same world on any number of lanes, families,
// transforms, marks. A fragment of tests/ek_tests.c (which defines CHECK); test_world is its entry.

typedef struct { u32 v; } wt_a_t;
EK_REFLECT(wt_a_t, EK_FIELD(u32, v));
typedef struct { u64 v[3]; } wt_b_t;
EK_REFLECT(wt_b_t, EK_FIELD(u64, v));
typedef struct { ek_vec3_t v; u8 pad[37]; } wt_c_t; // 52 bytes: no power of two
EK_REFLECT(wt_c_t, EK_FIELD(ek_vec3_t, v), EK_FIELD(u8, pad));
typedef struct { u32 n; ek_entity_t one, many[2]; } wt_link_t;
EK_REFLECT(wt_link_t, EK_FIELD(u32, n), EK_FIELD(ek_entity_t, one), EK_FIELD(ek_entity_t, many));

#define WT_COMPONENTS(C, TAG) \
  C(wt_a_t) C(wt_b_t) TAG(wt_tag) C(wt_c_t) C(wt_link_t) C(ek_place_t) C(ek_placed_t) C(ek_place2d_t) C(ek_placed2d_t)
EK_COMPONENTS(wt_components, WT_COMPONENTS);

// Everything that must hold between two applies.
static u32 wt_broken(const ek_world_t *w) {
  u32 bad = 0, rows = 0, chunks = 0, children = 0;
  for (u32 t = 0; t < w->table_count; t++) {
    const ek_table_t *table = ek_world_table(w, t);
    bad += table->count != table->filled || table->chunk_count != (table->count + table->per_chunk - 1u) / table->per_chunk;
    rows += table->count;
    chunks += table->chunk_count;
    for (u32 i = 0; i < table->count; i++) {
      u8 *chunk = ek_table_chunk(table, i / table->per_chunk);
      ek_entity_t e = ek_chunk_entities(chunk)[i % table->per_chunk];
      const ek_entity_slot_t *s = ek_world_slot(w, e);
      bad += !s || s->chunk != chunk || s->table != t || s->row != i % table->per_chunk;
    }
  }
  bad += rows != w->alive || chunks + w->free_chunks != w->chunk_count;
  for (u32 i = 1; w->tree && i < w->tree_used; i++) {
    const ek_tree_node_t *n = &w->tree[i];
    bad += (n->parent || n->first) && !w->slots[i].chunk;
    u32 prev = 0;
    for (u32 c = n->first; c; prev = c, c = w->tree[c].next, children++) bad += w->tree[c].parent != i || w->tree[c].prev != prev;
    bad += n->last != prev;
  }
  return bad + (children != w->child_count);
}

// What a world holds, whatever its chunks' addresses: entities row by row, their components' bytes, and families.
static u64 wt_mix(u64 h, const void *bytes, u64 n) {
  for (u64 i = 0; i < n; i++) h = (h ^ ((const u8 *)bytes)[i]) * 0x100000001B3ull;
  return h;
}

static u64 wt_hash(const ek_world_t *w) {
  u64 h = 0xCBF29CE484222325ull;
  for (u32 t = 0; t < w->table_count; t++) {
    const ek_table_t *table = ek_world_table(w, t);
    h = wt_mix(h, &table->mask, sizeof(table->mask));
    for (u32 left = table->count, c = 0; left; c++) {
      u32 n = EK_MIN(left, table->per_chunk);
      u8 *chunk = ek_table_chunk(table, c);
      h = wt_mix(h, ek_chunk_entities(chunk), (u64)n * sizeof(ek_entity_t));
      for (u32 i = 0; i < table->column_count; i++) {
        h = wt_mix(h, chunk + table->offsets[table->columns[i]], (u64)n * w->components[table->columns[i]].size);
      }
      left -= n;
    }
  }
  return w->tree ? wt_mix(h, w->tree, (u64)w->tree_used * sizeof(ek_tree_node_t)) : h;
}

// ---------------------------------------------------------------------------
// Against a model: an array of structs with a bool per component

#define WT_ENTITIES 3000u

typedef struct {
  ek_entity_t e;
  bool alive, a, b, tag;
  u32 av;
  u64 bv;
  u32 parent; // an index of the model; UINT32_MAX: none
} wt_model_t;

static void wt_model_kill(wt_model_t *m, u32 n, u32 i) {
  m[i].alive = false;
  for (bool more = true; more;) {
    more = false;
    for (u32 j = 0; j < n; j++) {
      if (m[j].alive && m[j].parent != UINT32_MAX && !m[m[j].parent].alive) m[j].alive = false, more = true;
    }
  }
}

static void wt_random(u32 *failures, u64 seed) {
  ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = wt_components(), .max_entities = WT_ENTITIES * 2u });
  ek_arena_t *arena = ek_arena_create(EK_MB(4));
  wt_model_t *m = EK_PUSH_ARRAY(arena, wt_model_t, WT_ENTITIES);
  ek_rng_t rng = ek_rng_seed(seed, 1);
  u32 n = 0, wrong = 0, broken = 0;
  for (u32 round = 0; round < 60; round++) {
    for (u32 op = 0; op < 200; op++) {
      u32 what = ek_rng_below(&rng, 10), i = n ? ek_rng_below(&rng, n) : 0;
      if (n < WT_ENTITIES && (what < 4 || !n)) {
        wt_model_t *x = &m[n];
        *x = (wt_model_t){ .alive = true, .a = ek_rng_chance(&rng, 0.6f), .b = ek_rng_chance(&rng, 0.4f), .tag = ek_rng_chance(&rng, 0.3f),
                           .av = ek_rng_u32(&rng), .bv = ek_rng_u64(&rng), .parent = UINT32_MAX };
        ek_component_value_t v[3];
        u32 count = 0;
        wt_a_t a = { x->av };
        wt_b_t b = { { 1, 2, x->bv } };
        if (x->a) v[count++] = (ek_component_value_t)EK_C_FROM(wt_a_t, &a);
        if (x->b) v[count++] = (ek_component_value_t)EK_C_FROM(wt_b_t, &b);
        if (x->tag) v[count++] = (ek_component_value_t)EK_TAG(wt_tag);
        x->e = ek_world_spawn_pro(w, v, count);
        const wt_a_t *now = ek_world_read(w, x->e, wt_a_t);
        wrong += !ek_world_alive(w, x->e) || (now != NULL) != x->a || (now && now->v != x->av);
        n++;
        continue;
      }
      wt_model_t *x = &m[i];
      if (what == 4) {
        if (x->alive) wt_model_kill(m, n, i);
        ek_world_despawn(w, x->e); // twice, sometimes
      } else if (what < 7) {
        u32 v = ek_rng_u32(&rng);
        ek_world_add(w, x->e, wt_a_t, v);
        if (ek_rng_chance(&rng, 0.3f)) {
          ek_world_remove(w, x->e, wt_a_t);
          x->a = false;
        } else x->a = true, x->av = v;
        if (ek_rng_chance(&rng, 0.3f)) {
          ek_world_add(w, x->e, wt_b_t, .v = { 1, 2, v });
          x->b = true, x->bv = v;
        }
      } else if (what == 7) {
        ek_world_remove(w, x->e, wt_b_t);
        ek_world_add_tag(w, x->e, wt_tag);
        x->b = false, x->tag = true;
      } else if (what == 8) {
        ek_world_remove(w, x->e, wt_tag);
        x->tag = false;
      } else if (x->alive) {
        u32 p = ek_rng_below(&rng, n + 1u), up = p;
        while (up < n && up != i) up = m[up].alive ? m[up].parent : UINT32_MAX;
        if (p < n && !m[p].alive) wt_model_kill(m, n, i);
        else if (up != i) x->parent = p < n ? p : UINT32_MAX;
        ek_world_set_parent(w, x->e, p < n ? m[p].e : (ek_entity_t){0});
      }
    }
    ek_world_apply(w);
    broken += wt_broken(w);
    u32 with_a = 0, with_b_no_tag = 0, alive = 0;
    for (u32 i = 0; i < n; i++) {
      const wt_model_t *x = &m[i];
      const wt_a_t *a = ek_world_read(w, x->e, wt_a_t);
      const wt_b_t *b = ek_world_read(w, x->e, wt_b_t);
      wrong += ek_world_alive(w, x->e) != x->alive;
      wrong += (a != NULL) != (x->alive && x->a) || (a && a->v != x->av);
      wrong += (b != NULL) != (x->alive && x->b) || (b && (b->v[2] != x->bv || b->v[0] != 1));
      wrong += ek_world_has(w, x->e, wt_tag) != (x->alive && x->tag);
      if (x->alive) wrong += !ek_entity_same(ek_world_parent(w, x->e), x->parent == UINT32_MAX ? (ek_entity_t){0} : m[x->parent].e);
      with_a += x->alive && x->a;
      with_b_no_tag += x->alive && x->b && !x->tag;
      alive += x->alive;
    }
    u32 seen = 0;
    u64 sum = 0;
    for (ek_rows_t r = ek_world_rows(w, (ek_query_t){ .with = { EK_ID(wt_b_t) }, .without = { EK_ID(wt_tag) } }); ek_rows_next(&r);) {
      const wt_b_t *b = ek_rows_read(&r, wt_b_t);
      wrong += ek_rows_has(&r, wt_tag) || !b || (ek_rows_read(&r, wt_a_t) != NULL) != ek_rows_has(&r, wt_a_t);
      for (u32 i = 0; i < r.count; i++) sum += b[i].v[2];
      seen += r.count;
    }
    for (u32 i = 0; i < n; i++) sum -= m[i].alive && m[i].b && !m[i].tag ? m[i].bv : 0;
    wrong += seen != with_b_no_tag || sum != 0;
    wrong += ek_world_count(w, (ek_query_t){ .with = { EK_ID(wt_a_t) } }) != with_a || ek_world_count(w, (ek_query_t){0}) != alive;
  }
  CHECK(wrong == 0);
  CHECK(broken == 0);
  ek_arena_destroy(arena);
  ek_world_destroy(w);
}

// ---------------------------------------------------------------------------
// The same on any number of lanes: rows that spawn, change, link and despawn from inside a wide run

static void wt_live(void *ctx, ek_rows_t *r) {
  ek_world_t *w = r->world;
  u32 round = *(const u32 *)ctx;
  wt_a_t *a = ek_rows_write(r, wt_a_t);
  for (u32 i = 0; i < r->count; i++) {
    ek_entity_t e = r->entities[i];
    u32 dice = (u32)(ek_hash_rand(round, a[i].v) % 100u);
    a[i].v += 7919u * (e.index + 1u);
    if (dice < 6) {
      ek_world_despawn(w, e);
    } else if (dice < 14) {
      ek_entity_t child = ek_world_spawn(w, EK_C(wt_a_t, a[i].v ^ round));
      ek_entity_t other = ek_world_spawn(w, EK_C(wt_a_t, a[i].v + round), EK_C(wt_link_t, i, child, { e, child }));
      ek_world_set_parent(w, child, e);
      ek_world_add(w, child, wt_link_t, 2, other, { other, e });
    } else if (dice < 20) {
      ek_world_add(w, e, wt_b_t, { a[i].v, round, 3 });
      ek_world_add_tag(w, e, wt_tag);
    } else if (dice < 26) {
      ek_world_remove(w, e, wt_b_t);
    } else if (dice < 28 && i) {
      ek_world_set_parent(w, e, r->entities[i - 1u]);
      ek_world_add(w, r->entities[0], wt_c_t, .pad = { (u8)i }); // the same entity from many rows
    }
  }
}

static u64 wt_wide(u32 *failures, u32 lanes) {
  ek_arena_t *arena = ek_arena_create(EK_MB(16));
  ek_lane_group_t *group = ek_lane_group_create(arena, lanes);
  if (ek_lane_group_start(group, phys2d_lane_worker_fn, NULL) != lanes) return 0;
  ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = wt_components() });
  u32 v = 0;
  for (ek_rows_t r = ek_world_spawn_many(w, 9000, EK_C(wt_a_t), EK_C(wt_c_t, { 1, 2, 3 }, { 9 })); ek_rows_next(&r);) {
    wt_a_t *a = ek_rows_write(&r, wt_a_t);
    for (u32 i = 0; i < r.count; i++) a[i].v = v++;
  }
  CHECK(v == 9000 && ek_world_count(w, (ek_query_t){0}) == 0);
  ek_world_apply(w);
  CHECK(ek_world_count(w, (ek_query_t){0}) == 9000);
  u32 dangling = 0, linked = 0;
  for (u32 round = 0; round < 30; round++) {
    ek_world_run(w, (ek_query_t){ .with = { EK_ID(wt_a_t) } }, wt_live, &round);
    ek_world_apply(w);
    if (round % 10u == 9u) CHECK(wt_broken(w) == 0);
  }
  // No promise is left in a component: each link is an entity that was made (perhaps gone since).
  for (ek_rows_t r = ek_world_rows(w, (ek_query_t){ .with = { EK_ID(wt_link_t) } }); ek_rows_next(&r);) {
    const wt_link_t *l = ek_rows_read(&r, wt_link_t);
    for (u32 i = 0; i < r.count; i++, linked++) {
      dangling += (l[i].one.gen | l[i].many[0].gen | l[i].many[1].gen) & EK_WORLD_PROMISED ? 1u : 0u;
      dangling += !l[i].one.index || !l[i].many[0].index || !l[i].many[1].index;
    }
  }
  CHECK(linked > 1000 && dangling == 0);
  u64 hash = wt_hash(w);
  ek_world_destroy(w);
  ek_lane_sync();
  ek_lane_group_join(group);
  ek_lane_group_destroy(group);
  ek_arena_destroy(arena);
  return hash;
}

// ---------------------------------------------------------------------------
// Transforms, against walking up from every entity

static void wt_transforms(u32 *failures) {
  ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = wt_components() });
  ek_rng_t rng = ek_rng_seed(5, 5);
  enum { N = 2000 };
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  ek_entity_t *es = EK_PUSH_ARRAY(arena, ek_entity_t, N);
  for (u32 i = 0; i < N; i++) {
    ek_place_t p = { .pos = { ek_rng_range_f32(&rng, -5, 5), ek_rng_range_f32(&rng, -5, 5), 1 } };
    if (i % 3u) p.turn = ek_quat_from_axis_angle((ek_vec3_t){ 0, 1, 0 }, ek_rng_f32(&rng) * 6.0f);
    if (i % 5u == 0) p.scale = (ek_vec3_t){ 1.1f, 0.9f, 1.0f };
    ek_place2d_t q = { .pos = { p.pos.x, p.pos.y }, .degrees = (f32)(i % 90u) };
    es[i] = i % 11u ? ek_world_spawn(w, EK_C_FROM(ek_place_t, &p), EK_C(ek_placed_t), EK_C_FROM(ek_place2d_t, &q), EK_C(ek_placed2d_t))
                    : ek_world_spawn(w, EK_C(wt_a_t, i)); // no place of its own: its children start over
    if (i % 4u) ek_world_set_parent(w, es[i], es[ek_rng_below(&rng, i)]);
  }
  u32 wrong = 0;
  for (u32 round = 0; round < 12; round++) {
    ek_world_apply(w);
    ek_world_place_all(w);
    ek_world_place_all_2d(w);
    for (u32 i = 0; i < N; i++) {
      const ek_placed_t *placed = ek_world_read(w, es[i], ek_placed_t);
      const ek_placed2d_t *placed2d = ek_world_read(w, es[i], ek_placed2d_t);
      if (!placed) continue;
      ek_mat4_t m = ek_place_matrix(ek_world_read(w, es[i], ek_place_t));
      ek_affine_t f = ek_place2d_affine(ek_world_read(w, es[i], ek_place2d_t));
      for (ek_entity_t up = ek_world_parent(w, es[i]); ek_world_has(w, up, ek_placed_t); up = ek_world_parent(w, up)) {
        m = ek_mat4_mul(ek_place_matrix(ek_world_read(w, up, ek_place_t)), m);
        ek_affine_t g = ek_place2d_affine(ek_world_read(w, up, ek_place2d_t));
        f = ek_affine_then(&f, &g);
      }
      for (u32 k = 0; k < 16; k++) wrong += ek_absf(m.m[k / 4][k % 4] - placed->m.m[k / 4][k % 4]) > 1e-2f;
      for (u32 k = 0; k < 6; k++) wrong += ek_absf(f.m[k] - placed2d->m.m[k]) > 1e-2f;
    }
    // Move some, give some other parents, take some places away.
    for (u32 k = 0; k < 25; k++) {
      ek_place_t *p = ek_world_get(w, es[ek_rng_below(&rng, N)], ek_place_t);
      if (p) p->pos.x += 1.0f;
      ek_place2d_t *q = ek_world_get(w, es[ek_rng_below(&rng, N)], ek_place2d_t);
      if (q) q->degrees += 10.0f;
    }
    ek_entity_t some = es[ek_rng_below(&rng, N)];
    if (round % 3u == 1) ek_world_set_parent(w, some, es[ek_rng_below(&rng, N)]);
    if (round % 3u == 2) ek_world_remove(w, some, ek_place_t), ek_world_remove(w, some, ek_placed_t), ek_world_remove(w, some, ek_place2d_t), ek_world_remove(w, some, ek_placed2d_t);
  }
  CHECK(wrong == 0);

  // Nothing moved: nothing is written.
  u32 mark = ek_world_mark(w), changed = 0;
  ek_world_apply(w);
  ek_world_place_all(w);
  mark = ek_world_mark(w);
  ek_world_place_all(w);
  for (ek_rows_t r = ek_world_rows(w, (ek_query_t){ .with = { EK_ID(ek_placed_t) } }); ek_rows_next(&r);) changed += ek_rows_changed(&r, ek_placed_t, mark);
  CHECK(changed == 0);
  ek_world_get(w, es[1], ek_place_t)->pos.x = 3;
  ek_world_place_all(w);
  for (ek_rows_t r = ek_world_rows(w, (ek_query_t){ .with = { EK_ID(ek_placed_t) } }); ek_rows_next(&r);) changed += ek_rows_changed(&r, ek_placed_t, mark);
  CHECK(changed > 0);

  // Spawned before a pass, seen by queries only after it: placed then.
  ek_entity_t late = ek_world_spawn(w, EK_C(ek_place_t, .pos = { 7, 0, 0 }), EK_C(ek_placed_t));
  ek_world_place_all(w);
  ek_world_apply(w);
  ek_world_place_all(w);
  CHECK(ek_world_read(w, late, ek_placed_t)->m.m[3][0] == 7.0f);
  ek_arena_destroy(arena);
  ek_world_destroy(w);
}

// ---------------------------------------------------------------------------
// Copies

// The same entities with the same components and families, wherever their rows are.
static u32 wt_different(ek_world_t *a, ek_world_t *b) {
  u32 bad = a->alive != b->alive || a->child_count != b->child_count;
  for (ek_rows_t r = ek_world_rows(a, (ek_query_t){0}); ek_rows_next(&r);) {
    for (u32 i = 0; i < r.count; i++) {
      ek_entity_t e = r.entities[i];
      const wt_a_t *v = ek_world_read(b, e, wt_a_t);
      const wt_link_t *l = ek_world_read(b, e, wt_link_t);
      bad += !ek_world_alive(b, e) || !ek_entity_same(ek_world_parent(a, e), ek_world_parent(b, e));
      bad += !ek_entity_same(ek_world_first_child(a, e), ek_world_first_child(b, e)) || !ek_entity_same(ek_world_next_child(a, e), ek_world_next_child(b, e));
      bad += ek_rows_has(&r, wt_tag) != ek_world_has(b, e, wt_tag) || ek_rows_has(&r, wt_c_t) != ek_world_has(b, e, wt_c_t);
      bad += ek_rows_has(&r, wt_a_t) != (v != NULL) || (v && v->v != ek_rows_read(&r, wt_a_t)[i].v);
      bad += ek_rows_has(&r, wt_link_t) != (l != NULL);
      if (!l || !ek_rows_has(&r, wt_link_t)) continue;
      const wt_link_t *was = &ek_rows_read(&r, wt_link_t)[i];
      bad += l->n != was->n || !ek_entity_same(l->one, ek_world_alive(a, was->one) ? was->one : (ek_entity_t){0});
    }
  }
  return bad;
}

static void wt_rounds(ek_world_t *w, u32 from, u32 to) {
  for (u32 round = from; round < to; round++) {
    ek_world_run(w, (ek_query_t){ .with = { EK_ID(wt_a_t) } }, wt_live, &round);
    ek_world_apply(w);
  }
}

static bool wt_same_bytes(sp_mem_slice_t a, sp_mem_slice_t b) { return a.len == b.len && EK_MEM_EQ(a.data, b.data, a.len); }

// Older components: one with a field less, one gone, one new here, another order.
typedef struct { u32 v; f32 more; } wt_newer_a_t;
EK_REFLECT(wt_newer_a_t, EK_FIELD(u32, v), EK_FIELD(f32, more));

static const ek_component_t wt_newer[] = { { "wt_tag", NULL }, { "new_t", ek_type_of_wt_b_t }, { "wt_a_t", ek_type_of_wt_newer_a_t } };

// For test_damaged_input: a small world's file, and loading what became of it. A load that works gives a whole world.
static sp_mem_slice_t wt_damaged_sample(ek_arena_t *arena) {
  ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = wt_components(), .max_entities = 64 });
  ek_entity_t es[12];
  for (u32 i = 0; i < 12; i++) {
    es[i] = i % 3u ? ek_world_spawn(w, EK_C(wt_a_t, i), EK_C(wt_link_t, i, es[i - 1u], { es[0] })) : ek_world_spawn(w, EK_C(wt_a_t, i), EK_TAG(wt_tag));
    if (i % 4u) ek_world_set_parent(w, es[i], es[i / 2u]);
  }
  ek_world_despawn(w, es[7]);
  ek_world_apply(w);
  sp_mem_slice_t file = ek_world_save(arena, w, 0);
  ek_world_destroy(w);
  return file;
}

static void wt_damaged(ek_arena_t *arena, sp_mem_slice_t file) {
  for (u32 newer = 0; newer < 2; newer++) {
    ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = newer ? (ek_components_t){ wt_newer, 3 } : wt_components(), .max_entities = 64, .max_bytes = EK_MB(1) });
    ek_world_spawn_pro(w, NULL, 0);
    ek_world_apply(w);
    ek_err_t err = ek_world_load(w, file, NULL);
    if (wt_broken(w) || (err != EK_OK && w->alive != 1)) __builtin_trap();
    ek_world_restore(w, ek_world_snapshot(arena, w));
    if (wt_broken(w)) __builtin_trap();
    ek_world_destroy(w);
  }
}

static void wt_copies(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_world_desc_t desc = { .components = wt_components(), .max_entities = 60000 };
  ek_world_t *w = ek_world_create(&desc), *other = ek_world_create(&desc);
  for (u32 i = 0; i < 3000; i++) ek_world_spawn(w, EK_C(wt_a_t, i));
  ek_entity_t placed = ek_world_spawn(w, EK_C(ek_place_t), EK_C(ek_placed_t)); // all raw: only that it has one is saved
  ek_world_apply(w);
  wt_rounds(w, 0, 8);
  CHECK(w->child_count > 100);

  // Back and forth: the same start gives the same end, here and in another world that held other things.
  sp_mem_slice_t start = ek_world_snapshot(arena, w);
  wt_rounds(w, 8, 14);
  sp_mem_slice_t end = ek_world_snapshot(arena, w);
  CHECK(!wt_same_bytes(start, end));
  wt_rounds(w, 90, 95); // another future: other tables, more entities
  ek_world_spawn(w, EK_C(wt_a_t, 1), EK_C(ek_place2d_t), EK_TAG(wt_tag)); // and changes that wait
  ek_world_despawn(w, (ek_entity_t){ 1, 1 });
  ek_world_restore(w, start);
  CHECK(wt_broken(w) == 0 && wt_same_bytes(ek_world_snapshot(arena, w), start));
  wt_rounds(w, 8, 14);
  CHECK(wt_broken(w) == 0 && wt_same_bytes(ek_world_snapshot(arena, w), end));
  ek_world_spawn(other, EK_C(wt_c_t), EK_TAG(wt_tag));
  ek_world_apply(other);
  ek_world_restore(other, start);
  wt_rounds(other, 8, 14);
  CHECK(wt_broken(other) == 0 && wt_same_bytes(ek_world_snapshot(arena, other), end));

  // A file.
  u32 version = 0;
  sp_mem_slice_t file = ek_world_save(arena, w, 3);
  CHECK(file.len > 0 && ek_world_load(other, file, &version) == EK_OK && version == 3);
  CHECK(wt_broken(other) == 0 && wt_different(w, other) == 0 && ek_world_has(other, placed, ek_placed_t));
  sp_mem_slice_t loaded = ek_world_snapshot(arena, other);
  u8 *damaged = ek_arena_push(arena, file.len, 8);
  EK_MEM_COPY(damaged, file.data, file.len);
  damaged[file.len / 2u] ^= 1u;
  CHECK(ek_world_load(other, (sp_mem_slice_t){ damaged, file.len }, NULL) == EK_ERR_INVALID_DATA);
  CHECK(wt_same_bytes(ek_world_snapshot(arena, other), loaded));
  ek_world_t *tiny = ek_world_create(&(ek_world_desc_t){ .components = wt_components(), .max_entities = 100 });
  CHECK(ek_world_load(tiny, file, NULL) == EK_ERR_INVALID_DATA && ek_world_count(tiny, (ek_query_t){0}) == 0);
  ek_world_destroy(tiny);
  ek_entity_t gone = w->slots[1].chunk ? ek_world_entity(w, 1) : (ek_entity_t){0};
  ek_world_clear(w);
  CHECK(wt_broken(w) == 0 && ek_world_count(w, (ek_query_t){0}) == 0 && !ek_world_alive(w, gone));
  file = ek_world_save(arena, w, 0);
  CHECK(ek_world_load(other, file, NULL) == EK_OK && other->alive == 0);

  // Another list of components: by name.
  ek_entity_t e = ek_world_spawn(w, EK_C(wt_a_t, 42), EK_C(wt_b_t), EK_TAG(wt_tag));
  ek_world_apply(w);
  file = ek_world_save(arena, w, 0);
  ek_world_t *later = ek_world_create(&(ek_world_desc_t){ .components = { wt_newer, 3 } });
  CHECK(ek_world_load(later, file, NULL) == EK_OK);
  const wt_newer_a_t *a = ek_world_read_pro(later, e, 3, sizeof(wt_newer_a_t));
  CHECK(a && a->v == 42 && a->more == 0 && ek_world_has_id(later, e, 1) && !ek_world_has_id(later, e, 2));
  ek_world_destroy(later);

  // Clones: a family, whose links follow.
  ek_world_clear(w);
  ek_entity_t root = ek_world_spawn(w, EK_C(wt_a_t, 1)), arm = ek_world_spawn(w, EK_C(wt_a_t, 2)), hand = ek_world_spawn(w, EK_C(wt_a_t, 3));
  ek_entity_t leg = ek_world_spawn(w, EK_C(wt_a_t, 4)), stranger = ek_world_spawn(w, EK_C(wt_a_t, 5));
  ek_world_add(w, root, wt_link_t, 7, hand, { stranger, root });
  ek_world_set_parent(w, arm, root);
  ek_world_set_parent(w, hand, arm);
  ek_world_set_parent(w, leg, root);
  ek_world_apply(w);
  ek_world_clear(other);
  for (u32 pass = 0; pass < 2; pass++) {
    ek_world_t *to = pass ? other : w;
    ek_entity_t copy = ek_world_clone(to, w, root);
    ek_world_get(to, copy, wt_a_t)->v = 10;
    ek_world_apply(to);
    ek_entity_t arm2 = ek_world_first_child(to, copy), leg2 = ek_world_next_child(to, arm2), hand2 = ek_world_first_child(to, arm2);
    const wt_link_t *l = ek_world_read(to, copy, wt_link_t);
    CHECK(ek_world_read(w, root, wt_a_t)->v == 1 && ek_world_read(to, copy, wt_a_t)->v == 10 && !ek_world_parent(to, copy).index);
    CHECK(ek_world_read(to, arm2, wt_a_t)->v == 2 && ek_world_read(to, leg2, wt_a_t)->v == 4 && ek_world_read(to, hand2, wt_a_t)->v == 3);
    CHECK(ek_entity_same(l->one, hand2) && ek_entity_same(l->many[1], copy) && ek_entity_same(l->many[0], pass ? (ek_entity_t){0} : stranger));
    ek_world_despawn(to, copy);
    ek_world_apply(to);
    CHECK(!ek_world_alive(to, hand2) && wt_broken(to) == 0 && ek_world_count(to, (ek_query_t){0}) == (pass ? 0u : 5u));
  }
  CHECK(!ek_world_clone(other, w, (ek_entity_t){ 77, 1 }).index);

  ek_world_destroy(other);
  ek_world_destroy(w);
  ek_arena_destroy(arena);
}

static void test_world(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  for (u32 seed = 1; seed <= 4; seed++) wt_random(failures, seed);
  wt_transforms(failures);
  wt_copies(failures);

  // Pointers hold until the next apply, whatever is asked for or spawned meanwhile.
  ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = wt_components() });
  ek_entity_t e = ek_world_spawn(w, EK_C(wt_a_t, 5));
  ek_world_apply(w);
  wt_a_t *a = ek_world_get(w, e, wt_a_t);
  ek_world_add(w, e, wt_b_t);
  for (u32 i = 0; i < 20000; i++) ek_world_spawn(w, EK_C(wt_a_t, i));
  CHECK(a == ek_world_read(w, e, wt_a_t) && a->v == 5 && !ek_world_has(w, e, wt_b_t));
  a->v = 6;
  ek_world_apply(w);
  CHECK(ek_world_read(w, e, wt_a_t)->v == 6 && ek_world_read(w, e, wt_b_t)->v[0] == 0);
  ek_world_despawn(w, e);
  ek_world_apply(w);
  ek_entity_t again = ek_world_spawn(w, EK_TAG(wt_tag));
  CHECK(!ek_world_alive(w, e) && again.index == e.index && again.gen != e.gen && !ek_world_alive(w, (ek_entity_t){0}));
  ek_world_destroy(w);
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);

  u64 on_one = wt_wide(failures, 1);
  CHECK(on_one != 0 && wt_wide(failures, 2) == on_one && wt_wide(failures, 8) == on_one);
}
