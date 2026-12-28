#ifndef EK_REFLECT_H
#define EK_REFLECT_H

#include "base/ek_arena.h"
#include "base/ek_math.h"

// Reflection: what a struct is made of, as data. Describe a struct once, and saves, settings files, network messages,
// the inspector (ek_ui_inspect) and hot reload read and write it without code of their own.
//
//   typedef enum { SWORD, BOW } weapon_t;
//   EK_REFLECT_ENUM(weapon_t, EK_VALUE(SWORD), EK_VALUE(BOW));
//
//   typedef struct {
//     ek_vec2_t pos;
//     f32 speed;
//     weapon_t weapon;
//     c8 name[24];
//     u32 items[16], item_count;
//     ek_texture_t skin;
//   } player_t;
//   EK_REFLECT(player_t,
//     EK_FIELD(ek_vec2_t, pos, .min = -1000, .max = 1000, .step = 0.01),
//     EK_FIELD(f32, speed, .max = 400, .help = "pixels a second"),
//     EK_FIELD(weapon_t, weapon),
//     EK_FIELD(c8, name),
//     EK_FIELD(u32, items, .len = "item_count"),
//     EK_FIELD(u32, item_count),
//     EK_FIELD_RAW(skin));
//
//   ek_reflect_to_json(arena, EK_TYPE(player_t), &player);
//
// The struct stays an ordinary one. A field of the wrong type doesn't compile; one missing from the list stops dev
// builds on first use (ek_type_check: it finds the hole, unless it is small enough to pass for padding). Field types are
// bool, c8, u8 to u64, s8 to s64, f32, f64, enums and structs described the same way, and one-dimensional arrays of
// them. A c8 array is text, ending at its first 0. Anything else (pointers, handles, unions) is EK_FIELD_RAW: hot reload
// carries it over as bytes, everything else leaves it out.

typedef enum {
  EK_TYPE_NONE,
  EK_TYPE_BOOL,
  EK_TYPE_CHAR,
  EK_TYPE_U8, EK_TYPE_U16, EK_TYPE_U32, EK_TYPE_U64,
  EK_TYPE_S8, EK_TYPE_S16, EK_TYPE_S32, EK_TYPE_S64,
  EK_TYPE_F32, EK_TYPE_F64,
  EK_TYPE_RAW,
  EK_TYPE_ENUM,
  EK_TYPE_STRUCT,
} ek_type_kind_t;

enum {
  EK_FIELD_NO_SAVE   = 1u << 0, // not in saves or JSON
  EK_FIELD_NO_SEND   = 1u << 1, // not in network messages
  EK_FIELD_HIDDEN    = 1u << 2, // not in the inspector
  EK_FIELD_READ_ONLY = 1u << 3, // shown there, not changed
};

typedef struct ek_type ek_type_t;
typedef const ek_type_t *ek_type_fn(void);

typedef struct {
  const c8 *name;
  ek_type_fn *type_fn;   // ek_field_type reads these two
  const ek_type_t *type;
  u32 offset, count;     // count: of an array's elements, else 1
  // Yours to set, in EK_FIELD:
  f64 min, max;          // files and messages can't take the value outside (max > min; a struct's go for all inside it)
  f64 step;              // with min and max: messages round to it and take fewer bits; the inspector moves by it
  const c8 *len;         // arrays: the field that says how many elements are in use; it never ends up over count
  const c8 *was;         // the field's old name, in older saves and before a hot reload
  const c8 *label, *help;
  u32 flags;             // EK_FIELD_*
} ek_field_t;

typedef struct {
  const c8 *name;
  s64 value;
} ek_type_value_t;

struct ek_type {
  const c8 *name;
  ek_type_kind_t kind;
  u32 size, align;
  const ek_field_t *fields;      // STRUCT
  const ek_type_value_t *values; // ENUM
  u32 count;                     // of either
};

#define EK_TYPE(T) (ek_type_of_##T())

#define EK_REFLECT(T, ...)                                                                                      \
  static inline const ek_type_t *ek_type_of_##T(void) {                                                         \
    typedef T ek_self_t;                                                                                        \
    static const ek_field_t fields[] = { __VA_ARGS__ };                                                         \
    static const ek_type_t type = { .name = #T, .kind = EK_TYPE_STRUCT, .size = (u32)sizeof(ek_self_t),         \
                                    .align = (u32)_Alignof(ek_self_t), .fields = fields,                        \
                                    .count = (u32)EK_ARRAY_COUNT(fields) };                                     \
    return &type;                                                                                               \
  }                                                                                                             \
  struct ek_reflected_##T

#define EK_REFLECT_MEMBER(name_) (((ek_self_t *)0)->name_)

// The _Generic is 1 when the member is a T or an array of them, and a negative array size otherwise: "speed isn't an s32".
#define EK_FIELD(T, name_, ...)                                                                                 \
  { .name = #name_, .type_fn = ek_type_of_##T, .offset = (u32)offsetof(ek_self_t, name_),                       \
    .count = (u32)(sizeof(EK_REFLECT_MEMBER(name_)) / sizeof(T) *                                               \
                   sizeof(c8[_Generic(EK_REFLECT_MEMBER(name_), T: 1, T *: 1, default: -1)])),                  \
    __VA_ARGS__ }

#define EK_FIELD_RAW(name_)                                                                                     \
  { .name = #name_, .type_fn = ek_type_of_raw, .offset = (u32)offsetof(ek_self_t, name_),                       \
    .count = (u32)sizeof(EK_REFLECT_MEMBER(name_)) }

