// 2D Watertight Polygon-to-Chain Loop Builder (spatial weld, T-junction DDA split,
// antiparallel twin cancellation, pinch detection, sharpest-right-turn loop extraction,
// cone-based collinear point simplification) + ghost-vertex repair helper.
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// Tiny scratch-arena-backed open-addressed u64 -> s32 map (zero malloc).
typedef struct {
  u64 *keys;
  s32 *vals;
  u8  *used;
  u32 cap;
  u32 mask;
} ek_phys2d_u64_map_t;

static ek_phys2d_u64_map_t ek_phys2d_u64_map_create(ek_arena_t *arena, u32 expected) {
  u32 cap = ek_phys_next_pow2(expected < 8u ? 16u : expected * 2u);
  return (ek_phys2d_u64_map_t){
    .keys = EK_PUSH_ARRAY(arena, u64, cap),
    .vals = EK_PUSH_ARRAY(arena, s32, cap),
    .used = EK_PUSH_ARRAY(arena, u8, cap),
    .cap = cap,
    .mask = cap - 1u,
  };
}

static s32 *ek_phys2d_u64_map_get(const ek_phys2d_u64_map_t *m, u64 key) {
  u32 idx = (u32)ek_phys_hash64(key) & m->mask;
  while (m->used[idx]) {
    if (m->keys[idx] == key) return &m->vals[idx];
    idx = (idx + 1u) & m->mask;
  }
  return NULL;
}

static void ek_phys2d_u64_map_put(ek_phys2d_u64_map_t *m, u64 key, s32 val) {
  u32 idx = (u32)ek_phys_hash64(key) & m->mask;
  while (m->used[idx]) {
    if (m->keys[idx] == key) { m->vals[idx] = val; return; }
    idx = (idx + 1u) & m->mask;
  }
  m->used[idx] = 1u;
  m->keys[idx] = key;
  m->vals[idx] = val;
}

static inline u64 ek_phys2d_cell_key(s32 x, s32 y) {
  return ((u64)(u32)x << 32u) | (u64)(u32)y;
}

static inline u64 ek_phys2d_edge_key(s32 v1, s32 v2) {
  return ((u64)(u32)v1 << 32u) | (u64)(u32)v2;
}

static inline s32 ek_phys2d_cell_coord(f32 x, f32 inv_cell_size) {
  return (s32)ek_floorf(x * inv_cell_size);
}

static inline f32 ek_phys2d_dist_sq_to_seg(ek_vec2_t p, ek_vec2_t a, ek_vec2_t b) {
  ek_vec2_t d = ek_vec2_sub(b, a);
  f32 dd = ek_vec2_dot(d, d);
  if (dd == 0.0f) return ek_phys2d_dist_sq(p, a);
  f32 t = ek_phys_clampf(ek_vec2_dot(ek_vec2_sub(p, a), d) / dd, 0.0f, 1.0f);
  return ek_phys2d_dist_sq(p, ek_phys2d_mul_add(a, t, d));
}

typedef struct {
  s32 v1, v2;
} ek_phys2d_builder_edge_t;

typedef struct {
  f32 fraction;
  s32 vertex;
} ek_phys2d_edge_split_t;

