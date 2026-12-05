// 2D Joints: All 10 Box2D v3 joint types (distance, filter, motor, mover, pogo,
// prismatic, revolute, weld, wheel, motion_lock) — lifecycle, TGS prepare/warm-start/solve,
// threshold events, reaction forces/torques, runtime controls, and debug draw.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// Box2D takes local frames as given; ek maps a zeroed rotation to identity (and fixes ones that are not unit).
static inline ek_phys2d_transform_t ek_phys2d_frame_default(ek_phys2d_transform_t f) {
  f.q = ek_phys2d_rot_sanitize(f.q);
  return f;
}

// Box2D's b2Normalize.
static inline ek_vec2_t ek_phys2d_safe_norm(ek_vec2_t v) { return ek_phys2d_normalize(v); }

static inline ek_phys2d_body_state_t ek_phys2d_dummy_state(void) {
  return (ek_phys2d_body_state_t){
    .linear_velocity = { 0.0f, 0.0f },
    .angular_velocity = 0.0f,
    .flags = 0u,
    .delta_position = { 0.0f, 0.0f },
    .delta_rotation = EK_PHYS2D_ROT_IDENTITY,
  };
}

ek_phys2d_joint_sim_t *ek_phys2d_joint_get_sim(ek_phys2d_world_t *w, const ek_phys2d_joint_t *j) {
  if (j->set_index == EK_PHYS2D_SET_AWAKE) {
    EK_ASSERT(j->color_index >= 0 && j->color_index < (s32)EK_PHYS_GRAPH_COLORS);
    return &w->graph.colors[j->color_index].joint_sims.data[j->local_index];
  }
  return &w->solver_sets[j->set_index].joint_sims.data[j->local_index];
}

const ek_phys2d_joint_sim_t *ek_phys2d_joint_get_sim_const(const ek_phys2d_world_t *w, const ek_phys2d_joint_t *j) {
  if (j->set_index == EK_PHYS2D_SET_AWAKE) {
    EK_ASSERT(j->color_index >= 0 && j->color_index < (s32)EK_PHYS_GRAPH_COLORS);
    return &w->graph.colors[j->color_index].joint_sims.data[j->local_index];
  }
  return &w->solver_sets[j->set_index].joint_sims.data[j->local_index];
}

static ek_phys2d_joint_t *ek_phys2d_joint_resolve(ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  if (!w || !ek_pool_alive(&w->joint_pool, h.v)) return NULL;
  return &w->joints[ek_handle_index(h.v)];
}

static const ek_phys2d_joint_t *ek_phys2d_joint_resolve_const(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  if (!w || !ek_pool_alive(&w->joint_pool, h.v)) return NULL;
  return &w->joints[ek_handle_index(h.v)];
}

// ---------------------------------------------------------------------------
// Common Joint Creation & Destruction

typedef struct {
  ek_phys2d_joint_t *joint;
  ek_phys2d_joint_sim_t *sim;
} ek_phys2d_joint_pair_t;

static void ek_phys2d_destroy_contacts_between(ek_phys2d_world_t *w, s32 body_id_a, s32 body_id_b) {
  ek_phys2d_body_t *ba = &w->bodies[body_id_a];
  ek_phys2d_body_t *bb = &w->bodies[body_id_b];
  ek_phys2d_body_t *iter = ba->contact_count <= bb->contact_count ? ba : bb;
  s32 target_id = (iter == ba) ? body_id_b : body_id_a;

  s32 key = iter->head_contact_key;
  while (key != EK_PHYS2D_NULL_INDEX) {
    s32 cid = key >> 1;
    s32 eidx = key & 1;
    ek_phys2d_contact_t *c = &w->contacts[cid];
    s32 next_key = c->edges[eidx].next_key;
    if (c->edges[eidx ^ 1].body_id == target_id) {
      ek_phys2d_contact_destroy(w, c);
    }
    key = next_key;
  }
}

static ek_phys2d_joint_pair_t ek_phys2d_joint_create_common(ek_phys2d_world_t *w, const ek_phys2d_joint_base_t *base, ek_phys2d_joint_type_t type) {
  ek_phys2d_joint_pair_t empty = { NULL, NULL };
  if (!w || !base || w->locked) return empty;
  if (!ek_pool_alive(&w->body_pool, base->body_a.v) || !ek_pool_alive(&w->body_pool, base->body_b.v)) return empty;
  s32 body_id_a = (s32)ek_handle_index(base->body_a.v);
  s32 body_id_b = (s32)ek_handle_index(base->body_b.v);
  if (body_id_a == body_id_b) return empty;

  u32 raw_h = ek_pool_alloc(&w->joint_pool);
  if (raw_h == 0u) return empty;
  s32 jid = (s32)ek_handle_index(raw_h);

  ek_phys2d_body_t *ba = &w->bodies[body_id_a];
  ek_phys2d_body_t *bb = &w->bodies[body_id_b];

  if (!base->collide_connected) {
    ek_phys2d_destroy_contacts_between(w, body_id_a, body_id_b);
  }

  ek_phys2d_joint_t *j = &w->joints[jid];
  EK_MEM_ZERO(j, sizeof(*j));
  j->joint_id = jid;
  j->handle = (ek_phys2d_joint_h){ raw_h };
  j->user_data = base->user_data;
  j->set_index = EK_PHYS2D_NULL_INDEX;
  j->color_index = EK_PHYS2D_NULL_INDEX;
  j->local_index = EK_PHYS2D_NULL_INDEX;
  j->island_id = EK_PHYS2D_NULL_INDEX;
  j->island_index = EK_PHYS2D_NULL_INDEX;
  j->draw_scale = base->draw_scale > 0.0f ? base->draw_scale : w->length_units_per_meter;
  j->type = type;
  j->collide_connected = base->collide_connected;

  // Doubly linked list on body A
  j->edges[0].body_id = body_id_a;
  j->edges[0].prev_key = EK_PHYS2D_NULL_INDEX;
  j->edges[0].next_key = ba->head_joint_key;
  s32 key_a = (jid << 1) | 0;
  if (ba->head_joint_key != EK_PHYS2D_NULL_INDEX) {
    w->joints[ba->head_joint_key >> 1].edges[ba->head_joint_key & 1].prev_key = key_a;
  }
  ba->head_joint_key = key_a;
  ba->joint_count++;

  // Doubly linked list on body B
  j->edges[1].body_id = body_id_b;
  j->edges[1].prev_key = EK_PHYS2D_NULL_INDEX;
  j->edges[1].next_key = bb->head_joint_key;
  s32 key_b = (jid << 1) | 1;
  if (bb->head_joint_key != EK_PHYS2D_NULL_INDEX) {
    w->joints[bb->head_joint_key >> 1].edges[bb->head_joint_key & 1].prev_key = key_b;
  }
  bb->head_joint_key = key_b;
  bb->joint_count++;

  ek_phys2d_joint_sim_t init_sim;
  EK_MEM_ZERO(&init_sim, sizeof(init_sim));
  init_sim.joint_id = jid;
  init_sim.body_id_a = body_id_a;
  init_sim.body_id_b = body_id_b;
  init_sim.type = type;
  init_sim.local_frame_a = ek_phys2d_frame_default(base->local_frame_a);
  init_sim.local_frame_b = ek_phys2d_frame_default(base->local_frame_b);
  init_sim.constraint_hertz = base->constraint_hertz > 0.0f ? base->constraint_hertz : 60.0f;
  init_sim.constraint_damping_ratio = base->constraint_damping_ratio > 0.0f ? base->constraint_damping_ratio : 2.0f;
  init_sim.constraint_softness = (ek_phys_softness_t){ 0.0f, 1.0f, 0.0f };
  init_sim.force_threshold = base->force_threshold > 0.0f ? base->force_threshold : FLT_MAX;
  init_sim.torque_threshold = base->torque_threshold > 0.0f ? base->torque_threshold : FLT_MAX;

  ek_phys2d_joint_sim_t *js = NULL;
  if (ba->set_index == EK_PHYS2D_SET_DISABLED || bb->set_index == EK_PHYS2D_SET_DISABLED) {
    ek_phys2d_solver_set_t *set = &w->solver_sets[EK_PHYS2D_SET_DISABLED];
    j->set_index = EK_PHYS2D_SET_DISABLED;
    j->local_index = (s32)set->joint_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->joint_sims, init_sim);
    js = &set->joint_sims.data[j->local_index];
  } else if (ba->type != EK_PHYS_DYNAMIC && bb->type != EK_PHYS_DYNAMIC) {
    ek_phys2d_solver_set_t *set = &w->solver_sets[EK_PHYS2D_SET_STATIC];
    j->set_index = EK_PHYS2D_SET_STATIC;
    j->local_index = (s32)set->joint_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->joint_sims, init_sim);
    js = &set->joint_sims.data[j->local_index];
  } else if (ba->set_index == EK_PHYS2D_SET_AWAKE || bb->set_index == EK_PHYS2D_SET_AWAKE) {
    // Box2D: a sleeping body joined to an awake one wakes.
    s32 max_set = ba->set_index > bb->set_index ? ba->set_index : bb->set_index;
    if (max_set >= EK_PHYS2D_SET_FIRST_SLEEPING) ek_phys2d_wake_solver_set(w, max_set);
    j->set_index = EK_PHYS2D_SET_AWAKE;
    js = ek_phys2d_graph_add_joint(w, &init_sim, j);
  } else {
    // Between sleeping and/or static bodies: the joint sleeps too, and two sleeping sets merge (Box2D).
    s32 set_index = ba->set_index > bb->set_index ? ba->set_index : bb->set_index;
    ek_phys2d_solver_set_t *set = &w->solver_sets[set_index];
    j->set_index = set_index;
    j->local_index = (s32)set->joint_sims.count;
    EK_PHYS2D_BUCKET_PUSH(&w->slab, set->joint_sims, init_sim);
    if (ba->set_index != bb->set_index && ba->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING && bb->set_index >= EK_PHYS2D_SET_FIRST_SLEEPING) {
      ek_phys2d_merge_solver_sets(w, ba->set_index, bb->set_index);
      set_index = ba->set_index;
    }
    js = &w->solver_sets[set_index].joint_sims.data[j->local_index];
  }

  if (j->set_index > EK_PHYS2D_SET_DISABLED) {
    ek_phys2d_island_link_joint(w, j);
  }

  return (ek_phys2d_joint_pair_t){ j, js };
}

void ek_phys2d_joint_destroy(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool wake_attached) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (!j || w->locked) return;

  s32 body_id_a = j->edges[0].body_id;
  s32 body_id_b = j->edges[1].body_id;
  ek_phys2d_body_t *ba = &w->bodies[body_id_a];
  ek_phys2d_body_t *bb = &w->bodies[body_id_b];

  // Unlink from body A
  if (j->edges[0].prev_key != EK_PHYS2D_NULL_INDEX) {
    w->joints[j->edges[0].prev_key >> 1].edges[j->edges[0].prev_key & 1].next_key = j->edges[0].next_key;
  } else {
    ba->head_joint_key = j->edges[0].next_key;
  }
  if (j->edges[0].next_key != EK_PHYS2D_NULL_INDEX) {
    w->joints[j->edges[0].next_key >> 1].edges[j->edges[0].next_key & 1].prev_key = j->edges[0].prev_key;
  }
  ba->joint_count--;

  // Unlink from body B
  if (j->edges[1].prev_key != EK_PHYS2D_NULL_INDEX) {
    w->joints[j->edges[1].prev_key >> 1].edges[j->edges[1].prev_key & 1].next_key = j->edges[1].next_key;
  } else {
    bb->head_joint_key = j->edges[1].next_key;
  }
  if (j->edges[1].next_key != EK_PHYS2D_NULL_INDEX) {
    w->joints[j->edges[1].next_key >> 1].edges[j->edges[1].next_key & 1].prev_key = j->edges[1].prev_key;
  }
  bb->joint_count--;

  if (j->island_id != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_island_unlink_joint(w, j);
  }

  s32 set_index = j->set_index;
  if (set_index == EK_PHYS2D_SET_AWAKE) {
    ek_phys2d_graph_remove_joint(w, body_id_a, body_id_b, j->color_index, j->local_index);
  } else if (set_index != EK_PHYS2D_NULL_INDEX) {
    ek_phys2d_solver_set_t *set = &w->solver_sets[set_index];
    u32 last = set->joint_sims.count - 1u;
    if ((u32)j->local_index != last) {
      set->joint_sims.data[j->local_index] = set->joint_sims.data[last];
      s32 moved_id = set->joint_sims.data[j->local_index].joint_id;
      w->joints[moved_id].local_index = j->local_index;
    }
    set->joint_sims.count = last;
  }

  j->set_index = EK_PHYS2D_NULL_INDEX;
  j->color_index = EK_PHYS2D_NULL_INDEX;
  j->local_index = EK_PHYS2D_NULL_INDEX;
  j->handle = EK_PHYS2D_NULL_JOINT;
  ek_pool_free(&w->joint_pool, h.v);

  if (wake_attached) {
    ek_phys2d_wake_body(w, ba);
    ek_phys2d_wake_body(w, bb);
  }
}

// ---------------------------------------------------------------------------
// Public Joint Constructors (All 10 Types)

ek_phys2d_joint_h ek_phys2d_joint_create_distance(ek_phys2d_world_t *w, const ek_phys2d_distance_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_DISTANCE);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_distance_joint_t *dj = &p.sim->distance;
  f32 len = d->length > 0.0f ? d->length : 1.0f;
  dj->length = ek_phys_maxf(len, w->linear_slop);
  dj->hertz = d->hertz;
  dj->damping_ratio = d->damping_ratio;
  if (d->use_spring_force_clamps) {
    dj->lower_spring_force = ek_phys_minf(d->lower_spring_force, d->upper_spring_force);
    dj->upper_spring_force = ek_phys_maxf(d->lower_spring_force, d->upper_spring_force);
  } else {
    dj->lower_spring_force = -FLT_MAX;
    dj->upper_spring_force = FLT_MAX;
  }
  // Box2D's: the minimum at least the slop, the maximum at least the minimum (as given: a maximum below it is raised)
  f32 max_length = d->max_length > 0.0f ? d->max_length : EK_PHYS2D_HUGE(w->length_units_per_meter);
  dj->min_length = ek_phys_maxf(d->min_length, w->linear_slop);
  dj->max_length = ek_phys_maxf(d->min_length, max_length);
  dj->max_motor_force = d->max_motor_force;
  dj->motor_speed = d->motor_speed;
  dj->enable_spring = d->enable_spring;
  dj->enable_limit = d->enable_limit;
  dj->enable_motor = d->enable_motor;
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_filter(ek_phys2d_world_t *w, const ek_phys2d_filter_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_base_t base = d->base;
  base.collide_connected = false;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &base, EK_PHYS2D_JOINT_FILTER);
  return p.joint ? p.joint->handle : EK_PHYS2D_NULL_JOINT;
}

