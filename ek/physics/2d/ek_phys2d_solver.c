// 2D Sub-Stepped Soft Step TGS Solver, Wide Narrow-Phase with Contact Recycling,
// Bepu2-style Lock-Free SyncBlock Multi-Core Orchestrator over ek_lane_assist,
// Finalize Bodies, Inline Non-Bullet CCD, Parallel Bullet CCD, Island Sleep/Split.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// ---------------------------------------------------------------------------
// Phase A: Wide Narrow-Phase Collide with Manifold Recycling

typedef struct {
  u32 start;
  u32 count;
  ek_phys2d_contact_sim_t *contacts;
} ek_phys2d_collide_span_t;

typedef struct {
  ek_phys2d_world_t *world;
  ek_phys2d_collide_span_t spans[EK_PHYS_GRAPH_COLORS + 2u];
  u32 span_count;
  u32 total_contacts;
  u32 worker_count;
  bool rebuild_trees;
} ek_phys2d_collide_ctx_t;

static inline const ek_phys2d_body_sim_t *ek_phys2d_decode_body_sim(const ek_phys2d_world_t *w, s32 encoded) {
  if (encoded >= 0) return &w->solver_sets[EK_PHYS2D_SET_AWAKE].body_sims.data[encoded];
  if (encoded <= -2) return &w->solver_sets[EK_PHYS2D_SET_STATIC].body_sims.data[-(encoded + 2)];
  return NULL;
}

static void ek_phys2d_collide_worker(void *vctx, u64 chunk_idx) {
  ek_phys2d_collide_ctx_t *ctx = (ek_phys2d_collide_ctx_t *)vctx;
  ek_phys2d_world_t *w = ctx->world;
  if (ctx->rebuild_trees) {
    if (chunk_idx == 0u) {
      ek_phys2d_tree_rebuild(w->trees[EK_PHYS_DYNAMIC], false);
      ek_phys2d_tree_rebuild(w->trees[EK_PHYS_KINEMATIC], false);
      return;
    }
    chunk_idx--;
  }
  u32 worker_idx = ctx->worker_count > 1u ? ek_lane_idx() : 0u; // < worker_count: ek_phys2d_world_step checks
  ek_phys_bitset_t *state_bits = &w->workers[worker_idx].contact_state_bits;

  u32 start = (u32)(chunk_idx * 64u);
  u32 end = start + 64u;
  if (end > ctx->total_contacts) end = ctx->total_contacts;

  // Locate starting span
  u32 sidx = 0u;
  while (sidx + 1u < ctx->span_count && ctx->spans[sidx].start + ctx->spans[sidx].count <= start) sidx++;

  for (u32 flat = start; flat < end; flat++) {
    while (flat >= ctx->spans[sidx].start + ctx->spans[sidx].count) sidx++;
    ek_phys2d_contact_sim_t *cs = ctx->spans[sidx].contacts + (flat - ctx->spans[sidx].start);

    cs->sim_flags &= ~(u32)(EK_PHYS2D_SIM_DISJOINT | EK_PHYS2D_SIM_STARTED_TOUCHING | EK_PHYS2D_SIM_STOPPED_TOUCHING);

    // Do the proxies still overlap? (A shape's id is its index; the shapes themselves are read only by contacts that
    // collide again, so recycled ones never touch them.)
    if (!ek_phys2d_aabb_overlaps(w->fat_aabbs[cs->shape_id_a], w->fat_aabbs[cs->shape_id_b])) {
      cs->sim_flags |= EK_PHYS2D_SIM_DISJOINT;
      cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_TOUCHING;
      ek_phys_bitset_set(state_bits, (u32)cs->contact_id);
      continue;
    }

    bool was_touching = (cs->sim_flags & EK_PHYS2D_SIM_TOUCHING) != 0u;
    const ek_phys2d_body_sim_t *sima = ek_phys2d_decode_body_sim(w, cs->encoded_body_sim_a);
    if (!sima) sima = ek_phys2d_get_body_sim_const(w, &w->bodies[cs->body_id_a]);
    const ek_phys2d_body_sim_t *simb = ek_phys2d_decode_body_sim(w, cs->encoded_body_sim_b);
    if (!simb) simb = ek_phys2d_get_body_sim_const(w, &w->bodies[cs->body_id_b]);
    ek_phys2d_transform_t xfa = sima->transform, xfb = simb->transform;

    // These may not be skipped by the relative transform check below.
    cs->inv_mass_a = sima->inv_mass;
    cs->inv_ia = sima->inv_inertia;
    cs->inv_mass_b = simb->inv_mass;
    cs->inv_ib = simb->inv_inertia;

    bool had_toi = ((sima->flags | simb->flags) & EK_PHYS2D_BODY_HAD_TOI) != 0u;
    if (had_toi) cs->sim_flags |= EK_PHYS2D_SIM_HAD_TOI;
    else         cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_HAD_TOI;

    // Contact recycling (Erin Catto): keep a touching manifold while the relative pose barely moves.
    // Recycling non-touching chain segment contacts is risky.
    bool chain_segment = (cs->sim_flags & EK_PHYS2D_SIM_CHAIN_SEGMENT) != 0u;
    if ((!had_toi || was_touching) && (!chain_segment || was_touching) && w->recycle_distance > 0.0f &&
        (cs->sim_flags & EK_PHYS2D_SIM_REL_TRANSFORM_VALID) && (cs->sim_flags & EK_PHYS2D_SIM_RECYCLE)) {
      ek_phys2d_rot_t cqa = cs->cached_rot_a, cqb = cs->cached_rot_b;
      ek_phys2d_transform_t xfc = cs->cached_rel_pose;
      ek_phys2d_transform_t xf = ek_phys2d_xform_inv_mul(xfa, xfb);
      f32 cos_a = xfa.q.c * cqa.c + xfa.q.s * cqa.s;
      f32 cos_b = xfb.q.c * cqb.c + xfb.q.s * cqb.s;
      f32 min_cos = ek_phys_minf(cos_a, cos_b);
      f32 max_ext_a = cs->encoded_body_sim_a <= -2 ? 0.0f : sima->max_extent;
      f32 max_ext_b = cs->encoded_body_sim_b <= -2 ? 0.0f : simb->max_extent;
      f32 max_extent = ek_phys_maxf(max_ext_a, max_ext_b);
      f32 distance = ek_vec2_length(ek_vec2_sub(xf.p, xfc.p));
      ek_phys2d_rot_t qr = ek_phys2d_rot_inv_mul(xf.q, xfc.q);
      // Tighter for non-touching shapes so contacts are not missed.
      f32 tolerance = was_touching ? w->recycle_distance : ek_phys_minf(w->recycle_distance, w->speculative_distance);
      if (min_cos > EK_PHYS2D_RECYCLE_COS_ANGLE && distance + max_extent * ek_absf(qr.s) < tolerance) {
        ek_phys2d_rot_t dqa = ek_phys2d_rot_mul(xfa.q, (ek_phys2d_rot_t){ cqa.c, -cqa.s });
        ek_phys2d_rot_t dqb = ek_phys2d_rot_mul(xfb.q, (ek_phys2d_rot_t){ cqb.c, -cqb.s });
        ek_vec2_t normal = cs->manifold.normal;
        ek_vec2_t dc = ek_vec2_sub(simb->center, sima->center);
        for (u32 p = 0u; p < cs->manifold.point_count; p++) {
          // Keep anchors but update separation, as in sub-stepping. This eliminates jitter.
          ek_phys2d_manifold_point_t *mp = &cs->manifold.points[p];
          ek_vec2_t ra = ek_phys2d_rot_vec(dqa, mp->anchor_a);
          ek_vec2_t rb = ek_phys2d_rot_vec(dqb, mp->anchor_b);
          ek_vec2_t dp = ek_vec2_add(dc, ek_vec2_sub(rb, ra));
          mp->separation = mp->base_separation + ek_vec2_dot(dp, normal);
          mp->normal_velocity = 0.0f;
          mp->persisted = true;
        }
        continue;
      }
    }

    // Caching for contact recycling.
    cs->cached_rot_a = xfa.q;
    cs->cached_rot_b = xfb.q;
    cs->cached_rel_pose = ek_phys2d_xform_inv_mul(xfa, xfb);
    cs->sim_flags |= EK_PHYS2D_SIM_REL_TRANSFORM_VALID;

    const ek_phys2d_shape_t *sa = &w->shapes[cs->shape_id_a];
    const ek_phys2d_shape_t *sb = &w->shapes[cs->shape_id_b];
    ek_vec2_t off_a = ek_phys2d_rot_vec(xfa.q, sima->local_center);
    ek_vec2_t off_b = ek_phys2d_rot_vec(xfb.q, simb->local_center);
    bool touching = ek_phys2d_contact_update(w, cs, sa, xfa, off_a, sb, xfb, off_b);

    // State changes that affect island connectivity and contact events.
    if (touching && !was_touching) {
      cs->sim_flags |= EK_PHYS2D_SIM_STARTED_TOUCHING;
      ek_phys_bitset_set(state_bits, (u32)cs->contact_id);
    } else if (!touching && was_touching) {
      cs->sim_flags |= EK_PHYS2D_SIM_STOPPED_TOUCHING;
      ek_phys_bitset_set(state_bits, (u32)cs->contact_id);
    }
    if (touching) {
      for (u32 p = 0u; p < cs->manifold.point_count; p++) cs->manifold.points[p].base_separation = cs->manifold.points[p].separation;
    }
  }
}

