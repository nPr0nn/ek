#ifndef EK_INPUT_H
#define EK_INPUT_H

#include "base/ek_math.h"
#include "platform/ek_platform.h"

// The input snapshot: what the keyboard and mouse did this frame, built once
// per frame from the platform's events (lane 0, at the start of the frame)
// and read-only after that, so every lane may read it.
//
// It is a pure function of the previous snapshot and the frame's events: no
// OS calls, no clocks. Replaying recorded events rebuilds the same snapshots.
//
// Buttons keep Handmade Hero's two numbers, whether the button ended the frame
// down and how many times it changed during it, so a tap that starts and ends
// inside one frame still counts as a press, and two taps count as two.

typedef struct {
  bool down;       // held at the end of the frame
  u8 transitions;  // down→up and up→down changes this frame (saturates at 255)
  u8 repeats;      // keys only: OS auto-repeats this frame
} ek_button_t;

// One gamepad slot. Raw axes (ek.h applies deadzones); buttons as for keys.
typedef struct {
  bool connected;
  ek_pad_kind_t kind;
  u32 caps; // EK_PAD_CAP_*
  ek_button_t buttons[EK_PAD_BUTTON_COUNT];
  f32 axes[EK_PAD_AXIS_COUNT];
} ek_pad_state_t;

// Typed text per frame, UTF-8. More than this in one frame (a long IME
// commit) is cut and counted in text_dropped.
#define EK_INPUT_TEXT_CAPACITY 256u

// Files dropped on the window this frame: paths (desktop) or names (web),
// kept here so the snapshot stays a pure function of the frame's events.
#define EK_INPUT_DROPS 32u
#define EK_INPUT_DROP_BYTES 8192u
typedef struct {
  ek_vec2_t pos;    // window pixels
  u32 offset, len;  // in drop_text
} ek_input_drop_t;

typedef struct {
  ek_button_t keys[EK_KEY_COUNT];
  ek_button_t mouse[EK_MOUSE_BUTTON_COUNT];
  ek_vec2_t mouse_pos;   // pixels from the client area's top left; frozen in relative mode
  ek_vec2_t mouse_delta; // pixels this frame; unaccelerated device motion in relative mode
  ek_vec2_t wheel;       // notches this frame: +y away from the user, +x right
  u32 mods;              // EK_MOD_* at the end of the frame
  c8 text[EK_INPUT_TEXT_CAPACITY];
  u32 text_len;
  u32 text_dropped;      // bytes that didn't fit
  bool quit_requested;   // the close button, or the OS asking us to quit
  bool monitors_changed; // this frame
  ek_input_drop_t drops[EK_INPUT_DROPS];
  u32 drop_count;
  u32 drops_lost;        // drops past the capacity
  c8 drop_text[EK_INPUT_DROP_BYTES];
  u32 drop_text_len;
  // The window as the game sees it: from resize and scale events, so a
  // replay shows the game the window it was recorded with. The engine sets
  // them when the window opens.
  u32 window_width, window_height; // pixels
  f32 window_scale;
  bool window_resized;             // this frame
  bool focused;                    // from focus events; the engine sets it when the window opens
  // Gamepads keep reporting while the window is unfocused (games that want
  // otherwise check focus).
  ek_pad_state_t pads[EK_PAD_SLOTS];
} ek_input_t;

// Starts a new frame (clears per-frame counts, keeps what is held), then
// applies the events in order.
void ek_input_update(ek_input_t *in, ek_events_t events);
void ek_input_begin_frame(ek_input_t *in);
// strings: the frame's event strings (ek_events_t), which drops name.
void ek_input_apply(ek_input_t *in, const ek_event_t *event, const sp_str_t *strings, u32 string_count);

// Presses and releases this frame, from a button's state and transitions.
u32  ek_button_presses(ek_button_t b);
u32  ek_button_releases(ek_button_t b);
static inline bool ek_button_pressed(ek_button_t b) { return ek_button_presses(b) > 0; }
static inline bool ek_button_released(ek_button_t b) { return ek_button_releases(b) > 0; }

#endif