ek_phys2d_joint_h ek_phys2d_joint_create_motor(ek_phys2d_world_t *w, const ek_phys2d_motor_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_MOTOR);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_motor_joint_t *mj = &p.sim->motor;
  mj->linear_velocity = d->linear_velocity;
  mj->max_velocity_force = ek_phys_maxf(0.0f, d->max_velocity_force);
  mj->angular_velocity = d->angular_velocity;
  mj->max_velocity_torque = ek_phys_maxf(0.0f, d->max_velocity_torque);
  mj->linear_hertz = ek_phys_maxf(0.0f, d->linear_hertz);
  mj->linear_damping_ratio = ek_phys_maxf(0.0f, d->linear_damping_ratio);
  mj->max_spring_force = ek_phys_maxf(0.0f, d->max_spring_force);
  mj->angular_hertz = ek_phys_maxf(0.0f, d->angular_hertz);
  mj->angular_damping_ratio = ek_phys_maxf(0.0f, d->angular_damping_ratio);
  mj->max_spring_torque = ek_phys_maxf(0.0f, d->max_spring_torque);
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_mover(ek_phys2d_world_t *w, const ek_phys2d_mover_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_MOVER);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_mover_joint_t *mv = &p.sim->mover;
  mv->linear_velocity = d->linear_velocity;
  mv->max_velocity_force = (ek_vec2_t){ ek_phys_maxf(0.0f, d->max_velocity_force.x), ek_phys_maxf(0.0f, d->max_velocity_force.y) };
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_pogo(ek_phys2d_world_t *w, const ek_phys2d_pogo_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_POGO);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_pogo_joint_t *pj = &p.sim->pogo;
  ek_vec2_t n = ek_phys2d_safe_norm(d->normal);
  if (n.x == 0.0f && n.y == 0.0f) n = (ek_vec2_t){ 0.0f, 1.0f };
  pj->normal = n;
  pj->rest_length = d->rest_length;
  pj->hertz = ek_phys_maxf(0.0f, d->hertz);
  pj->damping_ratio = ek_phys_maxf(0.0f, d->damping_ratio);
  pj->max_tension_force = ek_phys_maxf(0.0f, d->max_tension_force);
  pj->max_compression_force = ek_phys_maxf(0.0f, d->max_compression_force);
  pj->impulse = d->impulse;
  pj->velocity = d->velocity;
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_prismatic(ek_phys2d_world_t *w, const ek_phys2d_prismatic_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_PRISMATIC);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_prismatic_joint_t *pj = &p.sim->prismatic;
  pj->enable_spring = d->enable_spring;
  pj->hertz = d->hertz;
  pj->damping_ratio = d->damping_ratio;
  pj->target_translation = d->target_translation;
  pj->enable_limit = d->enable_limit;
  pj->lower_translation = ek_phys_minf(d->lower_translation, d->upper_translation);
  pj->upper_translation = ek_phys_maxf(d->lower_translation, d->upper_translation);
  pj->enable_motor = d->enable_motor;
  pj->max_motor_force = d->max_motor_force;
  pj->motor_speed = d->motor_speed;
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_revolute(ek_phys2d_world_t *w, const ek_phys2d_revolute_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_REVOLUTE);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_revolute_joint_t *rj = &p.sim->revolute;
  rj->target_angle = d->target_angle;
  rj->enable_spring = d->enable_spring;
  rj->hertz = d->hertz;
  rj->damping_ratio = d->damping_ratio;
  rj->enable_limit = d->enable_limit;
  f32 lo = ek_phys_minf(d->lower_angle, d->upper_angle);
  f32 hi = ek_phys_maxf(d->lower_angle, d->upper_angle);
  rj->lower_angle = ek_phys_clampf(lo, -0.99f * EK_PI, 0.99f * EK_PI);
  rj->upper_angle = ek_phys_clampf(hi, -0.99f * EK_PI, 0.99f * EK_PI);
  rj->enable_motor = d->enable_motor;
  rj->max_motor_torque = d->max_motor_torque;
  rj->motor_speed = d->motor_speed;
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_weld(ek_phys2d_world_t *w, const ek_phys2d_weld_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_WELD);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_weld_joint_t *wj = &p.sim->weld;
  wj->linear_hertz = ek_phys_maxf(0.0f, d->linear_hertz);
  wj->linear_damping_ratio = ek_phys_maxf(0.0f, d->linear_damping_ratio);
  wj->angular_hertz = ek_phys_maxf(0.0f, d->angular_hertz);
  wj->angular_damping_ratio = ek_phys_maxf(0.0f, d->angular_damping_ratio);
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_wheel(ek_phys2d_world_t *w, const ek_phys2d_wheel_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_WHEEL);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_wheel_joint_t *wj = &p.sim->wheel;
  wj->enable_spring = !d->disable_spring;
  wj->hertz = d->hertz > 0.0f ? d->hertz : 1.0f;
  wj->damping_ratio = d->damping_ratio > 0.0f ? d->damping_ratio : 0.7f;
  wj->enable_limit = d->enable_limit;
  wj->lower_translation = ek_phys_minf(d->lower_translation, d->upper_translation);
  wj->upper_translation = ek_phys_maxf(d->lower_translation, d->upper_translation);
  wj->enable_motor = d->enable_motor;
  wj->max_motor_torque = d->max_motor_torque;
  wj->motor_speed = d->motor_speed;
  return p.joint->handle;
}

ek_phys2d_joint_h ek_phys2d_joint_create_motion_lock(ek_phys2d_world_t *w, const ek_phys2d_motion_lock_joint_desc_t *d) {
  if (!d) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_joint_pair_t p = ek_phys2d_joint_create_common(w, &d->base, EK_PHYS2D_JOINT_MOTION_LOCK);
  if (!p.joint) return EK_PHYS2D_NULL_JOINT;
  ek_phys2d_motion_lock_joint_t *ml = &p.sim->motion_lock;
  ml->lock_linear_x = d->lock_linear_x;
  ml->lock_linear_y = d->lock_linear_y;
  return p.joint->handle;
}

// ---------------------------------------------------------------------------
// Prepare (Runs once per step before sub-step loop)

void ek_phys2d_joint_prepare(ek_phys2d_world_t *w, ek_phys2d_joint_sim_t *base, f32 h, f32 inv_h) {
  // Box2D: clamp the joint stiffness by the time step to reduce jitter.
  f32 hertz = ek_phys_minf(base->constraint_hertz, 0.25f * inv_h);
  base->constraint_softness = ek_phys_make_soft(hertz, base->constraint_damping_ratio, h);
  if (base->type == EK_PHYS2D_JOINT_FILTER) return;

  ek_phys2d_body_t *ba = &w->bodies[base->body_id_a];
  ek_phys2d_body_t *bb = &w->bodies[base->body_id_b];
  const ek_phys2d_body_sim_t *sima = ek_phys2d_get_body_sim_const(w, ba);
  const ek_phys2d_body_sim_t *simb = ek_phys2d_get_body_sim_const(w, bb);

  f32 mA = sima->inv_mass, iA = sima->inv_inertia;
  f32 mB = simb->inv_mass, iB = simb->inv_inertia;
  base->inv_mass_a = mA;
  base->inv_mass_b = mB;
  base->inv_ia = iA;
  base->inv_ib = iB;

  s32 idx_a = ba->set_index == EK_PHYS2D_SET_AWAKE ? ba->local_index : EK_PHYS2D_NULL_INDEX;
  s32 idx_b = bb->set_index == EK_PHYS2D_SET_AWAKE ? bb->local_index : EK_PHYS2D_NULL_INDEX;
  ek_phys2d_transform_t fa = {
    .p = ek_phys2d_rot_vec(sima->transform.q, ek_vec2_sub(base->local_frame_a.p, sima->local_center)),
    .q = ek_phys2d_rot_mul(sima->transform.q, base->local_frame_a.q),
  };
  ek_phys2d_transform_t fb = {
    .p = ek_phys2d_rot_vec(simb->transform.q, ek_vec2_sub(base->local_frame_b.p, simb->local_center)),
    .q = ek_phys2d_rot_mul(simb->transform.q, base->local_frame_b.q),
  };
  ek_vec2_t dc = ek_vec2_sub(simb->center, sima->center);

  switch (base->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      ek_phys2d_distance_joint_t *j = &base->distance;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->anchor_a = fa.p;
      j->anchor_b = fb.p;
      j->delta_center = dc;
      ek_vec2_t sep = ek_vec2_add(ek_vec2_sub(fb.p, fa.p), dc);
      ek_vec2_t axis = ek_phys2d_safe_norm(sep);
      f32 cr_a = ek_phys2d_cross(fa.p, axis);
      f32 cr_b = ek_phys2d_cross(fb.p, axis);
      f32 k = mA + mB + iA * cr_a * cr_a + iB * cr_b * cr_b;
      j->axial_mass = k > 0.0f ? 1.0f / k : 0.0f;
      j->distance_softness = ek_phys_make_soft(j->hertz, j->damping_ratio, h);
      if (!w->enable_warm_starting) {
        j->impulse = j->lower_impulse = j->upper_impulse = j->motor_impulse = 0.0f;
      } else {
        bool soft = j->enable_spring && (j->min_length < j->max_length || !j->enable_limit);
        if (soft && !(j->hertz > 0.0f)) j->impulse = 0.0f;
        if (!soft || !j->enable_limit) { j->lower_impulse = 0.0f; j->upper_impulse = 0.0f; }
        if (!soft || !j->enable_motor) j->motor_impulse = 0.0f;
      }
    } break;

    case EK_PHYS2D_JOINT_MOTOR: {
      ek_phys2d_motor_joint_t *j = &base->motor;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      j->delta_center = dc;
      j->linear_spring = ek_phys_make_soft(j->linear_hertz, j->linear_damping_ratio, h);
      j->angular_spring = ek_phys_make_soft(j->angular_hertz, j->angular_damping_ratio, h);
      ek_phys2d_mat2_t kl;
      kl.cx.x = mA + mB + fa.p.y * fa.p.y * iA + fb.p.y * fb.p.y * iB;
      kl.cx.y = -fa.p.y * fa.p.x * iA - fb.p.y * fb.p.x * iB;
      kl.cy.x = kl.cx.y;
      kl.cy.y = mA + mB + fa.p.x * fa.p.x * iA + fb.p.x * fb.p.x * iB;
      j->linear_mass = ek_phys2d_mat2_inv(kl);
      f32 ka = iA + iB;
      j->angular_mass = ka > 0.0f ? 1.0f / ka : 0.0f;
      if (!w->enable_warm_starting) {
        j->linear_vel_impulse = (ek_vec2_t){ 0.0f, 0.0f };
        j->linear_spring_impulse = (ek_vec2_t){ 0.0f, 0.0f };
        j->angular_vel_impulse = 0.0f;
        j->angular_spring_impulse = 0.0f;
      } else {
        if (!(j->max_spring_force > 0.0f && j->linear_hertz > 0.0f)) j->linear_spring_impulse = (ek_vec2_t){ 0.0f, 0.0f };
        if (!(j->max_velocity_force > 0.0f)) j->linear_vel_impulse = (ek_vec2_t){ 0.0f, 0.0f };
        if (!(j->max_spring_torque > 0.0f && j->angular_hertz > 0.0f)) j->angular_spring_impulse = 0.0f;
        if (!(j->max_velocity_torque > 0.0f)) j->angular_vel_impulse = 0.0f;
      }
    } break;

    case EK_PHYS2D_JOINT_MOVER: {
      ek_phys2d_mover_joint_t *j = &base->mover;
      base->inv_ia = 0.0f;
      base->inv_ib = 0.0f;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      f32 k = mA + mB;
      j->linear_mass = k > 0.0f ? 1.0f / k : 0.0f;
      if (!w->enable_warm_starting) j->linear_vel_impulse = (ek_vec2_t){ 0.0f, 0.0f };
    } break;

    case EK_PHYS2D_JOINT_POGO: {
      ek_phys2d_pogo_joint_t *j = &base->pogo;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      j->delta_center = dc;
      f32 cr_a = ek_phys2d_cross(fa.p, j->normal);
      f32 cr_b = ek_phys2d_cross(fb.p, j->normal);
      f32 k = mA + mB + iA * cr_a * cr_a + iB * cr_b * cr_b;
      j->linear_mass = k > 0.0f ? 1.0f / k : 0.0f;
      if (!w->enable_warm_starting) j->impulse = 0.0f;
    } break;

    case EK_PHYS2D_JOINT_PRISMATIC: {
      ek_phys2d_prismatic_joint_t *j = &base->prismatic;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      j->delta_center = dc;
      j->spring_softness = ek_phys_make_soft(j->hertz, j->damping_ratio, h);
      if (!w->enable_warm_starting) {
        j->impulse = (ek_vec2_t){ 0.0f, 0.0f };
        j->spring_impulse = j->motor_impulse = j->lower_impulse = j->upper_impulse = 0.0f;
      }
    } break;

    case EK_PHYS2D_JOINT_REVOLUTE: {
      ek_phys2d_revolute_joint_t *j = &base->revolute;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      j->delta_center = dc;
      f32 k = iA + iB;
      j->axial_mass = k > 0.0f ? 1.0f / k : 0.0f;
      j->spring_softness = ek_phys_make_soft(j->hertz, j->damping_ratio, h);
      if (!w->enable_warm_starting) {
        j->linear_impulse = (ek_vec2_t){ 0.0f, 0.0f };
        j->spring_impulse = j->motor_impulse = j->lower_impulse = j->upper_impulse = 0.0f;
      }
    } break;

    case EK_PHYS2D_JOINT_WELD: {
      ek_phys2d_weld_joint_t *j = &base->weld;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      j->delta_center = dc;
      f32 ka = iA + iB;
      j->axial_mass = ka > 0.0f ? 1.0f / ka : 0.0f;
      j->linear_spring = j->linear_hertz == 0.0f
        ? base->constraint_softness
        : ek_phys_make_soft(j->linear_hertz, j->linear_damping_ratio, h);
      j->angular_spring = j->angular_hertz == 0.0f
        ? base->constraint_softness
        : ek_phys_make_soft(j->angular_hertz, j->angular_damping_ratio, h);
      if (!w->enable_warm_starting) {
        j->linear_impulse = (ek_vec2_t){ 0.0f, 0.0f };
        j->angular_impulse = 0.0f;
      }
    } break;

    case EK_PHYS2D_JOINT_WHEEL: {
      ek_phys2d_wheel_joint_t *j = &base->wheel;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      j->delta_center = dc;
      ek_vec2_t d = ek_vec2_add(dc, ek_vec2_sub(fb.p, fa.p));
      ek_vec2_t axis_a = { fa.q.c, fa.q.s };
      ek_vec2_t perp_a = ek_phys2d_left_perp(axis_a);
      f32 s1 = ek_phys2d_cross(ek_vec2_add(d, fa.p), perp_a);
      f32 s2 = ek_phys2d_cross(fb.p, perp_a);
      f32 kp = mA + mB + iA * s1 * s1 + iB * s2 * s2;
      j->perp_mass = kp > 0.0f ? 1.0f / kp : 0.0f;
      f32 a1 = ek_phys2d_cross(ek_vec2_add(d, fa.p), axis_a);
      f32 a2 = ek_phys2d_cross(fb.p, axis_a);
      f32 ka = mA + mB + iA * a1 * a1 + iB * a2 * a2;
      j->axial_mass = ka > 0.0f ? 1.0f / ka : 0.0f;
      j->spring_softness = ek_phys_make_soft(j->hertz, j->damping_ratio, h);
      f32 km = iA + iB;
      j->motor_mass = km > 0.0f ? 1.0f / km : 0.0f;
      if (!w->enable_warm_starting) {
        j->perp_impulse = j->spring_impulse = j->motor_impulse = j->lower_impulse = j->upper_impulse = 0.0f;
      }
    } break;

    case EK_PHYS2D_JOINT_MOTION_LOCK: {
      ek_phys2d_motion_lock_joint_t *j = &base->motion_lock;
      j->index_a = idx_a;
      j->index_b = idx_b;
      j->frame_a = fa;
      j->frame_b = fb;
      ek_vec2_t pos_a = ek_vec2_add(sima->center, fa.p);
      ek_vec2_t pos_b = ek_vec2_add(simb->center, fb.p);
      j->separation = ek_vec2_sub(pos_b, pos_a);
      bool anchor_at_center_b = (fb.p.x == 0.0f && fb.p.y == 0.0f);
      j->diagonal = (iA == 0.0f) && (iB == 0.0f || anchor_at_center_b);
      if (!w->enable_warm_starting) j->impulse = (ek_vec2_t){ 0.0f, 0.0f };
    } break;

    default: break;
  }
}

// ---------------------------------------------------------------------------
// Warm Start (Runs at start of each sub-step)

