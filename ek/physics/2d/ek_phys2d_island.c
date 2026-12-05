// 2D Solver Sets (static/disabled/awake/sleeping) and Persistent Islands
// (used strictly for sleeping; merge smaller -> larger; union-find split once/step).
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// ---------------------------------------------------------------------------
// Body / Set Transfer & Helpers

void ek_phys2d_refresh_body_contact_indices(ek_phys2d_world_t *w, const ek_phys2d_body_t *b) {
  s32 encoded = ek_phys2d_encode_body_sim_idx(b);
  s32 key = b->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    s32 cid = key >> 1;
    s32 edge = key & 1;
    ek_phys2d_contact_t *c = &w->contacts[cid];
    ek_phys2d_contact_sim_t *sim = ek_phys2d_contact_get_sim(w, c);
    if (sim) {
      if (edge == 0) sim->encoded_body_sim_a = encoded;
      else           sim->encoded_body_sim_b = encoded;
    }
    key = c->edges[edge].next_key;
  }
}

void ek_phys2d_transfer_body(ek_phys2d_world_t *w, s32 target_set_idx, s32 src_set_idx, ek_phys2d_body_t *b) {
  if (target_set_idx == src_set_idx) return;
  ek_phys2d_solver_set_t *src = &w->solver_sets[src_set_idx];
  ek_phys2d_solver_set_t *dst = &w->solver_sets[target_set_idx];

  s32 src_local = b->local_index;
  ek_phys2d_body_sim_t sim = src->body_sims.data[src_local];

  // Swap-remove from source set
  u32 last = src->body_sims.count - 1u;
  if ((u32)src_local != last) {
    src->body_sims.data[src_local] = src->body_sims.data[last];
    ek_phys2d_body_t *moved = &w->bodies[src->body_sims.data[src_local].body_id];
    moved->local_index = src_local;
    if (src_set_idx == EK_PHYS2D_SET_AWAKE) {
      src->body_states.data[src_local] = src->body_states.data[last];
    }
    ek_phys2d_refresh_body_contact_indices(w, moved);
  }
  src->body_sims.count--;
  if (src_set_idx == EK_PHYS2D_SET_AWAKE) {
    src->body_states.count--;
  }

  // Append to destination set
  s32 dst_local = (s32)dst->body_sims.count;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->body_sims, sim);
  if (target_set_idx == EK_PHYS2D_SET_AWAKE) {
    ek_phys2d_body_state_t st = ek_phys2d_identity_body_state;
    st.flags = b->flags;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->body_states, st);
  }

  b->set_index = target_set_idx;
  b->local_index = dst_local;
  ek_phys2d_refresh_body_contact_indices(w, b);
}

bool ek_phys2d_should_bodies_collide(const ek_phys2d_world_t *w, const ek_phys2d_body_t *a, const ek_phys2d_body_t *b) {
  if (a->type != EK_PHYS_DYNAMIC && b->type != EK_PHYS_DYNAMIC) return false;
  // Walk shorter joint list to check collide_connected == false
  const ek_phys2d_body_t *scan = a->joint_count <= b->joint_count ? a : b;
  s32 other_id = scan == a ? b->id : a->id;
  s32 key = scan->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    s32 jid = key >> 1;
    s32 edge = key & 1;
    const ek_phys2d_joint_t *j = &w->joints[jid];
    if (j->edges[edge ^ 1].body_id == other_id && !j->collide_connected) {
      return false;
    }
    key = j->edges[edge].next_key;
  }
  return true;
}

