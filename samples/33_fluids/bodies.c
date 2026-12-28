// Sample 33's bodies: an ek_phys2d world in the grid's water (not the particles': across the readback's delay they
// pumped energy into the bodies and left air round them). Its units are metres, y up, 25 cells
// a metre (so its gravity of 10 m/s² is the water's 250 cells/s²); the water's density is 1 kg/m², so a cell of water
// weighs 1/625 kg. The rock is closed chains along its outlines (bodies_colliders). Each frame: the water's push on the shapes
// (body_forces, read back two frames later) goes in as forces, the world steps, and the shapes go to the GPU for
// cells_live and the view. Included by main.c after its types.

#define FL_PER_M 25.0f

static ek_vec2_t demo_to_m(f32 x, f32 y) { return (ek_vec2_t){ x / FL_PER_M, ((f32)FL_H - y) / FL_PER_M }; }
static ek_vec2_t demo_to_cell(ek_vec2_t m) { return (ek_vec2_t){ m.x * FL_PER_M, (f32)FL_H - m.y * FL_PER_M }; }

// The shapes each material is made of (cells, in the body's frame, y down), and how dense it is (water 1).
typedef struct {
  f32 density;
  u32 count;
  struct { f32 x, y, half_w, half_h, radius; } part[3];
} material_t;

static const material_t demo_materials[MAT_COUNT] = {
  [MAT_CRATE] = { 0.55f, 1, { { 0.0f, 0.0f, 8.0f, 8.0f, 0.0f } } },
  [MAT_BARREL] = { 0.6f, 1, { { 0.0f, 0.0f, 0.0f, 0.0f, 6.5f } } },
  [MAT_STONE] = { 2.6f, 1, { { 0.0f, 0.0f, 0.0f, 0.0f, 5.5f } } },
  [MAT_PLANK] = { 0.45f, 1, { { 0.0f, 0.0f, 20.0f, 2.5f, 0.0f } } },
  [MAT_HULL] = { 0.5f, 3, { { 0.0f, 6.0f, 26.0f, 2.0f, 0.0f }, { -24.0f, -1.0f, 2.0f, 7.0f, 0.0f }, { 24.0f, -1.0f, 2.0f, 7.0f, 0.0f } } },
};

// A fresh world (the old one, its bodies and pending readbacks gone).
static void bodies_reset(ek_t *e, demo_t *s) {
  for (u32 k = 0; k < FL_FORCE_READS; k++) {
    if (s->force_reads[k].rb.v) ek_readback_free(e, s->force_reads[k].rb);
    s->force_reads[k] = (force_read_t){0};
  }
  s->body_count = s->shape_count = 0;
  s->grab = -1;
  s->world = NULL;
  s->rock_body = (ek_phys2d_body_h){0};
  if (s->substance != SUBSTANCE_WATER || s->method != METHOD_GRID) return; // bodies ride the grid's water only
  if (!s->world_arena) s->world_arena = ek_arena_create(256ull << 20);
  if (!s->world_arena) return;
  ek_arena_clear(s->world_arena);
  s->world = ek_phys2d_world_create(s->world_arena, &(ek_phys2d_world_desc_t){
    .gravity = { 0.0f, -s->gravity / FL_PER_M },
    .max_bodies = FL_MAX_BODIES + 1u, .max_shapes = 4096, .max_contacts = 8192, .max_joints = 16,
    .max_islands = 256, .max_chains = 512, .max_sensors = 4,
  });
}

// Whether bodies can't enter a cell (outside the grid too).
static bool bodies_rock(const demo_t *s, s32 x, s32 y) {
  if (x < 0 || y < 0 || x >= (s32)FL_W || y >= (s32)FL_H) return true;
  u8 kind = s->kinds[(u32)y * FL_W + (u32)x];
  return kind != CELL_AIR && kind != CELL_SKY;
}