void ek_phys2d_joint_warm_start(ek_phys2d_joint_sim_t *base, ek_phys2d_body_state_t *states) {
  if (base->type == EK_PHYS2D_JOINT_FILTER) return;
  f32 mA = base->inv_mass_a, mB = base->inv_mass_b;
  f32 iA = base->inv_ia, iB = base->inv_ib;
  ek_phys2d_body_state_t dummy = ek_phys2d_dummy_state();

  switch (base->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      ek_phys2d_distance_joint_t *j = &base->distance;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->anchor_a);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->anchor_b);
      ek_vec2_t ds = ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), ek_vec2_sub(rB, rA));
      ek_vec2_t axis = ek_phys2d_safe_norm(ek_vec2_add(j->delta_center, ds));
      f32 axial = j->impulse + j->lower_impulse - j->upper_impulse + j->motor_impulse;
      ek_vec2_t P = { axial * axis.x, axial * axis.y };
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, P);
        sA->angular_velocity -= iA * ek_phys2d_cross(rA, P);
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, P);
        sB->angular_velocity += iB * ek_phys2d_cross(rB, P);
      }
    } break;

    case EK_PHYS2D_JOINT_MOTOR: {
      ek_phys2d_motor_joint_t *j = &base->motor;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t P = ek_vec2_add(j->linear_vel_impulse, j->linear_spring_impulse);
      f32 ang = j->angular_vel_impulse + j->angular_spring_impulse;
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, P);
        sA->angular_velocity -= iA * (ek_phys2d_cross(rA, P) + ang);
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, P);
        sB->angular_velocity += iB * (ek_phys2d_cross(rB, P) + ang);
      }
    } break;

    case EK_PHYS2D_JOINT_MOVER: {
      ek_phys2d_mover_joint_t *j = &base->mover;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, j->linear_vel_impulse);
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, j->linear_vel_impulse);
    } break;

    case EK_PHYS2D_JOINT_POGO: {
      ek_phys2d_pogo_joint_t *j = &base->pogo;
      if (j->hertz == 0.0f) { j->impulse = 0.0f; return; }
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t P = { j->impulse * j->normal.x, j->impulse * j->normal.y };
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, P);
        sA->angular_velocity -= iA * ek_phys2d_cross(rA, P);
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, P);
        sB->angular_velocity += iB * ek_phys2d_cross(rB, P);
      }
    } break;

    case EK_PHYS2D_JOINT_PRISMATIC: {
      ek_phys2d_prismatic_joint_t *j = &base->prismatic;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t d = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), j->delta_center), ek_vec2_sub(rB, rA));
      ek_vec2_t axis_a = ek_phys2d_rot_vec(sA->delta_rotation, (ek_vec2_t){ j->frame_a.q.c, j->frame_a.q.s });
      ek_vec2_t perp_a = ek_phys2d_left_perp(axis_a);
      ek_vec2_t rAd = ek_vec2_add(rA, d);
      f32 a1 = ek_phys2d_cross(rAd, axis_a), a2 = ek_phys2d_cross(rB, axis_a);
      f32 s1 = ek_phys2d_cross(rAd, perp_a), s2 = ek_phys2d_cross(rB, perp_a);
      f32 axial = j->spring_impulse + j->motor_impulse + j->lower_impulse - j->upper_impulse;
      f32 perp = j->impulse.x, ang = j->impulse.y;
      ek_vec2_t P = { axial * axis_a.x + perp * perp_a.x, axial * axis_a.y + perp * perp_a.y };
      f32 LA = axial * a1 + perp * s1 + ang;
      f32 LB = axial * a2 + perp * s2 + ang;
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, P);
        sA->angular_velocity -= iA * LA;
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, P);
        sB->angular_velocity += iB * LB;
      }
    } break;

    case EK_PHYS2D_JOINT_REVOLUTE: {
      ek_phys2d_revolute_joint_t *j = &base->revolute;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      f32 axial = j->spring_impulse + j->motor_impulse + j->lower_impulse - j->upper_impulse;
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, j->linear_impulse);
        sA->angular_velocity -= iA * (ek_phys2d_cross(rA, j->linear_impulse) + axial);
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, j->linear_impulse);
        sB->angular_velocity += iB * (ek_phys2d_cross(rB, j->linear_impulse) + axial);
      }
    } break;

    case EK_PHYS2D_JOINT_WELD: {
      ek_phys2d_weld_joint_t *j = &base->weld;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, j->linear_impulse);
        sA->angular_velocity -= iA * (ek_phys2d_cross(rA, j->linear_impulse) + j->angular_impulse);
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, j->linear_impulse);
        sB->angular_velocity += iB * (ek_phys2d_cross(rB, j->linear_impulse) + j->angular_impulse);
      }
    } break;

    case EK_PHYS2D_JOINT_WHEEL: {
      ek_phys2d_wheel_joint_t *j = &base->wheel;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t d = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), j->delta_center), ek_vec2_sub(rB, rA));
      ek_vec2_t axis_a = ek_phys2d_rot_vec(sA->delta_rotation, (ek_vec2_t){ j->frame_a.q.c, j->frame_a.q.s });
      ek_vec2_t perp_a = ek_phys2d_left_perp(axis_a);
      ek_vec2_t rAd = ek_vec2_add(rA, d);
      f32 a1 = ek_phys2d_cross(rAd, axis_a), a2 = ek_phys2d_cross(rB, axis_a);
      f32 s1 = ek_phys2d_cross(rAd, perp_a), s2 = ek_phys2d_cross(rB, perp_a);
      f32 axial = j->spring_impulse + j->lower_impulse - j->upper_impulse;
      ek_vec2_t P = { axial * axis_a.x + j->perp_impulse * perp_a.x, axial * axis_a.y + j->perp_impulse * perp_a.y };
      f32 LA = axial * a1 + j->perp_impulse * s1 + j->motor_impulse;
      f32 LB = axial * a2 + j->perp_impulse * s2 + j->motor_impulse;
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, P);
        sA->angular_velocity -= iA * LA;
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, P);
        sB->angular_velocity += iB * LB;
      }
    } break;

    case EK_PHYS2D_JOINT_MOTION_LOCK: {
      ek_phys2d_motion_lock_joint_t *j = &base->motion_lock;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t dpA = ek_vec2_add(sA->delta_position, ek_vec2_sub(rA, j->frame_a.p));
      ek_vec2_t dpB = ek_vec2_add(sB->delta_position, ek_vec2_sub(rB, j->frame_b.p));
      ek_vec2_t d = ek_vec2_add(j->separation, ek_vec2_sub(dpB, dpA));
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sA->delta_rotation, j->frame_a.q);
      ek_vec2_t P = ek_phys2d_rot_vec(qA, j->impulse);
      f32 LA = ek_phys2d_cross(ek_vec2_add(rA, d), P);
      f32 LB = ek_phys2d_cross(rB, P);
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sA->linear_velocity = ek_phys2d_mul_sub(sA->linear_velocity, mA, P);
        sA->angular_velocity -= iA * LA;
      }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) {
        sB->linear_velocity = ek_phys2d_mul_add(sB->linear_velocity, mB, P);
        sB->angular_velocity += iB * LB;
      }
    } break;

    default: break;
  }
}

// ---------------------------------------------------------------------------
// Solve (Runs during both bias pass and relax pass of every sub-step)

static bool ek_phys2d_joint_check_thresholds(const ek_phys2d_joint_sim_t *base, f32 inv_h, ek_phys_bitset_t *jbits) {
  if (!jbits) return false;
  bool check_f = base->force_threshold < FLT_MAX;
  bool check_t = base->torque_threshold < FLT_MAX;
  if (!check_f && !check_t) return false;

  f32 f_mag = 0.0f;
  f32 t_mag = 0.0f;
  switch (base->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      const ek_phys2d_distance_joint_t *j = &base->distance;
      f_mag = ek_absf(j->impulse + j->lower_impulse - j->upper_impulse + j->motor_impulse) * inv_h;
    } break;
    case EK_PHYS2D_JOINT_MOTOR: {
      const ek_phys2d_motor_joint_t *j = &base->motor;
      f_mag = ek_vec2_length(ek_vec2_add(j->linear_vel_impulse, j->linear_spring_impulse)) * inv_h;
      t_mag = ek_absf(j->angular_vel_impulse + j->angular_spring_impulse) * inv_h;
    } break;
    case EK_PHYS2D_JOINT_MOVER:
      f_mag = ek_vec2_length(base->mover.linear_vel_impulse) * inv_h;
      break;
    case EK_PHYS2D_JOINT_POGO:
      f_mag = ek_absf(base->pogo.impulse) * inv_h;
      break;
    case EK_PHYS2D_JOINT_PRISMATIC: {
      const ek_phys2d_prismatic_joint_t *j = &base->prismatic;
      f32 ax = j->motor_impulse + j->lower_impulse - j->upper_impulse;
      f_mag = ek_sqrtf(j->impulse.x * j->impulse.x + ax * ax) * inv_h;
      t_mag = ek_absf(j->impulse.y) * inv_h;
    } break;
    case EK_PHYS2D_JOINT_REVOLUTE: {
      const ek_phys2d_revolute_joint_t *j = &base->revolute;
      f_mag = ek_vec2_length(j->linear_impulse) * inv_h;
      t_mag = ek_absf(j->motor_impulse + j->lower_impulse - j->upper_impulse) * inv_h;
    } break;
    case EK_PHYS2D_JOINT_WELD:
      f_mag = ek_vec2_length(base->weld.linear_impulse) * inv_h;
      t_mag = ek_absf(base->weld.angular_impulse) * inv_h;
      break;
    case EK_PHYS2D_JOINT_WHEEL: {
      const ek_phys2d_wheel_joint_t *j = &base->wheel;
      f32 ax = j->spring_impulse + j->lower_impulse - j->upper_impulse;
      f_mag = ek_sqrtf(j->perp_impulse * j->perp_impulse + ax * ax) * inv_h;
      t_mag = ek_absf(j->motor_impulse) * inv_h;
    } break;
    case EK_PHYS2D_JOINT_MOTION_LOCK:
      f_mag = ek_vec2_length(base->motion_lock.impulse) * inv_h;
      break;
    default: break;
  }

  if ((check_f && f_mag >= base->force_threshold) || (check_t && t_mag >= base->torque_threshold)) {
    ek_phys_bitset_set(jbits, (u32)base->joint_id);
    return true;
  }
  return false;
}