// Box2D's b2UpdateBodyMassData.
void ek_phys2d_update_body_mass(ek_phys2d_world_t *w, ek_phys2d_body_t *b) {
  ek_phys2d_body_sim_t *sim = ek_phys2d_get_body_sim(w, b);
  b->flags &= ~(u32)EK_PHYS2D_BODY_DIRTY_MASS;
  b->mass = 0.0f;
  b->inertia = 0.0f;
  sim->inv_mass = 0.0f;
  sim->inv_inertia = 0.0f;
  sim->local_center = (ek_vec2_t){ 0.0f, 0.0f };
  sim->min_extent = EK_PHYS2D_HUGE(w->length_units_per_meter);
  sim->max_extent = 0.0f;

  if (b->type != EK_PHYS_DYNAMIC) {
    // Static and kinematic bodies have no mass; kinematic bodies need extents for sleeping.
    sim->center = sim->transform.p;
    sim->center0 = sim->center;
    if (b->type == EK_PHYS_KINEMATIC) {
      for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
        f32 lo = 0.0f, hi = 0.0f;
        ek_phys2d_shape_compute_extent(&w->shapes[sid], (ek_vec2_t){ 0.0f, 0.0f }, &lo, &hi);
        sim->min_extent = ek_phys_minf(sim->min_extent, lo);
        sim->max_extent = ek_phys_maxf(sim->max_extent, hi);
      }
    }
  } else {
    // Accumulate mass over all shapes (each has its own density).
    ek_vec2_t local_center = { 0.0f, 0.0f };
    for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
      const ek_phys2d_shape_t *s = &w->shapes[sid];
      if (s->density == 0.0f) continue;
      ek_phys2d_mass_data_t md = ek_phys2d_shape_compute_mass(s);
      b->mass += md.mass;
      local_center = ek_phys2d_mul_add(local_center, md.mass, md.center);
    }
    if (b->mass > 0.0f) {
      sim->inv_mass = 1.0f / b->mass;
      local_center = (ek_vec2_t){ sim->inv_mass * local_center.x, sim->inv_mass * local_center.y };
    }
    // Rotational inertia about the center of mass, each shape shifted there (it can only increase).
    for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
      const ek_phys2d_shape_t *s = &w->shapes[sid];
      if (s->density == 0.0f) continue;
      ek_phys2d_mass_data_t md = ek_phys2d_shape_compute_mass(s);
      if (md.mass == 0.0f) continue;
      ek_vec2_t offset = ek_vec2_sub(local_center, md.center);
      b->inertia += md.inertia + md.mass * ek_vec2_dot(offset, offset);
    }
    sim->inv_inertia = (b->inertia > 0.0f && !(b->flags & EK_PHYS2D_BODY_FIXED_ROTATION)) ? 1.0f / b->inertia : 0.0f;

    // Move the center of mass, and keep the velocity of the body origin.
    ek_vec2_t old_center = sim->center;
    sim->local_center = local_center;
    sim->center = ek_phys2d_xform_point(sim->transform, sim->local_center);
    sim->center0 = sim->center;
    ek_phys2d_body_state_t *st = ek_phys2d_get_body_state(w, b);
    if (st) st->linear_velocity = ek_vec2_add(st->linear_velocity, ek_phys2d_cross_sv(st->angular_velocity, ek_vec2_sub(sim->center, old_center)));

    // Extents relative to the center of mass.
    for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
      f32 lo = 0.0f, hi = 0.0f;
      ek_phys2d_shape_compute_extent(&w->shapes[sid], local_center, &lo, &hi);
      sim->min_extent = ek_phys_minf(sim->min_extent, lo);
      sim->max_extent = ek_phys_maxf(sim->max_extent, hi);
    }
  }

  // When the center of mass changes, every cached contact manifold is invalid for recycling.
  for (s32 key = b->head_contact_key; key != EK_PHYS2D_NULL_INDEX;) {
    ek_phys2d_contact_t *c = &w->contacts[key >> 1];
    ek_phys2d_contact_sim_t *csim = ek_phys2d_contact_get_sim(w, c);
    if (csim) csim->sim_flags &= ~(u32)EK_PHYS2D_SIM_REL_TRANSFORM_VALID;
    key = c->edges[key & 1].next_key;
  }

  // Update cached inverse masses on attached contacts and joints
  s32 ckey = b->head_contact_key;
  while (ckey != EK_PHYS2D_NULL_INDEX) {
    s32 cid = ckey >> 1;
    s32 edge = ckey & 1;
    ek_phys2d_contact_t *c = &w->contacts[cid];
    ek_phys2d_contact_sim_t *csim = ek_phys2d_contact_get_sim(w, c);
    if (csim) {
      if (edge == 0) { csim->inv_mass_a = sim->inv_mass; csim->inv_ia = sim->inv_inertia; }
      else           { csim->inv_mass_b = sim->inv_mass; csim->inv_ib = sim->inv_inertia; }
    }
    ckey = c->edges[edge].next_key;
  }
  s32 jkey = b->head_joint_key;
  while (jkey != EK_PHYS2D_NULL_INDEX) {
    s32 jid = jkey >> 1;
    s32 edge = jkey & 1;
    ek_phys2d_joint_t *j = &w->joints[jid];
    ek_phys2d_joint_sim_t *jsim = ek_phys2d_joint_get_sim(w, j);
    if (jsim) {
      if (edge == 0) { jsim->inv_mass_a = sim->inv_mass; jsim->inv_ia = sim->inv_inertia; }
      else           { jsim->inv_mass_b = sim->inv_mass; jsim->inv_ib = sim->inv_inertia; }
    }
    jkey = j->edges[edge].next_key;
  }
}

// ---------------------------------------------------------------------------
// Persistent Islands

s32 ek_phys2d_island_create(ek_phys2d_world_t *w, s32 set_index) {
  u32 h = ek_pool_alloc(&w->island_pool);
  if (h == 0u) return EK_PHYS2D_NULL_INDEX;
  s32 id = (s32)ek_handle_index(h);
  ek_phys2d_island_t *isl = &w->islands[id];
  EK_MEM_ZERO(isl, sizeof(*isl));
  isl->island_id = id;
  isl->set_index = set_index;
  ek_phys2d_solver_set_t *set = &w->solver_sets[set_index];
  isl->local_index = (s32)set->island_ids.count;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, set->island_ids, id);
  return id;
}

