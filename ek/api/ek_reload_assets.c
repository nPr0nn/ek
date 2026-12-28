// Dev-only shader and asset hot reload (desktop builds with EK_DEV, skipped
// during replays and absent from release/web builds).
//
// Polls loaded shader binaries (.spv) and watched packaged assets (textures,
// models, SVGs, sounds) on lane 0 at ~4 Hz (every frame when headless) and
// swaps their backing resources in place while keeping handles and generations
// unchanged. Unity fragment at the end of ek_engine.c's L4 API section.

#if defined(EK_DEV) && !defined(EK_PLATFORM_WEB)

#define EK_RELOAD_MAX_ASSETS 512u
#define EK_RELOAD_PATH_MAX   256u

typedef enum {
  EK_RELOAD_NONE = 0,
  EK_RELOAD_TEXTURE,
  EK_RELOAD_MODEL,
  EK_RELOAD_SVG,
  EK_RELOAD_SOUND,
} ek_reload_kind_t;

typedef struct {
  ek_reload_kind_t kind;
  u32 handle;
  c8 path[EK_RELOAD_PATH_MAX];
  u32 path_len;
  s64 mtime;
  u32 mtime_ns;
  u64 size;
  union {
    ek_texture_config_t tex;
    ek_sound_desc_t sound;
  };
} ek_reload_entry_t;

struct ek_reload_assets {
  ek_reload_entry_t entries[EK_RELOAD_MAX_ASSETS];
  u32 count;
  u64 last_poll_ns;
};

// ---------------------------------------------------------------------------
// Live loop (Handmade Hero style): F9 in -hot builds snapshots e->game_arena
// + rng + time + input, records input frames, then loops them over the exact
// same virtual address while game code / shaders / assets hot-reload live.

#define EK_LIVE_LOOP_MAX_FRAMES 3600u
#define EK_LIVE_LOOP_MAX_EVENTS 65536u

typedef enum {
  EK_LIVE_LOOP_IDLE = 0,
  EK_LIVE_LOOP_RECORDING,
  EK_LIVE_LOOP_PLAYING,
} ek_live_loop_state_t;

typedef struct {
  f32 dt;
  u32 first;
  u32 count;
} ek_live_loop_frame_t;

struct ek_live_loop {
  ek_live_loop_state_t state;
  ek_arena_t *snap_arena;
  ek_arena_t *rec_arena;
  u64 snap_pos;
  u8 *snap_bytes;
  u64 snap_len;
  ek_rng_t rng;
  f64 time;
  u64 frame_index;
  ek_input_t input_snap;
  ek_live_loop_frame_t *frames;
  u32 frame_count;
  ek_event_t *events;
  u32 event_count;
  u32 play_cursor;
  ek_event_t out_events[EK_AUTOMATION_EVENTS];
};

static void ek_live_loop_rewind(ek_t *e, ek_live_loop_t *l) {
  if (!ek_arena_restore(e->game_arena, l->snap_pos, l->snap_bytes, l->snap_len)) {
    EK_LOG(EK_LOG_WARN, "loop", "arena restore failed; stopping live loop");
    l->state = EK_LIVE_LOOP_IDLE;
    return;
  }
  e->rng = l->rng;
  e->time = l->time;
  e->frame_index = l->frame_index;
  e->input = l->input_snap;
  l->play_cursor = 0;
}

