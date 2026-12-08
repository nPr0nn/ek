// 2D Contact Lifecycle, Manifold Updating, Feature-ID Warm-Start Matching,
// Pre-Solve & Material Mixing Callbacks.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

ek_phys2d_contact_sim_t *ek_phys2d_contact_get_sim(ek_phys2d_world_t *w, const ek_phys2d_contact_t *c) {
  if (c->set_index == EK_PHYS2D_NULL_INDEX) return NULL;
  if (c->set_index == EK_PHYS2D_SET_AWAKE && c->color_index != EK_PHYS2D_NULL_INDEX) {
    return &w->graph.colors[c->color_index].contact_sims.data[c->local_index];
  }
  return &w->solver_sets[c->set_index].contact_sims.data[c->local_index];
}

const ek_phys2d_contact_sim_t *ek_phys2d_contact_get_sim_const(const ek_phys2d_world_t *w, const ek_phys2d_contact_t *c) {
  if (c->set_index == EK_PHYS2D_NULL_INDEX) return NULL;
  if (c->set_index == EK_PHYS2D_SET_AWAKE && c->color_index != EK_PHYS2D_NULL_INDEX) {
    return &w->graph.colors[c->color_index].contact_sims.data[c->local_index];
  }
  return &w->solver_sets[c->set_index].contact_sims.data[c->local_index];
}

// Rolling resistance is the larger coefficient times the larger rolling radius.
static f32 ek_phys2d_mix_rolling_resistance(const ek_phys2d_shape_t *sa, const ek_phys2d_shape_t *sb) {
  if (sa->material.rolling_resistance > 0.0f || sb->material.rolling_resistance > 0.0f) {
    f32 max_radius = ek_phys_maxf(ek_phys2d_shape_rolling_radius(sa), ek_phys2d_shape_rolling_radius(sb));
    return ek_phys_maxf(sa->material.rolling_resistance, sb->material.rolling_resistance) * max_radius;
  }
  return 0.0f;
}


void ek_phys2d_contact_create(ek_phys2d_world_t *w, ek_phys2d_shape_t *sa, ek_phys2d_shape_t *sb) {
  // The primary shape of the pair is shape A.
  if (!ek_phys2d_contact_is_primary(sa->type, sb->type)) {
    ek_phys2d_shape_t *tmp = sa; sa = sb; sb = tmp;
  }

  u64 pair_key = ek_phys_pair_key_2d((u32)sa->id, (u32)sb->id);
  if (ek_phys_pair_set_add(&w->pair_set, pair_key)) return; // already exists or full

  u32 h = ek_pool_alloc(&w->contact_pool);
  if (h == 0u) {
    ek_phys_pair_set_remove(&w->pair_set, pair_key);
    return;
  }
  s32 cid = (s32)ek_handle_index(h);
  ek_phys2d_contact_t *c = &w->contacts[cid];
  EK_MEM_ZERO(c, sizeof(*c));
  c->contact_id = cid;
  c->handle = (ek_phys2d_contact_h){ h };
  c->shape_id_a = sa->id;
  c->shape_id_b = sb->id;
  c->island_id = EK_PHYS2D_NULL_INDEX;
  c->island_index = EK_PHYS2D_NULL_INDEX;
  c->color_index = EK_PHYS2D_NULL_INDEX;

  ek_phys2d_body_t *ba = &w->bodies[sa->body_id];
  ek_phys2d_body_t *bb = &w->bodies[sb->body_id];

  // Link into body A & B contact edge lists
  c->edges[0].body_id = ba->id;
  c->edges[0].prev_key = EK_PHYS2D_NULL_INDEX;
  c->edges[0].next_key = ba->head_contact_key;
  if (ba->head_contact_key != EK_PHYS2D_NULL_INDEX) {
    w->contacts[ba->head_contact_key >> 1].edges[ba->head_contact_key & 1].prev_key = (cid << 1) | 0;
  }
  ba->head_contact_key = (cid << 1) | 0;
  ba->contact_count++;

  c->edges[1].body_id = bb->id;
  c->edges[1].prev_key = EK_PHYS2D_NULL_INDEX;
  c->edges[1].next_key = bb->head_contact_key;
  if (bb->head_contact_key != EK_PHYS2D_NULL_INDEX) {
    w->contacts[bb->head_contact_key >> 1].edges[bb->head_contact_key & 1].prev_key = (cid << 1) | 1;
  }
  bb->head_contact_key = (cid << 1) | 1;
  bb->contact_count++;

  if (sa->enable_contact_events || sb->enable_contact_events) c->flags |= EK_PHYS2D_CONTACT_ENABLE_EVENTS;
  if (sa->enable_hit_events || sb->enable_hit_events)         c->flags |= EK_PHYS2D_CONTACT_HIT_EVENT;

  // Build contact sim
  const ek_phys2d_body_sim_t *sima = ek_phys2d_get_body_sim_const(w, ba);
  const ek_phys2d_body_sim_t *simb = ek_phys2d_get_body_sim_const(w, bb);

  ek_phys2d_contact_sim_t csim = { 0 };
  csim.contact_id = cid;
  csim.body_id_a = ba->id;
  csim.body_id_b = bb->id;
  csim.encoded_body_sim_a = ek_phys2d_encode_body_sim_idx(ba);
  csim.encoded_body_sim_b = ek_phys2d_encode_body_sim_idx(bb);
  csim.shape_id_a = sa->id;
  csim.shape_id_b = sb->id;
  csim.inv_mass_a = sima->inv_mass;
  csim.inv_ia     = sima->inv_inertia;
  csim.inv_mass_b = simb->inv_mass;
  csim.inv_ib     = simb->inv_inertia;
  csim.friction   = w->friction_mix_fn(sa->material.friction, sa->material.user_material_id,
                                       sb->material.friction, sb->material.user_material_id);
  csim.restitution = w->restitution_mix_fn(sa->material.restitution, sa->material.user_material_id,
                                           sb->material.restitution, sb->material.user_material_id);
  csim.rolling_resistance = ek_phys2d_mix_rolling_resistance(sa, sb);
  csim.tangent_speed = sa->material.tangent_speed + sb->material.tangent_speed;
  if ((ba->flags & bb->flags & EK_PHYS2D_BODY_ENABLE_RECYCLING) && !sa->enable_pre_solve_events && !sb->enable_pre_solve_events) {
    c->flags |= EK_PHYS2D_CONTACT_RECYCLE;
    csim.sim_flags |= EK_PHYS2D_SIM_RECYCLE;
  }

  if (sa->enable_hit_events || sb->enable_hit_events)           csim.sim_flags |= EK_PHYS2D_SIM_ENABLE_HIT_EVENT;
  if (sa->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT || sb->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) {
    csim.sim_flags |= EK_PHYS2D_SIM_CHAIN_SEGMENT;
  }
  if (sa->enable_pre_solve_events || sb->enable_pre_solve_events) csim.sim_flags |= EK_PHYS2D_SIM_ENABLE_PRE_SOLVE;

  // Non-touching contact goes to awake set if either body is awake, else disabled set
  s32 target_set = (ba->set_index == EK_PHYS2D_SET_AWAKE || bb->set_index == EK_PHYS2D_SET_AWAKE)
                     ? EK_PHYS2D_SET_AWAKE : EK_PHYS2D_SET_DISABLED;
  c->set_index = target_set;
  ek_phys2d_solver_set_t *set = &w->solver_sets[target_set];
  c->local_index = (s32)set->contact_sims.count;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, set->contact_sims, csim);
}

