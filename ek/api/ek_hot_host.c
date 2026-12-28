// Standalone host translation unit for desktop -hot builds (linked into
// ek_host / ek_host.exe alongside ek_engine.o and ek_vendors.o).
//
// Loads the game's shared library (.so / .dll) described by a .hot sentinel
// file, reloads cleanly on lane 0 while worker lanes wait at the frame
// barrier, detaches game audio callbacks and persistent UI skins before
// unloading, and supports soft restart (Ctrl+Shift+R).

#include "api/ek_hot.h"

typedef void ek_hot_frame_fn(ek_t *e, void *state);
typedef void ek_hot_hook_fn(ek_t *e, void *state);
typedef const ek_type_t *ek_hot_type_fn(void);

#define EK_HOT_PATH_MAX 512u
#define EK_HOT_OLD_MAX  64u

typedef struct {
  c8 sentinel[EK_HOT_PATH_MAX];
  u32 sentinel_len;
  c8 dir[EK_HOT_PATH_MAX];
  u32 dir_len;
  c8 current_mod[EK_HOT_PATH_MAX];
  u32 current_mod_len;
  void *lib;
  void *game; // the guest's state pointer (allocated on ek_arena(e))
  ek_hot_init_fn *init;
  ek_hot_frame_fn *frame;
  ek_hot_shutdown_fn *shutdown;
  ek_hot_hook_fn *before_reload;
  ek_hot_hook_fn *after_reload;
  ek_hot_type_fn *state_type;
  u64 seq;
  s64 sentinel_mtime;
  u32 sentinel_ns;
  u64 sentinel_size;
  u64 last_poll_ns;
  u32 reload_count;
  bool keep_images;
  c8 old_files[EK_HOT_OLD_MAX][EK_HOT_PATH_MAX];
  u32 old_lens[EK_HOT_OLD_MAX];
  u32 old_count;
} ek_hot_host_t;

static bool ek_hot_sym(void *lib, const c8 *name, void *out_fn) {
  void *sym = ek_platform_library_symbol(lib, name);
  EK_MEM_COPY(out_fn, &sym, sizeof(sym));
  return sym != NULL;
}

static bool ek_hot_copy_str(c8 *dst, u32 cap, u32 *out_len, sp_str_t src) {
  if (!src.len || src.len >= cap) return false;
  EK_MEM_COPY(dst, src.data, src.len);
  dst[src.len] = '\0';
  *out_len = src.len;
  return true;
}

static bool ek_hot_parse_sentinel(sp_str_t text, u64 *out_seq, sp_str_t *out_mod) {
  *out_seq = 0;
  *out_mod = (sp_str_t){0};
  bool got_seq = false;
  sp_str_split_it_t it = sp_str_split_it(text, '\n');
  sp_str_t line = {0};
  while (sp_str_split_it_next(&it, &line)) {
    line = sp_str_trim(line);
    if (!line.len) continue;
    if (sp_str_starts_with(line, sp_str_lit("seq "))) {
      sp_str_t val = sp_str_trim(sp_str_sub(line, 4, (s32)line.len - 4));
      if (sp_parse_u64_ex(val, out_seq)) got_seq = true;
    } else if (sp_str_starts_with(line, sp_str_lit("module "))) {
      *out_mod = sp_str_trim(sp_str_sub(line, 7, (s32)line.len - 7));
    }
  }
  return got_seq && out_mod->len > 0;
}

static void ek_hot_try_delete_old(ek_t *e, ek_hot_host_t *h) {
  ek_platform_t *p = ek_hot_host_platform(e);
  ek_temp_t scratch = ek_scratch_begin(ek_hot_host_arena(e));
  u32 kept = 0;
  for (u32 i = 0; i < h->old_count; i++) {
    sp_str_t path = { .data = h->old_files[i], .len = h->old_lens[i] };
    ek_err_t err = ek_platform_file_delete(p, scratch.arena, path);
    if (err != EK_OK && err != EK_ERR_NOT_FOUND) {
      if (kept != i) {
        EK_MEM_COPY(h->old_files[kept], h->old_files[i], h->old_lens[i] + 1u);
        h->old_lens[kept] = h->old_lens[i];
      }
      kept++;
    }
  }
  h->old_count = kept;
  ek_temp_end(scratch);
}

static void ek_hot_queue_delete(ek_t *e, ek_hot_host_t *h, sp_str_t path) {
  if (!path.len || path.len >= EK_HOT_PATH_MAX) return;
  ek_platform_t *p = ek_hot_host_platform(e);
  ek_temp_t scratch = ek_scratch_begin(ek_hot_host_arena(e));
  ek_err_t err = ek_platform_file_delete(p, scratch.arena, path);
  ek_temp_end(scratch);
  if (err == EK_OK || err == EK_ERR_NOT_FOUND) return;
  if (h->old_count < EK_HOT_OLD_MAX) {
    ek_hot_copy_str(h->old_files[h->old_count], EK_HOT_PATH_MAX, &h->old_lens[h->old_count], path);
    h->old_count++;
  }
}

