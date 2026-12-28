// Tilemaps (ek_tilemap.h).

ek_tilemap_t ek_tilemap_make(ek_arena_t *arena, u32 width, u32 height, f32 tile_size) {
  u64 count = 0;
  if (!ek_mul_ok(width, height, &count)) return (ek_tilemap_t){0};
  return (ek_tilemap_t){ .tiles = EK_PUSH_ARRAY(arena, u32, count), .width = width, .height = height, .tile_size = tile_size };
}

static f32 ek_tilemap_size(const ek_tilemap_t *map) { return map->tile_size > 0.0f ? map->tile_size : 16.0f; }

static bool ek_tilemap_inside(const ek_tilemap_t *map, s32 x, s32 y) {
  return x >= 0 && y >= 0 && (u32)x < map->width && (u32)y < map->height;
}

u32 ek_tilemap_get(const ek_tilemap_t *map, s32 x, s32 y) {
  return ek_tilemap_inside(map, x, y) ? map->tiles[(u64)(u32)y * map->width + (u32)x] : 0u;
}

void ek_tilemap_set(ek_tilemap_t *map, s32 x, s32 y, u32 tile) {
  if (ek_tilemap_inside(map, x, y)) map->tiles[(u64)(u32)y * map->width + (u32)x] = tile;
}

ek_tile_kind_t ek_tilemap_kind(const ek_tilemap_t *map, s32 x, s32 y) {
  u32 cell = ek_tilemap_get(map, x, y) & EK_TILE_CELL_MASK;
  if (!cell) return EK_TILE_EMPTY;
  if (!map->kinds) return EK_TILE_SOLID;
  return cell - 1u < map->kind_count ? (ek_tile_kind_t)map->kinds[cell - 1u] : EK_TILE_EMPTY;
}

// Floor to s32, clamped where the conversion would overflow.
static s32 ek_tile_floor(f32 v) { return (s32)ek_floorf(EK_CLAMP(v, -1.0e9f, 1.0e9f)); }

void ek_tilemap_at(const ek_tilemap_t *map, ek_vec2_t point, s32 *x, s32 *y) {
  f32 s = ek_tilemap_size(map);
  *x = ek_tile_floor((point.x - map->origin.x) / s);
  *y = ek_tile_floor((point.y - map->origin.y) / s);
}

ek_rect_t ek_tilemap_rect(const ek_tilemap_t *map, s32 x, s32 y) {
  f32 s = ek_tilemap_size(map);
  return (ek_rect_t){ map->origin.x + (f32)x * s, map->origin.y + (f32)y * s, s, s };
}