static void ek_live_loop_begin(ek_t *e) {
  if (!e->hot_tick || e->automation.replaying) return;
  bool f9 = false;
  bool quit_ev = false;
  for (u32 i = 0; i < e->events.count; i++) {
    const ek_event_t *ev = &e->events.items[i];
    if (ev->type == EK_EVENT_KEY_DOWN && ev->key.key == EK_KEY_F9 && !ev->key.repeat) f9 = true;
    if (ev->type == EK_EVENT_QUIT_REQUESTED) quit_ev = true;
  }
  ek_live_loop_t *l = e->live_loop;
  if (f9) {
    if (!l) {
      l = EK_PUSH(e->arena, ek_live_loop_t);
      l->snap_arena = ek_arena_create(EK_GB(1));
      l->rec_arena = ek_arena_create(EK_MB(16));
      e->live_loop = l;
    }
    if (!l->snap_arena || !l->rec_arena) return;
    if (l->state == EK_LIVE_LOOP_IDLE) {
      ek_arena_clear(l->snap_arena);
      ek_arena_clear(l->rec_arena);
      if (!ek_arena_snapshot(e->game_arena, l->snap_arena, &l->snap_pos, &l->snap_bytes, &l->snap_len)) {
        EK_LOG(EK_LOG_WARN, "loop", "couldn't snapshot game arena");
        return;
      }
      l->rng = e->rng;
      l->time = e->time;
      l->frame_index = e->frame_index;
      l->input_snap = e->input;
      l->frames = EK_PUSH_ARRAY_NO_ZERO(l->rec_arena, ek_live_loop_frame_t, EK_LIVE_LOOP_MAX_FRAMES);
      l->events = EK_PUSH_ARRAY_NO_ZERO(l->rec_arena, ek_event_t, EK_LIVE_LOOP_MAX_EVENTS);
      l->frame_count = 0;
      l->event_count = 0;
      l->play_cursor = 0;
      l->state = EK_LIVE_LOOP_RECORDING;
      EK_LOG(EK_LOG_INFO, "loop", "recording live loop ({} KB snapshot; press F9 again to loop)",
             sp_fmt_uint((l->snap_len + 1023u) / 1024u));
      return;
    }
    if (l->state == EK_LIVE_LOOP_RECORDING) {
      if (!l->frame_count) {
        l->state = EK_LIVE_LOOP_IDLE;
        EK_LOG(EK_LOG_INFO, "loop", "empty recording; cancelled");
        return;
      }
      l->state = EK_LIVE_LOOP_PLAYING;
      ek_live_loop_rewind(e, l);
      EK_LOG(EK_LOG_INFO, "loop", "looping {} frames (edit & save to reload live; F9 stops)", sp_fmt_uint(l->frame_count));
      return;
    }
    l->state = EK_LIVE_LOOP_IDLE;
    EK_LOG(EK_LOG_INFO, "loop", "live loop stopped");
    return;
  }
  if (!l || l->state == EK_LIVE_LOOP_IDLE) return;

  if (l->state == EK_LIVE_LOOP_RECORDING) {
    u32 first = l->event_count;
    u32 count = 0;
    for (u32 i = 0; i < e->events.count; i++) {
      const ek_event_t *ev = &e->events.items[i];
      if (ev->type == EK_EVENT_QUIT_REQUESTED || ev->type == EK_EVENT_FILE_DROPPED) continue;
      if (ev->type == EK_EVENT_KEY_DOWN && ev->key.key == EK_KEY_F9) continue;
      if (l->event_count < EK_LIVE_LOOP_MAX_EVENTS) {
        l->events[l->event_count++] = *ev;
        count++;
      }
    }
    l->frames[l->frame_count++] = (ek_live_loop_frame_t){ .dt = e->frame_dt, .first = first, .count = count };
    if (l->frame_count >= EK_LIVE_LOOP_MAX_FRAMES) {
      l->state = EK_LIVE_LOOP_PLAYING;
      ek_live_loop_rewind(e, l);
      EK_LOG(EK_LOG_INFO, "loop", "buffer full: looping {} frames (F9 stops)", sp_fmt_uint(l->frame_count));
    }
    return;
  }

  // Playing: wrap when past the last recorded frame, then feed recorded dt and events.
  if (l->play_cursor >= l->frame_count) ek_live_loop_rewind(e, l);
  if (l->state != EK_LIVE_LOOP_PLAYING) return;
  ek_live_loop_frame_t f = l->frames[l->play_cursor++];
  u32 n = EK_MIN(f.count, EK_AUTOMATION_EVENTS - 1u);
  if (n) EK_MEM_COPY(l->out_events, l->events + f.first, (u64)n * sizeof(ek_event_t));
  if (quit_ev) l->out_events[n++] = (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED };
  e->events = (ek_events_t){ .items = l->out_events, .count = n };
  e->frame_dt = f.dt;
}