void ek_phys2d_island_destroy(ek_phys2d_world_t *w, s32 island_id) {
  ek_phys2d_island_t *isl = &w->islands[island_id];
  ek_phys2d_solver_set_t *set = &w->solver_sets[isl->set_index];
  s32 local = isl->local_index;
  u32 last = set->island_ids.count - 1u;
  if ((u32)local != last) {
    s32 moved_id = set->island_ids.data[last];
    set->island_ids.data[local] = moved_id;
    w->islands[moved_id].local_index = local;
  }
  set->island_ids.count--;

  EK_PHYS2D_BUCKET_FREE(&w->slab, isl->bodies);
  EK_PHYS2D_BUCKET_FREE(&w->slab, isl->contacts);
  EK_PHYS2D_BUCKET_FREE(&w->slab, isl->joints);
  isl->set_index = EK_PHYS2D_NULL_INDEX;
  isl->local_index = EK_PHYS2D_NULL_INDEX;
  isl->island_id = EK_PHYS2D_NULL_INDEX;

  u32 h = (w->island_pool.generations[island_id] << EK_HANDLE_INDEX_BITS) | (u32)island_id;
  ek_pool_free(&w->island_pool, h);
  if (w->split_island_id == island_id) w->split_island_id = EK_PHYS2D_NULL_INDEX;
}

static void ek_phys2d_island_add_body(ek_phys2d_world_t *w, ek_phys2d_island_t *isl, ek_phys2d_body_t *b) {
  b->island_id = isl->island_id;
  b->island_index = (s32)isl->bodies.count;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, isl->bodies, b->id);
}

// Box2D's b2CreateIslandForBody: every enabled dynamic or kinematic body is in an island.
void ek_phys2d_island_create_for_body(ek_phys2d_world_t *w, s32 set_index, ek_phys2d_body_t *b) {
  EK_ASSERT(b->island_id == EK_PHYS2D_NULL_INDEX);
  s32 iid = ek_phys2d_island_create(w, set_index);
  EK_ASSERT(iid != EK_PHYS2D_NULL_INDEX); // raise ek_phys2d_world_desc_t.max_islands
  ek_phys2d_island_add_body(w, &w->islands[iid], b);
}

// Box2D's b2RemoveBodyFromIsland: an island left empty is destroyed.
void ek_phys2d_island_remove_body(ek_phys2d_world_t *w, ek_phys2d_body_t *b) {
  if (b->island_id == EK_PHYS2D_NULL_INDEX) return;
  s32 iid = b->island_id;
  ek_phys2d_island_t *isl = &w->islands[iid];
  s32 moved = isl->bodies.data[isl->bodies.count - 1u];
  isl->bodies.data[b->island_index] = moved;
  w->bodies[moved].island_index = b->island_index;
  isl->bodies.count--;
  if (isl->bodies.count == 0u) ek_phys2d_island_destroy(w, iid);
  b->island_id = EK_PHYS2D_NULL_INDEX;
  b->island_index = EK_PHYS2D_NULL_INDEX;
}

// Box2D's b2TransferJoint: move a joint's sim between solver sets (the awake set keeps joints in the graph).
void ek_phys2d_transfer_joint(ek_phys2d_world_t *w, s32 target_set, ek_phys2d_joint_t *j) {
  s32 src_set = j->set_index;
  if (target_set == src_set) return;
  s32 local = j->local_index;
  s32 color = j->color_index;
  ek_phys2d_joint_sim_t sim = src_set == EK_PHYS2D_SET_AWAKE ? w->graph.colors[color].joint_sims.data[local]
                                                     : w->solver_sets[src_set].joint_sims.data[local];
  if (target_set == EK_PHYS2D_SET_AWAKE) {
    ek_phys2d_graph_add_joint(w, &sim, j);
    j->set_index = EK_PHYS2D_SET_AWAKE;
  } else {
    ek_phys2d_solver_set_t *dst = &w->solver_sets[target_set];
    j->set_index = target_set;
    j->local_index = (s32)dst->joint_sims.count;
    j->color_index = EK_PHYS2D_NULL_INDEX;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->joint_sims, sim);
  }
  if (src_set == EK_PHYS2D_SET_AWAKE) {
    ek_phys2d_graph_remove_joint(w, j->edges[0].body_id, j->edges[1].body_id, color, local);
  } else {
    ek_phys2d_solver_set_t *src = &w->solver_sets[src_set];
    u32 last = src->joint_sims.count - 1u;
    if ((u32)local != last) {
      src->joint_sims.data[local] = src->joint_sims.data[last];
      w->joints[src->joint_sims.data[local].joint_id].local_index = local;
    }
    src->joint_sims.count = last;
  }
}

