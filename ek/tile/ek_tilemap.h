#ifndef EK_TILEMAP_H
#define EK_TILEMAP_H

#include "base/ek_math.h"
#include "base/ek_arena.h"

// Tilemaps: a grid of tile words, what is solid in it, and which edge tile
// fits a terrain (autotiling). Pure; ek_draw_tilemap (ek.h) draws the part a
// camera sees. y down, tile (0, 0) at the map's top left corner.
//
// A word is 0 (nothing) or the sheet's cell + 1, with the flips in the top
// three bits: the global tile ids of Tiled with firstgid 1, so its CSV data
// loads as it is.

#define EK_TILE_FLIP_X    0x80000000u
#define EK_TILE_FLIP_Y    0x40000000u
#define EK_TILE_TRANSPOSE 0x20000000u // rows and columns swapped, before the flips
#define EK_TILE_CELL_MASK 0x0FFFFFFFu // the cell + 1

static inline u32 ek_tile(u32 cell) { return (cell + 1u) & EK_TILE_CELL_MASK; }

typedef enum {
  EK_TILE_EMPTY = 0,
  EK_TILE_SOLID,
  EK_TILE_ONE_WAY, // stands on it, jumps up through it
} ek_tile_kind_t;

typedef struct {
  u32 *tiles;         // width * height words, row by row
  u32 width, height;  // tiles
  f32 tile_size;      // world units a side; 0: 16
  ek_vec2_t origin;   // the top left corner in the world
  const u8 *kinds;    // ek_tile_kind_t by cell; NULL: every tile is solid
  u32 kind_count;     // cells past it: EK_TILE_EMPTY
} ek_tilemap_t;

ek_tilemap_t ek_tilemap_make(ek_arena_t *arena, u32 width, u32 height, f32 tile_size);
// Outside the map: 0, and nothing is set.
u32            ek_tilemap_get(const ek_tilemap_t *map, s32 x, s32 y);
void           ek_tilemap_set(ek_tilemap_t *map, s32 x, s32 y, u32 tile);
ek_tile_kind_t ek_tilemap_kind(const ek_tilemap_t *map, s32 x, s32 y);
// The tile a world point is in (maybe outside the map), and a tile's rectangle in the world.
void           ek_tilemap_at(const ek_tilemap_t *map, ek_vec2_t point, s32 *x, s32 *y);
ek_rect_t      ek_tilemap_rect(const ek_tilemap_t *map, s32 x, s32 y);
// "1,2,0,3\n..." (Tiled's CSV) into the map, row by row; false when it holds fewer numbers than the map has tiles.
bool           ek_tilemap_read_csv(ek_tilemap_t *map, sp_str_t csv);

// Moves a box through the map, stopping at solid tiles: along x, then y, so it slides on walls. Any speed: nothing is
// jumped over. Outside the map is empty. A box that starts inside a tile can leave it.
typedef struct {
  ek_rect_t box; // where it ended
  bool left, right, ceiling, floor; // what stopped it
} ek_tile_move_t;
ek_tile_move_t ek_tilemap_move(const ek_tilemap_t *map, ek_rect_t box, ek_vec2_t delta, bool drop); // drop: falls through one-way tiles

// The first solid tile from a point along delta (line of sight, bullets).
typedef struct {
  bool hit;
  s32 x, y;         // the tile
  f32 t;            // 0..1 along delta
  ek_vec2_t point, normal;
} ek_tile_hit_t;
ek_tile_hit_t ek_tilemap_raycast(const ek_tilemap_t *map, ek_vec2_t from, ek_vec2_t delta);

// Autotiling: from a terrain grid (what each square is, 0: nothing), which
// piece of a tile set fits (x, y) by its neighbours of the same terrain.
// edges: 0..15, a bit per side: up 1, right 2, down 4, left 8. blob: 0..46, the
// 47-piece set with inner corners, pieces ordered by their neighbour mask
// (ek_autotile_blob_mask gives it back: bits from up, clockwise: up 1, up right
// 2, right 4, down right 8, down 16, down left 32, left 64, up left 128; a
// corner counts only between two sides). edge_same: the outside counts as the
// same terrain.
u32 ek_autotile_edges(const u8 *terrain, u32 width, u32 height, s32 x, s32 y, bool edge_same);
u32 ek_autotile_blob(const u8 *terrain, u32 width, u32 height, s32 x, s32 y, bool edge_same);
u32 ek_autotile_blob_mask(u32 piece);

#endif
