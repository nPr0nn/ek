#ifndef EK_PLATFORM_H
#define EK_PLATFORM_H

#include "base/ek_arena.h"
#include "base/ek_log.h"

// The platform layer (L0). It owns main(), the OS threads and every OS call;
// each target implements this header in one backend picked at build time. A
// need goes in here only when every platform can implement it.

typedef struct ek_platform ek_platform_t;

// ---------------------------------------------------------------------------
// Entry. The platform's main() drives the engine through these three; the
// engine implements them (api/ek_api.c). Web and iOS own the main loop, so
// the engine never runs its own: the platform calls ek_engine_frame once per
// display frame until it returns false. Shutdown returns the process exit
// status.
typedef struct ek ek_t;
ek_t *ek_engine_init(ek_platform_t *platform);
bool  ek_engine_frame(ek_t *e);
int   ek_engine_shutdown(ek_t *e);

// ---------------------------------------------------------------------------
// Keys are physical positions named after the US layout: EK_KEY_A is the key
// right of Caps Lock on every layout. Typed characters arrive as EK_EVENT_TEXT.
#define EK_KEYS(KEY)                                                                                       \
  KEY(UNKNOWN)                                                                                             \
  KEY(A) KEY(B) KEY(C) KEY(D) KEY(E) KEY(F) KEY(G) KEY(H) KEY(I) KEY(J) KEY(K) KEY(L) KEY(M)               \
  KEY(N) KEY(O) KEY(P) KEY(Q) KEY(R) KEY(S) KEY(T) KEY(U) KEY(V) KEY(W) KEY(X) KEY(Y) KEY(Z)               \
  KEY(0) KEY(1) KEY(2) KEY(3) KEY(4) KEY(5) KEY(6) KEY(7) KEY(8) KEY(9)                                    \
  KEY(F1) KEY(F2) KEY(F3) KEY(F4) KEY(F5) KEY(F6) KEY(F7) KEY(F8) KEY(F9) KEY(F10) KEY(F11) KEY(F12)       \
  KEY(ESCAPE) KEY(ENTER) KEY(TAB) KEY(BACKSPACE) KEY(SPACE)                                                \
  KEY(INSERT) KEY(DELETE) KEY(HOME) KEY(END) KEY(PAGE_UP) KEY(PAGE_DOWN)                                   \
  KEY(LEFT) KEY(RIGHT) KEY(UP) KEY(DOWN)                                                                   \
  KEY(MINUS) KEY(EQUAL) KEY(LEFT_BRACKET) KEY(RIGHT_BRACKET) KEY(BACKSLASH) KEY(SEMICOLON)                 \
  KEY(APOSTROPHE) KEY(GRAVE) KEY(COMMA) KEY(PERIOD) KEY(SLASH) KEY(NON_US_BACKSLASH)                       \
  KEY(CAPS_LOCK) KEY(SCROLL_LOCK) KEY(NUM_LOCK) KEY(PRINT_SCREEN) KEY(PAUSE) KEY(MENU)                     \
  KEY(LEFT_SHIFT) KEY(LEFT_CTRL) KEY(LEFT_ALT) KEY(LEFT_SUPER)                                             \
  KEY(RIGHT_SHIFT) KEY(RIGHT_CTRL) KEY(RIGHT_ALT) KEY(RIGHT_SUPER)                                         \
  KEY(KP_0) KEY(KP_1) KEY(KP_2) KEY(KP_3) KEY(KP_4) KEY(KP_5) KEY(KP_6) KEY(KP_7) KEY(KP_8) KEY(KP_9)      \
  KEY(KP_DECIMAL) KEY(KP_DIVIDE) KEY(KP_MULTIPLY) KEY(KP_SUBTRACT) KEY(KP_ADD) KEY(KP_ENTER) KEY(KP_EQUAL)

typedef enum {
#define EK_KEY_ENUM(name) EK_KEY_##name,
  EK_KEYS(EK_KEY_ENUM)
#undef EK_KEY_ENUM
  EK_KEY_COUNT
} ek_key_t;

const c8 *ek_key_name(ek_key_t key);

// Modifier bits on key and mouse button events: the state just before the
// event, so pressing Shift itself reports no EK_MOD_SHIFT.
enum {
  EK_MOD_SHIFT     = 1u << 0,
  EK_MOD_CTRL      = 1u << 1,
  EK_MOD_ALT       = 1u << 2,
  EK_MOD_SUPER     = 1u << 3,
  EK_MOD_CAPS_LOCK = 1u << 4,
  EK_MOD_NUM_LOCK  = 1u << 5,
};

typedef enum {
  EK_MOUSE_LEFT,
  EK_MOUSE_RIGHT,
  EK_MOUSE_MIDDLE,
  EK_MOUSE_BACK,
  EK_MOUSE_FORWARD,
  EK_MOUSE_BUTTON_COUNT
} ek_mouse_button_t;

// Standard cursor shapes, named after their CSS cursors.
#define EK_CURSORS(CURSOR)                                                                                 \
  CURSOR(ARROW) CURSOR(TEXT) CURSOR(CROSSHAIR) CURSOR(HAND)                                                \
  CURSOR(RESIZE_EW) CURSOR(RESIZE_NS) CURSOR(RESIZE_NWSE) CURSOR(RESIZE_NESW) CURSOR(RESIZE_ALL)           \
  CURSOR(NOT_ALLOWED) CURSOR(WAIT)

typedef enum {
#define EK_CURSOR_ENUM(name) EK_CURSOR_##name,
  EK_CURSORS(EK_CURSOR_ENUM)
#undef EK_CURSOR_ENUM
  EK_CURSOR_COUNT
} ek_cursor_t;

