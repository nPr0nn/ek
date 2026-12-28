// The file dialog (ek_ui.h): the UI's widgets over ek.h's synchronous file
// system (desktop). Host side: it needs the engine. Unity fragment after
// ek_ui_engine.c.

static void ek_ui_copy(c8 *dst, u32 cap, sp_str_t s) {
  u32 n = EK_MIN(s.len, cap - 1u);
  while (n > 0 && n < s.len && ((u8)s.data[n] & 0xC0u) == 0x80u) n--; // whole characters
  EK_MEM_COPY(dst, s.data, n);
  dst[n] = 0;
}

static s32 ek_ui_name_cmp(const c8 *a, const c8 *b) {
  for (;; a++, b++) {
    c8 x = *a >= 'A' && *a <= 'Z' ? (c8)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (c8)(*b + 32) : *b;
    if (x != y || !x) return (s32)(u8)x - (s32)(u8)y;
  }
}

static bool ek_ui_filter_ok(const char *filter, sp_str_t name) {
  if (!filter || !filter[0]) return true;
  sp_str_t ext = ek_path_ext(name);
  if (ext.len && ext.data[0] == '.') ext = (sp_str_t){ ext.data + 1, ext.len - 1u };
  for (const char *f = filter; *f;) {
    u32 n = 0;
    while (f[n] && f[n] != ';') n++;
    bool same = n == ext.len;
    for (u32 i = 0; i < n && same; i++) {
      c8 x = f[i] >= 'A' && f[i] <= 'Z' ? (c8)(f[i] + 32) : f[i], y = ext.data[i] >= 'A' && ext.data[i] <= 'Z' ? (c8)(ext.data[i] + 32) : ext.data[i];
      same = x == y;
    }
    if (same) return true;
    f += n;
    if (*f == ';') f++;
  }
  return false;
}

static void ek_ui_files_list(ek_t *e, ek_ui_file_dialog_t *fd) {
  fd->count = 0;
  fd->selected = UINT32_MAX;
  ek_ui_copy(fd->listed, sizeof(fd->listed), sp_cstr_as_str(fd->dir));
  ek_ui_copy(fd->dir_edit, sizeof(fd->dir_edit), sp_cstr_as_str(fd->dir));
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_file_info_t *infos;
  u32 n = 0;
  if (ek_fs_list(e, scratch.arena, fd->dir, &infos, &n) == EK_OK) {
    for (u32 i = 0; i < n && fd->count < EK_UI_FILES; i++) {
      if (!infos[i].name.len || infos[i].name.data[0] == '.') continue; // hidden files
      if (!infos[i].is_dir && !ek_ui_filter_ok(fd->filter, infos[i].name)) continue;
      u32 j = fd->count++;
      ek_ui_copy(fd->entries[j].name, sizeof(fd->entries[j].name), infos[i].name);
      fd->entries[j].is_dir = infos[i].is_dir;
      fd->entries[j].size = infos[i].size;
      // Folders first, then by name: insertion into place.
      while (j > 0) {
        bool before = fd->entries[j].is_dir != fd->entries[j - 1u].is_dir ? fd->entries[j].is_dir
                      : ek_ui_name_cmp(fd->entries[j].name, fd->entries[j - 1u].name) < 0;
        if (!before) break;
        EK_TYPEOF(fd->entries[0]) tmp = fd->entries[j];
        fd->entries[j] = fd->entries[j - 1u];
        fd->entries[j - 1u] = tmp;
        j--;
      }
    }
  }
  ek_temp_end(scratch);
}

static void ek_ui_files_enter(ek_ui_file_dialog_t *fd, sp_str_t sub) {
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_str_t joined = sub.len ? ek_path_join(scratch.arena, sp_cstr_as_str(fd->dir), sub) : ek_path_parent(sp_cstr_as_str(fd->dir));
  if (!sub.len && !joined.len) joined = sp_str_lit("/");
  ek_ui_copy(fd->dir, sizeof(fd->dir), ek_path_normalize(scratch.arena, joined));
  ek_temp_end(scratch);
}

void ek_ui_file_dialog_open(ek_ui_t *ui, sp_str_t title, ek_ui_file_dialog_t *fd) {
  fd->listed[0] = 0; // listed again when shown
  fd->path[0] = 0;
  ek_ui_popup_open(ui, title, &(ek_ui_popup_t){ .modal = true, .centered = true });
}

