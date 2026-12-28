// Wayland window system. libwayland-client and libxkbcommon load at runtime, libdecor too when it is there; no
// header of theirs is needed to build: the protocols are ours (ek_wayland_protocols.h, made by
// tools/wayland/protocols.py from the XML in ek/_vendors/wayland/), and the few library calls are declared below.
// Their binary interfaces have only grown since 2012 (libwayland), 2014 (xkbcommon) and 2021 (libdecor 0.1).
//
// Decorations: the compositor's (xdg-decoration: KDE, Hyprland, Sway, ...) when it offers them, else libdecor
// (GNOME, Weston; EK_LIBDECOR=0 skips it), else our own title bar. Scale: fractional-scale-v1 through a viewport,
// else the compositor's integer scale. Clipboard and drops: wl_data_device; input methods: text-input-v3; icons:
// xdg-toplevel-icon-v1 where offered; cursors: cursor-shape-v1, else the user's theme through libwayland-cursor;
// touch: the first finger is the mouse.

#include <limits.h>
#include <locale.h>
#include <poll.h>
#include "ek_wayland_protocols.h"

// libwayland-client, besides the proxy calls in ek_wl_calls_t.
#define EK_WL_FUNCTIONS(X)                                                                          \
  X(struct wl_display *, wl_display_connect, (const c8 *name))                                      \
  X(void, wl_display_disconnect, (struct wl_display *display))                                      \
  X(int, wl_display_roundtrip, (struct wl_display *display))                                        \
  X(int, wl_display_dispatch_pending, (struct wl_display *display))                                 \
  X(int, wl_display_prepare_read, (struct wl_display *display))                                     \
  X(int, wl_display_read_events, (struct wl_display *display))                                      \
  X(void, wl_display_cancel_read, (struct wl_display *display))                                     \
  X(int, wl_display_flush, (struct wl_display *display))                                            \
  X(int, wl_display_get_fd, (struct wl_display *display))                                           \
  X(int, wl_display_get_error, (struct wl_display *display))

// libxkbcommon: keymaps, the keyboard's state, keysyms to text, and compose sequences (dead keys).
struct xkb_context;
struct xkb_keymap;
struct xkb_state;
struct xkb_compose_table;
struct xkb_compose_state;
#define EK_XKB_MOD_INVALID 0xFFFFFFFFu
#define EK_XKB_KEYMAP_FORMAT_TEXT_V1 1
#define EK_XKB_STATE_MODS_EFFECTIVE 8
#define EK_XKB_COMPOSE_COMPOSING 1
#define EK_XKB_COMPOSE_COMPOSED 2
#define EK_XKB_COMPOSE_CANCELLED 3
#define EK_XKB_FUNCTIONS(X)                                                                                         \
  X(struct xkb_context *, xkb_context_new, (int flags))                                                             \
  X(void, xkb_context_unref, (struct xkb_context *context))                                                         \
  X(struct xkb_keymap *, xkb_keymap_new_from_string, (struct xkb_context *context, const c8 *text, int format,     \
                                                      int flags))                                                   \
  X(void, xkb_keymap_unref, (struct xkb_keymap *keymap))                                                            \
  X(u32, xkb_keymap_mod_get_index, (struct xkb_keymap *keymap, const c8 *name))                                     \
  X(int, xkb_keymap_key_repeats, (struct xkb_keymap *keymap, u32 key))                                              \
  X(int, xkb_keymap_key_get_syms_by_level, (struct xkb_keymap *keymap, u32 key, u32 layout, u32 level,             \
                                            const u32 **syms))                                                      \
  X(struct xkb_state *, xkb_state_new, (struct xkb_keymap *keymap))                                                 \
  X(void, xkb_state_unref, (struct xkb_state *state))                                                               \
  X(int, xkb_state_update_mask, (struct xkb_state *state, u32 depressed, u32 latched, u32 locked, u32 depressed_layout, \
                                 u32 latched_layout, u32 locked_layout))                                           \
  X(u32, xkb_state_key_get_one_sym, (struct xkb_state *state, u32 key))                                             \
  X(u32, xkb_state_key_get_utf32, (struct xkb_state *state, u32 key))                                               \
  X(u32, xkb_state_key_get_layout, (struct xkb_state *state, u32 key))                                              \
  X(int, xkb_state_mod_index_is_active, (struct xkb_state *state, u32 index, int type))                            \
  X(u32, xkb_keysym_to_utf32, (u32 keysym))
#define EK_XKB_COMPOSE_FUNCTIONS(X)                                                                                 \
  X(struct xkb_compose_table *, xkb_compose_table_new_from_locale, (struct xkb_context *context, const c8 *locale, \
                                                                    int flags))                                     \
  X(void, xkb_compose_table_unref, (struct xkb_compose_table *table))                                               \
  X(struct xkb_compose_state *, xkb_compose_state_new, (struct xkb_compose_table *table, int flags))                \
  X(void, xkb_compose_state_unref, (struct xkb_compose_state *state))                                               \
  X(int, xkb_compose_state_feed, (struct xkb_compose_state *state, u32 keysym))                                     \
  X(void, xkb_compose_state_reset, (struct xkb_compose_state *state))                                               \
  X(int, xkb_compose_state_get_status, (struct xkb_compose_state *state))                                           \
  X(int, xkb_compose_state_get_utf8, (struct xkb_compose_state *state, c8 *buffer, size_t size))

// libdecor 0.2: window frames drawn by the client, where the compositor draws none.
struct libdecor;
struct libdecor_frame;
struct libdecor_state;
struct libdecor_configuration;
#define EK_LIBDECOR_STATE_ACTIVE (1 << 0)
#define EK_LIBDECOR_STATE_MAXIMIZED (1 << 1)
#define EK_LIBDECOR_STATE_FULLSCREEN (1 << 2)
#define EK_LIBDECOR_STATE_SUSPENDED (1 << 7)
#define EK_LIBDECOR_ACTION_RESIZE (1 << 1)
struct libdecor_interface {
  void (*error)(struct libdecor *context, int error, const c8 *message);
  void (*reserved[10])(void);
};
struct libdecor_frame_interface {
  void (*configure)(struct libdecor_frame *frame, struct libdecor_configuration *configuration, void *data);
  void (*close)(struct libdecor_frame *frame, void *data);
  void (*commit)(struct libdecor_frame *frame, void *data);
  void (*dismiss_popup)(struct libdecor_frame *frame, const c8 *seat_name, void *data);
  void (*reserved[10])(void);
};
#define EK_LIBDECOR_FUNCTIONS(X)                                                                                    \
  X(struct libdecor *, libdecor_new, (struct wl_display *display, const struct libdecor_interface *iface))          \
  X(void, libdecor_unref, (struct libdecor *context))                                                               \
  X(int, libdecor_get_fd, (struct libdecor *context))                                                               \
  X(int, libdecor_dispatch, (struct libdecor *context, int timeout))                                                \
  X(struct libdecor_frame *, libdecor_decorate, (struct libdecor *context, struct wl_surface *surface,             \
                                                 const struct libdecor_frame_interface *iface, void *data))         \
  X(void, libdecor_frame_unref, (struct libdecor_frame *frame))                                                     \
  X(void, libdecor_frame_set_title, (struct libdecor_frame *frame, const c8 *title))                                \
  X(void, libdecor_frame_set_app_id, (struct libdecor_frame *frame, const c8 *app_id))                              \
  X(void, libdecor_frame_set_capabilities, (struct libdecor_frame *frame, int capabilities))                        \
  X(void, libdecor_frame_unset_capabilities, (struct libdecor_frame *frame, int capabilities))                      \
  X(void, libdecor_frame_set_min_content_size, (struct libdecor_frame *frame, int width, int height))               \
  X(void, libdecor_frame_set_max_content_size, (struct libdecor_frame *frame, int width, int height))               \
  X(void, libdecor_frame_commit, (struct libdecor_frame *frame, struct libdecor_state *state,                       \
                                  struct libdecor_configuration *configuration))                                    \
  X(void, libdecor_frame_set_minimized, (struct libdecor_frame *frame))                                             \
  X(void, libdecor_frame_set_maximized, (struct libdecor_frame *frame))                                             \
  X(void, libdecor_frame_unset_maximized, (struct libdecor_frame *frame))                                           \
  X(void, libdecor_frame_set_fullscreen, (struct libdecor_frame *frame, struct wl_output *output))                  \
  X(void, libdecor_frame_unset_fullscreen, (struct libdecor_frame *frame))                                          \
  X(void, libdecor_frame_map, (struct libdecor_frame *frame))                                                       \
  X(struct libdecor_state *, libdecor_state_new, (int width, int height))                                           \
  X(void, libdecor_state_free, (struct libdecor_state *state))                                                      \
  X(bool, libdecor_configuration_get_content_size, (struct libdecor_configuration *configuration,                  \
                                                    struct libdecor_frame *frame, int *width, int *height))         \
  X(bool, libdecor_configuration_get_window_state, (struct libdecor_configuration *configuration, int *state))      \
  X(struct xdg_toplevel *, libdecor_frame_get_xdg_toplevel, (struct libdecor_frame *frame))

// libwayland-cursor: cursor themes, for compositors without cursor-shape-v1.
struct wl_cursor_theme;
struct wl_cursor_image { u32 width, height, hotspot_x, hotspot_y, delay; };
struct wl_cursor { unsigned int image_count; struct wl_cursor_image **images; c8 *name; };
#define EK_WL_CURSOR_FUNCTIONS(X)                                                                                   \
  X(struct wl_cursor_theme *, wl_cursor_theme_load, (const c8 *name, int size, struct wl_shm *shm))                 \
  X(void, wl_cursor_theme_destroy, (struct wl_cursor_theme *theme))                                                 \
  X(struct wl_cursor *, wl_cursor_theme_get_cursor, (struct wl_cursor_theme *theme, const c8 *name))                \
  X(struct wl_buffer *, wl_cursor_image_get_buffer, (struct wl_cursor_image *image))

#define EK_WL_MAX_SIDE 32767u
#define EK_WL_TITLE 30u        // our own title bar's height, logical
#define EK_WL_BORDER 4u        // our own resize borders' width, logical
#define EK_WL_CORNER 14u       // how near a corner a border resizes both ways, logical
#define EK_WL_FRAME_BUFFERS 8u // our title bar's buffers in flight
#define EK_WL_DOUBLE_CLICK_MS 400u
#define EK_WL_OFFERS 8u                     // data offers (clipboard, drags) whose types we track
#define EK_WL_READ_TIMEOUT_NS 1000000000ull // the longest a clipboard or drop read waits for the other program
#define EK_WL_OUTPUTS EK_MONITOR_MAX

// The window's states, from xdg_toplevel or libdecor.
enum {
  EK_WL_ACTIVATED = 1u << 0,
  EK_WL_MAXIMIZED = 1u << 1,
  EK_WL_FULLSCREEN = 1u << 2,
  EK_WL_SUSPENDED = 1u << 3, // hidden: minimized, another workspace, a screen that sleeps
};

typedef enum {
  EK_WL_DECOR_NONE,       // undecorated, or nothing could draw them
  EK_WL_DECOR_COMPOSITOR, // xdg-decoration, server side
  EK_WL_DECOR_LIBDECOR,
  EK_WL_DECOR_OWN,        // ours: a title bar and borders of subsurfaces
} ek_wl_decor_t;

typedef struct {
  struct wl_output *output;
  struct zxdg_output_v1 *xdg; // its logical size (xdg-output), where the compositor has it
  u32 name; // the registry's
  s32 x, y;
  u32 width, height; // the current mode, pixels
  u32 logical_width, logical_height; // xdg-output's: the desktop's units, the scale applied; 0 until they come
  f32 refresh;
  s32 scale;
  c8 label[64];
  bool entered; // the window is on it
} ek_wl_output_t;

// What a data offer (the clipboard's, or a drag's) can give.
enum {
  EK_WL_OFFER_UTF8 = 1u << 0, // text/plain;charset=utf-8
  EK_WL_OFFER_TEXT = 1u << 1, // text/plain
  EK_WL_OFFER_X11_UTF8 = 1u << 2, // UTF8_STRING, from X11 programs through XWayland
  EK_WL_OFFER_URIS = 1u << 3, // text/uri-list: files
};

typedef struct {
  struct wl_data_offer *offer;
  u32 types; // EK_WL_OFFER_*
} ek_wl_offer_t;

// Our own title bar's parts: subsurfaces around the window.
enum { EK_WL_PART_NONE, EK_WL_PART_TITLE, EK_WL_PART_LEFT, EK_WL_PART_RIGHT, EK_WL_PART_BOTTOM, EK_WL_PART_COUNT };
enum { EK_WL_BUTTON_NONE, EK_WL_BUTTON_MINIMIZE, EK_WL_BUTTON_MAXIMIZE, EK_WL_BUTTON_CLOSE };

typedef struct {
  const ek_wl_calls_t *c;
  struct wl_buffer *buffer; // NULL: free
  u32 *pixels;
  u64 size;
} ek_wl_shm_t;

typedef struct { u32 left, top, right, bottom; } ek_wl_extents_t;

typedef struct ek_wayland ek_wayland_t;
struct ek_wayland {
  void *lib;
  void *lib_xkb;
  void *lib_decor; // optional
  void *lib_cursor; // optional: libwayland-cursor
  ek_wl_calls_t c;
#define EK_WL_MEMBER(ret, name, params) ret (*name) params;
  EK_WL_FUNCTIONS(EK_WL_MEMBER)
  EK_XKB_FUNCTIONS(EK_WL_MEMBER)
  EK_XKB_COMPOSE_FUNCTIONS(EK_WL_MEMBER)
  EK_LIBDECOR_FUNCTIONS(EK_WL_MEMBER)
  EK_WL_CURSOR_FUNCTIONS(EK_WL_MEMBER)
#undef EK_WL_MEMBER
  bool have_compose;

  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  u32 compositor_version;
  struct xdg_wm_base *wm_base;
  struct zxdg_decoration_manager_v1 *decoration_manager;
  struct wp_fractional_scale_manager_v1 *fractional_manager;
  struct zxdg_output_manager_v1 *xdg_output_manager;
  struct wp_viewporter *viewporter;
  struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
  struct zwp_relative_pointer_manager_v1 *relative_manager;
  struct zwp_pointer_constraints_v1 *constraints;
  struct wl_shm *shm;
  struct wl_data_device_manager *data_manager;
  u32 data_manager_version;
  struct zwp_text_input_manager_v3 *text_input_manager;
  struct xdg_toplevel_icon_manager_v1 *icon_manager;
  struct wl_subcompositor *subcompositor;
  struct wl_seat *seat;
  u32 seat_version;
  ek_wl_output_t outputs[EK_WL_OUTPUTS];

  // The window.
  struct wl_surface *surface;
  struct xdg_surface *xdg_surface;
  struct xdg_toplevel *toplevel;
  struct zxdg_toplevel_decoration_v1 *decoration;
  struct wp_fractional_scale_v1 *fractional;
  struct wp_viewport *viewport;
  struct libdecor *decor;
  struct libdecor_frame *frame;
  ek_wl_decor_t decor_kind;
  bool configured;                       // the first configure came: the window may show
  u32 logical_width, logical_height;     // surface size; pixels are these times the scale
  u32 fixed_width, fixed_height;         // a fixed-size window's size, logical
  u32 min_width, min_height, max_width, max_height; // logical; 0: none
  bool resizable;
  s32 pending_width, pending_height;     // xdg_toplevel.configure, applied at xdg_surface.configure
  u32 pending_states;
  u32 states;
  u32 scale120;      // fractional-scale's preferred scale, 120ths; 0 until it comes
  s32 surface_scale; // wl_surface.preferred_buffer_scale (v6); 0 until it comes

  // Keyboard.
  struct wl_keyboard *keyboard;
  struct xkb_context *xkb;
  struct xkb_keymap *keymap;
  struct xkb_state *xkb_state;
  struct xkb_compose_table *compose_table;
  struct xkb_compose_state *compose;
  u32 mod_shift, mod_ctrl, mod_alt, mod_super, mod_caps, mod_num; // xkb modifier indices
  bool key_held[256];   // by evdev code
  s32 repeat_rate;      // keys a second; 0: no repeat
  s32 repeat_delay_ms;
  u32 repeat_key;       // evdev code + 1; 0: none
  u64 repeat_next_ns;
  bool text_off;

  // Pointer.
  struct wl_pointer *pointer;
  struct wp_cursor_shape_device_v1 *cursor_shape;
  struct zwp_relative_pointer_v1 *relative_pointer;
  struct zwp_locked_pointer_v1 *locked;
  u32 pointer_serial; // the last enter's, for cursor changes
  u32 press_serial;   // the latest left button press in the window, for moves (0: released since)
  bool drag_release;  // a move took the left button's release: the next poll makes one
  bool pointer_inside;
  f32 mouse_x, mouse_y; // pixels
  ek_cursor_t cursor;
  bool cursor_hidden;
  bool relative;
  f32 wheel_x, wheel_y;     // this pointer frame's, in notches
  bool wheel_120_x, wheel_120_y; // high-resolution wheel steps came this frame: the plain values repeat them
  bool lost; // the connection broke: reported once

  // Cursors from the theme, where the compositor has no cursor shapes.
  struct wl_cursor_theme *cursor_theme;
  s32 cursor_theme_scale; // the integer scale the theme was loaded for
  struct wl_surface *cursor_surface;
  bool cursor_theme_failed;

  // Touch: the first finger down drives the mouse until it lifts.
  struct wl_touch *touch;
  s32 touch_id;
  bool touching;

  // The clipboard and drops: wl_data_device.
  u32 input_serial; // the latest key, button or touch: taking the clipboard needs one
  struct wl_data_device *data_device;
  ek_wl_offer_t offers[EK_WL_OFFERS];
  struct wl_data_offer *selection;  // the clipboard's content, someone else's
  struct wl_data_source *source;    // the clipboard's content when it is ours
  struct wl_data_offer *drag;       // a drag over the window
  bool drag_files;                  // it carries files: we accepted it
  f32 drag_x, drag_y;               // where it is, window pixels

