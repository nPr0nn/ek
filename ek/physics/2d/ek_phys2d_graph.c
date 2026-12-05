// 2D 24-Color Constraint Graph:
// - Colors 0..19: dynamic-dynamic constraints
// - Colors 22..1 (descending): dynamic-static/kinematic constraints (solved last for anti-push-through)
// - Color 23 (EK_PHYS_OVERFLOW_COLOR): serial overflow bucket
// - Contacts and joints share per-color dynamic body bitsets so both solve concurrently in one color stage
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

void ek_phys2d_graph_init(ek_phys2d_world_t *w, u32 max_bodies) {
  for (u32 i = 0u; i < EK_PHYS_OVERFLOW_COLOR; i++) {
    w->graph.colors[i].body_set = ek_phys_bitset_create(w->arena, max_bodies);
  }
}

static s32 ek_phys2d_graph_pick_color(ek_phys2d_world_t *w, s32 body_a, s32 body_b) {
  ek_phys_body_type_t ta = w->bodies[body_a].type;
  ek_phys_body_type_t tb = w->bodies[body_b].type;
  s32 color_idx = (s32)EK_PHYS_OVERFLOW_COLOR;

  if (ta == EK_PHYS_DYNAMIC && tb == EK_PHYS_DYNAMIC) {
    for (u32 i = 0u; i < EK_PHYS_DYNAMIC_COLORS; i++) {
      ek_phys_bitset_t *bs = &w->graph.colors[i].body_set;
      if (!ek_phys_bitset_get(bs, (u32)body_a) && !ek_phys_bitset_get(bs, (u32)body_b)) {
        ek_phys_bitset_set(bs, (u32)body_a);
        ek_phys_bitset_set(bs, (u32)body_b);
        color_idx = (s32)i;
        break;
      }
    }
  } else if (ta == EK_PHYS_DYNAMIC) {
    // Scan 22 down to 1 so static/kinematic contacts solve last
    for (s32 i = (s32)EK_PHYS_OVERFLOW_COLOR - 1; i >= 1; i--) {
      ek_phys_bitset_t *bs = &w->graph.colors[i].body_set;
      if (!ek_phys_bitset_get(bs, (u32)body_a)) {
        ek_phys_bitset_set(bs, (u32)body_a);
        color_idx = i;
        break;
      }
    }
  } else if (tb == EK_PHYS_DYNAMIC) {
    for (s32 i = (s32)EK_PHYS_OVERFLOW_COLOR - 1; i >= 1; i--) {
      ek_phys_bitset_t *bs = &w->graph.colors[i].body_set;
      if (!ek_phys_bitset_get(bs, (u32)body_b)) {
        ek_phys_bitset_set(bs, (u32)body_b);
        color_idx = i;
        break;
      }
    }
  }
  return color_idx;
}

void ek_phys2d_graph_add_contact(ek_phys2d_world_t *w, ek_phys2d_contact_sim_t *sim, ek_phys2d_contact_t *c) {
  s32 ba = c->edges[0].body_id;
  s32 bb = c->edges[1].body_id;
  s32 color_idx = ek_phys2d_graph_pick_color(w, ba, bb);
  ek_phys2d_graph_color_t *col = &w->graph.colors[color_idx];
  c->color_index = color_idx;
  c->local_index = (s32)col->contact_sims.count;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, col->contact_sims, *sim);

  // Box2D: the bodies are awake (or static) now; refresh their indices and inverse masses.
  ek_phys2d_contact_sim_t *cs = &col->contact_sims.data[c->local_index];
  const ek_phys2d_body_t *body_a = &w->bodies[ba], *body_b = &w->bodies[bb];
  cs->encoded_body_sim_a = ek_phys2d_encode_body_sim_idx(body_a);
  cs->encoded_body_sim_b = ek_phys2d_encode_body_sim_idx(body_b);
  if (body_a->type == EK_PHYS_STATIC) {
    cs->inv_mass_a = 0.0f; cs->inv_ia = 0.0f;
  } else {
    const ek_phys2d_body_sim_t *bs = ek_phys2d_get_body_sim_const(w, body_a);
    cs->inv_mass_a = bs->inv_mass; cs->inv_ia = bs->inv_inertia;
  }
  if (body_b->type == EK_PHYS_STATIC) {
    cs->inv_mass_b = 0.0f; cs->inv_ib = 0.0f;
  } else {
    const ek_phys2d_body_sim_t *bs = ek_phys2d_get_body_sim_const(w, body_b);
    cs->inv_mass_b = bs->inv_mass; cs->inv_ib = bs->inv_inertia;
  }
}

void ek_phys2d_graph_remove_contact(ek_phys2d_world_t *w, s32 body_a, s32 body_b, s32 color_idx, s32 local_idx) {
  ek_phys2d_graph_color_t *col = &w->graph.colors[color_idx];
  if (color_idx < (s32)EK_PHYS_OVERFLOW_COLOR) {
    if (w->bodies[body_a].type == EK_PHYS_DYNAMIC) ek_phys_bitset_clear(&col->body_set, (u32)body_a);
    if (w->bodies[body_b].type == EK_PHYS_DYNAMIC) ek_phys_bitset_clear(&col->body_set, (u32)body_b);
  }

  u32 last = col->contact_sims.count - 1u;
  if ((u32)local_idx != last) {
    col->contact_sims.data[local_idx] = col->contact_sims.data[last];
    w->contacts[col->contact_sims.data[local_idx].contact_id].local_index = local_idx;
  }
  col->contact_sims.count--;
}

ek_phys2d_joint_sim_t *ek_phys2d_graph_add_joint(ek_phys2d_world_t *w, const ek_phys2d_joint_sim_t *sim, ek_phys2d_joint_t *j) {
  s32 ba = j->edges[0].body_id;
  s32 bb = j->edges[1].body_id;
  s32 color_idx = ek_phys2d_graph_pick_color(w, ba, bb);
  ek_phys2d_graph_color_t *col = &w->graph.colors[color_idx];
  j->color_index = color_idx;
  j->local_index = (s32)col->joint_sims.count;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, col->joint_sims, *sim);
  return &col->joint_sims.data[j->local_index];
}

void ek_phys2d_graph_remove_joint(ek_phys2d_world_t *w, s32 body_a, s32 body_b, s32 color_idx, s32 local_idx) {
  ek_phys2d_graph_color_t *col = &w->graph.colors[color_idx];
  if (color_idx < (s32)EK_PHYS_OVERFLOW_COLOR) {
    if (w->bodies[body_a].type == EK_PHYS_DYNAMIC) ek_phys_bitset_clear(&col->body_set, (u32)body_a);
    if (w->bodies[body_b].type == EK_PHYS_DYNAMIC) ek_phys_bitset_clear(&col->body_set, (u32)body_b);
  }

  u32 last = col->joint_sims.count - 1u;
  if ((u32)local_idx != last) {
    col->joint_sims.data[local_idx] = col->joint_sims.data[last];
    w->joints[col->joint_sims.data[local_idx].joint_id].local_index = local_idx;
  }
  col->joint_sims.count--;
}