static s32 ek_phys2d_island_merge(ek_phys2d_world_t *w, s32 id_a, s32 id_b) {
  if (id_a == id_b) return id_a;
  ek_phys2d_island_t *ia = &w->islands[id_a];
  ek_phys2d_island_t *ib = &w->islands[id_b];
  // Always absorb smaller island into larger
  if (ia->bodies.count < ib->bodies.count) {
    ek_phys2d_island_t *tmp = ia; ia = ib; ib = tmp;
    s32 tid = id_a; id_a = id_b; id_b = tid;
  }

  for (u32 i = 0u; i < ib->bodies.count; i++) {
    ek_phys2d_island_add_body(w, ia, &w->bodies[ib->bodies.data[i]]);
  }
  for (u32 i = 0u; i < ib->contacts.count; i++) {
    ek_phys2d_contact_link_t lk = ib->contacts.data[i];
    ek_phys2d_contact_t *c = &w->contacts[lk.contact_id];
    c->island_id = id_a;
    c->island_index = (s32)ia->contacts.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, ia->contacts, lk);
  }
  for (u32 i = 0u; i < ib->joints.count; i++) {
    ek_phys2d_joint_link_t lk = ib->joints.data[i];
    ek_phys2d_joint_t *j = &w->joints[lk.joint_id];
    j->island_id = id_a;
    j->island_index = (s32)ia->joints.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, ia->joints, lk);
  }
  ia->constraint_remove_count += ib->constraint_remove_count;
  ib->bodies.count = 0u;
  ib->contacts.count = 0u;
  ib->joints.count = 0u;
  ek_phys2d_island_destroy(w, id_b);
  return id_a;
}

void ek_phys2d_island_link_contact(ek_phys2d_world_t *w, ek_phys2d_contact_t *c) {
  if (c->island_id != EK_PHYS2D_NULL_INDEX) return;
  ek_phys2d_body_t *ba = &w->bodies[c->edges[0].body_id];
  ek_phys2d_body_t *bb = &w->bodies[c->edges[1].body_id];

  // Box2D: wake a sleeping body when the other one is awake.
  if (ba->set_index == EK_PHYS2D_SET_AWAKE && bb->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) ek_phys2d_wake_solver_set(w, bb->set_index);
  if (bb->set_index == EK_PHYS2D_SET_AWAKE && ba->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) ek_phys2d_wake_solver_set(w, ba->set_index);

  s32 ia = ba->island_id;
  s32 ib = bb->island_id;
  s32 target = EK_PHYS2D_NULL_INDEX;
  if (ia != EK_PHYS2D_NULL_INDEX && ib != EK_PHYS2D_NULL_INDEX) {
    target = ek_phys2d_island_merge(w, ia, ib);
  } else if (ia != EK_PHYS2D_NULL_INDEX) {
    target = ia;
  } else if (ib != EK_PHYS2D_NULL_INDEX) {
    target = ib;
  }
  if (target == EK_PHYS2D_NULL_INDEX) return;

  ek_phys2d_island_t *isl = &w->islands[target];
  c->island_id = target;
  c->island_index = (s32)isl->contacts.count;
  ek_phys2d_contact_link_t lk = { c->contact_id, ba->id, bb->id };
  EK_PHYS2D_BUCKET_PUSH(&w->slab, isl->contacts, lk);
}

void ek_phys2d_island_unlink_contact(ek_phys2d_world_t *w, ek_phys2d_contact_t *c) {
  if (c->island_id == EK_PHYS2D_NULL_INDEX) return;
  ek_phys2d_island_t *isl = &w->islands[c->island_id];
  s32 local = c->island_index;
  u32 last = isl->contacts.count - 1u;
  if ((u32)local != last) {
    ek_phys2d_contact_link_t moved = isl->contacts.data[last];
    isl->contacts.data[local] = moved;
    w->contacts[moved.contact_id].island_index = local;
  }
  isl->contacts.count--;
  isl->constraint_remove_count++;
  c->island_id = EK_PHYS2D_NULL_INDEX;
  c->island_index = EK_PHYS2D_NULL_INDEX;
}

void ek_phys2d_island_link_joint(ek_phys2d_world_t *w, ek_phys2d_joint_t *j) {
  if (j->island_id != EK_PHYS2D_NULL_INDEX) return;
  ek_phys2d_body_t *ba = &w->bodies[j->edges[0].body_id];
  ek_phys2d_body_t *bb = &w->bodies[j->edges[1].body_id];

  // Box2D: wake the sleeping side only when the other body is awake.
  if (ba->set_index == EK_PHYS2D_SET_AWAKE && bb->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) {
    ek_phys2d_wake_solver_set(w, bb->set_index);
  } else if (bb->set_index == EK_PHYS2D_SET_AWAKE && ba->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) {
    ek_phys2d_wake_solver_set(w, ba->set_index);
  }

  s32 ia = ba->island_id;
  s32 ib = bb->island_id;
  s32 target = EK_PHYS2D_NULL_INDEX;
  if (ia != EK_PHYS2D_NULL_INDEX && ib != EK_PHYS2D_NULL_INDEX) {
    target = ek_phys2d_island_merge(w, ia, ib);
  } else if (ia != EK_PHYS2D_NULL_INDEX) {
    target = ia;
  } else if (ib != EK_PHYS2D_NULL_INDEX) {
    target = ib;
  }
  if (target == EK_PHYS2D_NULL_INDEX) return;

  ek_phys2d_island_t *isl = &w->islands[target];
  j->island_id = target;
  j->island_index = (s32)isl->joints.count;
  ek_phys2d_joint_link_t lk = { j->joint_id, ba->id, bb->id };
  EK_PHYS2D_BUCKET_PUSH(&w->slab, isl->joints, lk);
}

