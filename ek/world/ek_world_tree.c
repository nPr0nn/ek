// Parents and children, and transforms down the tree. The links are arrays beside the entity table, indexed like it:
// a parent in a table's identity would give every family a table of its own.

static const ek_tree_node_t *ek_tree_node(const ek_world_t *w, ek_entity_t e) {
  return ek_world_slot(w, e) && w->tree && e.index < w->tree_used ? &w->tree[e.index] : NULL;
}

static ek_entity_t ek_world_entity(const ek_world_t *w, u32 index) {
  return index ? (ek_entity_t){ index, w->slots[index].gen } : (ek_entity_t){0};
}

ek_entity_t ek_world_parent(const ek_world_t *w, ek_entity_t e) {
  const ek_tree_node_t *n = ek_tree_node(w, e);
  return ek_world_entity(w, n ? n->parent : 0);
}

ek_entity_t ek_world_first_child(const ek_world_t *w, ek_entity_t parent) {
  const ek_tree_node_t *n = ek_tree_node(w, parent);
  return ek_world_entity(w, n ? n->first : 0);
}

ek_entity_t ek_world_next_child(const ek_world_t *w, ek_entity_t child) {
  const ek_tree_node_t *n = ek_tree_node(w, child);
  return ek_world_entity(w, n ? n->next : 0);
}

void ek_world_set_parent(ek_world_t *w, ek_entity_t child, ek_entity_t parent) {
  void *to = ek_world_command(w, EK_COMMAND_PARENT, child, 0, sizeof(parent));
  EK_MEM_COPY(to, &parent, sizeof(parent));
}

static void ek_tree_unlink(ek_world_t *w, u32 child) {
  ek_tree_node_t *n = &w->tree[child], *p = &w->tree[n->parent];
  if (n->prev) w->tree[n->prev].next = n->next;
  else p->first = n->next;
  if (n->next) w->tree[n->next].prev = n->prev;
  else p->last = n->prev;
  n->parent = n->prev = n->next = 0;
  w->child_count--;
  w->tree_changed = true;
}

static void ek_tree_link(ek_world_t *w, u32 child, u32 parent) {
  if (!w->tree) w->tree = EK_PUSH_ARRAY_NO_ZERO(w->arena, ek_tree_node_t, w->max_entities);
  if (w->tree_used < w->used_slots) {
    EK_MEM_ZERO(w->tree + w->tree_used, (u64)(w->used_slots - w->tree_used) * sizeof(ek_tree_node_t));
    w->tree_used = w->used_slots;
  }
  ek_tree_node_t *n = &w->tree[child], *p = &w->tree[parent];
  if (n->parent) ek_tree_unlink(w, child);
  n->parent = parent;
  n->prev = p->last;
  if (p->last) w->tree[p->last].next = child;
  else p->first = child;
  p->last = child;
  w->child_count++;
  w->tree_changed = true;
}

static void ek_tree_set_parent(ek_world_t *w, ek_entity_t child, ek_entity_t parent) {
  if (!parent.index) {
    if (w->tree && child.index < w->tree_used && w->tree[child.index].parent) ek_tree_unlink(w, child.index);
    return;
  }
  if (!ek_world_slot(w, parent)) { // it would have gone with it
    ek_world_kill(w, child.index);
    return;
  }
  for (u32 up = parent.index; up; up = w->tree && up < w->tree_used ? w->tree[up].parent : 0) {
    if (up != child.index) continue;
    EK_LOG(EK_LOG_ERROR, "world", "an entity can't be its own parent, or its children's child: left as it was");
    return;
  }
  ek_tree_link(w, child.index, parent.index);
}

// Children with their parents first, level by level: a level's entities only need what the one before has done.
static void ek_tree_sort(ek_world_t *w) {
  if (!w->tree_order) {
    w->tree_order = EK_PUSH_ARRAY_NO_ZERO(w->arena, u32, w->max_entities);
    w->tree_levels = EK_PUSH_ARRAY_NO_ZERO(w->arena, u32, w->max_entities + 1u);
  }
  u32 n = 0;
  w->tree_level_count = 0;
  w->tree_levels[0] = 0;
  for (u32 i = 1; i < w->tree_used; i++) {
    if (w->tree[i].parent) continue;
    for (u32 c = w->tree[i].first; c; c = w->tree[c].next) w->tree_order[n++] = c;
  }
  for (u32 from = 0; from < n;) {
    u32 to = n;
    w->tree_levels[++w->tree_level_count] = to;
    for (; from < to; from++) {
      for (u32 c = w->tree[w->tree_order[from]].first; c; c = w->tree[c].next) w->tree_order[n++] = c;
    }
  }
  w->tree_changed = false;
}

// ---------------------------------------------------------------------------
// Transforms

#define EK_WORLD_PLACE_BLOCK 256u // children in one item

typedef struct {
  ek_world_t *world;
  u32 place, placed, mark;
  bool flat;
  const u32 *order;
  u32 count;
} ek_world_placing_t;

static ek_mat4_t ek_place_matrix(const ek_place_t *p) {
  ek_quat_t q = p->turn;
  ek_vec3_t s = p->scale;
  if (q.x == 0.0f && q.y == 0.0f && q.z == 0.0f && q.w == 0.0f) q.w = 1.0f;
  if (s.x == 0.0f && s.y == 0.0f && s.z == 0.0f) s = (ek_vec3_t){ 1.0f, 1.0f, 1.0f };
  ek_mat4_t m = ek_quat_to_mat4(q);
  for (u32 i = 0; i < 3u; i++) m.m[0][i] *= s.x, m.m[1][i] *= s.y, m.m[2][i] *= s.z;
  m.m[3][0] = p->pos.x, m.m[3][1] = p->pos.y, m.m[3][2] = p->pos.z;
  return m;
}

