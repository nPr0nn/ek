// Sample 12: files through ek.h. Progress kept in a save (read at start,
// written back on every change, so it counts launches across runs), notes
// written, listed and deleted as saves, packaged data read off the frame,
// what ek_path_* makes of a path, and (desktop) the working directory through
// ek_fs_*.
//
//   Space  count a click (saved)      N  write a note save      D  delete the oldest note
//   L      list the saves again       Esc quit
//
// EK_SAVE_DIR=dir puts the saves there instead of the user's data directory.
#include "ek.h"

#define FILES_NOTES 16u
#define FILES_DIR_ROWS 10u

// What the save holds: plain bytes, with a version to grow it later.
typedef struct {
  u32 version;
  u32 launches;
  u32 clicks;
} progress_t;

typedef struct {
  progress_t progress;
  bool loaded;            // the read finished (or there was no save yet)
  ek_request_t load, list, data, del;
  u32 writes_started;
  u32 notes_written;
  // The last listing, kept in the state's own arena.
  ek_arena_t *list_arena;
  ek_file_info_t *saves;
  u32 save_count;
  u64 data_size;
  ek_err_t data_err;
  c8 status[160];
  // The working directory (desktop), read once.
  ek_arena_t *fs_arena;
  sp_str_t cwd;
  ek_file_info_t *cwd_entries;
  u32 cwd_count;
} files_t;

static void files_status(files_t *s, const char *text) {
  u32 n = 0;
  while (text[n] && n + 1 < sizeof(s->status)) {
    s->status[n] = text[n];
    n++;
  }
  s->status[n] = '\0';
  EK_LOG(EK_LOG_INFO, "files", "{}", sp_fmt_cstr(s->status));
}

static void files_save_progress(ek_t *e, files_t *s) {
  // Fire and forget: the write lands even though nobody checks it; shutdown waits for it.
  ek_request_free(e, ek_save_write(e, "progress", &s->progress, sizeof(s->progress)));
  s->writes_started++;
}

