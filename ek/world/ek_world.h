#ifndef EK_WORLD_H
#define EK_WORLD_H

#include "base/ek_reflect.h"

// A world: entities made of components, stored so that going over many of them is going over arrays. For games with
// many kinds of things that share parts; a small game is as well off with its own arrays of structs, and nothing in the
// engine needs a world.
//
//   typedef struct { ek_vec2_t at; } place_t;      EK_REFLECT(place_t, EK_FIELD(ek_vec2_t, at));
//   typedef struct { ek_vec2_t speed; } moving_t;  EK_REFLECT(moving_t, EK_FIELD(ek_vec2_t, speed));
//
//   #define COMPONENTS(C, TAG) C(place_t) C(moving_t) TAG(frozen)
//   EK_COMPONENTS(game_components, COMPONENTS);
//
//   ek_world_t *w = ek_world_create(&(ek_world_desc_t){ .components = game_components() });
//   ek_entity_t ball = ek_world_spawn(w, EK_C(place_t, { 10, 20 }), EK_C(moving_t, { 50, 0 }));
//   ek_world_apply(w);
//
//   ek_query_t q = { .with = { EK_ID(place_t), EK_ID(moving_t) }, .without = { EK_ID(frozen) } };
//   for (ek_rows_t r = ek_world_rows(w, q); ek_rows_next(&r);) {
//     place_t *place = ek_rows_write(&r, place_t);
//     const moving_t *moving = ek_rows_read(&r, moving_t);
//     for (u32 i = 0; i < r.count; i++) place[i].at.x += moving[i].speed.x * dt;
//   }
//
// Entities with the same components share a table, kept in chunks of EK_WORLD_CHUNK_BYTES: one array per component. A
// system is a function that goes over rows; run it on every lane with ek_world_run. Systems run in the order you call them.
//
// One rule about changes: they happen at ek_world_apply. Adding, removing, despawning and giving parents only write down
// what to do; until then nothing moves, so loops are safe and every pointer from the world stays good. A spawned entity
// can be read and written at once, and queries find it from the next apply. Call it where the frame has a seam: after
// the systems that spawn and despawn, before those that should see it.

typedef struct {
  u32 index, gen; // {0}: no entity
} ek_entity_t;
EK_REFLECT(ek_entity_t, EK_FIELD(u32, index), EK_FIELD(u32, gen));

static inline bool ek_entity_same(ek_entity_t a, ek_entity_t b) { return a.index == b.index && a.gen == b.gen; }

// ---------------------------------------------------------------------------
// Components: structs described with EK_REFLECT, and tags (no data). Listed once, all of them together:
//
//   #define COMPONENTS(C, TAG) C(place_t) C(moving_t) TAG(frozen)
//   EK_COMPONENTS(game_components, COMPONENTS);
//
// That makes their ids, EK_ID(place_t), and the function game_components. An entity kept in a component
// (EK_FIELD(ek_entity_t, target)) follows along when entities are cloned or loaded; one in a raw field doesn't.
// Small components do best: a system then only loads what it uses.

#define EK_WORLD_COMPONENTS 256u // ids below this; 0 is none

typedef struct {
  const c8 *name;
  ek_type_fn *type_fn; // NULL: a tag
} ek_component_t;

typedef struct {
  const ek_component_t *items; // id 1 is items[0]
  u32 count;
} ek_components_t;