  // Input methods: text-input-v3 (fcitx, IBus and the compositor's on-screen keyboards speak it).
  struct zwp_text_input_v3 *text_input;
  bool text_input_on;      // enabled on our surface
  bool text_input_entered; // the compositor gave it our surface
  c8 commit_text[1024];    // the input method's text, pending until done
  u32 commit_len;
  s32 ime_x, ime_y, ime_w, ime_h; // the text field, logical

  // Our own title bar (EK_WL_DECOR_OWN).
  struct wl_surface *part_surface[EK_WL_PART_COUNT];
  struct wl_subsurface *part_sub[EK_WL_PART_COUNT];
  ek_wl_shm_t frame_buffers[EK_WL_FRAME_BUFFERS];
  bool frame_dirty;       // draw it again at the next poll
  u32 frame_part;         // the part under the pointer
  f32 frame_x, frame_y;   // the pointer on it, logical
  u32 frame_hover;        // EK_WL_BUTTON_* under the pointer
  u32 frame_pressed;      // the button pressed, acted on at release over it
  ek_cursor_t frame_cursor;
  u32 title_click_ms;     // the last press on the title, for double clicks
  c8 title[128];          // the title in ASCII (the pixel font's)
};

static ek_wl_extents_t ek_wl_frame_extents(ek_wayland_t *w, u32 states);
static void ek_wl_frame_enter(ek_platform_t *p, ek_wayland_t *w, u32 part, f32 x, f32 y);
static void ek_wl_frame_motion(ek_platform_t *p, ek_wayland_t *w, f32 x, f32 y);
static void ek_wl_frame_button(ek_platform_t *p, ek_wayland_t *w, u32 serial, u32 time, u32 button, u32 state);
static u32 ek_wl_frame_part_of(ek_wayland_t *w, struct wl_surface *surface);

static ek_wayland_t *ek_wl(ek_platform_t *p) {
  return p->wayland;
}

static f32 ek_wl_scale(ek_wayland_t *w) {
  if (w->viewport && w->scale120) return (f32)w->scale120 / 120.0f;
  if (w->surface_scale > 0) return (f32)w->surface_scale;
  // The outputs the window is on; before it is on any (not shown yet), the largest scale of all, so the first frame
  // is likely the right size already.
  s32 on = 0, any = 0;
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    if (!w->outputs[i].output) continue;
    any = EK_MAX(any, w->outputs[i].scale);
    if (w->outputs[i].entered) on = EK_MAX(on, w->outputs[i].scale);
  }
  s32 best = on ? on : any;
  return best > 0 ? (f32)best : 1.0f;
}

static u32 ek_wl_pixels(u32 logical, f32 scale) {
  return (u32)((f32)logical * scale + 0.5f);
}

static u32 ek_wl_logical(u32 pixels, f32 scale) {
  return pixels ? EK_MAX((u32)((f32)pixels / scale + 0.5f), 1u) : 0;
}

static u32 ek_wl_mods(ek_wayland_t *w) {
  if (!w->xkb_state) return 0;
  u32 mods = 0;
  struct { u32 index, mod; } map[] = {
    { w->mod_shift, EK_MOD_SHIFT }, { w->mod_ctrl, EK_MOD_CTRL }, { w->mod_alt, EK_MOD_ALT },
    { w->mod_super, EK_MOD_SUPER }, { w->mod_caps, EK_MOD_CAPS_LOCK }, { w->mod_num, EK_MOD_NUM_LOCK },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(map); i++) {
    if (map[i].index != EK_XKB_MOD_INVALID &&
        w->xkb_state_mod_index_is_active(w->xkb_state, map[i].index, EK_XKB_STATE_MODS_EFFECTIVE) > 0) {
      mods |= map[i].mod;
    }
  }
  return mods;
}

// ---------------------------------------------------------------------------
// Size, scale and states

// The surface's size and scale changed (or may have): the viewport follows, and the platform hears of new pixels.
static void ek_wl_update_size(ek_platform_t *p, ek_wayland_t *w) {
  f32 scale = ek_wl_scale(w);
  if (w->viewport) {
    // Any buffer size shows at the logical size: no rounding rules to break when the scale changes.
    wp_viewport_set_destination(&w->c, w->viewport, (s32)w->logical_width, (s32)w->logical_height);
  } else if (w->compositor_version >= 3) {
    wl_surface_set_buffer_scale(&w->c, w->surface, (s32)scale);
  }
  if (scale != p->window.scale) {
    p->window.scale = scale;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = scale });
  }
  if (w->decor_kind == EK_WL_DECOR_OWN && w->xdg_surface) { // the window is the content and our title bar
    ek_wl_extents_t ex = ek_wl_frame_extents(w, w->states);
    xdg_surface_set_window_geometry(&w->c, w->xdg_surface, -(s32)ex.left, -(s32)ex.top,
                                    (s32)(w->logical_width + ex.left + ex.right),
                                    (s32)(w->logical_height + ex.top + ex.bottom));
    w->frame_dirty = true;
  }
  u32 width = EK_MAX(ek_wl_pixels(w->logical_width, scale), 1u);
  u32 height = EK_MAX(ek_wl_pixels(w->logical_height, scale), 1u);
  if (width != p->window.width || height != p->window.height) {
    p->window.width = width;
    p->window.height = height;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_WINDOW_RESIZED, .resize = { width, height } });
  }
}

static u32 ek_wl_limit(u32 side, u32 min, u32 max) {
  if (min && side < min) side = min;
  if (max && side > max) side = max;
  return EK_CLAMP(side, 1u, EK_WL_MAX_SIDE);
}

// A configure from the compositor: the size it suggests (0: ours) and the window's states.
static void ek_wl_configure(ek_platform_t *p, ek_wayland_t *w, s32 width, s32 height, u32 states) {
  // The compositor's sizes are the whole window's; ours are the content's, inside our own title bar.
  ek_wl_extents_t ex = ek_wl_frame_extents(w, states);
  if (width > 0) width = EK_MAX(width - (s32)(ex.left + ex.right), 1);
  if (height > 0) height = EK_MAX(height - (s32)(ex.top + ex.bottom), 1);
  bool sized_by_compositor = (states & (EK_WL_MAXIMIZED | EK_WL_FULLSCREEN)) != 0;
  if (sized_by_compositor && width > 0 && height > 0) {
    w->logical_width = (u32)width;
    w->logical_height = (u32)height;
  } else if (!w->resizable) {
    w->logical_width = w->fixed_width;
    w->logical_height = w->fixed_height;
  } else if (width > 0 && height > 0) {
    w->logical_width = ek_wl_limit((u32)width, w->min_width, w->max_width);
    w->logical_height = ek_wl_limit((u32)height, w->min_height, w->max_height);
  }

  // Focus comes from the keyboard when there is one; activated says the same for a seat without.
  bool focused = w->keyboard ? p->window.focused : (states & EK_WL_ACTIVATED) != 0;
  if (focused != p->window.focused) {
    p->window.focused = focused;
    ek_event_push(&p->events, (ek_event_t){ .type = focused ? EK_EVENT_FOCUS_GAINED : EK_EVENT_FOCUS_LOST });
  }
  bool minimized = (states & EK_WL_SUSPENDED) != 0;
  bool maximized = (states & EK_WL_MAXIMIZED) != 0;
  bool fullscreen = (states & EK_WL_FULLSCREEN) != 0;
  w->states = states;
  if (minimized != p->window.minimized || maximized != p->window.maximized || fullscreen != p->window.fullscreen) {
    p->window.minimized = minimized;
    p->window.maximized = maximized;
    p->window.fullscreen = fullscreen;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_WINDOW_STATE_CHANGED });
  }
  w->configured = true;
  w->frame_dirty = true;
  ek_wl_update_size(p, w);
}

static void ek_wl_apply_limits(ek_wayland_t *w) {
  s32 min_w = (s32)w->min_width, min_h = (s32)w->min_height, max_w = (s32)w->max_width, max_h = (s32)w->max_height;
  if (!w->resizable) {
    min_w = max_w = (s32)w->fixed_width;
    min_h = max_h = (s32)w->fixed_height;
  }
  if (w->frame) {
    w->libdecor_frame_set_min_content_size(w->frame, min_w, min_h);
    w->libdecor_frame_set_max_content_size(w->frame, max_w, max_h);
  } else if (w->toplevel) {
    ek_wl_extents_t ex = ek_wl_frame_extents(w, w->states); // limits are the whole window's
    s32 ew = (s32)(ex.left + ex.right), eh = (s32)(ex.top + ex.bottom);
    xdg_toplevel_set_min_size(&w->c, w->toplevel, min_w ? min_w + ew : 0, min_h ? min_h + eh : 0);
    xdg_toplevel_set_max_size(&w->c, w->toplevel, max_w ? max_w + ew : 0, max_h ? max_h + eh : 0);
  }
}

// ---------------------------------------------------------------------------
// Listeners: shell, surface, scale

static void ek_wl_ping(void *data, struct xdg_wm_base *base, u32 serial) {
  ek_wayland_t *w = ek_wl(data);
  xdg_wm_base_pong(&w->c, base, serial);
}
static const struct xdg_wm_base_listener ek_wl_wm_base_listener = { .ping = ek_wl_ping };

static void ek_wl_toplevel_configure(void *data, struct xdg_toplevel *toplevel, s32 width, s32 height,
                                     struct wl_array *states) {
  (void)toplevel;
  ek_wayland_t *w = ek_wl(data);
  u32 bits = 0;
  const u32 *s = states->data;
  for (u64 i = 0; i < states->size / sizeof(u32); i++) {
    switch (s[i]) {
      case XDG_TOPLEVEL_STATE_ACTIVATED: bits |= EK_WL_ACTIVATED; break;
      case XDG_TOPLEVEL_STATE_MAXIMIZED: bits |= EK_WL_MAXIMIZED; break;
      case XDG_TOPLEVEL_STATE_FULLSCREEN: bits |= EK_WL_FULLSCREEN; break;
      case XDG_TOPLEVEL_STATE_SUSPENDED: bits |= EK_WL_SUSPENDED; break;
      default: break;
    }
  }
  w->pending_width = width;
  w->pending_height = height;
  w->pending_states = bits;
}

static void ek_wl_toplevel_close(void *data, struct xdg_toplevel *toplevel) {
  (void)toplevel;
  ek_platform_t *p = data;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
}

static void ek_wl_toplevel_bounds(void *data, struct xdg_toplevel *toplevel, s32 width, s32 height) {
  (void)data, (void)toplevel, (void)width, (void)height;
}

static void ek_wl_toplevel_capabilities(void *data, struct xdg_toplevel *toplevel, struct wl_array *caps) {
  (void)data, (void)toplevel, (void)caps;
}

static const struct xdg_toplevel_listener ek_wl_toplevel_listener = {
  .configure = ek_wl_toplevel_configure,
  .close = ek_wl_toplevel_close,
  .configure_bounds = ek_wl_toplevel_bounds,
  .wm_capabilities = ek_wl_toplevel_capabilities,
};

static void ek_wl_surface_configure(void *data, struct xdg_surface *surface, u32 serial) {
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  xdg_surface_ack_configure(&w->c, surface, serial);
  ek_wl_configure(p, w, w->pending_width, w->pending_height, w->pending_states);
}
static const struct xdg_surface_listener ek_wl_xdg_surface_listener = { .configure = ek_wl_surface_configure };

static void ek_wl_decoration_configure(void *data, struct zxdg_toplevel_decoration_v1 *decoration, u32 mode) {
  (void)decoration;
  ek_wayland_t *w = ek_wl(data);
  // Asked for server side; a compositor may still say client side, and then nothing draws them.
  w->decor_kind = mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE ? EK_WL_DECOR_COMPOSITOR : EK_WL_DECOR_NONE;
}
static const struct zxdg_toplevel_decoration_v1_listener ek_wl_decoration_listener = {
  .configure = ek_wl_decoration_configure,
};

static void ek_wl_preferred_scale(void *data, struct wp_fractional_scale_v1 *fractional, u32 scale120) {
  (void)fractional;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  w->scale120 = scale120;
  if (w->configured) ek_wl_update_size(p, w);
}
static const struct wp_fractional_scale_v1_listener ek_wl_fractional_listener = {
  .preferred_scale = ek_wl_preferred_scale,
};

static ek_wl_output_t *ek_wl_find_output(ek_wayland_t *w, struct wl_output *output) {
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    if (w->outputs[i].output == output) return &w->outputs[i];
  }
  return NULL;
}

static void ek_wl_surface_enter(void *data, struct wl_surface *surface, struct wl_output *output) {
  (void)surface;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  ek_wl_output_t *o = ek_wl_find_output(w, output);
  if (o) o->entered = true;
  if (w->configured) ek_wl_update_size(p, w);
}

static void ek_wl_surface_leave(void *data, struct wl_surface *surface, struct wl_output *output) {
  (void)surface;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  ek_wl_output_t *o = ek_wl_find_output(w, output);
  if (o) o->entered = false;
  if (w->configured) ek_wl_update_size(p, w);
}

static void ek_wl_surface_buffer_scale(void *data, struct wl_surface *surface, s32 factor) {
  (void)surface;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  w->surface_scale = factor;
  if (w->configured) ek_wl_update_size(p, w);
}

static void ek_wl_surface_buffer_transform(void *data, struct wl_surface *surface, u32 transform) {
  (void)data, (void)surface, (void)transform;
}

static const struct wl_surface_listener ek_wl_surface_listener = {
  .enter = ek_wl_surface_enter,
  .leave = ek_wl_surface_leave,
  .preferred_buffer_scale = ek_wl_surface_buffer_scale,
  .preferred_buffer_transform = ek_wl_surface_buffer_transform,
};

// libdecor's frame: it owns the xdg objects and hands us configures in content (surface) size.
static void ek_wl_frame_configure(struct libdecor_frame *frame, struct libdecor_configuration *config, void *data) {
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  int state = 0;
  u32 bits = w->states;
  if (w->libdecor_configuration_get_window_state(config, &state)) {
    bits = 0;
    if (state & EK_LIBDECOR_STATE_ACTIVE) bits |= EK_WL_ACTIVATED;
    if (state & EK_LIBDECOR_STATE_MAXIMIZED) bits |= EK_WL_MAXIMIZED;
    if (state & EK_LIBDECOR_STATE_FULLSCREEN) bits |= EK_WL_FULLSCREEN;
    if (state & EK_LIBDECOR_STATE_SUSPENDED) bits |= EK_WL_SUSPENDED;
  }
  int width = 0, height = 0;
  if (!w->libdecor_configuration_get_content_size(config, frame, &width, &height)) width = height = 0;
  ek_wl_configure(p, w, width, height, bits);
  struct libdecor_state *s = w->libdecor_state_new((int)w->logical_width, (int)w->logical_height);
  w->libdecor_frame_commit(frame, s, config);
  w->libdecor_state_free(s);
}

static void ek_wl_frame_close(struct libdecor_frame *frame, void *data) {
  (void)frame;
  ek_platform_t *p = data;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
}

static void ek_wl_frame_commit(struct libdecor_frame *frame, void *data) {
  (void)frame;
  ek_wayland_t *w = ek_wl(data);
  wl_surface_commit(&w->c, w->surface);
}

static void ek_wl_frame_dismiss_popup(struct libdecor_frame *frame, const c8 *seat_name, void *data) {
  (void)frame, (void)seat_name, (void)data;
}

static const struct libdecor_frame_interface ek_wl_frame_interface = {
  .configure = ek_wl_frame_configure,
  .close = ek_wl_frame_close,
  .commit = ek_wl_frame_commit,
  .dismiss_popup = ek_wl_frame_dismiss_popup,
};

static void ek_wl_decor_error(struct libdecor *context, int error, const c8 *message) {
  (void)context;
  EK_LOG(EK_LOG_ERROR, "wayland", "libdecor error {}: {}", sp_fmt_int(error), sp_fmt_cstr(message ? message : ""));
}
static const struct libdecor_interface ek_wl_decor_interface = { .error = ek_wl_decor_error };

// ---------------------------------------------------------------------------
// Outputs (monitors)

static void ek_wl_output_geometry(void *data, struct wl_output *output, s32 x, s32 y, s32 mm_width, s32 mm_height,
                                  s32 subpixel, const c8 *make, const c8 *model, s32 transform) {
  (void)mm_width, (void)mm_height, (void)subpixel, (void)transform;
  ek_wl_output_t *o = ek_wl_find_output(ek_wl(data), output);
  if (!o) return;
  o->x = x;
  o->y = y;
  if (!o->label[0]) { // wl_output.name (v4) replaces it when it comes
    sp_str_r r = sp_fmt_buf(o->label, sizeof(o->label) - 1, "{} {}", sp_fmt_cstr(make ? make : ""),
                            sp_fmt_cstr(model ? model : ""));
    if (!r.err) o->label[r.value.len] = '\0';
  }
}

static void ek_wl_output_mode(void *data, struct wl_output *output, u32 flags, s32 width, s32 height, s32 refresh) {
  ek_wl_output_t *o = ek_wl_find_output(ek_wl(data), output);
  if (!o || !(flags & WL_OUTPUT_MODE_CURRENT)) return;
  o->width = (u32)EK_MAX(width, 0);
  o->height = (u32)EK_MAX(height, 0);
  o->refresh = (f32)refresh / 1000.0f;
}

static void ek_wl_output_done(void *data, struct wl_output *output) {
  (void)output;
  ek_platform_t *p = data;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
}

static void ek_wl_output_scale(void *data, struct wl_output *output, s32 factor) {
  ek_wl_output_t *o = ek_wl_find_output(ek_wl(data), output);
  if (o) o->scale = factor;
}

static void ek_wl_output_name(void *data, struct wl_output *output, const c8 *name) {
  ek_wl_output_t *o = ek_wl_find_output(ek_wl(data), output);
  if (!o || !name) return;
  u32 len = 0;
  while (name[len] && len + 1 < sizeof(o->label)) o->label[len] = name[len], len++;
  o->label[len] = '\0';
}

static void ek_wl_output_description(void *data, struct wl_output *output, const c8 *description) {
  (void)data, (void)output, (void)description;
}

static const struct wl_output_listener ek_wl_output_listener = {
  .geometry = ek_wl_output_geometry,
  .mode = ek_wl_output_mode,
  .done = ek_wl_output_done,
  .scale = ek_wl_output_scale,
  .name = ek_wl_output_name,
  .description = ek_wl_output_description,
};