static void files_relist(ek_t *e, files_t *s) {
  if (!s->list.v) s->list = ek_save_list(e);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 12 files", .width = 1280, .height = 720, .canvas_scale = EK_CANVAS_FIT })) return NULL;
  files_t *s = EK_PUSH(ek_arena(e), files_t);
  s->list_arena = ek_arena_create(EK_MB(4));
  s->fs_arena = ek_arena_create(EK_MB(4));
  ek_save_set_app(e, "ek", "12_files");
  s->load = ek_save_read(e, "progress");
  s->data = ek_data_request(e, "data/fonts/OFL.txt");
  files_relist(e, s);
  if (ek_fs_available(e) && ek_fs_working_dir(e, s->fs_arena, &s->cwd) == EK_OK) {
    ek_fs_list(e, s->fs_arena, ".", &s->cwd_entries, &s->cwd_count);
  }
  files_status(s, "loading the progress save");
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  files_t *s = state;
  if (!s) return;

  // The progress save: count this launch once it is read (or found missing).
  if (s->load.v && ek_request_status(e, s->load) != EK_REQUEST_PENDING) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = {0};
    ek_err_t err = ek_request_take(e, s->load, t.arena, &bytes);
    if (err == EK_OK && bytes.len == sizeof(progress_t)) {
      EK_MEM_COPY(&s->progress, bytes.data, sizeof(progress_t));
    } else if (err != EK_ERR_NOT_FOUND) {
      EK_LOG(EK_LOG_WARN, "files", "the progress save didn't load ({}); starting over", sp_fmt_cstr(ek_err_name(err)));
    }
    ek_temp_end(t);
    s->load = (ek_request_t){0};
    s->loaded = true;
    s->progress.version = 1;
    s->progress.launches++;
    files_save_progress(e, s);
    EK_LOG(EK_LOG_INFO, "files", "launch {}, {} clicks so far", sp_fmt_uint(s->progress.launches),
           sp_fmt_uint(s->progress.clicks));
    files_status(s, err == EK_ERR_NOT_FOUND ? "no progress save yet: a new one is written" : "progress loaded");
  }
  if (s->data.v && ek_request_status(e, s->data) != EK_REQUEST_PENDING) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = {0};
    s->data_err = ek_request_take(e, s->data, t.arena, &bytes);
    s->data_size = bytes.len;
    ek_temp_end(t);
    s->data = (ek_request_t){0};
  }
  if (s->list.v && ek_request_status(e, s->list) != EK_REQUEST_PENDING) {
    ek_arena_clear(s->list_arena);
    ek_err_t err = ek_request_take_list(e, s->list, s->list_arena, &s->saves, &s->save_count);
    if (err != EK_OK) EK_LOG(EK_LOG_WARN, "files", "listing failed: {}", sp_fmt_cstr(ek_err_name(err)));
    EK_LOG(EK_LOG_INFO, "files", "{} saves", sp_fmt_uint(s->save_count));
    s->list = (ek_request_t){0};
  }
  if (s->del.v && ek_request_status(e, s->del) != EK_REQUEST_PENDING) {
    ek_err_t err = ek_request_error(e, s->del);
    ek_request_free(e, s->del);
    s->del = (ek_request_t){0};
    files_status(s, err == EK_OK ? "deleted the oldest note" : "the delete failed");
    files_relist(e, s);
  }

  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (s->loaded && ek_key_pressed(e, EK_KEY_SPACE)) {
    s->progress.clicks++;
    files_save_progress(e, s);
  }
  if (ek_key_pressed(e, EK_KEY_N)) {
    c8 name[32], text[96];
    sp_io_mem_writer_t w;
    sp_io_mem_writer_from_buffer(&w, name, sizeof(name) - 1);
    sp_fmt_io(&w.base, "note-{}", sp_fmt_uint(s->progress.launches * 1000u + s->notes_written));
    name[w.pos] = '\0';
    sp_io_mem_writer_from_buffer(&w, text, sizeof(text));
    sp_fmt_io(&w.base, "written at {} seconds of game time", sp_fmt_float(ek_time(e)));
    ek_request_free(e, ek_save_write(e, name, text, w.pos));
    s->notes_written++;
    files_status(s, "wrote a note");
    files_relist(e, s); // runs after the write: requests keep their order
  }
  if (ek_key_pressed(e, EK_KEY_D) && !s->del.v) {
    for (u32 i = 0; i < s->save_count; i++) { // oldest first
      if (!sp_str_starts_with(s->saves[i].name, sp_str_lit("note-"))) continue;
      ek_temp_t t = ek_scratch_begin(NULL);
      s->del = ek_save_delete(e, ek_arena_cstr(t.arena, s->saves[i].name));
      ek_temp_end(t);
      break;
    }
  }
  if (ek_key_pressed(e, EK_KEY_L)) files_relist(e, s);

  const ek_color_t head = EK_COLOR(255, 200, 120, 255), text = EK_COLOR(215, 220, 230, 255),
                   dim = EK_COLOR(150, 155, 170, 255);
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(22, 24, 30, 255));
  ek_draw_text_pro(e, sp_str_lit("Files"), (ek_vec2_t){ 40, 24 },
                   &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = 32 });

  // Saves.
  f32 y = 80;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 18, head, "Progress (a save)");
  y += 28;
  if (s->loaded) {
    ek_draw_textf(e, (ek_vec2_t){ 40, y }, 16, text, "launch {}   {} clicks   {} writes this run", sp_fmt_uint(s->progress.launches),
                  sp_fmt_uint(s->progress.clicks), sp_fmt_uint(s->writes_started));
  } else {
    ek_draw_textf(e, (ek_vec2_t){ 40, y }, 16, dim, "reading...");
  }
  y += 24;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 14, dim, "{}", sp_fmt_cstr(s->status));
  y += 40;
  ek_draw_textf(e, (ek_vec2_t){ 40, y }, 18, head, "Saves ({}), oldest first", sp_fmt_uint(s->save_count));
  y += 28;
  for (u32 i = 0; i < s->save_count && i < FILES_NOTES; i++) {
    ek_draw_textf(e, (ek_vec2_t){ 40, y }, 15, text, "{}", sp_fmt_str(s->saves[i].name));
    ek_draw_textf(e, (ek_vec2_t){ 240, y }, 15, dim, "{} bytes   {}", sp_fmt_uint(s->saves[i].size),
                  sp_fmt_int(s->saves[i].modified));
    y += 21;
  }

  // Packaged data, paths, the file system.
  f32 x = 660;
  y = 80;
  ek_draw_textf(e, (ek_vec2_t){ x, y }, 18, head, "Packaged data (a request)");
  y += 28;
  if (s->data.v) ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, dim, "data/fonts/OFL.txt: reading...");
  else if (s->data_err == EK_OK) ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, text, "data/fonts/OFL.txt: {} bytes", sp_fmt_uint(s->data_size));
  else ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, text, "data/fonts/OFL.txt: {}", sp_fmt_cstr(ek_err_name(s->data_err)));
  y += 44;
  ek_draw_textf(e, (ek_vec2_t){ x, y }, 18, head, "ek_path_*");
  y += 28;
  sp_str_t path = sp_str_lit("levels/forest/../cave/map.v2.json");
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, text, "{}", sp_fmt_str(path));
  y += 21;
  ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, dim, "name {}   stem {}   ext {}", sp_fmt_str(ek_path_name(path)),
                sp_fmt_str(ek_path_stem(path)), sp_fmt_str(ek_path_ext(path)));
  y += 21;
  ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, dim, "parent {}   normalized {}", sp_fmt_str(ek_path_parent(path)),
                sp_fmt_str(ek_path_normalize(t.arena, path)));
  ek_temp_end(t);
  y += 44;
  ek_draw_textf(e, (ek_vec2_t){ x, y }, 18, head, "ek_fs_* (desktop)");
  y += 28;
  if (!s->cwd.len) {
    ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, dim, "no file system here");
  } else {
    ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, text, "{}", sp_fmt_str(s->cwd));
    y += 23;
    for (u32 i = 0; i < s->cwd_count && i < FILES_DIR_ROWS; i++) {
      ek_file_info_t f = s->cwd_entries[i];
      ek_draw_textf(e, (ek_vec2_t){ x, y }, 15, f.is_dir ? head : dim, "{}{}", sp_fmt_str(f.name),
                    sp_fmt_cstr(f.is_dir ? "/" : ""));
      y += 20;
    }
  }

  ek_draw_textf(e, (ek_vec2_t){ 40, 680 }, 15, dim, "Space count a click   N write a note   D delete the oldest note   L list   Esc quit");
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  files_t *s = state;
  if (!s) return;
  // Requests still pending: their slots go back; writes still land (the engine waits for them).
  ek_request_free(e, s->load);
  ek_request_free(e, s->list);
  ek_request_free(e, s->data);
  ek_request_free(e, s->del);
  ek_arena_destroy(s->list_arena);
  ek_arena_destroy(s->fs_arena);
}
