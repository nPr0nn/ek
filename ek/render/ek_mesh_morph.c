// One mesh turning into another (ek_mesh.h: ek_mesh_morph_*). Pure. Unity
// fragment after ek_mesh.c.
//
// Both meshes become signed distances on one grid (negative inside), each in
// its own bounding box: the boxes are matched, so a flat star and a tall pi
// fill the same cells, and the box itself glides from one to the other. A
// frame blends the two fields and takes the surface where the blend is zero
// (surface nets: a vertex in every cell the surface crosses, a quad for every
// grid edge it crosses). Whatever the meshes are, what's between is a closed
// surface: holes close, parts grow out and shrink away, nothing tears. At the
// ends it is the meshes themselves, triangle for triangle.
//
// Distances: every triangle writes its closest point into the nodes around
// it, and a vector distance transform (two sweeps over the 26 neighbours)
// carries the closest points through the grid. Inside is a nonzero winding,
// counted along the three axes (two of the three must agree, so a ray that
// grazes an edge does no harm).

#define EK_MORPH_CELLS 40u // along the longest side
#define EK_MORPH_MIN_CELLS 10u
#define EK_MORPH_MARGIN 2u // empty nodes around

typedef struct {
  const ek_mesh_data_t *d;
  ek_vec3_t origin, scale; // to grid coordinates
} ek_morph_source_t;

static u32 ek_morph_tri_count(const ek_mesh_data_t *d) {
  return (d->indices ? d->index_count : d->vertex_count) / 3u;
}

static u32 ek_morph_corner(const ek_mesh_data_t *d, u32 i) {
  return d->indices ? d->indices[i] : i;
}

static ek_vec3_t ek_morph_point(const ek_morph_source_t *s, u32 corner) {
  ek_vec3_t p = ek_vec3_sub(s->d->positions[ek_morph_corner(s->d, corner)], s->origin);
  return (ek_vec3_t){ p.x * s->scale.x + (f32)EK_MORPH_MARGIN, p.y * s->scale.y + (f32)EK_MORPH_MARGIN, p.z * s->scale.z + (f32)EK_MORPH_MARGIN };
}

// The point of a triangle nearest to p (Ericson, Real-Time Collision Detection 5.1.5).
static ek_vec3_t ek_morph_closest(ek_vec3_t p, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c) {
  ek_vec3_t ab = ek_vec3_sub(b, a), ac = ek_vec3_sub(c, a), ap = ek_vec3_sub(p, a);
  f32 d1 = ek_vec3_dot(ab, ap), d2 = ek_vec3_dot(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f) return a;
  ek_vec3_t bp = ek_vec3_sub(p, b);
  f32 d3 = ek_vec3_dot(ab, bp), d4 = ek_vec3_dot(ac, bp);
  if (d3 >= 0.0f && d4 <= d3) return b;
  f32 vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f && d1 - d3 > 0.0f) return ek_vec3_add(a, ek_vec3_scale(ab, d1 / (d1 - d3)));
  ek_vec3_t cp = ek_vec3_sub(p, c);
  f32 d5 = ek_vec3_dot(ab, cp), d6 = ek_vec3_dot(ac, cp);
  if (d6 >= 0.0f && d5 <= d6) return c;
  f32 vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f && d2 - d6 > 0.0f) return ek_vec3_add(a, ek_vec3_scale(ac, d2 / (d2 - d6)));
  f32 va = d3 * d6 - d5 * d4, e = d4 - d3, g = d5 - d6;
  if (va <= 0.0f && e >= 0.0f && g >= 0.0f && e + g > 0.0f) return ek_vec3_add(b, ek_vec3_scale(ek_vec3_sub(c, b), e / (e + g)));
  f32 sum = va + vb + vc;
  if (!(sum > 0.0f)) return a; // no area
  return ek_vec3_add(a, ek_vec3_add(ek_vec3_scale(ab, vb / sum), ek_vec3_scale(ac, vc / sum)));
}

