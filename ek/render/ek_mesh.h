#ifndef EK_MESH_H
#define EK_MESH_H

#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_math.h"

// Mesh geometry on the CPU (pure: no GPU, builds with the base layer): what
// the procedural shapes build and ek_render_mesh_create takes. Triangles
// wind counter-clockwise seen from their front (outside, for closed shapes);
// right-handed, +Y up (ek_math.h's conventions).

typedef struct {
  const ek_vec3_t *positions;
  const ek_vec3_t *normals; // NULL: smooth normals from the triangles (area-weighted)
  const ek_vec2_t *uvs;     // NULL: all 0. (0, 0) is the texture's top left (glTF's)
  const ek_color_t *colors; // NULL: white (sRGB, straight alpha)
  // Unit, along +u, w = 1 or -1: the bitangent is cross(normal, tangent) * w,
  // pointing up the texture (glTF's). NULL: made from the uvs.
  const ek_vec4_t *tangents;
  u32 vertex_count;
  const u32 *indices;       // NULL: the vertices taken three at a time
  u32 index_count;
} ek_mesh_data_t;

// Packed vertices (ek_mesh_vertex_t, 32 bytes) live in base/ek_math.h.

// The unit vector n as two snorm16 (octahedral mapping): within 1e-4 of n
// back out.
u32       ek_mesh_oct_encode(ek_vec3_t n);
ek_vec3_t ek_mesh_oct_decode(u32 packed);
// Tangents: octahedral with w in the lowest bit.
u32       ek_mesh_tangent_encode(ek_vec4_t t);
ek_vec4_t ek_mesh_tangent_decode(u32 packed);

// Checks a mesh: counts, indices in range, a multiple of three. False and a
// log line naming what is wrong.
bool ek_mesh_data_check(const ek_mesh_data_t *data);
// out: vertex_count vertices. normals: data's, or those of
// ek_mesh_smooth_normals (scratch is used for them).
void ek_mesh_pack(const ek_mesh_data_t *data, ek_mesh_vertex_t *out);
ek_aabb_t ek_mesh_data_bounds(const ek_mesh_data_t *data);
// Area-weighted vertex normals over the triangles (unit; +Y where a vertex
// has no area). out: vertex_count.
void ek_mesh_smooth_normals(const ek_mesh_data_t *data, ek_vec3_t *out);
// Per-vertex tangents from the triangles' uvs (Lengyel's method: summed over
// the triangles, made perpendicular to normals); vertices without uv change
// get any tangent perpendicular to their normal. out: vertex_count.
void ek_mesh_tangents(const ek_mesh_data_t *data, const ek_vec3_t *normals, ek_vec4_t *out);

// Procedural shapes, centred on the origin (round ones about the Y axis),
// with normals and uvs, in arena. Detail arguments below their minimum take
// it (0: the default).
ek_mesh_data_t ek_mesh_gen_triangle(ek_arena_t *arena, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c);
// In the XZ plane facing +Y, split into x by z quads (min 1, default 1).
ek_mesh_data_t ek_mesh_gen_plane(ek_arena_t *arena, f32 width, f32 depth, u32 x_divisions, u32 z_divisions);
ek_mesh_data_t ek_mesh_gen_cube(ek_arena_t *arena, f32 width, f32 height, f32 depth);
// A UV sphere: rings (min 2, default 16) from pole to pole, slices (min 3, default 32) around.
ek_mesh_data_t ek_mesh_gen_sphere(ek_arena_t *arena, f32 radius, u32 rings, u32 slices);
// A flat n-gon in the XZ plane facing +Y: sides min 3, default 32.
ek_mesh_data_t ek_mesh_gen_disk(ek_arena_t *arena, f32 radius, u32 sides);
// Capped, from y = -height/2 to height/2; slices min 3, default 32.
ek_mesh_data_t ek_mesh_gen_cylinder(ek_arena_t *arena, f32 radius, f32 height, u32 slices);
// Base at y = -height/2, apex at height/2; slices min 3, default 32.
ek_mesh_data_t ek_mesh_gen_cone(ek_arena_t *arena, f32 radius, f32 height, u32 slices);
// Around the Y axis: radius to the tube's centre, tube_radius; rings (min 3,
// default 32) around the axis, sides (min 3, default 16) around the tube.
ek_mesh_data_t ek_mesh_gen_torus(ek_arena_t *arena, f32 radius, f32 tube_radius, u32 rings, u32 sides);
// A cylinder of height (the straight part) with hemispheres on its ends:
// total height + 2 radius. rings per hemisphere (min 2, default 8), slices
// (min 3, default 32).
ek_mesh_data_t ek_mesh_gen_capsule(ek_arena_t *arena, f32 radius, f32 height, u32 rings, u32 slices);

// 2D <-> 3D conversion & 3D mesh morphing (pure L2, no GPU/vector includes).
//
// Builds a flat (depth == 0, double-sided) or extruded (depth > 0, with side
// walls and front/back caps) 3D mesh in the XY plane from flattened 2D
// polygon contours (CCW outer contours, CW holes). Centred around (0, 0, 0),
// scaled by world_scale (world units per 2D unit); flip_y maps screen y-down
// to +Y up.
ek_mesh_data_t ek_mesh_from_polygons(ek_arena_t *arena, const ek_vec2_t *points, const u32 *contour_ends,
                                     u32 contour_count, f32 world_scale, f32 depth, bool flip_y);

// Projects a 3D mesh through mvp into viewport pixels (x right, y down) and
// extracts closed 2D silhouette/hull contour loops suitable for building an
// ek_shape_t (and morphing a 3D mesh into a 2D shape, text, or formula).
typedef struct {
  ek_vec2_t *points;
  u32 *loop_ends;
  u32 loop_count;
  u32 point_count;
} ek_mesh_projection_t;

ek_mesh_projection_t ek_mesh_project_2d(ek_arena_t *arena, const ek_mesh_data_t *mesh, ek_mat4_t mvp, ek_rect_t viewport);

// A morph between any two meshes (a torus and an extruded shape or formula),
// whatever their triangles and their holes: a closed surface at every moment
// (ek_mesh_morph.c says how), the meshes themselves at 0 and 1. Make it once
// (tens of milliseconds), evaluate it each frame into arrays of vertex_count
// positions and normals (t in 0..1). Texture coordinates don't survive it.
typedef struct {
  u32 tri_count;
  u32 vertex_count; // tri_count * 3: what ek_mesh_morph_eval always gives
  ek_aabb_t box_a, box_b;
  u32 cells[3], nodes[3];
  f32 *field_a, *field_b; // signed distances at the grid's nodes, in cells
  ek_vec3_t *pos_a, *norm_a, *pos_b, *norm_b; // the meshes, three vertices a triangle
  u32 count_a, count_b;
} ek_mesh_morph_t;

ek_mesh_morph_t ek_mesh_morph_make(ek_arena_t *arena, const ek_mesh_data_t *from, const ek_mesh_data_t *to);
ek_mesh_data_t  ek_mesh_morph_eval(const ek_mesh_morph_t *morph, f32 t, ek_vec3_t *out_pos, ek_vec3_t *out_norm);

#endif