bool ek_phys2d_joint_solve(const ek_phys2d_world_t *w, ek_phys2d_joint_sim_t *base, ek_phys2d_body_state_t *states,
                       f32 h, f32 inv_h, bool use_bias, ek_phys_bitset_t *joint_event_bits) {
  if (base->type == EK_PHYS2D_JOINT_FILTER) return false;

  f32 mA = base->inv_mass_a, mB = base->inv_mass_b;
  f32 iA = base->inv_ia, iB = base->inv_ib;
  ek_phys2d_body_state_t dummy = ek_phys2d_dummy_state();

  switch (base->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      ek_phys2d_distance_joint_t *j = &base->distance;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->anchor_a);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->anchor_b);
      ek_vec2_t ds = ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), ek_vec2_sub(rB, rA));
      ek_vec2_t sep = ek_vec2_add(j->delta_center, ds);
      f32 len = ek_vec2_length(sep);
      ek_vec2_t axis = ek_phys2d_safe_norm(sep);

      if (j->enable_spring && (j->min_length < j->max_length || !j->enable_limit)) {
        if (j->hertz > 0.0f) {
          ek_vec2_t vr = ek_vec2_add(ek_vec2_sub(vB, vA), ek_vec2_sub(ek_phys2d_cross_sv(wB, rB), ek_phys2d_cross_sv(wA, rA)));
          f32 cdot = ek_vec2_dot(axis, vr);
          f32 c = len - j->length;
          f32 bias = j->distance_softness.bias_rate * c;
          f32 m = j->distance_softness.mass_scale * j->axial_mass;
          f32 old_imp = j->impulse;
          f32 imp = -m * (cdot + bias) - j->distance_softness.impulse_scale * old_imp;
          f32 lo_imp = j->lower_spring_force <= -FLT_MAX * 0.5f ? -FLT_MAX : j->lower_spring_force * h;
          f32 hi_imp = j->upper_spring_force >= FLT_MAX * 0.5f ? FLT_MAX : j->upper_spring_force * h;
          j->impulse = ek_phys_clampf(j->impulse + imp, lo_imp, hi_imp);
          imp = j->impulse - old_imp;
          ek_vec2_t P = { imp * axis.x, imp * axis.y };
          vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * ek_phys2d_cross(rA, P);
          vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * ek_phys2d_cross(rB, P);
        }
        if (j->enable_motor) {
          ek_vec2_t vr = ek_vec2_add(ek_vec2_sub(vB, vA), ek_vec2_sub(ek_phys2d_cross_sv(wB, rB), ek_phys2d_cross_sv(wA, rA)));
          f32 cdot = ek_vec2_dot(axis, vr);
          f32 imp = j->axial_mass * (j->motor_speed - cdot);
          f32 old_imp = j->motor_impulse;
          f32 lim = h * j->max_motor_force;
          j->motor_impulse = ek_phys_clampf(j->motor_impulse + imp, -lim, lim);
          imp = j->motor_impulse - old_imp;
          ek_vec2_t P = { imp * axis.x, imp * axis.y };
          vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * ek_phys2d_cross(rA, P);
          vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * ek_phys2d_cross(rB, P);
        }
        if (j->enable_limit) {
          // Lower limit
          {
            ek_vec2_t vr = ek_vec2_add(ek_vec2_sub(vB, vA), ek_vec2_sub(ek_phys2d_cross_sv(wB, rB), ek_phys2d_cross_sv(wA, rA)));
            f32 cdot = ek_vec2_dot(axis, vr);
            f32 c = len - j->min_length;
            f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (c > 0.0f) { bias = c * inv_h; }
            else if (use_bias) {
              bias = base->constraint_softness.bias_rate * c;
              ms = base->constraint_softness.mass_scale;
              is = base->constraint_softness.impulse_scale;
            }
            f32 imp = -ms * j->axial_mass * (cdot + bias) - is * j->lower_impulse;
            f32 ni = ek_phys_maxf(0.0f, j->lower_impulse + imp);
            imp = ni - j->lower_impulse;
            j->lower_impulse = ni;
            ek_vec2_t P = { imp * axis.x, imp * axis.y };
            vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * ek_phys2d_cross(rA, P);
            vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * ek_phys2d_cross(rB, P);
          }
          // Upper limit
          {
            ek_vec2_t vr = ek_vec2_add(ek_vec2_sub(vA, vB), ek_vec2_sub(ek_phys2d_cross_sv(wA, rA), ek_phys2d_cross_sv(wB, rB)));
            f32 cdot = ek_vec2_dot(axis, vr);
            f32 c = j->max_length - len;
            f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (c > 0.0f) { bias = c * inv_h; }
            else if (use_bias) {
              bias = base->constraint_softness.bias_rate * c;
              ms = base->constraint_softness.mass_scale;
              is = base->constraint_softness.impulse_scale;
            }
            f32 imp = -ms * j->axial_mass * (cdot + bias) - is * j->upper_impulse;
            f32 ni = ek_phys_maxf(0.0f, j->upper_impulse + imp);
            imp = ni - j->upper_impulse;
            j->upper_impulse = ni;
            ek_vec2_t P = { -imp * axis.x, -imp * axis.y };
            vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * ek_phys2d_cross(rA, P);
            vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * ek_phys2d_cross(rB, P);
          }
        }
      } else {
        // Rigid distance constraint
        ek_vec2_t vr = ek_vec2_add(ek_vec2_sub(vB, vA), ek_vec2_sub(ek_phys2d_cross_sv(wB, rB), ek_phys2d_cross_sv(wA, rA)));
        f32 cdot = ek_vec2_dot(axis, vr);
        f32 c = len - j->length;
        f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
        if (use_bias) {
          bias = base->constraint_softness.bias_rate * c;
          ms = base->constraint_softness.mass_scale;
          is = base->constraint_softness.impulse_scale;
        }
        f32 imp = -ms * j->axial_mass * (cdot + bias) - is * j->impulse;
        j->impulse += imp;
        ek_vec2_t P = { imp * axis.x, imp * axis.y };
        vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * ek_phys2d_cross(rA, P);
        vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * ek_phys2d_cross(rB, P);
      }

      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_MOTOR: {
      ek_phys2d_motor_joint_t *j = &base->motor;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;

      if (j->max_spring_torque > 0.0f && j->angular_hertz > 0.0f) {
        ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sA->delta_rotation, j->frame_a.q);
        ek_phys2d_rot_t qB = ek_phys2d_rot_mul(sB->delta_rotation, j->frame_b.q);
        f32 c = ek_phys2d_rot_angle(ek_phys2d_rot_inv_mul(qA, qB));
        f32 bias = j->angular_spring.bias_rate * c;
        f32 cdot = wB - wA;
        f32 lim = h * j->max_spring_torque;
        f32 old_imp = j->angular_spring_impulse;
        f32 imp = -j->angular_spring.mass_scale * j->angular_mass * (cdot + bias) - j->angular_spring.impulse_scale * old_imp;
        j->angular_spring_impulse = ek_phys_clampf(old_imp + imp, -lim, lim);
        imp = j->angular_spring_impulse - old_imp;
        wA -= iA * imp;
        wB += iB * imp;
      }
      if (j->max_velocity_torque > 0.0f) {
        f32 cdot = wB - wA - j->angular_velocity;
        f32 imp = -j->angular_mass * cdot;
        f32 lim = h * j->max_velocity_torque;
        f32 old_imp = j->angular_vel_impulse;
        j->angular_vel_impulse = ek_phys_clampf(old_imp + imp, -lim, lim);
        imp = j->angular_vel_impulse - old_imp;
        wA -= iA * imp;
        wB += iB * imp;
      }

      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);

      if (j->max_spring_force > 0.0f && j->linear_hertz > 0.0f) {
        ek_vec2_t c = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), ek_vec2_sub(rB, rA)), j->delta_center);
        ek_vec2_t bias = { j->linear_spring.bias_rate * c.x, j->linear_spring.bias_rate * c.y };
        ek_vec2_t cdot = ek_vec2_add(ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA))), bias);
        ek_phys2d_mat2_t kl;
        kl.cx.x = mA + mB + rA.y * rA.y * iA + rB.y * rB.y * iB;
        kl.cx.y = -rA.y * rA.x * iA - rB.y * rB.x * iB;
        kl.cy.x = kl.cx.y;
        kl.cy.y = mA + mB + rA.x * rA.x * iA + rB.x * rB.x * iB;
        j->linear_mass = ek_phys2d_mat2_inv(kl);
        ek_vec2_t b = ek_phys2d_mat2_mul(j->linear_mass, cdot);
        ek_vec2_t old_imp = j->linear_spring_impulse;
        ek_vec2_t imp = {
          -j->linear_spring.mass_scale * b.x - j->linear_spring.impulse_scale * old_imp.x,
          -j->linear_spring.mass_scale * b.y - j->linear_spring.impulse_scale * old_imp.y,
        };
        f32 lim = h * j->max_spring_force;
        j->linear_spring_impulse = ek_vec2_add(j->linear_spring_impulse, imp);
        if (ek_phys2d_len_sq(j->linear_spring_impulse) > lim * lim) {
          ek_vec2_t n = ek_phys2d_safe_norm(j->linear_spring_impulse);
          j->linear_spring_impulse = (ek_vec2_t){ n.x * lim, n.y * lim };
        }
        imp = ek_vec2_sub(j->linear_spring_impulse, old_imp);
        vA = ek_phys2d_mul_sub(vA, mA, imp); wA -= iA * ek_phys2d_cross(rA, imp);
        vB = ek_phys2d_mul_add(vB, mB, imp); wB += iB * ek_phys2d_cross(rB, imp);
      }

      if (j->max_velocity_force > 0.0f) {
        ek_vec2_t cdot = ek_vec2_sub(ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA))), j->linear_velocity);
        ek_vec2_t b = ek_phys2d_mat2_mul(j->linear_mass, cdot);
        ek_vec2_t imp = { -b.x, -b.y };
        ek_vec2_t old_imp = j->linear_vel_impulse;
        f32 lim = h * j->max_velocity_force;
        j->linear_vel_impulse = ek_vec2_add(j->linear_vel_impulse, imp);
        if (ek_phys2d_len_sq(j->linear_vel_impulse) > lim * lim) {
          ek_vec2_t n = ek_phys2d_safe_norm(j->linear_vel_impulse);
          j->linear_vel_impulse = (ek_vec2_t){ n.x * lim, n.y * lim };
        }
        imp = ek_vec2_sub(j->linear_vel_impulse, old_imp);
        vA = ek_phys2d_mul_sub(vA, mA, imp); wA -= iA * ek_phys2d_cross(rA, imp);
        vB = ek_phys2d_mul_add(vB, mB, imp); wB += iB * ek_phys2d_cross(rB, imp);
      }

      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_MOVER: {
      ek_phys2d_mover_joint_t *j = &base->mover;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      if (j->max_velocity_force.x > 0.0f || j->max_velocity_force.y > 0.0f) {
        ek_vec2_t cdot = ek_vec2_sub(ek_vec2_sub(vB, vA), j->linear_velocity);
        ek_vec2_t imp = { -j->linear_mass * cdot.x, -j->linear_mass * cdot.y };
        ek_vec2_t old_imp = j->linear_vel_impulse;
        ek_vec2_t lim = { h * j->max_velocity_force.x, h * j->max_velocity_force.y };
        j->linear_vel_impulse.x = ek_phys_clampf(old_imp.x + imp.x, -lim.x, lim.x);
        j->linear_vel_impulse.y = ek_phys_clampf(old_imp.y + imp.y, -lim.y, lim.y);
        imp = ek_vec2_sub(j->linear_vel_impulse, old_imp);
        vA = ek_phys2d_mul_sub(vA, mA, imp);
        vB = ek_phys2d_mul_add(vB, mB, imp);
      } else {
        j->linear_vel_impulse = (ek_vec2_t){ 0.0f, 0.0f };
      }
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) sA->linear_velocity = vA;
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) sB->linear_velocity = vB;
    } break;

    case EK_PHYS2D_JOINT_POGO: {
      ek_phys2d_pogo_joint_t *j = &base->pogo;
      if (j->hertz == 0.0f) { j->impulse = 0.0f; break; }
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      f32 bias = 0.0f;
      if (use_bias) {
        ek_vec2_t d = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), ek_vec2_sub(rB, rA)), j->delta_center);
        ek_vec2_t pogo_axis = { -j->frame_b.q.s, j->frame_b.q.c }; // rotate (0,1) by frame_b.q
        f32 c = ek_vec2_dot(pogo_axis, d) - j->rest_length;
        j->velocity = ek_phys_spring_damper(j->hertz, j->damping_ratio, c, j->velocity, h);
        bias = -j->velocity;
      }
      ek_vec2_t vr = ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA)));
      f32 cdot = ek_vec2_dot(j->normal, vr);
      f32 max_tens = h * j->max_tension_force;
      f32 max_comp = h * j->max_compression_force;
      f32 old_imp = j->impulse;
      f32 imp = -j->linear_mass * (cdot + bias);
      j->impulse = ek_phys_clampf(old_imp + imp, -max_tens, max_comp);
      imp = j->impulse - old_imp;
      ek_vec2_t P = { imp * j->normal.x, imp * j->normal.y };
      vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * ek_phys2d_cross(rA, P);
      vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * ek_phys2d_cross(rB, P);
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_PRISMATIC: {
      ek_phys2d_prismatic_joint_t *j = &base->prismatic;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sA->delta_rotation, j->frame_a.q);
      ek_phys2d_rot_t qB = ek_phys2d_rot_mul(sB->delta_rotation, j->frame_b.q);
      ek_phys2d_rot_t rel_q = ek_phys2d_rot_inv_mul(qA, qB);
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t d = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), j->delta_center), ek_vec2_sub(rB, rA));
      ek_vec2_t axis_a = ek_phys2d_rot_vec(sA->delta_rotation, (ek_vec2_t){ j->frame_a.q.c, j->frame_a.q.s });
      f32 translation = ek_vec2_dot(axis_a, d);
      ek_vec2_t rAd = ek_vec2_add(rA, d);
      f32 a1 = ek_phys2d_cross(rAd, axis_a), a2 = ek_phys2d_cross(rB, axis_a);
      f32 k = mA + mB + iA * a1 * a1 + iB * a2 * a2;
      f32 axial_mass = k > 0.0f ? 1.0f / k : 0.0f;
      ek_phys_softness_t soft = base->constraint_softness;

      if (j->enable_spring) {
        f32 c = translation - j->target_translation;
        f32 bias = j->spring_softness.bias_rate * c;
        f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vB, vA)) + a2 * wB - a1 * wA;
        f32 di = -j->spring_softness.mass_scale * axial_mass * (cdot + bias) - j->spring_softness.impulse_scale * j->spring_impulse;
        j->spring_impulse += di;
        ek_vec2_t P = { di * axis_a.x, di * axis_a.y };
        vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (di * a1);
        vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (di * a2);
      }
      if (j->enable_motor) {
        f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vB, vA)) + a2 * wB - a1 * wA;
        f32 imp = axial_mass * (j->motor_speed - cdot);
        f32 old_imp = j->motor_impulse;
        f32 lim = h * j->max_motor_force;
        j->motor_impulse = ek_phys_clampf(old_imp + imp, -lim, lim);
        imp = j->motor_impulse - old_imp;
        ek_vec2_t P = { imp * axis_a.x, imp * axis_a.y };
        vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (imp * a1);
        vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (imp * a2);
      }
      if (j->enable_limit) {
        f32 spec_d = 0.25f * (j->upper_translation - j->lower_translation);
        f32 safe = w->length_units_per_meter;
        // Lower limit
        {
          f32 c = translation - j->lower_translation;
          if (c < spec_d) {
            f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (c > 0.0f) { bias = ek_phys_minf(c, safe) * inv_h; }
            else if (use_bias) { bias = soft.bias_rate * c; ms = soft.mass_scale; is = soft.impulse_scale; }
            f32 old_imp = j->lower_impulse;
            f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vB, vA)) + a2 * wB - a1 * wA;
            f32 di = -axial_mass * ms * (cdot + bias) - is * old_imp;
            j->lower_impulse = ek_phys_maxf(old_imp + di, 0.0f);
            di = j->lower_impulse - old_imp;
            ek_vec2_t P = { di * axis_a.x, di * axis_a.y };
            vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (di * a1);
            vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (di * a2);
          } else {
            j->lower_impulse = 0.0f;
          }
        }
        // Upper limit
        {
          f32 c = j->upper_translation - translation;
          if (c < spec_d) {
            f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (c > 0.0f) { bias = ek_phys_minf(c, safe) * inv_h; }
            else if (use_bias) { bias = soft.bias_rate * c; ms = soft.mass_scale; is = soft.impulse_scale; }
            f32 old_imp = j->upper_impulse;
            f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vA, vB)) + a1 * wA - a2 * wB;
            f32 di = -axial_mass * ms * (cdot + bias) - is * old_imp;
            j->upper_impulse = ek_phys_maxf(old_imp + di, 0.0f);
            di = j->upper_impulse - old_imp;
            ek_vec2_t P = { di * axis_a.x, di * axis_a.y };
            vA = ek_phys2d_mul_add(vA, mA, P); wA += iA * (di * a1);
            vB = ek_phys2d_mul_sub(vB, mB, P); wB -= iB * (di * a2);
          } else {
            j->upper_impulse = 0.0f;
          }
        }
      }
      // 2x2 block solve: perpendicular + angular
      {
        ek_vec2_t perp_a = ek_phys2d_left_perp(axis_a);
        f32 s1 = ek_phys2d_cross(rAd, perp_a), s2 = ek_phys2d_cross(rB, perp_a);
        ek_vec2_t cdot = { ek_vec2_dot(perp_a, ek_vec2_sub(vB, vA)) + s2 * wB - s1 * wA, wB - wA };
        ek_vec2_t bias = { 0.0f, 0.0f };
        f32 ms = 1.0f, is = 0.0f;
        if (use_bias) {
          bias = (ek_vec2_t){ soft.bias_rate * ek_vec2_dot(perp_a, d), soft.bias_rate * ek_phys2d_rot_angle(rel_q) };
          ms = soft.mass_scale;
          is = soft.impulse_scale;
        }
        f32 k11 = mA + mB + iA * s1 * s1 + iB * s2 * s2;
        f32 k12 = iA * s1 + iB * s2;
        f32 k22 = iA + iB;
        if (k22 == 0.0f) k22 = 1.0f;
        ek_phys2d_mat2_t K = { { k11, k12 }, { k12, k22 } };
        ek_vec2_t b = ek_phys2d_mat2_solve(K, ek_vec2_add(cdot, bias));
        ek_vec2_t di = { -ms * b.x - is * j->impulse.x, -ms * b.y - is * j->impulse.y };
        j->impulse.x += di.x;
        j->impulse.y += di.y;
        ek_vec2_t P = { di.x * perp_a.x, di.x * perp_a.y };
        vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (di.x * s1 + di.y);
        vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (di.x * s2 + di.y);
      }

      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_REVOLUTE: {
      ek_phys2d_revolute_joint_t *j = &base->revolute;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sA->delta_rotation, j->frame_a.q);
      ek_phys2d_rot_t qB = ek_phys2d_rot_mul(sB->delta_rotation, j->frame_b.q);
      ek_phys2d_rot_t rel_q = ek_phys2d_rot_inv_mul(qA, qB);
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t lin_cdot = ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA)));
      f32 ang_cdot = wB - wA;
      f32 axial_imp = 0.0f;
      f32 k = iA + iB;
      bool fixed_rot = (k == 0.0f);

      if (j->enable_spring && !fixed_rot) {
        f32 ang = ek_phys2d_rot_angle(rel_q);
        f32 c = ek_phys2d_unwind_angle(ang - j->target_angle);
        f32 bias = j->spring_softness.bias_rate * c;
        f32 imp = -j->spring_softness.mass_scale * j->axial_mass * (ang_cdot + bias) - j->spring_softness.impulse_scale * j->spring_impulse;
        j->spring_impulse += imp;
        ang_cdot += k * imp;
        axial_imp += imp;
      }
      if (j->enable_motor && !fixed_rot) {
        f32 cdot = ang_cdot - j->motor_speed;
        f32 old_imp = j->motor_impulse;
        f32 lim = h * j->max_motor_torque;
        f32 imp = ek_phys_clampf(-j->axial_mass * cdot, -lim - old_imp, lim - old_imp);
        j->motor_impulse = old_imp + imp;
        ang_cdot += k * imp;
        axial_imp += imp;
      }
      if (j->enable_limit && !fixed_rot) {
        f32 ang = ek_phys2d_rot_angle(rel_q);
        // Lower limit
        {
          f32 c = ang - j->lower_angle;
          f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
          if (c > 0.0f) { bias = c * inv_h; }
          else if (use_bias) {
            bias = base->constraint_softness.bias_rate * c;
            ms = base->constraint_softness.mass_scale;
            is = base->constraint_softness.impulse_scale;
          }
          f32 old_imp = j->lower_impulse;
          f32 imp = ek_phys_maxf(-ms * j->axial_mass * (ang_cdot + bias) - is * old_imp, -old_imp);
          j->lower_impulse = old_imp + imp;
          ang_cdot += k * imp;
          axial_imp += imp;
        }
        // Upper limit
        {
          f32 c = j->upper_angle - ang;
          f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
          if (c > 0.0f) { bias = c * inv_h; }
          else if (use_bias) {
            bias = base->constraint_softness.bias_rate * c;
            ms = base->constraint_softness.mass_scale;
            is = base->constraint_softness.impulse_scale;
          }
          f32 old_imp = j->upper_impulse;
          f32 imp = ek_phys_maxf(-ms * j->axial_mass * (-ang_cdot + bias) - is * old_imp, -old_imp);
          j->upper_impulse = old_imp + imp;
          axial_imp -= imp;
        }
      }
      // Point-to-point constraint
      {
        ek_vec2_t cdot = ek_phys2d_mul_add(lin_cdot, axial_imp, ek_vec2_add(ek_phys2d_cross_sv(iA, rA), ek_phys2d_cross_sv(iB, rB)));
        ek_vec2_t bias = { 0.0f, 0.0f };
        f32 ms = 1.0f, is = 0.0f;
        if (use_bias) {
          ek_vec2_t sep = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), ek_vec2_sub(rB, rA)), j->delta_center);
          bias = (ek_vec2_t){ base->constraint_softness.bias_rate * sep.x, base->constraint_softness.bias_rate * sep.y };
          ms = base->constraint_softness.mass_scale;
          is = base->constraint_softness.impulse_scale;
        }
        ek_phys2d_mat2_t K;
        K.cx.x = mA + mB + rA.y * rA.y * iA + rB.y * rB.y * iB;
        K.cy.x = -rA.y * rA.x * iA - rB.y * rB.x * iB;
        K.cx.y = K.cy.x;
        K.cy.y = mA + mB + rA.x * rA.x * iA + rB.x * rB.x * iB;
        ek_vec2_t b = ek_phys2d_mat2_solve(K, ek_vec2_add(cdot, bias));
        ek_vec2_t imp = { -ms * b.x - is * j->linear_impulse.x, -ms * b.y - is * j->linear_impulse.y };
        j->linear_impulse.x += imp.x;
        j->linear_impulse.y += imp.y;
        vA = ek_phys2d_mul_sub(vA, mA, imp);
        wA -= iA * (ek_phys2d_cross(rA, imp) + axial_imp);
        vB = ek_phys2d_mul_add(vB, mB, imp);
        wB += iB * (ek_phys2d_cross(rB, imp) + axial_imp);
      }

      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_WELD: {
      ek_phys2d_weld_joint_t *j = &base->weld;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
      // Angular constraint
      {
        ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sA->delta_rotation, j->frame_a.q);
        ek_phys2d_rot_t qB = ek_phys2d_rot_mul(sB->delta_rotation, j->frame_b.q);
        f32 ang = ek_phys2d_rot_angle(ek_phys2d_rot_inv_mul(qA, qB));
        f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
        if (use_bias || j->angular_hertz > 0.0f) {
          bias = j->angular_spring.bias_rate * ang;
          ms = j->angular_spring.mass_scale;
          is = j->angular_spring.impulse_scale;
        }
        f32 cdot = wB - wA;
        f32 imp = -ms * j->axial_mass * (cdot + bias) - is * j->angular_impulse;
        j->angular_impulse += imp;
        wA -= iA * imp;
        wB += iB * imp;
      }
      // Linear constraint
      {
        ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
        ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
        ek_vec2_t bias = { 0.0f, 0.0f };
        f32 ms = 1.0f, is = 0.0f;
        if (use_bias || j->linear_hertz > 0.0f) {
          ek_vec2_t c = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), ek_vec2_sub(rB, rA)), j->delta_center);
          bias = (ek_vec2_t){ j->linear_spring.bias_rate * c.x, j->linear_spring.bias_rate * c.y };
          ms = j->linear_spring.mass_scale;
          is = j->linear_spring.impulse_scale;
        }
        ek_vec2_t cdot = ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA)));
        ek_phys2d_mat2_t K;
        K.cx.x = mA + mB + rA.y * rA.y * iA + rB.y * rB.y * iB;
        K.cy.x = -rA.y * rA.x * iA - rB.y * rB.x * iB;
        K.cx.y = K.cy.x;
        K.cy.y = mA + mB + rA.x * rA.x * iA + rB.x * rB.x * iB;
        ek_vec2_t b = ek_phys2d_mat2_solve(K, ek_vec2_add(cdot, bias));
        ek_vec2_t imp = { -ms * b.x - is * j->linear_impulse.x, -ms * b.y - is * j->linear_impulse.y };
        j->linear_impulse.x += imp.x;
        j->linear_impulse.y += imp.y;
        vA = ek_phys2d_mul_sub(vA, mA, imp); wA -= iA * ek_phys2d_cross(rA, imp);
        vB = ek_phys2d_mul_add(vB, mB, imp); wB += iB * ek_phys2d_cross(rB, imp);
      }
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_WHEEL: {
      ek_phys2d_wheel_joint_t *j = &base->wheel;
      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
      bool fixed_rot = (iA + iB == 0.0f);
      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t d = ek_vec2_add(ek_vec2_add(ek_vec2_sub(sB->delta_position, sA->delta_position), j->delta_center), ek_vec2_sub(rB, rA));
      ek_vec2_t axis_a = ek_phys2d_rot_vec(sA->delta_rotation, (ek_vec2_t){ j->frame_a.q.c, j->frame_a.q.s });
      f32 translation = ek_vec2_dot(axis_a, d);
      ek_vec2_t rAd = ek_vec2_add(rA, d);
      f32 a1 = ek_phys2d_cross(rAd, axis_a), a2 = ek_phys2d_cross(rB, axis_a);

      if (j->enable_motor && !fixed_rot) {
        f32 cdot = wB - wA - j->motor_speed;
        f32 imp = -j->motor_mass * cdot;
        f32 old_imp = j->motor_impulse;
        f32 lim = h * j->max_motor_torque;
        j->motor_impulse = ek_phys_clampf(old_imp + imp, -lim, lim);
        imp = j->motor_impulse - old_imp;
        wA -= iA * imp;
        wB += iB * imp;
      }
      if (j->enable_spring) {
        f32 bias = j->spring_softness.bias_rate * translation;
        f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vB, vA)) + a2 * wB - a1 * wA;
        f32 imp = -j->spring_softness.mass_scale * j->axial_mass * (cdot + bias) - j->spring_softness.impulse_scale * j->spring_impulse;
        j->spring_impulse += imp;
        ek_vec2_t P = { imp * axis_a.x, imp * axis_a.y };
        vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (imp * a1);
        vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (imp * a2);
      }
      if (j->enable_limit) {
        // Lower limit
        {
          f32 c = translation - j->lower_translation;
          f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
          if (c > 0.0f) { bias = c * inv_h; }
          else if (use_bias) {
            bias = base->constraint_softness.bias_rate * c;
            ms = base->constraint_softness.mass_scale;
            is = base->constraint_softness.impulse_scale;
          }
          f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vB, vA)) + a2 * wB - a1 * wA;
          f32 imp = -ms * j->axial_mass * (cdot + bias) - is * j->lower_impulse;
          f32 old_imp = j->lower_impulse;
          j->lower_impulse = ek_phys_maxf(old_imp + imp, 0.0f);
          imp = j->lower_impulse - old_imp;
          ek_vec2_t P = { imp * axis_a.x, imp * axis_a.y };
          vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (imp * a1);
          vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (imp * a2);
        }
        // Upper limit
        {
          f32 c = j->upper_translation - translation;
          f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
          if (c > 0.0f) { bias = c * inv_h; }
          else if (use_bias) {
            bias = base->constraint_softness.bias_rate * c;
            ms = base->constraint_softness.mass_scale;
            is = base->constraint_softness.impulse_scale;
          }
          f32 cdot = ek_vec2_dot(axis_a, ek_vec2_sub(vA, vB)) + a1 * wA - a2 * wB;
          f32 imp = -ms * j->axial_mass * (cdot + bias) - is * j->upper_impulse;
          f32 old_imp = j->upper_impulse;
          j->upper_impulse = ek_phys_maxf(old_imp + imp, 0.0f);
          imp = j->upper_impulse - old_imp;
          ek_vec2_t P = { imp * axis_a.x, imp * axis_a.y };
          vA = ek_phys2d_mul_add(vA, mA, P); wA += iA * (imp * a1);
          vB = ek_phys2d_mul_sub(vB, mB, P); wB -= iB * (imp * a2);
        }
      }
      // Point-to-line constraint
      {
        ek_vec2_t perp_a = ek_phys2d_left_perp(axis_a);
        f32 bias = 0.0f, ms = 1.0f, is = 0.0f;
        if (use_bias) {
          bias = base->constraint_softness.bias_rate * ek_vec2_dot(perp_a, d);
          ms = base->constraint_softness.mass_scale;
          is = base->constraint_softness.impulse_scale;
        }
        f32 s1 = ek_phys2d_cross(rAd, perp_a), s2 = ek_phys2d_cross(rB, perp_a);
        f32 cdot = ek_vec2_dot(perp_a, ek_vec2_sub(vB, vA)) + s2 * wB - s1 * wA;
        f32 imp = -ms * j->perp_mass * (cdot + bias) - is * j->perp_impulse;
        j->perp_impulse += imp;
        ek_vec2_t P = { imp * perp_a.x, imp * perp_a.y };
        vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * (imp * s1);
        vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * (imp * s2);
      }
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    case EK_PHYS2D_JOINT_MOTION_LOCK: {
      ek_phys2d_motion_lock_joint_t *j = &base->motion_lock;
      u32 axis_indices[2];
      u32 count = 0u;
      if (j->lock_linear_x) axis_indices[count++] = 0u;
      if (j->lock_linear_y) axis_indices[count++] = 1u;
      if (count == 0u) break;

      ek_phys2d_body_state_t *sA = j->index_a == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_a];
      ek_phys2d_body_state_t *sB = j->index_b == EK_PHYS2D_NULL_INDEX ? &dummy : &states[j->index_b];
      ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
      f32 wA = sA->angular_velocity, wB = sB->angular_velocity;

      f32 ms = 1.0f, is = 0.0f, br = 0.0f;
      if (use_bias) {
        ms = base->constraint_softness.mass_scale;
        is = base->constraint_softness.impulse_scale;
        br = base->constraint_softness.bias_rate;
      }

      ek_vec2_t rA = ek_phys2d_rot_vec(sA->delta_rotation, j->frame_a.p);
      ek_vec2_t rB = ek_phys2d_rot_vec(sB->delta_rotation, j->frame_b.p);
      ek_vec2_t dpA = ek_vec2_add(sA->delta_position, ek_vec2_sub(rA, j->frame_a.p));
      ek_vec2_t dpB = ek_vec2_add(sB->delta_position, ek_vec2_sub(rB, j->frame_b.p));
      ek_vec2_t d = ek_vec2_add(j->separation, ek_vec2_sub(dpB, dpA));
      ek_vec2_t rAd = ek_vec2_add(rA, d);
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sA->delta_rotation, j->frame_a.q);
      ek_vec2_t all_axes[2] = { { qA.c, qA.s }, { -qA.s, qA.c } };
      ek_vec2_t v_rel = ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rAd)));

      ek_vec2_t axes[2];
      f32 s1[2], s2[2], rhs[2];
      f32 old_imp[2] = { j->impulse.x, j->impulse.y };
      f32 imp[2] = { 0.0f, 0.0f };
      for (u32 i = 0u; i < count; i++) {
        axes[i] = all_axes[axis_indices[i]];
        s1[i] = ek_phys2d_cross(rAd, axes[i]);
        s2[i] = ek_phys2d_cross(rB, axes[i]);
        rhs[i] = ek_vec2_dot(v_rel, axes[i]) + br * ek_vec2_dot(d, axes[i]);
      }

      f32 m = mA + mB;
      if (j->diagonal) {
        f32 inv_m = m > 0.0f ? 1.0f / m : 0.0f;
        for (u32 i = 0u; i < count; i++) imp[i] = -ms * inv_m * rhs[i] - is * old_imp[axis_indices[i]];
      } else {
        f32 sol[2] = { 0.0f, 0.0f };
        if (count == 1u) {
          f32 k = m + iA * s1[0] * s1[0] + iB * s2[0] * s2[0];
          sol[0] = k > 0.0f ? rhs[0] / k : 0.0f;
        } else {
          f32 k11 = m + iA * s1[0] * s1[0] + iB * s2[0] * s2[0];
          f32 k12 = iA * s1[0] * s1[1] + iB * s2[0] * s2[1];
          f32 k22 = m + iA * s1[1] * s1[1] + iB * s2[1] * s2[1];
          ek_phys2d_mat2_t K = { { k11, k12 }, { k12, k22 } };
          ek_vec2_t s = ek_phys2d_mat2_solve(K, (ek_vec2_t){ rhs[0], rhs[1] });
          sol[0] = s.x; sol[1] = s.y;
        }
        for (u32 i = 0u; i < count; i++) imp[i] = -ms * sol[i] - is * old_imp[axis_indices[i]];
      }

      ek_vec2_t P = { 0.0f, 0.0f };
      f32 LA = 0.0f, LB = 0.0f;
      for (u32 i = 0u; i < count; i++) {
        old_imp[axis_indices[i]] += imp[i];
        P = ek_phys2d_mul_add(P, imp[i], axes[i]);
        LA += imp[i] * s1[i];
        LB += imp[i] * s2[i];
      }
      j->impulse = (ek_vec2_t){ old_imp[0], old_imp[1] };
      vA = ek_phys2d_mul_sub(vA, mA, P); wA -= iA * LA;
      vB = ek_phys2d_mul_add(vB, mB, P); wB += iB * LB;
      if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
      if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
    } break;

    default: break;
  }

  if (use_bias && joint_event_bits) {
    return ek_phys2d_joint_check_thresholds(base, inv_h, joint_event_bits);
  }
  return false;
}

