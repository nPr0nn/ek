// Mesh geometry on the CPU: see ek_mesh.h.

u32 ek_mesh_oct_encode(ek_vec3_t n) {
  f32 l1 = ek_absf(n.x) + ek_absf(n.y) + ek_absf(n.z);
  if (l1 == 0.0f) return ek_mesh_oct_encode((ek_vec3_t){ 0.0f, 1.0f, 0.0f });
  f32 x = n.x / l1, y = n.y / l1;
  if (n.z < 0.0f) { // fold the lower half over the diagonals
    f32 fx = (1.0f - ek_absf(y)) * (x >= 0.0f ? 1.0f : -1.0f);
    f32 fy = (1.0f - ek_absf(x)) * (y >= 0.0f ? 1.0f : -1.0f);
    x = fx;
    y = fy;
  }
  s32 qx = (s32)(ek_clampf(x, -1.0f, 1.0f) * 32767.0f + (x >= 0.0f ? 0.5f : -0.5f));
  s32 qy = (s32)(ek_clampf(y, -1.0f, 1.0f) * 32767.0f + (y >= 0.0f ? 0.5f : -0.5f));
  return ((u32)qx & 0xFFFFu) | ((u32)qy & 0xFFFFu) << 16;
}

ek_vec3_t ek_mesh_oct_decode(u32 packed) {
  f32 x = (f32)(s16)(u16)(packed & 0xFFFFu) / 32767.0f, y = (f32)(s16)(u16)(packed >> 16) / 32767.0f;
  ek_vec3_t n = { x, y, 1.0f - ek_absf(x) - ek_absf(y) };
  if (n.z < 0.0f) {
    f32 fx = (1.0f - ek_absf(y)) * (x >= 0.0f ? 1.0f : -1.0f);
    f32 fy = (1.0f - ek_absf(x)) * (y >= 0.0f ? 1.0f : -1.0f);
    n.x = fx;
    n.y = fy;
  }
  return ek_vec3_normalize(n);
}

u32 ek_mesh_tangent_encode(ek_vec4_t t) {
  return (ek_mesh_oct_encode((ek_vec3_t){ t.x, t.y, t.z }) & ~1u) | (t.w < 0.0f ? 1u : 0u);
}

ek_vec4_t ek_mesh_tangent_decode(u32 packed) {
  ek_vec3_t v = ek_mesh_oct_decode(packed & ~1u);
  return (ek_vec4_t){ v.x, v.y, v.z, (packed & 1u) ? -1.0f : 1.0f };
}

bool ek_mesh_data_check(const ek_mesh_data_t *data) {
  if (!data->positions || data->vertex_count == 0) {
    EK_LOG(EK_LOG_ERROR, "mesh", "a mesh needs positions");
    return false;
  }
  u32 corners = data->indices ? data->index_count : data->vertex_count;
  if (corners == 0 || corners % 3u) {
    EK_LOG(EK_LOG_ERROR, "mesh", "{} {}: not whole triangles", sp_fmt_uint(corners),
           sp_fmt_cstr(data->indices ? "indices" : "vertices"));
    return false;
  }
  for (u32 i = 0; data->indices && i < data->index_count; i++) {
    if (data->indices[i] >= data->vertex_count) {
      EK_LOG(EK_LOG_ERROR, "mesh", "index {} is {}, past the {} vertices", sp_fmt_uint(i), sp_fmt_uint(data->indices[i]),
             sp_fmt_uint(data->vertex_count));
      return false;
    }
  }
  return true;
}

void ek_mesh_smooth_normals(const ek_mesh_data_t *data, ek_vec3_t *out) {
  EK_MEM_ZERO(out, (u64)data->vertex_count * sizeof(ek_vec3_t));
  u32 corners = data->indices ? data->index_count : data->vertex_count;
  for (u32 t = 0; t + 2 < corners; t += 3) {
    u32 i0 = data->indices ? data->indices[t] : t, i1 = data->indices ? data->indices[t + 1] : t + 1,
        i2 = data->indices ? data->indices[t + 2] : t + 2;
    const ek_vec3_t *p = data->positions;
    ek_vec3_t face = ek_vec3_cross(ek_vec3_sub(p[i1], p[i0]), ek_vec3_sub(p[i2], p[i0])); // length: twice the area
    out[i0] = ek_vec3_add(out[i0], face);
    out[i1] = ek_vec3_add(out[i1], face);
    out[i2] = ek_vec3_add(out[i2], face);
  }
  for (u32 i = 0; i < data->vertex_count; i++) {
    out[i] = ek_vec3_length_sq(out[i]) > 0.0f ? ek_vec3_normalize(out[i]) : (ek_vec3_t){ 0.0f, 1.0f, 0.0f };
  }
}

void ek_mesh_tangents(const ek_mesh_data_t *data, const ek_vec3_t *normals, ek_vec4_t *out) {
  u32 n = data->vertex_count;
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_vec3_t *tu = EK_PUSH_ARRAY(t.arena, ek_vec3_t, n), *tv = EK_PUSH_ARRAY(t.arena, ek_vec3_t, n);
  u32 corners = data->indices ? data->index_count : n;
  for (u32 k = 0; data->uvs && k + 2 < corners; k += 3) {
    u32 i0 = data->indices ? data->indices[k] : k, i1 = data->indices ? data->indices[k + 1] : k + 1,
        i2 = data->indices ? data->indices[k + 2] : k + 2;
    const ek_vec3_t *p = data->positions;
    const ek_vec2_t *uv = data->uvs;
    ek_vec3_t e1 = ek_vec3_sub(p[i1], p[i0]), e2 = ek_vec3_sub(p[i2], p[i0]);
    f32 du1 = uv[i1].x - uv[i0].x, dv1 = uv[i1].y - uv[i0].y, du2 = uv[i2].x - uv[i0].x, dv2 = uv[i2].y - uv[i0].y;
    f32 det = du1 * dv2 - du2 * dv1;
    if (ek_absf(det) < 1e-20f) continue;
    // Weighted by the triangle's uv area's sign only: big triangles count by their size.
    f32 k_ = det > 0.0f ? 1.0f : -1.0f;
    ek_vec3_t su = ek_vec3_scale(ek_vec3_sub(ek_vec3_scale(e1, dv2), ek_vec3_scale(e2, dv1)), k_);
    ek_vec3_t sv = ek_vec3_scale(ek_vec3_sub(ek_vec3_scale(e2, du1), ek_vec3_scale(e1, du2)), k_);
    const u32 ids[3] = { i0, i1, i2 };
    for (u32 j = 0; j < 3; j++) {
      tu[ids[j]] = ek_vec3_add(tu[ids[j]], su);
      tv[ids[j]] = ek_vec3_add(tv[ids[j]], sv);
    }
  }
  for (u32 i = 0; i < n; i++) {
    ek_vec3_t nn = normals[i];
    ek_vec3_t tt = ek_vec3_sub(tu[i], ek_vec3_scale(nn, ek_vec3_dot(nn, tu[i])));
    if (ek_vec3_length_sq(tt) < 1e-20f) tt = ek_vec3_perpendicular(nn);
    tt = ek_vec3_normalize(tt);
    // The bitangent points up the texture: against +v (v grows down it).
    f32 w = ek_vec3_dot(ek_vec3_cross(nn, tt), tv[i]) > 0.0f ? -1.0f : 1.0f;
    out[i] = (ek_vec4_t){ tt.x, tt.y, tt.z, w };
  }
  ek_temp_end(t);
}