bool ek_tilemap_read_csv(ek_tilemap_t *map, sp_str_t csv) {
  u64 at = 0, count = (u64)map->width * map->height;
  for (u64 i = 0; i < count; i++) {
    while (at < csv.len && (csv.data[at] < '0' || csv.data[at] > '9')) at++;
    if (at >= csv.len) return false;
    u32 v = 0;
    for (; at < csv.len && csv.data[at] >= '0' && csv.data[at] <= '9'; at++) v = v * 10u + (u32)(csv.data[at] - '0');
    map->tiles[i] = v;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Moving through it

// One axis: how far the box [lo, hi] along it gets towards lo + d, given the tiles its other side [c0, c1] covers.
// Works in tile units relative to the origin.
static f32 ek_tile_sweep(const ek_tilemap_t *map, bool vertical, f32 lo, f32 hi, f32 c0, f32 c1, f32 d, bool drop, bool *stopped) {
  const f32 skin = 1.0f / 1024.0f; // resting against a tile isn't being in it
  s32 a = ek_tile_floor(c0 + skin), b = ek_tile_floor(c1 - skin);
  s32 limit = (s32)EK_MIN(vertical ? map->height : map->width, 1u << 30);
  s32 across = (s32)EK_MIN(vertical ? map->width : map->height, 1u << 30);
  a = EK_MAX(a, 0);
  b = EK_MIN(b, across - 1);
  bool up = d > 0.0f;
  // Tiles strictly ahead of the leading edge, nearest first.
  s32 i = up ? ek_tile_floor(hi - skin) + 1 : ek_tile_floor(lo + skin) - 1;
  s32 end = up ? ek_tile_floor(hi + d - skin * 0.5f) : ek_tile_floor(lo + d + skin * 0.5f);
  i = up ? EK_MAX(i, 0) : EK_MIN(i, limit - 1);
  end = up ? EK_MIN(end, limit - 1) : EK_MAX(end, 0);
  for (; up ? i <= end : i >= end; i += up ? 1 : -1) {
    for (s32 k = a; k <= b; k++) {
      ek_tile_kind_t kind = vertical ? ek_tilemap_kind(map, k, i) : ek_tilemap_kind(map, i, k);
      if (kind == EK_TILE_SOLID || (kind == EK_TILE_ONE_WAY && vertical && up && !drop)) {
        *stopped = true;
        return up ? EK_MAX((f32)i - hi, 0.0f) : EK_MIN((f32)(i + 1) - lo, 0.0f);
      }
    }
  }
  return d;
}

ek_tile_move_t ek_tilemap_move(const ek_tilemap_t *map, ek_rect_t box, ek_vec2_t delta, bool drop) {
  ek_tile_move_t out = { .box = box };
  f32 s = ek_tilemap_size(map);
  f32 x = (box.x - map->origin.x) / s, y = (box.y - map->origin.y) / s, w = box.width / s, h = box.height / s;
  if (delta.x != 0.0f) {
    bool hit = false;
    f32 moved = ek_tile_sweep(map, false, x, x + w, y, y + h, delta.x / s, drop, &hit);
    x += moved;
    // A free move keeps the caller's numbers: no rounding through tile units.
    out.box.x = hit ? map->origin.x + x * s : box.x + delta.x;
    out.right = hit && delta.x > 0.0f;
    out.left = hit && delta.x < 0.0f;
  }
  if (delta.y != 0.0f) {
    bool hit = false;
    f32 moved = ek_tile_sweep(map, true, y, y + h, x, x + w, delta.y / s, drop, &hit);
    out.box.y = hit ? map->origin.y + (y + moved) * s : box.y + delta.y;
    out.floor = hit && delta.y > 0.0f;
    out.ceiling = hit && delta.y < 0.0f;
  }
  return out;
}

ek_tile_hit_t ek_tilemap_raycast(const ek_tilemap_t *map, ek_vec2_t from, ek_vec2_t delta) {
  ek_tile_hit_t hit = { .t = 1.0f, .point = { from.x + delta.x, from.y + delta.y } };
  f32 s = ek_tilemap_size(map);
  f32 px = (from.x - map->origin.x) / s, py = (from.y - map->origin.y) / s, dx = delta.x / s, dy = delta.y / s;
  // Clip to the map first, so a long ray walks only its tiles.
  f32 t0 = 0.0f, t1 = 1.0f;
  const f32 p[2] = { px, py }, d[2] = { dx, dy }, size[2] = { (f32)map->width, (f32)map->height };
  s32 axis = -1;
  for (s32 k = 0; k < 2; k++) {
    if (d[k] == 0.0f) {
      if (p[k] < 0.0f || p[k] >= size[k]) return hit;
      continue;
    }
    f32 in = ((d[k] > 0.0f ? 0.0f : size[k]) - p[k]) / d[k], out = ((d[k] > 0.0f ? size[k] : 0.0f) - p[k]) / d[k];
    if (in > t0) {
      t0 = in;
      axis = k;
    }
    t1 = EK_MIN(t1, out);
  }
  if (!(t0 <= t1)) return hit;
  s32 x = EK_CLAMP(ek_tile_floor(px + dx * t0), 0, (s32)map->width - 1), y = EK_CLAMP(ek_tile_floor(py + dy * t0), 0, (s32)map->height - 1);
  s32 sx = dx > 0.0f ? 1 : -1, sy = dy > 0.0f ? 1 : -1;
  f32 t = t0;
  while (ek_tilemap_inside(map, x, y)) {
    if (ek_tilemap_kind(map, x, y) == EK_TILE_SOLID) {
      hit = (ek_tile_hit_t){ .hit = true, .x = x, .y = y, .t = t, .point = { from.x + delta.x * t, from.y + delta.y * t },
                             .normal = { axis == 0 ? (f32)-sx : 0.0f, axis == 1 ? (f32)-sy : 0.0f } };
      return hit;
    }
    f32 tx = dx != 0.0f ? ((f32)(x + (sx > 0)) - px) / dx : 2.0f, ty = dy != 0.0f ? ((f32)(y + (sy > 0)) - py) / dy : 2.0f;
    axis = tx < ty ? 0 : 1;
    t = EK_MAX(EK_MIN(tx, ty), t);
    if (t > t1) break;
    if (axis == 0) x += sx;
    else y += sy;
  }
  return hit;
}

// ---------------------------------------------------------------------------
// Autotiling

static bool ek_autotile_same(const u8 *terrain, u32 width, u32 height, s32 x, s32 y, u8 what, bool edge_same) {
  if (x < 0 || y < 0 || (u32)x >= width || (u32)y >= height) return edge_same;
  return terrain[(u64)(u32)y * width + (u32)x] == what;
}

// All eight neighbours, from up, clockwise; a corner only between two sides.
static u32 ek_autotile_mask(const u8 *terrain, u32 width, u32 height, s32 x, s32 y, bool edge_same) {
  static const s8 dx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 }, dy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
  if (x < 0 || y < 0 || (u32)x >= width || (u32)y >= height) return 0;
  u8 what = terrain[(u64)(u32)y * width + (u32)x];
  u32 mask = 0;
  for (u32 i = 0; i < 8; i++) mask |= (u32)ek_autotile_same(terrain, width, height, x + dx[i], y + dy[i], what, edge_same) << i;
  for (u32 i = 1; i < 8; i += 2) {
    if (!(mask >> (i - 1u) & 1u) || !(mask >> ((i + 1u) & 7u) & 1u)) mask &= ~(1u << i);
  }
  return mask;
}

u32 ek_autotile_edges(const u8 *terrain, u32 width, u32 height, s32 x, s32 y, bool edge_same) {
  u32 m = ek_autotile_mask(terrain, width, height, x, y, edge_same);
  return (m & 1u) | (m >> 1 & 2u) | (m >> 2 & 4u) | (m >> 3 & 8u);
}

static bool ek_autotile_blob_valid(u32 mask) {
  for (u32 i = 1; i < 8; i += 2) {
    if ((mask >> i & 1u) && (!(mask >> (i - 1u) & 1u) || !(mask >> ((i + 1u) & 7u) & 1u))) return false;
  }
  return true;
}

u32 ek_autotile_blob_mask(u32 piece) {
  for (u32 mask = 0; mask < 256u; mask++) {
    if (ek_autotile_blob_valid(mask) && !piece--) return mask;
  }
  return 0;
}

u32 ek_autotile_blob(const u8 *terrain, u32 width, u32 height, s32 x, s32 y, bool edge_same) {
  u32 mask = ek_autotile_mask(terrain, width, height, x, y, edge_same), piece = 0;
  for (u32 m = 0; m < mask; m++) piece += ek_autotile_blob_valid(m);
  return piece;
}