// The rock's outline steps along the cells' edges, from corner to corner, rock on one side and open on the other. Steps
// go right, down, left, up (dir 0 to 3, y down) with the rock on the left hand as seen in metres (y up), which is how a
// chain says which side is solid. Whether the outline has a step from corner (x, y) that way:
static const s32 outline_step[4][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
static bool bodies_outline(const demo_t *s, s32 x, s32 y, u32 dir) {
  static const s32 rock[4][2] = { { 0, -1 }, { 0, 0 }, { -1, 0 }, { -1, -1 } }; // the cell on the rock's side
  static const s32 open[4][2] = { { 0, 0 }, { -1, 0 }, { -1, -1 }, { 0, -1 } }; // and across the step
  return bodies_rock(s, x + rock[dir][0], y + rock[dir][1]) && !bodies_rock(s, x + open[dir][0], y + open[dir][1]);
}

// Keeps the points of a run (first and last kept already) further than tolerance from the line through the ones kept
// round them (Douglas-Peucker, its own stack).
static void bodies_simplify(ek_arena_t *arena, const ek_vec2_t *pts, u32 count, u32 first, u32 last, f32 tolerance, bool *keep) {
  typedef struct { u32 a, b; } span_t;
  ek_temp_t t = ek_temp_begin(arena);
  span_t *stack = EK_PUSH_ARRAY(arena, span_t, last - first + 1u);
  u32 n = 0;
  stack[n++] = (span_t){ first, last };
  while (n) {
    span_t q = stack[--n];
    ek_vec2_t a = pts[q.a % count], b = pts[q.b % count], d = { b.x - a.x, b.y - a.y };
    f32 len2 = d.x * d.x + d.y * d.y, worst = tolerance * tolerance;
    u32 at = 0;
    for (u32 k = q.a + 1u; k < q.b; k++) {
      ek_vec2_t v = { pts[k % count].x - a.x, pts[k % count].y - a.y };
      f32 along = len2 > 0.0f ? ek_clampf((v.x * d.x + v.y * d.y) / len2, 0.0f, 1.0f) : 0.0f;
      f32 dx = v.x - along * d.x, dy = v.y - along * d.y, off = dx * dx + dy * dy;
      if (off > worst) worst = off, at = k;
    }
    if (!at) continue;
    keep[at % count] = true;
    stack[n++] = (span_t){ q.a, at };
    stack[n++] = (span_t){ at, q.b };
  }
  ek_temp_end(t);
}

// The rock as closed chains, one round each outline: walked along the cells' edges, through the edges' middles (a
// staircase's lie on one line: a slope, not steps to catch on) and simplified to half a cell.
static void bodies_colliders(demo_t *s) {
  if (!s->world) return;
  if (s->rock_body.v) ek_phys2d_body_destroy(s->world, s->rock_body);
  s->rock_body = ek_phys2d_body_create(s->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC });
  const u32 across = FL_W + 1u, corners = across * (FL_H + 1u);
  ek_temp_t scratch = ek_scratch_begin(NULL);
  u8 *walked = EK_PUSH_ARRAY(scratch.arena, u8, corners); // a bit a direction
  ek_vec2_t *pts = EK_PUSH_ARRAY(scratch.arena, ek_vec2_t, 2u * corners);
  bool *keep = EK_PUSH_ARRAY(scratch.arena, bool, 2u * corners);
  for (u32 c = 0; c < corners; c++) {
    s32 x = (s32)(c % across), y = (s32)(c / across);
    if ((walked[c] & 1u) || !bodies_outline(s, x, y, 0u)) continue; // every outline has a step to the right
    u32 count = 0, dir = 0u;
    do {
      u32 at = (u32)y * across + (u32)x;
      walked[at] |= (u8)(1u << dir);
      pts[count] = (ek_vec2_t){ (f32)x + 0.5f * (f32)outline_step[dir][0], (f32)y + 0.5f * (f32)outline_step[dir][1] };
      keep[count++] = false;
      x += outline_step[dir][0], y += outline_step[dir][1];
      // On: towards the rock first, so two rocks meeting at a corner keep an outline each; then ahead, then away.
      u32 turn[3] = { (dir + 3u) & 3u, dir, (dir + 1u) & 3u };
      for (u32 k = 0; k < 3; k++) {
        if (bodies_outline(s, x, y, turn[k])) { dir = turn[k]; break; }
      }
    } while (!(walked[(u32)y * across + (u32)x] & (1u << dir)) && count < 2u * corners);
    // Two far points split the loop into two runs.
    u32 far_at = 0;
    f32 far_off = 0.0f;
    for (u32 k = 1; k < count; k++) {
      f32 dx = pts[k].x - pts[0].x, dy = pts[k].y - pts[0].y;
      if (dx * dx + dy * dy > far_off) far_off = dx * dx + dy * dy, far_at = k;
    }
    keep[0] = keep[far_at] = true;
    bodies_simplify(scratch.arena, pts, count, 0u, far_at, 0.5f, keep);
    bodies_simplify(scratch.arena, pts, count, far_at, count, 0.5f, keep);
    u32 kept = 0;
    for (u32 k = 0; k < count; k++) {
      if (keep[k]) pts[kept++] = demo_to_m(pts[k].x, pts[k].y);
    }
    if (kept < 3u) continue;
    ek_phys2d_chain_h chain = ek_phys2d_chain_create(s->world, s->rock_body, &(ek_phys2d_chain_desc_t){
      .points = pts, .count = kept, .is_loop = true,
    });
    if (!chain.v) EK_LOG(EK_LOG_WARN, "fluids", "an outline of {} points got no collider", sp_fmt_uint(kept));
  }
  ek_temp_end(scratch);
}