// The winding along one axis: a triangle's crossing counts for every node
// after it. wind: a count per node, zero.
static void ek_morph_winding(const ek_mesh_morph_t *m, const ek_morph_source_t *s, u32 axis, s16 *wind) {
  const u32 u = (axis + 1u) % 3u, v = (axis + 2u) % 3u;
  const u32 stride[3] = { 1u, m->nodes[0], m->nodes[0] * m->nodes[1] };
  u32 tris = ek_morph_tri_count(s->d);
  // Rays a little off the nodes: they miss edges that lie on the grid.
  const f32 off_u = 1.37e-3f, off_v = 2.11e-3f;
  for (u32 t = 0; t < tris; t++) {
    f32 p[3][3];
    for (u32 k = 0; k < 3u; k++) {
      ek_vec3_t q = ek_morph_point(s, t * 3u + k);
      p[k][0] = q.x;
      p[k][1] = q.y;
      p[k][2] = q.z;
    }
    f32 area = (p[1][u] - p[0][u]) * (p[2][v] - p[0][v]) - (p[1][v] - p[0][v]) * (p[2][u] - p[0][u]);
    if (area == 0.0f) continue; // seen edge on
    f32 lo_u = EK_MIN(p[0][u], EK_MIN(p[1][u], p[2][u])), hi_u = EK_MAX(p[0][u], EK_MAX(p[1][u], p[2][u]));
    f32 lo_v = EK_MIN(p[0][v], EK_MIN(p[1][v], p[2][v])), hi_v = EK_MAX(p[0][v], EK_MAX(p[1][v], p[2][v]));
    s32 u0 = (s32)ek_floorf(lo_u - off_u), u1 = (s32)ek_ceilf(hi_u), v0 = (s32)ek_floorf(lo_v - off_v), v1 = (s32)ek_ceilf(hi_v);
    for (s32 j = EK_MAX(v0, 0); j <= EK_MIN(v1, (s32)m->nodes[v] - 1); j++) {
      for (s32 i = EK_MAX(u0, 0); i <= EK_MIN(u1, (s32)m->nodes[u] - 1); i++) {
        f32 x = (f32)i + off_u, y = (f32)j + off_v;
        f32 w0 = (p[2][u] - p[1][u]) * (y - p[1][v]) - (p[2][v] - p[1][v]) * (x - p[1][u]);
        f32 w1 = (p[0][u] - p[2][u]) * (y - p[2][v]) - (p[0][v] - p[2][v]) * (x - p[2][u]);
        f32 w2 = area - w0 - w1;
        bool in = area > 0.0f ? w0 >= 0.0f && w1 >= 0.0f && w2 > 0.0f : w0 <= 0.0f && w1 <= 0.0f && w2 < 0.0f;
        if (!in) continue;
        f32 at = (w0 * p[0][axis] + w1 * p[1][axis] + w2 * p[2][axis]) / area;
        s32 from = (s32)ek_ceilf(EK_CLAMP(at, 0.0f, 1e6f));
        if (from >= (s32)m->nodes[axis]) continue;
        wind[(u32)i * stride[u] + (u32)j * stride[v] + (u32)from * stride[axis]] =
            (s16)(wind[(u32)i * stride[u] + (u32)j * stride[v] + (u32)from * stride[axis]] + (area > 0.0f ? 1 : -1));
      }
    }
  }
  for (u32 j = 0; j < m->nodes[v]; j++) {
    for (u32 i = 0; i < m->nodes[u]; i++) {
      s16 sum = 0;
      for (u32 k = 0; k < m->nodes[axis]; k++) {
        s16 *w = &wind[i * stride[u] + j * stride[v] + k * stride[axis]];
        sum = (s16)(sum + *w);
        *w = sum;
      }
    }
  }
}