// The new code's state from the old one's, when the struct changed: field by field, in new memory (the old stays where
// it is until the arena goes: a few bytes a reload, and pointers to other things in it still hold).
static void ek_hot_convert_state(ek_t *e, ek_hot_host_t *h, const ek_type_t *old_type, const ek_type_t *new_type) {
  if (!h->game || ek_type_same_layout(old_type, new_type)) return;
  void *state = ek_arena_push(ek_arena(e), new_type->size, new_type->align);
  ek_reflect_convert(new_type, state, old_type, h->game);
  h->game = state;
  ek_hot_host_stop_loop(e); // its snapshot has the old struct
  EK_LOG(EK_LOG_INFO, "hot", "{} changed ({} bytes, now {}): its fields came over by name", sp_fmt_cstr(new_type->name), sp_fmt_uint(old_type->size), sp_fmt_uint(new_type->size));
}

static bool ek_hot_load_module(ek_t *e, ek_hot_host_t *h, u64 new_seq, sp_str_t mod_name, bool is_reload) {
  c8 full[EK_HOT_PATH_MAX];
  u32 full_len = 0;
  bool is_abs = mod_name.len > 0 && (mod_name.data[0] == '/' || (mod_name.len > 1 && mod_name.data[1] == ':'));
  if (is_abs || !h->dir_len) {
    if (!ek_hot_copy_str(full, sizeof(full), &full_len, mod_name)) return false;
  } else {
    sp_str_r joined = sp_fmt_buf(full, sizeof(full), "{}/{}", sp_fmt_str(((sp_str_t){ h->dir, h->dir_len })), sp_fmt_str(mod_name));
    if (joined.err || joined.value.len >= sizeof(full)) return false;
    full[joined.value.len] = '\0';
    full_len = joined.value.len;
  }

  ek_temp_t kept = ek_scratch_begin(ek_hot_host_arena(e));
  const ek_type_t *old_type = NULL; // copied: the original goes with the old module
  if (is_reload) {
    if (h->before_reload) h->before_reload(e, h->game);
    if (h->state_type) old_type = ek_type_clone(kept.arena, h->state_type());
    ek_hot_host_prepare_unload(e);
    if (h->lib && !h->keep_images) {
      ek_platform_library_close(h->lib);
      ek_hot_queue_delete(e, h, (sp_str_t){ h->current_mod, h->current_mod_len });
    }
    h->lib = NULL;
    h->init = NULL;
    h->frame = NULL;
    h->shutdown = NULL;
    h->before_reload = NULL;
    h->after_reload = NULL;
    h->state_type = NULL;
  }

  void *lib = ek_platform_library_open(full);
  if (!lib) {
    EK_LOG(EK_LOG_ERROR, "hot", "failed to open module {}", sp_fmt_cstr(full));
    ek_temp_end(kept);
    return false;
  }
  ek_hot_init_fn *init = NULL;
  ek_hot_frame_fn *frame = NULL;
  ek_hot_shutdown_fn *shutdown = NULL;
  ek_hot_hook_fn *before_reload = NULL;
  ek_hot_hook_fn *after_reload = NULL;
  if (!ek_hot_sym(lib, "ek_game_init", &init) || !ek_hot_sym(lib, "ek_game_frame", &frame) ||
      !ek_hot_sym(lib, "ek_game_shutdown", &shutdown) || init == ek_game_init) {
    EK_LOG(EK_LOG_ERROR, "hot", "module {} missing ek_game_init/frame/shutdown", sp_fmt_cstr(full));
    ek_platform_library_close(lib);
    ek_temp_end(kept);
    return false;
  }
  ek_hot_sym(lib, "ek_game_before_reload", &before_reload);
  ek_hot_sym(lib, "ek_game_after_reload", &after_reload);
  ek_hot_sym(lib, "ek_game_state_type", &h->state_type);

  h->lib = lib;
  h->init = init;
  h->frame = frame;
  h->shutdown = shutdown;
  h->before_reload = before_reload;
  h->after_reload = after_reload;
  h->seq = new_seq;
  EK_MEM_COPY(h->current_mod, full, full_len + 1u);
  h->current_mod_len = full_len;
  if (is_reload) {
    h->reload_count++;
    ek_hot_host_mark_reloaded(e, true, h->reload_count);
    EK_LOG(EK_LOG_INFO, "hot", "reloaded {} (version {})", sp_fmt_str(mod_name), sp_fmt_uint(h->reload_count));
    if (old_type && h->state_type) ek_hot_convert_state(e, h, old_type, h->state_type());
    if (h->after_reload) h->after_reload(e, h->game);
  } else {
    EK_LOG(EK_LOG_INFO, "hot", "loaded {}", sp_fmt_str(mod_name));
  }
  ek_temp_end(kept);
  ek_hot_try_delete_old(e, h);
  return true;
}

