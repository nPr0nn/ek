// 2D Sensors: Parallel 3-tree AABB + GJK overlap detection, continuous bullet sensor hits,
// deterministic sorted diff for begin/end touch events (zero slab contention from worker lanes).
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

void ek_phys2d_sensor_create(ek_phys2d_world_t *w, ek_phys2d_shape_t *s) {
  EK_ASSERT(s->sensor_index == EK_PHYS2D_NULL_INDEX);
  s32 idx = (s32)w->sensors.count;
  ek_phys2d_sensor_t sensor;
  EK_MEM_ZERO(&sensor, sizeof(sensor));
  sensor.shape_id = s->id;
  EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensors, sensor);
  s->sensor_index = idx;
}

void ek_phys2d_sensor_destroy(ek_phys2d_world_t *w, ek_phys2d_shape_t *s) {
  if (s->sensor_index == EK_PHYS2D_NULL_INDEX) return;
  s32 idx = s->sensor_index;
  ek_phys2d_sensor_t *sensor = &w->sensors.data[idx];

  // Emit end touch events for every currently overlapping visitor
  for (u32 i = 0u; i < sensor->overlaps2.count; i++) {
    ek_phys2d_visitor_t v = sensor->overlaps2.data[i];
    ek_phys2d_sensor_touch_event_t ev = { .sensor_shape = s->handle, .visitor_shape = v.handle };
    EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_end_events[w->end_event_idx], ev);
  }

  EK_PHYS2D_BUCKET_FREE(&w->slab, sensor->hits);
  EK_PHYS2D_BUCKET_FREE(&w->slab, sensor->overlaps1);
  EK_PHYS2D_BUCKET_FREE(&w->slab, sensor->overlaps2);

  u32 last = w->sensors.count - 1u;
  if ((u32)idx != last) {
    w->sensors.data[idx] = w->sensors.data[last];
    w->shapes[w->sensors.data[idx].shape_id].sensor_index = idx;
  }
  w->sensors.count = last;
  s->sensor_index = EK_PHYS2D_NULL_INDEX;
}

// ---------------------------------------------------------------------------
// Parallel Sensor Overlap Discovery

typedef struct {
  u32 sensor_idx;
  ek_phys2d_visitor_t visitor;
} ek_phys2d_sensor_overlap_rec_t;

typedef struct {
  ek_phys2d_world_t *world;
  ek_phys2d_sensor_overlap_rec_t *recs;
  sp_atomic_u32_t rec_count;
  u32 rec_cap;
  u32 sensor_count;
  u32 worker_count;
} ek_phys2d_sensor_task_ctx_t;

typedef struct {
  ek_phys2d_sensor_task_ctx_t *task;
  const ek_phys2d_shape_t *sensor_shape;
  ek_phys2d_transform_t sensor_xf;
  u32 sensor_idx;
} ek_phys2d_sensor_query_t;

static bool ek_phys2d_sensor_tree_cb(s32 proxy_id, u64 user_data, void *vctx) {
  (void)proxy_id;
  ek_phys2d_sensor_query_t *q = (ek_phys2d_sensor_query_t *)vctx;
  ek_phys2d_world_t *w = q->task->world;
  s32 other_id = (s32)user_data;
  const ek_phys2d_shape_t *ss = q->sensor_shape;
  if (other_id == ss->id) return true;

  const ek_phys2d_shape_t *os = &w->shapes[other_id];
  if (!os->enable_sensor_events) return true;
  if (os->body_id == ss->body_id) return true;
  if (!ek_phys_filter_match(ss->filter, os->filter)) return true;

  if ((ss->enable_custom_filtering || os->enable_custom_filtering) && w->custom_filter_fn) {
    if (!w->custom_filter_fn(ss->handle, os->handle, w->custom_filter_ctx)) return true;
  }

  ek_phys2d_transform_t other_xf = ek_phys2d_get_body_sim_const(w, &w->bodies[os->body_id])->transform;
  ek_phys2d_distance_input_t din = {
    .proxy_a = ek_phys2d_shape_make_proxy(ss),
    .proxy_b = ek_phys2d_shape_make_proxy(os),
    .xf_a = q->sensor_xf,
    .xf_b = other_xf,
    .use_radii = true,
  };
  ek_phys2d_simplex_cache_t cache = { 0 };
  ek_phys2d_distance_output_t dout = ek_phys2d_shape_distance(&din, &cache);
  if (dout.distance >= 10.0f * FLT_EPSILON) return true;

  u32 slot = sp_atomic_u32_add(&q->task->rec_count, 1u, SP_ATOMIC_RELAXED);
  if (slot < q->task->rec_cap) {
    q->task->recs[slot] = (ek_phys2d_sensor_overlap_rec_t){
      .sensor_idx = q->sensor_idx,
      .visitor = { .shape_id = other_id, .handle = os->handle },
    };
  }
  return true;
}

