// Triangles to surfels: see ek_surfel.h.

#define EK_SURFEL_CHUNK 256u   // triangles (or cells) an assist item takes
#define EK_SURFEL_MAX_SPLIT 1024u // a triangle's subdivision at most (a million samples)
#define EK_SURFEL_AXIS_BITS 20u

typedef struct {
  f32 position[3];
  u32 normal; // octahedral
  u32 color;  // sRGB bytes
} ek_surfel_sample_t;

typedef struct {
  const ek_surfel_part_t *parts;
  u32 part_count;
  const u64 *part_first;   // each part's first triangle (part_count + 1)
  u64 triangles;
  f32 spacing, inv_spacing;
  u32 *splits;             // by triangle: its subdivision n (n * n samples)
  u64 *first;              // by triangle: its first sample (triangles + 1)
  ek_surfel_sample_t *samples;
  u64 *keys, *tmp_keys;
  u32 *values, *tmp_values;
  u64 *runs;               // each cell's first sorted sample (cells + 1)
  u64 cells;
  ek_surfel_t *out;
  u32 *kept;               // by cell: 1 when its alpha is enough
} ek_surfel_work_t;

static u32 ek_surfel_part_of(const ek_surfel_work_t *w, u64 triangle) {
  u32 lo = 0, hi = w->part_count; // the last part whose first triangle is at or before it
  while (hi - lo > 1u) {
    u32 mid = (lo + hi) / 2u;
    if (w->part_first[mid] <= triangle) lo = mid;
    else hi = mid;
  }
  return lo;
}

static void ek_surfel_corners(const ek_surfel_work_t *w, u64 triangle, u32 *part, const ek_mesh_vertex_t *v[3],
                              ek_vec3_t p[3]) {
  *part = ek_surfel_part_of(w, triangle);
  const ek_surfel_part_t *pt = &w->parts[*part];
  u64 t = triangle - w->part_first[*part];
  for (u32 k = 0; k < 3; k++) {
    v[k] = &pt->vertices[pt->indices[t * 3u + k]];
    p[k] = ek_mat4_transform_point(pt->transform, (ek_vec3_t){ v[k]->position[0], v[k]->position[1], v[k]->position[2] });
  }
}

// Each triangle's subdivision: its longest edge in steps of half a cell.
static void ek_surfel_count_task(void *ctx, u64 index) {
  ek_surfel_work_t *w = ctx;
  u64 end = EK_MIN((index + 1u) * EK_SURFEL_CHUNK, w->triangles);
  for (u64 t = index * EK_SURFEL_CHUNK; t < end; t++) {
    u32 part;
    const ek_mesh_vertex_t *v[3];
    ek_vec3_t p[3];
    ek_surfel_corners(w, t, &part, v, p);
    f32 edge = EK_MAX(ek_vec3_length(ek_vec3_sub(p[1], p[0])),
                      EK_MAX(ek_vec3_length(ek_vec3_sub(p[2], p[1])), ek_vec3_length(ek_vec3_sub(p[0], p[2]))));
    f32 steps = ek_ceilf(edge * w->inv_spacing * 2.0f);
    w->splits[t] = steps >= (f32)EK_SURFEL_MAX_SPLIT ? EK_SURFEL_MAX_SPLIT : steps < 1.0f ? 1u : (u32)steps;
  }
}

static f32 ek_surfel_texel(const ek_surfel_part_t *pt, f32 u, f32 v, u32 c) {
  f32 x = u * (f32)pt->texture_width, y = v * (f32)pt->texture_height;
  s64 ix = (s64)ek_floorf(x), iy = (s64)ek_floorf(y);
  s64 w = (s64)pt->texture_width, h = (s64)pt->texture_height;
  if (pt->texture_clamp) {
    ix = EK_CLAMP(ix, 0, w - 1);
    iy = EK_CLAMP(iy, 0, h - 1);
  } else {
    ix = ((ix % w) + w) % w;
    iy = ((iy % h) + h) % h;
  }
  u8 b = pt->texture[((u64)iy * (u64)w + (u64)ix) * 4u + c];
  return c == 3u ? (f32)b / 255.0f : ek_srgb_to_linear(b);
}

static u64 ek_surfel_axis(f32 x) {
  s64 q = (s64)ek_floorf(x) + (1 << (EK_SURFEL_AXIS_BITS - 1u));
  return (u64)EK_CLAMP(q, 0, (1 << EK_SURFEL_AXIS_BITS) - 1);
}