static ek_affine_t ek_place2d_affine(const ek_place2d_t *p) {
  bool one = p->scale.x == 0.0f && p->scale.y == 0.0f;
  return ek_affine_make(p->pos.x, p->pos.y, p->degrees, one ? 1.0f : p->scale.x, one ? 1.0f : p->scale.y);
}

static void ek_world_place_rows(void *ctx, ek_rows_t *r) {
  const ek_world_placing_t *p = ctx;
  ek_world_t *w = p->world;
  if (!ek_rows_changed_id(r, p->place, p->mark)) return;
  const void *places = r->chunk + r->offsets[p->place];
  u8 *placed = r->chunk + r->offsets[p->placed];
  ek_column_touch(w, placed);
  bool tree = w->child_count != 0;
  for (u32 i = 0; i < r->count; i++) {
    if (tree) {
      u32 index = r->entities[i].index;
      if (index < w->tree_used && w->tree[index].parent) continue; // with its level
      w->moved[index] = w->transform_pass;
    }
    if (p->flat) ((ek_placed2d_t *)(void *)placed)[i].m = ek_place2d_affine(&((const ek_place2d_t *)places)[i]);
    else ((ek_placed_t *)(void *)placed)[i].m = ek_place_matrix(&((const ek_place_t *)places)[i]);
  }
}

static void ek_world_place_children(void *ctx, u64 block) {
  const ek_world_placing_t *p = ctx;
  ek_world_t *w = p->world;
  u32 at = (u32)block * EK_WORLD_PLACE_BLOCK, end = EK_MIN(at + EK_WORLD_PLACE_BLOCK, p->count);
  for (; at < end; at++) {
    if (at + 8u < end) EK_PREFETCH(&w->slots[p->order[at + 8u]]);
    u32 index = p->order[at], parent = w->tree[index].parent;
    const ek_entity_slot_t *slot = &w->slots[index], *up = &w->slots[parent];
    const u16 *offsets = ek_world_table(w, slot->table)->offsets, *up_offsets = ek_world_table(w, up->table)->offsets;
    if (!offsets[p->place] || !offsets[p->placed]) continue;
    u8 *place = slot->chunk + offsets[p->place], *placed = slot->chunk + offsets[p->placed];
    bool under = up_offsets[p->place] && up_offsets[p->placed];
    bool moved = sp_atomic_u32_load(ek_column_version(place), SP_ATOMIC_RELAXED) > p->mark ||
                 (under && w->moved[parent] == w->transform_pass);
    if (!moved) continue;
    w->moved[index] = w->transform_pass;
    ek_column_touch(w, placed);
    const u8 *up_placed = up->chunk + up_offsets[p->placed];
    if (p->flat) {
      ek_affine_t m = ek_place2d_affine((const ek_place2d_t *)(const void *)place + slot->row);
      if (under) m = ek_affine_then(&m, &((const ek_placed2d_t *)(const void *)up_placed)[up->row].m);
      ((ek_placed2d_t *)(void *)placed)[slot->row].m = m;
    } else {
      ek_mat4_t m = ek_place_matrix((const ek_place_t *)(const void *)place + slot->row);
      if (under) m = ek_mat4_mul(((const ek_placed_t *)(const void *)up_placed)[up->row].m, m);
      ((ek_placed_t *)(void *)placed)[slot->row].m = m;
    }
  }
}

void ek_world_place_all_pro(ek_world_t *w, u32 place, u32 placed, bool flat) {
  ek_world_check_value(w, place, flat ? sizeof(ek_place2d_t) : sizeof(ek_place_t));
  ek_world_check_value(w, placed, flat ? sizeof(ek_placed2d_t) : sizeof(ek_placed_t));
  ek_world_placing_t p = { .world = w, .place = place, .placed = placed, .flat = flat };
  if (w->tree_changed) {
    ek_tree_sort(w);
    w->transform_marks[0] = w->transform_marks[1] = 0; // whoever has a new parent has not moved, but is elsewhere
  }
  p.mark = w->transform_marks[flat];
  w->transform_pass++;
  if (w->child_count) {
    if (!w->moved) w->moved = EK_PUSH_ARRAY_NO_ZERO(w->arena, u32, w->max_entities);
    if (w->moved_used < w->used_slots) {
      EK_MEM_ZERO(w->moved + w->moved_used, (u64)(w->used_slots - w->moved_used) * sizeof(u32));
      w->moved_used = w->used_slots;
    }
  }
  ek_world_run(w, (ek_query_t){ .with = { (u8)place, (u8)placed } }, ek_world_place_rows, &p);
  for (u32 i = 0; i < w->tree_level_count; i++) {
    p.order = w->tree_order + w->tree_levels[i];
    p.count = w->tree_levels[i + 1u] - w->tree_levels[i];
    u32 blocks = (p.count + EK_WORLD_PLACE_BLOCK - 1u) / EK_WORLD_PLACE_BLOCK;
    if (blocks == 1u) ek_world_place_children(&p, 0);
    else ek_lane_assist(ek_world_place_children, &p, blocks);
  }
  w->transform_marks[flat] = ek_world_mark(w);
}
