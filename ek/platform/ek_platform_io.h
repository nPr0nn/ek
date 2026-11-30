#ifndef EK_PLATFORM_IO_H
#define EK_PLATFORM_IO_H

#include "platform/ek_platform.h"

// The IO requests' slots (ek_platform.h), shared by every backend, and the
// IO thread desktop backends run them on. Each backend keeps an ek_io_t in
// its platform struct and implements ek_platform_io_submit with these.
//
// A slot goes IDLE -> QUEUED (lane 0 fills it) -> DONE (the IO thread or the
// page) -> IDLE (lane 0 frees it). Its fields belong to whoever moves it
// next; the state's release/acquire hands them over. Lane 0 queues slot
// numbers on a ring the IO thread empties in order.

enum {
  EK_IO_STATE_IDLE = 0,
  EK_IO_STATE_QUEUED,
  EK_IO_STATE_DONE,
};

typedef struct {
  sp_atomic_u32_t state;
  ek_io_op_t op;
  ek_arena_t *arena;     // made on first use, emptied when the slot is taken
  sp_str_t name;
  sp_mem_slice_t data;
  ek_err_t err;
  sp_mem_slice_t result;
} ek_io_slot_t;

typedef struct {
  ek_platform_t *p;
  ek_io_slot_t slots[EK_IO_SLOTS];
  // Lane 0 -> IO thread: slot numbers. head is lane 0's, tail the thread's.
  u32 ring[EK_IO_SLOTS];
  sp_atomic_u32_t head, tail;
  sp_atomic_u32_t signal; // bumped on every push and on quit; the thread sleeps on it
  sp_atomic_u32_t quit;
  ek_thread_t thread;
  bool started;
  // Where saves go (the thread resolves it once, on the first save request).
  c8 org[64], app[64], dir[1024];
  u32 org_len, app_len, dir_len;
  c8 default_app[64]; // the backend's: the executable's name
  u32 default_app_len;
  ek_arena_t *thread_arena; // the thread's: the save directory's path
  sp_str_t save_dir;
  ek_err_t save_dir_err;
  bool save_dir_ready;
} ek_io_t;

// Lane 0: takes a free slot and fills it; EK_IO_SLOTS when none is free.
u32  ek_io_take(ek_io_t *io, ek_io_op_t op, sp_str_t name, sp_mem_slice_t data);
// Lane 0: hands a taken slot to the IO thread (started on first use).
void ek_io_thread_queue(ek_io_t *io, u32 slot);
// Marks a slot finished (the thread, or the web's page).
void ek_io_complete(ek_io_t *io, u32 slot, ek_err_t err, sp_mem_slice_t result);
// Runs one request where it stands: the thread's work, and the web's for packaged data.
void ek_io_run(ek_io_t *io, u32 slot);
void ek_io_set_name(c8 *dst, u32 cap, u32 *len, sp_str_t s);

#endif