static void ek_live_loop_stop(ek_t *e) {
  if (!e->live_loop || e->live_loop->state == EK_LIVE_LOOP_IDLE) return;
  e->live_loop->state = EK_LIVE_LOOP_IDLE;
  EK_LOG(EK_LOG_INFO, "loop", "live loop stopped: the game's state changed shape");
}

static void ek_live_loop_shutdown(ek_t *e) {
  ek_live_loop_t *l = e->live_loop;
  if (!l) return;
  if (l->snap_arena) ek_arena_destroy(l->snap_arena);
  if (l->rec_arena) ek_arena_destroy(l->rec_arena);
  e->live_loop = NULL;
}

static ek_reload_assets_t *ek_reload_assets(ek_t *e) {
  if (!e->reload_assets) e->reload_assets = EK_PUSH(e->arena, ek_reload_assets_t);
  return e->reload_assets;
}

static void ek_reload_watch_add(ek_t *e, ek_reload_kind_t kind, u32 handle, sp_str_t path,
                                const ek_texture_config_t *tex, const ek_sound_desc_t *sound) {
  if (!handle || !path.len || path.len >= EK_RELOAD_PATH_MAX) return;
  ek_reload_assets_t *r = ek_reload_assets(e);
  if (r->count >= EK_RELOAD_MAX_ASSETS) return;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_file_info_t info = {0};
  ek_err_t err = ek_platform_data_info(e->platform, scratch.arena, path, &info);
  ek_temp_end(scratch);
  if (err != EK_OK) return;
  ek_reload_entry_t *w = &r->entries[r->count++];
  *w = (ek_reload_entry_t){
    .kind = kind,
    .handle = handle,
    .path_len = path.len,
    .mtime = info.modified,
    .mtime_ns = info.modified_ns,
    .size = info.size,
  };
  EK_MEM_COPY(w->path, path.data, path.len);
  w->path[path.len] = '\0';
  if (tex) w->tex = *tex;
  if (sound) w->sound = *sound;
}

static void ek_reload_watch_remove(ek_t *e, ek_reload_kind_t kind, u32 handle) {
  ek_reload_assets_t *r = e->reload_assets;
  if (!r || !handle) return;
  for (u32 i = 0; i < r->count; i++) {
    if (r->entries[i].kind == kind && r->entries[i].handle == handle) {
      r->entries[i] = r->entries[--r->count];
      return;
    }
  }
}

static bool ek_reload_texture_slot(ek_t *e, ek_reload_entry_t *w) {
  if (!e->render) return false;
  sp_str_t name = { .data = w->path, .len = w->path_len };
  ek_temp_t file_scope = ek_scratch_begin(NULL);
  ek_temp_t work = ek_scratch_begin(file_scope.arena);
  sp_mem_slice_t file = {0};
  ek_image_t image = {0};
  ek_err_t err = ek_platform_read_data(e->platform, file_scope.arena, name, &file);
  if (err == EK_OK) err = ek_image_decode(file_scope.arena, work.arena, file, &image);
  bool ok = err == EK_OK && ek_render_texture_replace(e->render, (ek_gpu_texture_h){ w->handle },
                                                      image.width, image.height, image.rgba, ek_texture_flags(&w->tex));
  ek_temp_end(work);
  ek_temp_end(file_scope);
  return ok;
}

