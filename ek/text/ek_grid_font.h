#ifndef EK_GRID_FONT_H
#define EK_GRID_FONT_H

#include "base/ek_arena.h"

// Fonts drawn as text, on a grid of texels: a .grid file in a game's assets/ is cooked to TrueType fonts (ek/cook),
// loaded like any other. For pixel art games' own letters. Build time only: the engine doesn't include it.
//
//   # a comment
//   em 16                 texels: a font size of 16, 32 ... pixels shows each texel as whole pixels
//   ascent 13             rows above the baseline, and below it; between two lines there are `leading` more
//   descent 3
//   leading 2
//   space 4               how wide a space is
//   gap 2                 clear texels after a letter ...
//   tight 1 crtvy         ... and after these
//
//   top 6 a b             glyphs beside each other, down from that row; row 0 stands on the baseline, -1 hangs below it.
//   .####. ##....         A blank line ends them. A name that starts with a dot is a mark, not a letter
//   ....## ##....
//
//   mark .acute áé ae     letters made of others and a mark: over their middle, one row clear of what they are; a mark that
//                         hangs below the baseline stays where it is
//
// Halves: at one and a half times its size a texel would end between two pixels. A cut for that size has rows and columns of
// 2, 1, 2, 1 ... pixels instead, so what is two texels wide is always three pixels, and a stroke on an even row two. Fonts drawn
// with that in mind are crisp at every half.

// The TrueType file of the cut for `halves` / 2 pixels a texel (1 to 9; 2: the plain one). Its em is em * halves / 2
// pixels. Empty, and a log with the line, when the text isn't such a font. At most 512 glyphs, up to U+FFFF.
sp_mem_slice_t ek_grid_font_cook(ek_arena_t *arena, sp_str_t text, u32 halves);

#endif
