// Lanes: see ek_lane.h.
//
// The barrier is a generation counter. Arriving lanes count up; the last one
// resets the count and bumps the generation. Waiting lanes spin briefly, help
// with any posted assist task, then sleep on the group's signal word, which
// both barrier releases and task posts bump (so one wait covers both).

// How long a waiting lane spins before it sleeps. Waking a sleeping thread
// costs tens of microseconds, about what a short phase takes, so lanes spin
// through short waits and sleep through long ones (the game frame, vsync).
#define EK_LANE_SPIN_NS 50000u
#define EK_LANE_SCRATCH_RESERVE EK_MB(256)

typedef struct {
  ek_lane_group_t *group;
  u32 idx;
  ek_thread_t thread;
} ek_lane_thread_t;

struct ek_lane_group {
  u32 count;
  ek_lane_ctx_t lanes[EK_LANE_MAX];
  ek_lane_thread_t threads[EK_LANE_MAX]; // [0] unused: lane 0 is the starting thread
  ek_lane_fn_t *fn;
  void *fn_arg;

  // Barrier.
  sp_atomic_u32_t arrived;
  sp_atomic_u32_t generation;
  sp_atomic_u32_t signal; // bumped by barrier releases and task posts; sleepers wait on it

  // Start gate: threads wait here until every thread exists and count is final.
  sp_atomic_u32_t gate;

  u64 bcast;

  // The posted assist task. Fields change only while active is 0 and no
  // helper is inside (users is 0).
  sp_atomic_u32_t task_active;
  sp_atomic_u32_t task_users;
  ek_lane_task_fn_t *task_fn;
  void *task_ctx;
  u64 task_count;
  sp_atomic_u64_t task_next;
  sp_atomic_u64_t task_done;
  u64 round; // ek_lane_order's: odd while an assist runs; written by lane 0 only
};

static _Thread_local ek_lane_ctx_t *ek_lane_self;

static ek_lane_ctx_t *ek_lane_current(void) {
  EK_ASSERT(ek_lane_self && "this thread is not a lane: ek_lane_enter or ek_lane_group_start first");
  return ek_lane_self;
}

ek_lane_group_t *ek_lane_group_create(ek_arena_t *arena, u32 count) {
  count = EK_CLAMP(count, 1u, EK_LANE_MAX);
  ek_temp_t undo = ek_temp_begin(arena);
  ek_lane_group_t *g = EK_PUSH(arena, ek_lane_group_t);
  g->count = count;
  for (u32 i = 0; i < count; i++) {
    ek_lane_ctx_t *lane = &g->lanes[i];
    lane->group = g;
    lane->idx = i;
    for (u32 s = 0; s < 2; s++) {
      lane->scratch[s] = ek_arena_create(EK_LANE_SCRATCH_RESERVE);
      if (!lane->scratch[s]) {
        ek_lane_group_destroy(g);
        ek_temp_end(undo);
        return NULL;
      }
      lane->scratch_floor[s] = ek_arena_pos(lane->scratch[s]);
    }
  }
  return g;
}

void ek_lane_group_destroy(ek_lane_group_t *g) {
  for (u32 i = 0; i < EK_LANE_MAX; i++) {
    for (u32 s = 0; s < 2; s++) {
      if (g->lanes[i].scratch[s]) ek_arena_destroy(g->lanes[i].scratch[s]);
      g->lanes[i].scratch[s] = NULL;
    }
  }
}

ek_lane_ctx_t *ek_lane_group_ctx(ek_lane_group_t *g, u32 idx) {
  EK_ASSERT(idx < g->count);
  return &g->lanes[idx];
}

void ek_lane_enter(ek_lane_ctx_t *ctx) {
  ek_lane_self = ctx;
}

// ---------------------------------------------------------------------------
// Starting lanes

static void ek_lane_thread_main(void *arg) {
  ek_lane_thread_t *t = arg;
  ek_lane_group_t *g = t->group;
  while (sp_atomic_u32_load(&g->gate, SP_ATOMIC_ACQUIRE) == 0) ek_platform_wait(&g->gate, 0);
  if (t->idx >= g->count) return; // the group shrank: an earlier thread failed to start
  ek_lane_enter(&g->lanes[t->idx]);
  g->fn(g->fn_arg);
  ek_lane_enter(NULL);
}