static bool ek_reload_model_slot(ek_t *e, ek_reload_entry_t *w) {
  ek_model_api_t *api = e->models;
  if (!api || !ek_pool_alive(&api->pool, w->handle)) return false;
  ek_model_t fresh = ek_model_load_raw(e, w->path);
  if (!fresh.v) return false;
  ek_model_slot_t *dst = &api->slots[ek_handle_index(w->handle)];
  ek_model_slot_t *src = &api->slots[ek_handle_index(fresh.v)];
  ek_model_free(e, dst);
  *dst = *src;
  dst->handle = w->handle;
  *src = (ek_model_slot_t){0};
  ek_pool_free(&api->pool, fresh.v);
  return true;
}

static bool ek_reload_svg_slot(ek_t *e, ek_reload_entry_t *w) {
  if (!e->svg || !ek_pool_alive(&e->svg->pool, w->handle)) return false;
  ek_svg_t fresh = ek_svg_load_raw(e, w->path);
  if (!fresh.v) return false;
  ek_svg_asset_t *dst = &e->svg->svgs[ek_handle_index(w->handle)];
  ek_svg_asset_t *src = &e->svg->svgs[ek_handle_index(fresh.v)];
  if (dst->arena) ek_arena_destroy(dst->arena);
  *dst = *src;
  *src = (ek_svg_asset_t){0};
  ek_pool_free(&e->svg->pool, fresh.v);
  return true;
}

static bool ek_reload_sound_slot(ek_t *e, ek_reload_entry_t *w) {
  ek_audio_api_t *a = e->audio;
  if (!a || !ek_pool_alive(&a->sound_pool, w->handle)) return false;
  ek_audio_sound_slot_t *dst = &a->sounds[ek_handle_index(w->handle)];
  if (dst->dying) return false;
  ek_sound_t fresh = ek_sound_load_raw(e, w->path, &w->sound);
  if (!fresh.v) return false;
  // Stop any voice reading the old sound's PCM/bytes before freeing its arena.
  ek_mix_cmd_t c = { .op = EK_MIX_RELEASE, .source = EK_MIX_SOURCE_SOUND, .release = &dst->sound };
  while (!ek_audio_send(a, &c)) {
    ek_mixer_publish(a->mixer);
    ek_platform_sleep_ns(1000000ull);
  }
  u32 target = ek_mixer_pushed(a->mixer);
  ek_mixer_publish(a->mixer);
  if (a->device) {
    u64 deadline = ek_platform_time_ns() + 200000000ull;
    while ((s32)(ek_mixer_applied(a->mixer) - target) < 0 && ek_platform_time_ns() < deadline) {
      ek_platform_sleep_ns(1000000ull);
    }
  }
  ek_audio_sound_slot_t *src = &a->sounds[ek_handle_index(fresh.v)];
  if (dst->arena) ek_arena_destroy(dst->arena);
  dst->arena = src->arena;
  dst->sound = src->sound;
  *src = (ek_audio_sound_slot_t){0};
  ek_pool_free(&a->sound_pool, fresh.v);
  return true;
}