void ek_mesh_pack(const ek_mesh_data_t *data, ek_mesh_vertex_t *out) {
  ek_temp_t t = ek_scratch_begin(NULL);
  const ek_vec3_t *normals = data->normals;
  if (!normals) {
    ek_vec3_t *made = EK_PUSH_ARRAY(t.arena, ek_vec3_t, data->vertex_count);
    ek_mesh_smooth_normals(data, made);
    normals = made;
  }
  const ek_vec4_t *tangents = data->tangents;
  if (!tangents) {
    ek_vec4_t *made = EK_PUSH_ARRAY(t.arena, ek_vec4_t, data->vertex_count);
    ek_mesh_tangents(data, normals, made);
    tangents = made;
  }
  for (u32 i = 0; i < data->vertex_count; i++) {
    ek_vec3_t p = data->positions[i];
    ek_vec2_t uv = data->uvs ? data->uvs[i] : (ek_vec2_t){ 0.0f, 0.0f };
    ek_color_t c = data->colors ? data->colors[i] : EK_WHITE;
    u32 color;
    EK_MEM_COPY(&color, &c, sizeof(color));
    out[i] = (ek_mesh_vertex_t){ { p.x, p.y, p.z }, ek_mesh_oct_encode(normals[i]), { uv.x, uv.y }, color,
                                 ek_mesh_tangent_encode(tangents[i]) };
  }
  ek_temp_end(t);
}

ek_aabb_t ek_mesh_data_bounds(const ek_mesh_data_t *data) {
  ek_aabb_t b = { data->positions[0], data->positions[0] };
  for (u32 i = 1; i < data->vertex_count; i++) {
    b.min = ek_vec3_min(b.min, data->positions[i]);
    b.max = ek_vec3_max(b.max, data->positions[i]);
  }
  return b;
}

// ---------------------------------------------------------------------------
// Procedural shapes. Each sizes its arrays exactly, adds vertices with their
// normals, and adds triangles that ek_mesh_tri turns to face the way their
// vertices' normals do, so no generator has to get winding right by hand.

typedef struct {
  ek_vec3_t *p, *n;
  ek_vec2_t *uv;
  u32 *idx;
  u32 vc, ic, vcap, icap;
} ek_mesh_builder_t;

static ek_mesh_builder_t ek_mesh_builder(ek_arena_t *arena, u32 vertices, u32 indices) {
  return (ek_mesh_builder_t){
    .p = EK_PUSH_ARRAY(arena, ek_vec3_t, vertices),
    .n = EK_PUSH_ARRAY(arena, ek_vec3_t, vertices),
    .uv = EK_PUSH_ARRAY(arena, ek_vec2_t, vertices),
    .idx = EK_PUSH_ARRAY(arena, u32, indices),
    .vcap = vertices,
    .icap = indices,
  };
}

static u32 ek_mesh_vert(ek_mesh_builder_t *b, ek_vec3_t p, ek_vec3_t n, f32 u, f32 v) {
  EK_ASSERT(b->vc < b->vcap);
  b->p[b->vc] = p;
  b->n[b->vc] = n;
  b->uv[b->vc] = (ek_vec2_t){ u, v };
  return b->vc++;
}

// A triangle facing the way its vertices' normals point; skipped when it has
// no area (poles).
static void ek_mesh_tri(ek_mesh_builder_t *b, u32 i0, u32 i1, u32 i2) {
  ek_vec3_t face = ek_vec3_cross(ek_vec3_sub(b->p[i1], b->p[i0]), ek_vec3_sub(b->p[i2], b->p[i0]));
  if (ek_vec3_length_sq(face) == 0.0f) return;
  ek_vec3_t n = ek_vec3_add(ek_vec3_add(b->n[i0], b->n[i1]), b->n[i2]);
  if (ek_vec3_dot(face, n) < 0.0f) {
    u32 t = i1;
    i1 = i2;
    i2 = t;
  }
  EK_ASSERT(b->ic + 3 <= b->icap);
  b->idx[b->ic++] = i0;
  b->idx[b->ic++] = i1;
  b->idx[b->ic++] = i2;
}

static void ek_mesh_quad(ek_mesh_builder_t *b, u32 a, u32 c, u32 d, u32 e) {
  ek_mesh_tri(b, a, c, d);
  ek_mesh_tri(b, a, d, e);
}

static ek_mesh_data_t ek_mesh_done(const ek_mesh_builder_t *b) {
  return (ek_mesh_data_t){ .positions = b->p, .normals = b->n, .uvs = b->uv, .vertex_count = b->vc,
                           .indices = b->idx, .index_count = b->ic };
}

static u32 ek_mesh_detail(u32 asked, u32 min, u32 fallback) {
  return asked == 0 ? fallback : EK_MAX(asked, min);
}

// A grid of (rows + 1) x (cols + 1) vertices from a surface function, joined
// in quads; uv u along columns, v along rows.
typedef ek_vec3_t (*ek_mesh_surface_fn_t)(const void *ctx, f32 u, f32 v, ek_vec3_t *normal);