u32 ek_lane_group_start(ek_lane_group_t *g, ek_lane_fn_t *fn, void *arg) {
  g->fn = fn;
  g->fn_arg = arg;
  ek_lane_enter(&g->lanes[0]);

  u32 started = 1;
  for (u32 i = 1; i < g->count; i++) {
    ek_lane_thread_t *t = &g->threads[i];
    t->group = g;
    t->idx = i;
    c8 name[16];
    sp_str_r n = sp_fmt_buf(name, sizeof(name) - 1, "ek lane {}", sp_fmt_uint(i));
    name[n.err ? 0 : n.value.len] = '\0';
    if (!ek_platform_thread_start(&t->thread, ek_lane_thread_main, t, name)) break;
    started++;
  }
  if (started < g->count) {
    EK_LOG(EK_LOG_WARN, "lane", "started {} of {} lanes; running on {}", sp_fmt_uint(started), sp_fmt_uint(g->count),
           sp_fmt_uint(started));
    g->count = started;
  }
  // Every thread that exists reads count only after the gate opens.
  sp_atomic_u32_store(&g->gate, 1, SP_ATOMIC_RELEASE);
  ek_platform_wake_all(&g->gate);
  return g->count;
}

void ek_lane_group_join(ek_lane_group_t *g) {
  EK_ASSERT(ek_lane_self == &g->lanes[0]);
  for (u32 i = 1; i < EK_LANE_MAX; i++) ek_platform_thread_join(&g->threads[i].thread);
  ek_lane_enter(NULL);
}

// ---------------------------------------------------------------------------
// Barrier and assist

// Runs claimed items of the posted task, if there is one. True if it ran any.
static bool ek_lane_help(ek_lane_group_t *g) {
  if (!sp_atomic_u32_load(&g->task_active, SP_ATOMIC_SEQ_CST)) return false;
  bool ran = false;
  // users before active, active before the fields (both seq_cst): the poster
  // either sees us inside, or we see it gone.
  sp_atomic_u32_add(&g->task_users, 1, SP_ATOMIC_SEQ_CST);
  if (sp_atomic_u32_load(&g->task_active, SP_ATOMIC_SEQ_CST)) {
    u64 i;
    ek_lane_ctx_t *self = ek_lane_current();
    while ((i = sp_atomic_u64_add(&g->task_next, 1, SP_ATOMIC_RELAXED)) < g->task_count) {
      self->order = g->round << 32 | i;
      g->task_fn(g->task_ctx, i);
      sp_atomic_u64_add(&g->task_done, 1, SP_ATOMIC_RELEASE);
      ran = true;
    }
  }
  sp_atomic_u32_add(&g->task_users, (u32)-1, SP_ATOMIC_SEQ_CST);
  return ran;
}

u32 ek_lane_idx(void) {
  return ek_lane_current()->idx;
}

u32 ek_lane_count(void) {
  return ek_lane_current()->group->count;
}

void ek_lane_sync(void) {
  ek_lane_group_t *g = ek_lane_current()->group;
  if (g->count == 1) return;

  u32 gen = sp_atomic_u32_load(&g->generation, SP_ATOMIC_ACQUIRE);
  if (sp_atomic_u32_add(&g->arrived, 1, SP_ATOMIC_ACQ_REL) == g->count - 1) {
    sp_atomic_u32_store(&g->arrived, 0, SP_ATOMIC_RELAXED);
    sp_atomic_u32_store(&g->generation, gen + 1, SP_ATOMIC_RELEASE);
    sp_atomic_u32_add(&g->signal, 1, SP_ATOMIC_RELEASE);
    ek_platform_wake_all(&g->signal);
    return;
  }

  u64 spin_start = ek_platform_time_ns();
  for (u32 spins = 0;; spins++) {
    // Read signal before the checks: a release or post after them bumps it,
    // so the wait below returns at once instead of missing the wake.
    u32 signal = sp_atomic_u32_load(&g->signal, SP_ATOMIC_ACQUIRE);
    if (sp_atomic_u32_load(&g->generation, SP_ATOMIC_ACQUIRE) != gen) return;
    if (ek_lane_help(g)) {
      spin_start = ek_platform_time_ns();
      continue;
    }
    // The clock is cheap (vDSO) but not free: read it every 64 pauses.
    if ((spins & 63u) != 63u || ek_platform_time_ns() - spin_start < EK_LANE_SPIN_NS) {
      sp_spin_pause();
      continue;
    }
    ek_platform_wait(&g->signal, signal);
    spin_start = ek_platform_time_ns();
  }
}