static void ek_phys2d_end_collide(ek_phys2d_world_t *w, u32 worker_count) {
  ek_phys_bitset_t *merged = &w->workers[0].contact_state_bits;
  u32 cap = w->contact_pool.used_slots;
  for (u32 i = 1u; i < worker_count; i++) {
    ek_phys_bitset_or_into(merged, &w->workers[i].contact_state_bits, cap);
  }

  ek_phys2d_solver_set_t *awake = &w->solver_sets[EK_PHYS2D_SET_AWAKE];
  u32 blocks = (cap + 63u) / 64u;
  for (u32 bi = 0u; bi < blocks; bi++) {
    u64 word = merged->bits[bi];
    while (word != 0ull) {
      u32 bit = EK_CTZ64(word);
      word &= word - 1ull;
      u32 cid = (bi << 6u) + bit;
      if (cid >= cap) break;
      ek_phys2d_contact_t *c = &w->contacts[cid];
      if (c->set_index == EK_PHYS2D_NULL_INDEX) continue;
      ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim(w, c);
      if (!cs) continue;

      if (cs->sim_flags & EK_PHYS2D_SIM_DISJOINT) {
        ek_phys2d_contact_destroy(w, c);
        continue;
      }

      if (cs->sim_flags & EK_PHYS2D_SIM_STARTED_TOUCHING) {
        c->flags |= EK_PHYS2D_CONTACT_TOUCHING;
        if (c->flags & EK_PHYS2D_CONTACT_ENABLE_EVENTS) {
          ek_phys2d_contact_begin_event_t ev = {
            .shape_a = w->shapes[c->shape_id_a].handle,
            .shape_b = w->shapes[c->shape_id_b].handle,
            .contact = c->handle,
            .manifold = cs->manifold,
          };
          EK_PHYS2D_BUCKET_PUSH(&w->slab, w->contact_begin_events, ev);
        }
        // Order: link first (this wakes the other body and may grow the awake set), add to the graph, then
        // swap-remove from the awake set's non-touching contacts.
        s32 local = c->local_index;
        ek_phys2d_island_link_contact(w, c);
        cs = &awake->contact_sims.data[local];
        cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_STARTED_TOUCHING;
        ek_phys2d_graph_add_contact(w, cs, c);
        u32 last = awake->contact_sims.count - 1u;
        if ((u32)local != last) {
          awake->contact_sims.data[local] = awake->contact_sims.data[last];
          w->contacts[awake->contact_sims.data[local].contact_id].local_index = local;
        }
        awake->contact_sims.count--;
      } else if (cs->sim_flags & EK_PHYS2D_SIM_STOPPED_TOUCHING) {
        c->flags &= ~(u32)EK_PHYS2D_CONTACT_TOUCHING;
        if (c->flags & EK_PHYS2D_CONTACT_ENABLE_EVENTS) {
          ek_phys2d_contact_end_event_t ev = {
            .shape_a = w->shapes[c->shape_id_a].handle,
            .shape_b = w->shapes[c->shape_id_b].handle,
            .contact = c->handle,
          };
          EK_PHYS2D_BUCKET_PUSH(&w->slab, w->contact_end_events[w->end_event_idx], ev);
        }
        // Move from constraint graph back to awake non-touching
        cs->sim_flags &= ~(u32)EK_PHYS2D_SIM_STOPPED_TOUCHING;
        ek_phys2d_contact_sim_t copy = *cs;
        ek_phys2d_graph_remove_contact(w, c->edges[0].body_id, c->edges[1].body_id, c->color_index, c->local_index);
        ek_phys2d_island_unlink_contact(w, c);
        c->color_index = EK_PHYS2D_NULL_INDEX;
        c->local_index = (s32)awake->contact_sims.count;
        EK_PHYS2D_BUCKET_PUSH(&w->slab, awake->contact_sims, copy);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Phase B: Bepu2-Style Lock-Free Soft Step TGS Solver over ek_lane_assist

enum {
  EK_PHYS2D_STAGE_PREPARE_JOINTS = 0,
  EK_PHYS2D_STAGE_PREPARE_CONTACTS,
  EK_PHYS2D_STAGE_INTEGRATE_VEL,
  EK_PHYS2D_STAGE_WARM_START,
  EK_PHYS2D_STAGE_SOLVE,
  EK_PHYS2D_STAGE_INTEGRATE_POS,
  EK_PHYS2D_STAGE_RELAX,
  EK_PHYS2D_STAGE_RESTITUTION,
  EK_PHYS2D_STAGE_STORE_IMPULSES,
};

enum {
  EK_PHYS2D_BLK_BODY = 0,
  EK_PHYS2D_BLK_CONTACT_PREP,
  EK_PHYS2D_BLK_JOINT_PREP,
  EK_PHYS2D_BLK_GRAPH_JOINT,
  EK_PHYS2D_BLK_GRAPH_CONTACT,
};

typedef struct {
  ek_phys_sync_block_t *blocks;
  u32 block_count;
  u8  type;
  u8  color_idx;
  u8  pad1[64];
  sp_atomic_u32_t completion_count;
  u8  pad2[64];
} ek_phys2d_solver_stage_t;

typedef struct {
  ek_phys2d_world_t *world;
  ek_phys2d_body_sim_t *sims;
  ek_phys2d_body_state_t *states;
  u32 awake_count;
  f32 dt, inv_dt, h, inv_h;
  u32 sub_steps;
  ek_phys_softness_t contact_soft;
  ek_phys_softness_t static_soft;

  // Active graph color list (0..22 only; 23 is serial overflow)
  u8  active_colors[EK_PHYS_GRAPH_COLORS];
  u32 active_color_count;

  // Flat prepare/store spans across active colors
  u32 wide_span_starts[EK_PHYS_GRAPH_COLORS + 1u];
  u32 total_wide;
  u32 joint_span_starts[EK_PHYS_GRAPH_COLORS + 1u];
  u32 total_joints;

  ek_phys2d_solver_stage_t *stages;
  u32 stage_count;
  u32 worker_count;
  bool defer_tree_rebuild;

  sp_atomic_u32_t any_restitution;
  u8 pad1[64];
  sp_atomic_u32_t atomic_sync_bits; // (sync_index << 16) | stage_index
  u8 pad2[64];
} ek_phys2d_solve_ctx_t;

static void ek_phys2d_integrate_velocities(ek_phys2d_solve_ctx_t *ctx, u32 start, u32 count) {
  ek_vec2_t g = ctx->world->gravity;
  f32 h = ctx->h;
  for (u32 i = start; i < start + count; i++) {
    ek_phys2d_body_state_t *st = &ctx->states[i];
    const ek_phys2d_body_sim_t *sim = &ctx->sims[i];

    // Integrate velocities. Damping is the Pade approximation of exp(-c h): v2 = v1 / (1 + c h).
    ek_vec2_t v = st->linear_velocity;
    f32 w = st->angular_velocity;
    f32 lin_damp = 1.0f / (1.0f + h * sim->linear_damping);
    f32 ang_damp = 1.0f / (1.0f + h * sim->angular_damping);
    // Gravity scale is zero for kinematic bodies.
    f32 gravity_scale = sim->inv_mass > 0.0f ? sim->gravity_scale : 0.0f;
    f32 hm = h * sim->inv_mass, hg = h * gravity_scale;
    ek_vec2_t dv = { hm * sim->force.x + hg * g.x, hm * sim->force.y + hg * g.y };
    f32 dw = h * sim->inv_inertia * sim->torque;
    v = ek_phys2d_mul_add(dv, lin_damp, v);
    w = dw + ang_damp * w;

    st->linear_velocity = v;
    st->angular_velocity = w;
  }
}

static void ek_phys2d_integrate_positions(ek_phys2d_solve_ctx_t *ctx, u32 start, u32 count) {
  f32 h = ctx->h;
  f32 max_v = ctx->world->max_linear_speed;
  f32 max_v_sq = max_v * max_v;
  f32 max_w = EK_PHYS2D_MAX_ROTATION * ctx->inv_dt;

  for (u32 i = start; i < start + count; i++) {
    ek_phys2d_body_state_t *st = &ctx->states[i];
    ek_vec2_t v = st->linear_velocity;
    f32 w = st->angular_velocity;

    f32 vsq = ek_vec2_dot(v, v);
    if (vsq > max_v_sq) {
      f32 scale = max_v / ek_sqrtf(vsq);
      v.x *= scale;
      v.y *= scale;
      st->linear_velocity = v;
      st->flags |= EK_PHYS2D_BODY_IS_SPEED_CAPPED;
    }
    if (w * w > max_w * max_w && !(st->flags & EK_PHYS2D_BODY_ALLOW_FAST_ROTATION)) {
      f32 ratio = max_w / ek_absf(w);
      w *= ratio;
      st->angular_velocity = w;
      st->flags |= EK_PHYS2D_BODY_IS_SPEED_CAPPED;
    }

    st->delta_position = ek_phys2d_mul_add(st->delta_position, h, v);
    st->delta_rotation = ek_phys2d_rot_integrate(st->delta_rotation, h * w);
  }
}

static void ek_phys2d_exec_block(ek_phys2d_solve_ctx_t *ctx, ek_phys_solver_block_t blk, u8 stage_type, u32 worker_idx) {
  ek_phys2d_world_t *w = ctx->world;
  switch (stage_type) {
    case EK_PHYS2D_STAGE_PREPARE_JOINTS: {
      u32 flat = blk.start_index;
      u32 end = flat + blk.count;
      u32 ci = 0u;
      while (ci < ctx->active_color_count && ctx->joint_span_starts[ci + 1u] <= flat) ci++;
      while (flat < end) {
        u32 col_idx = ctx->active_colors[ci];
        u32 local_start = flat - ctx->joint_span_starts[ci];
        u32 span_rem = ctx->joint_span_starts[ci + 1u] - flat;
        u32 n = (end - flat) < span_rem ? (end - flat) : span_rem;
        ek_phys2d_joint_sim_t *js = w->graph.colors[col_idx].joint_sims.data; // null when the colour has none
        for (u32 k = local_start; k < local_start + n; k++) ek_phys2d_joint_prepare(w, &js[k], ctx->h, ctx->inv_h);
        flat += n;
        ci++;
      }
    } break;

    case EK_PHYS2D_STAGE_PREPARE_CONTACTS: {
      u32 flat = blk.start_index;
      u32 end = flat + blk.count;
      u32 ci = 0u;
      while (ci < ctx->active_color_count && ctx->wide_span_starts[ci + 1u] <= flat) ci++;
      while (flat < end) {
        u32 col_idx = ctx->active_colors[ci];
        ek_phys2d_graph_color_t *col = &w->graph.colors[col_idx];
        u32 local_start = flat - ctx->wide_span_starts[ci];
        u32 span_rem = ctx->wide_span_starts[ci + 1u] - flat;
        u32 n = (end - flat) < span_rem ? (end - flat) : span_rem;
        ek_phys2d_prepare_contacts_w4(w, col->contact_sims.data, col->contact_sims.count,
                                  col->wide_constraints, local_start, n,
                                  ctx->states, &ctx->any_restitution);
        flat += n;
        ci++;
      }
    } break;

    case EK_PHYS2D_STAGE_INTEGRATE_VEL:
      ek_phys2d_integrate_velocities(ctx, blk.start_index, blk.count);
      break;

    case EK_PHYS2D_STAGE_INTEGRATE_POS:
      ek_phys2d_integrate_positions(ctx, blk.start_index, blk.count);
      break;

    case EK_PHYS2D_STAGE_WARM_START: {
      ek_phys2d_graph_color_t *col = &w->graph.colors[blk.color_index];
      if (blk.block_type == EK_PHYS2D_BLK_GRAPH_JOINT) {
        ek_phys2d_joint_sim_t *js = col->joint_sims.data + blk.start_index;
        for (u32 k = 0u; k < blk.count; k++) ek_phys2d_joint_warm_start(&js[k], ctx->states);
      } else {
        ek_phys2d_warm_start_w4(col->wide_constraints, blk.start_index, blk.count, ctx->states);
      }
    } break;

    case EK_PHYS2D_STAGE_SOLVE: {
      ek_phys2d_graph_color_t *col = &w->graph.colors[blk.color_index];
      if (blk.block_type == EK_PHYS2D_BLK_GRAPH_JOINT) {
        ek_phys2d_joint_sim_t *js = col->joint_sims.data + blk.start_index;
        ek_phys2d_worker_ctx_t *wc = &w->workers[worker_idx];
        for (u32 k = 0u; k < blk.count; k++) {
          if (ek_phys2d_joint_solve(w, &js[k], ctx->states, ctx->h, ctx->inv_h, true, &wc->joint_state_bits)) {
            wc->has_joint_events = true;
          }
        }
      } else {
        ek_phys2d_push_contacts_w4(col->wide_constraints, blk.start_index, blk.count, ctx->states, ctx->inv_h, w->contact_speed,
                                     ctx->contact_soft, ctx->static_soft);
      }
    } break;

    case EK_PHYS2D_STAGE_RELAX: {
      ek_phys2d_graph_color_t *col = &w->graph.colors[blk.color_index];
      if (blk.block_type == EK_PHYS2D_BLK_GRAPH_JOINT) {
        ek_phys2d_joint_sim_t *js = col->joint_sims.data + blk.start_index;
        for (u32 k = 0u; k < blk.count; k++) ek_phys2d_joint_solve(w, &js[k], ctx->states, ctx->h, ctx->inv_h, false, NULL);
      } else {
        ek_phys2d_solve_contacts_w4(col->wide_constraints, blk.start_index, blk.count, ctx->states, ctx->inv_h);
      }
    } break;

    case EK_PHYS2D_STAGE_RESTITUTION: {
      ek_phys2d_graph_color_t *col = &w->graph.colors[blk.color_index];
      if (blk.block_type == EK_PHYS2D_BLK_GRAPH_CONTACT) {
        ek_phys2d_apply_restitution_w4(col->wide_constraints, blk.start_index, blk.count, ctx->states,
                                   ctx->inv_h, w->restitution_threshold, w->enable_restitution_propagation);
      }
    } break;

    case EK_PHYS2D_STAGE_STORE_IMPULSES: {
      u32 flat = blk.start_index;
      u32 end = flat + blk.count;
      u32 ci = 0u;
      while (ci < ctx->active_color_count && ctx->wide_span_starts[ci + 1u] <= flat) ci++;
      ek_phys2d_worker_ctx_t *wc = &w->workers[worker_idx];
      while (flat < end) {
        u32 col_idx = ctx->active_colors[ci];
        ek_phys2d_graph_color_t *col = &w->graph.colors[col_idx];
        u32 local_start = flat - ctx->wide_span_starts[ci];
        u32 span_rem = ctx->wide_span_starts[ci + 1u] - flat;
        u32 n = (end - flat) < span_rem ? (end - flat) : span_rem;
        if (ek_phys2d_store_impulses_w4(w, col->contact_sims.data, col->contact_sims.count,
                                    col->wide_constraints, local_start, n, &wc->hit_event_bits)) {
          wc->has_hit_events = true;
        }
        flat += n;
        ci++;
      }
    } break;
  }
}

static void ek_phys2d_run_overflow_stage(ek_phys2d_solve_ctx_t *ctx, u8 stage_type) {
  ek_phys2d_world_t *w = ctx->world;
  ek_phys2d_graph_color_t *ov = &w->graph.colors[EK_PHYS_OVERFLOW_COLOR];
  u32 jc = ov->joint_sims.count;
  u32 cc = ov->contact_sims.count;
  if (jc == 0u && cc == 0u) return;

  switch (stage_type) {
    case EK_PHYS2D_STAGE_PREPARE_JOINTS:
      for (u32 i = 0u; i < jc; i++) ek_phys2d_joint_prepare(w, &ov->joint_sims.data[i], ctx->h, ctx->inv_h);
      break;
    case EK_PHYS2D_STAGE_PREPARE_CONTACTS:
      if (cc > 0u) ek_phys2d_prepare_contacts_overflow(w, ov, ctx->states, ctx->contact_soft, ctx->static_soft, &ctx->any_restitution);
      break;
    case EK_PHYS2D_STAGE_WARM_START:
      for (u32 i = 0u; i < jc; i++) ek_phys2d_joint_warm_start(&ov->joint_sims.data[i], ctx->states);
      if (cc > 0u) ek_phys2d_warm_start_overflow(ov, ctx->states);
      break;
    case EK_PHYS2D_STAGE_SOLVE:
      for (u32 i = 0u; i < jc; i++) {
        if (ek_phys2d_joint_solve(w, &ov->joint_sims.data[i], ctx->states, ctx->h, ctx->inv_h, true, &w->workers[0].joint_state_bits)) {
          w->workers[0].has_joint_events = true;
        }
      }
      if (cc > 0u) ek_phys2d_push_overflow(ov, ctx->states, ctx->inv_h, w->contact_speed);
      break;
    case EK_PHYS2D_STAGE_RELAX:
      for (u32 i = 0u; i < jc; i++) ek_phys2d_joint_solve(w, &ov->joint_sims.data[i], ctx->states, ctx->h, ctx->inv_h, false, NULL);
      if (cc > 0u) ek_phys2d_solve_overflow(ov, ctx->states, ctx->inv_h);
      break;
    case EK_PHYS2D_STAGE_RESTITUTION:
      if (cc > 0u) ek_phys2d_apply_restitution_overflow(ov, ctx->states, ctx->inv_h, w->restitution_threshold, w->enable_restitution_propagation);
      break;
    case EK_PHYS2D_STAGE_STORE_IMPULSES:
      if (cc > 0u && ek_phys2d_store_overflow(w, ov, &w->workers[0].hit_event_bits)) {
        w->workers[0].has_hit_events = true;
      }
      break;
  }
}

// Single-threaded fast path (zero atomics!)
static void ek_phys2d_solve_serial(ek_phys2d_solve_ctx_t *ctx) {
  ek_phys2d_world_t *w = ctx->world;
  ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_PREPARE_JOINTS);
  for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
    ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
    for (u32 i = 0u; i < col->joint_sims.count; i++) {
      ek_phys2d_joint_prepare(w, &col->joint_sims.data[i], ctx->h, ctx->inv_h);
    }
  }

  ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_PREPARE_CONTACTS);
  for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
    ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
    if (col->wide_count > 0u) {
      ek_phys2d_prepare_contacts_w4(w, col->contact_sims.data, col->contact_sims.count,
                                col->wide_constraints, 0u, col->wide_count,
                                ctx->states, &ctx->any_restitution);
    }
  }

  for (u32 sub = 0u; sub < ctx->sub_steps; sub++) {
    ek_phys2d_integrate_velocities(ctx, 0u, ctx->awake_count);

    ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_WARM_START);
    for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
      ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
      for (u32 i = 0u; i < col->joint_sims.count; i++) ek_phys2d_joint_warm_start(&col->joint_sims.data[i], ctx->states);
      if (col->wide_count > 0u) ek_phys2d_warm_start_w4(col->wide_constraints, 0u, col->wide_count, ctx->states);
    }

    ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_SOLVE);
    for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
      ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
      for (u32 i = 0u; i < col->joint_sims.count; i++) {
        if (ek_phys2d_joint_solve(w, &col->joint_sims.data[i], ctx->states, ctx->h, ctx->inv_h, true, &w->workers[0].joint_state_bits)) {
          w->workers[0].has_joint_events = true;
        }
      }
      if (col->wide_count > 0u) ek_phys2d_push_contacts_w4(col->wide_constraints, 0u, col->wide_count, ctx->states, ctx->inv_h, w->contact_speed,
                                     ctx->contact_soft, ctx->static_soft);
    }

    ek_phys2d_integrate_positions(ctx, 0u, ctx->awake_count);

    ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_RELAX);
    for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
      ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
      for (u32 i = 0u; i < col->joint_sims.count; i++) {
        ek_phys2d_joint_solve(w, &col->joint_sims.data[i], ctx->states, ctx->h, ctx->inv_h, false, NULL);
      }
      if (col->wide_count > 0u) ek_phys2d_solve_contacts_w4(col->wide_constraints, 0u, col->wide_count, ctx->states, ctx->inv_h);
    }
  }

  if (w->restitution_iterations > 0u && sp_atomic_u32_load(&ctx->any_restitution, SP_ATOMIC_RELAXED) != 0u) {
    for (u32 ri = 0u; ri < w->restitution_iterations; ri++) {
      ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_RESTITUTION);
      for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
        ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
        if (col->wide_count > 0u) {
          ek_phys2d_apply_restitution_w4(col->wide_constraints, 0u, col->wide_count, ctx->states,
                                     ctx->inv_h, w->restitution_threshold, w->enable_restitution_propagation);
        }
      }
    }
  }

  ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_STORE_IMPULSES);
  for (u32 ci = 0u; ci < ctx->active_color_count; ci++) {
    ek_phys2d_graph_color_t *col = &w->graph.colors[ctx->active_colors[ci]];
    if (col->wide_count > 0u) {
      if (ek_phys2d_store_impulses_w4(w, col->contact_sims.data, col->contact_sims.count,
                                  col->wide_constraints, 0u, col->wide_count, &w->workers[0].hit_event_bits)) {
        w->workers[0].has_hit_events = true;
      }
    }
  }
}