// xdg-output: an output's size in logical units, what a window of its size would be (the scale may be fractional,
// which wl_output can't say).
static ek_wl_output_t *ek_wl_find_xdg_output(ek_wayland_t *w, struct zxdg_output_v1 *xdg) {
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    if (w->outputs[i].xdg == xdg) return &w->outputs[i];
  }
  return NULL;
}

static void ek_wl_xdg_output_position(void *data, struct zxdg_output_v1 *xdg, s32 x, s32 y) {
  (void)data, (void)xdg, (void)x, (void)y;
}

static void ek_wl_xdg_output_size(void *data, struct zxdg_output_v1 *xdg, s32 width, s32 height) {
  ek_wl_output_t *o = ek_wl_find_xdg_output(ek_wl(data), xdg);
  if (!o) return;
  o->logical_width = (u32)EK_MAX(width, 0);
  o->logical_height = (u32)EK_MAX(height, 0);
}

static void ek_wl_xdg_output_done(void *data, struct zxdg_output_v1 *xdg) {
  (void)data, (void)xdg;
}

static void ek_wl_xdg_output_text(void *data, struct zxdg_output_v1 *xdg, const c8 *text) {
  (void)data, (void)xdg, (void)text;
}

static const struct zxdg_output_v1_listener ek_wl_xdg_output_listener = {
  .logical_position = ek_wl_xdg_output_position,
  .logical_size = ek_wl_xdg_output_size,
  .done = ek_wl_xdg_output_done,
  .name = ek_wl_xdg_output_text,
  .description = ek_wl_xdg_output_text,
};

// Outputs may come before or after the manager: each gets its xdg-output once both are there.
static void ek_wl_xdg_outputs(ek_platform_t *p, ek_wayland_t *w) {
  if (!w->xdg_output_manager) return;
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    ek_wl_output_t *o = &w->outputs[i];
    if (!o->output || o->xdg) continue;
    o->xdg = zxdg_output_manager_v1_get_xdg_output(&w->c, w->xdg_output_manager, o->output);
    if (o->xdg) zxdg_output_v1_add_listener(&w->c, o->xdg, &ek_wl_xdg_output_listener, p);
  }
}

// ---------------------------------------------------------------------------
// Keyboard

static void ek_wl_release_keys(ek_platform_t *p, ek_wayland_t *w) {
  for (u32 code = 0; code < EK_ARRAY_COUNT(w->key_held); code++) {
    if (!w->key_held[code]) continue;
    w->key_held[code] = false;
    ek_key_t key = ek_linux_key_from_evdev(code);
    if (key != EK_KEY_UNKNOWN) ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_KEY_UP, .key.key = key });
  }
  w->repeat_key = 0;
}

static void ek_wl_keymap(void *data, struct wl_keyboard *keyboard, u32 format, s32 fd, u32 size) {
  (void)keyboard;
  ek_wayland_t *w = ek_wl(data);
  if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !w->xkb) {
    close(fd);
    return;
  }
  c8 *text = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (text == MAP_FAILED) return;
  struct xkb_keymap *keymap = w->xkb_keymap_new_from_string(w->xkb, text, EK_XKB_KEYMAP_FORMAT_TEXT_V1, 0);
  munmap(text, size);
  if (!keymap) {
    EK_LOG(EK_LOG_WARN, "wayland", "could not read the keyboard's keymap");
    return;
  }
  struct xkb_state *state = w->xkb_state_new(keymap);
  if (!state) {
    w->xkb_keymap_unref(keymap);
    return;
  }
  if (w->xkb_state) w->xkb_state_unref(w->xkb_state);
  if (w->keymap) w->xkb_keymap_unref(w->keymap);
  w->keymap = keymap;
  w->xkb_state = state;
  w->mod_shift = w->xkb_keymap_mod_get_index(keymap, "Shift");
  w->mod_ctrl = w->xkb_keymap_mod_get_index(keymap, "Control");
  w->mod_alt = w->xkb_keymap_mod_get_index(keymap, "Mod1");
  w->mod_super = w->xkb_keymap_mod_get_index(keymap, "Mod4");
  w->mod_caps = w->xkb_keymap_mod_get_index(keymap, "Lock");
  w->mod_num = w->xkb_keymap_mod_get_index(keymap, "Mod2");
}

static void ek_wl_keyboard_enter(void *data, struct wl_keyboard *keyboard, u32 serial, struct wl_surface *surface,
                                 struct wl_array *keys) {
  (void)keyboard, (void)serial, (void)keys;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (surface != w->surface) return;
  w->input_serial = serial;
  w->frame_dirty = true;
  if (!p->window.focused) {
    p->window.focused = true;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_FOCUS_GAINED });
  }
}

static void ek_wl_keyboard_leave(void *data, struct wl_keyboard *keyboard, u32 serial, struct wl_surface *surface) {
  (void)keyboard, (void)serial, (void)surface;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  ek_wl_release_keys(p, w); // releases while unfocused never reach us
  w->frame_dirty = true;
  if (w->compose) w->xkb_compose_state_reset(w->compose);
  if (p->window.focused) {
    p->window.focused = false;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_FOCUS_LOST });
  }
}

static void ek_wl_push_codepoint(ek_platform_t *p, u32 c) {
  if (c < 32 || (c >= 127 && c < 160)) return; // control characters
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_TEXT, .text.codepoint = c });
}

// The text a key types, through compose sequences (dead keys) when the locale has them.
static void ek_wl_key_text(ek_platform_t *p, ek_wayland_t *w, u32 code) {
  if (w->text_off || !w->xkb_state) return;
  u32 kc = code + 8u;
  if (w->compose) {
    u32 sym = w->xkb_state_key_get_one_sym(w->xkb_state, kc);
    if (w->xkb_compose_state_feed(w->compose, sym) == 1) { // accepted
      int status = w->xkb_compose_state_get_status(w->compose);
      if (status == EK_XKB_COMPOSE_COMPOSING || status == EK_XKB_COMPOSE_CANCELLED) {
        if (status == EK_XKB_COMPOSE_CANCELLED) w->xkb_compose_state_reset(w->compose);
        return;
      }
      if (status == EK_XKB_COMPOSE_COMPOSED) {
        c8 buf[64];
        int n = w->xkb_compose_state_get_utf8(w->compose, buf, sizeof(buf));
        w->xkb_compose_state_reset(w->compose);
        if (n > 0) {
          sp_str_t text = { .data = buf, .len = (u32)EK_MIN(n, (int)sizeof(buf) - 1) };
          sp_str_for_utf8(text, it) ek_wl_push_codepoint(p, it.codepoint);
        }
        return;
      }
    }
  }
  ek_wl_push_codepoint(p, w->xkb_state_key_get_utf32(w->xkb_state, kc));
}

static void ek_wl_key_down(ek_platform_t *p, ek_wayland_t *w, u32 code, bool repeat) {
  ek_key_t key = ek_linux_key_from_evdev(code);
  if (key != EK_KEY_UNKNOWN) {
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_KEY_DOWN,
                                            .key = { .key = key, .mods = ek_wl_mods(w), .repeat = repeat } });
  }
  ek_wl_key_text(p, w, code);
}

static void ek_wl_key(void *data, struct wl_keyboard *keyboard, u32 serial, u32 time, u32 code, u32 state) {
  (void)keyboard, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  w->input_serial = serial;
  if (code >= EK_ARRAY_COUNT(w->key_held)) return;
  if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
    w->key_held[code] = true;
    ek_wl_key_down(p, w, code, false);
    // Wayland leaves repeat to clients: ours counts from now, checked in poll and in waits.
    if (w->repeat_rate > 0 && w->keymap && w->xkb_keymap_key_repeats(w->keymap, code + 8u)) {
      w->repeat_key = code + 1u;
      w->repeat_next_ns = ek_platform_time_ns() + (u64)w->repeat_delay_ms * 1000000u;
    }
  } else if (state == WL_KEYBOARD_KEY_STATE_REPEATED) { // a compositor that repeats keys itself (version 10)
    ek_wl_key_down(p, w, code, true);
  } else if (w->key_held[code]) {
    w->key_held[code] = false;
    if (w->repeat_key == code + 1u) w->repeat_key = 0;
    ek_key_t key = ek_linux_key_from_evdev(code);
    if (key != EK_KEY_UNKNOWN) {
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_KEY_UP, .key = { .key = key, .mods = ek_wl_mods(w) } });
    }
  }
}

static void ek_wl_modifiers(void *data, struct wl_keyboard *keyboard, u32 serial, u32 depressed, u32 latched,
                            u32 locked, u32 group) {
  (void)keyboard, (void)serial;
  ek_wayland_t *w = ek_wl(data);
  if (w->xkb_state) w->xkb_state_update_mask(w->xkb_state, depressed, latched, locked, 0, 0, group);
}

static void ek_wl_repeat_info(void *data, struct wl_keyboard *keyboard, s32 rate, s32 delay) {
  (void)keyboard;
  ek_wayland_t *w = ek_wl(data);
  w->repeat_rate = rate;
  w->repeat_delay_ms = EK_MAX(delay, 0);
  if (rate <= 0) w->repeat_key = 0;
}

static const struct wl_keyboard_listener ek_wl_keyboard_listener = {
  .keymap = ek_wl_keymap,
  .enter = ek_wl_keyboard_enter,
  .leave = ek_wl_keyboard_leave,
  .key = ek_wl_key,
  .modifiers = ek_wl_modifiers,
  .repeat_info = ek_wl_repeat_info,
};

// Repeats due by now, at most a few (a stalled frame does not fire a burst).
static void ek_wl_key_repeat(ek_platform_t *p, ek_wayland_t *w) {
  if (!w->repeat_key || w->repeat_rate <= 0 || !p->window.focused) return;
  u64 now = ek_platform_time_ns();
  u64 step = 1000000000u / (u64)w->repeat_rate;
  for (u32 i = 0; i < 4 && now >= w->repeat_next_ns; i++) {
    ek_wl_key_down(p, w, w->repeat_key - 1u, true);
    w->repeat_next_ns += step;
  }
  if (now >= w->repeat_next_ns) w->repeat_next_ns = now + step;
}

// ---------------------------------------------------------------------------
// Pointer

static const u32 ek_wl_cursor_shapes[EK_CURSOR_COUNT] = {
  [EK_CURSOR_ARROW] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT,
  [EK_CURSOR_TEXT] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT,
  [EK_CURSOR_CROSSHAIR] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR,
  [EK_CURSOR_HAND] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER,
  [EK_CURSOR_RESIZE_EW] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE,
  [EK_CURSOR_RESIZE_NS] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE,
  [EK_CURSOR_RESIZE_NWSE] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE,
  [EK_CURSOR_RESIZE_NESW] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE,
  [EK_CURSOR_RESIZE_ALL] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_SCROLL,
  [EK_CURSOR_NOT_ALLOWED] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED,
  [EK_CURSOR_WAIT] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT,
};

static bool ek_wl_load(void *lib, const c8 *name, void **out);

// Theme names: CSS first, then the legacy X names themes still ship.
static const c8 *const ek_wl_cursor_names[EK_CURSOR_COUNT][3] = {
  [EK_CURSOR_ARROW] = { "default", "left_ptr" },
  [EK_CURSOR_TEXT] = { "text", "xterm" },
  [EK_CURSOR_CROSSHAIR] = { "crosshair", "cross" },
  [EK_CURSOR_HAND] = { "pointer", "hand2" },
  [EK_CURSOR_RESIZE_EW] = { "ew-resize", "sb_h_double_arrow" },
  [EK_CURSOR_RESIZE_NS] = { "ns-resize", "sb_v_double_arrow" },
  [EK_CURSOR_RESIZE_NWSE] = { "nwse-resize", "bd_double_arrow", "size_fdiag" },
  [EK_CURSOR_RESIZE_NESW] = { "nesw-resize", "fd_double_arrow", "size_bdiag" },
  [EK_CURSOR_RESIZE_ALL] = { "all-scroll", "move", "fleur" },
  [EK_CURSOR_NOT_ALLOWED] = { "not-allowed", "crossed_circle" },
  [EK_CURSOR_WAIT] = { "wait", "watch" },
};

// A cursor from the user's theme (XCURSOR_THEME, XCURSOR_SIZE), drawn on a surface of ours at the window's scale.
// False when there is no theme: the compositor then shows whatever it likes.
static bool ek_wl_theme_cursor(ek_platform_t *p, ek_wayland_t *w, ek_cursor_t cursor) {
  if (w->cursor_theme_failed || !w->shm) return false;
  s32 scale = (s32)(p->window.scale + 0.99f);
  if (scale < 1) scale = 1;
  if (!w->lib_cursor) {
    w->lib_cursor = ek_platform_library_open("libwayland-cursor.so.0");
    bool ok = w->lib_cursor != NULL;
#define EK_WL_LOAD(ret, name, params) ok = ok && ek_wl_load(w->lib_cursor, #name, (void **)&w->name);
    EK_WL_CURSOR_FUNCTIONS(EK_WL_LOAD)
#undef EK_WL_LOAD
    if (!ok) {
      EK_LOG(EK_LOG_WARN, "wayland", "no cursor shapes from the compositor and no libwayland-cursor: cursors are the compositor's");
      w->cursor_theme_failed = true;
      return false;
    }
  }
  if (w->cursor_theme && w->cursor_theme_scale != scale) {
    w->wl_cursor_theme_destroy(w->cursor_theme);
    w->cursor_theme = NULL;
  }
  if (!w->cursor_theme) {
    sp_str_t size_text = ek_platform_env(p, "XCURSOR_SIZE");
    s32 size = 0;
    for (u32 i = 0; i < size_text.len && size_text.data[i] >= '0' && size_text.data[i] <= '9' && size < 1000; i++) {
      size = size * 10 + (size_text.data[i] - '0');
    }
    if (size <= 0) size = 24;
    w->cursor_theme = w->wl_cursor_theme_load(getenv("XCURSOR_THEME"), size * scale, w->shm);
    w->cursor_theme_scale = scale;
    if (!w->cursor_theme) {
      EK_LOG(EK_LOG_WARN, "wayland", "could not load a cursor theme: cursors are the compositor's");
      w->cursor_theme_failed = true;
      return false;
    }
  }
  struct wl_cursor *wc = NULL;
  for (u32 i = 0; i < 3 && !wc && ek_wl_cursor_names[cursor][i]; i++) {
    wc = w->wl_cursor_theme_get_cursor(w->cursor_theme, ek_wl_cursor_names[cursor][i]);
  }
  if (!wc) wc = w->wl_cursor_theme_get_cursor(w->cursor_theme, "left_ptr");
  if (!wc || !wc->image_count) return false;
  struct wl_cursor_image *image = wc->images[0]; // animated cursors (wait) show their first frame
  struct wl_buffer *buffer = w->wl_cursor_image_get_buffer(image);
  if (!buffer) return false;
  if (!w->cursor_surface) w->cursor_surface = wl_compositor_create_surface(&w->c, w->compositor);
  if (w->compositor_version >= 3) wl_surface_set_buffer_scale(&w->c, w->cursor_surface, scale);
  wl_surface_attach(&w->c, w->cursor_surface, buffer, 0, 0);
  wl_surface_damage(&w->c, w->cursor_surface, 0, 0, INT_MAX, INT_MAX);
  wl_surface_commit(&w->c, w->cursor_surface);
  wl_pointer_set_cursor(&w->c, w->pointer, w->pointer_serial, w->cursor_surface, (s32)image->hotspot_x / scale,
                        (s32)image->hotspot_y / scale);
  return true;
}

// The cursor shows only while the pointer is over the window, and is set again at every enter.
static void ek_wl_apply_cursor(ek_platform_t *p, ek_wayland_t *w) {
  if (!w->pointer || !w->pointer_inside) return;
  if (w->cursor_hidden || w->relative) {
    wl_pointer_set_cursor(&w->c, w->pointer, w->pointer_serial, NULL, 0, 0);
  } else if (w->cursor_shape) {
    wp_cursor_shape_device_v1_set_shape(&w->c, w->cursor_shape, w->pointer_serial, ek_wl_cursor_shapes[w->cursor]);
  } else {
    ek_wl_theme_cursor(p, w, w->cursor);
  }
}

static void ek_wl_pointer_enter(void *data, struct wl_pointer *pointer, u32 serial, struct wl_surface *surface,
                                wl_fixed_t sx, wl_fixed_t sy) {
  (void)pointer;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  u32 part = ek_wl_frame_part_of(w, surface);
  if (part) {
    w->pointer_serial = serial;
    ek_wl_frame_enter(p, w, part, (f32)wl_fixed_to_double(sx), (f32)wl_fixed_to_double(sy));
    return;
  }
  if (surface != w->surface) return; // libdecor's frame
  w->pointer_serial = serial;
  w->input_serial = serial;
  w->pointer_inside = true;
  w->mouse_x = (f32)wl_fixed_to_double(sx) * p->window.scale;
  w->mouse_y = (f32)wl_fixed_to_double(sy) * p->window.scale;
  ek_wl_apply_cursor(p, w);
  p->window.mouse_inside = true;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_ENTERED, .mouse = { .x = w->mouse_x, .y = w->mouse_y } });
}

static void ek_wl_pointer_leave(void *data, struct wl_pointer *pointer, u32 serial, struct wl_surface *surface) {
  (void)pointer, (void)serial;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (w->frame_part && ek_wl_frame_part_of(w, surface) == w->frame_part) {
    w->frame_part = EK_WL_PART_NONE;
    if (w->frame_hover) w->frame_dirty = true;
    w->frame_hover = EK_WL_BUTTON_NONE;
    w->frame_pressed = EK_WL_BUTTON_NONE;
    return;
  }
  if (surface != w->surface || !w->pointer_inside) return;
  w->pointer_inside = false;
  p->window.mouse_inside = false;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_LEFT, .mouse = { .x = w->mouse_x, .y = w->mouse_y } });
}