const c8 *ek_cursor_name(ek_cursor_t cursor);

// ---------------------------------------------------------------------------
// Gamepads: EK_PAD_SLOTS slots, each holding one pad from connect to
// disconnect. A pad that reconnects gets its old slot back while it is free.
//
// Buttons are positions, named like the Xbox layout's places: SOUTH is A on
// Xbox, Cross on PlayStation, B on Nintendo. ek_pad_button_label gives the
// name printed on a kind's button, for prompts.
#define EK_PAD_SLOTS 8u

#define EK_PAD_BUTTONS(B)                                                                                  \
  B(SOUTH) B(EAST) B(WEST) B(NORTH)                                                                        \
  B(BACK) B(GUIDE) B(START) B(LEFT_STICK) B(RIGHT_STICK) B(LEFT_SHOULDER) B(RIGHT_SHOULDER)                \
  B(LEFT_TRIGGER) B(RIGHT_TRIGGER) /* digital, past a threshold; the axes carry the analog value */      \
  B(DPAD_UP) B(DPAD_DOWN) B(DPAD_LEFT) B(DPAD_RIGHT)                                                       \
  B(TOUCHPAD) /* the touchpad's click */                                                                   \
  B(MISC) /* PS5 mute, Xbox Series share, Switch capture */                                               \
  B(LEFT_PADDLE1) B(RIGHT_PADDLE1) B(LEFT_PADDLE2) B(RIGHT_PADDLE2)                                       \
  B(TOUCH1) B(TOUCH2) /* a finger on the touchpad */

typedef enum {
#define EK_PAD_BUTTON_ENUM(name) EK_PAD_##name,
  EK_PAD_BUTTONS(EK_PAD_BUTTON_ENUM)
#undef EK_PAD_BUTTON_ENUM
  EK_PAD_BUTTON_COUNT
} ek_pad_button_t;

// Sticks -1..1 with +y down (like screen coordinates, so pos += stick * speed);
// triggers 0..1; gyro in radians per second and accelerometer in m/s^2, in the
// pad's frame (held level: +x right, +y up, +z towards the player); touches
// 0..1 from the touchpad's top left. All raw: ek.h applies deadzones.
#define EK_PAD_AXES(A)                                                                                     \
  A(LEFT_X) A(LEFT_Y) A(RIGHT_X) A(RIGHT_Y) A(LEFT_TRIGGER) A(RIGHT_TRIGGER)                               \
  A(GYRO_X) A(GYRO_Y) A(GYRO_Z) A(ACCEL_X) A(ACCEL_Y) A(ACCEL_Z)                                           \
  A(TOUCH1_X) A(TOUCH1_Y) A(TOUCH2_X) A(TOUCH2_Y)

typedef enum {
#define EK_PAD_AXIS_ENUM(name) EK_PAD_AXIS_##name,
  EK_PAD_AXES(EK_PAD_AXIS_ENUM)
#undef EK_PAD_AXIS_ENUM
  EK_PAD_AXIS_COUNT
} ek_pad_axis_t;

#define EK_PAD_KINDS(K) K(UNKNOWN) K(XBOX) K(PS4) K(PS5) K(SWITCH) K(GENERIC)

typedef enum {
#define EK_PAD_KIND_ENUM(name) EK_PAD_KIND_##name,
  EK_PAD_KINDS(EK_PAD_KIND_ENUM)
#undef EK_PAD_KIND_ENUM
  EK_PAD_KIND_COUNT
} ek_pad_kind_t;

// What a connected pad can do beyond buttons and sticks.
enum {
  EK_PAD_CAP_RUMBLE   = 1u << 0,
  EK_PAD_CAP_LIGHT    = 1u << 1, // a colour light (PlayStation lightbar)
  EK_PAD_CAP_MOTION   = 1u << 2, // gyro and accelerometer axes
  EK_PAD_CAP_TOUCHPAD = 1u << 3,
};

const c8 *ek_pad_button_name(ek_pad_button_t button); // "SOUTH"
const c8 *ek_pad_axis_name(ek_pad_axis_t axis);       // "LEFT_X"
const c8 *ek_pad_kind_name(ek_pad_kind_t kind);       // "PS5"
// The button as printed on that kind of pad: "Cross", "A", "Options". Never NULL.
const c8 *ek_pad_button_label(ek_pad_kind_t kind, ek_pad_button_t button);

// ---------------------------------------------------------------------------
// Window. One per process for now.
//
// Sizes in ek_window_desc_t are logical units, multiplied by the content scale
// when the window opens, so a 1280x720 window looks the same on every display.
// Everything after that (state, events, setters, mouse positions) is pixels.
typedef enum {
  EK_WINDOW_WINDOWED = 0,
  EK_WINDOW_FULLSCREEN, // borderless, covering the monitor the window is on
} ek_window_mode_t;

typedef struct {
  sp_str_t title;
  u32 width, height;         // client area
  // Fixed size unless resizable: tiling window
  // managers float and center a fixed-size window rather than tile it. Our
  // own size requests still work on it. Limits only apply when resizable.
  bool resizable;
  u32 min_width, min_height; // 0: no limit
  u32 max_width, max_height; // 0: no limit
  ek_window_mode_t mode;
  // Placement: centered on the monitor the pointer is on (the primary one when
  // that's unknown), or with the client area's top left at (x, y) on the
  // desktop. Neither: the window manager places it. centered wins over
  // positioned.
  bool centered;
  bool positioned;
  s32 x, y;
  bool maximized;     // open maximized
  bool undecorated;   // no title bar or borders
  bool transparent;   // the framebuffer's alpha (premultiplied) lets the desktop show through
  bool always_on_top;
  bool hidden;        // never shown (headless runs): it exists, gets no input, draws nowhere
  u32 native_kinds;   // windows the GPU can draw to, bits 1 << ek_native_window_kind_t (ek_gpu_window_kinds); 0: any
} ek_window_desc_t;