void ek_phys2d_contact_destroy(ek_phys2d_world_t *w, ek_phys2d_contact_t *c) {
  u64 pair_key = ek_phys_pair_key_2d((u32)c->shape_id_a, (u32)c->shape_id_b);
  ek_phys_pair_set_remove(&w->pair_set, pair_key);

  // Emit end contact event if touching
  if ((c->flags & EK_PHYS2D_CONTACT_TOUCHING) && (c->flags & EK_PHYS2D_CONTACT_ENABLE_EVENTS)) {
    ek_phys2d_contact_end_event_t ev = {
      .shape_a = w->shapes[c->shape_id_a].handle,
      .shape_b = w->shapes[c->shape_id_b].handle,
      .contact = c->handle,
    };
    EK_PHYS2D_BUCKET_PUSH(&w->slab, w->contact_end_events[w->end_event_idx], ev);
  }

  // Unlink from island
  if (c->island_id != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_island_unlink_contact(w, c);
  }

  // Remove contact sim from constraint graph or solver set
  if (c->set_index == EK_PHYS2D_SET_AWAKE && c->color_index != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_graph_remove_contact(w, c->edges[0].body_id, c->edges[1].body_id, c->color_index, c->local_index);
  } else if (c->set_index != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_solver_set_t *set = &w->solver_sets[c->set_index];
    s32 local = c->local_index;
    u32 last = set->contact_sims.count - 1u;
    if ((u32)local != last) {
      set->contact_sims.data[local] = set->contact_sims.data[last];
      w->contacts[set->contact_sims.data[local].contact_id].local_index = local;
    }
    set->contact_sims.count--;
  }

  // Unlink from body A & B edge lists
  for (u32 e = 0u; e < 2u; e++) {
    ek_phys2d_body_t *b = &w->bodies[c->edges[e].body_id];
    s32 prev = c->edges[e].prev_key;
    s32 next = c->edges[e].next_key;
    if (prev != EK_PHYS2D_NULL_INDEX) w->contacts[prev >> 1].edges[prev & 1].next_key = next;
    else                          b->head_contact_key = next;
    if (next != EK_PHYS2D_NULL_INDEX) w->contacts[next >> 1].edges[next & 1].prev_key = prev;
    b->contact_count--;
  }

  bool touching = (c->flags & EK_PHYS2D_CONTACT_TOUCHING) != 0u;
  s32 body_a = c->edges[0].body_id, body_b = c->edges[1].body_id;
  c->set_index = EK_PHYS2D_NULL_INDEX;
  c->color_index = EK_PHYS2D_NULL_INDEX;
  c->local_index = EK_PHYS2D_NULL_INDEX;
  u32 h = c->handle.v;
  c->handle = EK_PHYS2D_NULL_CONTACT;
  ek_pool_free(&w->contact_pool, h);

  // A body that loses a touching contact wakes, with whatever touched it: nothing is left floating.
  if (touching) {
    ek_phys2d_wake_body(w, &w->bodies[body_a]);
    ek_phys2d_wake_body(w, &w->bodies[body_b]);
  }
}