static void ek_mesh_grid(ek_mesh_builder_t *b, u32 rows, u32 cols, ek_mesh_surface_fn_t fn, const void *ctx) {
  u32 first = b->vc;
  for (u32 i = 0; i <= rows; i++) {
    for (u32 j = 0; j <= cols; j++) {
      f32 u = (f32)j / (f32)cols, v = (f32)i / (f32)rows;
      ek_vec3_t n;
      ek_vec3_t p = fn(ctx, u, v, &n);
      ek_mesh_vert(b, p, n, u, v);
    }
  }
  for (u32 i = 0; i < rows; i++) {
    for (u32 j = 0; j < cols; j++) {
      u32 a = first + i * (cols + 1) + j;
      ek_mesh_quad(b, a, a + cols + 1, a + cols + 2, a + 1);
    }
  }
}

ek_mesh_data_t ek_mesh_gen_triangle(ek_arena_t *arena, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c) {
  ek_mesh_builder_t m = ek_mesh_builder(arena, 3, 3);
  ek_vec3_t n = ek_vec3_cross(ek_vec3_sub(b, a), ek_vec3_sub(c, a));
  n = ek_vec3_length_sq(n) > 0.0f ? ek_vec3_normalize(n) : (ek_vec3_t){ 0.0f, 1.0f, 0.0f };
  ek_mesh_vert(&m, a, n, 0.0f, 1.0f);
  ek_mesh_vert(&m, b, n, 1.0f, 1.0f);
  ek_mesh_vert(&m, c, n, 0.5f, 0.0f);
  m.idx[0] = 0; // as given: the caller's winding says which side is the front
  m.idx[1] = 1;
  m.idx[2] = 2;
  m.ic = 3;
  return ek_mesh_done(&m);
}

typedef struct {
  f32 width, depth;
} ek_mesh_plane_t;

static ek_vec3_t ek_mesh_plane_at(const void *ctx, f32 u, f32 v, ek_vec3_t *normal) {
  const ek_mesh_plane_t *p = ctx;
  *normal = (ek_vec3_t){ 0.0f, 1.0f, 0.0f };
  return (ek_vec3_t){ (u - 0.5f) * p->width, 0.0f, (v - 0.5f) * p->depth };
}

ek_mesh_data_t ek_mesh_gen_plane(ek_arena_t *arena, f32 width, f32 depth, u32 x_divisions, u32 z_divisions) {
  u32 cols = ek_mesh_detail(x_divisions, 1, 1), rows = ek_mesh_detail(z_divisions, 1, 1);
  ek_mesh_builder_t m = ek_mesh_builder(arena, (rows + 1) * (cols + 1), rows * cols * 6);
  ek_mesh_grid(&m, rows, cols, ek_mesh_plane_at, &(ek_mesh_plane_t){ width, depth });
  return ek_mesh_done(&m);
}

ek_mesh_data_t ek_mesh_gen_cube(ek_arena_t *arena, f32 width, f32 height, f32 depth) {
  ek_mesh_builder_t m = ek_mesh_builder(arena, 24, 36);
  ek_vec3_t h = { width * 0.5f, height * 0.5f, depth * 0.5f };
  // Each face: its normal and the axes u and v run along (v down the face, as image rows).
  const f32 faces[6][3][3] = {
    { { 1, 0, 0 }, { 0, 0, -1 }, { 0, -1, 0 } },  { { -1, 0, 0 }, { 0, 0, 1 }, { 0, -1, 0 } },
    { { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },    { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } },
    { { 0, 0, 1 }, { 1, 0, 0 }, { 0, -1, 0 } },   { { 0, 0, -1 }, { -1, 0, 0 }, { 0, -1, 0 } },
  };
  for (u32 f = 0; f < 6; f++) {
    ek_vec3_t n = { faces[f][0][0], faces[f][0][1], faces[f][0][2] };
    ek_vec3_t u = { faces[f][1][0], faces[f][1][1], faces[f][1][2] };
    ek_vec3_t v = { faces[f][2][0], faces[f][2][1], faces[f][2][2] };
    u32 first = m.vc;
    for (u32 k = 0; k < 4; k++) {
      f32 su = (k == 1 || k == 2) ? 1.0f : -1.0f, sv = k >= 2 ? 1.0f : -1.0f;
      ek_vec3_t p = ek_vec3_add(ek_vec3_mul(n, h), ek_vec3_add(ek_vec3_mul(ek_vec3_scale(u, su), h), ek_vec3_mul(ek_vec3_scale(v, sv), h)));
      ek_mesh_vert(&m, p, n, su * 0.5f + 0.5f, sv * 0.5f + 0.5f);
    }
    ek_mesh_quad(&m, first, first + 1, first + 2, first + 3);
  }
  return ek_mesh_done(&m);
}

typedef struct {
  f32 radius;
} ek_mesh_sphere_t;

static ek_vec3_t ek_mesh_sphere_at(const void *ctx, f32 u, f32 v, ek_vec3_t *normal) {
  const ek_mesh_sphere_t *s = ctx;
  f32 phi = v * EK_PI, theta = u == 1.0f ? 0.0f : u * 2.0f * EK_PI;
  // Exact poles and seam, so the shape closes.
  f32 sp = v == 1.0f ? 0.0f : ek_sinf(phi), cp = ek_cosf(phi);
  *normal = (ek_vec3_t){ sp * ek_sinf(theta), cp, sp * ek_cosf(theta) };
  return ek_vec3_scale(*normal, s->radius);
}

ek_mesh_data_t ek_mesh_gen_sphere(ek_arena_t *arena, f32 radius, u32 rings, u32 slices) {
  rings = ek_mesh_detail(rings, 2, 16);
  slices = ek_mesh_detail(slices, 3, 32);
  ek_mesh_builder_t m = ek_mesh_builder(arena, (rings + 1) * (slices + 1), rings * slices * 6);
  ek_mesh_grid(&m, rings, slices, ek_mesh_sphere_at, &(ek_mesh_sphere_t){ radius });
  return ek_mesh_done(&m);
}

// A disk of sides around a centre at height y, facing up (+1) or down (-1).
static void ek_mesh_cap(ek_mesh_builder_t *m, f32 radius, f32 y, f32 facing, u32 sides) {
  ek_vec3_t n = { 0.0f, facing, 0.0f };
  u32 centre = ek_mesh_vert(m, (ek_vec3_t){ 0.0f, y, 0.0f }, n, 0.5f, 0.5f);
  for (u32 j = 0; j <= sides; j++) {
    f32 a = 2.0f * EK_PI * (f32)(j % sides) / (f32)sides, s = ek_sinf(a), c = ek_cosf(a);
    ek_mesh_vert(m, (ek_vec3_t){ radius * s, y, radius * c }, n, 0.5f + 0.5f * s, 0.5f - 0.5f * c * facing);
  }
  for (u32 j = 0; j < sides; j++) ek_mesh_tri(m, centre, centre + 1 + j, centre + 2 + j);
}