// What a window system can do with the options in ek_window_desc_t. Asking for
// one it can't do logs a warning, and the window opens without it.
//
//                 X11              Wayland  Windows  macOS  Web  mobile, consoles
//   position      yes              no       yes      yes    no   no
//   undecorated   yes              yes      yes      yes    no   no
//   transparent   with compositor  yes      yes      yes    yes  no
//   always on top yes              no       yes      yes    no   no
//   hidden        yes              yes      yes      yes    no   no
//   opacity       with compositor  no       yes      yes    yes  no
//   icon          yes              offered  yes      no     yes  no
//   drag          yes (EWMH)       yes      yes      no     no   no
//   input region  yes (XFixes)     yes      no       no     no   no
//
// Window managers can still refuse what the system supports (a tiling window
// manager places windows itself); that can't be detected.
enum {
  EK_WINDOW_CAP_POSITION      = 1u << 0, // centered, positioned
  EK_WINDOW_CAP_UNDECORATED   = 1u << 1,
  EK_WINDOW_CAP_TRANSPARENT   = 1u << 2,
  EK_WINDOW_CAP_ALWAYS_ON_TOP = 1u << 3,
  EK_WINDOW_CAP_HIDDEN        = 1u << 4,
  EK_WINDOW_CAP_OPACITY       = 1u << 5, // ek_platform_window_set_opacity (not an open option)
  EK_WINDOW_CAP_ICON          = 1u << 6, // ek_platform_window_set_icon (the web: the page's favicon)
  EK_WINDOW_CAP_DRAG          = 1u << 7, // ek_platform_window_drag
  EK_WINDOW_CAP_INPUT_REGION  = 1u << 8, // ek_platform_window_set_input_region
};

// The capability bits of the window system in use; 0 before a window opens.
u32 ek_platform_window_caps(ek_platform_t *p);

// For backends: the options desc asks for that caps can't honour, and the
// warning for each.
u32  ek_window_unsupported(const ek_window_desc_t *desc, u32 caps);
void ek_window_warn_unsupported(const c8 *window_system, const ek_window_desc_t *desc, u32 caps);
// For backends opening a window: a size that would cover more than 90% of the monitor's area for windows (title bars
// and panels need the rest, and some window systems don't report panels) shrinks to that, keeping its aspect. Any
// units, the same for all four; a work side of 0 (unknown) leaves the size alone. True when it shrank.
bool ek_window_fit_work_area(u32 *width, u32 *height, u32 work_width, u32 work_height);

typedef struct {
  u32 width, height; // client area in pixels
  f32 scale;         // content scale: 1.0 at 96 DPI; size UI and text by it
  bool focused;
  bool mouse_inside;
  bool minimized;
  bool maximized;
  bool fullscreen;
} ek_window_state_t;

// What the GPU backend needs to make a surface for the window.
typedef enum {
  EK_NATIVE_WINDOW_NONE = 0,
  EK_NATIVE_WINDOW_X11,
  EK_NATIVE_WINDOW_WAYLAND,
  EK_NATIVE_WINDOW_WIN32,
  EK_NATIVE_WINDOW_WEB, // the page's canvas, which the JS side holds
} ek_native_window_kind_t;

typedef struct {
  ek_native_window_kind_t kind;
  union {
    struct { void *display; u64 window; u64 visual_id; } x11; // Display*, Window, VisualID
    struct { void *display; void *surface; } wayland;         // wl_display*, wl_surface*
    struct { void *instance; void *hwnd; } win32;             // HINSTANCE, HWND
  };
} ek_native_window_t;

bool               ek_platform_window_open(ek_platform_t *p, const ek_window_desc_t *desc);
void               ek_platform_window_close(ek_platform_t *p);
ek_window_state_t  ek_platform_window_state(ek_platform_t *p);
ek_native_window_t ek_platform_native_window(ek_platform_t *p);

// Requests to the window manager. They take effect later, if at all (a tiling
// window manager may refuse a size); watch the events for the outcome.
void ek_platform_window_set_title(ek_platform_t *p, sp_str_t title);
void ek_platform_window_set_size(ek_platform_t *p, u32 width, u32 height);
void ek_platform_window_set_size_limits(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height);
void ek_platform_window_set_mode(ek_platform_t *p, ek_window_mode_t mode);
void ek_platform_window_maximize(ek_platform_t *p);
void ek_platform_window_minimize(ek_platform_t *p);
void ek_platform_window_restore(ek_platform_t *p); // undoes minimize and maximize
// The client area's top left on the desktop, pixels. False where windows
// can't know or set it (EK_WINDOW_CAP_POSITION missing): x and y are 0.
bool ek_platform_window_position(ek_platform_t *p, s32 *x, s32 *y);
void ek_platform_window_set_position(ek_platform_t *p, s32 x, s32 y);
// The window's icon from rows of RGBA (straight alpha), the top row first;
// NULL puts the default back. The OS scales it (give 64x64 or more).
void ek_platform_window_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height);
// The whole window's opacity, 0 (invisible) to 1. X11 needs a compositor.
void ek_platform_window_set_opacity(ek_platform_t *p, f32 opacity);
// Asks to bring the window to the front with the keyboard focus (window
// managers may only flash it instead).
void ek_platform_window_focus(ek_platform_t *p);
// Hands the window to the window manager to move with the mouse, until the
// left button comes up: call it while that button is held, right after it
// went down (Wayland checks the press is the latest input). False where it
// can't (EK_WINDOW_CAP_DRAG missing, or no press to start from). On Windows
// the call returns when the move ends.
bool ek_platform_window_drag(ek_platform_t *p);
// Where the window takes the mouse (window pixels): elsewhere clicks, the
// wheel and the pointer go to whatever is under it. count 0: the whole
// window, as at open; one empty rect: none of it. Needs
// EK_WINDOW_CAP_INPUT_REGION; without it the whole window keeps the mouse.
typedef struct {
  s32 x, y;
  u32 width, height;
} ek_window_rect_t;
#define EK_INPUT_REGION_MAX 16u
void ek_platform_window_set_input_region(ek_platform_t *p, const ek_window_rect_t *rects, u32 count);