void ek_phys2d_island_unlink_joint(ek_phys2d_world_t *w, ek_phys2d_joint_t *j) {
  if (j->island_id == EK_PHYS2D_NULL_INDEX) return;
  ek_phys2d_island_t *isl = &w->islands[j->island_id];
  s32 local = j->island_index;
  u32 last = isl->joints.count - 1u;
  if ((u32)local != last) {
    ek_phys2d_joint_link_t moved = isl->joints.data[last];
    isl->joints.data[local] = moved;
    w->joints[moved.joint_id].island_index = local;
  }
  isl->joints.count--;
  isl->constraint_remove_count++;
  j->island_id = EK_PHYS2D_NULL_INDEX;
  j->island_index = EK_PHYS2D_NULL_INDEX;
}

// Union-Find island splitting (path halving + union by rank over compact link arrays)
static inline u32 ek_phys2d_uf_find(u32 *parent, u32 x) {
  while (parent[x] != x) {
    parent[x] = parent[parent[x]];
    x = parent[x];
  }
  return x;
}

static inline bool ek_phys2d_uf_union(u32 *parent, u32 *rank, u32 a, u32 b) {
  u32 ra = ek_phys2d_uf_find(parent, a);
  u32 rb = ek_phys2d_uf_find(parent, b);
  if (ra == rb) return false;
  if (rank[ra] < rank[rb]) { u32 t = ra; ra = rb; rb = t; }
  parent[rb] = ra;
  if (rank[ra] == rank[rb]) rank[ra]++;
  return true;
}

// Box2D's b2SplitIsland (union-find): every component becomes a new island, then the base island is destroyed.
void ek_phys2d_island_split(ek_phys2d_world_t *w, s32 base_id, ek_arena_t *scratch) {
  if (base_id == EK_PHYS2D_NULL_INDEX) return;
  ek_phys2d_island_t *base = &w->islands[base_id];
  if (base->set_index != EK_PHYS2D_SET_AWAKE || base->constraint_remove_count == 0u) return;

  u32 n = base->bodies.count;
  ek_temp_t tmp = ek_temp_begin(scratch);
  u32 *parent = EK_PUSH_ARRAY_NO_ZERO(scratch, u32, n);
  u32 *rank = EK_PUSH_ARRAY(scratch, u32, n);
  for (u32 i = 0u; i < n; i++) parent[i] = i;

  for (u32 i = 0u; i < base->contacts.count; i++) {
    ek_phys2d_contact_link_t lk = base->contacts.data[i];
    const ek_phys2d_body_t *ba = &w->bodies[lk.body_id_a];
    const ek_phys2d_body_t *bb = &w->bodies[lk.body_id_b];
    if (ba->island_index != EK_PHYS2D_NULL_INDEX && bb->island_index != EK_PHYS2D_NULL_INDEX) {
      ek_phys2d_uf_union(parent, rank, (u32)ba->island_index, (u32)bb->island_index);
    }
  }
  for (u32 i = 0u; i < base->joints.count; i++) {
    ek_phys2d_joint_link_t lk = base->joints.data[i];
    const ek_phys2d_body_t *ba = &w->bodies[lk.body_id_a];
    const ek_phys2d_body_t *bb = &w->bodies[lk.body_id_b];
    if (ba->island_index != EK_PHYS2D_NULL_INDEX && bb->island_index != EK_PHYS2D_NULL_INDEX) {
      ek_phys2d_uf_union(parent, rank, (u32)ba->island_index, (u32)bb->island_index);
    }
  }

  u32 components = 0u;
  for (u32 i = 0u; i < n; i++) {
    parent[i] = ek_phys2d_uf_find(parent, i);
    if (parent[i] == i) components++;
  }
  if (components <= 1u) {
    base->constraint_remove_count = 0u;
    ek_temp_end(tmp);
    return;
  }

  // Components in the order their first body appears; each gets a new island.
  s32 *root_island = EK_PUSH_ARRAY_NO_ZERO(scratch, s32, n);
  for (u32 i = 0u; i < n; i++) root_island[i] = EK_PHYS2D_NULL_INDEX;
  for (u32 i = 0u; i < n; i++) {
    if (root_island[parent[i]] == EK_PHYS2D_NULL_INDEX) {
      root_island[parent[i]] = ek_phys2d_island_create(w, EK_PHYS2D_SET_AWAKE);
      EK_ASSERT(root_island[parent[i]] != EK_PHYS2D_NULL_INDEX); // raise ek_phys2d_world_desc_t.max_islands
    }
  }

  base = &w->islands[base_id];
  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_island_add_body(w, &w->islands[root_island[parent[i]]], &w->bodies[base->bodies.data[i]]);
  }
  for (u32 i = 0u; i < base->contacts.count; i++) {
    ek_phys2d_contact_link_t lk = base->contacts.data[i];
    s32 tid = w->bodies[lk.body_id_a].island_id;
    if (tid == EK_PHYS2D_NULL_INDEX) tid = w->bodies[lk.body_id_b].island_id;
    ek_phys2d_island_t *dst = &w->islands[tid];
    w->contacts[lk.contact_id].island_id = tid;
    w->contacts[lk.contact_id].island_index = (s32)dst->contacts.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->contacts, lk);
  }
  for (u32 i = 0u; i < base->joints.count; i++) {
    ek_phys2d_joint_link_t lk = base->joints.data[i];
    s32 tid = w->bodies[lk.body_id_a].island_id;
    if (tid == EK_PHYS2D_NULL_INDEX) tid = w->bodies[lk.body_id_b].island_id;
    ek_phys2d_island_t *dst = &w->islands[tid];
    w->joints[lk.joint_id].island_id = tid;
    w->joints[lk.joint_id].island_index = (s32)dst->joints.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->joints, lk);
  }
  ek_phys2d_island_destroy(w, base_id);
  ek_temp_end(tmp);
}