static bool ek_hot_check_sentinel(ek_t *e, ek_hot_host_t *h, bool force_read, bool is_reload) {
  ek_platform_t *p = ek_hot_host_platform(e);
  sp_str_t sentinel = { .data = h->sentinel, .len = h->sentinel_len };
  ek_temp_t scratch = ek_scratch_begin(ek_hot_host_arena(e));
  ek_file_info_t info = {0};
  if (ek_platform_file_info(p, scratch.arena, sentinel, &info) != EK_OK) {
    ek_temp_end(scratch);
    return false;
  }
  bool changed = force_read || info.modified != h->sentinel_mtime || info.modified_ns != h->sentinel_ns ||
                 info.size != h->sentinel_size;
  if (!changed) {
    ek_temp_end(scratch);
    return false;
  }
  sp_mem_slice_t bytes = {0};
  if (ek_platform_file_read(p, scratch.arena, sentinel, &bytes) != EK_OK || !bytes.len) {
    ek_temp_end(scratch);
    return false;
  }
  u64 seq = 0;
  sp_str_t mod = {0};
  bool parsed = ek_hot_parse_sentinel((sp_str_t){ .data = (const c8 *)bytes.data, .len = (u32)bytes.len }, &seq, &mod);
  if (!parsed) {
    ek_temp_end(scratch);
    return false;
  }
  h->sentinel_mtime = info.modified;
  h->sentinel_ns = info.modified_ns;
  h->sentinel_size = info.size;
  bool ok = true;
  if (force_read || seq != h->seq) {
    ok = ek_hot_load_module(e, h, seq, mod, is_reload);
  }
  ek_temp_end(scratch);
  return ok;
}

static void ek_hot_host_tick_cb(ek_t *e, void *user) {
  ek_hot_host_t *h = user;
  ek_hot_host_mark_reloaded(e, false, h->reload_count);
  u64 now = ek_platform_time_ns();
  if (ek_hot_host_is_headless(e) || now - h->last_poll_ns >= 100000000ull) {
    h->last_poll_ns = now;
    ek_hot_check_sentinel(e, h, false, true);
  }
  if (!ek_hot_host_is_replaying(e) && ek_key_pressed(e, EK_KEY_R) &&
      (ek_mods(e) & (EK_MOD_CTRL | EK_MOD_SHIFT)) == (EK_MOD_CTRL | EK_MOD_SHIFT)) {
    EK_LOG(EK_LOG_INFO, "hot", "soft restart (Ctrl+Shift+R)");
    h->game = ek_hot_host_soft_restart(e, h->game, h->init, h->shutdown);
  }
}

void *ek_game_init(ek_t *e) {
  ek_arena_t *arena = ek_hot_host_arena(e);
  ek_platform_t *p = ek_hot_host_platform(e);
  ek_hot_host_t *h = EK_PUSH(arena, ek_hot_host_t);

  sp_str_t keep = ek_platform_env(p, "EK_HOT_KEEP_IMAGES");
  h->keep_images = keep.len > 0 && !sp_str_equal_cstr(keep, "0");

  sp_str_t sentinel = ek_platform_env(p, "EK_HOT_FILE");
  if (!sentinel.len && ek_platform_arg_count(p) > 0) {
    sentinel = ek_platform_arg(p, 0);
  }
  if (!sentinel.len) {
    EK_LOG(EK_LOG_ERROR, "hot", "no game module specified (set EK_HOT_FILE or pass <game>.hot)");
    ek_hot_host_fail(e);
    return NULL;
  }
  if (!ek_hot_copy_str(h->sentinel, sizeof(h->sentinel), &h->sentinel_len, sentinel)) {
    EK_LOG(EK_LOG_ERROR, "hot", "sentinel path too long");
    ek_hot_host_fail(e);
    return NULL;
  }
  sp_str_t parent = ek_path_parent(sentinel);
  if (parent.len) ek_hot_copy_str(h->dir, sizeof(h->dir), &h->dir_len, parent);

  sp_str_t stem = ek_path_stem(sentinel);
  if (stem.len) ek_platform_io_set_app(p, (sp_str_t){0}, stem);

  if (!ek_hot_check_sentinel(e, h, true, false) || !h->init) {
    ek_hot_host_fail(e);
    return NULL;
  }
  h->last_poll_ns = ek_platform_time_ns();
  ek_hot_host_set_tick(e, ek_hot_host_tick_cb, h);
  h->game = h->init(e);
  return h;
}

void ek_game_frame(ek_t *e, void *state) {
  ek_hot_host_t *h = state;
  if (!h || !h->frame) return;
  h->frame(e, h->game);
}

void ek_game_shutdown(ek_t *e, void *state) {
  ek_hot_host_t *h = state;
  if (!h) return;
  if (h->shutdown) h->shutdown(e, h->game);
  ek_hot_host_prepare_unload(e);
  if (h->lib && !h->keep_images) {
    ek_platform_library_close(h->lib);
    h->lib = NULL;
  }
  ek_hot_try_delete_old(e, h);
}