static void ek_wl_pointer_motion(void *data, struct wl_pointer *pointer, u32 time, wl_fixed_t sx, wl_fixed_t sy) {
  (void)pointer, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (w->frame_part) {
    ek_wl_frame_motion(p, w, (f32)wl_fixed_to_double(sx), (f32)wl_fixed_to_double(sy));
    return;
  }
  if (!w->pointer_inside) return;
  f32 mx = (f32)wl_fixed_to_double(sx) * p->window.scale;
  f32 my = (f32)wl_fixed_to_double(sy) * p->window.scale;
  f32 dx = mx - w->mouse_x, dy = my - w->mouse_y;
  w->mouse_x = mx;
  w->mouse_y = my;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = mx, .y = my, .dx = dx, .dy = dy } });
}

static void ek_wl_pointer_button(void *data, struct wl_pointer *pointer, u32 serial, u32 time, u32 button, u32 state) {
  (void)pointer;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (w->frame_part) {
    ek_wl_frame_button(p, w, serial, time, button, state);
    return;
  }
  if (!w->pointer_inside) return;
  w->input_serial = serial;
  if (button == BTN_LEFT) w->press_serial = state == WL_POINTER_BUTTON_STATE_PRESSED ? serial : 0;
  ek_mouse_button_t b;
  switch (button) {
    case BTN_LEFT:   b = EK_MOUSE_LEFT; break;
    case BTN_RIGHT:  b = EK_MOUSE_RIGHT; break;
    case BTN_MIDDLE: b = EK_MOUSE_MIDDLE; break;
    case BTN_SIDE:   b = EK_MOUSE_BACK; break;
    case BTN_EXTRA:  b = EK_MOUSE_FORWARD; break;
    default:         return;
  }
  ek_event_push(&p->events, (ek_event_t){
    .type = state == WL_POINTER_BUTTON_STATE_PRESSED ? EK_EVENT_MOUSE_DOWN : EK_EVENT_MOUSE_UP,
    .mouse = { .x = w->mouse_x, .y = w->mouse_y, .button = b, .mods = ek_wl_mods(w) },
  });
}

// Wheels: Wayland's axis values are surface units, 10 a notch on most compositors, positive down and right; ours
// are notches, positive up (X11's buttons 4 and 5) and right. High-resolution wheels send 120ths of a notch too.
static void ek_wl_pointer_axis(void *data, struct wl_pointer *pointer, u32 time, u32 axis, wl_fixed_t value) {
  (void)pointer, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  f32 v = (f32)wl_fixed_to_double(value) / 10.0f;
  if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && !w->wheel_120_y) w->wheel_y -= v;
  if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL && !w->wheel_120_x) w->wheel_x += v;
  if (w->seat_version < 5) { // no frame events: each axis event stands alone
    if (w->wheel_x != 0.0f || w->wheel_y != 0.0f) {
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel = { w->wheel_x, w->wheel_y } });
    }
    w->wheel_x = w->wheel_y = 0.0f;
  }
}

static void ek_wl_pointer_axis_value120(void *data, struct wl_pointer *pointer, u32 axis, s32 value120) {
  (void)pointer;
  ek_wayland_t *w = ek_wl(data);
  f32 v = (f32)value120 / 120.0f;
  if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
    if (!w->wheel_120_y) w->wheel_y = 0.0f; // the plain value of this frame, if it came first
    w->wheel_120_y = true;
    w->wheel_y -= v;
  } else {
    if (!w->wheel_120_x) w->wheel_x = 0.0f;
    w->wheel_120_x = true;
    w->wheel_x += v;
  }
}

static void ek_wl_pointer_frame(void *data, struct wl_pointer *pointer) {
  (void)pointer;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (w->pointer_inside && (w->wheel_x != 0.0f || w->wheel_y != 0.0f)) {
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel = { w->wheel_x, w->wheel_y } });
  }
  w->wheel_x = w->wheel_y = 0.0f;
  w->wheel_120_x = w->wheel_120_y = false;
}

static void ek_wl_pointer_axis_source(void *data, struct wl_pointer *pointer, u32 source) {
  (void)data, (void)pointer, (void)source;
}
static void ek_wl_pointer_axis_stop(void *data, struct wl_pointer *pointer, u32 time, u32 axis) {
  (void)data, (void)pointer, (void)time, (void)axis;
}
static void ek_wl_pointer_axis_discrete(void *data, struct wl_pointer *pointer, u32 axis, s32 discrete) {
  (void)data, (void)pointer, (void)axis, (void)discrete;
}
static void ek_wl_pointer_axis_direction(void *data, struct wl_pointer *pointer, u32 axis, u32 direction) {
  (void)data, (void)pointer, (void)axis, (void)direction;
}

static const struct wl_pointer_listener ek_wl_pointer_listener = {
  .enter = ek_wl_pointer_enter,
  .leave = ek_wl_pointer_leave,
  .motion = ek_wl_pointer_motion,
  .button = ek_wl_pointer_button,
  .axis = ek_wl_pointer_axis,
  .frame = ek_wl_pointer_frame,
  .axis_source = ek_wl_pointer_axis_source,
  .axis_stop = ek_wl_pointer_axis_stop,
  .axis_discrete = ek_wl_pointer_axis_discrete,
  .axis_value120 = ek_wl_pointer_axis_value120,
  .axis_relative_direction = ek_wl_pointer_axis_direction,
};

// Relative mode: unaccelerated motion from relative-pointer, the pointer locked in place.
static void ek_wl_relative_motion(void *data, struct zwp_relative_pointer_v1 *relative, u32 time_hi, u32 time_lo,
                                  wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t dx_raw, wl_fixed_t dy_raw) {
  (void)relative, (void)time_hi, (void)time_lo, (void)dx, (void)dy;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->locked) return;
  ek_event_push(&p->events, (ek_event_t){
    .type = EK_EVENT_MOUSE_MOVED,
    .mouse = { .x = w->mouse_x, .y = w->mouse_y, .dx = (f32)wl_fixed_to_double(dx_raw), .dy = (f32)wl_fixed_to_double(dy_raw) },
  });
}
static const struct zwp_relative_pointer_v1_listener ek_wl_relative_listener = { .relative_motion = ek_wl_relative_motion };

static void ek_wl_locked(void *data, struct zwp_locked_pointer_v1 *locked) {
  (void)data, (void)locked;
}
static void ek_wl_unlocked(void *data, struct zwp_locked_pointer_v1 *locked) {
  (void)data, (void)locked;
}
static const struct zwp_locked_pointer_v1_listener ek_wl_locked_listener = { .locked = ek_wl_locked, .unlocked = ek_wl_unlocked };

static void ek_wl_update_relative(ek_platform_t *p, ek_wayland_t *w) {
  bool want = w->relative && w->pointer;
  if (want && !w->relative_pointer && w->relative_manager) {
    w->relative_pointer = zwp_relative_pointer_manager_v1_get_relative_pointer(&w->c, w->relative_manager, w->pointer);
    zwp_relative_pointer_v1_add_listener(&w->c, w->relative_pointer, &ek_wl_relative_listener, p);
  }
  if (want && !w->locked && w->constraints) {
    w->locked = zwp_pointer_constraints_v1_lock_pointer(&w->c, w->constraints, w->surface, w->pointer, NULL,
                                                        ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    zwp_locked_pointer_v1_add_listener(&w->c, w->locked, &ek_wl_locked_listener, p);
  }
  if (!want) {
    if (w->locked) zwp_locked_pointer_v1_destroy(&w->c, w->locked);
    if (w->relative_pointer) zwp_relative_pointer_v1_destroy(&w->c, w->relative_pointer);
    w->locked = NULL;
    w->relative_pointer = NULL;
  }
  ek_wl_apply_cursor(p, w);
}

// ---------------------------------------------------------------------------
// Touch: until the engine has touches of its own, the first finger is the mouse's left button (the other fingers
// are left out), so UIs and games that read the mouse work on touch screens.

static void ek_wl_touch_down(void *data, struct wl_touch *touch, u32 serial, u32 time, struct wl_surface *surface,
                             s32 id, wl_fixed_t x, wl_fixed_t y) {
  (void)touch, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (surface != w->surface || w->touching) return;
  w->touching = true;
  w->touch_id = id;
  w->input_serial = serial;
  f32 mx = (f32)wl_fixed_to_double(x) * p->window.scale, my = (f32)wl_fixed_to_double(y) * p->window.scale;
  f32 dx = mx - w->mouse_x, dy = my - w->mouse_y;
  w->mouse_x = mx;
  w->mouse_y = my;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = mx, .y = my, .dx = dx, .dy = dy } });
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_DOWN,
                                          .mouse = { .x = mx, .y = my, .button = EK_MOUSE_LEFT, .mods = ek_wl_mods(w) } });
}

static void ek_wl_touch_up(void *data, struct wl_touch *touch, u32 serial, u32 time, s32 id) {
  (void)touch, (void)serial, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->touching || id != w->touch_id) return;
  w->touching = false;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_UP,
                                          .mouse = { .x = w->mouse_x, .y = w->mouse_y, .button = EK_MOUSE_LEFT, .mods = ek_wl_mods(w) } });
}

static void ek_wl_touch_motion(void *data, struct wl_touch *touch, u32 time, s32 id, wl_fixed_t x, wl_fixed_t y) {
  (void)touch, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->touching || id != w->touch_id) return;
  f32 mx = (f32)wl_fixed_to_double(x) * p->window.scale, my = (f32)wl_fixed_to_double(y) * p->window.scale;
  f32 dx = mx - w->mouse_x, dy = my - w->mouse_y;
  w->mouse_x = mx;
  w->mouse_y = my;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = mx, .y = my, .dx = dx, .dy = dy } });
}

static void ek_wl_touch_cancel(void *data, struct wl_touch *touch) {
  ek_wl_touch_up(data, touch, 0, 0, ek_wl(data)->touch_id); // the compositor took the touch (a gesture)
}

static void ek_wl_touch_frame(void *data, struct wl_touch *touch) {
  (void)data, (void)touch;
}
static void ek_wl_touch_shape(void *data, struct wl_touch *touch, s32 id, wl_fixed_t major, wl_fixed_t minor) {
  (void)data, (void)touch, (void)id, (void)major, (void)minor;
}
static void ek_wl_touch_orientation(void *data, struct wl_touch *touch, s32 id, wl_fixed_t orientation) {
  (void)data, (void)touch, (void)id, (void)orientation;
}

static const struct wl_touch_listener ek_wl_touch_listener = {
  .down = ek_wl_touch_down,
  .up = ek_wl_touch_up,
  .motion = ek_wl_touch_motion,
  .frame = ek_wl_touch_frame,
  .cancel = ek_wl_touch_cancel,
  .shape = ek_wl_touch_shape,
  .orientation = ek_wl_touch_orientation,
};

// ---------------------------------------------------------------------------
// Data offers: the clipboard and drags. Every offer announces its types before the event that uses it.

static ek_wl_offer_t *ek_wl_find_offer(ek_wayland_t *w, struct wl_data_offer *offer) {
  for (u32 i = 0; i < EK_WL_OFFERS; i++) {
    if (offer && w->offers[i].offer == offer) return &w->offers[i];
  }
  return NULL;
}

static void ek_wl_drop_offer(ek_wayland_t *w, struct wl_data_offer *offer) {
  if (!offer) return;
  ek_wl_offer_t *o = ek_wl_find_offer(w, offer);
  if (o) *o = (ek_wl_offer_t){0};
  wl_data_offer_destroy(&w->c, offer);
}

static u32 ek_wl_offer_types(ek_wayland_t *w, struct wl_data_offer *offer) {
  ek_wl_offer_t *o = ek_wl_find_offer(w, offer);
  return o ? o->types : 0;
}

static void ek_wl_offer_type(void *data, struct wl_data_offer *offer, const c8 *mime) {
  ek_wl_offer_t *o = ek_wl_find_offer(ek_wl(data), offer);
  if (!o || !mime) return;
  if (sp_cstr_equal(mime, "text/plain;charset=utf-8")) o->types |= EK_WL_OFFER_UTF8;
  else if (sp_cstr_equal(mime, "text/plain")) o->types |= EK_WL_OFFER_TEXT;
  else if (sp_cstr_equal(mime, "UTF8_STRING")) o->types |= EK_WL_OFFER_X11_UTF8;
  else if (sp_cstr_equal(mime, "text/uri-list")) o->types |= EK_WL_OFFER_URIS;
}
static void ek_wl_offer_source_actions(void *data, struct wl_data_offer *offer, u32 actions) {
  (void)data, (void)offer, (void)actions;
}
static void ek_wl_offer_action(void *data, struct wl_data_offer *offer, u32 action) {
  (void)data, (void)offer, (void)action;
}
static const struct wl_data_offer_listener ek_wl_offer_listener = {
  .offer = ek_wl_offer_type,
  .source_actions = ek_wl_offer_source_actions,
  .action = ek_wl_offer_action,
};

static void ek_wl_data_offer(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
  (void)device;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  ek_wl_offer_t *slot = ek_wl_find_offer(w, NULL);
  for (u32 i = 0; i < EK_WL_OFFERS && !slot; i++) {
    if (!w->offers[i].offer) slot = &w->offers[i];
  }
  if (!slot) { // all taken (offers we never heard the end of): reuse one that is neither the clipboard nor a drag
    for (u32 i = 0; i < EK_WL_OFFERS && !slot; i++) {
      if (w->offers[i].offer != w->selection && w->offers[i].offer != w->drag) slot = &w->offers[i];
    }
    if (slot) wl_data_offer_destroy(&w->c, slot->offer);
  }
  if (!slot) {
    wl_data_offer_destroy(&w->c, offer);
    return;
  }
  *slot = (ek_wl_offer_t){ .offer = offer };
  wl_data_offer_add_listener(&w->c, offer, &ek_wl_offer_listener, p);
}

// The other program writes the data into a pipe we read here, up to EK_WL_READ_TIMEOUT_NS: the clipboard (when it is
// asked for) and dropped files (at the drop).
static sp_str_t ek_wl_receive(ek_wayland_t *w, struct wl_data_offer *offer, const c8 *mime, ek_arena_t *arena) {
  int fds[2];
  if (pipe(fds) != 0) return (sp_str_t){0};
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  wl_data_offer_receive(&w->c, offer, mime, fds[1]);
  close(fds[1]);
  w->wl_display_flush(w->display);
  u64 cap = 4096, len = 0;
  c8 *buf = ek_arena_push_no_zero(arena, cap, 1);
  u64 deadline = ek_platform_time_ns() + EK_WL_READ_TIMEOUT_NS;
  bool done = false;
  while (!done) {
    u64 now = ek_platform_time_ns();
    if (now >= deadline) {
      EK_LOG(EK_LOG_WARN, "wayland", "the program giving {} took too long", sp_fmt_cstr(mime));
      break;
    }
    struct pollfd pfd = { .fd = fds[0], .events = POLLIN };
    if (poll(&pfd, 1, (int)((deadline - now) / 1000000u + 1u)) <= 0) continue;
    if (len == cap) {
      if (cap >= EK_LINUX_CLIPBOARD_MAX) {
        EK_LOG(EK_LOG_WARN, "wayland", "{} larger than {} bytes: cut", sp_fmt_cstr(mime), sp_fmt_uint(EK_LINUX_CLIPBOARD_MAX));
        break;
      }
      c8 *bigger = ek_arena_push_no_zero(arena, cap * 2, 1);
      EK_MEM_COPY(bigger, buf, len);
      buf = bigger;
      cap *= 2;
    }
    ssize_t n = read(fds[0], buf + len, cap - len);
    if (n > 0) len += (u64)n;
    else if (n == 0 || (errno != EINTR && errno != EAGAIN)) done = true;
  }
  close(fds[0]);
  return (sp_str_t){ .data = buf, .len = (u32)len };
}

static void ek_wl_drag_enter(void *data, struct wl_data_device *device, u32 serial, struct wl_surface *surface,
                             wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
  (void)device;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (w->drag && w->drag != offer) ek_wl_drop_offer(w, w->drag);
  w->drag = offer;
  w->drag_files = offer && surface == w->surface && (ek_wl_offer_types(w, offer) & EK_WL_OFFER_URIS);
  w->drag_x = (f32)wl_fixed_to_double(x) * p->window.scale;
  w->drag_y = (f32)wl_fixed_to_double(y) * p->window.scale;
  if (!offer) return;
  wl_data_offer_accept(&w->c, offer, serial, w->drag_files ? "text/uri-list" : NULL);
  if (w->data_manager_version >= 3) {
    u32 copy = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
    wl_data_offer_set_actions(&w->c, offer, w->drag_files ? copy : 0, w->drag_files ? copy : 0);
  }
}

static void ek_wl_drag_leave(void *data, struct wl_data_device *device) {
  (void)device;
  ek_wayland_t *w = ek_wl(data);
  if (w->drag) ek_wl_drop_offer(w, w->drag);
  w->drag = NULL;
  w->drag_files = false;
}

static void ek_wl_drag_motion(void *data, struct wl_data_device *device, u32 time, wl_fixed_t x, wl_fixed_t y) {
  (void)device, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  w->drag_x = (f32)wl_fixed_to_double(x) * p->window.scale;
  w->drag_y = (f32)wl_fixed_to_double(y) * p->window.scale;
}

static void ek_wl_drag_drop(void *data, struct wl_data_device *device) {
  (void)device;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->drag) return;
  if (w->drag_files) {
    ek_temp_t temp = ek_temp_begin(p->arena);
    sp_str_t list = ek_wl_receive(w, w->drag, "text/uri-list", p->arena);
    u32 n = ek_linux_push_uri_list(p, list, w->drag_x, w->drag_y);
    ek_temp_end(temp);
    if (!n) EK_LOG(EK_LOG_WARN, "wayland", "drop: no files came with it");
    if (w->data_manager_version >= 3) wl_data_offer_finish(&w->c, w->drag);
  }
  ek_wl_drop_offer(w, w->drag);
  w->drag = NULL;
  w->drag_files = false;
}

static void ek_wl_selection(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
  (void)device;
  ek_wayland_t *w = ek_wl(data);
  if (w->selection && w->selection != offer) ek_wl_drop_offer(w, w->selection);
  w->selection = offer;
  EK_LOG(EK_LOG_DEBUG, "wayland", "clipboard: {} (types {})", sp_fmt_cstr(offer ? "another program's" : "empty"),
         sp_fmt_uint(ek_wl_offer_types(w, offer)));
}