bool ek_ui_file_dialog(ek_t *e, ek_ui_t *ui, sp_str_t title, ek_ui_file_dialog_t *fd) {
  if (!ek_ui_modal_begin(ui, title, EK_MIN(620.0f, ui->in.size.x / ui->in.scale - 16.0f))) return false;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  bool done = false;
  if (!ek_fs_available(e)) {
    ek_ui_text_weak(ui, sp_str_lit("There is no file system here (on the web, games keep files in saves, or take drops)."));
    if (ek_ui_button(ui, sp_str_lit("Close")).clicked) ek_ui_popup_close(ui);
    ek_ui_modal_end(ui);
    return false;
  }
  if (!fd->dir[0]) {
    ek_temp_t scratch = ek_scratch_begin(NULL);
    sp_str_t wd;
    if (ek_fs_working_dir(e, scratch.arena, &wd) == EK_OK) ek_ui_copy(fd->dir, sizeof(fd->dir), wd);
    ek_temp_end(scratch);
  }
  if (!sp_str_equal(sp_cstr_as_str(fd->listed), sp_cstr_as_str(fd->dir)) || !fd->listed[0]) ek_ui_files_list(e, fd);
  bool enter = false;
  c8 into[96] = {0};
  EK_UI_ROW(ui, .width = EK_UI_GROW()) {
    if (ek_ui_button_icon(ui, sp_str_lit("##up"), EK_UI_ICON_ARROW_UP, (sp_str_t){0}).clicked) {
      ek_ui_files_enter(fd, (sp_str_t){0});
      enter = true;
    }
    ek_ui_signal_t ps = ek_ui_text_field(ui, sp_str_lit("Folder##dir"), fd->dir_edit, sizeof(fd->dir_edit));
    if (ps.box && !ps.focused && ps.changed) {
      ek_ui_copy(fd->dir, sizeof(fd->dir), sp_cstr_as_str(fd->dir_edit));
      enter = true;
    }
    if (ek_ui_button_icon(ui, sp_str_lit("##refresh"), EK_UI_ICON_SEARCH, (sp_str_t){0}).clicked) fd->listed[0] = 0;
  }
  ek_ui_list_begin(ui, sp_str_lit("##files"), 300);
  if (!fd->count) ek_ui_text_weak(ui, sp_str_lit("  (empty)"));
  for (u32 i = 0; i < fd->count && !enter; i++) {
    c8 key[16];
    sp_str_r k = sp_fmt_buf(key, sizeof(key), "##f{}", sp_fmt_uint(i));
    ek_ui_box_t *row;
    ek_ui_signal_t s = ek_ui_row_impl(ui, ek_ui_key(ui, k.err ? (sp_str_t){0} : k.value), sp_str_lit("##file"),
                                      sp_cstr_as_str(fd->entries[i].name), fd->entries[i].is_dir ? EK_UI_ICON_FOLDER : EK_UI_ICON_FILE,
                                      i == fd->selected, 0.0f, &row);
    ek_ui_spacer(ui);
    if (!fd->entries[i].is_dir) {
      c8 size[32];
      u64 bytes = fd->entries[i].size;
      sp_str_r sz = bytes >= 1024u * 1024u ? sp_fmt_buf(size, sizeof(size), "{} MB", sp_fmt_uint(bytes / (1024u * 1024u)))
                    : bytes >= 1024u ? sp_fmt_buf(size, sizeof(size), "{} KB", sp_fmt_uint(bytes / 1024u))
                    : sp_fmt_buf(size, sizeof(size), "{} B", sp_fmt_uint(bytes));
      if (!sz.err) ek_ui_text_box(ui, (sp_str_t){0}, sz.value, &(ek_ui_text_style_t){ .color = t->text_weak }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    }
    ek_ui_box_end(ui);
    if (s.clicked) {
      fd->selected = i;
      if (!fd->entries[i].is_dir) ek_ui_copy(fd->name, sizeof(fd->name), sp_cstr_as_str(fd->entries[i].name));
      // Activated from the keyboard or a pad (or a double click): in, or chosen.
      if (ui->nav_activate || s.double_clicked) {
        if (fd->entries[i].is_dir) {
          ek_ui_copy(into, sizeof(into), sp_cstr_as_str(fd->entries[i].name));
          enter = true;
        } else {
          done = true;
        }
      }
    } else if (s.double_clicked && fd->entries[i].is_dir) {
      ek_ui_copy(into, sizeof(into), sp_cstr_as_str(fd->entries[i].name));
      enter = true;
    }
  }
  ek_ui_list_end(ui);
  if (into[0]) ek_ui_files_enter(fd, sp_cstr_as_str(into));
  EK_UI_ROW(ui, .width = EK_UI_GROW()) {
    ek_ui_text_field(ui, sp_str_lit("File name##name"), fd->name, sizeof(fd->name));
    if (ek_ui_button(ui, sp_str_lit("Cancel")).clicked) ek_ui_popup_close(ui);
    if (ek_ui_button_accent(ui, fd->save ? sp_str_lit("Save") : sp_str_lit("Open")).clicked) done = true;
  }
  if (done) {
    if (fd->name[0]) {
      ek_temp_t scratch = ek_scratch_begin(NULL);
      ek_ui_copy(fd->path, sizeof(fd->path), ek_path_join(scratch.arena, sp_cstr_as_str(fd->dir), sp_cstr_as_str(fd->name)));
      ek_temp_end(scratch);
      ek_ui_popup_close(ui);
    } else {
      done = false;
    }
  }
  ek_ui_modal_end(ui);
  return done;
}