// ---------------------------------------------------------------------------
// Sleep & Wake Solver Sets

static s32 ek_phys2d_alloc_solver_set(ek_phys2d_world_t *w) {
  u32 h = ek_pool_alloc(&w->set_pool);
  if (h == 0u) return EK_PHYS2D_NULL_INDEX;
  s32 idx = (s32)ek_handle_index(h);
  ek_phys2d_solver_set_t *s = &w->solver_sets[idx];
  EK_MEM_ZERO(s, sizeof(*s));
  s->set_index = idx;
  return idx;
}

void ek_phys2d_free_solver_set(ek_phys2d_world_t *w, s32 idx) {
  EK_ASSERT(idx >= EK_PHYS2D_SET_FIRST_SLEEPING);
  ek_phys2d_solver_set_t *s = &w->solver_sets[idx];
  EK_PHYS2D_BUCKET_FREE(&w->slab, s->body_sims);
  EK_PHYS2D_BUCKET_FREE(&w->slab, s->body_states);
  EK_PHYS2D_BUCKET_FREE(&w->slab, s->joint_sims);
  EK_PHYS2D_BUCKET_FREE(&w->slab, s->contact_sims);
  EK_PHYS2D_BUCKET_FREE(&w->slab, s->island_ids);
  s->set_index = EK_PHYS2D_NULL_INDEX;
  u32 h = (w->set_pool.generations[idx] << EK_HANDLE_INDEX_BITS) | (u32)idx;
  ek_pool_free(&w->set_pool, h);
}

// Box2D's b2MergeSolverSets: the smaller sleeping set moves into the larger one, which keeps sleeping.
void ek_phys2d_merge_solver_sets(ek_phys2d_world_t *w, s32 set1, s32 set2) {
  EK_ASSERT(set1 >= EK_PHYS2D_SET_FIRST_SLEEPING && set2 >= EK_PHYS2D_SET_FIRST_SLEEPING);
  if (w->solver_sets[set1].body_sims.count < w->solver_sets[set2].body_sims.count) { s32 t = set1; set1 = set2; set2 = t; }
  ek_phys2d_solver_set_t *dst = &w->solver_sets[set1];
  ek_phys2d_solver_set_t *src = &w->solver_sets[set2];
  for (u32 i = 0u; i < src->body_sims.count; i++) {
    ek_phys2d_body_t *b = &w->bodies[src->body_sims.data[i].body_id];
    b->set_index = set1;
    b->local_index = (s32)dst->body_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->body_sims, src->body_sims.data[i]);
  }
  for (u32 i = 0u; i < src->contact_sims.count; i++) {
    ek_phys2d_contact_t *c = &w->contacts[src->contact_sims.data[i].contact_id];
    c->set_index = set1;
    c->local_index = (s32)dst->contact_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->contact_sims, src->contact_sims.data[i]);
  }
  for (u32 i = 0u; i < src->joint_sims.count; i++) {
    ek_phys2d_joint_t *j = &w->joints[src->joint_sims.data[i].joint_id];
    j->set_index = set1;
    j->local_index = (s32)dst->joint_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->joint_sims, src->joint_sims.data[i]);
  }
  for (u32 i = 0u; i < src->island_ids.count; i++) {
    ek_phys2d_island_t *isl = &w->islands[src->island_ids.data[i]];
    isl->set_index = set1;
    isl->local_index = (s32)dst->island_ids.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, dst->island_ids, src->island_ids.data[i]);
  }
  ek_phys2d_free_solver_set(w, set2);
}

