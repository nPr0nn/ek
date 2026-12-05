// 2D Character Controller / Kinematic Mover:
// 20-iteration PGS plane solver with linear-slop bias, velocity clipping,
// capsule encroaching sweep (ek_phys2d_world_cast_mover), and plane gathering (ek_phys2d_world_collide_mover).
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

ek_phys2d_plane_solver_result_t ek_phys2d_solve_planes(ek_vec2_t target_delta, ek_phys2d_collision_plane_t *planes, u32 count, f32 linear_slop) {
  for (u32 i = 0u; i < count; i++) planes[i].push = 0.0f;

  ek_vec2_t delta = target_delta;
  f32 tol = linear_slop > 0.0f ? linear_slop : 0.005f;
  u32 iter = 0u;

  for (; iter < 20u; iter++) {
    f32 total_push = 0.0f;
    for (u32 i = 0u; i < count; i++) {
      ek_phys2d_collision_plane_t *pl = &planes[i];
      f32 sep = ek_vec2_dot(pl->plane.normal, delta) - pl->plane.offset + tol;
      f32 push = -sep;
      f32 acc = pl->push;
      pl->push = ek_phys_clampf(acc + push, 0.0f, pl->push_limit);
      push = pl->push - acc;
      delta = ek_phys2d_mul_add(delta, push, pl->plane.normal);
      total_push += ek_absf(push);
    }
    if (total_push < tol) break;
  }

  return (ek_phys2d_plane_solver_result_t){ .translation = delta, .iteration_count = iter };
}

ek_vec2_t ek_phys2d_clip_vector(ek_vec2_t vector, const ek_phys2d_collision_plane_t *planes, u32 count) {
  ek_vec2_t v = vector;
  for (u32 i = 0u; i < count; i++) {
    const ek_phys2d_collision_plane_t *pl = &planes[i];
    if (pl->push == 0.0f || !pl->clip_velocity) continue;
    f32 vn = ek_vec2_dot(v, pl->plane.normal);
    if (vn < 0.0f) {
      v = ek_phys2d_mul_sub(v, vn, pl->plane.normal);
    }
  }
  return v;
}

// ---------------------------------------------------------------------------
// World Mover Cast & Collide

// Box2D's b2World_CastMover and b2World_CollideMover: the mover is relative to the query's origin, and so are the
// planes found; shapes are taken relative to it too.
typedef struct {
  const ek_phys2d_world_t *world;
  ek_phys_query_filter_t filter;
  f32 fraction;
  ek_vec2_t origin;
  ek_phys2d_shape_cast_input_t input;
} ek_phys2d_cast_mover_ctx_t;

static inline ek_phys2d_transform_t ek_phys2d_mover_relative(const ek_phys2d_world_t *w, const ek_phys2d_shape_t *s, ek_vec2_t origin) {
  ek_phys2d_transform_t xf = ek_phys2d_get_body_sim_const(w, &w->bodies[s->body_id])->transform;
  xf.p = ek_vec2_sub(xf.p, origin);
  return xf;
}

// The capsule's box relative to the origin, moved to the world (Box2D's b2OffsetAABB).
static inline ek_phys2d_aabb_t ek_phys2d_mover_world_box(const ek_phys2d_capsule_t *mover, ek_vec2_t origin) {
  f32 r = mover->radius;
  ek_phys2d_aabb_t a = {
    .lower = { ek_phys_minf(mover->center1.x, mover->center2.x) - r, ek_phys_minf(mover->center1.y, mover->center2.y) - r },
    .upper = { ek_phys_maxf(mover->center1.x, mover->center2.x) + r, ek_phys_maxf(mover->center1.y, mover->center2.y) + r },
  };
  return (ek_phys2d_aabb_t){ ek_vec2_add(origin, a.lower), ek_vec2_add(origin, a.upper) };
}