// The mesh's signed distances at the nodes, in cells.
static f32 *ek_morph_field(ek_arena_t *arena, const ek_mesh_morph_t *m, const ek_morph_source_t *s) {
  const u32 nx = m->nodes[0], ny = m->nodes[1], nz = m->nodes[2], n = nx * ny * nz;
  f32 *field = EK_PUSH_ARRAY(arena, f32, n);
  ek_temp_t temp = ek_scratch_begin(arena);
  ek_vec3_t *closest = EK_PUSH_ARRAY(temp.arena, ek_vec3_t, n); // the closest point so far
  f32 *d2 = EK_PUSH_ARRAY(temp.arena, f32, n);
  for (u32 i = 0; i < n; i++) d2[i] = 1e30f;
  u32 tris = ek_morph_tri_count(s->d);
  for (u32 t = 0; t < tris; t++) {
    ek_vec3_t a = ek_morph_point(s, t * 3u), b = ek_morph_point(s, t * 3u + 1u), c = ek_morph_point(s, t * 3u + 2u);
    ek_vec3_t lo = ek_vec3_min(a, ek_vec3_min(b, c)), hi = ek_vec3_max(a, ek_vec3_max(b, c));
    u32 x0 = (u32)EK_MAX(lo.x - 1.0f, 0.0f), x1 = EK_MIN((u32)EK_MAX(hi.x + 2.0f, 0.0f), nx - 1u);
    u32 y0 = (u32)EK_MAX(lo.y - 1.0f, 0.0f), y1 = EK_MIN((u32)EK_MAX(hi.y + 2.0f, 0.0f), ny - 1u);
    u32 z0 = (u32)EK_MAX(lo.z - 1.0f, 0.0f), z1 = EK_MIN((u32)EK_MAX(hi.z + 2.0f, 0.0f), nz - 1u);
    for (u32 z = z0; z <= z1; z++) {
      for (u32 y = y0; y <= y1; y++) {
        for (u32 x = x0; x <= x1; x++) {
          ek_vec3_t p = { (f32)x, (f32)y, (f32)z }, q = ek_morph_closest(p, a, b, c);
          f32 d = ek_vec3_length_sq(ek_vec3_sub(p, q));
          u32 i = (z * ny + y) * nx + x;
          if (d < d2[i]) {
            d2[i] = d;
            closest[i] = q;
          }
        }
      }
    }
  }
  // The transform: forward over the 13 neighbours before a node, then backward over the 13 after.
  for (u32 pass = 0; pass < 2u; pass++) {
    s32 dir = pass ? -1 : 1;
    for (u32 k = 0; k < n; k++) {
      u32 i = pass ? n - 1u - k : k;
      s32 x = (s32)(i % nx), y = (s32)(i / nx % ny), z = (s32)(i / (nx * ny));
      for (s32 o = 0; o < 13; o++) { // (-1,-1,-1) .. (-1,0,0): the ones a scan has passed
        s32 ox = x + dir * (o % 3 - 1), oy = y + dir * (o / 3 % 3 - 1), oz = z + dir * (o / 9 - 1);
        if (ox < 0 || oy < 0 || oz < 0 || ox >= (s32)nx || oy >= (s32)ny || oz >= (s32)nz) continue;
        u32 j = ((u32)oz * ny + (u32)oy) * nx + (u32)ox;
        if (d2[j] >= 1e30f) continue;
        f32 d = ek_vec3_length_sq(ek_vec3_sub((ek_vec3_t){ (f32)x, (f32)y, (f32)z }, closest[j]));
        if (d < d2[i]) {
          d2[i] = d;
          closest[i] = closest[j];
        }
      }
    }
  }
  s16 *wind[3];
  for (u32 a = 0; a < 3u; a++) {
    wind[a] = EK_PUSH_ARRAY(temp.arena, s16, n);
    ek_morph_winding(m, s, a, wind[a]);
  }
  u32 inside = 0;
  for (u32 i = 0; i < n; i++) {
    bool in = (wind[0][i] != 0) + (wind[1][i] != 0) + (wind[2][i] != 0) >= 2;
    field[i] = in ? -ek_sqrtf(d2[i]) : ek_sqrtf(d2[i]);
    inside += in;
  }
  // A flat or open mesh has no inside: a skin over it instead.
  if (!inside) for (u32 i = 0; i < n; i++) field[i] -= 0.75f;
  ek_temp_end(temp);
  return field;
}

typedef struct {
  ek_vec3_t pos, norm;
} ek_morph_vertex_t;

// A cell's edges by their corners (bit 0: y, 1: z, 2: x), along x, y and z.
static const u8 ek_morph_edges[12][2] = {
  { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }, { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 },
};

