#ifndef EK_ACTION_H
#define EK_ACTION_H

#include "input/ek_input.h"

// Input actions: what the player means ("jump") instead of which button does
// it. A map is a value in the game's state: bind keys, mouse buttons, pad
// buttons, sticks and the wheel to numbered actions, update it once a frame
// from the input snapshot, and ask for actions. Pure, so replays repeat it.
//
//   enum { LEFT, RIGHT, UP, DOWN, JUMP };
//   ek_action_bind(&s->map, JUMP, ek_bind_key(EK_KEY_SPACE));
//   ek_action_bind(&s->map, JUMP, ek_bind_pad(EK_PAD_SOUTH));
//   ek_action_bind(&s->map, LEFT, ek_bind_axis(EK_PAD_AXIS_LEFT_X, -1));
//   ...
//   ek_actions_update(e, &s->map);              // ek.h: once a frame
//   if (ek_action_pressed(&s->map, JUMP)) ...
//   ek_vec2_t move = ek_action_vec2(&s->map, LEFT, RIGHT, UP, DOWN);
//
// Two maps make two players: each with its own pad and its own keys.

#define EK_ACTIONS_MAX 64u
#define EK_ACTION_BINDS 6u // things bound to one action, at most

typedef enum {
  EK_BIND_NONE = 0,
  EK_BIND_KEY,   // code: ek_key_t
  EK_BIND_MOUSE, // code: ek_mouse_button_t
  EK_BIND_PAD,   // code: ek_pad_button_t
  EK_BIND_AXIS,  // code: ek_pad_axis_t; sign: which way
  EK_BIND_WHEEL, // code: 0 vertical, 1 horizontal; sign: which way. Down for the frame it turned
} ek_bind_kind_t;

typedef struct {
  u16 kind; // ek_bind_kind_t
  s16 sign; // axes and the wheel: +1 or -1
  u32 code;
} ek_bind_t;

static inline ek_bind_t ek_bind_key(ek_key_t key) { return (ek_bind_t){ EK_BIND_KEY, 0, (u32)key }; }
static inline ek_bind_t ek_bind_mouse(ek_mouse_button_t button) { return (ek_bind_t){ EK_BIND_MOUSE, 0, (u32)button }; }
static inline ek_bind_t ek_bind_pad(ek_pad_button_t button) { return (ek_bind_t){ EK_BIND_PAD, 0, (u32)button }; }
static inline ek_bind_t ek_bind_axis(ek_pad_axis_t axis, s32 sign) { return (ek_bind_t){ EK_BIND_AXIS, sign < 0 ? -1 : 1, (u32)axis }; }
static inline ek_bind_t ek_bind_wheel(bool horizontal, s32 sign) { return (ek_bind_t){ EK_BIND_WHEEL, sign < 0 ? -1 : 1, horizontal }; }

typedef struct {
  ek_bind_t binds[EK_ACTION_BINDS];
  bool down;     // held at the end of the frame
  bool pressed;  // went down this frame (a tap inside one frame too)
  bool released;
  f32 digital;   // 1 while a button holds it
  f32 analog;    // how far its axes are pushed, 0..1, no deadzone
  f32 seconds;   // held for so long; keeps its value in the frame it is released
} ek_action_state_t;

typedef struct {
  ek_action_state_t actions[EK_ACTIONS_MAX];
  u32 pad;      // 0: every pad; n: only the pad in slot n - 1
  f32 deadzone; // of sticks and triggers; 0: 0.15
} ek_actions_t;

// Adds a binding (nothing when it is there already); false when the action has EK_ACTION_BINDS.
bool ek_action_bind(ek_actions_t *map, u32 action, ek_bind_t bind);
void ek_action_unbind(ek_actions_t *map, u32 action, ek_bind_t bind);
void ek_action_clear(ek_actions_t *map, u32 action); // all of its bindings
// The first action bound to the same thing, or EK_ACTIONS_MAX: for "already used by" in a settings screen.
u32  ek_action_find(const ek_actions_t *map, ek_bind_t bind);

void ek_actions_apply(ek_actions_t *map, const ek_input_t *in, f32 dt);

static inline bool ek_action_down(const ek_actions_t *map, u32 action) { return action < EK_ACTIONS_MAX && map->actions[action].down; }
static inline bool ek_action_pressed(const ek_actions_t *map, u32 action) { return action < EK_ACTIONS_MAX && map->actions[action].pressed; }
static inline bool ek_action_released(const ek_actions_t *map, u32 action) { return action < EK_ACTIONS_MAX && map->actions[action].released; }
// 0..1: a button's 1, or a trigger's or stick's travel past the deadzone.
f32       ek_action_value(const ek_actions_t *map, u32 action);
// Four actions as a direction of length 0 to 1, +y down like the screen: sticks get a round deadzone, and keys held
// two at a time aren't faster than one.
ek_vec2_t ek_action_vec2(const ek_actions_t *map, u32 left, u32 right, u32 up, u32 down);

// Rebinding: the first key, button, stick or wheel moved this frame (sticks and triggers past 60%), into out. Wait a
// frame after opening the prompt, or it takes the press that opened it.
bool ek_bind_capture(const ek_input_t *in, ek_bind_t *out);
static inline bool ek_bind_same(ek_bind_t a, ek_bind_t b) { return a.kind == b.kind && a.sign == b.sign && a.code == b.code; }

// Bindings as text a save can hold, a line per action: "jump = key SPACE, pad SOUTH, axis LEFT_Y -". names[i] is
// action i's. Reading replaces the bindings of the actions it finds and leaves the rest alone (new actions keep their
// defaults); unknown names and things are skipped. Returns how many actions it read.
sp_str_t ek_actions_write(ek_arena_t *arena, const ek_actions_t *map, const char *const *names, u32 count);
u32      ek_actions_read(ek_actions_t *map, sp_str_t text, const char *const *names, u32 count);

#endif