static const struct wl_data_device_listener ek_wl_data_device_listener = {
  .data_offer = ek_wl_data_offer,
  .enter = ek_wl_drag_enter,
  .leave = ek_wl_drag_leave,
  .motion = ek_wl_drag_motion,
  .drop = ek_wl_drag_drop,
  .selection = ek_wl_selection,
};

// Our clipboard text, to a program that pastes it. The pipe's reader may be gone: SIGPIPE is held off around the
// write (and a pending one taken back), so a program closing early never kills ours.
static void ek_wl_source_send(void *data, struct wl_data_source *source, const c8 *mime, s32 fd) {
  (void)source, (void)mime;
  ek_platform_t *p = data;
  sigset_t pipe_set, old_set;
  sigemptyset(&pipe_set);
  sigaddset(&pipe_set, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &pipe_set, &old_set);
  int flags = fcntl(fd, F_GETFL);
  if (flags >= 0) fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  u64 at = 0;
  while (at < p->clipboard_text.len) {
    ssize_t n = write(fd, p->clipboard_text.data + at, p->clipboard_text.len - at);
    if (n > 0) at += (u64)n;
    else if (n < 0 && errno == EINTR) continue;
    else break;
  }
  close(fd);
  struct timespec zero = {0};
  while (sigtimedwait(&pipe_set, NULL, &zero) > 0) {}
  pthread_sigmask(SIG_SETMASK, &old_set, NULL);
}

static void ek_wl_source_cancelled(void *data, struct wl_data_source *source) {
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  wl_data_source_destroy(&w->c, source);
  if (w->source != source) return;
  w->source = NULL; // another program took the clipboard
  ek_arena_clear(p->clipboard);
  p->clipboard_text = (sp_str_t){0};
}

static void ek_wl_source_target(void *data, struct wl_data_source *source, const c8 *mime) {
  (void)data, (void)source, (void)mime;
}
static void ek_wl_source_dnd_dropped(void *data, struct wl_data_source *source) {
  (void)data, (void)source;
}
static void ek_wl_source_dnd_finished(void *data, struct wl_data_source *source) {
  (void)data, (void)source;
}
static void ek_wl_source_action(void *data, struct wl_data_source *source, u32 action) {
  (void)data, (void)source, (void)action;
}
static const struct wl_data_source_listener ek_wl_source_listener = {
  .target = ek_wl_source_target,
  .send = ek_wl_source_send,
  .cancelled = ek_wl_source_cancelled,
  .dnd_drop_performed = ek_wl_source_dnd_dropped,
  .dnd_finished = ek_wl_source_dnd_finished,
  .action = ek_wl_source_action,
};

// ---------------------------------------------------------------------------
// Input methods: text-input-v3. The input method's text comes in commit_string and counts at done; keys it does not
// take still come as keys (and type through xkbcommon). Preedit text (what a CJK input method is composing) is not
// shown in the field yet: the input method's own window shows it.

static void ek_wl_text_input_update(ek_platform_t *p, ek_wayland_t *w) {
  if (!w->text_input || !w->text_input_entered) return;
  bool want = !w->text_off;
  if (want) {
    zwp_text_input_v3_enable(&w->c, w->text_input);
    zwp_text_input_v3_set_content_type(&w->c, w->text_input, ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
                                       ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
    zwp_text_input_v3_set_cursor_rectangle(&w->c, w->text_input, w->ime_x, w->ime_y, w->ime_w, w->ime_h);
  } else if (w->text_input_on) {
    zwp_text_input_v3_disable(&w->c, w->text_input);
  }
  if (want || w->text_input_on) zwp_text_input_v3_commit(&w->c, w->text_input);
  w->text_input_on = want;
  (void)p;
}

static void ek_wl_ti_enter(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface) {
  (void)ti;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (surface != w->surface) return;
  w->text_input_entered = true;
  w->text_input_on = false;
  ek_wl_text_input_update(p, w);
}

static void ek_wl_ti_leave(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface) {
  (void)surface;
  ek_wayland_t *w = ek_wl(data);
  if (w->text_input_on) {
    zwp_text_input_v3_disable(&w->c, ti);
    zwp_text_input_v3_commit(&w->c, ti);
  }
  w->text_input_entered = false;
  w->text_input_on = false;
  w->commit_len = 0;
}

static void ek_wl_ti_preedit(void *data, struct zwp_text_input_v3 *ti, const c8 *text, s32 begin, s32 end) {
  (void)data, (void)ti, (void)text, (void)begin, (void)end;
}

static void ek_wl_ti_commit(void *data, struct zwp_text_input_v3 *ti, const c8 *text) {
  (void)ti;
  ek_wayland_t *w = ek_wl(data);
  w->commit_len = 0;
  if (!text) return;
  while (text[w->commit_len] && w->commit_len + 1 < sizeof(w->commit_text)) {
    w->commit_text[w->commit_len] = text[w->commit_len];
    w->commit_len++;
  }
}

static void ek_wl_ti_delete(void *data, struct zwp_text_input_v3 *ti, u32 before, u32 after) {
  (void)data, (void)ti, (void)before, (void)after; // we send no surrounding text, so there is none to delete
}

static void ek_wl_ti_done(void *data, struct zwp_text_input_v3 *ti, u32 serial) {
  (void)ti, (void)serial;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->text_off && w->commit_len) {
    sp_str_t text = { .data = w->commit_text, .len = w->commit_len };
    sp_str_for_utf8(text, it) ek_wl_push_codepoint(p, it.codepoint);
  }
  w->commit_len = 0;
}

static void ek_wl_ti_action(void *data, struct zwp_text_input_v3 *ti, u32 action, u32 serial) {
  (void)data, (void)ti, (void)action, (void)serial;
}
static void ek_wl_ti_language(void *data, struct zwp_text_input_v3 *ti, const c8 *language) {
  (void)data, (void)ti, (void)language;
}
static void ek_wl_ti_preedit_hint(void *data, struct zwp_text_input_v3 *ti, u32 start, u32 end, u32 hint) {
  (void)data, (void)ti, (void)start, (void)end, (void)hint;
}

static const struct zwp_text_input_v3_listener ek_wl_text_input_listener = {
  .enter = ek_wl_ti_enter,
  .leave = ek_wl_ti_leave,
  .preedit_string = ek_wl_ti_preedit,
  .commit_string = ek_wl_ti_commit,
  .delete_surrounding_text = ek_wl_ti_delete,
  .done = ek_wl_ti_done,
  .action = ek_wl_ti_action,
  .language = ek_wl_ti_language,
  .preedit_hint = ek_wl_ti_preedit_hint,
};

// ---------------------------------------------------------------------------
// Shared memory buffers: icons (and our own title bar). ARGB8888, premultiplied, rows top first.