ek_mesh_data_t ek_mesh_gen_disk(ek_arena_t *arena, f32 radius, u32 sides) {
  sides = ek_mesh_detail(sides, 3, 32);
  ek_mesh_builder_t m = ek_mesh_builder(arena, sides + 2, sides * 3);
  ek_mesh_cap(&m, radius, 0.0f, 1.0f, sides);
  return ek_mesh_done(&m);
}

typedef struct {
  f32 radius, height;
} ek_mesh_tube_t;

static ek_vec3_t ek_mesh_tube_at(const void *ctx, f32 u, f32 v, ek_vec3_t *normal) {
  const ek_mesh_tube_t *t = ctx;
  f32 a = u == 1.0f ? 0.0f : u * 2.0f * EK_PI;
  *normal = (ek_vec3_t){ ek_sinf(a), 0.0f, ek_cosf(a) };
  return (ek_vec3_t){ normal->x * t->radius, (0.5f - v) * t->height, normal->z * t->radius };
}

ek_mesh_data_t ek_mesh_gen_cylinder(ek_arena_t *arena, f32 radius, f32 height, u32 slices) {
  slices = ek_mesh_detail(slices, 3, 32);
  ek_mesh_builder_t m = ek_mesh_builder(arena, 2 * (slices + 1) + 2 * (slices + 2), slices * 12);
  ek_mesh_grid(&m, 1, slices, ek_mesh_tube_at, &(ek_mesh_tube_t){ radius, height });
  ek_mesh_cap(&m, radius, 0.5f * height, 1.0f, slices);
  ek_mesh_cap(&m, radius, -0.5f * height, -1.0f, slices);
  return ek_mesh_done(&m);
}

ek_mesh_data_t ek_mesh_gen_cone(ek_arena_t *arena, f32 radius, f32 height, u32 slices) {
  slices = ek_mesh_detail(slices, 3, 32);
  ek_mesh_builder_t m = ek_mesh_builder(arena, 2 * (slices + 1) + slices + 2, slices * 6);
  // The slanted side's normal leans up by the slope: (h * out + r * up) / length.
  f32 len = ek_sqrtf(height * height + radius * radius);
  f32 nh = len > 0.0f ? height / len : 0.0f, ny = len > 0.0f ? radius / len : 1.0f;
  u32 first = m.vc;
  for (u32 j = 0; j <= slices; j++) {
    f32 a = 2.0f * EK_PI * (f32)(j % slices) / (f32)slices;
    ek_vec3_t n = { ek_sinf(a) * nh, ny, ek_cosf(a) * nh };
    ek_mesh_vert(&m, (ek_vec3_t){ ek_sinf(a) * radius, -0.5f * height, ek_cosf(a) * radius }, n, (f32)j / (f32)slices, 1.0f);
  }
  for (u32 j = 0; j < slices; j++) { // one apex per slice, its normal halfway round
    f32 a = 2.0f * EK_PI * ((f32)j + 0.5f) / (f32)slices;
    ek_vec3_t n = { ek_sinf(a) * nh, ny, ek_cosf(a) * nh };
    u32 apex = ek_mesh_vert(&m, (ek_vec3_t){ 0.0f, 0.5f * height, 0.0f }, n, ((f32)j + 0.5f) / (f32)slices, 0.0f);
    ek_mesh_tri(&m, first + j, first + j + 1, apex);
  }
  ek_mesh_cap(&m, radius, -0.5f * height, -1.0f, slices);
  return ek_mesh_done(&m);
}

typedef struct {
  f32 radius, tube;
} ek_mesh_torus_t;

static ek_vec3_t ek_mesh_torus_at(const void *ctx, f32 u, f32 v, ek_vec3_t *normal) {
  const ek_mesh_torus_t *t = ctx;
  f32 a = u == 1.0f ? 0.0f : u * 2.0f * EK_PI, b = v == 1.0f ? 0.0f : v * 2.0f * EK_PI;
  ek_vec3_t out = { ek_sinf(a), 0.0f, ek_cosf(a) };
  *normal = (ek_vec3_t){ out.x * ek_cosf(b), ek_sinf(b), out.z * ek_cosf(b) };
  return ek_vec3_add(ek_vec3_scale(out, t->radius), ek_vec3_scale(*normal, t->tube));
}

ek_mesh_data_t ek_mesh_gen_torus(ek_arena_t *arena, f32 radius, f32 tube_radius, u32 rings, u32 sides) {
  rings = ek_mesh_detail(rings, 3, 32);
  sides = ek_mesh_detail(sides, 3, 16);
  ek_mesh_builder_t m = ek_mesh_builder(arena, (sides + 1) * (rings + 1), sides * rings * 6);
  ek_mesh_grid(&m, sides, rings, ek_mesh_torus_at, &(ek_mesh_torus_t){ radius, tube_radius });
  return ek_mesh_done(&m);
}

typedef struct {
  f32 radius, height;
  u32 rings; // per hemisphere
} ek_mesh_capsule_t;

// v runs over 2 * rings + 1 rows: the top hemisphere's, then the bottom's
// (the band between the two equators is the cylinder).
static ek_vec3_t ek_mesh_capsule_at(const void *ctx, f32 u, f32 v, ek_vec3_t *normal) {
  const ek_mesh_capsule_t *c = ctx;
  u32 rows = 2 * c->rings + 1, row = (u32)(v * (f32)rows + 0.5f);
  bool top = row <= c->rings;
  f32 phi = top ? 0.5f * EK_PI * (f32)row / (f32)c->rings : 0.5f * EK_PI * (1.0f + (f32)(row - c->rings - 1) / (f32)c->rings);
  f32 a = u == 1.0f ? 0.0f : u * 2.0f * EK_PI;
  f32 sp = row == rows ? 0.0f : ek_sinf(phi);
  *normal = (ek_vec3_t){ sp * ek_sinf(a), ek_cosf(phi), sp * ek_cosf(a) };
  ek_vec3_t p = ek_vec3_scale(*normal, c->radius);
  p.y += top ? 0.5f * c->height : -0.5f * c->height;
  return p;
}

