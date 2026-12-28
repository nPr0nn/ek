#ifndef EK_SPRITE_ANIM_H
#define EK_SPRITE_ANIM_H

#include "base/ek_math.h"

// Sprite sheets and the clips played from them. Pure: a sheet says where a
// cell is, a player says which cell a clip is at; drawing it is
// ek_draw_texture_rect with ek_sheet_cell's rectangle (or ek_draw_sprite).

// A grid of equal cells, numbered along the rows from the top left.
typedef struct {
  u32 cell_width, cell_height; // pixels
  u32 columns;
  u32 margin;  // pixels round the whole grid
  u32 spacing; // pixels between cells
} ek_sheet_t;

ek_rect_t ek_sheet_cell(const ek_sheet_t *sheet, u32 cell);

typedef enum {
  EK_CLIP_LOOP = 0,
  EK_CLIP_ONCE,      // stops on its last frame
  EK_CLIP_PING_PONG, // there and back; the ends show once
} ek_clip_mode_t;

// Frames first, first + 1, ... of a sheet, or any cells in any order.
typedef struct {
  u32 first, count;
  f32 fps;            // 0: 10
  ek_clip_mode_t mode;
  const u16 *cells;   // count cells, in place of first (a static table); NULL: none
  const f32 *seconds; // count durations, in place of fps; NULL: none
} ek_sprite_clip_t;

f32 ek_sprite_clip_length(const ek_sprite_clip_t *clip); // seconds once through (ping-pong: there and back)

// Plays the clips of a table, one at a time. Zeroed: at the start of clip 0.
typedef struct {
  u32 clip;    // index in the table
  f32 time;    // seconds into it
  f32 speed;   // 0 counts as 1; negative stands still
  u32 frame;   // 0 .. count - 1
  bool done;   // an EK_CLIP_ONCE reached its end
  u64 entered; // bit i: frame i started in the last update (footsteps, hits); frames past 63 aren't here
  bool started;
} ek_sprite_player_t;

// Switches to a clip; the one already playing goes on (restart: from its start).
void ek_sprite_player_play(ek_sprite_player_t *p, u32 clip, bool restart);
// Moves on by dt and returns the sheet cell to draw.
u32  ek_sprite_player_update(ek_sprite_player_t *p, const ek_sprite_clip_t *clips, u32 clip_count, f32 dt);
static inline bool ek_sprite_player_entered(const ek_sprite_player_t *p, u32 frame) { return frame < 64u && (p->entered >> frame & 1u); }

#endif