// ---------------------------------------------------------------------------
// Public Queries, Reaction Forces/Torques, Runtime Setters

bool ek_phys2d_joint_valid(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  return w && ek_pool_alive(&w->joint_pool, h.v);
}

ek_phys2d_joint_type_t ek_phys2d_joint_get_type(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? j->type : EK_PHYS2D_JOINT_DISTANCE;
}

ek_phys2d_body_h ek_phys2d_joint_get_body_a(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? w->bodies[j->edges[0].body_id].handle : EK_PHYS2D_NULL_BODY;
}

ek_phys2d_body_h ek_phys2d_joint_get_body_b(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? w->bodies[j->edges[1].body_id].handle : EK_PHYS2D_NULL_BODY;
}

ek_phys2d_transform_t ek_phys2d_joint_get_local_frame_a(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? ek_phys2d_joint_get_sim_const(w, j)->local_frame_a : EK_PHYS2D_TRANSFORM_IDENTITY;
}

ek_phys2d_transform_t ek_phys2d_joint_get_local_frame_b(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? ek_phys2d_joint_get_sim_const(w, j)->local_frame_b : EK_PHYS2D_TRANSFORM_IDENTITY;
}

void ek_phys2d_joint_set_local_frame_a(ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_phys2d_transform_t local_frame) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (!j || w->locked) return;
  local_frame.q = ek_phys2d_rot_sanitize(local_frame.q);
  ek_phys2d_joint_get_sim(w, j)->local_frame_a = local_frame;
}

void ek_phys2d_joint_set_local_frame_b(ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_phys2d_transform_t local_frame) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (!j || w->locked) return;
  local_frame.q = ek_phys2d_rot_sanitize(local_frame.q);
  ek_phys2d_joint_get_sim(w, j)->local_frame_b = local_frame;
}

void ek_phys2d_joint_wake_bodies(ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (!j || w->locked) return;
  ek_phys2d_wake_body(w, &w->bodies[j->edges[0].body_id]);
  ek_phys2d_wake_body(w, &w->bodies[j->edges[1].body_id]);
}

void *ek_phys2d_joint_get_user_data(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? j->user_data : NULL;
}