ek_mesh_data_t ek_mesh_gen_capsule(ek_arena_t *arena, f32 radius, f32 height, u32 rings, u32 slices) {
  rings = ek_mesh_detail(rings, 2, 8);
  slices = ek_mesh_detail(slices, 3, 32);
  u32 rows = 2 * rings + 1;
  ek_mesh_builder_t m = ek_mesh_builder(arena, (rows + 1) * (slices + 1), rows * slices * 6);
  ek_mesh_grid(&m, rows, slices, ek_mesh_capsule_at, &(ek_mesh_capsule_t){ radius, height, rings });
  return ek_mesh_done(&m);
}

// ---------------------------------------------------------------------------
// 2D <-> 3D conversion & continuous 3D mesh morphing

static f32 ek_mesh_poly_area(const ek_vec2_t *p, u32 n) {
  f32 a = 0.0f;
  for (u32 i = 0; i < n; i++) {
    u32 j = (i + 1u) % n;
    a += p[i].x * p[j].y - p[j].x * p[i].y;
  }
  return a * 0.5f;
}

static bool ek_mesh_pt_in_tri(ek_vec2_t p, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c) {
  f32 c1 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
  f32 c2 = (c.x - b.x) * (p.y - b.y) - (c.y - b.y) * (p.x - b.x);
  f32 c3 = (a.x - c.x) * (p.y - c.y) - (a.y - c.y) * (p.x - c.x);
  return c1 >= -1e-6f && c2 >= -1e-6f && c3 >= -1e-6f;
}

static bool ek_mesh_pt_in_poly(ek_vec2_t p, const ek_vec2_t *poly, u32 n) {
  bool inside = false;
  for (u32 i = 0, j = n - 1u; i < n; j = i++) {
    if (((poly[i].y > p.y) != (poly[j].y > p.y)) &&
        (p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y + 1e-12f) + poly[i].x)) {
      inside = !inside;
    }
  }
  return inside;
}

static u32 ek_mesh_ear_clip(const ek_vec2_t *pts, u32 n, u32 *out_tri, u32 cap_tris, ek_arena_t *scratch) {
  if (n < 3u) return 0u;
  ek_temp_t t = ek_scratch_begin(scratch);
  u32 *idx = EK_PUSH_ARRAY(t.arena, u32, n);
  for (u32 i = 0; i < n; i++) idx[i] = i;
  u32 rem = n, tris = 0, guard = n * n + 8u;
  while (rem > 3u && guard-- && tris < cap_tris) {
    bool clipped = false;
    for (u32 i = 0; i < rem; i++) {
      u32 ip = (i + rem - 1u) % rem, in = (i + 1u) % rem;
      ek_vec2_t a = pts[idx[ip]], b = pts[idx[i]], c = pts[idx[in]];
      f32 cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
      if (cross <= 1e-7f) continue;
      bool ear = true;
      for (u32 j = 0; j < rem; j++) {
        if (j == ip || j == i || j == in) continue;
        ek_vec2_t q = pts[idx[j]];
        if ((q.x == a.x && q.y == a.y) || (q.x == b.x && q.y == b.y) || (q.x == c.x && q.y == c.y)) continue;
        if (ek_mesh_pt_in_tri(q, a, b, c)) { ear = false; break; }
      }
      if (ear) {
        out_tri[tris * 3u + 0u] = idx[ip];
        out_tri[tris * 3u + 1u] = idx[i];
        out_tri[tris * 3u + 2u] = idx[in];
        tris++;
        for (u32 k = i; k + 1u < rem; k++) idx[k] = idx[k + 1u];
        rem--;
        clipped = true;
        break;
      }
    }
    if (!clipped) {
      out_tri[tris * 3u + 0u] = idx[0];
      out_tri[tris * 3u + 1u] = idx[1];
      out_tri[tris * 3u + 2u] = idx[2];
      tris++;
      for (u32 k = 1; k + 1u < rem; k++) idx[k] = idx[k + 1u];
      rem--;
    }
  }
  if (rem == 3u && tris < cap_tris) {
    out_tri[tris * 3u + 0u] = idx[0];
    out_tri[tris * 3u + 1u] = idx[1];
    out_tri[tris * 3u + 2u] = idx[2];
    tris++;
  }
  ek_temp_end(t);
  return tris;
}