// A body of a material at a cell, turned by angle (radians, clockwise on screen).
static bool bodies_add(demo_t *s, u32 material, f32 x, f32 y, f32 angle) {
  const material_t *m = &demo_materials[material];
  if (!s->world || s->body_count >= FL_MAX_BODIES || s->shape_count + m->count > FL_MAX_SHAPES) return false;
  ek_phys2d_body_h id = ek_phys2d_body_create(s->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = demo_to_m(x, y), .rotation = ek_phys2d_rot_make(-angle),
    .linear_damping = 0.05f, .angular_damping = 0.1f,
  });
  if (!id.v) return false;
  u32 index = s->body_count++;
  s->bodies[index] = (body_t){ .id = id, .material = material };
  for (u32 k = 0; k < m->count; k++) {
    ek_vec2_t local = { m->part[k].x / FL_PER_M, -m->part[k].y / FL_PER_M };
    ek_phys2d_shape_desc_t desc = { .density = m->density, .material = { .friction = 0.5f, .restitution = 0.1f } };
    if (m->part[k].radius > 0.0f) {
      ek_phys2d_circle_t circle = { local, m->part[k].radius / FL_PER_M };
      ek_phys2d_shape_create_circle(s->world, id, &desc, &circle);
    } else {
      ek_phys2d_polygon_t poly = ek_phys2d_poly_offset_box(m->part[k].half_w / FL_PER_M, m->part[k].half_h / FL_PER_M, local, EK_PHYS2D_ROT_IDENTITY);
      ek_phys2d_shape_create_polygon(s->world, id, &desc, &poly);
    }
    s->shapes[s->shape_count++] = (shape_t){ index, k };
  }
  return true;
}

// The shapes as the GPU reads them (fluid_shared.bento's layout), in cells, y down.
static void bodies_gpu(demo_t *s, shape_gpu_t *out) {
  for (u32 k = 0; k < s->shape_count; k++) {
    const shape_t *sh = &s->shapes[k];
    const body_t *b = &s->bodies[sh->body];
    const material_t *m = &demo_materials[b->material];
    ek_phys2d_transform_t xf = ek_phys2d_body_get_transform(s->world, b->id);
    ek_vec2_t local = { m->part[sh->part].x / FL_PER_M, -m->part[sh->part].y / FL_PER_M };
    ek_vec2_t c = demo_to_cell(ek_phys2d_xform_point(xf, local));
    ek_vec2_t com = demo_to_cell(ek_phys2d_body_get_world_center(s->world, b->id));
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(s->world, b->id);
    f32 w = ek_phys2d_body_get_angular_velocity(s->world, b->id);
    out[k] = (shape_gpu_t){
      .centre = { c.x, c.y, xf.q.c, -xf.q.s },
      .size = { m->part[sh->part].half_w, m->part[sh->part].half_h, m->part[sh->part].radius, (f32)b->material },
      .body = { com.x, com.y, v.x * FL_PER_M, -v.y * FL_PER_M },
      .spin = { -w, (f32)sh->body, 0.0f, 0.0f },
    };
  }
}

// The body whose shape holds a cell (and where in its frame, metres), or -1.
static s32 bodies_pick(demo_t *s, ek_vec2_t cell, ek_vec2_t *local) {
  ek_vec2_t p = demo_to_m(cell.x, cell.y);
  for (u32 k = 0; k < s->shape_count; k++) {
    const shape_t *sh = &s->shapes[k];
    const body_t *b = &s->bodies[sh->body];
    const material_t *m = &demo_materials[b->material];
    ek_vec2_t l = ek_phys2d_body_local_point(s->world, b->id, p);
    f32 dx = l.x - m->part[sh->part].x / FL_PER_M, dy = l.y + m->part[sh->part].y / FL_PER_M;
    f32 r = m->part[sh->part].radius / FL_PER_M;
    bool inside = r > 0.0f ? dx * dx + dy * dy <= r * r
                           : ek_absf(dx) <= m->part[sh->part].half_w / FL_PER_M && ek_absf(dy) <= m->part[sh->part].half_h / FL_PER_M;
    if (inside) {
      *local = l;
      return (s32)sh->body;
    }
  }
  return -1;
}

