// The database, <out>/build.txt: files' hashes, and what steps were made from.
//
//   F <hash> <size> <sec> <nsec> <path>   a file's contents, and what it looked like then
//   S <command> <output hash> <out>       a step that succeeded, followed by its inputs:
//   D <hash> <path>
//   X <out>                               a step that started: what came before is not to be trusted
//
// Unity fragment of ek_build.c.

static sp_str_t ek_build_db_path(ek_build_t *b) {
  return EK_F(b, "{}/build.txt", EK_STR(b->out));
}

ek_build_file_t *ek_build_file(ek_build_t *b, sp_str_t path) {
  ek_build_file_t *f = sp_str_ht_get(b->files, path);
  if (f && f->seen) return f;
  ek_build_file_t now = { .seen = true };
  sp_sys_file_meta_t meta = {0};
  if (sp_fs_get_path_metadata(path, &meta) == SP_OK && meta.kind == SP_FS_KIND_FILE) {
    now.exists = true;
    now.size = meta.size;
    now.sec = meta.mtime.tv_sec;
    now.nsec = meta.mtime.tv_nsec;
    if (f && f->hash && f->size == now.size && f->sec == now.sec && f->nsec == now.nsec) {
      now.hash = f->hash;
    } else {
      // Its own arena: files can be big, and only the hash is kept.
      sp_mem_arena_t *arena = sp_mem_arena_new(sp_mem_os_new());
      sp_str_t bytes = {0};
      if (sp_fs_read(sp_mem_arena_as_allocator(arena), path, &bytes) == SP_OK) now.hash = sp_hash_bytes(bytes.data, bytes.len, 1) | 1u;
      else now.exists = false;
      sp_mem_arena_destroy(arena);
    }
  }
  if (f) {
    *f = now;
    return f;
  }
  sp_str_t kept = sp_str_copy(b->mem, path);
  sp_str_ht_insert(b->files, kept, now);
  return sp_str_ht_get(b->files, kept);
}

// A step wrote it: look again.
void ek_build_file_forget(ek_build_t *b, sp_str_t path) {
  ek_build_file_t *f = sp_str_ht_get(b->files, path);
  if (f) f->seen = false;
}

static u64 ek_build_command_hash(ek_build_t *b, const ek_build_job_t *s) {
  u64 h = sp_hash_bytes(b->compiler.data, b->compiler.len, 2);
  sp_da_for(s->args, i) h = sp_hash_bytes(s->args[i].data, s->args[i].len, h);
  return h | 1u;
}

// Takes a number and the space after it off the front of a line.
static bool ek_build_db_number(sp_str_t *line, u64 *out) {
  s32 space = sp_str_find_c8(*line, ' ');
  if (space <= 0 || !sp_parse_u64_ex(sp_str_sub(*line, 0, space), out)) return false;
  *line = sp_str_sub(*line, space + 1, (s32)line->len - space - 1);
  return true;
}

static void ek_build_db_load(ek_build_t *b) {
  sp_str_t text = {0};
  if (sp_fs_read(b->mem, ek_build_db_path(b), &text) != SP_OK) return;
  ek_build_record_t *open = SP_NULLPTR;
  sp_str_split_it_t it = sp_str_split_it(text, '\n');
  sp_str_t line = {0};
  while (sp_str_split_it_next(&it, &line)) {
    if (line.len < 3) continue;
    sp_str_t rest = sp_str_sub(line, 2, (s32)line.len - 2);
    if (line.data[0] == 'X') { // started and not known to have ended
      ek_build_record_t *r = sp_str_ht_get(b->records, rest);
      if (r) r->command = 0;
      open = SP_NULLPTR;
    } else if (line.data[0] == 'S') { // S <command> <output hash> <out>
      ek_build_record_t r = { .deps = ek_build_list(b), .hashes = sp_da_new(b->mem, u64) };
      open = SP_NULLPTR;
      if (!ek_build_db_number(&rest, &r.command) || !ek_build_db_number(&rest, &r.output)) continue;
      sp_str_ht_insert(b->records, rest, r);
      open = sp_str_ht_get(b->records, rest);
    } else if (line.data[0] == 'D' && open) { // D <hash> <path>
      u64 hash = 0;
      if (!ek_build_db_number(&rest, &hash)) continue;
      sp_da_push(open->hashes, hash);
      sp_da_push(open->deps, rest);
    } else if (line.data[0] == 'F') { // F <hash> <size> <sec> <nsec> <path>
      u64 n[4] = {0};
      bool ok = true;
      for (u32 i = 0; i < 4 && ok; i++) ok = ek_build_db_number(&rest, &n[i]);
      ek_build_file_t f = { .hash = n[0], .size = (s64)n[1], .sec = (s64)n[2], .nsec = (s64)n[3] };
      if (ok) sp_str_ht_insert(b->files, rest, f);
    }
  }
}