void ek_phys2d_wake_solver_set(ek_phys2d_world_t *w, s32 set_index) {
  if (set_index < EK_PHYS2D_SET_FIRST_SLEEPING) return;
  ek_phys2d_solver_set_t *set = &w->solver_sets[set_index];
  ek_phys2d_solver_set_t *awake = &w->solver_sets[EK_PHYS2D_SET_AWAKE];

  // Move bodies to awake set
  for (u32 i = 0u; i < set->body_sims.count; i++) {
    ek_phys2d_body_sim_t sim = set->body_sims.data[i];
    ek_phys2d_body_t *b = &w->bodies[sim.body_id];
    b->set_index = EK_PHYS2D_SET_AWAKE;
    b->local_index = (s32)awake->body_sims.count;
    b->sleep_time = 0.0f;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, awake->body_sims, sim);
    ek_phys2d_body_state_t st = ek_phys2d_identity_body_state;
    st.flags = b->flags;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, awake->body_states, st);
  }

  // Move islands to awake set
  for (u32 i = 0u; i < set->island_ids.count; i++) {
    s32 iid = set->island_ids.data[i];
    ek_phys2d_island_t *isl = &w->islands[iid];
    isl->set_index = EK_PHYS2D_SET_AWAKE;
    isl->local_index = (s32)awake->island_ids.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, awake->island_ids, iid);
  }

  // Move sleeping contacts into constraint graph (touching) or awake non-touching
  for (u32 i = 0u; i < set->contact_sims.count; i++) {
    ek_phys2d_contact_sim_t csim = set->contact_sims.data[i];
    ek_phys2d_contact_t *c = &w->contacts[csim.contact_id];
    ek_phys2d_body_t *ba = &w->bodies[c->edges[0].body_id];
    ek_phys2d_body_t *bb = &w->bodies[c->edges[1].body_id];
    csim.encoded_body_sim_a = ek_phys2d_encode_body_sim_idx(ba);
    csim.encoded_body_sim_b = ek_phys2d_encode_body_sim_idx(bb);
    c->set_index = EK_PHYS2D_SET_AWAKE;
    if (c->flags & EK_PHYS2D_CONTACT_TOUCHING) {
      ek_phys2d_graph_add_contact(w, &csim, c);
    } else {
      c->color_index = EK_PHYS2D_NULL_INDEX;
      c->local_index = (s32)awake->contact_sims.count;
      EK_PHYS2D_BUCKET_PUSH(&w->slab, awake->contact_sims, csim);
    }
  }

  // Move sleeping joints into constraint graph
  for (u32 i = 0u; i < set->joint_sims.count; i++) {
    ek_phys2d_joint_sim_t jsim = set->joint_sims.data[i];
    ek_phys2d_joint_t *j = &w->joints[jsim.joint_id];
    j->set_index = EK_PHYS2D_SET_AWAKE;
    ek_phys2d_graph_add_joint(w, &jsim, j);
  }

  // Refresh body contact sim indices for non-touching contacts living in disabled set
  for (u32 i = 0u; i < set->body_sims.count; i++) {
    ek_phys2d_body_t *b = &w->bodies[set->body_sims.data[i].body_id];
    s32 key = b->head_contact_key;
    while (key != EK_PHYS2D_NULL_INDEX) {
      s32 cid = key >> 1;
      s32 edge = key & 1;
      ek_phys2d_contact_t *c = &w->contacts[cid];
      if (c->set_index == EK_PHYS2D_SET_DISABLED) {
        // Move back to awake non-touching set
        ek_phys2d_solver_set_t *dis = &w->solver_sets[EK_PHYS2D_SET_DISABLED];
        s32 local = c->local_index;
        ek_phys2d_contact_sim_t csim = dis->contact_sims.data[local];
        u32 last = dis->contact_sims.count - 1u;
        if ((u32)local != last) {
          dis->contact_sims.data[local] = dis->contact_sims.data[last];
          w->contacts[dis->contact_sims.data[local].contact_id].local_index = local;
        }
        dis->contact_sims.count--;
        csim.encoded_body_sim_a = ek_phys2d_encode_body_sim_idx(&w->bodies[c->edges[0].body_id]);
        csim.encoded_body_sim_b = ek_phys2d_encode_body_sim_idx(&w->bodies[c->edges[1].body_id]);
        c->set_index = EK_PHYS2D_SET_AWAKE;
        c->color_index = EK_PHYS2D_NULL_INDEX;
        c->local_index = (s32)awake->contact_sims.count;
        EK_PHYS2D_BUCKET_PUSH(&w->slab, awake->contact_sims, csim);
      }
      key = c->edges[edge].next_key;
    }
  }

  ek_phys2d_free_solver_set(w, set_index);
}

bool ek_phys2d_wake_body(ek_phys2d_world_t *w, ek_phys2d_body_t *b) {
  if (b->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) {
    ek_phys2d_wake_solver_set(w, b->set_index);
    return true;
  }
  return false;
}