// ---------------------------------------------------------------------------
// Monitors, in the window system's order. Positions and sizes are desktop
// pixels; the work area leaves out panels, docks and taskbars. A change
// (plugged, unplugged, rearranged, rescaled) arrives as
// EK_EVENT_MONITORS_CHANGED.
#define EK_MONITOR_MAX 16u

typedef struct {
  c8 name[64];
  s32 x, y;
  u32 width, height;
  s32 work_x, work_y;
  u32 work_width, work_height;
  f32 scale;   // content scale, as for windows
  f32 refresh; // hz; 0 when unknown
  bool primary;
} ek_monitor_t;

// Fills out with up to EK_MONITOR_MAX monitors; returns how many. The web
// has one: the screen the page is on.
u32 ek_platform_monitors(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]);
// The monitor holding most of the window, as an index into that list.
u32 ek_platform_window_monitor(ek_platform_t *p);

// ---------------------------------------------------------------------------
// Cursor and mouse.
void ek_platform_cursor_set(ek_platform_t *p, ek_cursor_t cursor);
void ek_platform_cursor_show(ek_platform_t *p, bool visible);
// Relative mode hides the cursor and keeps it in the window while focused.
// MOUSE_MOVED then reports unaccelerated device motion in dx/dy, and x/y
// stay where the cursor was.
void ek_platform_mouse_set_relative(ek_platform_t *p, bool relative);

// ---------------------------------------------------------------------------
// Gamepads. Their input arrives as PAD_* events from ek_platform_poll_events;
// outputs are requests that hold until changed. Lane 0 only.
typedef struct {
  bool connected;
  ek_pad_kind_t kind;
  u32 caps;
  u16 vendor, product; // USB ids, 0 when unknown
  c8 name[64];         // what the device calls itself
} ek_pad_info_t;

ek_pad_info_t ek_platform_pad_info(ek_platform_t *p, u32 slot);
void          ek_platform_pad_rumble(ek_platform_t *p, u32 slot, f32 low, f32 high); // 0..1 each, 0 0 stops
void          ek_platform_pad_light(ek_platform_t *p, u32 slot, u8 r, u8 g, u8 b);

// ---------------------------------------------------------------------------
// Keyboard layout and text input.
//
// A key's label: what the key types in the current layout without modifiers
// ("A" for EK_KEY_Q on AZERTY), upper-cased; the key's name for keys that type
// nothing ("Escape", "F1"). The web without the Keyboard Map API (Firefox,
// Safari) gives the US layout's.
sp_str_t ek_platform_key_label(ek_platform_t *p, ek_key_t key, ek_arena_t *arena);
// Text input is on when a window opens (TEXT events arrive). Stop it where
// nothing takes text: keys then skip the input method (no IME round trips)
// and phones keep their keyboards down. Start takes the text field's rect in
// window pixels, where the IME's candidate window should appear.
void ek_platform_text_input_start(ek_platform_t *p, s32 x, s32 y, u32 width, u32 height);
void ek_platform_text_input_stop(ek_platform_t *p);

// ---------------------------------------------------------------------------
// The desktop: a link in the default browser (or mail program). Only http,
// https and mailto URLs: nothing that would run or open a local file. False
// when the URL is refused or nothing could open it.
bool ek_platform_open_url(ek_platform_t *p, sp_str_t url);
// Opens a local file or folder in the OS's default program (desktop only; false on web).
bool ek_platform_open_path(ek_platform_t *p, sp_str_t path);
// Opens a desktop terminal emulator in the given directory (desktop only; false on web).
bool ek_platform_open_terminal(ek_platform_t *p, sp_str_t dir);
// A file the player keeps: the browser downloads it. False where there is a file system to write to instead.
bool ek_platform_offer_file(ek_platform_t *p, sp_str_t name, sp_mem_slice_t data);

// A dropped file's bytes (EK_EVENT_FILE_DROPPED's path). Desktop: the file at
// that path; the web: what the browser handed the page (pages never see
// paths: the path is the file's name).
ek_err_t ek_platform_drop_read(ek_platform_t *p, sp_str_t path, ek_arena_t *arena, sp_mem_slice_t *out);
u64      ek_platform_drop_size(ek_platform_t *p, sp_str_t path); // bytes, before reading them; 0: unknown

// ---------------------------------------------------------------------------
// Clipboard (UTF-8 text). Get may wait up to a second for another program to
// hand the text over; it returns an empty string when there is none.
void     ek_platform_clipboard_set(ek_platform_t *p, sp_str_t text);
sp_str_t ek_platform_clipboard_get(ek_platform_t *p, ek_arena_t *arena);