ek_mesh_data_t ek_mesh_from_polygons(ek_arena_t *arena, const ek_vec2_t *points, const u32 *contour_ends,
                                     u32 contour_count, f32 world_scale, f32 depth, bool flip_y) {
  if (!arena || !points || !contour_ends || !contour_count) return (ek_mesh_data_t){0};
  if (world_scale <= 0.0f) world_scale = 1.0f;
  u32 total_pts = contour_ends[contour_count - 1u];
  if (total_pts < 3u) return (ek_mesh_data_t){0};

  ek_vec2_t bmin = { 1e30f, 1e30f }, bmax = { -1e30f, -1e30f };
  for (u32 i = 0; i < total_pts; i++) {
    bmin.x = EK_MIN(bmin.x, points[i].x); bmin.y = EK_MIN(bmin.y, points[i].y);
    bmax.x = EK_MAX(bmax.x, points[i].x); bmax.y = EK_MAX(bmax.y, points[i].y);
  }
  ek_vec2_t mid = { (bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f };
  f32 bw = EK_MAX(bmax.x - bmin.x, 1e-4f), bh = EK_MAX(bmax.y - bmin.y, 1e-4f);

  ek_temp_t temp = ek_scratch_begin(arena);
  typedef struct { ek_vec2_t *pts; u32 n; f32 area; bool hole; s32 parent; } poly_t;
  poly_t *polys = EK_PUSH_ARRAY(temp.arena, poly_t, contour_count);
  u32 pcount = 0;
  for (u32 c = 0, at = 0; c < contour_count; c++) {
    u32 end = contour_ends[c];
    u32 raw_n = end > at ? end - at : 0u;
    if (raw_n >= 3u) {
      ek_vec2_t *cp = EK_PUSH_ARRAY(temp.arena, ek_vec2_t, raw_n);
      u32 n = 0;
      for (u32 i = 0; i < raw_n; i++) {
        ek_vec2_t p = { (points[at + i].x - mid.x) * world_scale,
                        (flip_y ? (mid.y - points[at + i].y) : (points[at + i].y - mid.y)) * world_scale };
        ek_vec2_t d = n ? ek_vec2_sub(p, cp[n - 1u]) : (ek_vec2_t){ 1.0f, 1.0f };
        if (n == 0 || d.x * d.x + d.y * d.y > 1e-10f) cp[n++] = p;
      }
      if (n >= 3u) {
        ek_vec2_t d = ek_vec2_sub(cp[0], cp[n - 1u]);
        if (d.x * d.x + d.y * d.y <= 1e-10f) n--;
      }
      if (n >= 3u) {
        f32 area = ek_mesh_poly_area(cp, n);
        if (ek_absf(area) > 1e-9f) {
          polys[pcount++] = (poly_t){ .pts = cp, .n = n, .area = area, .parent = -1 };
        }
      }
    }
    at = end;
  }
  if (!pcount) { ek_temp_end(temp); return (ek_mesh_data_t){0}; }

  for (u32 i = 0; i < pcount; i++) {
    u32 nest = 0;
    s32 best_parent = -1;
    f32 best_area = 1e30f;
    for (u32 j = 0; j < pcount; j++) {
      if (i == j || ek_absf(polys[j].area) <= ek_absf(polys[i].area)) continue;
      if (ek_mesh_pt_in_poly(polys[i].pts[0], polys[j].pts, polys[j].n)) {
        nest++;
        if (ek_absf(polys[j].area) < best_area) {
          best_area = ek_absf(polys[j].area);
          best_parent = (s32)j;
        }
      }
    }
    polys[i].hole = (nest & 1u) != 0u;
    polys[i].parent = polys[i].hole ? best_parent : -1;
    if ((!polys[i].hole && polys[i].area < 0.0f) || (polys[i].hole && polys[i].area > 0.0f)) {
      for (u32 k = 0; k < polys[i].n / 2u; k++) {
        ek_vec2_t sw = polys[i].pts[k];
        polys[i].pts[k] = polys[i].pts[polys[i].n - 1u - k];
        polys[i].pts[polys[i].n - 1u - k] = sw;
      }
      polys[i].area = -polys[i].area;
    }
  }

  u32 max_cap_tris = 0, total_edge_verts = 0;
  for (u32 i = 0; i < pcount; i++) {
    max_cap_tris += polys[i].n + 4u;
    total_edge_verts += polys[i].n;
  }
  ek_vec2_t *tri_verts = EK_PUSH_ARRAY(temp.arena, ek_vec2_t, max_cap_tris * 3u);
  u32 tri_count = 0;

  for (u32 i = 0; i < pcount; i++) {
    if (polys[i].hole) continue;
    u32 cap_m = polys[i].n;
    for (u32 h = 0; h < pcount; h++) if (polys[h].hole && polys[h].parent == (s32)i) cap_m += polys[h].n + 2u;
    ek_vec2_t *merged = EK_PUSH_ARRAY(temp.arena, ek_vec2_t, cap_m);
    EK_MEM_COPY(merged, polys[i].pts, (u64)polys[i].n * sizeof(ek_vec2_t));
    u32 mn = polys[i].n;

    u32 hlist[128], hcnt = 0, hmax_v[128];
    f32 hmax_x[128];
    for (u32 h = 0; h < pcount && hcnt < 128u; h++) {
      if (!polys[h].hole || polys[h].parent != (s32)i) continue;
      u32 best_v = 0;
      for (u32 k = 1; k < polys[h].n; k++) if (polys[h].pts[k].x > polys[h].pts[best_v].x) best_v = k;
      hlist[hcnt] = h;
      hmax_x[hcnt] = polys[h].pts[best_v].x;
      hmax_v[hcnt] = best_v;
      hcnt++;
    }
    for (u32 a = 0; a < hcnt; a++) {
      for (u32 b = a + 1u; b < hcnt; b++) {
        if (hmax_x[b] > hmax_x[a]) {
          u32 tu = hlist[a]; hlist[a] = hlist[b]; hlist[b] = tu;
          f32 tf = hmax_x[a]; hmax_x[a] = hmax_x[b]; hmax_x[b] = tf;
          tu = hmax_v[a]; hmax_v[a] = hmax_v[b]; hmax_v[b] = tu;
        }
      }
    }
    for (u32 hi = 0; hi < hcnt; hi++) {
      const poly_t *hp = &polys[hlist[hi]];
      u32 hv = hmax_v[hi];
      ek_vec2_t M = hp->pts[hv];
      u32 best_o = 0;
      f32 best_d = 1e30f;
      for (u32 k = 0; k < mn; k++) {
        f32 dx = merged[k].x - M.x, dy = merged[k].y - M.y;
        f32 d = dx * dx + dy * dy + (dx < 0.0f ? 1e6f : 0.0f);
        if (d < best_d) { best_d = d; best_o = k; }
      }
      u32 ins = hp->n + 2u;
      if (mn + ins <= cap_m) {
        for (u32 k = mn; k-- > best_o + 1u;) merged[k + ins] = merged[k];
        u32 w = best_o + 1u;
        for (u32 k = 0; k < hp->n; k++) merged[w++] = hp->pts[(hv + k) % hp->n];
        merged[w++] = hp->pts[hv];
        merged[w++] = merged[best_o];
        mn += ins;
      }
    }

    u32 *tris = EK_PUSH_ARRAY(temp.arena, u32, mn * 3u);
    u32 nt = ek_mesh_ear_clip(merged, mn, tris, mn, temp.arena);
    for (u32 t = 0; t < nt && tri_count < max_cap_tris; t++) {
      tri_verts[tri_count * 3u + 0u] = merged[tris[t * 3u + 0u]];
      tri_verts[tri_count * 3u + 1u] = merged[tris[t * 3u + 1u]];
      tri_verts[tri_count * 3u + 2u] = merged[tris[t * 3u + 2u]];
      tri_count++;
    }
  }

  if (!tri_count) { ek_temp_end(temp); return (ek_mesh_data_t){0}; }

  bool extrude = depth > 1e-5f;
  f32 hz = extrude ? depth * 0.5f : 0.0f;
  u32 side_tris = extrude ? total_edge_verts * 2u : 0u;
  u32 out_tris = tri_count * 2u + side_tris;
  u32 vc = out_tris * 3u;
  ek_vec3_t *pos = EK_PUSH_ARRAY(arena, ek_vec3_t, vc);
  ek_vec3_t *norm = EK_PUSH_ARRAY(arena, ek_vec3_t, vc);
  ek_vec2_t *uv = EK_PUSH_ARRAY(arena, ek_vec2_t, vc);
  f32 inv_w = 1.0f / (bw * world_scale), inv_h = 1.0f / (bh * world_scale);
  u32 w = 0;

  for (u32 t = 0; t < tri_count; t++) {
    for (u32 k = 0; k < 3u; k++) {
      ek_vec2_t p = tri_verts[t * 3u + k];
      pos[w] = (ek_vec3_t){ p.x, p.y, hz };
      norm[w] = (ek_vec3_t){ 0, 0, 1 };
      uv[w] = (ek_vec2_t){ p.x * inv_w + 0.5f, 0.5f - p.y * inv_h };
      w++;
    }
  }
  for (u32 t = 0; t < tri_count; t++) {
    const u32 ord[3] = { 0, 2, 1 };
    for (u32 k = 0; k < 3u; k++) {
      ek_vec2_t p = tri_verts[t * 3u + ord[k]];
      pos[w] = (ek_vec3_t){ p.x, p.y, -hz };
      norm[w] = (ek_vec3_t){ 0, 0, -1 };
      uv[w] = (ek_vec2_t){ p.x * inv_w + 0.5f, 0.5f - p.y * inv_h };
      w++;
    }
  }
  if (extrude) {
    for (u32 i = 0; i < pcount; i++) {
      for (u32 k = 0; k < polys[i].n; k++) {
        ek_vec2_t a = polys[i].pts[k], b = polys[i].pts[(k + 1u) % polys[i].n];
        ek_vec2_t d = { b.x - a.x, b.y - a.y };
        f32 len = ek_sqrtf(d.x * d.x + d.y * d.y);
        ek_vec3_t sn = len > 1e-6f ? (ek_vec3_t){ d.y / len, -d.x / len, 0.0f } : (ek_vec3_t){ 1, 0, 0 };
        ek_vec3_t a0 = { a.x, a.y, hz }, b0 = { b.x, b.y, hz };
        ek_vec3_t a1 = { a.x, a.y, -hz }, b1 = { b.x, b.y, -hz };
        pos[w] = a0; norm[w] = sn; uv[w] = (ek_vec2_t){ 0, 0 }; w++;
        pos[w] = a1; norm[w] = sn; uv[w] = (ek_vec2_t){ 0, 1 }; w++;
        pos[w] = b1; norm[w] = sn; uv[w] = (ek_vec2_t){ 1, 1 }; w++;
        pos[w] = a0; norm[w] = sn; uv[w] = (ek_vec2_t){ 0, 0 }; w++;
        pos[w] = b1; norm[w] = sn; uv[w] = (ek_vec2_t){ 1, 1 }; w++;
        pos[w] = b0; norm[w] = sn; uv[w] = (ek_vec2_t){ 1, 0 }; w++;
      }
    }
  }

  ek_temp_end(temp);
  return (ek_mesh_data_t){ .positions = pos, .normals = norm, .uvs = uv, .vertex_count = w };
}

ek_mesh_projection_t ek_mesh_project_2d(ek_arena_t *arena, const ek_mesh_data_t *mesh, ek_mat4_t mvp, ek_rect_t viewport) {
  ek_mesh_projection_t out = {0};
  if (!arena || !mesh || !mesh->positions || !mesh->vertex_count) return out;
  ek_temp_t temp = ek_scratch_begin(arena);
  ek_vec2_t *pts = EK_PUSH_ARRAY(temp.arena, ek_vec2_t, mesh->vertex_count);
  u32 n = 0;
  for (u32 i = 0; i < mesh->vertex_count; i++) {
    ek_vec3_t p = mesh->positions[i];
    ek_vec4_t c = ek_mat4_mul_vec4(mvp, (ek_vec4_t){ p.x, p.y, p.z, 1.0f });
    if (c.w <= 1e-4f) continue;
    f32 inv_w = 1.0f / c.w;
    f32 sx = viewport.x + (c.x * inv_w * 0.5f + 0.5f) * viewport.width;
    f32 sy = viewport.y + (0.5f - c.y * inv_w * 0.5f) * viewport.height;
    pts[n++] = (ek_vec2_t){ sx, sy };
  }
  if (n < 3u) { ek_temp_end(temp); return out; }

  for (u32 gap = n / 2u; gap > 0u; gap /= 2u) {
    for (u32 i = gap; i < n; i++) {
      ek_vec2_t v = pts[i];
      u32 j = i;
      while (j >= gap && (pts[j - gap].x > v.x || (pts[j - gap].x == v.x && pts[j - gap].y > v.y))) {
        pts[j] = pts[j - gap];
        j -= gap;
      }
      pts[j] = v;
    }
  }
  ek_vec2_t *hull = EK_PUSH_ARRAY(temp.arena, ek_vec2_t, n * 2u);
  u32 k = 0;
  for (u32 i = 0; i < n; i++) {
    while (k >= 2u) {
      ek_vec2_t a = hull[k - 2u], b = hull[k - 1u], c = pts[i];
      if ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) <= 0.0f) k--;
      else break;
    }
    hull[k++] = pts[i];
  }
  u32 t = k + 1u;
  for (u32 i = n - 1u; i-- > 0;) {
    while (k >= t) {
      ek_vec2_t a = hull[k - 2u], b = hull[k - 1u], c = pts[i];
      if ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) <= 0.0f) k--;
      else break;
    }
    hull[k++] = pts[i];
  }
  if (k > 1u) k--;

  out.points = EK_PUSH_ARRAY(arena, ek_vec2_t, k);
  EK_MEM_COPY(out.points, hull, (u64)k * sizeof(ek_vec2_t));
  out.loop_ends = EK_PUSH_ARRAY(arena, u32, 1);
  out.loop_ends[0] = k;
  out.loop_count = 1;
  out.point_count = k;
  ek_temp_end(temp);
  return out;
}