static void ek_phys2d_sensor_worker(void *vctx, u64 chunk_idx) {
  ek_phys2d_sensor_task_ctx_t *tctx = (ek_phys2d_sensor_task_ctx_t *)vctx;
  ek_phys2d_world_t *w = tctx->world;
  u32 start = (u32)(chunk_idx * 16u);
  u32 end = start + 16u;
  if (end > tctx->sensor_count) end = tctx->sensor_count;

  for (u32 si = start; si < end; si++) {
    const ek_phys2d_sensor_t *sensor = &w->sensors.data[si];
    const ek_phys2d_shape_t *ss = &w->shapes[sensor->shape_id];
    const ek_phys2d_body_t *body = &w->bodies[ss->body_id];
    if (body->set_index == EK_PHYS2D_SET_DISABLED || !ss->enable_sensor_events) continue;

    ek_phys2d_sensor_query_t q = {
      .task = tctx,
      .sensor_shape = ss,
      .sensor_xf = ek_phys2d_get_body_sim_const(w, body)->transform,
      .sensor_idx = si,
    };
    ek_phys2d_aabb_t bounds = ss->aabb;
    ek_phys2d_tree_query(w->trees[EK_PHYS_STATIC], bounds, ss->filter.mask_bits, ek_phys2d_sensor_tree_cb, &q);
    ek_phys2d_tree_query(w->trees[EK_PHYS_KINEMATIC], bounds, ss->filter.mask_bits, ek_phys2d_sensor_tree_cb, &q);
    ek_phys2d_tree_query(w->trees[EK_PHYS_DYNAMIC], bounds, ss->filter.mask_bits, ek_phys2d_sensor_tree_cb, &q);
  }
}

static void ek_phys2d_sort_visitors(ek_phys2d_visitor_t *v, u32 n) {
  // Insertion sort (tiny N per sensor) with deterministic shape_id + handle order
  for (u32 i = 1u; i < n; i++) {
    ek_phys2d_visitor_t key = v[i];
    u32 j = i;
    while (j > 0u && (v[j - 1u].shape_id > key.shape_id ||
                      (v[j - 1u].shape_id == key.shape_id && v[j - 1u].handle.v > key.handle.v))) {
      v[j] = v[j - 1u];
      j--;
    }
    v[j] = key;
  }
}