// The surface of the blend at t: its triangles, three vertices each, into
// out_pos and out_norm (as many as fit in room; NULL: only counted). The
// vertices it has.
static u32 ek_morph_surface(const ek_mesh_morph_t *m, f32 t, ek_vec3_t *out_pos, ek_vec3_t *out_norm, u32 room) {
  const u32 nx = m->nodes[0], ny = m->nodes[1], nz = m->nodes[2], row = nx, slab = nx * ny, n = slab * nz;
  ek_temp_t temp = ek_scratch_begin(NULL);
  f32 *f = ek_arena_push_no_zero(temp.arena, (u64)n * sizeof(f32), 16);
  for (u32 i = 0; i < n; i++) f[i] = m->field_a[i] + (m->field_b[i] - m->field_a[i]) * t;
  ek_vec3_t lo = ek_vec3_lerp(m->box_a.min, m->box_b.min, t), hi = ek_vec3_lerp(m->box_a.max, m->box_b.max, t);
  ek_vec3_t cell = { (hi.x - lo.x) / (f32)m->cells[0], (hi.y - lo.y) / (f32)m->cells[1], (hi.z - lo.z) / (f32)m->cells[2] };
  u32 *index = ek_arena_push_no_zero(temp.arena, (u64)n * sizeof(u32), 16); // the cell's vertex, where it has one
  u32 count = 0, vertices = 0;
  ek_morph_vertex_t *v = NULL;
  u32 cap = 0;
  if (out_pos) {
    cap = EK_MIN(room, n);
    v = ek_arena_push_no_zero(temp.arena, (u64)(cap + 1u) * sizeof(ek_morph_vertex_t), 16);
  }
  for (u32 z = 0; z + 1u < nz; z++) {
    for (u32 y = 0; y + 1u < ny; y++) {
      u32 i = z * slab + y * row;
      // The signs of the four nodes on the cells' left side carry over from one cell to the next.
      u32 left = (u32)(f[i] < 0.0f) | (u32)(f[i + row] < 0.0f) << 1 | (u32)(f[i + slab] < 0.0f) << 2 | (u32)(f[i + slab + row] < 0.0f) << 3;
      for (u32 x = 0; x + 1u < nx; x++, i++) {
        u32 k = i + 1u;
        u32 right = (u32)(f[k] < 0.0f) | (u32)(f[k + row] < 0.0f) << 1 | (u32)(f[k + slab] < 0.0f) << 2 | (u32)(f[k + slab + row] < 0.0f) << 3;
        u32 mask = left | right << 4;
        u32 was = left;
        left = right;
        if (mask == 0u || mask == 255u) continue;
        if (out_pos && vertices < cap) {
          // The mean of where the surface crosses the cell's edges.
          f32 c[8] = { f[i], f[i + row], f[i + slab], f[i + slab + row], f[k], f[k + row], f[k + slab], f[k + slab + row] };
          ek_vec3_t p = { 0, 0, 0 };
          f32 hits = 0.0f;
          for (u32 e = 0; e < 12u; e++) {
            u32 a = ek_morph_edges[e][0], b = ek_morph_edges[e][1];
            if ((c[a] < 0.0f) == (c[b] < 0.0f)) continue;
            f32 s = c[a] / (c[a] - c[b]);
            p.x += (a & 4u ? 1.0f : 0.0f) + ((b & 4u) && !(a & 4u) ? s : 0.0f);
            p.y += (a & 1u ? 1.0f : 0.0f) + ((b & 1u) && !(a & 1u) ? s : 0.0f);
            p.z += (a & 2u ? 1.0f : 0.0f) + ((b & 2u) && !(a & 2u) ? s : 0.0f);
            hits += 1.0f;
          }
          p = ek_vec3_scale(p, 1.0f / hits);
          ek_vec3_t g = { (c[4] - c[0] + c[5] - c[1] + c[6] - c[2] + c[7] - c[3]) / cell.x,
                          (c[1] - c[0] + c[3] - c[2] + c[5] - c[4] + c[7] - c[6]) / cell.y,
                          (c[2] - c[0] + c[3] - c[1] + c[6] - c[4] + c[7] - c[5]) / cell.z };
          f32 len = ek_vec3_length_sq(g);
          v[vertices].norm = len > 1e-12f ? ek_vec3_scale(g, 1.0f / ek_sqrtf(len)) : (ek_vec3_t){ 0, 0, 1 };
          v[vertices].pos = (ek_vec3_t){ lo.x + ((f32)x + p.x - (f32)EK_MORPH_MARGIN) * cell.x,
                                         lo.y + ((f32)y + p.y - (f32)EK_MORPH_MARGIN) * cell.y,
                                         lo.z + ((f32)z + p.z - (f32)EK_MORPH_MARGIN) * cell.z };
        }
        index[i] = EK_MIN(vertices, cap);
        vertices++;
        // A quad for each of the edges from node i the surface crosses: the four cells around it.
        for (u32 a = 0; a < 3u; a++) {
          const u32 step[3] = { 1u, row, slab };
          bool in = (was & 1u) != 0, out_end = a == 0 ? (right & 1u) != 0 : a == 1u ? (was & 2u) != 0 : (was & 4u) != 0;
          if (in == out_end) continue;
          const u32 at[3] = { x, y, z };
          u32 b = (a + 1u) % 3u, d = (a + 2u) % 3u;
          if (!at[b] || !at[d]) continue; // (the margin is empty: never)
          count += 6u;
          if (!out_pos || count > room) continue;
          u32 q[4] = { index[i], index[i - step[b]], index[i - step[b] - step[d]], index[i - step[d]] };
          if (!in) { // outward is the other way
            u32 swap = q[1];
            q[1] = q[3];
            q[3] = swap;
          }
          if (q[0] >= cap || q[1] >= cap || q[2] >= cap || q[3] >= cap) continue;
          // Split along the shorter diagonal.
          bool other = ek_vec3_length_sq(ek_vec3_sub(v[q[0]].pos, v[q[2]].pos)) > ek_vec3_length_sq(ek_vec3_sub(v[q[1]].pos, v[q[3]].pos));
          const u32 tri[6] = { q[0], q[1], other ? q[3] : q[2], other ? q[1] : q[0], q[2], q[3] };
          // The blend's own slope is the normal: the corners of what's between are as round as a cell.
          for (u32 c = 0; c < 6u; c++) {
            out_pos[count - 6u + c] = v[tri[c]].pos;
            out_norm[count - 6u + c] = v[tri[c]].norm;
          }
        }
      }
    }
  }
  ek_temp_end(temp);
  return EK_MIN(count, room);
}