// ---------------------------------------------------------------------------
// Events. Lane 0 drains them once per frame; they stay valid until the next
// ek_platform_poll_events.
typedef enum {
  EK_EVENT_NONE = 0,
  EK_EVENT_QUIT_REQUESTED,       // the window's close button, or the OS asking us to quit
  EK_EVENT_WINDOW_RESIZED,
  EK_EVENT_WINDOW_SCALE_CHANGED, // the window keeps its pixel size
  EK_EVENT_WINDOW_STATE_CHANGED, // minimized, maximized or fullscreen changed: read the window state
  EK_EVENT_FOCUS_GAINED,
  EK_EVENT_FOCUS_LOST,           // keys still held get a KEY_UP first
  EK_EVENT_KEY_DOWN,
  EK_EVENT_KEY_UP,
  EK_EVENT_TEXT,                 // one Unicode codepoint, after layout and IME
  EK_EVENT_MOUSE_MOVED,          // consecutive moves merge: dx/dy add up
  EK_EVENT_MOUSE_DOWN,
  EK_EVENT_MOUSE_UP,
  EK_EVENT_MOUSE_WHEEL,          // +y away from the user, +x right; 1.0 is one notch
  EK_EVENT_MOUSE_ENTERED,
  EK_EVENT_MOUSE_LEFT,
  EK_EVENT_PAD_CONNECTED,        // pad.slot, kind, caps (the name: ek_platform_pad_info)
  EK_EVENT_PAD_DISCONNECTED,     // held buttons get a PAD_UP first
  EK_EVENT_PAD_DOWN,             // pad.slot, index = button
  EK_EVENT_PAD_UP,
  EK_EVENT_PAD_AXIS,             // pad.slot, index = axis, value; one per changed axis per poll
  EK_EVENT_MONITORS_CHANGED,     // read ek_platform_monitors again
  EK_EVENT_FILE_DROPPED,         // drop.x, y (window pixels), path: strings[drop.path]; one per file
} ek_event_type_t;

typedef struct {
  ek_event_type_t type;
  union {
    struct { u32 width, height; } resize;
    struct { f32 scale; } scale;
    struct { ek_key_t key; u32 mods; bool repeat; } key;
    struct { u32 codepoint; } text;
    struct { f32 x, y, dx, dy; ek_mouse_button_t button; u32 mods; } mouse;
    struct { f32 x, y; } wheel;
    struct { u32 slot; u32 index; f32 value; ek_pad_kind_t kind; u32 caps; } pad;
    struct { f32 x, y; u32 path; } drop;
  };
} ek_event_t;

// The frame's events, and the strings some of them name (dropped files'
// paths) by index.
typedef struct {
  const ek_event_t *items;
  u32 count;
  const sp_str_t *strings;
  u32 string_count;
} ek_events_t;

// Fixed-capacity queue a backend fills during ek_platform_poll_events.
#define EK_EVENT_CAPACITY 512u
#define EK_EVENT_STRINGS 64u
#define EK_EVENT_STRING_BYTES 16384u
typedef struct {
  ek_event_t items[EK_EVENT_CAPACITY];
  u32 count;
  u32 dropped;
  sp_str_t strings[EK_EVENT_STRINGS];
  u32 string_count;
  c8 string_bytes[EK_EVENT_STRING_BYTES];
  u32 string_used;
} ek_event_queue_t;

// Consecutive mouse moves and wheel steps merge into one event; a full queue
// drops the event and counts it.
void ek_event_push(ek_event_queue_t *queue, ek_event_t event);
// A string for an event to name; UINT32_MAX (and counted as dropped) when the
// queue's string space is full.
u32  ek_event_push_string(ek_event_queue_t *queue, sp_str_t s);
// For backends: a label from the character a key types (0: none), and the
// URL check ek_platform_open_url makes.
sp_str_t ek_platform_key_label_from(ek_key_t key, u32 codepoint, ek_arena_t *arena);
bool     ek_platform_url_allowed(sp_str_t url);
void ek_event_queue_clear(ek_event_queue_t *queue);
ek_events_t ek_event_queue_events(const ek_event_queue_t *queue);

void        ek_platform_poll_events(ek_platform_t *p);
ek_events_t ek_platform_events(ek_platform_t *p);
// Sleeps until the window system has an event or timeout_ns passes (then
// ek_platform_poll_events gets them: a backend reads them here but pushes none,
// the poll clears the queue first). True when events are waiting. Gamepads
// don't wake it everywhere (XInput is polled): keep the timeout short while
// one is connected. The web never waits (the browser drives frames).
bool        ek_platform_wait_events(ek_platform_t *p, u64 timeout_ns);

// ---------------------------------------------------------------------------
// Time: monotonic nanoseconds from an arbitrary start.
u64  ek_platform_time_ns(void);
void ek_platform_sleep_ns(u64 ns);

// ---------------------------------------------------------------------------
// The machine: the wall clock and the system's state. Not game time: a replay
// sees today's (ek.h: ek_date_now, ek_system). Any thread.

typedef struct {
  s32 year;
  u32 month;       // 1..12
  u32 day;         // 1..31
  u32 weekday;     // 0 Sunday .. 6 Saturday
  u32 hour, minute, second, millisecond;
  s32 utc_offset;  // minutes east of UTC: local time is UTC plus this
  s64 unix_ms;     // milliseconds since 1970-01-01 UTC
} ek_date_t;

// Local time. False (and zeros) where the platform can't tell.
bool ek_platform_date_now(ek_date_t *out);

// CPU time since boot, in seconds: busy (user, kernel, interrupts) and idle
// (waiting for IO counts as idle). Usage is the busy share of the change
// between two snapshots.
typedef struct {
  f64 busy, idle;
} ek_cpu_time_t;

#define EK_SYSTEM_CPUS 256u

