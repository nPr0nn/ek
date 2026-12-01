// The pl_mpeg adapter (ek_video.h): the only file that includes pl_mpeg.h.
//
// pl_mpeg allocates through malloc-style macros with no context argument, so
// the decoder's arena is reached through ek_plm_arena, a _Thread_local set only
// for the length of one pl_mpeg call (the same documented exception as
// ek_image_codec.c). All allocations live in the decoder's own arena and are freed
// together on ek_mpeg1_destroy. Pure L2 service: no stdio, no OS calls. Unity fragment.

static _Thread_local ek_arena_t *ek_plm_arena;

#define EK_PLM_HEADER 16u

static void *ek_plm_malloc(u64 size) {
  EK_ASSERT(ek_plm_arena && "pl_mpeg called outside ek_mpeg1_*");
  u8 *block = ek_arena_push(ek_plm_arena, size + EK_PLM_HEADER, 16);
  if (!block) return NULL;
  EK_MEM_COPY(block, &size, sizeof(size));
  return block + EK_PLM_HEADER;
}

static void *ek_plm_realloc(void *p, u64 size) {
  if (!p) return ek_plm_malloc(size);
  u64 old = 0;
  EK_MEM_COPY(&old, (u8 *)p - EK_PLM_HEADER, sizeof(old));
  if (size <= old) return p;
  void *grown = ek_plm_malloc(size);
  if (grown) EK_MEM_COPY(grown, p, old);
  return grown;
}

#define PLM_NO_STDIO
#define PLM_MALLOC(sz)        ek_plm_malloc((u64)(sz))
#define PLM_REALLOC(p, newsz) ek_plm_realloc((p), (u64)(newsz))
#define PLM_FREE(p)           ((void)(p))
#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg/pl_mpeg.h"

struct ek_mpeg1 {
  ek_arena_t *arena;
  plm_t *plm;
  ek_mpeg1_info_t info;
};

ek_mpeg1_t *ek_mpeg1_open(sp_mem_slice_t bytes) {
  if (!bytes.data || !bytes.len) return NULL;
  // 32 MB reserve: holds pl_mpeg structs plus 3 decoded YUV420 frames up to 1080p+.
  ek_arena_t *arena = ek_arena_create(EK_MB(32));
  if (!arena) return NULL;

  ek_mpeg1_t *m = EK_PUSH(arena, ek_mpeg1_t);
  m->arena = arena;

  ek_plm_arena = arena;
  plm_t *plm = plm_create_with_memory((uint8_t *)bytes.data, (size_t)bytes.len, 0);
  if (!plm || !plm_has_headers(plm)) {
    ek_plm_arena = NULL;
    ek_arena_destroy(arena);
    return NULL;
  }
  plm_set_loop(plm, 0);
  int num_video = plm_get_num_video_streams(plm);
  int num_audio = plm_get_num_audio_streams(plm);
  if (num_video <= 0) {
    ek_plm_arena = NULL;
    ek_arena_destroy(arena);
    return NULL;
  }
  if (num_audio <= 0) plm_set_audio_enabled(plm, 0);
  int w = plm_get_width(plm);
  int h = plm_get_height(plm);
  f64 fps = plm_get_framerate(plm);
  f64 dur = plm_get_duration(plm);
  int rate = num_audio > 0 ? plm_get_samplerate(plm) : 0;
  ek_plm_arena = NULL;

  if (w <= 0 || h <= 0) {
    ek_arena_destroy(arena);
    return NULL;
  }
  m->plm = plm;
  m->info = (ek_mpeg1_info_t){
    .width = (u32)w,
    .height = (u32)h,
    .fps = fps > 0.0 ? fps : 30.0,
    .duration = dur > 0.0 ? dur : 0.0,
    .audio_rate = rate > 0 ? (u32)rate : 0u,
    .has_video = true,
    .has_audio = rate > 0,
  };
  return m;
}

void ek_mpeg1_destroy(ek_mpeg1_t *m) {
  if (!m) return;
  ek_arena_destroy(m->arena);
}

ek_mpeg1_info_t ek_mpeg1_info(const ek_mpeg1_t *m) {
  return m ? m->info : (ek_mpeg1_info_t){0};
}

void ek_mpeg1_set_loop(ek_mpeg1_t *m, bool loop) {
  if (!m || !m->plm) return;
  ek_plm_arena = m->arena;
  plm_set_loop(m->plm, loop ? 1 : 0);
  ek_plm_arena = NULL;
}

bool ek_mpeg1_has_ended(const ek_mpeg1_t *m) {
  if (!m || !m->plm) return true;
  return plm_has_ended(m->plm) != 0;
}

void ek_mpeg1_rewind(ek_mpeg1_t *m) {
  if (!m || !m->plm) return;
  ek_plm_arena = m->arena;
  plm_rewind(m->plm);
  ek_plm_arena = NULL;
}

bool ek_mpeg1_seek(ek_mpeg1_t *m, f64 seconds, bool exact) {
  if (!m || !m->plm) return false;
  if (seconds < 0.0) seconds = 0.0;
  ek_plm_arena = m->arena;
  int ok = plm_seek(m->plm, seconds, exact ? 1 : 0);
  ek_plm_arena = NULL;
  return ok != 0;
}

bool ek_mpeg1_decode_video(ek_mpeg1_t *m, ek_mpeg1_frame_t *out) {
  if (!m || !m->plm || !out) return false;
  ek_plm_arena = m->arena;
  plm_frame_t *f = plm_decode_video(m->plm);
  ek_plm_arena = NULL;
  if (!f || !f->y.data || !f->cb.data || !f->cr.data) return false;
  *out = (ek_mpeg1_frame_t){
    .y = f->y.data,
    .cb = f->cb.data,
    .cr = f->cr.data,
    .y_stride = f->y.width,
    .cb_stride = f->cb.width,
    .cr_stride = f->cr.width,
    .width = f->width,
    .height = f->height,
    .pts = f->time,
  };
  return true;
}

bool ek_mpeg1_decode_audio(ek_mpeg1_t *m, ek_mpeg1_audio_t *out) {
  if (!m || !m->plm || !out || !m->info.has_audio) return false;
  ek_plm_arena = m->arena;
  plm_samples_t *s = plm_decode_audio(m->plm);
  ek_plm_arena = NULL;
  if (!s || !s->count) return false;
  *out = (ek_mpeg1_audio_t){
    .interleaved = s->interleaved,
    .count = s->count,
    .pts = s->time,
  };
  return true;
}
