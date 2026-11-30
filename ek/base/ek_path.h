#ifndef EK_PATH_H
#define EK_PATH_H

#include "base/ek_arena.h"

// Paths as string slices. The parts are views into the path (no allocation,
// no static buffers); join and normalize allocate from the arena they take.
// Both '/' and '\' separate, since Windows paths arrive either way, and
// trailing separators are ignored ("a/b/" names "b").
//
//   "data/hero.png"   name "hero.png"  stem "hero"  ext ".png"  parent "data"
//   "archive.tar.gz"  stem "archive.tar"  ext ".gz"
//   ".bashrc"         stem ".bashrc"  ext ""  (a leading dot is part of the name)
//   "/x"              parent "/"       "C:\x" parent "C:\"      "x" parent ""

sp_str_t ek_path_name(sp_str_t path);
sp_str_t ek_path_stem(sp_str_t path);
sp_str_t ek_path_ext(sp_str_t path);
sp_str_t ek_path_parent(sp_str_t path);
// ext with its dot (".png"), compared ignoring ASCII case.
bool     ek_path_has_ext(sp_str_t path, sp_str_t ext);
// "/x", "C:\x" or "C:/x", "\\server\share".
bool     ek_path_is_absolute(sp_str_t path);
// How many bytes of the path are its root: "/" 1, "C:/" 3, "C:" 2, "//server/share/" all of it, relative 0.
u32      ek_path_root_len(sp_str_t path);
// a, then b, with one '/' between; b when it is absolute or a is empty.
sp_str_t ek_path_join(ek_arena_t *arena, sp_str_t a, sp_str_t b);
// '/' separators, no "." or empty parts, ".." folded into the part before it
// (kept at the start of a relative path, dropped at a root), no trailing
// separator. "" becomes ".".
sp_str_t ek_path_normalize(ek_arena_t *arena, sp_str_t path);
// A file name every platform accepts as it is, for save names: 1 to 128
// bytes of UTF-8, none of < > : " / \ | ? * or control characters, no
// leading dot or space, no trailing dot or space, not a Windows device name
// (CON, PRN, AUX, NUL, COM1-9, LPT1-9, with or without an extension).
bool     ek_path_is_portable_name(sp_str_t name);

#endif
