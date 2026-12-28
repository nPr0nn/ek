// Sample 34's holographic solver on the CPU (included by main.c): where hrc.bento's segments live in memory.
// hrc.bento says what they are; main.c's hrc_run dispatches a frame of it.

#define HRC_MAX_LEVELS 11u // segments of 1 to 1024 columns

// Must match hrc.bento's Params.
typedef struct {
  u32 grid[4];
  u32 seg[4];
  u32 mem[4];
  u32 arr[4];
  u32 light[4];
  u32 extra[4];
  f32 look[4];
} hrc_params_t;

_Static_assert(sizeof(hrc_params_t) == 7u * 16u, "hrc params: rows of 16 bytes");

// One axis's segments: level k is segments of 1 << k columns.
typedef struct {
  u32 columns, rows;          // rows: with the dark one
  u32 levels;                 // 0 to levels - 1: the longest is half the width (rounded up to a power of two)
  u32 blocks[HRC_MAX_LEVELS];
  u32 count[HRC_MAX_LEVELS];  // segments
  u32 kept[HRC_MAX_LEVELS];   // first u32x2s (from level 1)
} hrc_axis_t;

typedef struct {
  u32 w, h, px;        // cells, px a cell
  hrc_axis_t axis[2];  // along x, along y
  u32 scratch[2];      // two levels' arrivals, or their second ends on the way up, in turn
  u32 size;
} hrc_layout_t;

static hrc_layout_t hrc_layout(u32 px) {
  hrc_layout_t l = { .px = px, .w = (RC_W + px - 1u) / px, .h = (RC_H + px - 1u) / px };
  u32 most = 0, end = 0, cells = l.w * l.h * 2u; // half a crossing, straight and diagonal
  for (u32 a = 0; a < 2; a++) {
    hrc_axis_t *x = &l.axis[a];
    x->columns = a ? l.h : l.w;
    x->rows = (a ? l.w : l.h) + 1u;
    while ((2u << x->levels) < x->columns) x->levels++;
    x->levels++;
    u32 at = 0;
    for (u32 k = 0; k < x->levels; k++) {
      u32 len = 1u << k;
      x->blocks[k] = (x->columns + len - 1u) / len;
      x->count[k] = x->blocks[k] * (2u * len + 1u) * x->rows;
      most = EK_MAX(most, x->count[k]);
      if (k) x->kept[k] = at, at += x->count[k];
    }
    end = EK_MAX(end, at);
  }
  // The cells, the two scratch levels, then what either axis keeps (in the same place: they take turns).
  l.scratch[0] = cells;
  l.scratch[1] = cells + most;
  u32 first = cells + most * 2u;
  for (u32 a = 0; a < 2; a++) {
    for (u32 k = 1; k < l.axis[a].levels; k++) l.axis[a].kept[k] += first;
  }
  l.size = first + end;
  return l;
}