static u32 ek_phys2d_remove_collinear_points(const ek_vec2_t *points, u32 count, f32 tol, ek_vec2_t *out) {
  f32 tol_sq = tol * tol;
  s32 start = -1;
  for (u32 i = 0u; i < count; i++) {
    ek_vec2_t prev = points[i > 0u ? i - 1u : count - 1u];
    ek_vec2_t next = points[i + 1u < count ? i + 1u : 0u];
    if (ek_phys2d_dist_sq_to_seg(points[i], prev, next) > tol_sq) {
      start = (s32)i;
      break;
    }
  }
  if (start < 0) return 0u;

  u32 out_count = 0u;
  out[out_count++] = points[start];

  ek_vec2_t anchor = points[start];
  bool has_cone = false;
  ek_vec2_t left = { 0.0f, 0.0f }, right = { 0.0f, 0.0f };
  f32 reach_sq = 0.0f;

  for (u32 k = 1u; k < count; k++) {
    ek_vec2_t pt = points[((u32)start + k) % count];
    ek_vec2_t next = points[((u32)start + k + 1u) % count];

    ek_vec2_t offset = ek_vec2_sub(pt, anchor);
    f32 dsq = ek_vec2_dot(offset, offset);

    bool cone_valid = has_cone;
    ek_vec2_t cl = left, cr = right;
    if (dsq > tol_sq) {
      f32 d = ek_sqrtf(dsq);
      ek_vec2_t u = ek_vec2_scale(offset, 1.0f / d);
      f32 s = tol / d;
      f32 c = ek_sqrtf(1.0f - s * s);
      ek_vec2_t pl = { c * u.x - s * u.y, s * u.x + c * u.y };
      ek_vec2_t pr = { c * u.x + s * u.y, c * u.y - s * u.x };
      if (!cone_valid) {
        cl = pl; cr = pr; cone_valid = true;
      } else {
        if (ek_phys2d_cross(pl, cl) > 0.0f) cl = pl;
        if (ek_phys2d_cross(cr, pr) > 0.0f) cr = pr;
      }
    }

    ek_vec2_t reach = ek_vec2_sub(next, anchor);
    f32 new_reach_sq = ek_phys_maxf(reach_sq, dsq);
    bool collinear = ek_vec2_dot(reach, reach) >= new_reach_sq;
    if (collinear && cone_valid) {
      collinear = ek_phys2d_cross(cr, reach) >= 0.0f && ek_phys2d_cross(reach, cl) >= 0.0f;
    }

    if (collinear) {
      has_cone = cone_valid;
      left = cl; right = cr;
      reach_sq = new_reach_sq;
      continue;
    }

    if (ek_phys2d_dist_sq(pt, out[out_count - 1u]) > tol_sq) {
      out[out_count++] = pt;
    }
    anchor = pt;
    has_cone = false;
    reach_sq = 0.0f;
  }

  while (out_count > 1u && ek_phys2d_dist_sq(out[out_count - 1u], out[0]) <= tol_sq) {
    out_count--;
  }
  return out_count;
}