static struct wl_buffer *ek_wl_shm_buffer(ek_wayland_t *w, u32 width, u32 height, u32 **pixels, u64 *size) {
  if (!w->shm || !width || !height) return NULL;
  u64 bytes = (u64)width * height * 4u;
  int fd = (int)syscall(SYS_memfd_create, "ek", 1u /* MFD_CLOEXEC */);
  if (fd < 0) return NULL;
  void *map = MAP_FAILED;
  if (ftruncate(fd, (off_t)bytes) == 0) map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (map == MAP_FAILED) {
    close(fd);
    return NULL;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(&w->c, w->shm, fd, (s32)bytes);
  struct wl_buffer *buffer = wl_shm_pool_create_buffer(&w->c, pool, 0, (s32)width, (s32)height, (s32)(width * 4u),
                                                       WL_SHM_FORMAT_ARGB8888);
  wl_shm_pool_destroy(&w->c, pool);
  close(fd);
  *pixels = map;
  *size = bytes;
  return buffer;
}

static void ek_wl_icon_size(void *data, struct xdg_toplevel_icon_manager_v1 *manager, s32 size) {
  (void)data, (void)manager, (void)size;
}
static void ek_wl_icon_done(void *data, struct xdg_toplevel_icon_manager_v1 *manager) {
  (void)data, (void)manager;
}
static const struct xdg_toplevel_icon_manager_v1_listener ek_wl_icon_manager_listener = {
  .icon_size = ek_wl_icon_size,
  .done = ek_wl_icon_done,
};

static struct xdg_toplevel *ek_wl_toplevel(ek_wayland_t *w) {
  return w->frame ? w->libdecor_frame_get_xdg_toplevel(w->frame) : w->toplevel;
}

// ---------------------------------------------------------------------------
// Our own title bar, where neither the compositor nor libdecor draws one: subsurfaces around the window (a title bar
// with the title in our pixel font, minimize, maximize and close; borders that resize), drawn into shared memory.
// The window's geometry takes them in, so the compositor's sizes are the whole window's.

static const u32 ek_wl_frame_colors[2][4] = {
  // background, text, hovered button, the edge next to the content
  { 0xFF3C3C3Cu, 0xFF9E9E9Eu, 0xFF505050u, 0xFF262626u }, // unfocused
  { 0xFF2D2D2Du, 0xFFEAEAEAu, 0xFF4A4A4Au, 0xFF1A1A1Au }, // focused
};
#define EK_WL_CLOSE_HOVER 0xFFC42B1Cu

static ek_wl_extents_t ek_wl_frame_extents(ek_wayland_t *w, u32 states) {
  if (w->decor_kind != EK_WL_DECOR_OWN || (states & EK_WL_FULLSCREEN)) return (ek_wl_extents_t){0};
  u32 border = (states & EK_WL_MAXIMIZED) || !w->resizable ? 0 : EK_WL_BORDER;
  return (ek_wl_extents_t){ .left = border, .top = EK_WL_TITLE, .right = border, .bottom = border };
}

static u32 ek_wl_frame_part_of(ek_wayland_t *w, struct wl_surface *surface) {
  for (u32 i = 1; i < EK_WL_PART_COUNT; i++) {
    if (surface && w->part_surface[i] == surface) return i;
  }
  return EK_WL_PART_NONE;
}

// The part's place (relative to the content's top left) and size, logical; zero size: not shown.
static void ek_wl_part_rect(ek_wayland_t *w, u32 part, s32 *x, s32 *y, u32 *width, u32 *height) {
  ek_wl_extents_t ex = ek_wl_frame_extents(w, w->states);
  u32 cw = w->logical_width, ch = w->logical_height;
  switch (part) {
    case EK_WL_PART_TITLE: *x = -(s32)ex.left; *y = -(s32)ex.top; *width = ex.top ? cw + ex.left + ex.right : 0; *height = ex.top; break;
    case EK_WL_PART_LEFT: *x = -(s32)ex.left; *y = 0; *width = ex.left; *height = ex.left ? ch + ex.bottom : 0; break;
    case EK_WL_PART_RIGHT: *x = (s32)cw; *y = 0; *width = ex.right; *height = ex.right ? ch + ex.bottom : 0; break;
    default: *x = 0; *y = (s32)ch; *width = ex.bottom ? cw : 0; *height = ex.bottom; break;
  }
}

static void ek_wl_buffer_release(void *data, struct wl_buffer *buffer) {
  ek_wl_shm_t *b = data;
  munmap(b->pixels, b->size);
  wl_buffer_destroy(b->c, buffer);
  *b = (ek_wl_shm_t){0};
}
static const struct wl_buffer_listener ek_wl_buffer_listener = { .release = ek_wl_buffer_release };

static void ek_wl_fill(ek_wl_shm_t *b, u32 bw, u32 bh, s32 x, s32 y, s32 width, s32 height, u32 color) {
  s32 x0 = EK_MAX(x, 0), y0 = EK_MAX(y, 0), x1 = EK_MIN(x + width, (s32)bw), y1 = EK_MIN(y + height, (s32)bh);
  for (s32 yy = y0; yy < y1; yy++) {
    for (s32 xx = x0; xx < x1; xx++) b->pixels[(u64)yy * bw + (u64)xx] = color;
  }
}

// Button icons, 10 logical pixels across, lines one logical pixel thick.
static void ek_wl_draw_button(ek_wl_shm_t *b, u32 bw, u32 bh, u32 button, bool maximized, s32 cx, s32 cy, s32 s, u32 color) {
  s32 n = 10 * s, x0 = cx - n / 2, y0 = cy - n / 2;
  if (button == EK_WL_BUTTON_MINIMIZE) {
    ek_wl_fill(b, bw, bh, x0, cy + 3 * s, n, s, color);
  } else if (button == EK_WL_BUTTON_MAXIMIZE && !maximized) {
    ek_wl_fill(b, bw, bh, x0, y0, n, s, color);
    ek_wl_fill(b, bw, bh, x0, y0 + n - s, n, s, color);
    ek_wl_fill(b, bw, bh, x0, y0, s, n, color);
    ek_wl_fill(b, bw, bh, x0 + n - s, y0, s, n, color);
  } else if (button == EK_WL_BUTTON_MAXIMIZE) { // restore: two squares
    s32 m = 8 * s;
    ek_wl_fill(b, bw, bh, x0 + 2 * s, y0, m, s, color);
    ek_wl_fill(b, bw, bh, x0 + n - s, y0, s, m, color);
    ek_wl_fill(b, bw, bh, x0, y0 + 2 * s, m, s, color);
    ek_wl_fill(b, bw, bh, x0, y0 + n - s, m, s, color);
    ek_wl_fill(b, bw, bh, x0, y0 + 2 * s, s, m, color);
    ek_wl_fill(b, bw, bh, x0 + m - s, y0 + 2 * s, s, m, color);
  } else if (button == EK_WL_BUTTON_CLOSE) {
    for (s32 i = 0; i < n; i++) {
      ek_wl_fill(b, bw, bh, x0 + i, y0 + i, s, s, color);
      ek_wl_fill(b, bw, bh, x0 + n - s - i, y0 + i, s, s, color);
    }
  }
}

// The buttons, right to left from the content's right edge: close, maximize (resizable windows), minimize.
static u32 ek_wl_frame_buttons(ek_wayland_t *w, u32 out[3]) {
  u32 n = 0;
  out[n++] = EK_WL_BUTTON_CLOSE;
  if (w->resizable) out[n++] = EK_WL_BUTTON_MAXIMIZE;
  out[n++] = EK_WL_BUTTON_MINIMIZE;
  return n;
}

static void ek_wl_draw_title(ek_platform_t *p, ek_wayland_t *w, ek_wl_shm_t *b, u32 bw, u32 bh, s32 s) {
  const u32 *colors = ek_wl_frame_colors[p->window.focused ? 1 : 0];
  ek_wl_extents_t ex = ek_wl_frame_extents(w, w->states);
  ek_wl_fill(b, bw, bh, 0, 0, (s32)bw, (s32)bh, colors[0]);
  ek_wl_fill(b, bw, bh, (s32)ex.left * s, (s32)bh - s, (s32)w->logical_width * s, s, colors[3]);
  u32 buttons[3];
  u32 count = ek_wl_frame_buttons(w, buttons);
  s32 right = (s32)(ex.left + w->logical_width) * s, size = (s32)EK_WL_TITLE * s;
  for (u32 i = 0; i < count; i++) {
    s32 x = right - (s32)(i + 1) * size;
    if (w->frame_hover == buttons[i]) {
      ek_wl_fill(b, bw, bh, x, 0, size, size, buttons[i] == EK_WL_BUTTON_CLOSE ? EK_WL_CLOSE_HOVER : colors[2]);
    }
    ek_wl_draw_button(b, bw, bh, buttons[i], p->window.maximized, x + size / 2, size / 2, s, colors[1]);
  }
  // The title, in the pixel font at twice its size, centred in the room the buttons leave (cut with "..." when long).
  s32 g = 2 * s, cell = (s32)EK_PIXEL_FONT_CELL_W * g;
  s32 room = right - (s32)count * size - (s32)ex.left * s - 16 * s;
  u32 len = 0;
  while (w->title[len]) len++;
  u32 fit = room > 0 ? (u32)(room / cell) : 0;
  bool cut = len > fit;
  u32 shown = cut ? (fit > 3 ? fit - 3 : 0) : len;
  s32 text_w = (s32)(shown + (cut ? 3u : 0u)) * cell;
  s32 x = (s32)ex.left * s + 8 * s + EK_MAX((room - text_w) / 2, 0);
  s32 y = (size - (s32)EK_PIXEL_FONT_ASCENT * g) / 2;
  for (u32 i = 0; i < shown + (cut ? 3u : 0u); i++, x += cell) {
    u32 c = i < shown ? (u8)w->title[i] : '.';
    if (c < EK_PIXEL_FONT_FIRST || c >= EK_PIXEL_FONT_FIRST + EK_PIXEL_FONT_COUNT) c = '?';
    const u8 *rows = ek_pixel_font_rows[c - EK_PIXEL_FONT_FIRST];
    for (s32 row = 0; row < 8; row++) {
      for (s32 col = 0; col < 5; col++) {
        if (rows[row] & (0x10u >> col)) ek_wl_fill(b, bw, bh, x + col * g, y + row * g, g, g, colors[1]);
      }
    }
  }
}

static void ek_wl_frame_draw(ek_platform_t *p, ek_wayland_t *w) {
  w->frame_dirty = false;
  s32 s = (s32)(p->window.scale + 0.99f);
  if (s < 1) s = 1;
  for (u32 part = 1; part < EK_WL_PART_COUNT; part++) {
    struct wl_surface *surface = w->part_surface[part];
    if (!surface) continue;
    s32 x, y;
    u32 width, height;
    ek_wl_part_rect(w, part, &x, &y, &width, &height);
    wl_subsurface_set_position(&w->c, w->part_sub[part], x, y);
    if (!width || !height) {
      wl_surface_attach(&w->c, surface, NULL, 0, 0);
      wl_surface_commit(&w->c, surface);
      continue;
    }
    ek_wl_shm_t *b = NULL;
    for (u32 i = 0; i < EK_WL_FRAME_BUFFERS && !b; i++) {
      if (!w->frame_buffers[i].buffer) b = &w->frame_buffers[i];
    }
    u32 bw = width * (u32)s, bh = height * (u32)s;
    if (!b || !(b->buffer = ek_wl_shm_buffer(w, bw, bh, &b->pixels, &b->size))) {
      w->frame_dirty = true; // all in use: next time
      return;
    }
    b->c = &w->c;
    wl_buffer_add_listener(&w->c, b->buffer, &ek_wl_buffer_listener, b);
    if (part == EK_WL_PART_TITLE) {
      ek_wl_draw_title(p, w, b, bw, bh, s);
    } else { // borders: clear, with a dark line along the content
      const u32 *colors = ek_wl_frame_colors[p->window.focused ? 1 : 0];
      EK_MEM_ZERO(b->pixels, b->size);
      if (part == EK_WL_PART_LEFT) ek_wl_fill(b, bw, bh, (s32)bw - s, 0, s, (s32)bh - (s32)EK_WL_BORDER * s, colors[3]);
      if (part == EK_WL_PART_RIGHT) ek_wl_fill(b, bw, bh, 0, 0, s, (s32)bh - (s32)EK_WL_BORDER * s, colors[3]);
      if (part == EK_WL_PART_BOTTOM) ek_wl_fill(b, bw, bh, 0, 0, (s32)bw, s, colors[3]);
    }
    if (w->compositor_version >= 3) wl_surface_set_buffer_scale(&w->c, surface, s);
    wl_surface_attach(&w->c, surface, b->buffer, 0, 0);
    wl_surface_damage(&w->c, surface, 0, 0, INT_MAX, INT_MAX);
    wl_surface_commit(&w->c, surface);
  }
}

// What the pointer is over on a part: an edge to resize from (xdg's edge), a button, or the title (move).
typedef struct { u32 edge; u32 button; ek_cursor_t cursor; } ek_wl_zone_t;

static ek_wl_zone_t ek_wl_frame_zone(ek_platform_t *p, ek_wayland_t *w, u32 part, f32 x, f32 y) {
  (void)p;
  ek_wl_extents_t ex = ek_wl_frame_extents(w, w->states);
  f32 cw = (f32)w->logical_width, ch = (f32)w->logical_height, corner = (f32)EK_WL_CORNER;
  bool resize = w->resizable && !(w->states & (EK_WL_MAXIMIZED | EK_WL_FULLSCREEN));
  u32 edge = 0;
  if (part == EK_WL_PART_TITLE) {
    if (resize && y < (f32)EK_WL_BORDER) {
      edge = x < (f32)ex.left + corner ? XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT
           : x > (f32)ex.left + cw - corner ? XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT : XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    } else {
      u32 buttons[3];
      u32 count = ek_wl_frame_buttons(w, buttons);
      f32 from_right = (f32)ex.left + cw - x;
      if (from_right > 0.0f && from_right < (f32)(count * EK_WL_TITLE)) {
        return (ek_wl_zone_t){ .button = buttons[(u32)(from_right / (f32)EK_WL_TITLE)], .cursor = EK_CURSOR_ARROW };
      }
      return (ek_wl_zone_t){ .cursor = EK_CURSOR_ARROW };
    }
  } else if (part == EK_WL_PART_LEFT) {
    edge = y > ch + (f32)ex.bottom - corner ? XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT : XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
  } else if (part == EK_WL_PART_RIGHT) {
    edge = y > ch + (f32)ex.bottom - corner ? XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT : XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
  } else {
    edge = x < corner ? XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT
         : x > cw - corner ? XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT : XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
  }
  ek_cursor_t cursor = EK_CURSOR_ARROW;
  switch (edge) {
    case XDG_TOPLEVEL_RESIZE_EDGE_TOP: case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM: cursor = EK_CURSOR_RESIZE_NS; break;
    case XDG_TOPLEVEL_RESIZE_EDGE_LEFT: case XDG_TOPLEVEL_RESIZE_EDGE_RIGHT: cursor = EK_CURSOR_RESIZE_EW; break;
    case XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT: case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT: cursor = EK_CURSOR_RESIZE_NWSE; break;
    case XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT: case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT: cursor = EK_CURSOR_RESIZE_NESW; break;
    default: break;
  }
  return (ek_wl_zone_t){ .edge = edge, .cursor = cursor };
}

static void ek_wl_pointer_shape(ek_platform_t *p, ek_wayland_t *w, ek_cursor_t cursor) {
  if (w->cursor_shape) wp_cursor_shape_device_v1_set_shape(&w->c, w->cursor_shape, w->pointer_serial, ek_wl_cursor_shapes[cursor]);
  else ek_wl_theme_cursor(p, w, cursor);
}

static void ek_wl_frame_enter(ek_platform_t *p, ek_wayland_t *w, u32 part, f32 x, f32 y) {
  w->frame_part = part;
  w->frame_cursor = EK_CURSOR_COUNT; // set it, whatever it was
  ek_wl_frame_motion(p, w, x, y);
}

static void ek_wl_frame_motion(ek_platform_t *p, ek_wayland_t *w, f32 x, f32 y) {
  w->frame_x = x;
  w->frame_y = y;
  ek_wl_zone_t zone = ek_wl_frame_zone(p, w, w->frame_part, x, y);
  if (zone.button != w->frame_hover) {
    w->frame_hover = zone.button;
    w->frame_dirty = true;
  }
  if (zone.cursor != w->frame_cursor) {
    w->frame_cursor = zone.cursor;
    ek_wl_pointer_shape(p, w, zone.cursor);
  }
}

static void ek_wl_frame_button(ek_platform_t *p, ek_wayland_t *w, u32 serial, u32 time, u32 button, u32 state) {
  if (!w->toplevel || !w->seat) return;
  bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
  ek_wl_zone_t zone = ek_wl_frame_zone(p, w, w->frame_part, w->frame_x, w->frame_y);
  if (button == BTN_RIGHT && pressed && w->frame_part == EK_WL_PART_TITLE && !zone.button) {
    xdg_toplevel_show_window_menu(&w->c, w->toplevel, w->seat, serial, (s32)w->frame_x, (s32)w->frame_y);
    return;
  }
  if (button != BTN_LEFT) return;
  if (!pressed) {
    u32 act = w->frame_pressed == zone.button ? zone.button : EK_WL_BUTTON_NONE;
    w->frame_pressed = EK_WL_BUTTON_NONE;
    if (act == EK_WL_BUTTON_CLOSE) ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
    else if (act == EK_WL_BUTTON_MINIMIZE) xdg_toplevel_set_minimized(&w->c, w->toplevel);
    else if (act == EK_WL_BUTTON_MAXIMIZE && p->window.maximized) xdg_toplevel_unset_maximized(&w->c, w->toplevel);
    else if (act == EK_WL_BUTTON_MAXIMIZE) xdg_toplevel_set_maximized(&w->c, w->toplevel);
    return;
  }
  if (zone.edge) {
    xdg_toplevel_resize(&w->c, w->toplevel, w->seat, serial, zone.edge);
  } else if (zone.button) {
    w->frame_pressed = zone.button;
  } else if (w->resizable && time - w->title_click_ms < EK_WL_DOUBLE_CLICK_MS) {
    if (p->window.maximized) xdg_toplevel_unset_maximized(&w->c, w->toplevel);
    else xdg_toplevel_set_maximized(&w->c, w->toplevel);
    w->title_click_ms = time - EK_WL_DOUBLE_CLICK_MS; // a third click is not another double click
  } else {
    w->title_click_ms = time;
    xdg_toplevel_move(&w->c, w->toplevel, w->seat, serial);
  }
}

static void ek_wl_frame_create(ek_wayland_t *w) {
  for (u32 part = 1; part < EK_WL_PART_COUNT; part++) {
    w->part_surface[part] = wl_compositor_create_surface(&w->c, w->compositor);
    w->part_sub[part] = wl_subcompositor_get_subsurface(&w->c, w->subcompositor, w->part_surface[part], w->surface);
    wl_subsurface_set_desync(&w->c, w->part_sub[part]); // a hover shows at once, not with the next frame
  }
  w->decor_kind = EK_WL_DECOR_OWN;
  w->frame_dirty = true;
}

static void ek_wl_set_title_text(ek_wayland_t *w, sp_str_t title) {
  u32 n = 0;
  sp_str_for_utf8(title, it) {
    if (n + 1 >= sizeof(w->title)) break;
    w->title[n++] = it.codepoint >= 32 && it.codepoint < 127 ? (c8)it.codepoint : '?';
  }
  w->title[n] = '\0';
  w->frame_dirty = true;
}

// ---------------------------------------------------------------------------
// Seat and registry

static void ek_wl_seat_capabilities(void *data, struct wl_seat *seat, u32 caps) {
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  bool keyboard = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
  bool pointer = (caps & WL_SEAT_CAPABILITY_POINTER) != 0;
  bool touch = (caps & WL_SEAT_CAPABILITY_TOUCH) != 0;
  if (touch && !w->touch) {
    w->touch = wl_seat_get_touch(&w->c, seat);
    wl_touch_add_listener(&w->c, w->touch, &ek_wl_touch_listener, p);
  } else if (!touch && w->touch) {
    if (w->touching) ek_wl_touch_up(p, w->touch, 0, 0, w->touch_id);
    if (w->seat_version >= WL_TOUCH_RELEASE_SINCE_VERSION) wl_touch_release(&w->c, w->touch);
    else wl_touch_destroy(&w->c, w->touch);
    w->touch = NULL;
  }
  if (keyboard && !w->keyboard) {
    w->keyboard = wl_seat_get_keyboard(&w->c, seat);
    wl_keyboard_add_listener(&w->c, w->keyboard, &ek_wl_keyboard_listener, p);
  } else if (!keyboard && w->keyboard) {
    ek_wl_release_keys(p, w);
    if (w->seat_version >= WL_KEYBOARD_RELEASE_SINCE_VERSION) wl_keyboard_release(&w->c, w->keyboard);
    else wl_keyboard_destroy(&w->c, w->keyboard);
    w->keyboard = NULL;
  }
  if (pointer && !w->pointer) {
    w->pointer = wl_seat_get_pointer(&w->c, seat);
    wl_pointer_add_listener(&w->c, w->pointer, &ek_wl_pointer_listener, p);
    if (w->cursor_shape_manager) {
      w->cursor_shape = wp_cursor_shape_manager_v1_get_pointer(&w->c, w->cursor_shape_manager, w->pointer);
    }
    ek_wl_update_relative(p, w);
  } else if (!pointer && w->pointer) {
    bool relative = w->relative;
    w->relative = false;
    ek_wl_update_relative(p, w);
    w->relative = relative;
    if (w->cursor_shape) wp_cursor_shape_device_v1_destroy(&w->c, w->cursor_shape);
    w->cursor_shape = NULL;
    if (w->seat_version >= WL_POINTER_RELEASE_SINCE_VERSION) wl_pointer_release(&w->c, w->pointer);
    else wl_pointer_destroy(&w->c, w->pointer);
    w->pointer = NULL;
    w->pointer_inside = false;
  }
}

static void ek_wl_seat_name(void *data, struct wl_seat *seat, const c8 *name) {
  (void)data, (void)seat, (void)name;
}
static const struct wl_seat_listener ek_wl_seat_listener = { .capabilities = ek_wl_seat_capabilities, .name = ek_wl_seat_name };

static void *ek_wl_bind(ek_wayland_t *w, u32 name, const struct wl_interface *iface, u32 offered, u32 wanted) {
  return wl_registry_bind(&w->c, w->registry, name, iface, EK_MIN(offered, wanted));
}

static void ek_wl_global(void *data, struct wl_registry *registry, u32 name, const c8 *interface, u32 version) {
  (void)registry;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (sp_cstr_equal(interface, "wl_compositor")) {
    w->compositor_version = EK_MIN(version, 6u);
    w->compositor = ek_wl_bind(w, name, &wl_compositor_interface, version, 6);
  } else if (sp_cstr_equal(interface, "xdg_wm_base")) {
    w->wm_base = ek_wl_bind(w, name, &xdg_wm_base_interface, version, 6);
    xdg_wm_base_add_listener(&w->c, w->wm_base, &ek_wl_wm_base_listener, p);
  } else if (sp_cstr_equal(interface, "zxdg_decoration_manager_v1")) {
    w->decoration_manager = ek_wl_bind(w, name, &zxdg_decoration_manager_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "wp_fractional_scale_manager_v1")) {
    w->fractional_manager = ek_wl_bind(w, name, &wp_fractional_scale_manager_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "zxdg_output_manager_v1")) {
    w->xdg_output_manager = ek_wl_bind(w, name, &zxdg_output_manager_v1_interface, version, 3);
    ek_wl_xdg_outputs(p, w);
  } else if (sp_cstr_equal(interface, "wp_viewporter")) {
    w->viewporter = ek_wl_bind(w, name, &wp_viewporter_interface, version, 1);
  } else if (sp_cstr_equal(interface, "wp_cursor_shape_manager_v1")) {
    w->cursor_shape_manager = ek_wl_bind(w, name, &wp_cursor_shape_manager_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "zwp_relative_pointer_manager_v1")) {
    w->relative_manager = ek_wl_bind(w, name, &zwp_relative_pointer_manager_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "zwp_pointer_constraints_v1")) {
    w->constraints = ek_wl_bind(w, name, &zwp_pointer_constraints_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "wl_subcompositor")) {
    w->subcompositor = ek_wl_bind(w, name, &wl_subcompositor_interface, version, 1);
  } else if (sp_cstr_equal(interface, "wl_shm")) {
    w->shm = ek_wl_bind(w, name, &wl_shm_interface, version, 1);
  } else if (sp_cstr_equal(interface, "wl_data_device_manager")) {
    w->data_manager_version = EK_MIN(version, 3u);
    w->data_manager = ek_wl_bind(w, name, &wl_data_device_manager_interface, version, 3);
  } else if (sp_cstr_equal(interface, "zwp_text_input_manager_v3")) {
    w->text_input_manager = ek_wl_bind(w, name, &zwp_text_input_manager_v3_interface, version, 1);
  } else if (sp_cstr_equal(interface, "xdg_toplevel_icon_manager_v1")) {
    w->icon_manager = ek_wl_bind(w, name, &xdg_toplevel_icon_manager_v1_interface, version, 1);
    xdg_toplevel_icon_manager_v1_add_listener(&w->c, w->icon_manager, &ek_wl_icon_manager_listener, p);
  } else if (sp_cstr_equal(interface, "wl_seat") && !w->seat) { // the first seat only
    w->seat_version = EK_MIN(version, 9u);
    w->seat = ek_wl_bind(w, name, &wl_seat_interface, version, 9);
    wl_seat_add_listener(&w->c, w->seat, &ek_wl_seat_listener, p);
  } else if (sp_cstr_equal(interface, "wl_output")) {
    for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
      ek_wl_output_t *o = &w->outputs[i];
      if (o->output) continue;
      *o = (ek_wl_output_t){ .name = name, .scale = 1 };
      o->output = ek_wl_bind(w, name, &wl_output_interface, version, 4);
      wl_output_add_listener(&w->c, o->output, &ek_wl_output_listener, p);
      ek_wl_xdg_outputs(p, w);
      break;
    }
  }
}

static void ek_wl_global_remove(void *data, struct wl_registry *registry, u32 name) {
  (void)registry;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    ek_wl_output_t *o = &w->outputs[i];
    if (!o->output || o->name != name) continue;
    if (o->xdg) zxdg_output_v1_destroy(&w->c, o->xdg);
    if (wl_output_get_version(&w->c, o->output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(&w->c, o->output);
    else wl_output_destroy(&w->c, o->output);
    *o = (ek_wl_output_t){0};
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
    if (w->configured) ek_wl_update_size(p, w);
  }
}

static const struct wl_registry_listener ek_wl_registry_listener = {
  .global = ek_wl_global,
  .global_remove = ek_wl_global_remove,
};

// ---------------------------------------------------------------------------
// Open and close

static bool ek_wl_load(void *lib, const c8 *name, void **out) {
  *out = ek_platform_library_symbol(lib, name);
  return *out != NULL;
}

static void ek_wl_set_title(ek_platform_t *p, sp_str_t title) {
  ek_wayland_t *w = ek_wl(p);
  ek_wl_set_title_text(w, title);
  ek_temp_t temp = ek_temp_begin(p->arena);
  c8 *text = ek_arena_cstr(p->arena, title);
  if (w->frame) {
    w->libdecor_frame_set_title(w->frame, text);
  } else if (w->toplevel) {
    xdg_toplevel_set_title(&w->c, w->toplevel, text);
  }
  ek_temp_end(temp);
}

static void ek_wl_close(ek_platform_t *p);

static void ek_wl_set_size(ek_platform_t *p, u32 width, u32 height);

// The output the window is on (before it is on any: the largest), in logical units. A window
// that wouldn't fit it shrinks (ek_window_fit_work_area: Wayland doesn't say where panels are).
static void ek_wl_fit_output(ek_platform_t *p, ek_wayland_t *w) {
  f32 scale = ek_wl_scale(w);
  u32 out_w = 0, out_h = 0;
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    const ek_wl_output_t *o = &w->outputs[i];
    if (!o->output || !o->width || !o->height) continue;
    // xdg-output's size; without it, the mode at the window's scale when the compositor has said it (before that
    // ek_wl_scale guesses the largest integer scale, which would shrink the window too much).
    if (!o->logical_width && !(w->viewport && w->scale120) && w->surface_scale <= 0) continue;
    u32 lw = o->logical_width ? o->logical_width : ek_wl_logical(o->width, scale);
    u32 lh = o->logical_height ? o->logical_height : ek_wl_logical(o->height, scale);
    if (o->entered) {
      out_w = lw, out_h = lh;
      break;
    }
    if ((u64)lw * lh > (u64)out_w * out_h) out_w = lw, out_h = lh;
  }
  u32 lw = w->logical_width, lh = w->logical_height;
  if (!ek_window_fit_work_area(&lw, &lh, out_w, out_h)) return;
  EK_LOG(EK_LOG_DEBUG, "wayland", "window shrunk to {}x{} to fit its output ({}x{})", sp_fmt_uint(lw), sp_fmt_uint(lh),
         sp_fmt_uint(out_w), sp_fmt_uint(out_h));
  ek_wl_set_size(p, ek_wl_pixels(lw, scale), ek_wl_pixels(lh, scale));
}