void ek_phys2d_try_sleep_island(ek_phys2d_world_t *w, s32 island_id) {
  ek_phys2d_island_t *isl = &w->islands[island_id];
  if (isl->set_index != EK_PHYS2D_SET_AWAKE || isl->bodies.count == 0u) return;
  // Box2D: an island with a pending split and more than one body cannot sleep. (The caller decides whether the island
  // is sleepy: the finalize pass, or ek_phys2d_body_set_awake forcing it.)
  if (isl->constraint_remove_count > 0u && isl->bodies.count > 1u) return;

  s32 sleep_idx = ek_phys2d_alloc_solver_set(w);
  if (sleep_idx == EK_PHYS2D_NULL_INDEX) return;

  ek_phys2d_solver_set_t *awake = &w->solver_sets[EK_PHYS2D_SET_AWAKE];
  ek_phys2d_solver_set_t *sleep = &w->solver_sets[sleep_idx];

  // Move island record from awake to sleeping set
  {
    s32 local = isl->local_index;
    u32 last = awake->island_ids.count - 1u;
    if ((u32)local != last) {
      s32 moved_id = awake->island_ids.data[last];
      awake->island_ids.data[local] = moved_id;
      w->islands[moved_id].local_index = local;
    }
    awake->island_ids.count--;
    isl->set_index = sleep_idx;
    isl->local_index = 0;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, sleep->island_ids, island_id);
  }

  // Transfer bodies to sleeping set & mark fell_asleep on move events
  for (u32 i = 0u; i < isl->bodies.count; i++) {
    ek_phys2d_body_t *b = &w->bodies[isl->bodies.data[i]];
    if (b->body_move_index >= 0 && (u32)b->body_move_index < w->body_move_events.count) {
      w->body_move_events.data[b->body_move_index].fell_asleep = true;
    }
    ek_phys2d_transfer_body(w, sleep_idx, EK_PHYS2D_SET_AWAKE, b);
  }

  // Move touching contacts from constraint graph into sleeping set
  for (u32 i = 0u; i < isl->contacts.count; i++) {
    ek_phys2d_contact_t *c = &w->contacts[isl->contacts.data[i].contact_id];
    ek_phys2d_contact_sim_t csim = w->graph.colors[c->color_index].contact_sims.data[c->local_index];
    ek_phys2d_graph_remove_contact(w, c->edges[0].body_id, c->edges[1].body_id, c->color_index, c->local_index);
    csim.encoded_body_sim_a = csim.encoded_body_sim_a >= 0 ? EK_PHYS2D_NULL_INDEX : csim.encoded_body_sim_a;
    csim.encoded_body_sim_b = csim.encoded_body_sim_b >= 0 ? EK_PHYS2D_NULL_INDEX : csim.encoded_body_sim_b;
    c->set_index = sleep_idx;
    c->color_index = EK_PHYS2D_NULL_INDEX;
    c->local_index = (s32)sleep->contact_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, sleep->contact_sims, csim);
  }

  // Move non-touching contacts whose bodies are now both asleep/static into disabled set
  ek_phys2d_solver_set_t *dis = &w->solver_sets[EK_PHYS2D_SET_DISABLED];
  for (u32 i = 0u; i < isl->bodies.count; i++) {
    ek_phys2d_body_t *b = &w->bodies[isl->bodies.data[i]];
    s32 key = b->head_contact_key;
    while (key != EK_PHYS2D_NULL_INDEX) {
      s32 cid = key >> 1;
      s32 edge = key & 1;
      ek_phys2d_contact_t *c = &w->contacts[cid];
      if (c->set_index == EK_PHYS2D_SET_AWAKE && c->color_index == EK_PHYS2D_NULL_INDEX) {
        ek_phys2d_body_t *other = &w->bodies[c->edges[edge ^ 1].body_id];
        if (other->set_index != EK_PHYS2D_SET_AWAKE) {
          s32 local = c->local_index;
          ek_phys2d_contact_sim_t csim = awake->contact_sims.data[local];
          u32 last = awake->contact_sims.count - 1u;
          if ((u32)local != last) {
            awake->contact_sims.data[local] = awake->contact_sims.data[last];
            w->contacts[awake->contact_sims.data[local].contact_id].local_index = local;
          }
          awake->contact_sims.count--;
          csim.encoded_body_sim_a = ek_phys2d_encode_body_sim_idx(&w->bodies[c->edges[0].body_id]);
          csim.encoded_body_sim_b = ek_phys2d_encode_body_sim_idx(&w->bodies[c->edges[1].body_id]);
          c->set_index = EK_PHYS2D_SET_DISABLED;
          c->local_index = (s32)dis->contact_sims.count;
          EK_PHYS2D_BUCKET_PUSH(&w->slab, dis->contact_sims, csim);
        }
      }
      key = c->edges[edge].next_key;
    }
  }

  // Move joints from constraint graph into sleeping set
  for (u32 i = 0u; i < isl->joints.count; i++) {
    ek_phys2d_joint_t *j = &w->joints[isl->joints.data[i].joint_id];
    ek_phys2d_joint_sim_t jsim = w->graph.colors[j->color_index].joint_sims.data[j->local_index];
    ek_phys2d_graph_remove_joint(w, j->edges[0].body_id, j->edges[1].body_id, j->color_index, j->local_index);
    j->set_index = sleep_idx;
    j->color_index = EK_PHYS2D_NULL_INDEX;
    j->local_index = (s32)sleep->joint_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, sleep->joint_sims, jsim);
  }
}