#define EK_ID(T) ek_id_##T
#define EK_COMPONENTS_ID(T) ek_id_##T,
#define EK_COMPONENTS_ITEM(T) { .name = #T, .type_fn = ek_type_of_##T },
#define EK_COMPONENTS_TAG(T) { .name = #T },
#define EK_COMPONENTS(name_, LIST)                                                                              \
  enum { ek_id_none_of_##name_, LIST(EK_COMPONENTS_ID, EK_COMPONENTS_ID) };                                     \
  static inline ek_components_t name_(void) {                                                                   \
    static const ek_component_t items[] = { LIST(EK_COMPONENTS_ITEM, EK_COMPONENTS_TAG) };                      \
    return (ek_components_t){ items, (u32)EK_ARRAY_COUNT(items) };                                              \
  }                                                                                                             \
  struct ek_components_##name_

// A component and its value, to spawn with: EK_C(place_t, { 10, 20 }), EK_C(place_t, .at = p), EK_C(place_t) for zero.
typedef struct {
  u32 id, size;
  const void *value; // NULL: zero
} ek_component_value_t;
#define EK_C(T, ...) { EK_ID(T), (u32)sizeof(T), &(T){ __VA_ARGS__ } }
#define EK_C_FROM(T, pointer) { EK_ID(T), (u32)sizeof(T), (1 ? (pointer) : (const T *)0) }
#define EK_TAG(T) { .id = EK_ID(T) }

// ---------------------------------------------------------------------------
// The world. Lane 0 creates, applies and destroys; see each part for what other lanes may do.

typedef struct ek_world ek_world_t;

typedef struct {
  ek_components_t components;
  u32 max_entities; // 0: 65536
  u64 max_bytes;    // for components; 0: 1 GB. Address space where there is plenty, memory only as it is used
} ek_world_desc_t;

ek_world_t *ek_world_create(const ek_world_desc_t *desc); // NULL (logged): no memory
void        ek_world_destroy(ek_world_t *w);

typedef struct {
  u32 entities, tables, chunks, queries;
  u64 bytes; // in chunks that hold rows
} ek_world_info_t;
ek_world_info_t ek_world_info(const ek_world_t *w);

// ---------------------------------------------------------------------------
// Entities

// ek_world_spawn(w, EK_C(place_t, { 10, 20 }), EK_TAG(frozen)). On lane 0 the entity is there at once, for everything but
// queries. From an assist or ek_world_run its id stands for the entity that ek_world_apply will make: use it only for
// changes made by the same item (ek_world_add(..), a parent, a field of a component you add).
#define ek_world_spawn(w, ...)                                                                                  \
  ek_world_spawn_pro((w), (const ek_component_value_t[]){ __VA_ARGS__ },                                        \
                     (u32)(sizeof((const ek_component_value_t[]){ __VA_ARGS__ }) / sizeof(ek_component_value_t)))
ek_entity_t ek_world_spawn_pro(ek_world_t *w, const ek_component_value_t *values, u32 count);
bool        ek_world_alive(const ek_world_t *w, ek_entity_t e);

// These happen at the next ek_world_apply, in the order they were asked for, whichever lane asked. For an entity that is gone by
// then, nothing happens.
void ek_world_despawn(ek_world_t *w, ek_entity_t e); // and its children
#define ek_world_add(w, e, T, ...) ek_world_add_pro((w), (e), (ek_component_value_t)EK_C(T, __VA_ARGS__)) // or replace
#define ek_world_add_from(w, e, T, pointer) ek_world_add_pro((w), (e), (ek_component_value_t)EK_C_FROM(T, pointer))
#define ek_world_add_tag(w, e, T) ek_world_add_pro((w), (e), (ek_component_value_t)EK_TAG(T))
#define ek_world_remove(w, e, T) ek_world_remove_id((w), (e), EK_ID(T))
void ek_world_add_pro(ek_world_t *w, ek_entity_t e, ek_component_value_t value);
void ek_world_remove_id(ek_world_t *w, ek_entity_t e, u32 id);

// Everything asked for since the last one happens now. Lane 0, outside loops over rows: pointers and rows from before are stale.
void ek_world_apply(ek_world_t *w);

// One entity's component; NULL when it hasn't got it or is gone. Good until the next ek_world_apply. ek_world_get is for writing
// (the change is seen, see ek_rows_changed), ek_world_read for looking. From many lanes: don't write what another one uses.
#define ek_world_get(w, e, T) ((T *)ek_world_get_pro((w), (e), EK_ID(T), (u32)sizeof(T)))
#define ek_world_read(w, e, T) ((const T *)ek_world_read_pro((w), (e), EK_ID(T), (u32)sizeof(T)))
#define ek_world_has(w, e, T) ek_world_has_id((w), (e), EK_ID(T))
void       *ek_world_get_pro(ek_world_t *w, ek_entity_t e, u32 id, u32 size);
const void *ek_world_read_pro(const ek_world_t *w, ek_entity_t e, u32 id, u32 size);
bool        ek_world_has_id(const ek_world_t *w, ek_entity_t e, u32 id);

// ---------------------------------------------------------------------------
// Queries: the entities with all of these and none of those. A value to write where it is used: the world
// remembers which tables it matches.

typedef struct {
  u8 with[16], without[8]; // EK_ID(..); 0 ends a list
} ek_query_t;

// A run of entities whose components lie in arrays: a chunk's.
typedef struct {
  u32 count;
  const ek_entity_t *entities;
  // The world's:
  ek_world_t *world;
  u8 *chunk;
  const u16 *offsets;
  u32 query, table, table_next, chunk_next, first, left;
} ek_rows_t;

// From any lane. Rows come in an order that is the same on every run, and otherwise anyhow.
ek_rows_t ek_world_rows(ek_world_t *w, ek_query_t q);
bool      ek_rows_next(ek_rows_t *r);
u32       ek_world_count(ek_world_t *w, ek_query_t q);

// The rows' component, an array of r->count; NULL when they haven't got it (it wasn't in .with).
#define ek_rows_write(r, T) ((T *)ek_rows_write_pro((r), EK_ID(T), (u32)sizeof(T)))
#define ek_rows_read(r, T) ((const T *)ek_rows_read_pro((r), EK_ID(T), (u32)sizeof(T)))
#define ek_rows_has(r, T) ek_rows_has_id((r), EK_ID(T))
void       *ek_rows_write_pro(ek_rows_t *r, u32 id, u32 size);
const void *ek_rows_read_pro(const ek_rows_t *r, u32 id, u32 size);
bool        ek_rows_has_id(const ek_rows_t *r, u32 id);

// The same on every lane: fn gets one run of rows at a time and may write them, and read whatever no lane writes. Lane 0
// calls it and it returns when all are done; from anywhere else, it runs there and then. The changes fn asks for come
// out the same on any number of lanes.
typedef void ek_rows_fn_t(void *ctx, ek_rows_t *rows);
void ek_world_run(ek_world_t *w, ek_query_t q, ek_rows_fn_t *fn, void *ctx);

// Many at once, all with these values; the rows are the new entities, to fill in:
//   for (ek_rows_t r = ek_world_spawn_many(w, 10000, EK_C(place_t)); ek_rows_next(&r);) { .. ek_rows_write(&r, place_t) .. }
// Lane 0.
#define ek_world_spawn_many(w, n, ...)                                                                          \
  ek_world_spawn_many_pro((w), (n), (const ek_component_value_t[]){ __VA_ARGS__ },                              \
                          (u32)(sizeof((const ek_component_value_t[]){ __VA_ARGS__ }) / sizeof(ek_component_value_t)))
ek_rows_t ek_world_spawn_many_pro(ek_world_t *w, u32 n, const ek_component_value_t *values, u32 count);

// What changed: take a mark, and later ask whether any of these rows' T was taken for writing since (or arrived in
// this chunk). It is kept per chunk, so "yes" can mean a neighbour; "no" is certain. Mark 0 is before everything.
u32 ek_world_mark(ek_world_t *w); // lane 0
#define ek_rows_changed(r, T, mark) ek_rows_changed_id((r), EK_ID(T), (mark))
bool ek_rows_changed_id(const ek_rows_t *r, u32 id, u32 mark);

// ---------------------------------------------------------------------------
// Copies. Lane 0; changes asked for and not applied yet are not in them.

// A copy of e and its children, from this world or another with the same components (one that holds prefabs: apply it
// once after filling it). Entities in components that are copied along point to the copies; others stay as they are,
// or become {0} coming from another world. Like a spawn it can be written at once, and has no parent. {0}: e is gone.
ek_entity_t ek_world_clone(ek_world_t *w, const ek_world_t *from, ek_entity_t e);

void ek_world_clear(ek_world_t *w); // everything goes, at once

// All of it as one block in arena, and back: for undo, rollback and looking back in time, in this run of the program and into any
// world with the same components. Entities keep their ids, and what runs after a restore comes out as it did the
// first time. Call ek_world_apply first, and expect rows and pointers from before a restore to be stale. A restore
// counts as a change to everything.
sp_mem_slice_t ek_world_snapshot(ek_arena_t *arena, ek_world_t *w);
void           ek_world_restore(ek_world_t *w, sp_mem_slice_t snapshot);

// The same as a file that later builds read (ek_reflect_save): components and their fields are matched by name, what
// the program no longer has is skipped. Entities keep their ids; raw fields come back zero. Empty (logged): over 256 MB.
sp_mem_slice_t ek_world_save(ek_arena_t *arena, ek_world_t *w, u32 version);
// Replaces everything in w. On an error (bytes that aren't a world, or one too big for w) it stays as it was.
ek_err_t ek_world_load(ek_world_t *w, sp_mem_slice_t bytes, u32 *version); // version may be NULL

// ---------------------------------------------------------------------------
// Parents: despawning one takes its children along. Links beside the tables, so children of many parents share a table.

void        ek_world_set_parent(ek_world_t *w, ek_entity_t child, ek_entity_t parent); // {0}: none. At the next apply
ek_entity_t ek_world_parent(const ek_world_t *w, ek_entity_t e);
// for (ek_entity_t c = ek_world_first_child(w, e); c.index; c = ek_world_next_child(w, c)), in the order they came
ek_entity_t ek_world_first_child(const ek_world_t *w, ek_entity_t parent);
ek_entity_t ek_world_next_child(const ek_world_t *w, ek_entity_t child);

// Where things are, in their parent's space, and what ek_world_place_all makes of it: where they are in the world. For entities
// with both of a pair; a parent without them counts as none. List them with your components:
//   C(ek_place_t) C(ek_placed_t)     3D
//   C(ek_place2d_t) C(ek_placed2d_t) 2D
typedef struct {
  ek_vec3_t pos;
  ek_quat_t turn;  // all zero: not turned
  ek_vec3_t scale; // all zero: 1
} ek_place_t;
EK_REFLECT(ek_place_t, EK_FIELD(ek_vec3_t, pos), EK_FIELD(ek_quat_t, turn), EK_FIELD(ek_vec3_t, scale));

typedef struct {
  ek_vec2_t pos;
  f32 degrees;     // clockwise, y down
  ek_vec2_t scale; // both zero: 1
} ek_place2d_t;
EK_REFLECT(ek_place2d_t, EK_FIELD(ek_vec2_t, pos), EK_FIELD(f32, degrees), EK_FIELD(ek_vec2_t, scale));

typedef struct {
  ek_mat4_t m; // as ek_draw_mesh takes it
} ek_placed_t;
EK_REFLECT(ek_placed_t, EK_FIELD_RAW(m)); // raw: worked out again, not saved

typedef struct {
  ek_affine_t m; // ek_affine_apply(&m, p): a point of the entity's, in the world
} ek_placed2d_t;
EK_REFLECT(ek_placed2d_t, EK_FIELD_RAW(m));

// Lane 0, spread over all of them; after the systems that move things, before those that draw. What didn't move costs
// next to nothing: take ek_place_t with ek_rows_write only to change it.
#define ek_world_place_all(w) ek_world_place_all_pro((w), EK_ID(ek_place_t), EK_ID(ek_placed_t), false)
#define ek_world_place_all_2d(w) ek_world_place_all_pro((w), EK_ID(ek_place2d_t), EK_ID(ek_placed2d_t), true)
void ek_world_place_all_pro(ek_world_t *w, u32 place, u32 placed, bool flat);

#endif
