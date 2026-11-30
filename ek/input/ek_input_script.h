#ifndef EK_INPUT_SCRIPT_H
#define EK_INPUT_SCRIPT_H

#include "input/ek_input.h"

// Input scripts: frames of input as text. One format for recordings
// (EK_RECORD writes one), replays (EK_REPLAY plays one back) and the scripts
// people and agents write by hand, so a recording can be read, diffed and
// edited like any script.
//
//   # a comment, to the end of the line
//   <frame> <command> [arguments]
//
// <frame> counts game frames from 0 (the first ek_game_frame); +N means N
// frames after the previous line. Lines may come in any order: each frame's
// lines run in file order. Frame times default to 1/60 s.
//
//   dt <seconds>                    frame time from this frame on (exact floats: see ek_script_f32)
//   fps <n>                         dt 1/n
//   key_down <KEY> [repeat] [mods <m>]
//   key_up <KEY> [mods <m>]
//   key <KEY> [mods <m>]            down this frame, up the next
//   text "<string>"                 typed text: \" \\ \n \t \u{1F600} escapes. Keys type nothing
//                                   by themselves (the keyboard layout would): add text lines
//   mouse_move <x> <y> [<dx> <dy>]  dx dy default to the move from the last position
//   mouse_down <button> [<x> <y>] [mods <m>]
//   mouse_up <button> [<x> <y>] [mods <m>]
//   click <button> [<x> <y>]        down this frame, up the next
//   wheel <x> <y>                   notches
//   mouse_enter <x> <y>
//   mouse_leave <x> <y>
//   pad_connect <slot> <KIND> [caps <c>]   a gamepad in slot 0..7 (KIND: an ek_pad_kind_name, "PS5")
//   pad_disconnect <slot>
//   pad_down <slot> <BUTTON>        an ek_pad_button_name: SOUTH, LEFT_SHOULDER, DPAD_UP ...
//   pad_up <slot> <BUTTON>
//   pad_press <slot> <BUTTON>       down this frame, up the next
//   pad_axis <slot> <AXIS> <value>  an ek_pad_axis_name: LEFT_X, RIGHT_TRIGGER, GYRO_Z ...
//   resize <width> <height>         the window size the game sees, in pixels
//   scale <scale>
//   focus_gained | focus_lost | window_state | quit
//   screenshot <path>               after this frame renders (a quoted path is taken as is)
//   drop <x> <y> "<path>"           a file dropped on the window there (taken as is: no quotes or
//                                   line breaks in it)
//   monitors_changed
//
// KEY is an ek_key_name ("A", "LEFT_SHIFT", "F5"; any case); button is left,
// right, middle, back or forward; mods joins shift, ctrl, alt, super, caps and
// num with '+'; caps joins rumble, light, motion and touchpad. Numbers are decimal, or bits:XXXXXXXX for a float's exact bits.

typedef enum {
  EK_SCRIPT_EVENT,
  EK_SCRIPT_DT,
  EK_SCRIPT_SCREENSHOT,
  EK_SCRIPT_DROP, // event (FILE_DROPPED, its x and y) and path
} ek_script_kind_t;

typedef struct {
  u64 frame;
  ek_script_kind_t kind;
  u32 line; // in the source text, for messages
  ek_event_t event;
  f32 dt;
  sp_str_t path; // screenshots and drops: points into the source text
} ek_script_item_t;

// Items sorted by frame (file order within a frame). Screenshot paths point
// into the parsed text, which must outlive the script.
typedef struct {
  const ek_script_item_t *items;
  u64 count;
} ek_script_t;

typedef struct {
  u32 line;
  c8 message[128];
} ek_script_error_t;

// The script in arena; scratch only during the call. EK_ERR_INVALID_DATA and
// the first error's line and message when the text doesn't parse.
ek_err_t ek_script_parse(ek_arena_t *arena, ek_arena_t *scratch, sp_str_t text, ek_script_t *out,
                         ek_script_error_t *error);

// Text being written: a fixed buffer the caller owns. Appends that don't fit
// set full and write nothing more.
typedef struct {
  c8 *data;
  u64 len, cap;
  bool full;
} ek_script_text_t;

// What a recording starts with: a comment and the window the game saw.
void ek_script_write_header(ek_script_text_t *out, u32 width, u32 height, f32 scale);
// One frame: a dt line when dt differs from prev_dt (bit for bit), then
// every event. Events this format can't express are skipped.
void ek_script_write_frame(ek_script_text_t *out, u64 frame, f32 dt, f32 prev_dt, ek_events_t events);

// Floats in scripts. ek_script_f32 writes the shortest decimal (up to 12
// places) that ek_script_parse_f32 reads back to the same bits, or the bits
// themselves (bits:XXXXXXXX), so recordings replay exactly.
sp_str_t ek_script_f32(f32 value, c8 buf[32]);
bool     ek_script_parse_f32(sp_str_t text, f32 *out);

// The frame time scripts start with: 1/60 s.
#define EK_SCRIPT_DEFAULT_DT ((f32)(1.0 / 60.0))

#endif