void ek_phys2d_sensors_update(ek_phys2d_world_t *w, u32 worker_count) {
  u32 scount = w->sensors.count;
  if (scount == 0u) return;

  ek_temp_t stmp = ek_scratch_begin(w->arena);
  ek_arena_t *scratch = stmp.arena;

  // Swap overlap buffers and seed overlaps2 with continuous bullet hits
  for (u32 si = 0u; si < scount; si++) {
    ek_phys2d_sensor_t *s = &w->sensors.data[si];
    ek_phys2d_visitor_t *tmp_d = s->overlaps1.data; u32 tmp_cap = s->overlaps1.cap;
    s->overlaps1.data = s->overlaps2.data; s->overlaps1.count = s->overlaps2.count; s->overlaps1.cap = s->overlaps2.cap;
    s->overlaps2.data = tmp_d; s->overlaps2.count = 0u; s->overlaps2.cap = tmp_cap;

    for (u32 hi = 0u; hi < s->hits.count; hi++) {
      EK_PHYS2D_BUCKET_PUSH(&w->slab, s->overlaps2, s->hits.data[hi]);
    }
    s->hits.count = 0u;
  }

  // Parallel tree + GJK overlap query into lock-free scratch buffer
  u32 rec_cap = scount * 64u + 1024u;
  ek_phys2d_sensor_task_ctx_t tctx = {
    .world = w,
    .recs = EK_PUSH_ARRAY_NO_ZERO(scratch, ek_phys2d_sensor_overlap_rec_t, rec_cap),
    .rec_cap = rec_cap,
    .sensor_count = scount,
    .worker_count = worker_count,
  };
  u32 chunks = (scount + 15u) / 16u;
  if (worker_count > 1u && chunks > 1u && ek_lane_can_assist()) {
    ek_lane_assist(ek_phys2d_sensor_worker, &tctx, chunks);
  } else {
    for (u32 ch = 0u; ch < chunks; ch++) ek_phys2d_sensor_worker(&tctx, ch);
  }

  // Scatter worker records into per-sensor overlaps2 (serially -> zero slab contention)
  u32 rcount = sp_atomic_u32_load(&tctx.rec_count, SP_ATOMIC_RELAXED);
  if (rcount > rec_cap) rcount = rec_cap;
  for (u32 i = 0u; i < rcount; i++) {
    ek_phys2d_sensor_overlap_rec_t r = tctx.recs[i];
    EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensors.data[r.sensor_idx].overlaps2, r.visitor);
  }

  // Deterministically sort, deduplicate, and diff overlaps1 vs overlaps2
  for (u32 si = 0u; si < scount; si++) {
    ek_phys2d_sensor_t *s = &w->sensors.data[si];
    ek_phys2d_shape_t *ss = &w->shapes[s->shape_id];
    ek_phys2d_shape_h sensor_h = ss->handle;

    if (s->overlaps2.count > 1u) {
      ek_phys2d_sort_visitors(s->overlaps2.data, s->overlaps2.count);
      u32 uniq = 0u;
      for (u32 i = 0u; i < s->overlaps2.count; i++) {
        if (uniq == 0u || s->overlaps2.data[i].shape_id != s->overlaps2.data[uniq - 1u].shape_id) {
          s->overlaps2.data[uniq++] = s->overlaps2.data[i];
        }
      }
      s->overlaps2.count = uniq;
    }

    u32 c1 = s->overlaps1.count, c2 = s->overlaps2.count;
    const ek_phys2d_visitor_t *r1 = s->overlaps1.data;
    const ek_phys2d_visitor_t *r2 = s->overlaps2.data;
    u32 i1 = 0u, i2 = 0u;
    while (i1 < c1 && i2 < c2) {
      if (r1[i1].shape_id == r2[i2].shape_id) {
        if (r1[i1].handle.v == r2[i2].handle.v) {
          i1++; i2++;
        } else {
          // Handle generation changed: end old, begin new
          ek_phys2d_sensor_touch_event_t ev_end = { sensor_h, r1[i1].handle };
          EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_end_events[w->end_event_idx], ev_end);
          ek_phys2d_sensor_touch_event_t ev_beg = { sensor_h, r2[i2].handle };
          EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_begin_events, ev_beg);
          i1++; i2++;
        }
      } else if (r1[i1].shape_id < r2[i2].shape_id) {
        ek_phys2d_sensor_touch_event_t ev = { sensor_h, r1[i1].handle };
        EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_end_events[w->end_event_idx], ev);
        i1++;
      } else {
        ek_phys2d_sensor_touch_event_t ev = { sensor_h, r2[i2].handle };
        EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_begin_events, ev);
        i2++;
      }
    }
    while (i1 < c1) {
      ek_phys2d_sensor_touch_event_t ev = { sensor_h, r1[i1].handle };
      EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_end_events[w->end_event_idx], ev);
      i1++;
    }
    while (i2 < c2) {
      ek_phys2d_sensor_touch_event_t ev = { sensor_h, r2[i2].handle };
      EK_PHYS2D_BUCKET_PUSH(&w->slab, w->sensor_begin_events, ev);
      i2++;
    }
  }

  ek_temp_end(stmp);
}