// Bepu2-style lock-free multi-core solver worker (zero OS sleeps across all sub-steps & colors!)
static void ek_phys2d_exec_stage_parallel(ek_phys2d_solve_ctx_t *ctx, ek_phys2d_solver_stage_t *stage, u32 sync_idx, u32 worker_idx) {
  u32 n = stage->block_count;
  if (n == 0u) return;
  u32 start = (worker_idx * n) / ctx->worker_count;
  u32 completed = 0u;
  u32 prev_sync = sync_idx - 1u;

  u32 bi = start;
  for (u32 i = 0u; i < n; i++) {
    ek_phys_sync_block_t *sb = &stage->blocks[bi];
    if (sp_atomic_u32_load(&sb->sync_index, SP_ATOMIC_RELAXED) == prev_sync &&
        sp_atomic_u32_cas(&sb->sync_index, prev_sync, sync_idx, SP_ATOMIC_ACQ_REL)) {
      ek_phys2d_exec_block(ctx, sb->block, stage->type, worker_idx);
      completed++;
    }
    bi++;
    if (bi >= n) bi = 0u;
  }
  if (completed > 0u) {
    sp_atomic_u32_add(&stage->completion_count, completed, SP_ATOMIC_RELEASE);
  }
}

static void ek_phys2d_solver_worker(void *vctx, u64 item_idx) {
  ek_phys2d_solve_ctx_t *ctx = (ek_phys2d_solve_ctx_t *)vctx;
  u32 worker_idx = (u32)item_idx;

  // Worker 0 orchestrates transitions & serial overflow; all workers execute parallel blocks.
  if (worker_idx == 0u) {
    u32 stage_idx = 0u;
    // Stage 0: Prepare joints
    ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_PREPARE_JOINTS);
    if (ctx->stages[stage_idx].block_count > 0u) {
      sp_atomic_u32_store(&ctx->atomic_sync_bits, (1u << 16u) | stage_idx, SP_ATOMIC_RELEASE);
      ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[stage_idx], 1u, 0u);
      while (sp_atomic_u32_load(&ctx->stages[stage_idx].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[stage_idx].block_count) sp_spin_pause();
    }
    stage_idx++;

    // Stage 1: Prepare contacts
    ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_PREPARE_CONTACTS);
    if (ctx->stages[stage_idx].block_count > 0u) {
      sp_atomic_u32_store(&ctx->atomic_sync_bits, (1u << 16u) | stage_idx, SP_ATOMIC_RELEASE);
      ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[stage_idx], 1u, 0u);
      while (sp_atomic_u32_load(&ctx->stages[stage_idx].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[stage_idx].block_count) sp_spin_pause();
    }
    stage_idx++;

    u32 vel_stage = stage_idx++;
    u32 pos_stage = stage_idx++;
    u32 color_base = stage_idx;
    u32 ac = ctx->active_color_count;
    u32 store_stage = color_base + 4u * ac;

    for (u32 sub = 0u; sub < ctx->sub_steps; sub++) {
      u32 sync = sub + 1u;

      // Integrate velocities
      sp_atomic_u32_store(&ctx->stages[vel_stage].completion_count, 0u, SP_ATOMIC_RELAXED);
      sp_atomic_u32_store(&ctx->atomic_sync_bits, (sync << 16u) | vel_stage, SP_ATOMIC_RELEASE);
      ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[vel_stage], sync, 0u);
      while (sp_atomic_u32_load(&ctx->stages[vel_stage].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[vel_stage].block_count) sp_spin_pause();

      // Warm start: overflow + active colors
      ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_WARM_START);
      for (u32 c = 0u; c < ac; c++) {
        u32 si = color_base + c;
        if (ctx->stages[si].block_count == 0u) continue;
        sp_atomic_u32_store(&ctx->stages[si].completion_count, 0u, SP_ATOMIC_RELAXED);
        sp_atomic_u32_store(&ctx->atomic_sync_bits, (sync << 16u) | si, SP_ATOMIC_RELEASE);
        ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[si], sync, 0u);
        while (sp_atomic_u32_load(&ctx->stages[si].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[si].block_count) sp_spin_pause();
      }

      // Solve (push): overflow + active colors
      ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_SOLVE);
      for (u32 c = 0u; c < ac; c++) {
        u32 si = color_base + ac + c;
        if (ctx->stages[si].block_count == 0u) continue;
        sp_atomic_u32_store(&ctx->stages[si].completion_count, 0u, SP_ATOMIC_RELAXED);
        sp_atomic_u32_store(&ctx->atomic_sync_bits, (sync << 16u) | si, SP_ATOMIC_RELEASE);
        ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[si], sync, 0u);
        while (sp_atomic_u32_load(&ctx->stages[si].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[si].block_count) sp_spin_pause();
      }

      // Integrate positions
      sp_atomic_u32_store(&ctx->stages[pos_stage].completion_count, 0u, SP_ATOMIC_RELAXED);
      sp_atomic_u32_store(&ctx->atomic_sync_bits, (sync << 16u) | pos_stage, SP_ATOMIC_RELEASE);
      ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[pos_stage], sync, 0u);
      while (sp_atomic_u32_load(&ctx->stages[pos_stage].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[pos_stage].block_count) sp_spin_pause();

      // Relax (solve contacts + friction): overflow + active colors
      ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_RELAX);
      for (u32 c = 0u; c < ac; c++) {
        u32 si = color_base + 2u * ac + c;
        if (ctx->stages[si].block_count == 0u) continue;
        sp_atomic_u32_store(&ctx->stages[si].completion_count, 0u, SP_ATOMIC_RELAXED);
        sp_atomic_u32_store(&ctx->atomic_sync_bits, (sync << 16u) | si, SP_ATOMIC_RELEASE);
        ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[si], sync, 0u);
        while (sp_atomic_u32_load(&ctx->stages[si].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[si].block_count) sp_spin_pause();
      }
    }

    // Restitution pass
    if (ctx->world->restitution_iterations > 0u && sp_atomic_u32_load(&ctx->any_restitution, SP_ATOMIC_RELAXED) != 0u) {
      for (u32 ri = 0u; ri < ctx->world->restitution_iterations; ri++) {
        u32 sync = ri + 1u;
        ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_RESTITUTION);
        for (u32 c = 0u; c < ac; c++) {
          u32 si = color_base + 3u * ac + c;
          if (ctx->stages[si].block_count == 0u) continue;
          sp_atomic_u32_store(&ctx->stages[si].completion_count, 0u, SP_ATOMIC_RELAXED);
          sp_atomic_u32_store(&ctx->atomic_sync_bits, (sync << 16u) | si, SP_ATOMIC_RELEASE);
          ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[si], sync, 0u);
          while (sp_atomic_u32_load(&ctx->stages[si].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[si].block_count) sp_spin_pause();
        }
      }
    }

    // Store impulses
    ek_phys2d_run_overflow_stage(ctx, EK_PHYS2D_STAGE_STORE_IMPULSES);
    if (ctx->stages[store_stage].block_count > 0u) {
      sp_atomic_u32_store(&ctx->atomic_sync_bits, (1u << 16u) | store_stage, SP_ATOMIC_RELEASE);
      ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[store_stage], 1u, 0u);
      while (sp_atomic_u32_load(&ctx->stages[store_stage].completion_count, SP_ATOMIC_ACQUIRE) < ctx->stages[store_stage].block_count) sp_spin_pause();
    }

    // Done sentinel
    sp_atomic_u32_store(&ctx->atomic_sync_bits, 0xFFFFFFFFu, SP_ATOMIC_RELEASE);
    return;
  }

  // Helper workers: worker 1 runs deferred BVH rebuild concurrently with the solver if scheduled
  if (worker_idx == 1u && ctx->defer_tree_rebuild) {
    ek_phys2d_tree_rebuild(ctx->world->trees[EK_PHYS_DYNAMIC], false);
    ek_phys2d_tree_rebuild(ctx->world->trees[EK_PHYS_KINEMATIC], false);
  }

  // Helper workers spin on monotonic atomic_sync_bits until 0xFFFFFFFFu
  u32 last_bits = 0u;
  for (;;) {
    u32 bits = sp_atomic_u32_load(&ctx->atomic_sync_bits, SP_ATOMIC_ACQUIRE);
    if (bits == 0xFFFFFFFFu) break;
    if (bits == last_bits || bits == 0u) {
      sp_spin_pause();
      continue;
    }
    last_bits = bits;
    u32 sync = bits >> 16u;
    u32 si = bits & 0xFFFFu;
    ek_phys2d_exec_stage_parallel(ctx, &ctx->stages[si], sync, worker_idx);
  }
}