// The samples: centres of the n * n small triangles of a subdivision in barycentric steps of 1 / n, the upright
// ones first (n (n + 1) / 2), then the upside-down ones (n (n - 1) / 2).
static void ek_surfel_sample_task(void *ctx, u64 index) {
  ek_surfel_work_t *w = ctx;
  u64 end = EK_MIN((index + 1u) * EK_SURFEL_CHUNK, w->triangles);
  for (u64 t = index * EK_SURFEL_CHUNK; t < end; t++) {
    u32 part;
    const ek_mesh_vertex_t *v[3];
    ek_vec3_t p[3];
    ek_surfel_corners(w, t, &part, v, p);
    const ek_surfel_part_t *pt = &w->parts[part];
    ek_vec3_t face = ek_vec3_cross(ek_vec3_sub(p[1], p[0]), ek_vec3_sub(p[2], p[0]));
    // Vertex normals through the transform's cofactor (normals stay normal under any scale), facing like the face.
    ek_vec3_t c0 = { pt->transform.m[0][0], pt->transform.m[0][1], pt->transform.m[0][2] };
    ek_vec3_t c1 = { pt->transform.m[1][0], pt->transform.m[1][1], pt->transform.m[1][2] };
    ek_vec3_t c2 = { pt->transform.m[2][0], pt->transform.m[2][1], pt->transform.m[2][2] };
    ek_vec3_t x = ek_vec3_cross(c1, c2), y = ek_vec3_cross(c2, c0), z = ek_vec3_cross(c0, c1);
    f32 flip = ek_vec3_dot(c0, x) < 0.0f ? -1.0f : 1.0f;
    ek_vec3_t n[3];
    f32 col[3][4], uv[3][2];
    for (u32 k = 0; k < 3; k++) {
      ek_vec3_t ln = ek_mesh_oct_decode(v[k]->normal);
      ek_vec3_t wn = ek_vec3_add(ek_vec3_add(ek_vec3_scale(x, ln.x), ek_vec3_scale(y, ln.y)), ek_vec3_scale(z, ln.z));
      n[k] = ek_vec3_scale(wn, flip);
      ek_color_t vc;
      EK_MEM_COPY(&vc, &v[k]->color, sizeof(vc));
      col[k][0] = ek_srgb_to_linear(vc.r);
      col[k][1] = ek_srgb_to_linear(vc.g);
      col[k][2] = ek_srgb_to_linear(vc.b);
      col[k][3] = (f32)vc.a / 255.0f;
      uv[k][0] = v[k]->uv[0];
      uv[k][1] = v[k]->uv[1];
    }
    u32 s = w->splits[t];
    f32 inv = 1.0f / (f32)s;
    u64 at = w->first[t];
    for (u32 down = 0; down < 2; down++) {
      for (u32 i = 0; i < s; i++) {
        for (u32 j = 0; j + i + down < s; j++) {
          f32 b1 = ((f32)i + (down ? 2.0f : 1.0f) / 3.0f) * inv;
          f32 b2 = ((f32)j + (down ? 2.0f : 1.0f) / 3.0f) * inv;
          f32 b0 = 1.0f - b1 - b2;
          ek_vec3_t pos = ek_vec3_add(ek_vec3_add(ek_vec3_scale(p[0], b0), ek_vec3_scale(p[1], b1)), ek_vec3_scale(p[2], b2));
          ek_vec3_t nn = ek_vec3_add(ek_vec3_add(ek_vec3_scale(n[0], b0), ek_vec3_scale(n[1], b1)), ek_vec3_scale(n[2], b2));
          if (ek_vec3_dot(nn, nn) < 1e-12f) nn = face;
          nn = ek_vec3_normalize(nn);
          f32 rgba[4];
          for (u32 c = 0; c < 4; c++) rgba[c] = pt->color[c] * (col[0][c] * b0 + col[1][c] * b1 + col[2][c] * b2);
          if (pt->texture && pt->texture_width && pt->texture_height) {
            f32 u = uv[0][0] * b0 + uv[1][0] * b1 + uv[2][0] * b2;
            f32 vv = uv[0][1] * b0 + uv[1][1] * b1 + uv[2][1] * b2;
            for (u32 c = 0; c < 4; c++) rgba[c] *= ek_surfel_texel(pt, u, vv, c);
          }
          if (pt->opaque) rgba[3] = 1.0f;
          ek_color_t out = { ek_srgb_from_linear(rgba[0]), ek_srgb_from_linear(rgba[1]), ek_srgb_from_linear(rgba[2]),
                             (u8)(ek_clampf(rgba[3], 0.0f, 1.0f) * 255.0f + 0.5f) };
          ek_surfel_sample_t *o = &w->samples[at];
          o->position[0] = pos.x;
          o->position[1] = pos.y;
          o->position[2] = pos.z;
          o->normal = ek_mesh_oct_encode(nn);
          EK_MEM_COPY(&o->color, &out, sizeof(out));
          // The side: the axis the normal leans on most, and its sign (0 to 5).
          f32 ax = ek_absf(nn.x), ay = ek_absf(nn.y), az = ek_absf(nn.z);
          u64 side = ax >= ay && ax >= az ? (nn.x < 0.0f ? 0u : 1u) : ay >= az ? (nn.y < 0.0f ? 2u : 3u) : (nn.z < 0.0f ? 4u : 5u);
          // The cell a hair inside the surface: a face on a cell's boundary (a cube's, on a grid that divides it)
          // falls in one cell, not in both by rounding.
          ek_vec3_t in = ek_vec3_sub(pos, ek_vec3_scale(nn, w->spacing * 0.01f));
          w->keys[at] = ek_surfel_axis(in.x * w->inv_spacing) << (2u * EK_SURFEL_AXIS_BITS + 3u) |
                        ek_surfel_axis(in.y * w->inv_spacing) << (EK_SURFEL_AXIS_BITS + 3u) |
                        ek_surfel_axis(in.z * w->inv_spacing) << 3u | side;
          w->values[at] = (u32)at;
          at++;
        }
      }
    }
  }
}