static f32 ek_phys2d_cast_mover_cb(const ek_phys2d_box_cast_input_t *in, s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_cast_mover_ctx_t *ctx = (ek_phys2d_cast_mover_ctx_t *)vctx;
  const ek_phys2d_world_t *w = ctx->world;
  const ek_phys2d_shape_t *s = &w->shapes[(u32)user_data];
  if (!ek_phys_query_match(ctx->filter, s->filter)) return ctx->fraction;

  ek_phys2d_shape_cast_input_t local = ctx->input;
  local.max_fraction = in->max_fraction;
  ek_phys2d_cast_output_t out = ek_phys2d_shape_cast_local(&local, s, ek_phys2d_mover_relative(w, s, ctx->origin), w->linear_slop);
  if (out.fraction == 0.0f) return ctx->fraction; // misses and shapes the mover already overlaps
  ctx->fraction = out.fraction;
  return out.fraction;
}

f32 ek_phys2d_world_cast_mover(const ek_phys2d_world_t *w, ek_vec2_t origin, const ek_phys2d_capsule_t *mover, ek_vec2_t translation,
                               ek_phys_query_filter_t filter) {
  if (!w || !mover) return 1.0f;
  if (filter.category_bits == 0ull && filter.mask_bits == 0ull) filter = ek_phys_query_filter_default();

  ek_vec2_t pts[2] = { mover->center1, mover->center2 };
  ek_phys2d_cast_mover_ctx_t ctx = {
    .world = w, .filter = filter, .fraction = 1.0f, .origin = origin,
    .input = { .proxy = ek_phys2d_make_proxy(pts, 2u, mover->radius), .translation = translation, .max_fraction = 1.0f, .can_encroach = true },
  };
  ek_phys2d_box_cast_input_t in = { ek_phys2d_mover_world_box(mover, origin), translation, 1.0f };
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    ek_phys2d_tree_box_cast(w->trees[t], &in, filter.mask_bits, ek_phys2d_cast_mover_cb, &ctx);
    if (ctx.fraction == 0.0f) break;
    in.max_fraction = ctx.fraction;
  }
  return ctx.fraction;
}

typedef struct {
  const ek_phys2d_world_t *world;
  ek_phys2d_capsule_t mover;
  ek_phys_query_filter_t filter;
  ek_phys2d_plane_cb_t *cb;
  void *user_ctx;
  ek_vec2_t origin;
} ek_phys2d_collide_mover_ctx_t;

static bool ek_phys2d_collide_mover_cb(s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_collide_mover_ctx_t *ctx = (ek_phys2d_collide_mover_ctx_t *)vctx;
  const ek_phys2d_world_t *w = ctx->world;
  const ek_phys2d_shape_t *s = &w->shapes[(u32)user_data];
  if (!ek_phys_query_match(ctx->filter, s->filter)) return true;

  ek_phys2d_plane_result_t pr = ek_phys2d_collide_mover_shape(&ctx->mover, s, ek_phys2d_mover_relative(w, s, ctx->origin), w->linear_slop);
  f32 nn = ek_vec2_dot(pr.plane.normal, pr.plane.normal);
  if (pr.hit && ek_absf(1.0f - nn) < 100.0f * FLT_EPSILON) { // deep overlaps give no normal
    return ctx->cb(s->handle, &pr, ctx->user_ctx);
  }
  return true;
}

void ek_phys2d_world_collide_mover(const ek_phys2d_world_t *w, ek_vec2_t origin, const ek_phys2d_capsule_t *mover, ek_phys_query_filter_t filter,
                                   ek_phys2d_plane_cb_t *cb, void *user_ctx) {
  if (!w || !mover || !cb) return;
  if (filter.category_bits == 0ull && filter.mask_bits == 0ull) filter = ek_phys_query_filter_default();
  ek_phys2d_aabb_t aabb = ek_phys2d_mover_world_box(mover, origin);
  ek_phys2d_collide_mover_ctx_t ctx = { .world = w, .mover = *mover, .filter = filter, .cb = cb, .user_ctx = user_ctx, .origin = origin };
  for (u32 t = 0u; t < EK_PHYS_BODY_TYPE_COUNT; t++) {
    ek_phys2d_tree_query(w->trees[t], aabb, filter.mask_bits, ek_phys2d_collide_mover_cb, &ctx);
  }
}