u64 ek_lane_order(void) {
  return ek_lane_current()->order;
}

void ek_lane_assist(ek_lane_task_fn_t *fn, void *ctx, u64 count) {
  ek_lane_ctx_t *self = ek_lane_current();
  ek_lane_group_t *g = self->group;
  if (count == 0) return;
  g->round++; // odd: the assist's items
  if (g->count == 1) {
    for (u64 i = 0; i < count; i++) {
      self->order = g->round << 32 | i;
      fn(ctx, i);
    }
    g->round++;
    self->order = g->round << 32;
    return;
  }
  EK_ASSERT(!sp_atomic_u32_load(&g->task_active, SP_ATOMIC_SEQ_CST) && "one ek_lane_assist at a time per group");

  g->task_fn = fn;
  g->task_ctx = ctx;
  g->task_count = count;
  sp_atomic_u64_store(&g->task_next, 0, SP_ATOMIC_RELAXED);
  sp_atomic_u64_store(&g->task_done, 0, SP_ATOMIC_RELAXED);
  sp_atomic_u32_store(&g->task_active, 1, SP_ATOMIC_SEQ_CST);
  sp_atomic_u32_add(&g->signal, 1, SP_ATOMIC_RELEASE);
  ek_platform_wake_all(&g->signal);

  u64 i;
  while ((i = sp_atomic_u64_add(&g->task_next, 1, SP_ATOMIC_RELAXED)) < count) {
    self->order = g->round << 32 | i;
    fn(ctx, i);
    sp_atomic_u64_add(&g->task_done, 1, SP_ATOMIC_RELEASE);
  }
  // Items helpers claimed may still be running.
  while (sp_atomic_u64_load(&g->task_done, SP_ATOMIC_ACQUIRE) < count) sp_spin_pause();

  // Retire the task, then let any helper that saw it active leave before the
  // fields can change for the next one.
  sp_atomic_u32_store(&g->task_active, 0, SP_ATOMIC_SEQ_CST);
  while (sp_atomic_u32_load(&g->task_users, SP_ATOMIC_SEQ_CST) != 0) sp_spin_pause();
  g->round++; // even: lane 0 again
  self->order = g->round << 32;
}

// ---------------------------------------------------------------------------

ek_range_t ek_lane_range(u64 count) {
  ek_lane_ctx_t *lane = ek_lane_current();
  u64 lanes = lane->group->count;
  u64 idx = lane->idx;
  u64 share = count / lanes;
  u64 extra = count % lanes;
  u64 min = idx * share + EK_MIN(idx, extra);
  return (ek_range_t){ .min = min, .max = min + share + (idx < extra ? 1 : 0) };
}

void ek_lane_bcast_u64(u64 *value, u32 src_lane) {
  ek_lane_ctx_t *lane = ek_lane_current();
  ek_lane_group_t *g = lane->group;
  EK_ASSERT(src_lane < g->count);
  if (lane->idx == src_lane) g->bcast = *value;
  ek_lane_sync();
  *value = g->bcast;
  ek_lane_sync();
}

u64 ek_lane_take(u64 *counter) {
  return sp_atomic_u64_add(counter, 1, SP_ATOMIC_RELAXED);
}

ek_temp_t ek_scratch_begin(ek_arena_t *conflict) {
  ek_lane_ctx_t *lane = ek_lane_current();
  ek_arena_t *arena = lane->scratch[0] == conflict ? lane->scratch[1] : lane->scratch[0];
  return ek_temp_begin(arena);
}

void ek_lane_check_scratch(void) {
#if defined(EK_DEV)
  ek_lane_ctx_t *lane = ek_lane_current();
  for (u32 s = 0; s < 2; s++) {
    EK_ASSERT(ek_arena_pos(lane->scratch[s]) == lane->scratch_floor[s] && "a scratch scope was left open");
  }
#endif
}