// A cell's samples averaged, in sorted order.
static void ek_surfel_average_task(void *ctx, u64 index) {
  ek_surfel_work_t *w = ctx;
  u64 end = EK_MIN((index + 1u) * EK_SURFEL_CHUNK, w->cells);
  for (u64 c = index * EK_SURFEL_CHUNK; c < end; c++) {
    f32 pos[3] = { 0 }, rgba[4] = { 0 };
    ek_vec3_t nn = { 0 };
    u64 from = w->runs[c], to = w->runs[c + 1u];
    for (u64 k = from; k < to; k++) {
      const ek_surfel_sample_t *s = &w->samples[w->values[k]];
      for (u32 i = 0; i < 3; i++) pos[i] += s->position[i];
      nn = ek_vec3_add(nn, ek_mesh_oct_decode(s->normal));
      ek_color_t col;
      EK_MEM_COPY(&col, &s->color, sizeof(col));
      rgba[0] += ek_srgb_to_linear(col.r);
      rgba[1] += ek_srgb_to_linear(col.g);
      rgba[2] += ek_srgb_to_linear(col.b);
      rgba[3] += (f32)col.a / 255.0f;
    }
    f32 inv = 1.0f / (f32)(to - from);
    if (ek_vec3_dot(nn, nn) < 1e-12f) nn = ek_mesh_oct_decode(w->samples[w->values[from]].normal);
    ek_color_t col = { ek_srgb_from_linear(rgba[0] * inv), ek_srgb_from_linear(rgba[1] * inv),
                       ek_srgb_from_linear(rgba[2] * inv), (u8)(ek_clampf(rgba[3] * inv, 0.0f, 1.0f) * 255.0f + 0.5f) };
    ek_surfel_t *o = &w->out[c];
    for (u32 i = 0; i < 3; i++) o->position[i] = pos[i] * inv;
    o->radius = w->spacing * 0.7f;
    o->normal = ek_mesh_oct_encode(ek_vec3_normalize(nn));
    EK_MEM_COPY(&o->color, &col, sizeof(col));
    w->kept[c] = col.a >= 128u ? 1u : 0u;
  }
}

static void ek_surfel_run(ek_lane_task_fn_t *fn, ek_surfel_work_t *w, u64 items) {
  u64 chunks = (items + EK_SURFEL_CHUNK - 1u) / EK_SURFEL_CHUNK;
  if (!chunks) return;
  if (ek_lane_can_assist()) {
    ek_lane_assist(fn, w, chunks);
  } else {
    for (u64 i = 0; i < chunks; i++) fn(w, i);
  }
}