typedef struct {
  u32 tri;
  f32 key;
} ek_mesh_tri_key_t;

static void ek_mesh_sort_tris(ek_mesh_tri_key_t *a, u32 n) {
  for (u32 gap = n / 2u; gap > 0u; gap /= 2u) {
    for (u32 i = gap; i < n; i++) {
      ek_mesh_tri_key_t v = a[i];
      u32 j = i;
      while (j >= gap && a[j - gap].key > v.key) { a[j] = a[j - gap]; j -= gap; }
      a[j] = v;
    }
  }
}

ek_mesh_morph_t ek_mesh_morph_make(ek_arena_t *arena, const ek_mesh_data_t *from, const ek_mesh_data_t *to) {
  ek_mesh_morph_t m = {0};
  if (!arena || !from || !to || !from->positions || !to->positions) return m;
  u32 na = (from->indices ? from->index_count : from->vertex_count) / 3u;
  u32 nb = (to->indices ? to->index_count : to->vertex_count) / 3u;
  if (!na || !nb) return m;

  u32 n = EK_MAX(na, nb);
  m.tri_count = n;
  m.vertex_count = n * 3u;
  m.pos_a = EK_PUSH_ARRAY(arena, ek_vec3_t, m.vertex_count);
  m.pos_b = EK_PUSH_ARRAY(arena, ek_vec3_t, m.vertex_count);
  m.uvs   = EK_PUSH_ARRAY(arena, ek_vec2_t, m.vertex_count);

  ek_temp_t temp = ek_scratch_begin(arena);
  ek_mesh_tri_key_t *ka = EK_PUSH_ARRAY(temp.arena, ek_mesh_tri_key_t, na);
  ek_mesh_tri_key_t *kb = EK_PUSH_ARRAY(temp.arena, ek_mesh_tri_key_t, nb);

  for (u32 i = 0; i < na; i++) {
    u32 i0 = from->indices ? from->indices[i * 3u + 0u] : i * 3u + 0u;
    u32 i1 = from->indices ? from->indices[i * 3u + 1u] : i * 3u + 1u;
    u32 i2 = from->indices ? from->indices[i * 3u + 2u] : i * 3u + 2u;
    ek_vec3_t c = ek_vec3_scale(ek_vec3_add(ek_vec3_add(from->positions[i0], from->positions[i1]), from->positions[i2]), 1.0f / 3.0f);
    f32 ang = ek_atan2f(c.y, c.x);
    ka[i] = (ek_mesh_tri_key_t){ i, ang + ek_floorf((c.z + 2.0f) * 1.5f) * 0.001f };
  }
  for (u32 i = 0; i < nb; i++) {
    u32 i0 = to->indices ? to->indices[i * 3u + 0u] : i * 3u + 0u;
    u32 i1 = to->indices ? to->indices[i * 3u + 1u] : i * 3u + 1u;
    u32 i2 = to->indices ? to->indices[i * 3u + 2u] : i * 3u + 2u;
    ek_vec3_t c = ek_vec3_scale(ek_vec3_add(ek_vec3_add(to->positions[i0], to->positions[i1]), to->positions[i2]), 1.0f / 3.0f);
    f32 ang = ek_atan2f(c.y, c.x);
    kb[i] = (ek_mesh_tri_key_t){ i, ang + ek_floorf((c.z + 2.0f) * 1.5f) * 0.001f };
  }
  ek_mesh_sort_tris(ka, na);
  ek_mesh_sort_tris(kb, nb);

  for (u32 i = 0; i < n; i++) {
    u32 ta = ka[(u64)i * na / n].tri;
    u32 tb = kb[(u64)i * nb / n].tri;
    ek_vec3_t va[3], vb[3];
    ek_vec2_t uva[3] = {0};
    for (u32 k = 0; k < 3u; k++) {
      u32 ia = from->indices ? from->indices[ta * 3u + k] : ta * 3u + k;
      u32 ib = to->indices   ? to->indices[tb * 3u + k]   : tb * 3u + k;
      va[k] = from->positions[ia];
      vb[k] = to->positions[ib];
      if (from->uvs) uva[k] = from->uvs[ia];
    }
    u32 best_rot = 0;
    f32 best_d = 1e30f;
    for (u32 r = 0; r < 3u; r++) {
      f32 d = ek_vec3_length_sq(ek_vec3_sub(va[0], vb[r])) +
              ek_vec3_length_sq(ek_vec3_sub(va[1], vb[(r + 1u) % 3u])) +
              ek_vec3_length_sq(ek_vec3_sub(va[2], vb[(r + 2u) % 3u]));
      if (d < best_d) { best_d = d; best_rot = r; }
    }
    for (u32 k = 0; k < 3u; k++) {
      m.pos_a[i * 3u + k] = va[k];
      m.pos_b[i * 3u + k] = vb[(best_rot + k) % 3u];
      m.uvs[i * 3u + k] = uva[k];
    }
  }
  ek_temp_end(temp);
  return m;
}

