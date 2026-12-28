#ifndef EK_SURFEL_H
#define EK_SURFEL_H

#include "base/ek_base.h"
#include "base/ek_math.h"
#include "base/ek_arena.h"

// Triangles to surfels: flat discs on a grid, one per cell of `spacing` the
// surface passes through (and per side: a cell's samples split by the axis
// their normal leans on most, so the two faces of a thin wall stay apart).
// Every triangle is sampled at the centres of a regular subdivision fine
// enough for a few samples a cell; the samples are sorted by cell and
// averaged there (position, normal, colour in linear light, alpha). Pure:
// no GPU. On lane 0 the sampling and the averaging go across lanes
// (ek_lane_assist); every sample lands at an offset fixed by its triangle,
// so the result is the same bits on any lane count.

// A surfel as the renderer takes it (ek_render_splats_create): 24 bytes.
typedef struct {
  f32 position[3];
  f32 radius; // the disc's
  u32 normal; // octahedral, two snorm16 (ek_mesh_oct_encode)
  u32 color;  // ek_color_t bytes: sRGB, straight alpha
} ek_surfel_t;

_Static_assert(sizeof(ek_surfel_t) == 24, "a surfel is 24 bytes");

// One part of a model: triangles, where they stand, and their colour (base
// factor times texture times vertex colour, as glTF draws them).
typedef struct {
  const ek_mesh_vertex_t *vertices;
  u32 vertex_count;
  const u32 *indices; // three a triangle, in range
  u32 index_count;
  ek_mat4_t transform;
  f32 color[4];       // linear, straight alpha
  const u8 *texture;  // RGBA8, sRGB; NULL: none
  u32 texture_width, texture_height;
  bool texture_clamp; // else repeat
  bool opaque;        // alpha taken as 1 (glTF's OPAQUE materials)
} ek_surfel_part_t;

#define EK_SURFEL_MAX_SAMPLES (1u << 24) // past this the spacing is too fine for the model: an error

typedef struct {
  ek_surfel_t *surfels; // in the arena; sorted by cell
  u64 count;
  u64 samples;          // the triangles' samples that made them
} ek_surfels_t;

// spacing: the grid's cell size, in the parts' world units. The surfels'
// radius is spacing * 0.7 (a disc that covers its cell's square). Cells whose
// mean alpha is below 1/2 are left out (cut-out leaves, glass).
// EK_ERR_INVALID_ARGUMENT for a spacing that isn't positive,
// EK_ERR_UNSUPPORTED when the samples pass EK_SURFEL_MAX_SAMPLES,
// EK_ERR_OUT_OF_MEMORY when the arena can't hold them.
ek_err_t ek_surfelize(ek_arena_t *arena, const ek_surfel_part_t *parts, u32 part_count, f32 spacing, ek_surfels_t *out);

#endif