// A mesh as it is, three vertices a triangle.
static void ek_morph_keep(ek_arena_t *arena, const ek_mesh_data_t *d, ek_vec3_t **pos, ek_vec3_t **norm, u32 *count) {
  u32 n = ek_morph_tri_count(d) * 3u;
  *count = n;
  *pos = EK_PUSH_ARRAY(arena, ek_vec3_t, n);
  *norm = EK_PUSH_ARRAY(arena, ek_vec3_t, n);
  ek_temp_t temp = ek_scratch_begin(arena);
  const ek_vec3_t *normals = d->normals;
  if (!normals) {
    ek_vec3_t *made = EK_PUSH_ARRAY(temp.arena, ek_vec3_t, d->vertex_count);
    ek_mesh_smooth_normals(d, made);
    normals = made;
  }
  for (u32 i = 0; i < n; i++) {
    u32 k = ek_morph_corner(d, i);
    (*pos)[i] = d->positions[k];
    (*norm)[i] = normals[k];
  }
  ek_temp_end(temp);
}

ek_mesh_morph_t ek_mesh_morph_make(ek_arena_t *arena, const ek_mesh_data_t *from, const ek_mesh_data_t *to) {
  ek_mesh_morph_t m = {0};
  if (!arena || !from || !to || !from->positions || !to->positions || !ek_morph_tri_count(from) || !ek_morph_tri_count(to)) return m;
  m.box_a = ek_mesh_data_bounds(from);
  m.box_b = ek_mesh_data_bounds(to);
  ek_vec3_t size_a = ek_vec3_sub(m.box_a.max, m.box_a.min), size_b = ek_vec3_sub(m.box_b.max, m.box_b.min);
  f32 longest = EK_MAX(EK_MAX(size_a.x, EK_MAX(size_a.y, size_a.z)), EK_MAX(size_b.x, EK_MAX(size_b.y, size_b.z)));
  if (!(longest > 0.0f) || longest > 1e9f) return m;
  // A flat side gets a little thickness (around it): its cells need some.
  f32 least = longest * 0.01f;
  ek_aabb_t *boxes[2] = { &m.box_a, &m.box_b };
  for (u32 b = 0; b < 2u; b++) {
    ek_vec3_t mid = ek_aabb_center(*boxes[b]), half = ek_vec3_scale(ek_vec3_sub(boxes[b]->max, boxes[b]->min), 0.5f);
    half = ek_vec3_max(half, (ek_vec3_t){ least * 0.5f, least * 0.5f, least * 0.5f });
    *boxes[b] = (ek_aabb_t){ ek_vec3_sub(mid, half), ek_vec3_add(mid, half) };
  }
  size_a = ek_vec3_sub(m.box_a.max, m.box_a.min);
  size_b = ek_vec3_sub(m.box_b.max, m.box_b.min);
  ek_vec3_t size = ek_vec3_lerp(size_a, size_b, 0.5f);
  f32 side = EK_MAX(size.x, EK_MAX(size.y, size.z));
  const f32 each[3] = { size.x, size.y, size.z };
  for (u32 a = 0; a < 3u; a++) {
    m.cells[a] = EK_CLAMP((u32)(each[a] / side * (f32)EK_MORPH_CELLS + 0.5f), EK_MORPH_MIN_CELLS, EK_MORPH_CELLS);
    m.nodes[a] = m.cells[a] + 1u + 2u * EK_MORPH_MARGIN;
  }
  const ek_morph_source_t sa = { from, m.box_a.min, { (f32)m.cells[0] / size_a.x, (f32)m.cells[1] / size_a.y, (f32)m.cells[2] / size_a.z } };
  const ek_morph_source_t sb = { to, m.box_b.min, { (f32)m.cells[0] / size_b.x, (f32)m.cells[1] / size_b.y, (f32)m.cells[2] / size_b.z } };
  m.field_a = ek_morph_field(arena, &m, &sa);
  m.field_b = ek_morph_field(arena, &m, &sb);
  ek_morph_keep(arena, from, &m.pos_a, &m.norm_a, &m.count_a);
  ek_morph_keep(arena, to, &m.pos_b, &m.norm_b, &m.count_b);
  // Room for the most any moment has: looked at often enough, with a margin (what still doesn't fit isn't drawn).
  u32 most = 0;
  for (u32 i = 0; i <= 32u; i++) most = EK_MAX(most, ek_morph_surface(&m, (f32)i / 32.0f, NULL, NULL, UINT32_MAX));
  most += most / 8u;
  m.vertex_count = EK_MAX(most - most % 3u, EK_MAX(m.count_a, m.count_b));
  m.tri_count = m.vertex_count / 3u;
  return m;
}