ek_vec2_t ek_phys2d_joint_get_constraint_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  if (!j) return (ek_vec2_t){ 0.0f, 0.0f };
  const ek_phys2d_joint_sim_t *base = ek_phys2d_joint_get_sim_const(w, j);
  f32 inv_h = w->inv_h0;
  const ek_phys2d_body_sim_t *sima = ek_phys2d_get_body_sim_const(w, &w->bodies[base->body_id_a]);
  const ek_phys2d_body_sim_t *simb = ek_phys2d_get_body_sim_const(w, &w->bodies[base->body_id_b]);

  switch (base->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      // Box2D measures in A's frame (relative to A's origin) before taking the axis.
      ek_phys2d_transform_t xa = { { 0.0f, 0.0f }, sima->transform.q };
      ek_phys2d_transform_t xb = { ek_vec2_sub(simb->transform.p, sima->transform.p), simb->transform.q };
      ek_vec2_t pA = ek_phys2d_xform_point(xa, base->local_frame_a.p);
      ek_vec2_t pB = ek_phys2d_xform_point(xb, base->local_frame_b.p);
      ek_vec2_t axis = ek_phys2d_safe_norm(ek_vec2_sub(pB, pA));
      f32 f = (base->distance.impulse + base->distance.lower_impulse - base->distance.upper_impulse + base->distance.motor_impulse) * inv_h;
      return (ek_vec2_t){ f * axis.x, f * axis.y };
    }
    case EK_PHYS2D_JOINT_MOTOR: {
      ek_vec2_t imp = ek_vec2_add(base->motor.linear_vel_impulse, base->motor.linear_spring_impulse);
      return (ek_vec2_t){ inv_h * imp.x, inv_h * imp.y };
    }
    case EK_PHYS2D_JOINT_MOVER:
      return (ek_vec2_t){ inv_h * base->mover.linear_vel_impulse.x, inv_h * base->mover.linear_vel_impulse.y };
    case EK_PHYS2D_JOINT_POGO: {
      f32 f = inv_h * base->pogo.impulse;
      return (ek_vec2_t){ f * base->pogo.normal.x, f * base->pogo.normal.y };
    }
    case EK_PHYS2D_JOINT_PRISMATIC: {
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sima->transform.q, base->local_frame_a.q);
      ek_vec2_t axis = { qA.c, qA.s }, perp = ek_phys2d_left_perp(axis);
      f32 pf = inv_h * base->prismatic.impulse.x;
      f32 af = inv_h * (base->prismatic.motor_impulse + base->prismatic.lower_impulse - base->prismatic.upper_impulse);
      return (ek_vec2_t){ pf * perp.x + af * axis.x, pf * perp.y + af * axis.y };
    }
    case EK_PHYS2D_JOINT_REVOLUTE:
      return (ek_vec2_t){ inv_h * base->revolute.linear_impulse.x, inv_h * base->revolute.linear_impulse.y };
    case EK_PHYS2D_JOINT_WELD:
      return (ek_vec2_t){ inv_h * base->weld.linear_impulse.x, inv_h * base->weld.linear_impulse.y };
    case EK_PHYS2D_JOINT_WHEEL: {
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sima->transform.q, base->local_frame_a.q);
      ek_vec2_t axis = { qA.c, qA.s }, perp = ek_phys2d_left_perp(axis);
      f32 pf = inv_h * base->wheel.perp_impulse;
      f32 af = inv_h * (base->wheel.spring_impulse + base->wheel.lower_impulse - base->wheel.upper_impulse);
      return (ek_vec2_t){ pf * perp.x + af * axis.x, pf * perp.y + af * axis.y };
    }
    case EK_PHYS2D_JOINT_MOTION_LOCK: {
      ek_phys2d_rot_t qA = ek_phys2d_rot_mul(sima->transform.q, base->local_frame_a.q);
      ek_vec2_t f = { inv_h * base->motion_lock.impulse.x, inv_h * base->motion_lock.impulse.y };
      return ek_phys2d_rot_vec(qA, f);
    }
    default: return (ek_vec2_t){ 0.0f, 0.0f };
  }
}

f32 ek_phys2d_joint_get_constraint_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  if (!j) return 0.0f;
  const ek_phys2d_joint_sim_t *base = ek_phys2d_joint_get_sim_const(w, j);
  f32 inv_h = w->inv_h0;
  switch (base->type) {
    case EK_PHYS2D_JOINT_MOTOR:
      return inv_h * (base->motor.angular_vel_impulse + base->motor.angular_spring_impulse);
    case EK_PHYS2D_JOINT_PRISMATIC:
      return inv_h * base->prismatic.impulse.y;
    case EK_PHYS2D_JOINT_REVOLUTE:
      return inv_h * (base->revolute.motor_impulse + base->revolute.lower_impulse - base->revolute.upper_impulse);
    case EK_PHYS2D_JOINT_WELD:
      return inv_h * base->weld.angular_impulse;
    case EK_PHYS2D_JOINT_WHEEL:
      return inv_h * base->wheel.motor_impulse;
    default: return 0.0f;
  }
}

void ek_phys2d_joint_set_user_data(ek_phys2d_world_t *w, ek_phys2d_joint_h h, void *user_data) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (j) j->user_data = user_data;
}

// Box2D's b2Joint_SetCollideConnected: turning it on marks the dynamic body's proxies (the one with fewer shapes
// when both are) as moved so the broadphase finds their pairs again.
void ek_phys2d_joint_set_collide_connected(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool collide) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (!j || w->locked || j->collide_connected == collide) return;
  j->collide_connected = collide;
  ek_phys2d_body_t *ba = &w->bodies[j->edges[0].body_id];
  ek_phys2d_body_t *bb = &w->bodies[j->edges[1].body_id];
  if (collide) {
    s32 shape_id = EK_PHYS2D_NULL_INDEX;
    if (ba->type == EK_PHYS_DYNAMIC && bb->type == EK_PHYS_DYNAMIC) {
      shape_id = ba->shape_count < bb->shape_count ? ba->head_shape_id : bb->head_shape_id;
    } else if (ba->type == EK_PHYS_DYNAMIC) {
      shape_id = ba->head_shape_id;
    } else if (bb->type == EK_PHYS_DYNAMIC) {
      shape_id = bb->head_shape_id;
    }
    while (shape_id != EK_PHYS2D_NULL_INDEX) {
      ek_phys2d_shape_t *s = &w->shapes[shape_id];
      if (s->proxy_key != EK_PHYS2D_NULL_INDEX) ek_phys2d_tree_mark_moved_serial(w->trees[s->proxy_key & 3], s->proxy_key >> 2);
      shape_id = s->next_shape_id;
    }
  } else {
    ek_phys2d_destroy_contacts_between(w, ba->id, bb->id);
  }
}

bool ek_phys2d_joint_get_collide_connected(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? j->collide_connected : false;
}

f32 ek_phys2d_joint_get_linear_separation(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  if (!j) return 0.0f;
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_get_sim_const(w, j);
  // Relative to anchor A, as Box2D does.
  ek_phys2d_transform_t wxa = ek_phys2d_get_body_sim_const(w, &w->bodies[j->edges[0].body_id])->transform;
  ek_phys2d_transform_t wxb = ek_phys2d_get_body_sim_const(w, &w->bodies[j->edges[1].body_id])->transform;
  ek_vec2_t origin = ek_phys2d_xform_point(wxa, b->local_frame_a.p);
  ek_phys2d_transform_t xa = { ek_vec2_sub(wxa.p, origin), wxa.q };
  ek_phys2d_transform_t xb = { ek_vec2_sub(wxb.p, origin), wxb.q };
  ek_vec2_t pA = ek_phys2d_xform_point(xa, b->local_frame_a.p);
  ek_vec2_t pB = ek_phys2d_xform_point(xb, b->local_frame_b.p);
  ek_vec2_t dp = ek_vec2_sub(pB, pA);
  switch (j->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      const ek_phys2d_distance_joint_t *d = &b->distance;
      f32 length = ek_vec2_length(dp);
      if (d->enable_spring) {
        if (d->enable_limit) {
          if (length < d->min_length) return d->min_length - length;
          if (length > d->max_length) return length - d->max_length;
        }
        return 0.0f;
      }
      return ek_absf(length - d->length);
    }
    case EK_PHYS2D_JOINT_MOTION_LOCK: {
      ek_vec2_t local = ek_phys2d_inv_rot_vec(ek_phys2d_rot_mul(xa.q, b->local_frame_a.q), dp);
      local.x = b->motion_lock.lock_linear_x ? local.x : 0.0f;
      local.y = b->motion_lock.lock_linear_y ? local.y : 0.0f;
      return ek_vec2_length(local);
    }
    case EK_PHYS2D_JOINT_PRISMATIC:
    case EK_PHYS2D_JOINT_WHEEL: {
      bool enable_limit = j->type == EK_PHYS2D_JOINT_PRISMATIC ? b->prismatic.enable_limit : b->wheel.enable_limit;
      f32 lower = j->type == EK_PHYS2D_JOINT_PRISMATIC ? b->prismatic.lower_translation : b->wheel.lower_translation;
      f32 upper = j->type == EK_PHYS2D_JOINT_PRISMATIC ? b->prismatic.upper_translation : b->wheel.upper_translation;
      ek_vec2_t axis_a = ek_phys2d_rot_vec(xa.q, (ek_vec2_t){ 1.0f, 0.0f });
      ek_vec2_t perp_a = ek_phys2d_left_perp(axis_a);
      f32 perpendicular = ek_absf(ek_vec2_dot(perp_a, dp));
      f32 limit = 0.0f;
      if (enable_limit) {
        f32 translation = ek_vec2_dot(axis_a, dp);
        if (translation < lower) limit = lower - translation;
        if (upper < translation) limit = translation - upper;
      }
      return ek_sqrtf(perpendicular * perpendicular + limit * limit);
    }
    case EK_PHYS2D_JOINT_REVOLUTE: return ek_vec2_length(dp);
    case EK_PHYS2D_JOINT_WELD: return b->weld.linear_hertz == 0.0f ? ek_vec2_length(dp) : 0.0f;
    default: return 0.0f;
  }
}

f32 ek_phys2d_joint_get_angular_separation(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  if (!j) return 0.0f;
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_get_sim_const(w, j);
  // The bodies' angle, not their frames' (Box2D's).
  ek_phys2d_rot_t qA = ek_phys2d_get_body_sim_const(w, &w->bodies[j->edges[0].body_id])->transform.q;
  ek_phys2d_rot_t qB = ek_phys2d_get_body_sim_const(w, &w->bodies[j->edges[1].body_id])->transform.q;
  f32 angle = ek_phys2d_rot_rel_angle(qA, qB);
  switch (j->type) {
    case EK_PHYS2D_JOINT_PRISMATIC: return angle;
    case EK_PHYS2D_JOINT_REVOLUTE:
      if (b->revolute.enable_limit) {
        if (angle < b->revolute.lower_angle) return b->revolute.lower_angle - angle;
        if (b->revolute.upper_angle < angle) return angle - b->revolute.upper_angle;
      }
      return 0.0f;
    case EK_PHYS2D_JOINT_WELD: return b->weld.angular_hertz == 0.0f ? angle : 0.0f;
    default: return 0.0f;
  }
}

void ek_phys2d_joint_set_constraint_tuning(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 hertz, f32 damping_ratio) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (!j) return;
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_get_sim(w, j);
  b->constraint_hertz = hertz;
  b->constraint_damping_ratio = damping_ratio;
}

void ek_phys2d_joint_get_constraint_tuning(const ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 *hertz, f32 *damping_ratio) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  const ek_phys2d_joint_sim_t *b = j ? ek_phys2d_joint_get_sim_const(w, j) : NULL;
  *hertz = b ? b->constraint_hertz : 0.0f;
  *damping_ratio = b ? b->constraint_damping_ratio : 0.0f;
}

void ek_phys2d_joint_set_force_threshold(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 threshold) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (j) ek_phys2d_joint_get_sim(w, j)->force_threshold = threshold;
}

f32 ek_phys2d_joint_get_force_threshold(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? ek_phys2d_joint_get_sim_const(w, j)->force_threshold : 0.0f;
}

void ek_phys2d_joint_set_torque_threshold(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 threshold) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  if (j) ek_phys2d_joint_get_sim(w, j)->torque_threshold = threshold;
}

f32 ek_phys2d_joint_get_torque_threshold(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j ? ek_phys2d_joint_get_sim_const(w, j)->torque_threshold : 0.0f;
}

// ---------------------------------------------------------------------------
// Per-type controls

static ek_phys2d_joint_sim_t *ek_phys2d_joint_sim_of(ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_phys2d_joint_type_t type) {
  ek_phys2d_joint_t *j = ek_phys2d_joint_resolve(w, h);
  return j && j->type == type ? ek_phys2d_joint_get_sim(w, j) : NULL;
}

static const ek_phys2d_joint_sim_t *ek_phys2d_joint_sim_of_const(const ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_phys2d_joint_type_t type) {
  const ek_phys2d_joint_t *j = ek_phys2d_joint_resolve_const(w, h);
  return j && j->type == type ? ek_phys2d_joint_get_sim_const(w, j) : NULL;
}

// The bodies' transforms relative to body A's origin (Box2D measures there, so far from the world origin the
// difference keeps its precision).
static void ek_phys2d_joint_relative_transforms(const ek_phys2d_world_t *w, const ek_phys2d_joint_sim_t *b,
                                            ek_phys2d_transform_t *xa, ek_phys2d_transform_t *xb) {
  ek_phys2d_transform_t wxa = ek_phys2d_get_body_sim_const(w, &w->bodies[b->body_id_a])->transform;
  ek_phys2d_transform_t wxb = ek_phys2d_get_body_sim_const(w, &w->bodies[b->body_id_b])->transform;
  *xa = (ek_phys2d_transform_t){ ek_vec2_sub(wxa.p, wxa.p), wxa.q };
  *xb = (ek_phys2d_transform_t){ ek_vec2_sub(wxb.p, wxa.p), wxb.q };
}

// Distance joints

void ek_phys2d_distance_set_rest_length(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 length) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b) return;
  b->distance.length = ek_phys_clampf(length, w->linear_slop, EK_PHYS2D_HUGE(w->length_units_per_meter));
  b->distance.impulse = 0.0f;
  b->distance.lower_impulse = 0.0f;
  b->distance.upper_impulse = 0.0f;
}
f32 ek_phys2d_distance_get_rest_length(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.length : 0.0f;
}

void ek_phys2d_distance_enable_spring(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b) return;
  b->distance.enable_spring = enable;
}

bool ek_phys2d_distance_is_spring_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.enable_spring : false;
}

void ek_phys2d_distance_set_spring_force_range(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 lower_force, f32 upper_force) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b) return;
  b->distance.lower_spring_force = ek_phys_minf(lower_force, upper_force);
  b->distance.upper_spring_force = ek_phys_maxf(lower_force, upper_force);
}
void ek_phys2d_distance_get_spring_force_range(const ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 *lower_force, f32 *upper_force) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  *lower_force = b ? b->distance.lower_spring_force : 0.0f;
  *upper_force = b ? b->distance.upper_spring_force : 0.0f;
}

void ek_phys2d_distance_set_spring_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (b) b->distance.hertz = value;
}

f32 ek_phys2d_distance_get_spring_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.hertz : 0.0f;
}

void ek_phys2d_distance_set_spring_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (b) b->distance.damping_ratio = value;
}

f32 ek_phys2d_distance_get_spring_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.damping_ratio : 0.0f;
}

f32 ek_phys2d_distance_get_spring_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? (b->distance.enable_spring ? b->distance.impulse * w->inv_h0 : 0.0f) : 0.0f;
}

void ek_phys2d_distance_enable_limit(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b) return;
  b->distance.enable_limit = enable;
}

bool ek_phys2d_distance_is_limit_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.enable_limit : false;
}

void ek_phys2d_distance_set_limits(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 min_length, f32 max_length) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b) return;
  f32 huge = EK_PHYS2D_HUGE(w->length_units_per_meter);
  min_length = ek_phys_clampf(min_length, w->linear_slop, huge);
  max_length = ek_phys_clampf(max_length, w->linear_slop, huge);
  b->distance.min_length = ek_phys_minf(min_length, max_length);
  b->distance.max_length = ek_phys_maxf(min_length, max_length);
}
f32 ek_phys2d_distance_get_lower_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.min_length : 0.0f;
}
f32 ek_phys2d_distance_get_upper_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.max_length : 0.0f;
}

f32 ek_phys2d_distance_get_current_length(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b || w->locked) return 0.0f;
  ek_phys2d_transform_t xa, xb;
  ek_phys2d_joint_relative_transforms(w, b, &xa, &xb);
  ek_vec2_t pA = ek_phys2d_xform_point(xa, b->local_frame_a.p);
  ek_vec2_t pB = ek_phys2d_xform_point(xb, b->local_frame_b.p);
  return ek_vec2_length(ek_vec2_sub(pB, pA));
}

void ek_phys2d_distance_enable_motor(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (!b) return;
  if (enable != b->distance.enable_motor) { b->distance.enable_motor = enable; b->distance.motor_impulse = 0.0f; }
}

bool ek_phys2d_distance_is_motor_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.enable_motor : false;
}

void ek_phys2d_distance_set_target_motor_speed(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (b) b->distance.motor_speed = value;
}

f32 ek_phys2d_distance_get_target_motor_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.motor_speed : 0.0f;
}

void ek_phys2d_distance_set_max_motor_force(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_DISTANCE);
  if (b) b->distance.max_motor_force = value;
}

f32 ek_phys2d_distance_get_max_motor_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? b->distance.max_motor_force : 0.0f;
}

