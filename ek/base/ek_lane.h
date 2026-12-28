#ifndef EK_LANE_H
#define EK_LANE_H

#include "base/ek_arena.h"

// Lanes: multi-core by default, after Ryan Fleury's "Multi-Core By Default".
// A lane group is N threads running the same code. Work is split across lanes
// (ek_lane_range), lanes meet at barriers (ek_lane_sync), and code that must
// run once narrows to one lane:
//
//   if (ek_lane_idx() == 0) { ... }
//   ek_lane_sync();
//
// Cheap work is duplicated across lanes rather than synchronised. A group of
// one lane makes every sync a no-op, so the same code runs single-threaded
// (the web, for now).
//
// Each thread finds its lane through one _Thread_local pointer, set when the
// lane starts: the one sanctioned exception to "no mutable globals".

#define EK_LANE_MAX 64u

typedef struct ek_lane_group ek_lane_group_t;

// One lane's own state.
typedef struct {
  ek_lane_group_t *group;
  u32 idx;
  ek_arena_t *scratch[2]; // two, so a callee's scratch never clobbers its caller's
  u64 scratch_floor[2];   // their empty positions
  u64 order;              // see ek_lane_order
} ek_lane_ctx_t;

// count lanes (clamped to 1..EK_LANE_MAX), each with its scratch arenas. The
// group lives in arena; ek_lane_group_destroy frees the scratch arenas.
ek_lane_group_t *ek_lane_group_create(ek_arena_t *arena, u32 count);
void             ek_lane_group_destroy(ek_lane_group_t *group);
ek_lane_ctx_t   *ek_lane_group_ctx(ek_lane_group_t *group, u32 idx);

// Makes the calling thread lane 0 of the group, starts lanes 1..count-1 on
// their own threads, and has each of them run fn(arg) as soon as every thread
// is up. A thread that fails to start shrinks the group to the lanes before
// it (and logs), so the group never waits for a lane that isn't there.
// Returns the lane count.
typedef void ek_lane_fn_t(void *arg);
u32  ek_lane_group_start(ek_lane_group_t *group, ek_lane_fn_t *fn, void *arg);
// Lane 0: waits for every other lane's fn to return, then leaves the group.
void ek_lane_group_join(ek_lane_group_t *group);

// Binds the calling thread to a lane without starting threads (lane 0 before
// ek_lane_group_start, tests). NULL unbinds.
void ek_lane_enter(ek_lane_ctx_t *ctx);

u32  ek_lane_idx(void);   // this lane's index in its group
u32  ek_lane_count(void); // lanes in the group
void ek_lane_sync(void);  // barrier for the whole group

typedef struct {
  u64 min, max; // [min, max)
} ek_range_t;

// This lane's even share of count items; shares differ by at most one.
ek_range_t ek_lane_range(u64 count);

// Every lane calls it; afterwards *value on every lane is src_lane's value.
// Syncs twice (once to publish, once so the slot can be reused).
void ek_lane_bcast_u64(u64 *value, u32 src_lane);

// Claims the next index from a shared counter, for work whose items vary in
// cost: while ((i = ek_lane_take(&next)) < count) { ... }. The counter must be
// zeroed before the lanes start taking (narrow, then sync).
u64 ek_lane_take(u64 *counter);

// One lane posts count items; lanes waiting at a barrier (ek_lane_sync) help
// run them, and the poster runs its share too. Returns when every item is
// done. For narrow code that has parallel work (physics task callbacks, game
// code on lane 0). One assist at a time per group; fn must not sync. count is
// below 2^32: ek_lane_order keeps the item index in its low 32 bits.
typedef void ek_lane_task_fn_t(void *ctx, u64 index);
void ek_lane_assist(ek_lane_task_fn_t *fn, void *ctx, u64 count);
// True on lane 0 outside an assist's items: where one may be posted (in narrow code).
bool ek_lane_can_assist(void);

// Lane 0, when work for every lane is coming up: wakes the lanes that sleep at
// a barrier and keeps them from sleeping until about when the first assist
// came after the last call (1 ms at most; not at all if none did). Waking a
// thread takes 100 us and more: called as the frame starts, that overlaps
// what lane 0 does alone before it goes wide.
//
// steady: the calls come at a steady beat (a display's). Then lanes that sleep
// also get up by themselves a millisecond before the next one is due: on
// the web, where waking takes 300 us and more, that hides it.
void ek_lane_wake(bool steady);

// Where the calling code stands in the order the program wrote it, whichever
// lane runs it: lane 0 between assists, or item i of an assist. Lane 0's
// stretches and the assists alternate, items in index order inside one:
//
//   (round << 32)            lane 0, round even
//   (round << 32) | index    item index of an assist, round odd
//
// Results recorded per lane and sorted by this come out the same on any lane
// count and any scheduling (the renderer orders draws by it). round keeps
// counting across frames: compare orders, not values.
u64 ek_lane_order(void);

// A temporary scope on one of this lane's scratch arenas: the one that isn't
// conflict, so a function can take scratch while its caller passes its own
// scratch as the arena to allocate results in. End it with ek_temp_end.
ek_temp_t ek_scratch_begin(ek_arena_t *conflict);

// Asserts (in dev builds) that this lane closed every scratch scope; the
// engine calls it at the end of each frame.
void ek_lane_check_scratch(void);

#endif