static void ek_reload_assets_tick(ek_t *e) {
  if (e->automation.replaying) return;
  ek_reload_assets_t *r = e->reload_assets;
  u64 now = ek_platform_time_ns();
  u64 last = r ? r->last_poll_ns : e->reload_last_poll_ns;
  if (!e->automation.headless && now - last < 250000000ull) return;
  if (r) r->last_poll_ns = now;
  e->reload_last_poll_ns = now;

  if (e->render) ek_render_hot_reload_shaders(e->render, e->platform);
  if (!r || !r->count) return;

  ek_temp_t scratch = ek_scratch_begin(NULL);
  for (u32 i = 0; i < r->count; i++) {
    ek_reload_entry_t *w = &r->entries[i];
    sp_str_t path = { .data = w->path, .len = w->path_len };
    ek_file_info_t info = {0};
    if (ek_platform_data_info(e->platform, scratch.arena, path, &info) != EK_OK || !info.size) continue;
    if (info.modified == w->mtime && info.modified_ns == w->mtime_ns && info.size == w->size) continue;
    w->mtime = info.modified;
    w->mtime_ns = info.modified_ns;
    w->size = info.size;
    bool ok = false;
    switch (w->kind) {
      case EK_RELOAD_TEXTURE: ok = ek_reload_texture_slot(e, w); break;
      case EK_RELOAD_MODEL:   ok = ek_reload_model_slot(e, w); break;
      case EK_RELOAD_SVG:     ok = ek_reload_svg_slot(e, w); break;
      case EK_RELOAD_SOUND:   ok = ek_reload_sound_slot(e, w); break;
      default: break;
    }
    if (ok) EK_LOG(EK_LOG_INFO, "reload", "updated {}", sp_fmt_str(path));
    else EK_LOG(EK_LOG_WARN, "reload", "failed to reload {} (keeping previous)", sp_fmt_str(path));
  }
  ek_temp_end(scratch);
}

#else

static void ek_reload_watch_texture(ek_t *e, u32 h, sp_str_t p, const ek_texture_config_t *c) { (void)e; (void)h; (void)p; (void)c; }
static void ek_reload_unwatch_texture(ek_t *e, u32 h) { (void)e; (void)h; }
static void ek_reload_watch_model(ek_t *e, u32 h, sp_str_t p) { (void)e; (void)h; (void)p; }
static void ek_reload_unwatch_model(ek_t *e, u32 h) { (void)e; (void)h; }
static void ek_reload_watch_svg(ek_t *e, u32 h, sp_str_t p) { (void)e; (void)h; (void)p; }
static void ek_reload_unwatch_svg(ek_t *e, u32 h) { (void)e; (void)h; }
static void ek_reload_watch_sound(ek_t *e, u32 h, sp_str_t p, const ek_sound_desc_t *d) { (void)e; (void)h; (void)p; (void)d; }
static void ek_reload_unwatch_sound(ek_t *e, u32 h) { (void)e; (void)h; }
static void ek_reload_assets_tick(ek_t *e) { (void)e; }
static void ek_live_loop_begin(ek_t *e) { (void)e; }
static void ek_live_loop_shutdown(ek_t *e) { (void)e; }
static void ek_live_loop_stop(ek_t *e) { (void)e; }

#endif

#if defined(EK_DEV) && !defined(EK_PLATFORM_WEB)
static void ek_reload_watch_texture(ek_t *e, u32 h, sp_str_t p, const ek_texture_config_t *c) { ek_reload_watch_add(e, EK_RELOAD_TEXTURE, h, p, c, NULL); }
static void ek_reload_unwatch_texture(ek_t *e, u32 h) { ek_reload_watch_remove(e, EK_RELOAD_TEXTURE, h); }
static void ek_reload_watch_model(ek_t *e, u32 h, sp_str_t p) { ek_reload_watch_add(e, EK_RELOAD_MODEL, h, p, NULL, NULL); }
static void ek_reload_unwatch_model(ek_t *e, u32 h) { ek_reload_watch_remove(e, EK_RELOAD_MODEL, h); }
static void ek_reload_watch_svg(ek_t *e, u32 h, sp_str_t p) { ek_reload_watch_add(e, EK_RELOAD_SVG, h, p, NULL, NULL); }
static void ek_reload_unwatch_svg(ek_t *e, u32 h) { ek_reload_watch_remove(e, EK_RELOAD_SVG, h); }
static void ek_reload_watch_sound(ek_t *e, u32 h, sp_str_t p, const ek_sound_desc_t *d) { ek_reload_watch_add(e, EK_RELOAD_SOUND, h, p, NULL, d); }
static void ek_reload_unwatch_sound(ek_t *e, u32 h) { ek_reload_watch_remove(e, EK_RELOAD_SOUND, h); }
#endif