f32 ek_phys2d_distance_get_current_motor_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_DISTANCE);
  return b ? w->inv_h0 * b->distance.motor_impulse : 0.0f;
}

// Motor joints

void ek_phys2d_motor_set_linear_velocity(ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_vec2_t value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.linear_velocity = value;
}

ek_vec2_t ek_phys2d_motor_get_linear_velocity(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.linear_velocity : (ek_vec2_t){ 0.0f, 0.0f };
}

void ek_phys2d_motor_set_angular_velocity(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.angular_velocity = value;
}

f32 ek_phys2d_motor_get_angular_velocity(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.angular_velocity : 0.0f;
}

void ek_phys2d_motor_set_max_velocity_force(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.max_velocity_force = value;
}

f32 ek_phys2d_motor_get_max_velocity_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.max_velocity_force : 0.0f;
}

void ek_phys2d_motor_set_max_velocity_torque(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.max_velocity_torque = value;
}

f32 ek_phys2d_motor_get_max_velocity_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.max_velocity_torque : 0.0f;
}

void ek_phys2d_motor_set_linear_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.linear_hertz = value;
}

f32 ek_phys2d_motor_get_linear_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.linear_hertz : 0.0f;
}

void ek_phys2d_motor_set_linear_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.linear_damping_ratio = value;
}

f32 ek_phys2d_motor_get_linear_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.linear_damping_ratio : 0.0f;
}

void ek_phys2d_motor_set_angular_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.angular_hertz = value;
}

f32 ek_phys2d_motor_get_angular_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.angular_hertz : 0.0f;
}

void ek_phys2d_motor_set_angular_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.angular_damping_ratio = value;
}

f32 ek_phys2d_motor_get_angular_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.angular_damping_ratio : 0.0f;
}

void ek_phys2d_motor_set_max_spring_force(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.max_spring_force = ek_phys_maxf(0.0f, value);
}

f32 ek_phys2d_motor_get_max_spring_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.max_spring_force : 0.0f;
}

void ek_phys2d_motor_set_max_spring_torque(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTOR);
  if (b) b->motor.max_spring_torque = ek_phys_maxf(0.0f, value);
}

f32 ek_phys2d_motor_get_max_spring_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTOR);
  return b ? b->motor.max_spring_torque : 0.0f;
}

// Mover joints

void ek_phys2d_mover_set_linear_velocity(ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_vec2_t value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOVER);
  if (b) b->mover.linear_velocity = value;
}

ek_vec2_t ek_phys2d_mover_get_linear_velocity(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOVER);
  return b ? b->mover.linear_velocity : (ek_vec2_t){ 0.0f, 0.0f };
}

void ek_phys2d_mover_set_max_velocity_force(ek_phys2d_world_t *w, ek_phys2d_joint_h h, ek_vec2_t value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOVER);
  if (b) b->mover.max_velocity_force = value;
}

ek_vec2_t ek_phys2d_mover_get_max_velocity_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOVER);
  return b ? b->mover.max_velocity_force : (ek_vec2_t){ 0.0f, 0.0f };
}

// Pogo joints

void ek_phys2d_pogo_set_rest_length(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_POGO);
  if (b) b->pogo.rest_length = value;
}

f32 ek_phys2d_pogo_get_rest_length(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_POGO);
  return b ? b->pogo.rest_length : 0.0f;
}

void ek_phys2d_pogo_set_spring_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_POGO);
  if (b) b->pogo.hertz = value;
}

f32 ek_phys2d_pogo_get_spring_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_POGO);
  return b ? b->pogo.hertz : 0.0f;
}

void ek_phys2d_pogo_set_spring_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_POGO);
  if (b) b->pogo.damping_ratio = value;
}

f32 ek_phys2d_pogo_get_spring_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_POGO);
  return b ? b->pogo.damping_ratio : 0.0f;
}

f32 ek_phys2d_pogo_get_current_length(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_POGO);
  if (!b) return 0.0f;
  ek_phys2d_transform_t xa, xb;
  ek_phys2d_joint_relative_transforms(w, b, &xa, &xb);
  ek_vec2_t axis = ek_phys2d_rot_vec(xb.q, ek_phys2d_rot_vec(b->local_frame_b.q, (ek_vec2_t){ 0.0f, 1.0f }));
  ek_vec2_t pA = ek_phys2d_xform_point(xa, b->local_frame_a.p);
  ek_vec2_t pB = ek_phys2d_xform_point(xb, b->local_frame_b.p);
  return ek_vec2_dot(ek_vec2_sub(pB, pA), axis);
}

f32 ek_phys2d_pogo_get_current_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_POGO);
  return b ? b->pogo.velocity : 0.0f;
}

f32 ek_phys2d_pogo_get_impulse(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_POGO);
  return b ? b->pogo.impulse : 0.0f;
}

// Prismatic joints

void ek_phys2d_prismatic_enable_spring(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (!b) return;
  if (enable != b->prismatic.enable_spring) { b->prismatic.enable_spring = enable; b->prismatic.spring_impulse = 0.0f; }
}

bool ek_phys2d_prismatic_is_spring_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.enable_spring : false;
}

void ek_phys2d_prismatic_set_spring_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (b) b->prismatic.hertz = value;
}

f32 ek_phys2d_prismatic_get_spring_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.hertz : 0.0f;
}

void ek_phys2d_prismatic_set_spring_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (b) b->prismatic.damping_ratio = value;
}

f32 ek_phys2d_prismatic_get_spring_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.damping_ratio : 0.0f;
}

void ek_phys2d_prismatic_set_target_translation(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (b) b->prismatic.target_translation = value;
}

f32 ek_phys2d_prismatic_get_target_translation(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.target_translation : 0.0f;
}

void ek_phys2d_prismatic_enable_limit(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (!b) return;
  if (enable != b->prismatic.enable_limit) { b->prismatic.enable_limit = enable; b->prismatic.lower_impulse = 0.0f; b->prismatic.upper_impulse = 0.0f; }
}

bool ek_phys2d_prismatic_is_limit_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.enable_limit : false;
}

void ek_phys2d_prismatic_set_limits(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 lower, f32 upper) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (!b) return;
  b->prismatic.lower_translation = ek_phys_minf(lower, upper);
  b->prismatic.upper_translation = ek_phys_maxf(lower, upper);
}

f32 ek_phys2d_prismatic_get_lower_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.lower_translation : 0.0f;
}

f32 ek_phys2d_prismatic_get_upper_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.upper_translation : 0.0f;
}

void ek_phys2d_prismatic_enable_motor(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (!b) return;
  if (enable != b->prismatic.enable_motor) { b->prismatic.enable_motor = enable; b->prismatic.motor_impulse = 0.0f; }
}

bool ek_phys2d_prismatic_is_motor_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.enable_motor : false;
}

void ek_phys2d_prismatic_set_target_motor_speed(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (b) b->prismatic.motor_speed = value;
}

f32 ek_phys2d_prismatic_get_target_motor_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.motor_speed : 0.0f;
}

void ek_phys2d_prismatic_set_max_motor_force(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (b) b->prismatic.max_motor_force = value;
}

f32 ek_phys2d_prismatic_get_max_motor_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? b->prismatic.max_motor_force : 0.0f;
}

f32 ek_phys2d_prismatic_get_current_translation(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (!b) return 0.0f;
  ek_phys2d_transform_t xa, xb;
  ek_phys2d_joint_relative_transforms(w, b, &xa, &xb);
  ek_vec2_t local_axis_a = ek_phys2d_rot_vec(b->local_frame_a.q, (ek_vec2_t){ 1.0f, 0.0f });
  ek_vec2_t axis_a = ek_phys2d_rot_vec(xa.q, local_axis_a);
  ek_vec2_t pA = ek_phys2d_xform_point(xa, b->local_frame_a.p);
  ek_vec2_t pB = ek_phys2d_xform_point(xb, b->local_frame_b.p);
  return ek_vec2_dot(ek_vec2_sub(pB, pA), axis_a);
}
f32 ek_phys2d_prismatic_get_current_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  if (!b) return 0.0f;
  const ek_phys2d_body_t *ba = &w->bodies[b->body_id_a];
  const ek_phys2d_body_t *bb = &w->bodies[b->body_id_b];
  const ek_phys2d_body_sim_t *sa = ek_phys2d_get_body_sim_const(w, ba);
  const ek_phys2d_body_sim_t *sb = ek_phys2d_get_body_sim_const(w, bb);
  const ek_phys2d_body_state_t *ta = ek_phys2d_get_body_state_const(w, ba);
  const ek_phys2d_body_state_t *tb = ek_phys2d_get_body_state_const(w, bb);
  ek_phys2d_rot_t qA = sa->transform.q, qB = sb->transform.q;
  ek_vec2_t local_axis_a = ek_phys2d_rot_vec(b->local_frame_a.q, (ek_vec2_t){ 1.0f, 0.0f });
  ek_vec2_t axis_a = ek_phys2d_rot_vec(qA, local_axis_a);
  ek_vec2_t rA = ek_phys2d_rot_vec(qA, ek_vec2_sub(b->local_frame_a.p, sa->local_center));
  ek_vec2_t rB = ek_phys2d_rot_vec(qB, ek_vec2_sub(b->local_frame_b.p, sb->local_center));
  ek_vec2_t dc = ek_vec2_sub(sb->center, sa->center);
  ek_vec2_t d = ek_vec2_add(dc, ek_vec2_sub(rB, rA));
  ek_vec2_t vA = ta ? ta->linear_velocity : (ek_vec2_t){ 0.0f, 0.0f };
  ek_vec2_t vB = tb ? tb->linear_velocity : (ek_vec2_t){ 0.0f, 0.0f };
  f32 wA = ta ? ta->angular_velocity : 0.0f;
  f32 wB = tb ? tb->angular_velocity : 0.0f;
  ek_vec2_t v_rel = ek_vec2_sub(ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB)), ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA)));
  return ek_vec2_dot(d, ek_phys2d_cross_sv(wA, axis_a)) + ek_vec2_dot(axis_a, v_rel);
}

f32 ek_phys2d_prismatic_get_current_motor_force(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_PRISMATIC);
  return b ? w->inv_h0 * b->prismatic.motor_impulse : 0.0f;
}

// Revolute joints

void ek_phys2d_revolute_enable_spring(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (!b) return;
  if (enable != b->revolute.enable_spring) { b->revolute.enable_spring = enable; b->revolute.spring_impulse = 0.0f; }
}

bool ek_phys2d_revolute_is_spring_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.enable_spring : false;
}

void ek_phys2d_revolute_set_spring_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (b) b->revolute.hertz = value;
}

f32 ek_phys2d_revolute_get_spring_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.hertz : 0.0f;
}

void ek_phys2d_revolute_set_spring_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (b) b->revolute.damping_ratio = value;
}

f32 ek_phys2d_revolute_get_spring_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.damping_ratio : 0.0f;
}

void ek_phys2d_revolute_set_target_angle(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (b) b->revolute.target_angle = value;
}

f32 ek_phys2d_revolute_get_target_angle(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.target_angle : 0.0f;
}

void ek_phys2d_revolute_enable_limit(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (!b) return;
  if (enable != b->revolute.enable_limit) { b->revolute.enable_limit = enable; b->revolute.lower_impulse = 0.0f; b->revolute.upper_impulse = 0.0f; }
}

bool ek_phys2d_revolute_is_limit_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.enable_limit : false;
}

void ek_phys2d_revolute_set_limits(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 lower, f32 upper) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (!b) return;
  b->revolute.lower_angle = ek_phys_clampf(ek_phys_minf(lower, upper), -0.99f * EK_PI, 0.99f * EK_PI);
  b->revolute.upper_angle = ek_phys_clampf(ek_phys_maxf(lower, upper), -0.99f * EK_PI, 0.99f * EK_PI);
}

f32 ek_phys2d_revolute_get_lower_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.lower_angle : 0.0f;
}

f32 ek_phys2d_revolute_get_upper_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.upper_angle : 0.0f;
}

void ek_phys2d_revolute_enable_motor(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (!b) return;
  if (enable != b->revolute.enable_motor) { b->revolute.enable_motor = enable; b->revolute.motor_impulse = 0.0f; }
}

bool ek_phys2d_revolute_is_motor_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.enable_motor : false;
}

void ek_phys2d_revolute_set_target_motor_speed(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (b) b->revolute.motor_speed = value;
}

f32 ek_phys2d_revolute_get_target_motor_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.motor_speed : 0.0f;
}

void ek_phys2d_revolute_set_max_motor_torque(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (b) b->revolute.max_motor_torque = value;
}

f32 ek_phys2d_revolute_get_max_motor_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? b->revolute.max_motor_torque : 0.0f;
}

f32 ek_phys2d_revolute_get_current_angle(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (!b) return 0.0f;
  ek_phys2d_rot_t qA = ek_phys2d_rot_mul(ek_phys2d_get_body_sim_const(w, &w->bodies[b->body_id_a])->transform.q, b->local_frame_a.q);
  ek_phys2d_rot_t qB = ek_phys2d_rot_mul(ek_phys2d_get_body_sim_const(w, &w->bodies[b->body_id_b])->transform.q, b->local_frame_b.q);
  return ek_phys2d_rot_rel_angle(qA, qB);
}
f32 ek_phys2d_revolute_get_current_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  if (!b) return 0.0f;
  const ek_phys2d_body_state_t *ta = ek_phys2d_get_body_state_const(w, &w->bodies[b->body_id_a]);
  const ek_phys2d_body_state_t *tb = ek_phys2d_get_body_state_const(w, &w->bodies[b->body_id_b]);
  return (tb ? tb->angular_velocity : 0.0f) - (ta ? ta->angular_velocity : 0.0f);
}

f32 ek_phys2d_revolute_get_current_motor_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_REVOLUTE);
  return b ? w->inv_h0 * b->revolute.motor_impulse : 0.0f;
}

// Weld joints

void ek_phys2d_weld_set_linear_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WELD);
  if (b) b->weld.linear_hertz = value;
}

f32 ek_phys2d_weld_get_linear_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WELD);
  return b ? b->weld.linear_hertz : 0.0f;
}

void ek_phys2d_weld_set_linear_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WELD);
  if (b) b->weld.linear_damping_ratio = value;
}

f32 ek_phys2d_weld_get_linear_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WELD);
  return b ? b->weld.linear_damping_ratio : 0.0f;
}

void ek_phys2d_weld_set_angular_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WELD);
  if (b) b->weld.angular_hertz = value;
}

f32 ek_phys2d_weld_get_angular_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WELD);
  return b ? b->weld.angular_hertz : 0.0f;
}

void ek_phys2d_weld_set_angular_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WELD);
  if (b) b->weld.angular_damping_ratio = value;
}

f32 ek_phys2d_weld_get_angular_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WELD);
  return b ? b->weld.angular_damping_ratio : 0.0f;
}

// Motion lock joints (axis 0 is x, 1 is y)

void ek_phys2d_motion_lock_enable_linear_lock(ek_phys2d_world_t *w, ek_phys2d_joint_h h, u32 axis, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_MOTION_LOCK);
  if (!b) return;
  ek_phys2d_motion_lock_joint_t *m = &b->motion_lock;
  bool *lock = axis == 0u ? &m->lock_linear_x : &m->lock_linear_y;
  if (enable != *lock) {
    *lock = enable;
    if (axis == 0u) m->impulse.x = 0.0f; else m->impulse.y = 0.0f;
  }
}
bool ek_phys2d_motion_lock_is_linear_lock_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h, u32 axis) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_MOTION_LOCK);
  if (!b) return false;
  return axis == 0u ? b->motion_lock.lock_linear_x : b->motion_lock.lock_linear_y;
}

// Wheel joints

void ek_phys2d_wheel_enable_spring(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (!b) return;
  if (enable != b->wheel.enable_spring) { b->wheel.enable_spring = enable; b->wheel.spring_impulse = 0.0f; }
}

bool ek_phys2d_wheel_is_spring_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.enable_spring : false;
}

void ek_phys2d_wheel_set_spring_hertz(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (b) b->wheel.hertz = value;
}

f32 ek_phys2d_wheel_get_spring_hertz(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.hertz : 0.0f;
}