static void ek_build_db_write_record(sp_io_writer_t *w, sp_str_t out, const ek_build_record_t *r) {
  sp_fmt_io(w, "S {} {} {}\n", sp_fmt_uint(r->command), sp_fmt_uint(r->output), EK_STR(out));
  sp_da_for(r->deps, i) sp_fmt_io(w, "D {} {}\n", sp_fmt_uint(r->hashes[i]), EK_STR(r->deps[i]));
}

static void ek_build_db_append(ek_build_t *b, sp_str_t text) {
  sp_fs_append(ek_build_db_path(b), text, sp_sys_default_file_perms);
}

static void ek_build_db_save(ek_build_t *b) {
  sp_io_dyn_mem_writer_t w;
  sp_io_dyn_mem_writer_init(b->mem, &w);
  sp_str_ht_for(b->files, it) {
    ek_build_file_t *f = sp_str_ht_it_getp(b->files, it);
    if (!f->hash) continue;
    sp_fmt_io(&w.base, "F {} {} {} {} {}\n", sp_fmt_uint(f->hash), sp_fmt_int(f->size), sp_fmt_int(f->sec), sp_fmt_int(f->nsec),
              EK_STR(*sp_str_ht_it_getkp(b->files, it)));
  }
  sp_str_ht_for(b->records, it) {
    ek_build_record_t *r = sp_str_ht_it_getp(b->records, it);
    if (r->command) ek_build_db_write_record(&w.base, *sp_str_ht_it_getkp(b->records, it), r);
  }
  sp_str_t next = EK_F(b, "{}.new", EK_STR(ek_build_db_path(b)));
  if (ek_build_write(next, sp_io_dyn_mem_writer_as_str(&w))) ek_build_move(next, ek_build_db_path(b));
}

// A make rule: "out: a b\\\n c". Spaces in paths are escaped with a backslash.
static void ek_build_parse_depfile(ek_build_t *b, sp_str_t path, ek_build_strs_t *deps) {
  sp_str_t text = {0};
  if (sp_fs_read(b->mem, path, &text) != SP_OK) return;
  u32 i = 0;
  while (i + 1 < text.len && !(text.data[i] == ':' && (text.data[i + 1] == ' ' || text.data[i + 1] == '\\' || text.data[i + 1] == '\n'))) i++;
  i++;
  c8 *word = sp_alloc_n(b->mem, c8, SP_PATH_MAX);
  u32 len = 0;
  for (; i <= text.len; i++) {
    c8 c = i < text.len ? text.data[i] : '\n';
    if (c == '\\' && i + 1 < text.len) {
      c8 n = text.data[i + 1];
      if (n == '\n' || n == '\r') c = ' ', i += n == '\r' ? 2 : 1;
      else if (n == ' ' || n == '#') {
        if (len < SP_PATH_MAX) word[len++] = n;
        i++;
        continue;
      }
    } else if (c == '$' && i + 1 < text.len && text.data[i + 1] == '$') {
      i++;
    }
    if (c == ' ' || c == '\n' || c == '\r') {
      if (len) sp_da_push(*deps, sp_str_copy(b->mem, (sp_str_t){ word, len }));
      len = 0;
      if (c == '\n') break;
    } else if (len < SP_PATH_MAX) {
      word[len++] = c;
    }
  }
}