ek_mesh_data_t ek_mesh_morph_eval(const ek_mesh_morph_t *morph, f32 t, ek_vec3_t *out_pos, ek_vec3_t *out_norm) {
  if (!morph || !morph->tri_count || !out_pos || !out_norm) return (ek_mesh_data_t){0};
  t = ek_clampf(t, 0.0f, 1.0f);
  for (u32 i = 0; i < morph->tri_count; i++) {
    u32 b = i * 3u;
    ek_vec3_t p0 = ek_vec3_lerp(morph->pos_a[b + 0u], morph->pos_b[b + 0u], t);
    ek_vec3_t p1 = ek_vec3_lerp(morph->pos_a[b + 1u], morph->pos_b[b + 1u], t);
    ek_vec3_t p2 = ek_vec3_lerp(morph->pos_a[b + 2u], morph->pos_b[b + 2u], t);
    ek_vec3_t n = ek_vec3_cross(ek_vec3_sub(p1, p0), ek_vec3_sub(p2, p0));
    f32 l2 = ek_vec3_length_sq(n);
    n = l2 > 1e-12f ? ek_vec3_scale(n, 1.0f / ek_sqrtf(l2)) : (ek_vec3_t){ 0, 0, 1 };
    out_pos[b + 0u] = p0; out_pos[b + 1u] = p1; out_pos[b + 2u] = p2;
    out_norm[b + 0u] = n; out_norm[b + 1u] = n; out_norm[b + 2u] = n;
  }
  return (ek_mesh_data_t){
    .positions = out_pos, .normals = out_norm, .uvs = morph->uvs, .vertex_count = morph->vertex_count,
  };
}