typedef struct {
  bool available;          // false where the platform can't tell (the web): only cores is set
  c8 host[64];             // the machine's name
  c8 os[64];               // "Linux 6.12.1-arch1-1", "Windows 10.0.22631"
  u32 cores;               // logical cores online
  f64 uptime;              // seconds since boot
  u64 memory_total;        // bytes of physical memory
  u64 memory_available;    // what programs could still take without swapping
  u64 memory_cached;       // file caches (counted in available: the OS drops them when asked)
  u64 swap_total, swap_used;
  ek_cpu_time_t cpu;       // all cores together
  u32 cpu_count;           // entries in cpus
  ek_cpu_time_t cpus[EK_SYSTEM_CPUS];
  u64 process_memory;      // this process's resident bytes
  f64 process_cpu;         // seconds of CPU this process has used, user and kernel
} ek_system_t;

// A snapshot (a few small reads or calls: not every frame of a busy game);
// temporaries come from arena. False where the platform can't tell: then
// only cores is set.
bool ek_platform_system(ek_platform_t *p, ek_arena_t *arena, ek_system_t *out);

// True where the platform calls ek_engine_frame once per display frame and
// the main thread may not sleep (web, later iOS): frame pacing skips display
// frames there instead of sleeping.
bool ek_platform_frame_driven(void);
// When this frame began, by the display's clock where the platform gets it (web: requestAnimationFrame's time); elsewhere
// ek_platform_time_ns.
u64  ek_platform_frame_time_ns(ek_platform_t *p);

// ---------------------------------------------------------------------------
// Threads. Only ek_lane and the IO and audio timelines start them.

// Logical cores this process may run on; at least 1. The web reports 1 until
// lanes run in workers.
u32 ek_platform_core_count(void);

typedef void ek_thread_fn_t(void *arg);

// The caller owns the struct, and it must stay put from start until join:
// the new thread reads fn, arg and name from it.
typedef struct {
  ek_thread_fn_t *fn;
  void *arg;
  c8 name[16]; // shown in debuggers and profilers; cut to 15 bytes
  u64 os;      // the OS handle; 0 when not running
} ek_thread_t;

// False (and a log) when the thread can't start: no threads on this platform
// or out of resources.
bool ek_platform_thread_start(ek_thread_t *thread, ek_thread_fn_t *fn, void *arg, const c8 *name);
void ek_platform_thread_join(ek_thread_t *thread);
// Lowers the calling thread's priority for good, where the OS allows it (the web doesn't): work beside the frames.
void ek_platform_thread_yields(void);
// How long the calling thread has been on a core so far; 0 where the OS doesn't say.
u64 ek_platform_thread_ran_ns(void);

// Waiting on an address (futex, WaitOnAddress, Atomics.wait): sleeps while
// *addr == expected, until a wake on addr. It may return early, so callers
// recheck their condition in a loop. Only lane barriers and rings use it.
void ek_platform_wait(u32 *addr, u32 expected);
void ek_platform_wait_for(u32 *addr, u32 expected, u64 timeout_ns); // at most that long, or a little more
void ek_platform_wake_all(u32 *addr);

// ---------------------------------------------------------------------------
// Virtual memory. Reserve takes address space only; commit backs a page-aligned
// part of it with zeroed memory. Uncommitted pages fault on access.
void *ek_platform_vm_reserve(u64 size);
// The largest reservation the platform makes cheaply. Arenas above it chain
// blocks of this size (wasm, which can't reserve address space).
u64   ek_platform_vm_reserve_limit(void);
bool  ek_platform_vm_commit(void *ptr, u64 size);
void  ek_platform_vm_decommit(void *ptr, u64 size);
void  ek_platform_vm_release(void *ptr, u64 size);

// ---------------------------------------------------------------------------
// Files. Packaged data is read-only and found relative to the executable, so
// the working directory never matters.
ek_err_t ek_platform_read_data(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out);

// Developer files: paths on this machine as given (relative ones from the
// working directory), for input recordings, replays and screenshots. Never
// for game data or saves. Desktop only: the web returns EK_ERR_UNSUPPORTED.
typedef struct {
  u64 os; // 0: not open
} ek_file_t;

ek_err_t ek_platform_file_read(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t *out);
ek_err_t ek_platform_file_create(ek_platform_t *p, ek_file_t *file, sp_str_t path); // creates or truncates
ek_err_t ek_platform_file_write(ek_file_t *file, sp_mem_slice_t data);             // appends all of it, or fails
void     ek_platform_file_close(ek_file_t *file);

// The file system, for ek_fs_* (mods, editors) and the saves behind the IO
// requests below. Desktop only: the web returns EK_ERR_UNSUPPORTED. Paths are
// UTF-8 with '/' or the OS's separator, relative ones from the working
// directory. Results and temporaries come from arena, so any thread may call
// these (p may be NULL on desktop: the tests have no platform).
typedef struct {
  sp_str_t name; // listings: the entry's name; ek_platform_file_info: the path's last part
  bool is_dir;
  bool is_symlink;
  bool is_hidden;
  u32 mode;        // POSIX permission bits (0755); 0 where unavailable
  u64 size;        // bytes; 0 for directories
  s64 modified;    // seconds since 1970-01-01 UTC
  u32 modified_ns; // sub-second nanoseconds (0..999999999)
} ek_file_info_t;

typedef struct {
  sp_str_t path;   // mount point ("/", "/home", "C:/")
  sp_str_t label;  // friendly name ("Root", "Home", "Windows")
  u64 total;       // bytes; 0 when unknown
  u64 free;        // bytes available to the user
} ek_volume_info_t;