static u32 ek_phys2d_make_blocks(ek_phys_sync_block_t *out, u32 total, u32 min_size, u32 target_blocks, u8 blk_type, u8 color_idx) {
  if (total == 0u) return 0u;
  u32 blk_size = (total + target_blocks - 1u) / target_blocks;
  if (blk_size < min_size) blk_size = min_size;
  u32 count = 0u;
  for (u32 s = 0u; s < total; s += blk_size) {
    u32 n = (total - s) < blk_size ? (total - s) : blk_size;
    out[count].block = (ek_phys_solver_block_t){ .start_index = s, .count = (u16)n, .block_type = blk_type, .color_index = color_idx };
    sp_atomic_u32_store(&out[count].sync_index, 0u, SP_ATOMIC_RELAXED);
    count++;
  }
  return count;
}

// ---------------------------------------------------------------------------
// Phase C: Continuous Collision Detection

#define EK_PHYS2D_MAX_CONTINUOUS_SENSOR_HITS 8u
#define EK_PHYS2D_CCD_MAX_TOUCHING 32u

// A body's sweep over the step, relative to base.
static ek_phys2d_sweep_t ek_phys2d_relative_sweep(const ek_phys2d_body_sim_t *sim, ek_vec2_t base) {
  return (ek_phys2d_sweep_t){ sim->local_center, ek_vec2_sub(sim->center0, base), ek_vec2_sub(sim->center, base),
                          sim->rotation0, sim->transform.q };
}

typedef struct {
  ek_phys2d_world_t *world;
  ek_phys2d_body_sim_t *fast_sim;
  const ek_phys2d_shape_t *fast_shape;
  ek_vec2_t base;                  // the fast body's center0: the TOI runs relative to it, in float precision
  ek_vec2_t centroid1, centroid2;  // in the base frame
  ek_phys2d_aabb_t swept;          // the fast shape's tight box over the step, in the world
  ek_phys2d_sweep_t sweep;             // in the base frame
  // Dynamic continuous: every awake body's sim as finalize left it (its whole motion this step), by awake index; the
  // fast ones' real sims change while they are swept. NULL: the plain rule (bullets skipped, others at their end pose).
  const ek_phys2d_body_sim_t *deferred_sims;
  f32 fast_turn; // dynamic continuous: how far the fast body's rotation moves its farthest point
  // Dynamic continuous: the fast body is jointed to a dynamic body (a chain link, a bridge plank, a limb). It sweeps
  // against static bodies only: see ek_phys2d_ccd_query_cb.
  bool fast_jointed;
  // Carry (fast_jointed only): the free body hit first, when, and its sweep in the base frame
  s32 carry_target;
  f32 carry_fraction;
  ek_phys2d_sweep_t carry_sweep;
  // Dynamic continuous: shape pairs (fast shape, other) already touching on a non-static body. Their contacts hold
  // them this step, and their sweeps would start at a fraction of 0 and miss: skipped. Pairs past the cap are swept.
  s32 touching[EK_PHYS2D_CCD_MAX_TOUCHING][2];
  u32 touching_count;
  f32 fraction;
  // Dynamic continuous: the first hit is on an awake body whose motion this step is final (base frame: hit_sweep). The
  // fast body then rides it to the end of the step: see ek_phys2d_solve_continuous.
  bool hit_moving;
  ek_phys2d_sweep_t hit_sweep;
  ek_phys2d_sensor_hit_t sensor_hits[EK_PHYS2D_MAX_CONTINUOUS_SENSOR_HITS];
  f32 sensor_fractions[EK_PHYS2D_MAX_CONTINUOUS_SENSOR_HITS];
  u32 sensor_count;
} ek_phys2d_ccd_ctx_t;

// How far a rotation from q1 to q2 moves a point at distance r from the centre: the chord, r |q2 - q1|.
static f32 ek_phys2d_ccd_turn(ek_phys2d_rot_t q1, ek_phys2d_rot_t q2, f32 r) {
  f32 dc = q2.c - q1.c, ds = q2.s - q1.s;
  return r * ek_sqrtf(dc * dc + ds * ds);
}

// Jointed to a dynamic body (a chain link, a bridge plank, a limb)? Filter joints hold nothing; static and kinematic
// partners (a pivot, the mouse) don't move with this body's neighbours.
// Dynamic continuous: a fast jointed body's sweep hit a free body that moves slower (a bridge plank flung up into a
// ball resting on it). The jointed body keeps its motion (stopping it alone stretches its joints); the free body is
// carried with it from the impact instead. Applied serially after the sweeps, earliest impact first.
typedef struct {
  s32 target;      // the free body's awake index, or -1: no carry
  f32 fraction;    // when they met
  s32 by_body;     // the jointed body's id: ties
  ek_phys2d_transform_t transform; // the free body's transform at the end of the step, in the world
} ek_phys2d_ccd_carry_t;

static bool ek_phys2d_ccd_jointed(const ek_phys2d_world_t *w, const ek_phys2d_body_t *b) {
  s32 key = b->head_joint_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    const ek_phys2d_joint_t *j = &w->joints[key >> 1];
    s32 edge = key & 1;
    const ek_phys2d_body_t *other = &w->bodies[j->edges[edge ^ 1].body_id];
    if (j->type != EK_PHYS2D_JOINT_FILTER && j->set_index != EK_PHYS2D_SET_DISABLED && other->type == EK_PHYS_DYNAMIC) return true;
    key = j->edges[edge].next_key;
  }
  return false;
}

static bool ek_phys2d_ccd_is_touching(const ek_phys2d_ccd_ctx_t *ctx, s32 fast_shape_id, s32 shape_id) {
  for (u32 k = 0u; k < ctx->touching_count; k++) {
    if (ctx->touching[k][0] == fast_shape_id && ctx->touching[k][1] == shape_id) return true;
  }
  return false;
}

static bool ek_phys2d_ccd_query_cb(s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_ccd_ctx_t *ctx = (ek_phys2d_ccd_ctx_t *)vctx;
  ek_phys2d_world_t *w = ctx->world;
  const ek_phys2d_shape_t *fast_shape = ctx->fast_shape;
  ek_phys2d_body_sim_t *fast_sim = ctx->fast_sim;
  s32 shape_id = (s32)user_data;

  if (shape_id == fast_shape->id) return true;
  const ek_phys2d_shape_t *shape = &w->shapes[shape_id];
  if (shape->body_id == fast_shape->body_id) return true;

  bool is_sensor = shape->sensor_index != EK_PHYS2D_NULL_INDEX;
  if (is_sensor && (!shape->enable_sensor_events || !fast_shape->enable_sensor_events)) return true;
  if (!ek_phys_filter_match(fast_shape->filter, shape->filter)) return true;

  const ek_phys2d_body_t *body = &w->bodies[shape->body_id];
  const ek_phys2d_body_sim_t *body_sim = ek_phys2d_get_body_sim_const(w, body);
  // Only flags of other bodies are safe to read: the continuous solver writes body sim flags.
  bool carry = false;
  if (ctx->deferred_sims) {
    // A jointed body stopped at its time of impact is held back alone while its joint partners move the whole step:
    // the joints stretch and their correction adds energy (a whipped chain, a bridge plank under a pile). It stops
    // only at static bodies (the plain rule) and carries the free, slower ones it hits; fast free bodies sweep against
    // it themselves (ek_phys2d_ccd_carry_t).
    if (ctx->fast_jointed && body->type != EK_PHYS_STATIC && !is_sensor) {
      if (body->type != EK_PHYS_DYNAMIC || body->set_index != EK_PHYS2D_SET_AWAKE) return true;
      if ((ctx->deferred_sims[body->local_index].flags & EK_PHYS2D_BODY_SWEEPS_MOVING) || ek_phys2d_ccd_jointed(w, body)) return true;
      carry = true;
    }
    if (body->set_index == EK_PHYS2D_SET_AWAKE) {
      // Swept against its motion this step, as finalize left it: the result doesn't depend on the order of sweeps.
      body_sim = &ctx->deferred_sims[body->local_index];
      // Moving together: relative to each other they aren't fast, by the rule that makes a body fast against the
      // ground (it moves more than its safety factor times the smaller body's smallest extent). Their contact
      // handles them, as it does a slow body and a static one. Stopping such a pair instead (a ball rising on a
      // plank touches the ball beside it) leaves them behind whatever carries them, which then swallows them. Bodies
      // in a pile or a tumbler mostly go here.
      ek_vec2_t dc = ek_vec2_sub(ek_vec2_sub(ctx->fast_sim->center, ctx->fast_sim->center0),
                                 ek_vec2_sub(body_sim->center, body_sim->center0));
      f32 closing = ek_sqrtf(ek_phys2d_len_sq(dc)) + ctx->fast_turn +
                    ek_phys2d_ccd_turn(body_sim->rotation0, body_sim->transform.q, body_sim->max_extent);
      f32 slow = w->bodies[ctx->fast_sim->body_id].safety_factor * ek_phys_minf(ctx->fast_sim->min_extent, body_sim->min_extent);
      if (closing < ek_phys_maxf(slow, w->speculative_distance)) return true;
      // Already touching: its contact holds the pair this step (and the sweep would start at 0 and miss).
      if (ek_phys2d_ccd_is_touching(ctx, fast_shape->id, shape_id)) return true;
    } else if (!ek_phys2d_aabb_overlaps(ctx->swept, shape->aabb)) {
      return true; // static or asleep: the tree holds fat boxes, and this shape's own box is away from the sweep
    }
  } else if (body->flags & EK_PHYS2D_BODY_IS_BULLET) {
    return true;
  }

  const ek_phys2d_body_t *fast_body = &w->bodies[fast_sim->body_id];
  if (!ek_phys2d_should_bodies_collide(w, fast_body, body)) return true;

  if ((shape->enable_custom_filtering || fast_shape->enable_custom_filtering) && w->custom_filter_fn) {
    if (!w->custom_filter_fn(shape->handle, fast_shape->handle, w->custom_filter_ctx)) return true;
  }

  // Early out on fast parallel movement over a chain shape.
  if (shape->type == EK_PHYS2D_SHAPE_CHAIN_SEGMENT) {
    ek_phys2d_transform_t xf = { ek_vec2_sub(body_sim->transform.p, ctx->base), body_sim->transform.q };
    ek_vec2_t p1 = ek_phys2d_xform_point(xf, shape->chain_segment.segment.point1);
    ek_vec2_t p2 = ek_phys2d_xform_point(xf, shape->chain_segment.segment.point2);
    f32 length = 0.0f;
    ek_vec2_t e = ek_phys2d_len_and_norm(&length, ek_vec2_sub(p2, p1));
    if (length > w->linear_slop) {
      ek_vec2_t c1 = ctx->centroid1, c2 = ctx->centroid2;
      f32 separation1 = ek_phys2d_cross(ek_vec2_sub(c1, p1), e);
      f32 separation2 = ek_phys2d_cross(ek_vec2_sub(c2, p1), e);
      f32 core_distance = EK_PHYS2D_CORE_FRACTION * fast_sim->min_extent;

      // Consider if the center is over the chain segment by a convex vertex.
      bool behind = separation1 < 0.0f;
      if (behind) {
        const f32 convex_tol = 0.01f;
        ek_vec2_t g1 = ek_phys2d_xform_point(xf, shape->chain_segment.ghost1);
        ek_vec2_t g2 = ek_phys2d_xform_point(xf, shape->chain_segment.ghost2);
        ek_vec2_t e0 = ek_phys2d_normalize(ek_vec2_sub(p1, g1));
        ek_vec2_t e2 = ek_phys2d_normalize(ek_vec2_sub(g2, p2));
        if (ek_phys2d_cross(e0, e) >= convex_tol && ek_phys2d_cross(ek_vec2_sub(c1, p1), e0) >= 0.0f) behind = false;
        if (ek_phys2d_cross(e, e2) >= convex_tol && ek_phys2d_cross(ek_vec2_sub(c1, p2), e2) >= 0.0f) behind = false;
      }
      if (behind || (separation1 - separation2 < core_distance && separation2 > core_distance)) {
        return true; // minimal clipping
      }
    }
  }

  ek_phys2d_toi_input_t input = {
    .proxy_a = ek_phys2d_shape_make_proxy(shape),
    .proxy_b = ek_phys2d_shape_make_proxy(fast_shape),
    .sweep_a = ek_phys2d_relative_sweep(body_sim, ctx->base),
    .sweep_b = ctx->sweep,
    .max_fraction = ctx->fraction,
  };
  ek_phys2d_toi_output_t output = ek_phys2d_time_of_impact(&input, w->linear_slop);

  if (carry) {
    if (0.0f < output.fraction && output.fraction < ctx->carry_fraction) {
      ctx->carry_target = body->local_index;
      ctx->carry_fraction = output.fraction;
      ctx->carry_sweep = input.sweep_a;
    }
    return true;
  }

  if (is_sensor) {
    // Only accept a sensor hit that is sooner than the current solid hit.
    if (output.fraction <= ctx->fraction && ctx->sensor_count < EK_PHYS2D_MAX_CONTINUOUS_SENSOR_HITS) {
      u32 index = ctx->sensor_count++;
      ctx->sensor_hits[index] = (ek_phys2d_sensor_hit_t){ .sensor_shape_id = shape->id, .visitor_shape_id = fast_shape->id };
      ctx->sensor_fractions[index] = output.fraction;
    }
    return true;
  }

  f32 hit_fraction = ctx->fraction;
  bool did_hit = false;
  if (0.0f < output.fraction && output.fraction < ctx->fraction) {
    hit_fraction = output.fraction;
    did_hit = true;
  }

  if (!did_hit && output.fraction == 0.0f &&
      (fast_shape->type == EK_PHYS2D_SHAPE_POLYGON || fast_shape->type == EK_PHYS2D_SHAPE_CAPSULE)) {
    // Shrink the shape.
    ek_vec2_t centroid = fast_shape->local_centroid;
    f32 min_ext = 0.0f, max_ext = 0.0f;
    ek_phys2d_shape_compute_extent(fast_shape, centroid, &min_ext, &max_ext);
    f32 inset = 0.5f * min_ext;
    ek_vec2_t core_vertices[EK_PHYS2D_MAX_POLY_VERTS];
    ek_phys2d_toi_input_t core_input = input;
    if (fast_shape->type == EK_PHYS2D_SHAPE_CAPSULE) {
      const ek_phys2d_capsule_t *capsule = &fast_shape->capsule;
      core_input.proxy_b = ek_phys2d_make_proxy(&capsule->center1, 2u, ek_phys_maxf(capsule->radius - inset, 0.0f));
    } else {
      const ek_phys2d_polygon_t *polygon = &fast_shape->polygon;
      u32 count = polygon->count;
      if (inset <= polygon->radius) {
        core_input.proxy_b = ek_phys2d_make_proxy(polygon->vertices, count, polygon->radius - inset);
      } else {
        f32 offset = inset - polygon->radius;
        for (u32 k = 0u; k < count; k++) {
          ek_vec2_t n0 = polygon->normals[k > 0u ? k - 1u : count - 1u];
          ek_vec2_t n1 = polygon->normals[k];
          f32 scale = offset / (1.0f + ek_vec2_dot(n0, n1));
          core_vertices[k] = ek_phys2d_mul_sub(polygon->vertices[k], scale, ek_vec2_add(n0, n1));
        }
        core_input.proxy_b = ek_phys2d_make_proxy(core_vertices, count, 0.0f);
      }
    }
    ek_phys2d_toi_output_t core_output = ek_phys2d_time_of_impact(&core_input, w->linear_slop);
    if (0.0f < core_output.fraction && core_output.fraction < ctx->fraction) {
      output = core_output;
      hit_fraction = core_output.fraction;
      did_hit = true;
    }
  }

  if (!did_hit && output.fraction == 0.0f) {
    // Fall back to the TOI of a small circle around the fast shape's centroid.
    ek_vec2_t centroid = fast_shape->local_centroid;
    f32 min_ext = 0.0f, max_ext = 0.0f;
    ek_phys2d_shape_compute_extent(fast_shape, centroid, &min_ext, &max_ext);
    input.proxy_b = ek_phys2d_make_proxy(&centroid, 1u, EK_PHYS2D_CORE_FRACTION * min_ext);
    output = ek_phys2d_time_of_impact(&input, w->linear_slop);
    if (0.0f < output.fraction && output.fraction < ctx->fraction) {
      hit_fraction = output.fraction;
      did_hit = true;
    }
  }

  if (did_hit && (shape->enable_pre_solve_events || fast_shape->enable_pre_solve_events) && w->pre_continuous_fn) {
    // The TOI runs in the base frame: lift the hit point back to the world for the callback.
    did_hit = w->pre_continuous_fn(shape->handle, fast_shape->handle, ek_vec2_add(ctx->base, output.point), output.normal, hit_fraction,
                                   w->pre_continuous_ctx);
  }

  if (did_hit) {
    ctx->fraction = hit_fraction;
    // Ridden only if its motion is final: a body that sweeps against moving ones may stop short too (two fast bodies
    // meeting head on both stop where they met).
    ctx->hit_moving = ctx->deferred_sims && body->set_index == EK_PHYS2D_SET_AWAKE && !(body_sim->flags & EK_PHYS2D_BODY_SWEEPS_MOVING);
    ctx->hit_sweep = input.sweep_a;
  }
  return true;
}