#define EK_REFLECT_ENUM(T, ...)                                                                                 \
  static inline const ek_type_t *ek_type_of_##T(void) {                                                         \
    static const ek_type_value_t values[] = { __VA_ARGS__ };                                                    \
    static const ek_type_t type = { .name = #T, .kind = EK_TYPE_ENUM, .size = (u32)sizeof(T),                   \
                                    .align = (u32)_Alignof(T), .values = values,                                \
                                    .count = (u32)EK_ARRAY_COUNT(values) };                                     \
    return &type;                                                                                               \
  }                                                                                                             \
  struct ek_reflected_##T
#define EK_VALUE(X) { #X, (s64)(X) }

const ek_type_t *ek_type_of_bool(void);
#define ek_type_of__Bool ek_type_of_bool // bool is a macro: this is what it becomes inside another one
const ek_type_t *ek_type_of_c8(void);
const ek_type_t *ek_type_of_u8(void);
const ek_type_t *ek_type_of_u16(void);
const ek_type_t *ek_type_of_u32(void);
const ek_type_t *ek_type_of_u64(void);
const ek_type_t *ek_type_of_s8(void);
const ek_type_t *ek_type_of_s16(void);
const ek_type_t *ek_type_of_s32(void);
const ek_type_t *ek_type_of_s64(void);
const ek_type_t *ek_type_of_f32(void);
const ek_type_t *ek_type_of_f64(void);
const ek_type_t *ek_type_of_raw(void);

EK_REFLECT(ek_vec2_t, EK_FIELD(f32, x), EK_FIELD(f32, y));
EK_REFLECT(ek_vec3_t, EK_FIELD(f32, x), EK_FIELD(f32, y), EK_FIELD(f32, z));
EK_REFLECT(ek_vec4_t, EK_FIELD(f32, x), EK_FIELD(f32, y), EK_FIELD(f32, z), EK_FIELD(f32, w));
EK_REFLECT(ek_quat_t, EK_FIELD(f32, x), EK_FIELD(f32, y), EK_FIELD(f32, z), EK_FIELD(f32, w));
EK_REFLECT(ek_rect_t, EK_FIELD(f32, x), EK_FIELD(f32, y), EK_FIELD(f32, width), EK_FIELD(f32, height));
EK_REFLECT(ek_color_t, EK_FIELD(u8, r), EK_FIELD(u8, g), EK_FIELD(u8, b), EK_FIELD(u8, a));

// ---------------------------------------------------------------------------
// Types

static inline const ek_type_t *ek_field_type(const ek_field_t *f) { return f->type ? f->type : f->type_fn(); }
const ek_field_t *ek_type_field(const ek_type_t *type, sp_str_t name); // NULL: no such field
// What is wrong with a description, in arena: a field left out, a name twice, a .len that isn't a number. Empty: nothing.
// The functions below check their type in dev builds and stop there.
sp_str_t ek_type_check(ek_arena_t *arena, const ek_type_t *type);
// The same for two types only if they mean the same: names, kinds, counts, limits, all the way down. Order counts too.
u64 ek_type_hash(const ek_type_t *type);
// Both lay the same fields out at the same places: one's memory can be read as the other. (The hash is about meaning,
// and leaves offsets, sizes and raw fields' kinds out of it.)
bool ek_type_same_layout(const ek_type_t *a, const ek_type_t *b);
// The whole description copied into arena: nothing in it points outside.
const ek_type_t *ek_type_clone(ek_arena_t *arena, const ek_type_t *type);
sp_str_t ek_type_value_name(const ek_type_t *type, const void *value); // an enum's value; empty: not one of its names
u32 ek_field_used(const ek_type_t *type, const ek_field_t *f, const void *value); // of a field's count: what .len says

// ---------------------------------------------------------------------------
// Values. A value being read must already hold something (zero, or your defaults): fields the source hasn't got keep it.

// src, of one type, into dst, of another: fields match by name (or .was), numbers convert and stop at the new type's
// limits, enums match by name, arrays and text are cut to what fits. Hot reload uses it when a struct changed.
void ek_reflect_convert(const ek_type_t *dst_type, void *dst, const ek_type_t *src_type, const void *src);

// A save: the description and the value together, so a newer build reads it whatever changed since (fields added,
// removed, moved, renamed with .was, resized). version is yours, for changes of meaning; it comes back from the load.
sp_mem_slice_t ek_reflect_save(ek_arena_t *arena, const ek_type_t *type, const void *value, u32 version);
// Damaged or foreign bytes give EK_ERR_INVALID_DATA and leave value alone. What loads is within the fields' limits, and
// finite. version may be NULL.
ek_err_t ek_reflect_load(const ek_type_t *type, void *value, sp_mem_slice_t bytes, u32 *version);
// The description in a save, for a reader that decides by it what to load (how many of something). NULL: not a save.
const ek_type_t *ek_reflect_saved_type(ek_arena_t *arena, sp_mem_slice_t bytes);

// The same as text, for settings and files people edit: JSON (reading also takes // comments and trailing commas).
// Floats come back bit for bit. Names it doesn't know are skipped with a warning.
sp_str_t ek_reflect_to_json(ek_arena_t *arena, const ek_type_t *type, const void *value);
typedef struct {
  u32 line; // 0: nothing is wrong
  c8 what[120];
} ek_json_error_t;
bool ek_reflect_from_json(const ek_type_t *type, void *value, sp_str_t text, ek_json_error_t *error); // error may be NULL

// Messages: only what differs from base (NULL: from zero), in as few bits as the limits allow, no names. Both ends need
// the same description (compare ek_type_hash once) and the same base. The bytes written; 0 when nothing differs, -1 when
// it doesn't fit in cap.
s32 ek_reflect_pack(const ek_type_t *type, const void *value, const void *base, void *out, u32 cap);
// value holds the base and becomes the new value. False, and nothing changed, when the bytes aren't such a message.
bool ek_reflect_unpack(const ek_type_t *type, void *value, const void *bytes, u32 len);

#endif
