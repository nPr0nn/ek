#ifndef EK_PARTICLES_H
#define EK_PARTICLES_H

#include "base/ek_math.h"
#include "base/ek_arena.h"
#include "base/ek_random.h"
#include "base/ek_lane.h"

// Particles on the CPU, in 2D (z left 0) and 3D: sparks, dust, smoke, rain.
// Pure, deterministic (a particle's look comes from its number and the seed),
// and wide: a big system updates and draws on every lane. A system is a fixed
// number of particles that share one ek_emitter_t; when it is full, new ones
// don't start. For hundreds of thousands, game compute (ek_compute_*).
//
//   s->sparks = ek_particles_make(ek_arena(e), 2000, 1);
//   ek_particles_emit(&s->sparks, &spark, at, 30);              // a burst, or
//   ek_particles_stream(&s->fire, &flame, at, dt);              // emitter.rate a second
//   ek_particles_update(&s->sparks, &spark, dt);
//   ek_draw_particles(e, &s->sparks, &spark, (ek_texture_t){0}, NULL); // ek.h; _3d inside a 3D view

typedef struct { f32 min, max; } ek_span_t; // a random value between them (max under min counts as min)

// How particles start, live and look. Zeroed fields are the defaults.
typedef struct {
  f32 rate;            // a second, for ek_particles_stream
  ek_span_t life;      // seconds; both 0: 1
  ek_span_t speed;     // units a second
  ek_vec3_t direction; // where they go; zero: every way
  f32 spread;          // degrees across the cone round direction (360: every way)
  bool flat;           // stay in the XY plane (2D)
  ek_vec3_t box;       // they start anywhere in a box this big round the point
  ek_vec3_t velocity;  // added to every start (a moving emitter's)
  ek_vec3_t gravity;   // units a second, a second
  f32 drag;            // the share of speed lost a second (1: about 63%)
  ek_span_t size;      // units across; both 0: 1
  f32 size_end;        // the size at death as a share of its start; 0: 0 (shrinks away), 1: stays
  ek_span_t spin;      // degrees a second
  bool turned;         // starts at a random angle
  ek_color_t color, color_end; // over its life; color all zero: white; color_end all zero: color, faded out
  f32 fade_in;         // the share of its life it takes to appear
  u32 frames;          // draws cells 0 to frames - 1 of a sheet over its life; 0: the whole texture
} ek_emitter_t;

typedef struct {
  ek_vec3_t position, velocity;
  f32 age, life;   // seconds
  f32 size, angle, spin; // degrees
  u32 id;
} ek_particle_t;

typedef struct {
  ek_particle_t *items; // the living, oldest first
  u32 count, capacity;
  u32 seed, born;       // born: how many ever started
  f32 owed;             // the stream's fraction of a particle
} ek_particles_t;

ek_particles_t ek_particles_make(ek_arena_t *arena, u32 capacity, u32 seed);
// count of them at once; returns how many had room.
u32  ek_particles_emit(ek_particles_t *p, const ek_emitter_t *how, ek_vec3_t at, u32 count);
void ek_particles_stream(ek_particles_t *p, const ek_emitter_t *how, ek_vec3_t at, f32 dt);
// Moves them and drops the dead. On lane 0 a big system uses every lane.
void ek_particles_update(ek_particles_t *p, const ek_emitter_t *how, f32 dt);
void ek_particles_clear(ek_particles_t *p);

// What one looks like now, for drawing it yourself.
f32        ek_particle_size(const ek_particle_t *q, const ek_emitter_t *how);
ek_color_t ek_particle_color(const ek_particle_t *q, const ek_emitter_t *how);
u32        ek_particle_frame(const ek_particle_t *q, const ek_emitter_t *how);

// A trail: where something has been, for a ribbon behind it (swords, comets,
// smoke tendrils). ek_draw_trail (ek.h) draws it.
#define EK_TRAIL_POINTS 64u
typedef struct {
  ek_vec3_t points[EK_TRAIL_POINTS];
  f32 ages[EK_TRAIL_POINTS]; // seconds
  u32 first, count;          // a ring; first: the oldest
} ek_trail_t;

// Once a frame: ages the trail, drops what is older than life seconds, and adds the point when it is spacing or
// more from the last one (a full trail drops its oldest). Point i, from the oldest: ek_trail_point.
void      ek_trail_update(ek_trail_t *t, ek_vec3_t at, f32 spacing, f32 life, f32 dt);
void      ek_trail_clear(ek_trail_t *t); // before a teleport
ek_vec3_t ek_trail_point(const ek_trail_t *t, u32 i, f32 *age);

#endif
