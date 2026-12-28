#ifndef EK_HOT_H
#define EK_HOT_H

// Internal host-to-engine bridge for desktop -hot builds (ek_hot_host.c).
// Normal static builds never include this header or link ek_hot_host.c.

#include "ek.h"
#include "platform/ek_platform.h"

typedef void  ek_hot_tick_fn(ek_t *e, void *user);
typedef void *ek_hot_init_fn(ek_t *e);
typedef void  ek_hot_shutdown_fn(ek_t *e, void *state);

void           ek_hot_host_set_tick(ek_t *e, ek_hot_tick_fn *fn, void *user);
void           ek_hot_host_prepare_unload(ek_t *e);
void           ek_hot_host_mark_reloaded(ek_t *e, bool reloaded, u32 count);
void          *ek_hot_host_soft_restart(ek_t *e, void *old_state, ek_hot_init_fn *init_fn, ek_hot_shutdown_fn *shutdown_fn);
ek_platform_t *ek_hot_host_platform(ek_t *e);
ek_arena_t    *ek_hot_host_arena(ek_t *e);
bool           ek_hot_host_is_headless(ek_t *e);
bool           ek_hot_host_is_replaying(ek_t *e);
void           ek_hot_host_fail(ek_t *e);
void           ek_hot_host_stop_loop(ek_t *e); // the live loop (F9), if it runs

#endif