// Continuous collision of a fast body against static bodies. Deferred bodies (bullets, or every fast body with dynamic
// continuous) run after finalize and also sweep against kinematic and dynamic bodies: bullets skip other bullets;
// dynamic continuous sweeps against the other deferred bodies' snapshots (deferred_sims).
static void ek_phys2d_solve_continuous(ek_phys2d_world_t *w, ek_phys2d_body_sim_t *sim, ek_phys2d_body_state_t *st, f32 dt,
                                   bool deferred, const ek_phys2d_body_sim_t *deferred_sims,
                                   ek_phys2d_sensor_hit_t *sensor_hits, sp_atomic_u32_t *sensor_hit_count, u32 sensor_hit_cap,
                                   ek_phys2d_ccd_carry_t *carry_out) {
  ek_phys2d_body_t *fast_body = &w->bodies[sim->body_id];
  // Re-center the sweep on the fast body so the TOI and the swept query stay in float precision.
  ek_vec2_t base = sim->center0;
  ek_phys2d_sweep_t sweep = ek_phys2d_relative_sweep(sim, base);
  ek_phys2d_transform_t xf1 = { ek_vec2_sub(sweep.c1, ek_phys2d_rot_vec(sweep.q1, sweep.local_center)), sweep.q1 };
  ek_phys2d_transform_t xf2 = { ek_vec2_sub(sweep.c2, ek_phys2d_rot_vec(sweep.q2, sweep.local_center)), sweep.q2 };
  f32 spec = w->speculative_distance;

  ek_phys2d_ccd_ctx_t ctx = { .world = w, .fast_sim = sim, .base = base, .sweep = sweep, .deferred_sims = deferred_sims,
                              .fraction = 1.0f, .carry_target = -1, .carry_fraction = 1.0f };
  if (carry_out) carry_out->target = -1;
  if (deferred_sims) {
    ctx.fast_turn = ek_phys2d_ccd_turn(sweep.q1, sweep.q2, sim->max_extent);
    ctx.fast_jointed = !(deferred_sims[fast_body->local_index].flags & EK_PHYS2D_BODY_SWEEPS_MOVING);
    // Contacts are only read here: their touching flags changed before the solve.
    s32 key = fast_body->head_contact_key;
    while (key != EK_PHYS2D_NULL_INDEX && ctx.touching_count < EK_PHYS2D_CCD_MAX_TOUCHING) {
      const ek_phys2d_contact_t *c = &w->contacts[key >> 1];
      s32 edge = key & 1;
      if (c->flags & EK_PHYS2D_CONTACT_TOUCHING) {
        s32 own = edge == 0 ? c->shape_id_a : c->shape_id_b;
        s32 other = edge == 0 ? c->shape_id_b : c->shape_id_a;
        ctx.touching[ctx.touching_count][0] = own;
        ctx.touching[ctx.touching_count][1] = other;
        ctx.touching_count++;
      }
      key = c->edges[edge].next_key;
    }
  }

  s32 sid = fast_body->head_shape_id;
  while (sid != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_shape_t *fast_shape = &w->shapes[sid];
    sid = fast_shape->next_shape_id;

    ctx.fast_shape = fast_shape;
    ctx.centroid1 = ek_phys2d_xform_point(xf1, fast_shape->local_centroid);
    ctx.centroid2 = ek_phys2d_xform_point(xf2, fast_shape->local_centroid);

    ek_phys2d_aabb_t box1 = fast_shape->aabb;
    // Tight (no speculative distance), computed near the origin and lifted to the world.
    ek_phys2d_aabb_t box2 = ek_phys2d_shape_compute_aabb(fast_shape, xf2);
    box2 = (ek_phys2d_aabb_t){ ek_vec2_add(base, box2.lower), ek_vec2_add(base, box2.upper) };
    // Store this to avoid double computation in the case there is no impact event.
    fast_shape->aabb = box2;

    // No continuous collision for sensors (but they still need the updated bounds).
    if (fast_shape->sensor_index != EK_PHYS2D_NULL_INDEX) continue;

    ek_phys2d_aabb_t swept = ek_phys2d_aabb_union(box1, box2);
    ctx.swept = swept;
    ek_phys2d_tree_query(w->trees[EK_PHYS_STATIC], swept, ~0ull, ek_phys2d_ccd_query_cb, &ctx);
    if (deferred) {
      ek_phys2d_tree_query(w->trees[EK_PHYS_KINEMATIC], swept, ~0ull, ek_phys2d_ccd_query_cb, &ctx);
      ek_phys2d_tree_query(w->trees[EK_PHYS_DYNAMIC], swept, ~0ull, ek_phys2d_ccd_query_cb, &ctx);
    }
  }

  if (ctx.fraction < 1.0f) {
    // Handle the time of impact event.
    ek_phys2d_rot_t q = ek_phys2d_rot_nlerp(sweep.q1, sweep.q2, ctx.fraction);
    ek_vec2_t c = ek_phys2d_lerp(sweep.c1, sweep.c2, ctx.fraction);
    ek_vec2_t origin = ek_vec2_sub(c, ek_phys2d_rot_vec(q, sweep.local_center));
    if (ctx.hit_moving) {
      // The body it hit moves on after the impact. Left where they met, this body would end the step a gap away from
      // it, with no contact to take its speed, and chase it step after step (a ball on a swinging bridge). It rides
      // that body to the end of the step instead, keeping their pose at the impact; next step's contact settles them.
      ek_phys2d_transform_t other_t = ek_phys2d_get_sweep_transform(&ctx.hit_sweep, ctx.fraction);
      ek_phys2d_transform_t other_1 = ek_phys2d_get_sweep_transform(&ctx.hit_sweep, 1.0f);
      ek_phys2d_transform_t xf = ek_phys2d_xform_mul(other_1, ek_phys2d_xform_inv_mul(other_t, (ek_phys2d_transform_t){ origin, q }));
      origin = xf.p;
      q = xf.q;
      c = ek_phys2d_xform_point(xf, sweep.local_center);
    }

    // Advance the body, lifting the base frame result back to the world.
    sim->transform = (ek_phys2d_transform_t){ ek_vec2_add(base, origin), q };
    sim->center = ek_vec2_add(base, c);
    sim->rotation0 = q;
    sim->center0 = sim->center;
    sim->flags |= EK_PHYS2D_BODY_HAD_TOI;

    // Time loss means a lost gravity contribution. Other forces and torques are ignored for now.
    f32 time_loss = (1.0f - ctx.fraction) * dt;
    st->linear_velocity.x -= time_loss * sim->gravity_scale * w->gravity.x;
    st->linear_velocity.y -= time_loss * sim->gravity_scale * w->gravity.y;

    // Prepare AABBs for the broad-phase: recompute them at the interpolated transform.
    sid = fast_body->head_shape_id;
    while (sid != EK_PHYS2D_NULL_INDEX) {
      ek_phys2d_shape_t *shape = &w->shapes[sid];
      shape->aabb = ek_phys2d_shape_compute_fat_aabb(shape, sim->transform, spec);
      if (!ek_phys2d_aabb_contains(w->fat_aabbs[sid], shape->aabb)) {
        f32 m = shape->aabb_margin;
        ek_phys2d_aabb_t fat = { { shape->aabb.lower.x - m, shape->aabb.lower.y - m }, { shape->aabb.upper.x + m, shape->aabb.upper.y + m } };
        w->fat_aabbs[sid] = fat;
        // Regular bodies mark the hierarchy as enlarged with atomics; bullets are enlarged at a later stage.
        if (!deferred) {
          if (shape->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_tree_mark_moved_atomic(w->trees[fast_body->type], shape->proxy_key >> 2, fat);
        } else {
          sim->flags |= EK_PHYS2D_BODY_ENLARGE_BULLET_BOUNDS;
        }
      }
      sid = shape->next_shape_id;
    }
  } else {
    // No time of impact event: advance the body.
    sim->rotation0 = sim->transform.q;
    sim->center0 = sim->center;
    sid = fast_body->head_shape_id;
    while (sid != EK_PHYS2D_NULL_INDEX) {
      ek_phys2d_shape_t *shape = &w->shapes[sid];
      // shape->aabb is still valid from above
      if (!ek_phys2d_aabb_contains(w->fat_aabbs[sid], shape->aabb)) {
        f32 m = shape->aabb_margin;
        ek_phys2d_aabb_t fat = { { shape->aabb.lower.x - m, shape->aabb.lower.y - m }, { shape->aabb.upper.x + m, shape->aabb.upper.y + m } };
        w->fat_aabbs[sid] = fat;
        if (!deferred) {
          if (shape->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_tree_mark_moved_atomic(w->trees[fast_body->type], shape->proxy_key >> 2, fat);
        } else {
          sim->flags |= EK_PHYS2D_BODY_ENLARGE_BULLET_BOUNDS;
        }
      }
      sid = shape->next_shape_id;
    }
  }

  if (carry_out && ctx.carry_target >= 0 && ctx.carry_fraction < ctx.fraction) {
    // The free body keeps its pose relative to this one from their impact to the end of the step:
    // X_free(1) = X_this(end) * inv(X_this(t)) * X_free(t), in the base frame, then lifted to the world.
    ek_phys2d_transform_t this_t = ek_phys2d_get_sweep_transform(&sweep, ctx.carry_fraction);
    ek_phys2d_transform_t this_end = { ek_vec2_sub(sim->transform.p, base), sim->transform.q };
    ek_phys2d_transform_t free_t = ek_phys2d_get_sweep_transform(&ctx.carry_sweep, ctx.carry_fraction);
    ek_phys2d_transform_t xf = ek_phys2d_xform_mul(this_end, ek_phys2d_xform_inv_mul(this_t, free_t));
    *carry_out = (ek_phys2d_ccd_carry_t){ .target = ctx.carry_target, .fraction = ctx.carry_fraction, .by_body = sim->body_id,
                                          .transform = { ek_vec2_add(base, xf.p), xf.q } };
  }

  // Sensor hits, skipping any that occurred after a solid hit.
  for (u32 k = 0u; k < ctx.sensor_count; k++) {
    if (ctx.sensor_fractions[k] < ctx.fraction && sensor_hits && sensor_hit_count) {
      u32 slot = sp_atomic_u32_add(sensor_hit_count, 1u, SP_ATOMIC_RELAXED);
      if (slot < sensor_hit_cap) sensor_hits[slot] = ctx.sensor_hits[k];
    }
  }
}

// ---------------------------------------------------------------------------
// Phase D: Wide Finalize Bodies & Parallel Bullet CCD

typedef struct {
  ek_phys2d_world_t *world;
  ek_phys2d_body_sim_t *sims;
  ek_phys2d_body_state_t *states;
  ek_phys2d_body_move_event_t *move_events;
  u32 awake_count;
  f32 dt, inv_dt;
  s32 *bullet_bodies;
  sp_atomic_u32_t bullet_count;
  ek_phys2d_body_sim_t *deferred_sims; // dynamic continuous: every awake sim by awake index, before its sweep; else NULL
  ek_phys2d_ccd_carry_t *carries;      // dynamic continuous: one per bullet body (by bullet index); else NULL
  ek_phys2d_sensor_hit_t *sensor_hits;
  sp_atomic_u32_t sensor_hit_count;
  u32 sensor_hit_cap;
  u32 worker_count;
} ek_phys2d_finalize_ctx_t;

static void ek_phys2d_finalize_worker(void *vctx, u64 chunk_idx) {
  ek_phys2d_finalize_ctx_t *ctx = (ek_phys2d_finalize_ctx_t *)vctx;
  ek_phys2d_world_t *w = ctx->world;
  u32 worker_idx = ctx->worker_count > 1u ? ek_lane_idx() : 0u; // < worker_count: ek_phys2d_world_step checks
  ek_phys2d_worker_ctx_t *wc = &w->workers[worker_idx];

  u32 start = (u32)(chunk_idx * 64u);
  u32 end = start + 64u;
  if (end > ctx->awake_count) end = ctx->awake_count;

  for (u32 i = start; i < end; i++) {
    ek_phys2d_body_sim_t *sim = &ctx->sims[i];
    ek_phys2d_body_state_t *st = &ctx->states[i];
    ek_phys2d_body_t *b = &w->bodies[sim->body_id];

    ek_vec2_t v = st->linear_velocity;
    f32 wv = st->angular_velocity;

    sim->center = ek_vec2_add(sim->center, st->delta_position);
    sim->transform.q = ek_phys2d_rot_normalize(ek_phys2d_rot_mul(st->delta_rotation, sim->transform.q));

    // Use the velocity of the farthest point on the body to account for rotation.
    f32 max_velocity = ek_vec2_length(v) + ek_absf(wv) * sim->max_extent;
    // Sleep needs to observe position correction as well as true velocity.
    f32 max_delta_position = ek_vec2_length(st->delta_position) + ek_absf(st->delta_rotation.s) * sim->max_extent;
    // Position correction is not as important for sleep as true velocity.
    const f32 position_sleep_factor = 0.5f;
    f32 sleep_velocity = ek_phys_maxf(max_velocity, position_sleep_factor * ctx->inv_dt * max_delta_position);

    st->delta_position = (ek_vec2_t){ 0.0f, 0.0f };
    st->delta_rotation = EK_PHYS2D_ROT_IDENTITY;
    sim->transform.p = ek_vec2_sub(sim->center, ek_phys2d_rot_vec(sim->transform.q, sim->local_center));

    b->body_move_index = (s32)i;
    ctx->move_events[i] = (ek_phys2d_body_move_event_t){
      .transform = sim->transform,
      .body = b->handle,
      .user_data = b->user_data,
      .fell_asleep = false,
    };

    sim->force = (ek_vec2_t){ 0.0f, 0.0f };
    sim->torque = 0.0f;

    // Clear the transient flags (fast, speed capped, had TOI), set again below.
    b->flags &= ~(u32)EK_PHYS2D_BODY_TRANSIENT_FLAGS;
    sim->flags &= ~(u32)(EK_PHYS2D_BODY_IS_FAST | EK_PHYS2D_BODY_TRANSIENT_FLAGS);
    b->flags |= (st->flags & EK_PHYS2D_BODY_IS_SPEED_CAPPED);
    st->flags &= ~(u32)EK_PHYS2D_BODY_TRANSIENT_FLAGS;

    // Dynamic continuous sweeps against every awake body's motion this step (its start is overwritten below).
    if (ctx->deferred_sims) ctx->deferred_sims[i] = *sim;

    if (!w->enable_sleep || !(b->flags & EK_PHYS2D_BODY_ENABLE_SLEEP) || sleep_velocity > b->sleep_threshold) {
      // Body is not sleepy.
      b->sleep_time = 0.0f;
      f32 max_motion = ek_phys_maxf(max_delta_position, max_velocity * ctx->dt);
      if (b->type == EK_PHYS_DYNAMIC && w->enable_continuous && max_motion > b->safety_factor * sim->min_extent) {
        // Used for debug draw and contact recycling.
        sim->flags |= EK_PHYS2D_BODY_IS_FAST;
        if (ctx->deferred_sims && !ek_phys2d_ccd_jointed(w, b)) ctx->deferred_sims[i].flags |= EK_PHYS2D_BODY_SWEEPS_MOVING;
        if ((sim->flags & EK_PHYS2D_BODY_IS_BULLET) || ctx->deferred_sims) {
          // Bullets go later, after the refit, against the final positions of everything else.
          u32 bi = sp_atomic_u32_add(&ctx->bullet_count, 1u, SP_ATOMIC_RELAXED);
          ctx->bullet_bodies[bi] = (s32)i;
        } else {
          ek_phys2d_solve_continuous(w, sim, st, ctx->dt, false, NULL, ctx->sensor_hits, &ctx->sensor_hit_count,
                                     ctx->sensor_hit_cap, NULL);
          ctx->move_events[i].transform = sim->transform;
        }
      } else {
        // Body is safe to advance.
        sim->center0 = sim->center;
        sim->rotation0 = sim->transform.q;
      }
    } else {
      // Body is safe to advance and is falling asleep.
      sim->center0 = sim->center;
      sim->rotation0 = sim->transform.q;
      b->sleep_time += ctx->dt;
    }

    // Any single body in an island can keep it awake.
    if (b->island_id != EK_PHYS2D_NULL_INDEX) {
      if (b->sleep_time < EK_PHYS2D_TIME_TO_SLEEP) {
        ek_phys_bitset_set(&wc->awake_island_bits, (u32)b->island_id);
      } else if (w->islands[b->island_id].constraint_remove_count > 0u) {
        // Body wants to sleep but its island needs splitting first: track the sleepiest candidate, ties broken by
        // island id (the cross-worker reduction breaks them the same way).
        if (b->sleep_time > wc->split_sleep_time ||
            (b->sleep_time == wc->split_sleep_time && b->island_id > wc->split_island_id)) {
          wc->split_island_id = b->island_id;
          wc->split_sleep_time = b->sleep_time;
        }
      }
    }

    // Update shape AABBs. Fast non-bullets were updated by the continuous solve; fast bullets are updated later.
    if (!(sim->flags & EK_PHYS2D_BODY_IS_FAST)) {
      f32 spec = w->speculative_distance;
      s32 sid = b->head_shape_id;
      while (sid != EK_PHYS2D_NULL_INDEX) {
        ek_phys2d_shape_t *s = &w->shapes[sid];
        s->aabb = ek_phys2d_shape_compute_fat_aabb(s, sim->transform, spec);
        if (!ek_phys2d_aabb_contains(w->fat_aabbs[sid], s->aabb)) {
          f32 m = s->aabb_margin;
          ek_phys2d_aabb_t fat = { { s->aabb.lower.x - m, s->aabb.lower.y - m }, { s->aabb.upper.x + m, s->aabb.upper.y + m } };
          w->fat_aabbs[sid] = fat;
          if (s->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_tree_mark_moved_atomic(w->trees[b->type], s->proxy_key >> 2, fat);
        }
        sid = s->next_shape_id;
      }
    }
  }
}

static void ek_phys2d_bullet_worker(void *vctx, u64 idx) {
  ek_phys2d_finalize_ctx_t *ctx = (ek_phys2d_finalize_ctx_t *)vctx;
  ek_phys2d_world_t *w = ctx->world;
  u32 worker_idx = ctx->worker_count > 1u ? ek_lane_idx() : 0u; // < worker_count: ek_phys2d_world_step checks
  s32 local = ctx->bullet_bodies[idx];
  ek_phys2d_body_sim_t *sim = &ctx->sims[local];
  ek_phys2d_body_state_t *st = &ctx->states[local];
  (void)worker_idx;
  ek_phys2d_solve_continuous(w, sim, st, ctx->dt, true, ctx->deferred_sims, ctx->sensor_hits, &ctx->sensor_hit_count,
                             ctx->sensor_hit_cap, ctx->carries ? &ctx->carries[idx] : NULL);
  ctx->move_events[local].transform = sim->transform;
}

// ---------------------------------------------------------------------------
// Master Step Pipeline

#ifndef EK_PHYS2D_PROF_NOW
  #define EK_PHYS2D_PROF_NOW(w) ((w)->clock_ns ? (f64)(w)->clock_ns() * 1.0e-6 : 0.0)
#endif

static const u8 ek_phys2d_color_phase_types[4] = {
  EK_PHYS2D_STAGE_WARM_START,
  EK_PHYS2D_STAGE_SOLVE,
  EK_PHYS2D_STAGE_RELAX,
  EK_PHYS2D_STAGE_RESTITUTION,
};

void ek_phys2d_step_solve_and_finalize(ek_phys2d_world_t *w, f32 dt, u32 sub_steps, ek_arena_t *scratch, u32 worker_count) {
  f64 t_step0 = EK_PHYS2D_PROF_NOW(w);
  w->profile = (ek_phys_profile_t){ 0 };
  if (worker_count > w->max_workers) worker_count = w->max_workers;
  if (worker_count == 0u) worker_count = 1u;
  if (sub_steps == 0u) sub_steps = 1u;

  // Clear per-step events (end events keep previous buffer while new buffer clears)
  w->body_move_events.count = 0u;
  w->contact_begin_events.count = 0u;
  w->contact_hit_events.count = 0u;
  w->sensor_begin_events.count = 0u;
  w->joint_events.count = 0u;

  u32 c_used = w->contact_pool.used_slots;
  u32 j_used = w->joint_pool.used_slots;
  u32 i_used = w->island_pool.used_slots;
  for (u32 i = 0u; i < worker_count; i++) {
    if (c_used > 0u) {
      ek_phys_bitset_clear_prefix(&w->workers[i].contact_state_bits, c_used);
      if (w->workers[i].has_hit_events) ek_phys_bitset_clear_prefix(&w->workers[i].hit_event_bits, c_used);
    }
    if (j_used > 0u && w->workers[i].has_joint_events) {
      ek_phys_bitset_clear_prefix(&w->workers[i].joint_state_bits, j_used);
    }
    if (i_used > 0u) ek_phys_bitset_clear_prefix(&w->workers[i].awake_island_bits, i_used);
    w->workers[i].has_hit_events = false;
    w->workers[i].has_joint_events = false;
    w->workers[i].split_sleep_time = -1.0f;
    w->workers[i].split_island_id = EK_PHYS2D_NULL_INDEX;
  }

  // 1. Broad-phase pair discovery + tree rebuilds
  f64 t_bp0 = EK_PHYS2D_PROF_NOW(w);
  ek_phys2d_bp_find_new_pairs(w, scratch, worker_count);
  w->profile.pairs_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_bp0);

  // 2. Wide narrow-phase collide across all 24 graph colors + awake non-touching
  f64 t_col0 = EK_PHYS2D_PROF_NOW(w);
  ek_phys2d_collide_ctx_t cctx = { .world = w, .worker_count = worker_count };
  u32 flat = 0u;
  for (u32 c = 0u; c < EK_PHYS_GRAPH_COLORS; c++) {
    u32 cnt = w->graph.colors[c].contact_sims.count;
    if (cnt > 0u) {
      cctx.spans[cctx.span_count++] = (ek_phys2d_collide_span_t){ flat, cnt, w->graph.colors[c].contact_sims.data };
      flat += cnt;
    }
  }
  {
    u32 cnt = w->solver_sets[EK_PHYS2D_SET_AWAKE].contact_sims.count;
    if (cnt > 0u) {
      cctx.spans[cctx.span_count++] = (ek_phys2d_collide_span_t){ flat, cnt, w->solver_sets[EK_PHYS2D_SET_AWAKE].contact_sims.data };
      flat += cnt;
    }
  }
  bool need_rebuild = ek_phys2d_tree_needs_rebuild(w->trees[EK_PHYS_DYNAMIC]) ||
                      ek_phys2d_tree_needs_rebuild(w->trees[EK_PHYS_KINEMATIC]);
  bool defer_rebuild = need_rebuild && flat < 256u && dt > 0.0f &&
                       w->solver_sets[EK_PHYS2D_SET_AWAKE].body_sims.count > 0u &&
                       worker_count > 1u && ek_lane_can_assist();
  bool rebuild_in_collide = need_rebuild && !defer_rebuild;
  cctx.total_contacts = flat;
  cctx.rebuild_trees = rebuild_in_collide;
  if (flat > 0u || rebuild_in_collide) {
    u32 chunks = (flat + 63u) / 64u + (rebuild_in_collide ? 1u : 0u);
    if (worker_count > 1u && chunks > 1u && ek_lane_can_assist()) {
      ek_lane_assist(ek_phys2d_collide_worker, &cctx, chunks);
    } else {
      for (u32 ch = 0u; ch < chunks; ch++) ek_phys2d_collide_worker(&cctx, ch);
    }
  }

  // 3. Serial end_collide (touch/disjoint transitions, begin/end events, island link/unlink, graph add/remove)
  ek_phys2d_end_collide(w, worker_count);
  w->profile.collide_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_col0);

  // 4. Periodic island split (1 candidate island per step)
  if (w->split_island_id != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_island_split(w, w->split_island_id, scratch);
    w->split_island_id = EK_PHYS2D_NULL_INDEX;
  }

  ek_phys2d_solver_set_t *awake = &w->solver_sets[EK_PHYS2D_SET_AWAKE];
  u32 awake_count = awake->body_sims.count;

  // Step timing: inv_h = sub_steps * inv_dt (not 1 / h), kept for force readback.
  w->inv_dt0 = dt > 0.0f ? (1.0f / dt) : 0.0f;
  w->inv_h0 = (f32)sub_steps * w->inv_dt0;

  if (dt > 0.0f && awake_count > 0u) {
    f64 t_solve_all0 = EK_PHYS2D_PROF_NOW(w);
    ek_temp_t stmp = ek_temp_begin(scratch);
    f32 inv_dt = 1.0f / dt;
    f32 h = dt / (f32)sub_steps;
    f32 inv_h = (f32)sub_steps * inv_dt;

    f32 contact_hz = ek_phys_minf(w->contact_hertz, 0.125f * inv_h);
    ek_phys_softness_t contact_soft = ek_phys_make_soft(contact_hz, w->contact_damping_ratio, h);
    ek_phys_softness_t static_soft  = ek_phys_make_soft(2.0f * contact_hz, w->contact_damping_ratio, h);

    ek_phys2d_solve_ctx_t sctx = {
      .world = w,
      .sims = awake->body_sims.data,
      .states = awake->body_states.data,
      .awake_count = awake_count,
      .dt = dt, .inv_dt = inv_dt, .h = h, .inv_h = inv_h,
      .sub_steps = sub_steps,
      .contact_soft = contact_soft,
      .static_soft = static_soft,
      .worker_count = worker_count,
      .defer_tree_rebuild = defer_rebuild,
    };

    // Count active parallel colors (0..22) and allocate wide constraint blocks in step scratch
    u32 total_wide = 0u, total_joints = 0u;
    for (u32 c = 0u; c < EK_PHYS_OVERFLOW_COLOR; c++) {
      ek_phys2d_graph_color_t *col = &w->graph.colors[c];
      u32 cc = col->contact_sims.count;
      u32 jc = col->joint_sims.count;
      col->wide_count = (cc + EK_PHYS_SIMD_WIDTH - 1u) / EK_PHYS_SIMD_WIDTH;
      if (cc > 0u || jc > 0u) {
        u32 ai = sctx.active_color_count++;
        sctx.active_colors[ai] = (u8)c;
        sctx.wide_span_starts[ai] = total_wide;
        sctx.joint_span_starts[ai] = total_joints;
        total_wide += col->wide_count;
        total_joints += jc;
      }
    }
    sctx.wide_span_starts[sctx.active_color_count] = total_wide;
    sctx.joint_span_starts[sctx.active_color_count] = total_joints;
    sctx.total_wide = total_wide;
    sctx.total_joints = total_joints;

    if (total_wide > 0u) {
      ek_phys2d_contact_w4_t *wide_buf = (ek_phys2d_contact_w4_t *)ek_arena_push_no_zero(scratch, (u64)total_wide * sizeof(ek_phys2d_contact_w4_t), 64u);
      for (u32 ai = 0u; ai < sctx.active_color_count; ai++) {
        ek_phys2d_graph_color_t *col = &w->graph.colors[sctx.active_colors[ai]];
        col->wide_constraints = wide_buf + sctx.wide_span_starts[ai];
      }
    }
    {
      ek_phys2d_graph_color_t *ov = &w->graph.colors[EK_PHYS_OVERFLOW_COLOR];
      ov->overflow_constraints = ov->contact_sims.count > 0u
                                   ? EK_PUSH_ARRAY_NO_ZERO(scratch, ek_phys2d_contact_constraint_t, ov->contact_sims.count)
                                   : NULL;
    }

    // Dispatch solver (serial zero-atomic fast path for 1 lane or tiny worlds, else Bepu2 SyncBlock parallel)
    f64 t_sol0 = EK_PHYS2D_PROF_NOW(w);
    if (worker_count <= 1u || (awake_count < 64u && total_wide < 16u && total_joints < 32u) || !ek_lane_can_assist()) {
      if (defer_rebuild) {
        ek_phys2d_tree_rebuild(w->trees[EK_PHYS_DYNAMIC], false);
        ek_phys2d_tree_rebuild(w->trees[EK_PHYS_KINEMATIC], false);
      }
      ek_phys2d_solve_serial(&sctx);
    } else {
      u32 ac = sctx.active_color_count;
      u32 stage_count = 5u + 4u * ac;
      sctx.stages = EK_PUSH_ARRAY(scratch, ek_phys2d_solver_stage_t, stage_count);
      sctx.stage_count = stage_count;

      u32 target = worker_count * 4u;
      // Worst-case sync block count per stage is <= target * 2 + 4
      u32 max_blks = (target * 2u + 4u) * stage_count;
      ek_phys_sync_block_t *blk_pool = (ek_phys_sync_block_t *)ek_arena_push_no_zero(scratch, (u64)max_blks * sizeof(ek_phys_sync_block_t), 64u);
      u32 blk_used = 0u;

      // Stage 0: Prepare joints
      sctx.stages[0].type = EK_PHYS2D_STAGE_PREPARE_JOINTS;
      sctx.stages[0].blocks = blk_pool + blk_used;
      sctx.stages[0].block_count = ek_phys2d_make_blocks(sctx.stages[0].blocks, total_joints, 8u, target, EK_PHYS2D_BLK_JOINT_PREP, 0u);
      blk_used += sctx.stages[0].block_count;

      // Stage 1: Prepare contacts
      sctx.stages[1].type = EK_PHYS2D_STAGE_PREPARE_CONTACTS;
      sctx.stages[1].blocks = blk_pool + blk_used;
      sctx.stages[1].block_count = ek_phys2d_make_blocks(sctx.stages[1].blocks, total_wide, 4u, target, EK_PHYS2D_BLK_CONTACT_PREP, 0u);
      blk_used += sctx.stages[1].block_count;

      // Stage 2: Integrate vel
      sctx.stages[2].type = EK_PHYS2D_STAGE_INTEGRATE_VEL;
      sctx.stages[2].blocks = blk_pool + blk_used;
      sctx.stages[2].block_count = ek_phys2d_make_blocks(sctx.stages[2].blocks, awake_count, 32u, target, EK_PHYS2D_BLK_BODY, 0u);
      blk_used += sctx.stages[2].block_count;

      // Stage 3: Integrate pos
      sctx.stages[3].type = EK_PHYS2D_STAGE_INTEGRATE_POS;
      sctx.stages[3].blocks = blk_pool + blk_used;
      sctx.stages[3].block_count = ek_phys2d_make_blocks(sctx.stages[3].blocks, awake_count, 32u, target, EK_PHYS2D_BLK_BODY, 0u);
      blk_used += sctx.stages[3].block_count;

      // Color stages: warm_start (0..ac-1), solve (ac..2ac-1), relax (2ac..3ac-1), restitution (3ac..4ac-1)
      for (u32 ph = 0u; ph < 4u; ph++) {
        for (u32 ai = 0u; ai < ac; ai++) {
          u8 col_idx = sctx.active_colors[ai];
          ek_phys2d_graph_color_t *col = &w->graph.colors[col_idx];
          u32 si = 4u + ph * ac + ai;
          sctx.stages[si].type = ek_phys2d_color_phase_types[ph];
          sctx.stages[si].color_idx = col_idx;
          sctx.stages[si].blocks = blk_pool + blk_used;
          u32 bc = 0u;
          if (ph < 3u && col->joint_sims.count > 0u) {
            bc += ek_phys2d_make_blocks(sctx.stages[si].blocks + bc, col->joint_sims.count, 4u, target, EK_PHYS2D_BLK_GRAPH_JOINT, col_idx);
          }
          if (col->wide_count > 0u) {
            bc += ek_phys2d_make_blocks(sctx.stages[si].blocks + bc, col->wide_count, 4u, target, EK_PHYS2D_BLK_GRAPH_CONTACT, col_idx);
          }
          sctx.stages[si].block_count = bc;
          blk_used += bc;
        }
      }

      // Final stage: Store impulses
      u32 store_si = 4u + 4u * ac;
      sctx.stages[store_si].type = EK_PHYS2D_STAGE_STORE_IMPULSES;
      sctx.stages[store_si].blocks = blk_pool + blk_used;
      sctx.stages[store_si].block_count = ek_phys2d_make_blocks(sctx.stages[store_si].blocks, total_wide, 4u, target, EK_PHYS2D_BLK_CONTACT_PREP, 0u);
      blk_used += sctx.stages[store_si].block_count;
      EK_ASSERT(blk_used <= max_blks);

      ek_lane_assist(ek_phys2d_solver_worker, &sctx, worker_count);
    }
    w->profile.constraints_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_sol0);

    // 5. Finalize bodies (wide)
    f64 t_fin0 = EK_PHYS2D_PROF_NOW(w);
    EK_PHYS2D_BUCKET_RESERVE(&w->slab, w->body_move_events, awake_count);
    w->body_move_events.count = awake_count;

    u32 shit_cap = w->sensors.count > 0u ? (awake_count * 4u + 64u) : 0u;
    ek_phys2d_finalize_ctx_t fctx = {
      .world = w,
      .sims = awake->body_sims.data,
      .states = awake->body_states.data,
      .move_events = w->body_move_events.data,
      .awake_count = awake_count,
      .dt = dt, .inv_dt = inv_dt,
      .bullet_bodies = EK_PUSH_ARRAY_NO_ZERO(scratch, s32, awake_count),
      .deferred_sims = w->enable_dynamic_continuous && w->enable_continuous
                         ? EK_PUSH_ARRAY_NO_ZERO(scratch, ek_phys2d_body_sim_t, awake_count) : NULL,
      .carries = w->enable_dynamic_continuous && w->enable_continuous
                   ? EK_PUSH_ARRAY_NO_ZERO(scratch, ek_phys2d_ccd_carry_t, awake_count) : NULL,
      .sensor_hits = shit_cap > 0u ? EK_PUSH_ARRAY_NO_ZERO(scratch, ek_phys2d_sensor_hit_t, shit_cap) : NULL,
      .sensor_hit_cap = shit_cap,
      .worker_count = worker_count,
    };
    u32 fchunks = (awake_count + 63u) / 64u;
    if (worker_count > 1u && fchunks > 1u && ek_lane_can_assist()) {
      ek_lane_assist(ek_phys2d_finalize_worker, &fctx, fchunks);
    } else {
      for (u32 ch = 0u; ch < fchunks; ch++) ek_phys2d_finalize_worker(&fctx, ch);
    }
    w->profile.transforms_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_fin0);

    // 6. Harvest hit events & joint events deterministically in handle order
    {
      bool any_hit = false, any_joint = false;
      for (u32 i = 0u; i < worker_count; i++) {
        if (w->workers[i].has_hit_events) any_hit = true;
        if (w->workers[i].has_joint_events) any_joint = true;
      }

      if (any_hit) {
        u32 c_cap = w->contact_pool.used_slots;
        ek_phys_bitset_t *hmerged = &w->workers[0].hit_event_bits;
        for (u32 i = 1u; i < worker_count; i++) {
          if (w->workers[i].has_hit_events && c_cap > 0u) {
            ek_phys_bitset_or_into(hmerged, &w->workers[i].hit_event_bits, c_cap);
          }
        }
        u32 hblocks = (c_cap + 63u) / 64u;
        for (u32 bi = 0u; bi < hblocks; bi++) {
          u64 word = hmerged->bits[bi];
          while (word != 0ull) {
            u32 bit = EK_CTZ64(word); word &= word - 1ull;
            u32 cid = (bi << 6u) + bit;
            if (cid >= c_cap) break;
            ek_phys2d_contact_t *c = &w->contacts[cid];
            ek_phys2d_contact_sim_t *cs = ek_phys2d_contact_get_sim(w, c);
            if (!cs || cs->manifold.point_count == 0u) continue;
            f32 best_speed = w->hit_event_threshold;
            const ek_phys2d_manifold_point_t *best_mp = NULL;
            for (u32 p = 0u; p < cs->manifold.point_count; p++) {
              const ek_phys2d_manifold_point_t *mp = &cs->manifold.points[p];
              f32 approach = -mp->normal_velocity;
              if (approach > best_speed && mp->total_normal_impulse > 0.0f) {
                best_speed = approach;
                best_mp = mp;
              }
            }
            if (best_mp) {
              const ek_phys2d_shape_t *sa = &w->shapes[cs->shape_id_a];
              const ek_phys2d_shape_t *sb = &w->shapes[cs->shape_id_b];
              const ek_phys2d_body_t *ba = &w->bodies[sa->body_id];
              const ek_phys2d_body_t *bb = &w->bodies[sb->body_id];
              ek_vec2_t hit_pt;
              if (ba->type != EK_PHYS_STATIC && bb->type == EK_PHYS_STATIC) {
                hit_pt = ek_vec2_add(ek_phys2d_get_body_sim_const(w, bb)->center, best_mp->anchor_b);
              } else {
                hit_pt = ek_vec2_add(ek_phys2d_get_body_sim_const(w, ba)->center, best_mp->anchor_a);
              }
              ek_phys2d_contact_hit_event_t ev = {
                .shape_a = sa->handle,
                .shape_b = sb->handle,
                .contact = c->handle,
                .point = hit_pt,
                .normal = cs->manifold.normal,
                .approach_speed = best_speed,
              };
              EK_PHYS2D_BUCKET_PUSH(&w->slab, w->contact_hit_events, ev);
            }
          }
        }
      }

      if (any_joint) {
        u32 j_cap = w->joint_pool.used_slots;
        ek_phys_bitset_t *jmerged = &w->workers[0].joint_state_bits;
        for (u32 i = 1u; i < worker_count; i++) {
          if (w->workers[i].has_joint_events && j_cap > 0u) {
            ek_phys_bitset_or_into(jmerged, &w->workers[i].joint_state_bits, j_cap);
          }
        }
        u32 jblocks = (j_cap + 63u) / 64u;
        for (u32 bi = 0u; bi < jblocks; bi++) {
          u64 word = jmerged->bits[bi];
          while (word != 0ull) {
            u32 bit = EK_CTZ64(word); word &= word - 1ull;
            u32 jid = (bi << 6u) + bit;
            if (jid >= j_cap) break;
            ek_phys2d_joint_t *j = &w->joints[jid];
            if (j->set_index == EK_PHYS2D_NULL_INDEX) continue;
            ek_phys2d_joint_event_t ev = { .joint = j->handle, .user_data = j->user_data };
            EK_PHYS2D_BUCKET_PUSH(&w->slab, w->joint_events, ev);
          }
        }
      }
    }

    // 7. Refit kinematic & dynamic trees (branchless DFS SIMD refit) + Parallel Bullet CCD
    f64 t_ref0 = EK_PHYS2D_PROF_NOW(w);
    ek_phys2d_tree_refit(w->trees[EK_PHYS_KINEMATIC]);
    ek_phys2d_tree_refit(w->trees[EK_PHYS_DYNAMIC]);
    w->profile.transforms_ms += (f32)(EK_PHYS2D_PROF_NOW(w) - t_ref0);

    f64 t_bul0 = EK_PHYS2D_PROF_NOW(w);
    u32 bcount = sp_atomic_u32_load(&fctx.bullet_count, SP_ATOMIC_RELAXED);
    if (bcount > 0u) {
      if (worker_count > 1u && bcount > 1u && ek_lane_can_assist()) {
        ek_lane_assist(ek_phys2d_bullet_worker, &fctx, bcount);
      } else {
        for (u32 bi = 0u; bi < bcount; bi++) ek_phys2d_bullet_worker(&fctx, bi);
      }
      // Carries: each free body goes with its earliest impact (ties: the lower body id), so the bullets' order
      // doesn't matter. Free bodies that were fast swept themselves and aren't carried.
      for (u32 bi = 0u; fctx.carries && bi < bcount; bi++) {
        const ek_phys2d_ccd_carry_t *cr = &fctx.carries[bi];
        if (cr->target < 0) continue;
        bool first = true;
        for (u32 bj = 0u; bj < bcount && first; bj++) {
          const ek_phys2d_ccd_carry_t *other = &fctx.carries[bj];
          if (bj == bi || other->target != cr->target) continue;
          if (other->fraction < cr->fraction || (other->fraction == cr->fraction && other->by_body < cr->by_body)) first = false;
        }
        ek_phys2d_body_sim_t *sim = &awake->body_sims.data[cr->target];
        if (!first || (sim->flags & EK_PHYS2D_BODY_IS_FAST)) continue;
        sim->transform = cr->transform;
        sim->center = ek_phys2d_xform_point(cr->transform, sim->local_center);
        sim->center0 = sim->center;
        sim->rotation0 = sim->transform.q;
        w->body_move_events.data[cr->target].transform = sim->transform;
        ek_phys2d_body_t *b = &w->bodies[sim->body_id];
        for (s32 sid = b->head_shape_id; sid != EK_PHYS2D_NULL_INDEX; sid = w->shapes[sid].next_shape_id) {
          ek_phys2d_shape_t *s = &w->shapes[sid];
          s->aabb = ek_phys2d_shape_compute_fat_aabb(s, sim->transform, w->speculative_distance);
          if (ek_phys2d_aabb_contains(w->fat_aabbs[sid], s->aabb)) continue;
          f32 m = s->aabb_margin;
          w->fat_aabbs[sid] = (ek_phys2d_aabb_t){ { s->aabb.lower.x - m, s->aabb.lower.y - m }, { s->aabb.upper.x + m, s->aabb.upper.y + m } };
          if (s->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_tree_enlarge_proxy(w->trees[b->type], s->proxy_key >> 2, w->fat_aabbs[sid]);
        }
      }
      // Serially enlarge broad-phase proxies of bullet shapes (order doesn't affect the result).
      for (u32 bi = 0u; bi < bcount; bi++) {
        ek_phys2d_body_sim_t *sim = &awake->body_sims.data[fctx.bullet_bodies[bi]];
        ek_phys2d_body_t *b = &w->bodies[sim->body_id];
        if (!(sim->flags & EK_PHYS2D_BODY_ENLARGE_BULLET_BOUNDS)) continue;
        sim->flags &= ~(u32)EK_PHYS2D_BODY_ENLARGE_BULLET_BOUNDS;
        s32 sid = b->head_shape_id;
        while (sid != EK_PHYS2D_NULL_INDEX) {
          ek_phys2d_shape_t *s = &w->shapes[sid];
          if (s->proxy_key != EK_PHYS2D_NULL_INDEX) {
            s32 proxy_id = s->proxy_key >> 2;
            ek_phys2d_aabb_t tree_aabb = ek_phys2d_tree_get_aabb(w->trees[b->type], proxy_id);
            // Double check containment: a bullet can have several shapes and maybe just one needs an update.
            if (!ek_phys2d_aabb_contains(tree_aabb, w->fat_aabbs[sid])) {
              ek_phys2d_tree_enlarge_proxy(w->trees[b->type], proxy_id, w->fat_aabbs[sid]);
            }
          }
          sid = s->next_shape_id;
        }
      }
    }
    w->profile.bullets_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_bul0);

    // Drain continuous sensor hits into sensor->hits (serially, before sensor update)
    {
      u32 sh_cnt = sp_atomic_u32_load(&fctx.sensor_hit_count, SP_ATOMIC_RELAXED);
      if (sh_cnt > fctx.sensor_hit_cap) sh_cnt = fctx.sensor_hit_cap;
      for (u32 hi = 0u; hi < sh_cnt; hi++) {
        ek_phys2d_sensor_hit_t sh = fctx.sensor_hits[hi];
        ek_phys2d_shape_t *ss = &w->shapes[sh.sensor_shape_id];
        ek_phys2d_shape_t *vs = &w->shapes[sh.visitor_shape_id];
        if (ss->sensor_index != EK_PHYS2D_NULL_INDEX) {
          ek_phys2d_visitor_t v = { .shape_id = vs->id, .handle = vs->handle };
          EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensors.data[ss->sensor_index].hits, v);
        }
      }
    }

    // 8. Island sleeping + deterministic split candidate for next step
    {
      ek_phys_bitset_t *awake_isl = &w->workers[0].awake_island_bits;
      f32 best_sleep = w->workers[0].split_sleep_time;
      s32 best_isl = w->workers[0].split_island_id;
      u32 i_cap = w->island_pool.used_slots;
      for (u32 i = 1u; i < worker_count; i++) {
        if (i_cap > 0u) ek_phys_bitset_or_into(awake_isl, &w->workers[i].awake_island_bits, i_cap);
        if (w->workers[i].split_sleep_time > best_sleep ||
            (w->workers[i].split_sleep_time == best_sleep && w->workers[i].split_island_id > best_isl)) {
          best_sleep = w->workers[i].split_sleep_time;
          best_isl = w->workers[i].split_island_id;
        }
      }
      if (w->enable_sleep && best_isl != EK_PHYS2D_NULL_INDEX) {
        w->split_island_id = best_isl;
      }

      if (w->enable_sleep) {
        for (s32 i = (s32)awake->island_ids.count - 1; i >= 0; i--) {
          s32 iid = awake->island_ids.data[i];
          if (!ek_phys_bitset_get(awake_isl, (u32)iid)) {
            ek_phys2d_try_sleep_island(w, iid);
          }
        }
      }
    }

    ek_temp_end(stmp);
    w->profile.solve_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_solve_all0);
  }

  // 9. Sensors update & flip double-buffered end-event index
  f64 t_sen0 = EK_PHYS2D_PROF_NOW(w);
  ek_phys2d_sensors_update(w, worker_count);
  w->profile.sensors_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_sen0);
  w->profile.step_ms = (f32)(EK_PHYS2D_PROF_NOW(w) - t_step0);
  w->end_event_idx ^= 1u;
  w->contact_end_events[w->end_event_idx].count = 0u;
  w->sensor_end_events[w->end_event_idx].count = 0u;
  w->step_index++;
}