ek_mesh_data_t ek_mesh_morph_eval(const ek_mesh_morph_t *m, f32 t, ek_vec3_t *out_pos, ek_vec3_t *out_norm) {
  if (!m || !m->tri_count || !out_pos || !out_norm) return (ek_mesh_data_t){0};
  t = ek_clampf(t, 0.0f, 1.0f);
  u32 n = 0;
  if (t == 0.0f || t == 1.0f) {
    n = t == 0.0f ? m->count_a : m->count_b;
    EK_MEM_COPY(out_pos, t == 0.0f ? m->pos_a : m->pos_b, (u64)n * sizeof(ek_vec3_t));
    EK_MEM_COPY(out_norm, t == 0.0f ? m->norm_a : m->norm_b, (u64)n * sizeof(ek_vec3_t));
  } else {
    n = ek_morph_surface(m, t, out_pos, out_norm, m->vertex_count);
  }
  // The rest: triangles without area, on the mesh so its bounds stay true.
  ek_vec3_t rest = n ? out_pos[0] : ek_vec3_lerp(ek_aabb_center(m->box_a), ek_aabb_center(m->box_b), t);
  for (u32 i = n; i < m->vertex_count; i++) {
    out_pos[i] = rest;
    out_norm[i] = (ek_vec3_t){ 0, 0, 1 };
  }
  return (ek_mesh_data_t){ .positions = out_pos, .normals = out_norm, .vertex_count = m->vertex_count };
}