// The water's push from the readback asked for two frames ago: on the desktop it is always done by then (two frames
// in flight), so the delay is the same on every run and replays stay exact; elsewhere the newest that is done.
static void bodies_take_forces(ek_t *e, demo_t *s) {
  for (u32 k = 0; k < FL_FORCE_READS; k++) {
    force_read_t *r = &s->force_reads[k];
    if (!r->rb.v || r->frame + FL_FORCE_DELAY > s->sim_frame) continue;
    ek_request_status_t st = ek_readback_status(e, r->rb);
    if (st == EK_REQUEST_PENDING) continue;
    if (st == EK_REQUEST_DONE) {
      ek_temp_t scratch = ek_scratch_begin(NULL);
      sp_mem_slice_t bytes = {0};
      if (ek_readback_take_bytes(e, r->rb, scratch.arena, &bytes) && bytes.len >= (u64)r->shapes * 16u) {
        const f32 *f = (const f32 *)(void *)bytes.data;
        for (u32 b = 0; b < s->body_count; b++) s->bodies[b].push[0] = s->bodies[b].push[1] = s->bodies[b].push[2] = s->bodies[b].wet = 0.0f;
        for (u32 i = 0; i < r->shapes && i < s->shape_count; i++) {
          body_t *b = &s->bodies[s->shapes[i].body];
          b->push[0] += f[i * 4u], b->push[1] += f[i * 4u + 1u], b->push[2] += f[i * 4u + 2u], b->wet += f[i * 4u + 3u];
        }
      }
      ek_temp_end(scratch);
    } else {
      ek_readback_free(e, r->rb);
    }
    r->rb = (ek_readback_t){0};
  }
}

// After body_forces: ask for this frame's push.
static void bodies_ask_forces(ek_t *e, demo_t *s) {
  if (!s->shape_count) return;
  for (u32 k = 0; k < FL_FORCE_READS; k++) {
    force_read_t *r = &s->force_reads[k];
    if (r->rb.v) continue;
    r->rb = ek_buffer_read(e, s->field_buf, (u64)FL_FORCES_AT * 16u, (u64)s->shape_count * 16u);
    r->frame = s->sim_frame;
    r->shapes = s->shape_count;
    return;
  }
}

// A step: the water's push (cells' units to newtons: a cell of water is 1/625 kg, a cell 1/25 m), the mouse's spring
// on a grabbed body, then the world.
static void bodies_step(demo_t *s, f32 dt, bool mouse_held, ek_vec2_t mouse_cell) {
  if (!s->world) return;
  const f32 force_scale = 1.0f / (625.0f * FL_PER_M), torque_scale = 1.0f / (625.0f * FL_PER_M * FL_PER_M);
  for (u32 k = 0; k < s->body_count; k++) {
    body_t *b = &s->bodies[k];
    ek_phys2d_body_apply_force_to_center(s->world, b->id, (ek_vec2_t){ b->push[0] * force_scale, -b->push[1] * force_scale }, true);
    ek_phys2d_body_apply_torque(s->world, b->id, -b->push[2] * torque_scale, true);
    ek_phys2d_body_set_angular_damping(s->world, b->id, 0.1f + 2.0f * EK_MIN(b->wet / 40.0f, 1.0f));
  }
  if (s->grab >= 0 && mouse_held) {
    body_t *b = &s->bodies[s->grab];
    ek_vec2_t anchor = ek_phys2d_body_world_point(s->world, b->id, s->grab_local);
    ek_vec2_t target = demo_to_m(mouse_cell.x, mouse_cell.y);
    ek_vec2_t v = ek_phys2d_body_get_world_point_velocity(s->world, b->id, anchor);
    f32 mass = ek_phys2d_body_get_mass(s->world, b->id), k = 160.0f, c = 20.0f;
    ek_vec2_t f = { mass * (k * (target.x - anchor.x) - c * v.x), mass * (k * (target.y - anchor.y) - c * v.y + s->gravity / FL_PER_M) };
    ek_phys2d_body_apply_force(s->world, b->id, f, anchor, true);
  } else {
    s->grab = -1;
  }
  ek_phys2d_world_set_gravity(s->world, (ek_vec2_t){ 0.0f, -s->gravity / FL_PER_M });
  ek_phys2d_world_step(s->world, dt, 4);
}