bool ek_phys2d_contact_update(ek_phys2d_world_t *w, ek_phys2d_contact_sim_t *sim, const ek_phys2d_shape_t *sa,
                          ek_phys2d_transform_t xfa, ek_vec2_t center_offset_a,
                          const ek_phys2d_shape_t *sb, ek_phys2d_transform_t xfb, ek_vec2_t center_offset_b) {
  // Updating a contact: the manifold is computed in frame A, then marshalled to world anchors relative to
  // each shape origin (anchor_b = anchor_a + (pA - pB)), then made center of mass relative.
  ek_phys2d_manifold_t old_m = sim->manifold;
  ek_phys2d_transform_t rel = ek_phys2d_xform_inv_mul(xfa, xfb);
  ek_phys2d_local_manifold_t lm = ek_phys2d_collide_shapes_local(sa, sb, rel, &sim->cache, w->speculative_distance, w->linear_slop);

  ek_phys2d_manifold_t m = { 0 };
  m.normal = ek_phys2d_rot_vec(xfa.q, lm.normal);
  m.point_count = lm.point_count;
  ek_vec2_t origin_delta = ek_vec2_sub(xfa.p, xfb.p);
  for (u32 i = 0u; i < lm.point_count; i++) {
    ek_phys2d_manifold_point_t *mp = &m.points[i];
    mp->anchor_a = ek_phys2d_rot_vec(xfa.q, lm.points[i].point);
    mp->anchor_b = ek_vec2_add(mp->anchor_a, origin_delta);
    mp->point = ek_vec2_add(xfa.p, mp->anchor_a);
    mp->separation = lm.points[i].separation;
    mp->id = lm.points[i].id;
  }

  // Keep these updated in case the values on the shapes are modified.
  sim->friction = w->friction_mix_fn(sa->material.friction, sa->material.user_material_id,
                                     sb->material.friction, sb->material.user_material_id);
  sim->restitution = w->restitution_mix_fn(sa->material.restitution, sa->material.user_material_id,
                                           sb->material.restitution, sb->material.user_material_id);
  sim->rolling_resistance = ek_phys2d_mix_rolling_resistance(sa, sb);
  sim->tangent_speed = sa->material.tangent_speed + sb->material.tangent_speed;

  u32 point_count = m.point_count;
  bool touching = point_count > 0u;

  // The pre-solve callback can reject a contact before it is solved.
  if (touching && (sim->sim_flags & EK_PHYS2D_SIM_ENABLE_PRE_SOLVE) && w->pre_solve_fn) {
    if (!w->pre_solve_fn(sa->handle, sb->handle, &m, w->pre_solve_ctx)) {
      m.point_count = 0u;
      point_count = 0u;
      touching = false;
      sim->sim_flags &= ~(u32)EK_PHYS2D_SIM_REL_TRANSFORM_VALID; // mark recycling dirty
    }
  }

  if (touching && (sa->enable_hit_events || sb->enable_hit_events)) sim->sim_flags |= EK_PHYS2D_SIM_ENABLE_HIT_EVENT;
  else sim->sim_flags &= ~(u32)EK_PHYS2D_SIM_ENABLE_HIT_EVENT;

  if (point_count > 0u) {
    m.rolling_impulse = old_m.rolling_impulse;
    // Match old contact ids to new ones and copy the stored impulses to warm start the solver.
    for (u32 i = 0u; i < point_count; i++) {
      ek_phys2d_manifold_point_t *mp2 = &m.points[i];
      // Shift anchors to be center of mass relative.
      mp2->anchor_a = ek_vec2_sub(mp2->anchor_a, center_offset_a);
      mp2->anchor_b = ek_vec2_sub(mp2->anchor_b, center_offset_b);
      for (u32 j = 0u; j < old_m.point_count; j++) {
        const ek_phys2d_manifold_point_t *mp1 = &old_m.points[j];
        if (mp1->id == mp2->id) {
          mp2->normal_impulse = mp1->normal_impulse;
          mp2->tangent_impulse = mp1->tangent_impulse;
          mp2->persisted = true;
          break;
        }
      }
    }
  }

  sim->manifold = m;
  if (touching) sim->sim_flags |= EK_PHYS2D_SIM_TOUCHING;
  else          sim->sim_flags &= ~(u32)EK_PHYS2D_SIM_TOUCHING;
  return touching;
}