ek_err_t ek_platform_file_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out);
// File info for packaged data (relative to the executable, like ek_platform_read_data); desktop dev hot reload.
ek_err_t ek_platform_data_info(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t *out);
// Atomic replace: the data goes to a temporary file next to path, is flushed
// to the disk, then renamed over path. A crash leaves the old file or the
// new one, never half of either.
ek_err_t ek_platform_file_write_atomic(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, sp_mem_slice_t data);
ek_err_t ek_platform_file_delete(ek_platform_t *p, ek_arena_t *arena, sp_str_t path); // a file or an empty directory
ek_err_t ek_platform_file_rename(ek_platform_t *p, ek_arena_t *arena, sp_str_t from, sp_str_t to); // replaces a file at to
ek_err_t ek_platform_dir_create(ek_platform_t *p, ek_arena_t *arena, sp_str_t path); // and its parents; fine if it exists
// The entries of a directory (not "." or ".."), in the OS's order.
ek_err_t ek_platform_dir_list(ek_platform_t *p, ek_arena_t *arena, sp_str_t path, ek_file_info_t **out, u32 *count);
ek_err_t ek_platform_working_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t *out);
// The game's own directory for saves, created if missing:
// $XDG_DATA_HOME/<org>/<app> (~/.local/share/...) on Linux, %APPDATA%\<org>\<app> on Windows. An empty org is left out.
ek_err_t ek_platform_user_dir(ek_platform_t *p, ek_arena_t *arena, sp_str_t org, sp_str_t app, sp_str_t *out);
// The user's own folders: XDG user directories on Linux (~/.config/user-dirs.dirs, else ~/Music and the like),
// known folders on Windows. Not created; EK_ERR_NOT_FOUND without a home.
typedef enum {
  EK_DIR_HOME = 0, EK_DIR_DESKTOP, EK_DIR_DOCUMENTS, EK_DIR_DOWNLOADS, EK_DIR_MUSIC, EK_DIR_PICTURES, EK_DIR_VIDEOS,
  EK_DIR_COUNT,
} ek_known_dir_t;
ek_err_t ek_platform_known_dir(ek_platform_t *p, ek_arena_t *arena, ek_known_dir_t dir, sp_str_t *out);
// Moves a file or directory to the OS trash (XDG Trash on Linux, Recycle Bin on Windows).
ek_err_t ek_platform_file_trash(ek_platform_t *p, ek_arena_t *arena, sp_str_t path);
// Mounted user volumes with total and available bytes.
ek_err_t ek_platform_volumes(ek_platform_t *p, ek_arena_t *arena, ek_volume_info_t **out, u32 *count);

// ---------------------------------------------------------------------------
// IO requests: saves and packaged data, read and written off the frame. On
// desktop an IO thread runs them in order; on the web saves live in IndexedDB
// (asynchronous there) and packaged data is already in memory. Every call is
// lane 0's.
//
// A request takes a slot until it is freed. The slot keeps its own arena:
// the name, the data to write, and the result, which stays valid until the
// slot is freed. Saves are files named by ek_path_is_portable_name in the
// user directory; writes replace atomically.
#define EK_IO_SLOTS 64u

typedef enum {
  EK_IO_NONE = 0,
  EK_IO_SAVE_READ,   // result: the bytes
  EK_IO_SAVE_WRITE,  // data: what to write
  EK_IO_SAVE_DELETE, // a missing save is EK_ERR_NOT_FOUND
  EK_IO_SAVE_LIST,   // result: an ek_file_info_t array (names in the slot's arena), oldest first, then by name
  EK_IO_DATA_READ,   // packaged data by path; result: the bytes
} ek_io_op_t;

// Where saves go, before the first save request: the organisation and game
// names (the user directory above; on the web, the IndexedDB database), or a
// directory that overrides both (EK_SAVE_DIR: tests). Unset, the
// game is the executable's name (the web: the page's sample).
void ek_platform_io_set_app(ek_platform_t *p, sp_str_t org, sp_str_t app);
void ek_platform_io_set_dir(ek_platform_t *p, sp_str_t dir);
// Starts a request (name and data are copied). EK_IO_SLOTS when every slot is busy.
u32  ek_platform_io_submit(ek_platform_t *p, ek_io_op_t op, sp_str_t name, sp_mem_slice_t data);
// Whether the slot's request has finished; then its error and result.
bool ek_platform_io_done(ek_platform_t *p, u32 slot, ek_err_t *err, sp_mem_slice_t *result);
// Gives a finished slot back.
void ek_platform_io_free(ek_platform_t *p, u32 slot);
// Waits for every request submitted so far, then stops the IO thread: at shutdown, so saves land.
void ek_platform_io_finish(ek_platform_t *p);

// ---------------------------------------------------------------------------
// Environment variables, for developer overrides; on the web, the page's URL
// query (?EK_GPU=integrated). Empty when unset.
sp_str_t ek_platform_env(ek_platform_t *p, const c8 *name);

// Command-line arguments after the program name; none on platforms without a
// command line. An index past the end gives an empty string.
u32      ek_platform_arg_count(ek_platform_t *p);
sp_str_t ek_platform_arg(ek_platform_t *p, u32 index);

// ---------------------------------------------------------------------------
// Dynamic libraries: system libraries we load at runtime, and the game module
// for hot reload in desktop dev builds.
void *ek_platform_library_open(const c8 *name);
void *ek_platform_library_symbol(void *library, const c8 *name);
void  ek_platform_library_close(void *library);

// ---------------------------------------------------------------------------
// Network sockets: TCP between games, UDP for asking the router to open a port (NAT-PMP, PCP, UPnP's search).
// IPv4 and IPv6; nothing blocks: every call returns at once. Linux and Windows; on the web every call fails
// (browsers can't open sockets) and ek_platform_net_supported says so. Lane 0.

typedef struct {
  u8 family;        // 0: none; 4 or 6
  u8 ip[16];        // network byte order; IPv4 in the first 4
  u16 port;
  u32 scope;        // IPv6 link-local: the interface index
} ek_net_addr_t;

typedef struct {
  u64 v;            // 0: none
} ek_platform_socket_t;