static bool ek_wl_open(ek_platform_t *p, const ek_window_desc_t *desc) {
  ek_wayland_t *w = EK_PUSH(p->arena, ek_wayland_t);
  p->wayland = w; // from here on, ek_wl_close cleans up whatever got made

  sp_str_t display_name = ek_platform_env(p, "WAYLAND_DISPLAY");
  if (!display_name.len) {
    EK_LOG(EK_LOG_DEBUG, "wayland", "WAYLAND_DISPLAY is not set: not a Wayland session");
    return false;
  }
  w->lib = ek_platform_library_open("libwayland-client.so.0");
  w->lib_xkb = ek_platform_library_open("libxkbcommon.so.0");
  if (!w->lib || !w->lib_xkb) {
    EK_LOG(EK_LOG_WARN, "wayland", "could not load {}", sp_fmt_cstr(!w->lib ? "libwayland-client.so.0" : "libxkbcommon.so.0"));
    return false;
  }
  bool ok = true;
#define EK_WL_LOAD(ret, name, params) ok = ek_wl_load(w->lib, #name, (void **)&w->name) && ok;
  EK_WL_FUNCTIONS(EK_WL_LOAD)
#undef EK_WL_LOAD
  ok = ek_wl_load(w->lib, "wl_proxy_marshal_flags", (void **)&w->c.proxy_marshal_flags) && ok;
  ok = ek_wl_load(w->lib, "wl_proxy_add_listener", (void **)&w->c.proxy_add_listener) && ok;
  ok = ek_wl_load(w->lib, "wl_proxy_destroy", (void **)&w->c.proxy_destroy) && ok;
  ok = ek_wl_load(w->lib, "wl_proxy_get_version", (void **)&w->c.proxy_get_version) && ok;
  ok = ek_wl_load(w->lib, "wl_proxy_set_user_data", (void **)&w->c.proxy_set_user_data) && ok;
  ok = ek_wl_load(w->lib, "wl_proxy_get_user_data", (void **)&w->c.proxy_get_user_data) && ok;
  if (!ok) {
    EK_LOG(EK_LOG_WARN, "wayland", "libwayland-client is older than 1.20");
    return false;
  }
#define EK_WL_LOAD(ret, name, params) ok = ek_wl_load(w->lib_xkb, #name, (void **)&w->name) && ok;
  EK_XKB_FUNCTIONS(EK_WL_LOAD)
#undef EK_WL_LOAD
  if (!ok) {
    EK_LOG(EK_LOG_WARN, "wayland", "libxkbcommon lacks functions we need");
    return false;
  }
  w->have_compose = true;
#define EK_WL_LOAD(ret, name, params) w->have_compose = ek_wl_load(w->lib_xkb, #name, (void **)&w->name) && w->have_compose;
  EK_XKB_COMPOSE_FUNCTIONS(EK_WL_LOAD)
#undef EK_WL_LOAD

  w->display = w->wl_display_connect(NULL);
  if (!w->display) {
    EK_LOG(EK_LOG_WARN, "wayland", "could not connect to the compositor ({})", sp_fmt_str(display_name));
    return false;
  }
  w->registry = wl_display_get_registry(&w->c, w->display);
  wl_registry_add_listener(&w->c, w->registry, &ek_wl_registry_listener, p);
  w->wl_display_roundtrip(w->display); // the globals
  w->wl_display_roundtrip(w->display); // their first events: seat capabilities, outputs
  if (!w->compositor || !w->wm_base) {
    EK_LOG(EK_LOG_WARN, "wayland", "the compositor has no {}", sp_fmt_cstr(!w->compositor ? "wl_compositor" : "xdg_wm_base"));
    return false;
  }

  EK_LOG(EK_LOG_DEBUG, "wayland", "compositor: decorations {}, fractional scale {}, viewporter {}, cursor shapes {}, "
         "relative pointer {}, pointer constraints {}, clipboard {}, input methods {}, icons {}",
         sp_fmt_cstr(w->decoration_manager ? "yes" : "no"), sp_fmt_cstr(w->fractional_manager ? "yes" : "no"),
         sp_fmt_cstr(w->viewporter ? "yes" : "no"), sp_fmt_cstr(w->cursor_shape_manager ? "yes" : "no"),
         sp_fmt_cstr(w->relative_manager ? "yes" : "no"), sp_fmt_cstr(w->constraints ? "yes" : "no"),
         sp_fmt_cstr(w->data_manager ? "yes" : "no"), sp_fmt_cstr(w->text_input_manager ? "yes" : "no"),
         sp_fmt_cstr(w->icon_manager ? "yes" : "no"));
  if (w->data_manager && w->seat) {
    w->data_device = wl_data_device_manager_get_data_device(&w->c, w->data_manager, w->seat);
    wl_data_device_add_listener(&w->c, w->data_device, &ek_wl_data_device_listener, p);
  }
  if (w->text_input_manager && w->seat) {
    w->text_input = zwp_text_input_manager_v3_get_text_input(&w->c, w->text_input_manager, w->seat);
    zwp_text_input_v3_add_listener(&w->c, w->text_input, &ek_wl_text_input_listener, p);
  }

  // The keyboard: keymaps come with the keyboard, compose tables from the locale (as X11's input method does).
  w->xkb = w->xkb_context_new(0);
  if (w->have_compose && w->xkb) {
    const c8 *ctype = setlocale(LC_CTYPE, NULL);
    if (!ctype || sp_cstr_equal(ctype, "C") || sp_cstr_equal(ctype, "POSIX")) ctype = setlocale(LC_CTYPE, "");
    const c8 *locale = getenv("LC_ALL");
    if (!locale || !*locale) locale = getenv("LC_CTYPE");
    if (!locale || !*locale) locale = getenv("LANG");
    if (!locale || !*locale) locale = ctype && *ctype ? ctype : "C";
    w->compose_table = w->xkb_compose_table_new_from_locale(w->xkb, locale, 0);
    if (w->compose_table) w->compose = w->xkb_compose_state_new(w->compose_table, 0);
  }

  w->surface = wl_compositor_create_surface(&w->c, w->compositor);
  wl_surface_add_listener(&w->c, w->surface, &ek_wl_surface_listener, p);
  if (w->fractional_manager && w->viewporter) {
    w->fractional = wp_fractional_scale_manager_v1_get_fractional_scale(&w->c, w->fractional_manager, w->surface);
    wp_fractional_scale_v1_add_listener(&w->c, w->fractional, &ek_wl_fractional_listener, p);
  }
  if (w->viewporter) w->viewport = wp_viewporter_get_viewport(&w->c, w->viewporter, w->surface);

  // Sizes in the desc are logical, which is what Wayland's are.
  w->logical_width = w->fixed_width = EK_CLAMP(desc->width, 1u, EK_WL_MAX_SIDE);
  w->logical_height = w->fixed_height = EK_CLAMP(desc->height, 1u, EK_WL_MAX_SIDE);
  w->min_width = EK_MIN(desc->min_width, EK_WL_MAX_SIDE);
  w->min_height = EK_MIN(desc->min_height, EK_WL_MAX_SIDE);
  w->max_width = EK_MIN(desc->max_width, EK_WL_MAX_SIDE);
  w->max_height = EK_MIN(desc->max_height, EK_WL_MAX_SIDE);
  w->resizable = desc->resizable;
  w->cursor = EK_CURSOR_ARROW;

  ek_temp_t temp = ek_temp_begin(p->arena);
  c8 *title = ek_arena_cstr(p->arena, desc->title);

  if (desc->hidden) {
    // Hidden (headless): never give the surface a toplevel role, so tiling compositors don't map or resize it.
    ek_temp_end(temp);
    ek_wl_update_size(p, w);
    w->wl_display_flush(w->display);
    return true;
  }

  // Decorations: the compositor's, else libdecor's, else none.
  bool decorated = !desc->undecorated;
  ek_wl_set_title_text(w, desc->title);
  bool use_libdecor = !sp_str_equal_cstr(ek_platform_env(p, "EK_LIBDECOR"), "0");
  if (decorated && !w->decoration_manager && use_libdecor) {
    w->lib_decor = ek_platform_library_open("libdecor-0.so.0");
    if (w->lib_decor) {
      bool decor_ok = true;
#define EK_WL_LOAD(ret, name, params) decor_ok = ek_wl_load(w->lib_decor, #name, (void **)&w->name) && decor_ok;
      EK_LIBDECOR_FUNCTIONS(EK_WL_LOAD)
#undef EK_WL_LOAD
      if (decor_ok) w->decor = w->libdecor_new(w->display, &ek_wl_decor_interface);
      if (!w->decor) EK_LOG(EK_LOG_DEBUG, "wayland", "libdecor did not start: our own title bar instead");
    } else {
      EK_LOG(EK_LOG_DEBUG, "wayland", "the compositor draws no title bars and libdecor is not installed: our own instead");
    }
  }
  if (w->decor) {
    w->frame = w->libdecor_decorate(w->decor, w->surface, &ek_wl_frame_interface, p);
  }
  if (w->frame) {
    w->decor_kind = EK_WL_DECOR_LIBDECOR;
    w->libdecor_frame_set_title(w->frame, title);
    w->libdecor_frame_set_app_id(w->frame, title);
    if (!w->resizable) w->libdecor_frame_unset_capabilities(w->frame, EK_LIBDECOR_ACTION_RESIZE);
    ek_wl_apply_limits(w);
    if (desc->mode == EK_WINDOW_FULLSCREEN) w->libdecor_frame_set_fullscreen(w->frame, NULL);
    else if (desc->maximized) w->libdecor_frame_set_maximized(w->frame);
    w->libdecor_frame_map(w->frame);
  } else {
    w->xdg_surface = xdg_wm_base_get_xdg_surface(&w->c, w->wm_base, w->surface);
    xdg_surface_add_listener(&w->c, w->xdg_surface, &ek_wl_xdg_surface_listener, p);
    w->toplevel = xdg_surface_get_toplevel(&w->c, w->xdg_surface);
    xdg_toplevel_add_listener(&w->c, w->toplevel, &ek_wl_toplevel_listener, p);
    xdg_toplevel_set_title(&w->c, w->toplevel, title);
    xdg_toplevel_set_app_id(&w->c, w->toplevel, title); // what compositors match window rules on
    if (decorated && !w->decoration_manager && !desc->hidden && w->subcompositor && w->shm) ek_wl_frame_create(w);
    ek_wl_apply_limits(w);
    if (w->decoration_manager) {
      w->decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(&w->c, w->decoration_manager, w->toplevel);
      zxdg_toplevel_decoration_v1_add_listener(&w->c, w->decoration, &ek_wl_decoration_listener, p);
      zxdg_toplevel_decoration_v1_set_mode(&w->c, w->decoration, decorated ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                                                                           : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
    }
    if (desc->mode == EK_WINDOW_FULLSCREEN) xdg_toplevel_set_fullscreen(&w->c, w->toplevel, NULL);
    else if (desc->maximized) xdg_toplevel_set_maximized(&w->c, w->toplevel);
    wl_surface_commit(&w->c, w->surface); // no buffer yet: asks for the first configure
  }
  ek_temp_end(temp);

  // The first configure says the size; the window shows with the first frame drawn after it.
  for (u32 i = 0; i < 100 && !w->configured; i++) {
    if (w->decor) w->libdecor_dispatch(w->decor, 0);
    if (w->wl_display_roundtrip(w->display) < 0) break;
  }
  if (!w->configured) {
    EK_LOG(EK_LOG_WARN, "wayland", "the compositor never configured the window");
    return false;
  }
  w->wl_display_roundtrip(w->display); // the scale, which may come once the window has a place
  ek_wl_update_size(p, w);
  // Still the size asked for (the compositor didn't tile or maximize it), before anything is drawn: smaller where
  // it wouldn't fit the screen.
  bool ours = w->logical_width == EK_CLAMP(desc->width, 1u, EK_WL_MAX_SIDE) &&
              w->logical_height == EK_CLAMP(desc->height, 1u, EK_WL_MAX_SIDE);
  if (ours && desc->mode == EK_WINDOW_WINDOWED && !desc->maximized && !desc->hidden && !p->window.maximized &&
      !p->window.fullscreen) {
    ek_wl_fit_output(p, w);
  }
  w->wl_display_flush(w->display);
  return true;
}

static void ek_wl_close(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (!w) return;
  if (w->display) {
    const ek_wl_calls_t *c = &w->c;
    if (w->source) wl_data_source_destroy(c, w->source);
    for (u32 i = 0; i < EK_WL_OFFERS; i++) {
      if (w->offers[i].offer) wl_data_offer_destroy(c, w->offers[i].offer);
    }
    if (w->data_device) wl_data_device_destroy(c, w->data_device);
    if (w->text_input) zwp_text_input_v3_destroy(c, w->text_input);
    if (w->touch) wl_touch_destroy(c, w->touch);
    if (w->cursor_surface) wl_surface_destroy(c, w->cursor_surface);
    for (u32 i = 1; i < EK_WL_PART_COUNT; i++) {
      if (w->part_sub[i]) wl_subsurface_destroy(c, w->part_sub[i]);
      if (w->part_surface[i]) wl_surface_destroy(c, w->part_surface[i]);
    }
    for (u32 i = 0; i < EK_WL_FRAME_BUFFERS; i++) {
      if (!w->frame_buffers[i].buffer) continue;
      munmap(w->frame_buffers[i].pixels, w->frame_buffers[i].size);
      wl_buffer_destroy(c, w->frame_buffers[i].buffer);
    }
    if (w->cursor_theme) w->wl_cursor_theme_destroy(w->cursor_theme);
    if (w->locked) zwp_locked_pointer_v1_destroy(c, w->locked);
    if (w->relative_pointer) zwp_relative_pointer_v1_destroy(c, w->relative_pointer);
    if (w->cursor_shape) wp_cursor_shape_device_v1_destroy(c, w->cursor_shape);
    if (w->pointer) wl_pointer_destroy(c, w->pointer);
    if (w->keyboard) wl_keyboard_destroy(c, w->keyboard);
    if (w->frame) w->libdecor_frame_unref(w->frame);
    if (w->decoration) zxdg_toplevel_decoration_v1_destroy(c, w->decoration);
    if (w->toplevel) xdg_toplevel_destroy(c, w->toplevel);
    if (w->xdg_surface) xdg_surface_destroy(c, w->xdg_surface);
    if (w->viewport) wp_viewport_destroy(c, w->viewport);
    if (w->fractional) wp_fractional_scale_v1_destroy(c, w->fractional);
    if (w->surface) wl_surface_destroy(c, w->surface);
    if (w->decor) w->libdecor_unref(w->decor);
    for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
      if (w->outputs[i].xdg) zxdg_output_v1_destroy(c, w->outputs[i].xdg);
      if (w->outputs[i].output) wl_output_destroy(c, w->outputs[i].output);
    }
    if (w->xdg_output_manager) zxdg_output_manager_v1_destroy(c, w->xdg_output_manager);
    if (w->seat) wl_seat_destroy(c, w->seat);
    if (w->constraints) zwp_pointer_constraints_v1_destroy(c, w->constraints);
    if (w->icon_manager) xdg_toplevel_icon_manager_v1_destroy(c, w->icon_manager);
    if (w->text_input_manager) zwp_text_input_manager_v3_destroy(c, w->text_input_manager);
    if (w->data_manager) wl_data_device_manager_destroy(c, w->data_manager);
    if (w->shm) wl_shm_destroy(c, w->shm);
    if (w->subcompositor) wl_subcompositor_destroy(c, w->subcompositor);
    if (w->relative_manager) zwp_relative_pointer_manager_v1_destroy(c, w->relative_manager);
    if (w->cursor_shape_manager) wp_cursor_shape_manager_v1_destroy(c, w->cursor_shape_manager);
    if (w->viewporter) wp_viewporter_destroy(c, w->viewporter);
    if (w->fractional_manager) wp_fractional_scale_manager_v1_destroy(c, w->fractional_manager);
    if (w->decoration_manager) zxdg_decoration_manager_v1_destroy(c, w->decoration_manager);
    if (w->wm_base) xdg_wm_base_destroy(c, w->wm_base);
    if (w->compositor) wl_compositor_destroy(c, w->compositor);
    if (w->registry) wl_registry_destroy(c, w->registry);
    w->wl_display_flush(w->display);
    w->wl_display_disconnect(w->display);
  }
  if (w->compose) w->xkb_compose_state_unref(w->compose);
  if (w->compose_table) w->xkb_compose_table_unref(w->compose_table);
  if (w->xkb_state) w->xkb_state_unref(w->xkb_state);
  if (w->keymap) w->xkb_keymap_unref(w->keymap);
  if (w->xkb) w->xkb_context_unref(w->xkb);
  if (w->lib_decor) ek_platform_library_close(w->lib_decor);
  if (w->lib_cursor) ek_platform_library_close(w->lib_cursor);
  if (w->lib_xkb) ek_platform_library_close(w->lib_xkb);
  if (w->lib) ek_platform_library_close(w->lib);
  p->wayland = NULL;
}

static ek_native_window_t ek_wl_native_window(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  return (ek_native_window_t){ .kind = EK_NATIVE_WINDOW_WAYLAND, .wayland = { .display = w->display, .surface = w->surface } };
}

static const c8 *ek_wl_describe(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  switch (w->decor_kind) {
    case EK_WL_DECOR_COMPOSITOR: return w->viewport && w->fractional ? "native; title bar by the compositor; fractional scaling"
                                                                     : "native; title bar by the compositor";
    case EK_WL_DECOR_LIBDECOR:   return w->viewport && w->fractional ? "native; title bar by libdecor; fractional scaling"
                                                                     : "native; title bar by libdecor";
    case EK_WL_DECOR_OWN:        return w->viewport && w->fractional ? "native; title bar by ek; fractional scaling"
                                                                     : "native; title bar by ek";
    case EK_WL_DECOR_NONE:       return w->viewport && w->fractional ? "native; no title bar; fractional scaling"
                                                                     : "native; no title bar";
  }
  return "native";
}

// ---------------------------------------------------------------------------
// Window requests