ek_err_t ek_surfelize(ek_arena_t *arena, const ek_surfel_part_t *parts, u32 part_count, f32 spacing, ek_surfels_t *out) {
  *out = (ek_surfels_t){0};
  if (!(spacing > 0.0f)) return EK_ERR_INVALID_ARGUMENT;
  ek_temp_t scratch = ek_scratch_begin(arena);
  ek_surfel_work_t w = { .parts = parts, .part_count = part_count, .spacing = spacing, .inv_spacing = 1.0f / spacing };
  u64 *part_first = EK_PUSH_ARRAY(scratch.arena, u64, (u64)part_count + 1u);
  for (u32 i = 0; i < part_count; i++) part_first[i + 1u] = part_first[i] + parts[i].index_count / 3u;
  w.part_first = part_first;
  w.triangles = part_first[part_count];
  ek_err_t err = EK_OK;
  if (!w.triangles) goto done;
  w.splits = ek_arena_try_push(scratch.arena, w.triangles * sizeof(u32), 4u, false);
  w.first = ek_arena_try_push(scratch.arena, (w.triangles + 1u) * sizeof(u64), 8u, false);
  if (!w.splits || !w.first) {
    err = EK_ERR_OUT_OF_MEMORY;
    goto done;
  }
  ek_surfel_run(ek_surfel_count_task, &w, w.triangles);
  w.first[0] = 0;
  for (u64 t = 0; t < w.triangles; t++) w.first[t + 1u] = w.first[t] + (u64)w.splits[t] * w.splits[t];
  u64 n = w.first[w.triangles];
  if (n > EK_SURFEL_MAX_SAMPLES) {
    EK_LOG(EK_LOG_WARN, "surfel", "{} samples at spacing {}: past {}; a larger spacing makes fewer", sp_fmt_uint(n),
           sp_fmt_float(spacing), sp_fmt_uint(EK_SURFEL_MAX_SAMPLES));
    err = EK_ERR_UNSUPPORTED;
    goto done;
  }
  w.samples = ek_arena_try_push(scratch.arena, n * sizeof(ek_surfel_sample_t), 16u, false);
  w.keys = ek_arena_try_push(scratch.arena, n * sizeof(u64), 8u, false);
  w.tmp_keys = ek_arena_try_push(scratch.arena, n * sizeof(u64), 8u, false);
  w.values = ek_arena_try_push(scratch.arena, n * sizeof(u32), 4u, false);
  w.tmp_values = ek_arena_try_push(scratch.arena, n * sizeof(u32), 4u, false);
  w.runs = ek_arena_try_push(scratch.arena, (n + 1u) * sizeof(u64), 8u, false);
  if (!w.samples || !w.keys || !w.tmp_keys || !w.values || !w.tmp_values || !w.runs) {
    err = EK_ERR_OUT_OF_MEMORY;
    goto done;
  }
  ek_surfel_run(ek_surfel_sample_task, &w, w.triangles);
  // Stable: a cell's samples stay in the order their triangles made them.
  ek_sort_u64(w.keys, w.values, w.tmp_keys, w.tmp_values, n, 0u, 2u * EK_SURFEL_AXIS_BITS + EK_SURFEL_AXIS_BITS + 3u);
  for (u64 k = 0; k < n; k++) {
    if (k == 0 || w.keys[k] != w.keys[k - 1u]) w.runs[w.cells++] = k;
  }
  w.runs[w.cells] = n;
  w.out = ek_arena_try_push(scratch.arena, w.cells * sizeof(ek_surfel_t), 16u, false);
  w.kept = ek_arena_try_push(scratch.arena, w.cells * sizeof(u32), 4u, false);
  if (!w.out || !w.kept) {
    err = EK_ERR_OUT_OF_MEMORY;
    goto done;
  }
  ek_surfel_run(ek_surfel_average_task, &w, w.cells);
  u64 kept = 0;
  for (u64 c = 0; c < w.cells; c++) kept += w.kept[c];
  ek_surfel_t *result = kept ? ek_arena_try_push(arena, kept * sizeof(ek_surfel_t), 16u, false) : NULL;
  if (kept && !result) {
    err = EK_ERR_OUT_OF_MEMORY;
    goto done;
  }
  u64 at = 0;
  for (u64 c = 0; c < w.cells; c++) {
    if (w.kept[c]) result[at++] = w.out[c];
  }
  *out = (ek_surfels_t){ .surfels = result, .count = kept, .samples = n };
done:
  ek_temp_end(scratch);
  return err;
}