bool ek_platform_net_supported(ek_platform_t *p);
// A TCP listener on every address of this machine: IPv6 and IPv4 together where the system allows, else IPv4.
// port 0 lets the system pick; *bound gets the port it listens on.
ek_platform_socket_t ek_platform_tcp_listen(ek_platform_t *p, u16 port, u16 *bound);
// The next connection waiting on a listener, or none.
ek_platform_socket_t ek_platform_tcp_accept(ek_platform_t *p, ek_platform_socket_t listener, ek_net_addr_t *peer);
// Starts connecting; ek_platform_tcp_status says when it has.
ek_platform_socket_t ek_platform_tcp_connect(ek_platform_t *p, const ek_net_addr_t *to);
// 1: connected; 0: still connecting; -1: it failed (refused, unreachable).
s32 ek_platform_tcp_status(ek_platform_t *p, ek_platform_socket_t s);
// Bytes sent or received now (0: none can be now), or -1: the connection is closed or broken.
s64 ek_platform_socket_send(ek_platform_t *p, ek_platform_socket_t s, const void *data, u64 len);
s64 ek_platform_socket_recv(ek_platform_t *p, ek_platform_socket_t s, void *data, u64 cap);
// A UDP socket of a family (4 or 6) on a port (0: any).
ek_platform_socket_t ek_platform_udp_open(ek_platform_t *p, u32 family, u16 port);
bool ek_platform_udp_send(ek_platform_t *p, ek_platform_socket_t s, const ek_net_addr_t *to, const void *data, u64 len);
// A datagram's length (0: none waiting; -1: an error), its sender in *from.
s64 ek_platform_udp_recv(ek_platform_t *p, ek_platform_socket_t s, ek_net_addr_t *from, void *data, u64 cap);
void ek_platform_socket_close(ek_platform_t *p, ek_platform_socket_t s);
// This machine's addresses on interfaces that are up, loopback left out. Returns how many (at most max).
u32 ek_platform_net_addresses(ek_platform_t *p, ek_net_addr_t *out, u32 max);
// The default IPv4 gateway: the home router.
bool ek_platform_net_gateway(ek_platform_t *p, ek_net_addr_t *out);
// Bytes from the OS's secure generator (secrets, keys): never the engine's seeded one, which replays repeat.
// False where there is none (the web, for now).
bool ek_platform_random_bytes(void *out, u64 len);

// Platform-native recording (web: canvas.captureStream + AudioWorklet + MediaRecorder).
// Desktop backends return false and use the engine's own H.264/AAC capture pipeline.
bool ek_platform_capture_start(ek_platform_t *p, sp_str_t name, bool with_audio, u32 quality);
void ek_platform_capture_stop(ek_platform_t *p);

// ---------------------------------------------------------------------------
// Audio output: one device per process. The backend starts the audio thread
// (through ek_platform_thread_start) and calls callback for every period with
// count stereo frames to fill, interleaved floats at format.rate. callback
// runs on that thread and must not block. Backends follow the default device
// when it changes, and convert to whatever the hardware takes.
//
// Backends: Linux PipeWire, then ALSA; Windows WASAPI; the web an
// AudioWorklet fed by a pool worker (threaded pages only); and everywhere
// null, a thread that pulls at real-time pace and plays nothing.

typedef void ek_audio_callback_t(void *user, f32 *frames, u32 count);

typedef struct {
  u32 rate;          // 0: 48000
  u32 period_frames; // 0: about 10 ms
  u32 channels;      // input: 1 or 2 (0: 2); output is always stereo
  ek_audio_callback_t *callback;
  void *user;
  sp_str_t backend;  // a backend's name, or empty: the first that opens (null last)
  sp_str_t device;   // input: an id from ek_platform_audio_inputs, or empty: the default source
} ek_audio_desc_t;

typedef struct {
  u32 rate;           // the callback's: what the desc asked for when the backend converts
  u32 period_frames;  // typical frames per call (calls may ask for other counts)
  u32 latency_frames; // the device's buffering as the backend sees it; 0: unknown
  const c8 *backend;
} ek_audio_format_t;

// False when no backend opened (not even null: no threads).
bool ek_platform_audio_open(ek_platform_t *p, const ek_audio_desc_t *desc, ek_audio_format_t *out);
// Stops the thread (the callback is never called after this returns) and closes the device.
void ek_platform_audio_close(ek_platform_t *p);

// Audio input: a source (a microphone; desc.device, or the default), one per process, beside
// the output. The same desc: callback gets count frames as they arrive
// (interleaved floats, desc.channels of them, at format.rate) on the input's
// own thread, and must not block. Backends: Linux PipeWire, then ALSA; null
// everywhere, which hears silence at real-time pace (format.backend says
// "null": there is no microphone).
bool ek_platform_audio_input_open(ek_platform_t *p, const ek_audio_desc_t *desc, ek_audio_format_t *out);
void ek_platform_audio_input_close(ek_platform_t *p);

typedef struct {
  c8 id[128];      // what ek_audio_desc_t.device takes (PipeWire: the node's name)
  c8 name[128];    // for people
  bool is_default; // the one an empty device opens
} ek_audio_input_t;

// The sources the first backend that can list them knows (`backend` as in ek_audio_desc_t), at most `max`; -1: no
// backend can (ALSA, WASAPI, the web, null). Blocks for a round trip to the sound server (milliseconds).
s32 ek_platform_audio_inputs(ek_platform_t *p, sp_str_t backend, ek_audio_input_t *out, u32 max);

// ---------------------------------------------------------------------------
// Log sink. Gets whole lines, newline included. Callable from any thread,
// before and after the platform is initialised.
void ek_platform_log_write(ek_log_level_t level, sp_str_t line);

#endif