static void ek_wl_set_size(ek_platform_t *p, u32 width, u32 height) {
  ek_wayland_t *w = ek_wl(p);
  f32 scale = p->window.scale;
  u32 lw = EK_CLAMP(ek_wl_logical(width, scale), 1u, EK_WL_MAX_SIDE);
  u32 lh = EK_CLAMP(ek_wl_logical(height, scale), 1u, EK_WL_MAX_SIDE);
  if (!w->resizable) {
    w->fixed_width = lw;
    w->fixed_height = lh;
    ek_wl_apply_limits(w);
  }
  if (p->window.maximized || p->window.fullscreen) return; // the compositor's size stands
  // Wayland clients pick their own size outside of configures: it takes effect with the next frame.
  w->logical_width = w->resizable ? ek_wl_limit(lw, w->min_width, w->max_width) : lw;
  w->logical_height = w->resizable ? ek_wl_limit(lh, w->min_height, w->max_height) : lh;
  if (w->frame) {
    struct libdecor_state *s = w->libdecor_state_new((int)w->logical_width, (int)w->logical_height);
    w->libdecor_frame_commit(w->frame, s, NULL);
    w->libdecor_state_free(s);
  }
  ek_wl_update_size(p, w);
}

static void ek_wl_set_size_limits(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height) {
  ek_wayland_t *w = ek_wl(p);
  f32 scale = p->window.scale;
  w->min_width = EK_MIN(ek_wl_logical(min_width, scale), EK_WL_MAX_SIDE);
  w->min_height = EK_MIN(ek_wl_logical(min_height, scale), EK_WL_MAX_SIDE);
  w->max_width = EK_MIN(ek_wl_logical(max_width, scale), EK_WL_MAX_SIDE);
  w->max_height = EK_MIN(ek_wl_logical(max_height, scale), EK_WL_MAX_SIDE);
  if (!w->resizable) {
    EK_LOG(EK_LOG_DEBUG, "wayland", "size limits only apply to resizable windows");
    return;
  }
  ek_wl_apply_limits(w);
  if (p->window.fullscreen || p->window.maximized) return;
  u32 lw = ek_wl_limit(w->logical_width, w->min_width, w->max_width);
  u32 lh = ek_wl_limit(w->logical_height, w->min_height, w->max_height);
  if (lw != w->logical_width || lh != w->logical_height) {
    ek_wl_set_size(p, ek_wl_pixels(lw, scale), ek_wl_pixels(lh, scale));
  }
}

static void ek_wl_set_mode(ek_platform_t *p, ek_window_mode_t mode) {
  ek_wayland_t *w = ek_wl(p);
  bool full = mode == EK_WINDOW_FULLSCREEN;
  if (w->frame) {
    if (full) w->libdecor_frame_set_fullscreen(w->frame, NULL);
    else w->libdecor_frame_unset_fullscreen(w->frame);
  } else if (w->toplevel) {
    if (full) xdg_toplevel_set_fullscreen(&w->c, w->toplevel, NULL);
    else xdg_toplevel_unset_fullscreen(&w->c, w->toplevel);
  }
}

static void ek_wl_maximize(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (w->frame) w->libdecor_frame_set_maximized(w->frame);
  else if (w->toplevel) xdg_toplevel_set_maximized(&w->c, w->toplevel);
}

static void ek_wl_minimize(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (w->frame) w->libdecor_frame_set_minimized(w->frame);
  else if (w->toplevel) xdg_toplevel_set_minimized(&w->c, w->toplevel);
}

// Wayland has no request to bring a minimized window back: only the user (or the taskbar) can.
static void ek_wl_restore(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (!p->window.maximized) return;
  if (w->frame) w->libdecor_frame_unset_maximized(w->frame);
  else if (w->toplevel) xdg_toplevel_unset_maximized(&w->c, w->toplevel);
}

static void ek_wl_set_cursor(ek_platform_t *p, ek_cursor_t cursor) {
  ek_wayland_t *w = ek_wl(p);
  if (cursor == w->cursor) return;
  w->cursor = cursor;
  ek_wl_apply_cursor(p, w);
}

static void ek_wl_show_cursor(ek_platform_t *p, bool visible) {
  ek_wayland_t *w = ek_wl(p);
  w->cursor_hidden = !visible;
  ek_wl_apply_cursor(p, w);
}

static void ek_wl_set_relative_mouse(ek_platform_t *p, bool relative) {
  ek_wayland_t *w = ek_wl(p);
  if (relative == w->relative) return;
  w->relative = relative;
  if (relative && (!w->relative_manager || !w->constraints)) {
    EK_LOG(EK_LOG_WARN, "wayland", "relative mouse: the compositor lacks relative-pointer or pointer-constraints");
  }
  ek_wl_update_relative(p, w);
}

static void ek_wl_clipboard_own(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (!w->data_device) {
    EK_LOG(EK_LOG_WARN, "wayland", "the compositor has no clipboard (wl_data_device_manager): the text stays ours");
    return;
  }
  if (w->source) wl_data_source_destroy(&w->c, w->source);
  w->source = wl_data_device_manager_create_data_source(&w->c, w->data_manager);
  wl_data_source_add_listener(&w->c, w->source, &ek_wl_source_listener, p);
  wl_data_source_offer(&w->c, w->source, "text/plain;charset=utf-8");
  wl_data_source_offer(&w->c, w->source, "text/plain");
  wl_data_source_offer(&w->c, w->source, "UTF8_STRING"); // what X11 programs ask for through XWayland
  wl_data_source_offer(&w->c, w->source, "TEXT");
  wl_data_source_offer(&w->c, w->source, "STRING");
  // Compositors take the clipboard only from the focused window, at a recent input event's serial.
  wl_data_device_set_selection(&w->c, w->data_device, w->source, w->input_serial);
  w->wl_display_flush(w->display);
}

static sp_str_t ek_wl_clipboard_get(ek_platform_t *p, ek_arena_t *arena) {
  ek_wayland_t *w = ek_wl(p);
  if (w->source || !w->selection) { // ours (or nobody's: then what we last had, if anything)
    c8 *copy = ek_arena_push(arena, p->clipboard_text.len, 1);
    if (p->clipboard_text.len) EK_MEM_COPY(copy, p->clipboard_text.data, p->clipboard_text.len);
    return (sp_str_t){ .data = copy, .len = p->clipboard_text.len };
  }
  u32 types = ek_wl_offer_types(w, w->selection);
  const c8 *mime = types & EK_WL_OFFER_UTF8 ? "text/plain;charset=utf-8"
                 : types & EK_WL_OFFER_X11_UTF8 ? "UTF8_STRING"
                 : types & EK_WL_OFFER_TEXT ? "text/plain" : NULL;
  if (!mime) return (sp_str_t){0}; // not text
  return ek_wl_receive(w, w->selection, mime, arena);
}

static bool ek_wl_position(ek_platform_t *p, s32 *x, s32 *y) {
  (void)p;
  *x = *y = 0;
  return false; // Wayland never tells a client where its window is
}

static void ek_wl_set_position(ek_platform_t *p, s32 x, s32 y) {
  (void)p, (void)x, (void)y;
}

// xdg-toplevel-icon-v1: a square buffer (the image centred on it), premultiplied. Compositors without it (most, in
// 2026) show the icon of the desktop file named like the app id.
static void ek_wl_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height) {
  ek_wayland_t *w = ek_wl(p);
  struct xdg_toplevel *toplevel = ek_wl_toplevel(w);
  if (!w->icon_manager || !toplevel) {
    EK_LOG(EK_LOG_DEBUG, "wayland", "the compositor has no window icons (xdg-toplevel-icon-v1)");
    return;
  }
  if (!rgba) {
    xdg_toplevel_icon_manager_v1_set_icon(&w->c, w->icon_manager, toplevel, NULL);
    return;
  }
  u32 side = EK_MAX(width, height);
  u32 *pixels = NULL;
  u64 size = 0;
  struct wl_buffer *buffer = ek_wl_shm_buffer(w, side, side, &pixels, &size);
  if (!buffer) return;
  EK_MEM_ZERO(pixels, size);
  u32 ox = (side - width) / 2, oy = (side - height) / 2;
  for (u32 y = 0; y < height; y++) {
    for (u32 x = 0; x < width; x++) {
      const u8 *px = rgba + ((u64)y * width + x) * 4u;
      u32 a = px[3];
      u32 r = (px[0] * a + 127u) / 255u, g = (px[1] * a + 127u) / 255u, b = (px[2] * a + 127u) / 255u;
      pixels[(u64)(y + oy) * side + x + ox] = a << 24 | r << 16 | g << 8 | b;
    }
  }
  munmap(pixels, size);
  struct xdg_toplevel_icon_v1 *icon = xdg_toplevel_icon_manager_v1_create_icon(&w->c, w->icon_manager);
  xdg_toplevel_icon_v1_add_buffer(&w->c, icon, buffer, 1);
  xdg_toplevel_icon_manager_v1_set_icon(&w->c, w->icon_manager, toplevel, icon);
  xdg_toplevel_icon_v1_destroy(&w->c, icon);
  wl_buffer_destroy(&w->c, buffer); // the compositor keeps its copy of the icon
  w->wl_display_flush(w->display);
}

static void ek_wl_set_opacity(ek_platform_t *p, f32 opacity) {
  (void)p, (void)opacity;
}

static void ek_wl_focus(ek_platform_t *p) {
  (void)p;
}

// The compositor moves the window from the press that is still held; it takes the pointer, release included.
static bool ek_wl_drag(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  struct xdg_toplevel *toplevel = ek_wl_toplevel(w);
  if (!toplevel || !w->seat || !w->press_serial) return false;
  xdg_toplevel_move(&w->c, toplevel, w->seat, w->press_serial);
  w->press_serial = 0;
  w->drag_release = true;
  w->wl_display_flush(w->display);
  return true;
}

// Surface coordinates are logical: pixels over the scale, rounded outwards. It applies with the next frame's commit.
static void ek_wl_set_input_region(ek_platform_t *p, const ek_window_rect_t *rects, u32 count) {
  ek_wayland_t *w = ek_wl(p);
  if (!w->surface) return;
  if (!count) {
    wl_surface_set_input_region(&w->c, w->surface, NULL);
    return;
  }
  struct wl_region *region = wl_compositor_create_region(&w->c, w->compositor);
  if (!region) return;
  f32 scale = ek_wl_scale(w);
  for (u32 i = 0; i < count; i++) {
    if (!rects[i].width || !rects[i].height) continue;
    s32 x0 = (s32)ek_floorf((f32)rects[i].x / scale), y0 = (s32)ek_floorf((f32)rects[i].y / scale);
    s32 x1 = (s32)ek_ceilf((f32)(rects[i].x + (s32)rects[i].width) / scale);
    s32 y1 = (s32)ek_ceilf((f32)(rects[i].y + (s32)rects[i].height) / scale);
    wl_region_add(&w->c, region, x0, y0, x1 - x0, y1 - y0);
  }
  wl_surface_set_input_region(&w->c, w->surface, region);
  wl_region_destroy(&w->c, region);
}

static u32 ek_wl_monitors(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]) {
  ek_wayland_t *w = ek_wl(p);
  u32 n = 0;
  for (u32 i = 0; i < EK_WL_OUTPUTS && n < EK_MONITOR_MAX; i++) {
    const ek_wl_output_t *o = &w->outputs[i];
    if (!o->output) continue;
    ek_monitor_t *m = &out[n++];
    *m = (ek_monitor_t){ .x = o->x, .y = o->y, .width = o->width, .height = o->height, .work_x = o->x, .work_y = o->y,
                         .work_width = o->width, .work_height = o->height, .scale = (f32)EK_MAX(o->scale, 1),
                         .refresh = o->refresh, .primary = n == 1 };
    EK_MEM_COPY(m->name, o->label, sizeof(m->name));
  }
  return n;
}

static u32 ek_wl_window_monitor(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  u32 n = 0;
  for (u32 i = 0; i < EK_WL_OUTPUTS; i++) {
    if (!w->outputs[i].output) continue;
    if (w->outputs[i].entered) return n;
    n++;
  }
  return 0;
}

// dead_grave (0xFE50) to dead_cedilla: the accent each puts on the next letter (keysyms are X11's).
static const u16 ek_wl_dead_keys[] = { '`', 0xB4, '^', '~', 0xAF, 0x2D8, 0x2D9, 0xA8, 0x2DA, 0x2DD, 0x2C7, 0xB8 };

static u32 ek_wl_key_codepoint(ek_platform_t *p, ek_key_t key) {
  ek_wayland_t *w = ek_wl(p);
  if (!w->keymap || !w->xkb_state) return 0;
  u32 code = 0;
  while (code < 256u && ek_linux_key_from_evdev(code) != key) code++;
  if (code >= 256u) return 0;
  const u32 *syms = NULL;
  u32 layout = w->xkb_state_key_get_layout(w->xkb_state, code + 8u);
  if (layout == EK_XKB_MOD_INVALID) layout = 0;
  if (w->xkb_keymap_key_get_syms_by_level(w->keymap, code + 8u, layout, 0, &syms) < 1 || !syms) return 0;
  u32 sym = syms[0];
  if (sym >= 0xFE50 && sym < 0xFE50 + EK_ARRAY_COUNT(ek_wl_dead_keys)) return ek_wl_dead_keys[sym - 0xFE50];
  return w->xkb_keysym_to_utf32(sym);
}

static void ek_wl_text_input(ek_platform_t *p, bool on, s32 x, s32 y, u32 width, u32 height) {
  ek_wayland_t *w = ek_wl(p);
  w->text_off = !on;
  if (!on && w->compose) w->xkb_compose_state_reset(w->compose);
  f32 scale = p->window.scale > 0.0f ? p->window.scale : 1.0f; // the rect is window pixels; text-input's is logical
  w->ime_x = (s32)((f32)x / scale);
  w->ime_y = (s32)((f32)y / scale);
  w->ime_w = (s32)((f32)width / scale + 0.5f);
  w->ime_h = (s32)((f32)height / scale + 0.5f);
  ek_wl_text_input_update(p, w);
}

// ---------------------------------------------------------------------------
// Events

// Reads what the compositor sent, waiting up to timeout_ms (0: what is there now), and runs the listeners.
static void ek_wl_dispatch(ek_platform_t *p, ek_wayland_t *w, int timeout_ms) {
  if (w->decor) w->libdecor_dispatch(w->decor, 0); // its plugin may have its own events
  while (w->wl_display_prepare_read(w->display) != 0) w->wl_display_dispatch_pending(w->display);
  w->wl_display_flush(w->display);
  struct pollfd fd = { .fd = w->wl_display_get_fd(w->display), .events = POLLIN };
  if (poll(&fd, 1, timeout_ms) > 0 && (fd.revents & POLLIN)) {
    w->wl_display_read_events(w->display);
  } else {
    w->wl_display_cancel_read(w->display);
  }
  w->wl_display_dispatch_pending(w->display);
  if (!w->lost && w->wl_display_get_error(w->display)) {
    w->lost = true;
    EK_LOG(EK_LOG_ERROR, "wayland", "the connection to the compositor broke (error {}): closing",
           sp_fmt_int(w->wl_display_get_error(w->display)));
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
  }
}

static void ek_wl_poll(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (w->lost) return;
  if (w->drag_release) {
    w->drag_release = false;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_UP,
                                            .mouse = { .x = w->mouse_x, .y = w->mouse_y, .button = EK_MOUSE_LEFT } });
  }
  ek_wl_dispatch(p, w, 0);
  ek_wl_key_repeat(p, w);
  if (w->frame_dirty && w->decor_kind == EK_WL_DECOR_OWN) ek_wl_frame_draw(p, w);
  w->wl_display_flush(w->display);
}

static bool ek_wl_wait(ek_platform_t *p, u64 timeout_ns) {
  ek_wayland_t *w = ek_wl(p);
  if (w->lost) return true;
  if (w->repeat_key && w->repeat_rate > 0 && p->window.focused) { // a held key repeats on time
    u64 now = ek_platform_time_ns();
    timeout_ns = w->repeat_next_ns > now ? EK_MIN(timeout_ns, w->repeat_next_ns - now) : 0;
  }
  // Reads what arrives without dispatching it: the listeners push events, and ek_platform_poll_events clears the
  // queue before it polls, so events pushed here were lost (every click that woke an idle app).
  if (w->wl_display_prepare_read(w->display) != 0) return true; // already queued: the poll dispatches them
  w->wl_display_flush(w->display);
  struct pollfd fd = { .fd = w->wl_display_get_fd(w->display), .events = POLLIN };
  bool woke = poll(&fd, 1, (int)EK_MIN((timeout_ns + 999999u) / 1000000u, (u64)INT_MAX)) > 0 && fd.revents;
  if (woke) {
    w->wl_display_read_events(w->display);
  } else {
    w->wl_display_cancel_read(w->display);
  }
  return woke || timeout_ns == 0;
}

const ek_linux_wsi_t ek_linux_wayland = {
  .name = "wayland",
  .kind = EK_NATIVE_WINDOW_WAYLAND,
  .caps = EK_WINDOW_CAP_UNDECORATED | EK_WINDOW_CAP_TRANSPARENT | EK_WINDOW_CAP_HIDDEN | EK_WINDOW_CAP_ICON |
          EK_WINDOW_CAP_DRAG | EK_WINDOW_CAP_INPUT_REGION,
  .open = ek_wl_open,
  .close = ek_wl_close,
  .poll = ek_wl_poll,
  .native_window = ek_wl_native_window,
  .describe = ek_wl_describe,
  .set_title = ek_wl_set_title,
  .set_size = ek_wl_set_size,
  .set_size_limits = ek_wl_set_size_limits,
  .set_mode = ek_wl_set_mode,
  .maximize = ek_wl_maximize,
  .minimize = ek_wl_minimize,
  .restore = ek_wl_restore,
  .set_cursor = ek_wl_set_cursor,
  .show_cursor = ek_wl_show_cursor,
  .set_relative_mouse = ek_wl_set_relative_mouse,
  .clipboard_own = ek_wl_clipboard_own,
  .clipboard_get = ek_wl_clipboard_get,
  .position = ek_wl_position,
  .set_position = ek_wl_set_position,
  .set_icon = ek_wl_set_icon,
  .set_opacity = ek_wl_set_opacity,
  .focus = ek_wl_focus,
  .drag = ek_wl_drag,
  .set_input_region = ek_wl_set_input_region,
  .monitors = ek_wl_monitors,
  .window_monitor = ek_wl_window_monitor,
  .wait = ek_wl_wait,
  .key_codepoint = ek_wl_key_codepoint,
  .text_input = ek_wl_text_input,
};
