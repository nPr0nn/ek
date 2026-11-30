static bool ek_path_sep(c8 c) {
  return c == '/' || c == '\\';
}

// The path without trailing separators (a root keeps its own).
static sp_str_t ek_path_trim(sp_str_t path) {
  u32 root = ek_path_root_len(path);
  while (path.len > root && ek_path_sep(path.data[path.len - 1])) path.len--;
  return path;
}

u32 ek_path_root_len(sp_str_t path) {
  if (path.len >= 2 && ek_path_sep(path.data[0]) && ek_path_sep(path.data[1])) {
    // \\server\share\: the root runs through the share's separator.
    u32 i = 2, parts = 0;
    while (i < path.len && parts < 2) {
      while (i < path.len && !ek_path_sep(path.data[i])) i++;
      parts++;
      if (i < path.len) i++;
    }
    return i;
  }
  if (path.len >= 1 && ek_path_sep(path.data[0])) return 1;
  bool letter = path.len >= 2 && path.data[1] == ':' &&
                ((path.data[0] >= 'a' && path.data[0] <= 'z') || (path.data[0] >= 'A' && path.data[0] <= 'Z'));
  if (letter) return path.len >= 3 && ek_path_sep(path.data[2]) ? 3u : 2u;
  return 0;
}

bool ek_path_is_absolute(sp_str_t path) {
  u32 root = ek_path_root_len(path);
  // "C:x" is relative to drive C's working directory: not absolute.
  return root > 0 && !(root == 2 && path.data[1] == ':');
}

sp_str_t ek_path_name(sp_str_t path) {
  path = ek_path_trim(path);
  u32 root = ek_path_root_len(path);
  u32 at = path.len;
  while (at > root && !ek_path_sep(path.data[at - 1])) at--;
  return (sp_str_t){ .data = path.data + at, .len = path.len - at };
}

sp_str_t ek_path_ext(sp_str_t path) {
  sp_str_t name = ek_path_name(path);
  u32 at = name.len;
  while (at > 0 && name.data[at - 1] != '.') at--;
  if (at <= 1) return (sp_str_t){ .data = name.data + name.len, .len = 0 }; // none, or a leading dot
  return (sp_str_t){ .data = name.data + at - 1, .len = name.len - at + 1 };
}

sp_str_t ek_path_stem(sp_str_t path) {
  sp_str_t name = ek_path_name(path);
  name.len -= ek_path_ext(path).len;
  return name;
}

sp_str_t ek_path_parent(sp_str_t path) {
  path = ek_path_trim(path);
  u32 root = ek_path_root_len(path);
  u32 at = path.len;
  while (at > root && !ek_path_sep(path.data[at - 1])) at--;
  // Then the separators before the name, keeping the root's.
  while (at > root && ek_path_sep(path.data[at - 1])) at--;
  return (sp_str_t){ .data = path.data, .len = at };
}

static c8 ek_path_lower(c8 c) {
  return c >= 'A' && c <= 'Z' ? (c8)(c - 'A' + 'a') : c;
}

bool ek_path_has_ext(sp_str_t path, sp_str_t ext) {
  sp_str_t have = ek_path_ext(path);
  if (have.len != ext.len || !ext.len) return false;
  for (u32 i = 0; i < ext.len; i++) {
    if (ek_path_lower(have.data[i]) != ek_path_lower(ext.data[i])) return false;
  }
  return true;
}

sp_str_t ek_path_join(ek_arena_t *arena, sp_str_t a, sp_str_t b) {
  if (!a.len || ek_path_is_absolute(b)) a = (sp_str_t){0};
  a = ek_path_trim(a);
  bool sep = a.len && !ek_path_sep(a.data[a.len - 1]) && !(a.len == 2 && a.data[1] == ':');
  while (b.len && a.len && ek_path_sep(b.data[0])) { // "a" + "/b": one separator
    b.data++;
    b.len--;
  }
  u32 len = a.len + (sep ? 1u : 0u) + b.len;
  c8 *out = ek_arena_push(arena, (u64)len + 1, 1);
  if (a.len) sp_mem_copy(out, a.data, a.len);
  if (sep) out[a.len] = '/';
  if (b.len) sp_mem_copy(out + len - b.len, b.data, b.len);
  return (sp_str_t){ .data = out, .len = len };
}

sp_str_t ek_path_normalize(ek_arena_t *arena, sp_str_t path) {
  u32 root = ek_path_root_len(path);
  // Parts can't outnumber half the bytes, plus one.
  sp_str_t *parts = EK_PUSH_ARRAY(arena, sp_str_t, path.len / 2u + 1u);
  u32 count = 0;
  u32 i = root;
  while (i < path.len) {
    u32 start = i;
    while (i < path.len && !ek_path_sep(path.data[i])) i++;
    sp_str_t part = { .data = path.data + start, .len = i - start };
    if (i < path.len) i++;
    if (!part.len || (part.len == 1 && part.data[0] == '.')) continue;
    bool up = part.len == 2 && part.data[0] == '.' && part.data[1] == '.';
    if (up) {
      bool last_up = count && parts[count - 1].len == 2 && parts[count - 1].data[0] == '.' && parts[count - 1].data[1] == '.';
      if (count && !last_up) {
        count--;
        continue;
      }
      if (root) continue; // nothing above a root
    }
    parts[count++] = part;
  }
  u32 len = root;
  for (u32 p = 0; p < count; p++) len += parts[p].len + (p ? 1u : 0u);
  if (!len) return sp_str_lit(".");
  c8 *out = ek_arena_push(arena, (u64)len + 1, 1);
  for (u32 r = 0; r < root; r++) out[r] = ek_path_sep(path.data[r]) ? '/' : path.data[r];
  u32 at = root;
  for (u32 p = 0; p < count; p++) {
    if (p) out[at++] = '/';
    sp_mem_copy(out + at, parts[p].data, parts[p].len);
    at += parts[p].len;
  }
  return (sp_str_t){ .data = out, .len = len };
}

static bool ek_path_word_is(sp_str_t s, const c8 *word) {
  u32 n = 0;
  while (word[n]) n++;
  if (s.len != n) return false;
  for (u32 i = 0; i < n; i++) {
    if (ek_path_lower(s.data[i]) != word[i]) return false;
  }
  return true;
}

bool ek_path_is_portable_name(sp_str_t name) {
  if (!name.len || name.len > 128) return false;
  if (name.data[0] == '.' || name.data[0] == ' ') return false;
  c8 last = name.data[name.len - 1];
  if (last == '.' || last == ' ') return false;
  for (u32 i = 0; i < name.len; i++) {
    u8 c = (u8)name.data[i];
    if (c < 0x20 || c == 0x7F) return false;
    switch (c) {
      case '<': case '>': case ':': case '"': case '/': case '\\': case '|': case '?': case '*': return false;
      default: break;
    }
  }
  // Windows device names, with any extension ("con.txt" too).
  sp_str_t base = name;
  for (u32 i = 0; i < name.len; i++) {
    if (name.data[i] == '.') {
      base.len = i;
      break;
    }
  }
  if (ek_path_word_is(base, "con") || ek_path_word_is(base, "prn") || ek_path_word_is(base, "aux") ||
      ek_path_word_is(base, "nul")) {
    return false;
  }
  if (base.len == 4 && base.data[3] >= '1' && base.data[3] <= '9') {
    sp_str_t three = { .data = base.data, .len = 3 };
    if (ek_path_word_is(three, "com") || ek_path_word_is(three, "lpt")) return false;
  }
  return true;
}