ek_phys2d_chain_build_result_t ek_phys2d_compute_chains(ek_arena_t *arena, const ek_phys2d_polygon_t *polygons, u32 count,
                                                f32 weld_tolerance, f32 linear_slop) {
  ek_phys2d_chain_build_result_t result = { .status = EK_PHYS2D_CHAIN_EMPTY };
  if (linear_slop <= 0.0f) linear_slop = EK_PHYS2D_SLOP(1.0f);
  if (!polygons || count == 0u || !ek_phys_f32_valid(weld_tolerance)) return result;

  u32 input_count = 0u;
  for (u32 i = 0u; i < count; i++) {
    EK_ASSERT(polygons[i].count >= 3u && polygons[i].count <= EK_PHYS2D_MAX_POLY_VERTS);
    input_count += polygons[i].count;
  }
  if (input_count < 3u) return result;

  ek_temp_t scratch = ek_scratch_begin(arena);
  ek_arena_t *sa = scratch.arena;

  f32 tol = ek_phys_maxf(weld_tolerance, linear_slop);
  f32 tol_sq = tol * tol;

  // 1. Spatial-hash vertex welding
  ek_vec2_t *vertices = EK_PUSH_ARRAY(sa, ek_vec2_t, input_count);
  s32 *remap = EK_PUSH_ARRAY(sa, s32, input_count);
  s32 *cell_next = EK_PUSH_ARRAY(sa, s32, input_count);
  ek_phys2d_u64_map_t cell_map = ek_phys2d_u64_map_create(sa, input_count);

  f32 weld_cell = 2.0f * tol;
  u32 vert_count = 0u;
  u32 in_idx = 0u;
  for (u32 i = 0u; i < count; i++) {
    const ek_phys2d_polygon_t *poly = &polygons[i];
    for (u32 j = 0u; j < poly->count; j++) {
      ek_vec2_t p = poly->vertices[j];
      s32 cx = (s32)ek_floorf(p.x / weld_cell);
      s32 cy = (s32)ek_floorf(p.y / weld_cell);
      s32 best = -1;
      f32 best_dsq = FLT_MAX;
      for (s32 dx = -1; dx <= 1; dx++) {
        for (s32 dy = -1; dy <= 1; dy++) {
          s32 *head = ek_phys2d_u64_map_get(&cell_map, ek_phys2d_cell_key(cx + dx, cy + dy));
          if (!head) continue;
          for (s32 k = *head; k >= 0; k = cell_next[k]) {
            f32 dsq = ek_phys2d_dist_sq(vertices[k], p);
            if (dsq < best_dsq) { best_dsq = dsq; best = k; }
          }
        }
      }
      if (best < 0 || best_dsq > tol_sq) {
        best = (s32)vert_count++;
        vertices[best] = p;
        u64 key = ek_phys2d_cell_key(cx, cy);
        s32 *head = ek_phys2d_u64_map_get(&cell_map, key);
        cell_next[best] = head ? *head : -1;
        ek_phys2d_u64_map_put(&cell_map, key, best);
      }
      remap[in_idx++] = best;
    }
  }

  // 2. T-junction edge splitting via spatial grid
  f32 len_sum = 0.0f;
  u32 input_edge_count = 0u;
  u32 base = 0u;
  for (u32 i = 0u; i < count; i++) {
    u32 pc = polygons[i].count;
    for (u32 j = 0u; j < pc; j++) {
      s32 v1 = remap[base + j];
      s32 v2 = remap[base + (j + 1u < pc ? j + 1u : 0u)];
      if (v1 != v2) {
        len_sum += ek_vec2_length(ek_vec2_sub(vertices[v2], vertices[v1]));
        input_edge_count++;
      }
    }
    base += pc;
  }
  if (input_edge_count == 0u) {
    ek_temp_end(scratch);
    return result;
  }

  f32 grid_cell = ek_phys_maxf(len_sum / (f32)input_edge_count, 4.0f * tol);
  f32 inv_grid_cell = 1.0f / grid_cell;
  ek_phys2d_u64_map_t grid = ek_phys2d_u64_map_create(sa, vert_count);
  s32 *grid_next = EK_PUSH_ARRAY(sa, s32, vert_count);
  for (u32 i = 0u; i < vert_count; i++) {
    u64 key = ek_phys2d_cell_key(ek_phys2d_cell_coord(vertices[i].x, inv_grid_cell),
                             ek_phys2d_cell_coord(vertices[i].y, inv_grid_cell));
    s32 *head = ek_phys2d_u64_map_get(&grid, key);
    grid_next[i] = head ? *head : -1;
    ek_phys2d_u64_map_put(&grid, key, (s32)i);
  }

  // Worst-case split count per edge is bounded by vert_count; allocate a generous edge buffer in scratch.
  u32 edge_cap = input_edge_count * 4u + 64u;
  ek_phys2d_builder_edge_t *edges = EK_PUSH_ARRAY(sa, ek_phys2d_builder_edge_t, edge_cap);
  u32 edge_count = 0u;
  ek_phys2d_edge_split_t *splits = EK_PUSH_ARRAY(sa, ek_phys2d_edge_split_t, vert_count);

  base = 0u;
  for (u32 i = 0u; i < count; i++) {
    u32 pc = polygons[i].count;
    for (u32 j = 0u; j < pc; j++) {
      s32 v1 = remap[base + j];
      s32 v2 = remap[base + (j + 1u < pc ? j + 1u : 0u)];
      if (v1 == v2) continue;

      ek_vec2_t p1 = vertices[v1], p2 = vertices[v2];
      ek_vec2_t d = ek_vec2_sub(p2, p1);
      f32 dd = ek_vec2_dot(d, d);
      u32 split_count = 0u;

      f32 lo_x = ek_phys_minf(p1.x, p2.x);
      f32 hi_x = ek_phys_maxf(p1.x, p2.x);
      f32 dx = p2.x - p1.x;
      s32 col0 = ek_phys2d_cell_coord(lo_x - tol, inv_grid_cell);
      s32 col1 = ek_phys2d_cell_coord(hi_x + tol, inv_grid_cell);
      for (s32 col = col0; col <= col1; col++) {
        f32 xa = ek_phys_clampf((f32)col * grid_cell - tol, lo_x, hi_x);
        f32 xb = ek_phys_clampf((f32)(col + 1) * grid_cell + tol, lo_x, hi_x);
        f32 ya = p1.y, yb = p2.y;
        if (dx != 0.0f) {
          f32 ta = ek_phys_clampf((xa - p1.x) / dx, 0.0f, 1.0f);
          f32 tb = ek_phys_clampf((xb - p1.x) / dx, 0.0f, 1.0f);
          ya = p1.y + ta * (p2.y - p1.y);
          yb = p1.y + tb * (p2.y - p1.y);
        }
        s32 row0 = ek_phys2d_cell_coord(ek_phys_minf(ya, yb) - tol, inv_grid_cell);
        s32 row1 = ek_phys2d_cell_coord(ek_phys_maxf(ya, yb) + tol, inv_grid_cell);
        for (s32 row = row0; row <= row1; row++) {
          s32 *head = ek_phys2d_u64_map_get(&grid, ek_phys2d_cell_key(col, row));
          if (!head) continue;
          for (s32 k = *head; k >= 0; k = grid_next[k]) {
            if (k == v1 || k == v2) continue;
            f32 frac = ek_vec2_dot(ek_vec2_sub(vertices[k], p1), d);
            if (frac <= 0.0f || dd <= frac) continue;
            frac /= dd;
            if (ek_phys2d_dist_sq(vertices[k], ek_phys2d_mul_add(p1, frac, d)) > tol_sq) continue;
            // Avoid duplicate vertex splits if grid cells overlapped
            bool seen = false;
            for (u32 s = 0u; s < split_count; s++) {
              if (splits[s].vertex == k) { seen = true; break; }
            }
            if (!seen && split_count < vert_count) {
              splits[split_count++] = (ek_phys2d_edge_split_t){ .fraction = frac, .vertex = k };
            }
          }
        }
      }

      // Insertion sort splits by (fraction, vertex)
      for (u32 k = 1u; k < split_count; k++) {
        ek_phys2d_edge_split_t sp = splits[k];
        u32 m = k;
        while (m > 0u && (splits[m - 1u].fraction > sp.fraction ||
                          (splits[m - 1u].fraction == sp.fraction && splits[m - 1u].vertex > sp.vertex))) {
          splits[m] = splits[m - 1u];
          m--;
        }
        splits[m] = sp;
      }

      // Grow scratch edge buffer if needed
      if (edge_count + split_count + 1u > edge_cap) {
        u32 new_cap = (edge_count + split_count + 1u) * 2u;
        ek_phys2d_builder_edge_t *ne = EK_PUSH_ARRAY(sa, ek_phys2d_builder_edge_t, new_cap);
        EK_MEM_COPY(ne, edges, (u64)edge_count * sizeof(ek_phys2d_builder_edge_t));
        edges = ne;
        edge_cap = new_cap;
      }

      s32 prev_v = v1;
      for (u32 k = 0u; k < split_count; k++) {
        edges[edge_count++] = (ek_phys2d_builder_edge_t){ prev_v, splits[k].vertex };
        prev_v = splits[k].vertex;
      }
      edges[edge_count++] = (ek_phys2d_builder_edge_t){ prev_v, v2 };
    }
    base += pc;
  }

  // 3. Cancel antiparallel twin edges
  u8 *alive = EK_PUSH_ARRAY(sa, u8, edge_count);
  s32 *edge_next = EK_PUSH_ARRAY(sa, s32, edge_count);
  ek_phys2d_u64_map_t edge_map = ek_phys2d_u64_map_create(sa, edge_count);
  bool has_dup = false;

  for (u32 i = 0u; i < edge_count; i++) {
    alive[i] = 1u;
    ek_phys2d_builder_edge_t e = edges[i];
    s32 *rev = ek_phys2d_u64_map_get(&edge_map, ek_phys2d_edge_key(e.v2, e.v1));
    if (rev && *rev >= 0) {
      s32 other = *rev;
      *rev = edge_next[other];
      alive[other] = 0u;
      alive[i] = 0u;
      continue;
    }
    u64 key = ek_phys2d_edge_key(e.v1, e.v2);
    s32 *cur = ek_phys2d_u64_map_get(&edge_map, key);
    edge_next[i] = cur ? *cur : -1;
    ek_phys2d_u64_map_put(&edge_map, key, (s32)i);
    if (edge_next[i] >= 0) has_dup = true;
  }

  // 4. CSR outgoing adjacency list via counting sort + pinch detection
  u32 *out_start = EK_PUSH_ARRAY(sa, u32, vert_count + 1u);
  s32 *out_edges = EK_PUSH_ARRAY(sa, s32, edge_count);
  for (u32 i = 0u; i < edge_count; i++) {
    if (alive[i]) out_start[edges[i].v1 + 1]++;
  }
  for (u32 i = 0u; i < vert_count; i++) out_start[i + 1u] += out_start[i];

  u32 *fill = EK_PUSH_ARRAY(sa, u32, vert_count);
  EK_MEM_COPY(fill, out_start, (u64)vert_count * sizeof(u32));
  for (u32 i = 0u; i < edge_count; i++) {
    if (alive[i]) out_edges[fill[edges[i].v1]++] = (s32)i;
  }

  bool has_pinch = false;
  for (u32 i = 0u; i < vert_count && !has_pinch; i++) {
    u32 deg = out_start[i + 1u] - out_start[i];
    if (deg < 2u) continue;
    s32 target = edges[out_edges[out_start[i]]].v2;
    for (u32 j = out_start[i] + 1u; j < out_start[i + 1u]; j++) {
      if (edges[out_edges[j]].v2 != target) { has_pinch = true; break; }
    }
  }

  result.status = has_dup ? EK_PHYS2D_CHAIN_OVERLAP : (has_pinch ? EK_PHYS2D_CHAIN_CORNER_TOUCH : EK_PHYS2D_CHAIN_OK);

  // 5. Extract loops via sharpest right turn + collinear removal
  u8 *used = EK_PUSH_ARRAY(sa, u8, edge_count);
  ek_vec2_t *loop = EK_PUSH_ARRAY(sa, ek_vec2_t, edge_count);
  ek_vec2_t *reduced = EK_PUSH_ARRAY(sa, ek_vec2_t, edge_count);
  ek_phys2d_chain_loop_t *tmp_chains = EK_PUSH_ARRAY(sa, ek_phys2d_chain_loop_t, edge_count);
  u32 chain_count = 0u;

  for (u32 first = 0u; first < edge_count; first++) {
    if (!alive[first] || used[first]) continue;
    u32 loop_count = 0u;
    s32 eidx = (s32)first;
    bool open_path = false;

    for (;;) {
      used[eidx] = 1u;
      ek_phys2d_builder_edge_t e = edges[eidx];
      loop[loop_count++] = vertices[e.v1];

      ek_vec2_t p1 = vertices[e.v1], p2 = vertices[e.v2];
      ek_vec2_t dir = ek_vec2_sub(p2, p1);
      s32 next_edge = -1;
      f32 best_angle = FLT_MAX;

      for (u32 k = out_start[e.v2]; k < out_start[e.v2 + 1]; k++) {
        s32 cand = out_edges[k];
        if (used[cand] && cand != (s32)first) continue;
        ek_vec2_t cand_dir = ek_vec2_sub(vertices[edges[cand].v2], p2);
        f32 angle = ek_atan2f(ek_phys2d_cross(dir, cand_dir), ek_vec2_dot(dir, cand_dir));
        if (angle < best_angle) {
          best_angle = angle;
          next_edge = cand;
        }
      }

      if (next_edge < 0) { open_path = true; break; }
      if (next_edge == (s32)first) break;
      eidx = next_edge;
    }

    if (open_path) continue;
    u32 pt_count = ek_phys2d_remove_collinear_points(loop, loop_count, linear_slop, reduced);
    if (pt_count < 3u) continue;

    ek_vec2_t *out_pts = EK_PUSH_ARRAY(arena, ek_vec2_t, pt_count);
    EK_MEM_COPY(out_pts, reduced, (u64)pt_count * sizeof(ek_vec2_t));
    tmp_chains[chain_count++] = (ek_phys2d_chain_loop_t){
      .points = out_pts,
      .count = pt_count,
      .is_loop = true,
    };
  }

  if (chain_count > 0u) {
    result.chains = EK_PUSH_ARRAY(arena, ek_phys2d_chain_loop_t, chain_count);
    EK_MEM_COPY(result.chains, tmp_chains, (u64)chain_count * sizeof(ek_phys2d_chain_loop_t));
    result.chain_count = chain_count;
  }

  ek_temp_end(scratch);
  return result;
}