void ek_phys2d_wheel_set_spring_damping_ratio(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (b) b->wheel.damping_ratio = value;
}

f32 ek_phys2d_wheel_get_spring_damping_ratio(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.damping_ratio : 0.0f;
}

void ek_phys2d_wheel_enable_limit(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (!b) return;
  if (enable != b->wheel.enable_limit) { b->wheel.enable_limit = enable; b->wheel.lower_impulse = 0.0f; b->wheel.upper_impulse = 0.0f; }
}

bool ek_phys2d_wheel_is_limit_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.enable_limit : false;
}

void ek_phys2d_wheel_set_limits(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 lower, f32 upper) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (!b) return;
  b->wheel.lower_translation = ek_phys_minf(lower, upper);
  b->wheel.upper_translation = ek_phys_maxf(lower, upper);
}

f32 ek_phys2d_wheel_get_lower_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.lower_translation : 0.0f;
}

f32 ek_phys2d_wheel_get_upper_limit(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.upper_translation : 0.0f;
}

void ek_phys2d_wheel_enable_motor(ek_phys2d_world_t *w, ek_phys2d_joint_h h, bool enable) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (!b) return;
  if (enable != b->wheel.enable_motor) { b->wheel.enable_motor = enable; b->wheel.motor_impulse = 0.0f; }
}

bool ek_phys2d_wheel_is_motor_enabled(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.enable_motor : false;
}

void ek_phys2d_wheel_set_target_motor_speed(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (b) b->wheel.motor_speed = value;
}

f32 ek_phys2d_wheel_get_target_motor_speed(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.motor_speed : 0.0f;
}

void ek_phys2d_wheel_set_max_motor_torque(ek_phys2d_world_t *w, ek_phys2d_joint_h h, f32 value) {
  ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of(w, h, EK_PHYS2D_JOINT_WHEEL);
  if (b) b->wheel.max_motor_torque = value;
}

f32 ek_phys2d_wheel_get_max_motor_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? b->wheel.max_motor_torque : 0.0f;
}

f32 ek_phys2d_wheel_get_current_motor_torque(const ek_phys2d_world_t *w, ek_phys2d_joint_h h) {
  const ek_phys2d_joint_sim_t *b = ek_phys2d_joint_sim_of_const(w, h, EK_PHYS2D_JOINT_WHEEL);
  return b ? w->inv_h0 * b->wheel.motor_impulse : 0.0f;
}

// ---------------------------------------------------------------------------
// Debug Draw for Joints (All 10 Types)

static void ek_phys2d_draw_frame_box(const ek_phys2d_debug_draw_t *dd, ek_phys2d_transform_t xf, f32 hx, f32 hy, ek_color_t col) {
  if (!dd->draw_polygon && !dd->draw_line) return;
  ek_vec2_t lv[4] = { { -hx, -hy }, { hx, -hy }, { hx, hy }, { -hx, hy } };
  ek_vec2_t wv[4];
  for (u32 i = 0u; i < 4u; i++) wv[i] = ek_phys2d_xform_point(xf, lv[i]);
  if (dd->draw_polygon) {
    dd->draw_polygon(wv, 4u, col, dd->ctx);
  } else {
    for (u32 i = 0u; i < 4u; i++) dd->draw_line(wv[i], wv[(i + 1u) & 3u], col, dd->ctx);
  }
}

void ek_phys2d_joint_draw(const ek_phys2d_world_t *w, const ek_phys2d_debug_draw_t *dd, const ek_phys2d_joint_t *j, const ek_phys2d_joint_sim_t *base) {
  const ek_phys2d_body_t *ba = &w->bodies[base->body_id_a];
  const ek_phys2d_body_t *bb = &w->bodies[base->body_id_b];
  if (ba->set_index == EK_PHYS2D_SET_DISABLED || bb->set_index == EK_PHYS2D_SET_DISABLED) return;

  const ek_phys2d_body_sim_t *sima = ek_phys2d_get_body_sim_const(w, ba);
  const ek_phys2d_body_sim_t *simb = ek_phys2d_get_body_sim_const(w, bb);
  ek_phys2d_transform_t xfA = ek_phys2d_xform_mul(sima->transform, base->local_frame_a);
  ek_phys2d_transform_t xfB = ek_phys2d_xform_mul(simb->transform, base->local_frame_b);
  ek_vec2_t pA = xfA.p;
  ek_vec2_t pB = xfB.p;
  f32 scale = ek_phys_maxf(0.0001f, (dd->joint_scale > 0.0f ? dd->joint_scale : 1.0f) * j->draw_scale);
  bool extras = (dd->flags & EK_PHYS_DRAW_JOINT_EXTRAS) != 0u;

  ek_color_t c_white      = { 255u, 255u, 255u, 255u };
  ek_color_t c_light_gray = { 211u, 211u, 211u, 255u };
  ek_color_t c_gray       = { 153u, 153u, 153u, 255u };
  ek_color_t c_dim_gray   = { 105u, 105u, 105u, 255u };
  ek_color_t c_green      = {  64u, 230u,  90u, 255u };
  ek_color_t c_light_green= { 144u, 238u, 144u, 255u };
  ek_color_t c_red        = { 242u,  64u,  64u, 255u };
  ek_color_t c_gold       = { 255u, 215u,   0u, 255u };
  ek_color_t c_blue       = {  76u, 153u, 255u, 255u };
  ek_color_t c_sky_blue   = { 135u, 206u, 250u, 255u };
  ek_color_t c_yel_green  = { 154u, 205u,  50u, 255u };
  ek_color_t c_plum       = { 221u, 160u, 221u, 255u };
  ek_color_t c_violet     = { 238u, 130u, 238u, 255u };
  ek_color_t c_dark_orange= { 255u, 140u,   0u, 255u };
  ek_color_t c_dark_cyan  = {   0u, 180u, 180u, 255u };
  ek_color_t c_sea_green  = { 143u, 188u, 143u, 255u };
  ek_color_t c_azure      = { 180u, 240u, 255u, 255u };

  switch (base->type) {
    case EK_PHYS2D_JOINT_DISTANCE: {
      const ek_phys2d_distance_joint_t *dj = &base->distance;
      ek_vec2_t axis = ek_phys2d_normalize(ek_vec2_sub(pB, pA));
      f32 huge = EK_PHYS2D_HUGE(w->length_units_per_meter);
      if (dj->enable_limit && dj->min_length < dj->max_length && dd->draw_line) {
        ek_vec2_t p_min = ek_phys2d_mul_add(pA, dj->min_length, axis);
        ek_vec2_t p_max = ek_phys2d_mul_add(pA, dj->max_length, axis);
        ek_vec2_t perp = ek_phys2d_right_perp(axis);
        f32 tick = 0.05f * w->length_units_per_meter;
        if (dj->min_length > w->linear_slop) {
          dd->draw_line(ek_phys2d_mul_sub(p_min, tick, perp), ek_phys2d_mul_add(p_min, tick, perp), c_light_green, dd->ctx);
        }
        if (dj->max_length < huge) {
          dd->draw_line(ek_phys2d_mul_sub(p_max, tick, perp), ek_phys2d_mul_add(p_max, tick, perp), c_red, dd->ctx);
        }
        if (dj->min_length > w->linear_slop && dj->max_length < huge) {
          dd->draw_line(p_min, p_max, c_gray, dd->ctx);
        }
      }
      if (dd->draw_line) dd->draw_line(pA, pB, c_white, dd->ctx);
      if (dd->draw_point) {
        dd->draw_point(pA, 4.0f, c_white, dd->ctx);
        dd->draw_point(pB, 4.0f, c_white, dd->ctx);
        if (dj->enable_spring && dj->hertz > 0.0f) {
          dd->draw_point(ek_phys2d_mul_add(pA, dj->length, axis), 4.0f, c_blue, dd->ctx);
        }
      }
    } break;

    case EK_PHYS2D_JOINT_FILTER: {
      if (dd->draw_point) {
        dd->draw_point(pA, 8.0f, c_sky_blue, dd->ctx);
        dd->draw_point(pB, 8.0f, c_sky_blue, dd->ctx);
      }
      if (extras && dd->draw_line) dd->draw_line(pA, pB, c_gold, dd->ctx);
    } break;

    case EK_PHYS2D_JOINT_MOTOR: {
      if (dd->draw_point) {
        dd->draw_point(pA, 8.0f, c_yel_green, dd->ctx);
        dd->draw_point(pB, 8.0f, c_plum, dd->ctx);
      }
      if (extras && dd->draw_line) dd->draw_line(pA, pB, c_light_gray, dd->ctx);
    } break;

    case EK_PHYS2D_JOINT_MOVER: {
      if (dd->draw_point) dd->draw_point(pB, 8.0f, c_plum, dd->ctx);
    } break;

    case EK_PHYS2D_JOINT_POGO: {
      if (dd->draw_line) dd->draw_line(pA, pB, c_light_gray, dd->ctx);
      if (dd->draw_point) {
        dd->draw_point(pA, 5.0f, c_light_gray, dd->ctx);
        dd->draw_point(pB, 5.0f, c_plum, dd->ctx);
      }
    } break;

    case EK_PHYS2D_JOINT_REVOLUTE: {
      const ek_phys2d_revolute_joint_t *rj = &base->revolute;
      f32 rad = 0.25f * scale;
      if (dd->draw_circle) dd->draw_circle(pB, rad, c_gray, dd->ctx);
      ek_vec2_t rx = { rad, 0.0f };
      if (dd->draw_line) {
        dd->draw_line(pA, ek_vec2_add(pA, ek_phys2d_rot_vec(xfA.q, rx)), c_gray, dd->ctx);
        dd->draw_line(pB, ek_vec2_add(pB, ek_phys2d_rot_vec(xfB.q, rx)), c_blue, dd->ctx);
        if (rj->enable_limit) {
          ek_vec2_t rlo = ek_phys2d_rot_vec(ek_phys2d_rot_mul(xfA.q, ek_phys2d_rot_make(rj->lower_angle)), rx);
          ek_vec2_t rhi = ek_phys2d_rot_vec(ek_phys2d_rot_mul(xfA.q, ek_phys2d_rot_make(rj->upper_angle)), rx);
          dd->draw_line(pB, ek_vec2_add(pB, rlo), c_green, dd->ctx);
          dd->draw_line(pB, ek_vec2_add(pB, rhi), c_red, dd->ctx);
        }
        if (rj->enable_spring) {
          ek_vec2_t rtarget = ek_phys2d_rot_vec(ek_phys2d_rot_mul(xfA.q, ek_phys2d_rot_make(rj->target_angle)), rx);
          dd->draw_line(pB, ek_vec2_add(pB, rtarget), c_violet, dd->ctx);
        }
        dd->draw_line(pA, pB, c_gold, dd->ctx);
        if (extras) {
          dd->draw_line(sima->transform.p, pA, c_gold, dd->ctx);
          dd->draw_line(simb->transform.p, pB, c_gold, dd->ctx);
        }
      }
    } break;

    case EK_PHYS2D_JOINT_PRISMATIC: {
      const ek_phys2d_prismatic_joint_t *pj = &base->prismatic;
      ek_vec2_t axis = { xfA.q.c, xfA.q.s };
      ek_vec2_t perp = ek_phys2d_left_perp(axis);
      if (dd->draw_line) {
        dd->draw_line(pA, pB, c_dim_gray, dd->ctx);
        if (pj->enable_limit) {
          f32 tick = 0.25f * scale;
          ek_vec2_t plo = ek_phys2d_mul_add(pA, pj->lower_translation, axis);
          ek_vec2_t phi = ek_phys2d_mul_add(pA, pj->upper_translation, axis);
          dd->draw_line(plo, phi, c_gray, dd->ctx);
          dd->draw_line(ek_phys2d_mul_sub(plo, tick, perp), ek_phys2d_mul_add(plo, tick, perp), c_green, dd->ctx);
          dd->draw_line(ek_phys2d_mul_sub(phi, tick, perp), ek_phys2d_mul_add(phi, tick, perp), c_red, dd->ctx);
        } else {
          dd->draw_line(ek_phys2d_mul_sub(pA, scale, axis), ek_phys2d_mul_add(pA, scale, axis), c_gray, dd->ctx);
        }
      }
      if (dd->draw_point) {
        if (pj->enable_spring) {
          dd->draw_point(ek_phys2d_mul_add(pA, pj->target_translation, axis), 8.0f, c_violet, dd->ctx);
        }
        dd->draw_point(pA, 5.0f, c_gray, dd->ctx);
        dd->draw_point(pB, 5.0f, c_blue, dd->ctx);
      }
    } break;

    case EK_PHYS2D_JOINT_WELD: {
      ek_phys2d_draw_frame_box(dd, xfA, 0.25f * scale, 0.125f * scale, c_dark_orange);
      ek_phys2d_draw_frame_box(dd, xfB, 0.25f * scale, 0.125f * scale, c_dark_cyan);
    } break;

    case EK_PHYS2D_JOINT_WHEEL: {
      const ek_phys2d_wheel_joint_t *wj = &base->wheel;
      ek_vec2_t axis = { xfA.q.c, xfA.q.s };
      ek_vec2_t perp = ek_phys2d_left_perp(axis);
      if (dd->draw_line) {
        dd->draw_line(pA, pB, c_blue, dd->ctx);
        if (wj->enable_limit) {
          f32 tick = 0.1f * scale;
          ek_vec2_t plo = ek_phys2d_mul_add(pA, wj->lower_translation, axis);
          ek_vec2_t phi = ek_phys2d_mul_add(pA, wj->upper_translation, axis);
          dd->draw_line(plo, phi, c_gray, dd->ctx);
          dd->draw_line(ek_phys2d_mul_sub(plo, tick, perp), ek_phys2d_mul_add(plo, tick, perp), c_green, dd->ctx);
          dd->draw_line(ek_phys2d_mul_sub(phi, tick, perp), ek_phys2d_mul_add(phi, tick, perp), c_red, dd->ctx);
        } else {
          dd->draw_line(ek_phys2d_mul_sub(pA, scale, axis), ek_phys2d_mul_add(pA, scale, axis), c_gray, dd->ctx);
        }
      }
      if (dd->draw_point) {
        dd->draw_point(pA, 5.0f, c_gray, dd->ctx);
        dd->draw_point(pB, 5.0f, c_dim_gray, dd->ctx);
      }
    } break;

    case EK_PHYS2D_JOINT_MOTION_LOCK: {
      const ek_phys2d_motion_lock_joint_t *mj = &base->motion_lock;
      if (dd->draw_line) {
        f32 len = 0.25f * scale;
        ek_vec2_t ax = { xfA.q.c, xfA.q.s };
        ek_vec2_t ay = { -xfA.q.s, xfA.q.c };
        if (mj->lock_linear_x) dd->draw_line(ek_phys2d_mul_sub(pA, len, ax), ek_phys2d_mul_add(pA, len, ax), c_red, dd->ctx);
        if (mj->lock_linear_y) dd->draw_line(ek_phys2d_mul_sub(pA, len, ay), ek_phys2d_mul_add(pA, len, ay), c_green, dd->ctx);
        dd->draw_line(pA, pB, c_sea_green, dd->ctx);
      }
    } break;

    default: break;
  }

  if ((dd->flags & EK_PHYS_DRAW_GRAPH_COLORS) && j->color_index != EK_PHYS2D_NULL_INDEX && dd->draw_point) {
    ek_vec2_t mid = ek_phys2d_lerp(pA, pB, 0.5f);
    f32 pt_sz = (u32)j->color_index == EK_PHYS_OVERFLOW_COLOR ? 7.5f : 5.0f;
    dd->draw_point(mid, pt_sz, ek_phys2d_graph_color_palette((u32)j->color_index), dd->ctx);
  }

  if (extras && dd->draw_line) {
    ek_vec2_t force = ek_phys2d_joint_get_constraint_force(w, j->handle);
    ek_vec2_t mid = ek_phys2d_lerp(pA, pB, 0.5f);
    f32 fscale = dd->force_scale > 0.0f ? dd->force_scale : 0.001f;
    dd->draw_line(mid, ek_phys2d_mul_add(mid, fscale, force), c_azure, dd->ctx);
  }
}
