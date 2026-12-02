// Wayland window system. libwayland-client and libxkbcommon load at runtime, libdecor too when it is there; no
// header of theirs is needed to build: the protocols are ours (ek_wayland_protocols.h, made by
// tools/wayland/protocols.py from the XML in ek/vendors/wayland/), and the few library calls are declared below.
// Their binary interfaces have only grown since 2012 (libwayland), 2014 (xkbcommon) and 2021 (libdecor 0.1).
//
// Decorations: the compositor's (xdg-decoration: KDE, Hyprland, Sway, ...) when it offers them, else libdecor
// (GNOME, Weston), else none. Scale: fractional-scale-v1 through a viewport, else the compositor's integer scale.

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
  X(bool, libdecor_configuration_get_window_state, (struct libdecor_configuration *configuration, int *state))

#define EK_WL_MAX_SIDE 32767u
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
} ek_wl_decor_t;

typedef struct {
  struct wl_output *output;
  u32 name; // the registry's
  s32 x, y;
  u32 width, height; // the current mode, pixels
  f32 refresh;
  s32 scale;
  c8 label[64];
  bool entered; // the window is on it
} ek_wl_output_t;

typedef struct ek_wayland ek_wayland_t;
struct ek_wayland {
  void *lib;
  void *lib_xkb;
  void *lib_decor; // optional
  ek_wl_calls_t c;
#define EK_WL_MEMBER(ret, name, params) ret (*name) params;
  EK_WL_FUNCTIONS(EK_WL_MEMBER)
  EK_XKB_FUNCTIONS(EK_WL_MEMBER)
  EK_XKB_COMPOSE_FUNCTIONS(EK_WL_MEMBER)
  EK_LIBDECOR_FUNCTIONS(EK_WL_MEMBER)
#undef EK_WL_MEMBER
  bool have_compose;

  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  u32 compositor_version;
  struct xdg_wm_base *wm_base;
  struct zxdg_decoration_manager_v1 *decoration_manager;
  struct wp_fractional_scale_manager_v1 *fractional_manager;
  struct wp_viewporter *viewporter;
  struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
  struct zwp_relative_pointer_manager_v1 *relative_manager;
  struct zwp_pointer_constraints_v1 *constraints;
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
  bool pointer_inside;
  f32 mouse_x, mouse_y; // pixels
  ek_cursor_t cursor;
  bool cursor_hidden;
  bool relative;
  f32 wheel_x, wheel_y;     // this pointer frame's, in notches
  bool wheel_120_x, wheel_120_y; // high-resolution wheel steps came this frame: the plain values repeat them
  bool lost; // the connection broke: reported once
};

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
    xdg_toplevel_set_min_size(&w->c, w->toplevel, min_w, min_h);
    xdg_toplevel_set_max_size(&w->c, w->toplevel, max_w, max_h);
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
  (void)keyboard, (void)serial, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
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

// The cursor shows only while the pointer is over the window, and is set again at every enter.
static void ek_wl_apply_cursor(ek_wayland_t *w) {
  if (!w->pointer || !w->pointer_inside) return;
  if (w->cursor_hidden || w->relative) {
    wl_pointer_set_cursor(&w->c, w->pointer, w->pointer_serial, NULL, 0, 0);
  } else if (w->cursor_shape) {
    wp_cursor_shape_device_v1_set_shape(&w->c, w->cursor_shape, w->pointer_serial, ek_wl_cursor_shapes[w->cursor]);
  }
}

static void ek_wl_pointer_enter(void *data, struct wl_pointer *pointer, u32 serial, struct wl_surface *surface,
                                wl_fixed_t sx, wl_fixed_t sy) {
  (void)pointer;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (surface != w->surface) return; // libdecor's frame
  w->pointer_serial = serial;
  w->pointer_inside = true;
  w->mouse_x = (f32)wl_fixed_to_double(sx) * p->window.scale;
  w->mouse_y = (f32)wl_fixed_to_double(sy) * p->window.scale;
  ek_wl_apply_cursor(w);
  p->window.mouse_inside = true;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_ENTERED, .mouse = { .x = w->mouse_x, .y = w->mouse_y } });
}

static void ek_wl_pointer_leave(void *data, struct wl_pointer *pointer, u32 serial, struct wl_surface *surface) {
  (void)pointer, (void)serial;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (surface != w->surface || !w->pointer_inside) return;
  w->pointer_inside = false;
  p->window.mouse_inside = false;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_LEFT, .mouse = { .x = w->mouse_x, .y = w->mouse_y } });
}

static void ek_wl_pointer_motion(void *data, struct wl_pointer *pointer, u32 time, wl_fixed_t sx, wl_fixed_t sy) {
  (void)pointer, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->pointer_inside) return;
  f32 mx = (f32)wl_fixed_to_double(sx) * p->window.scale;
  f32 my = (f32)wl_fixed_to_double(sy) * p->window.scale;
  f32 dx = mx - w->mouse_x, dy = my - w->mouse_y;
  w->mouse_x = mx;
  w->mouse_y = my;
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = mx, .y = my, .dx = dx, .dy = dy } });
}

static void ek_wl_pointer_button(void *data, struct wl_pointer *pointer, u32 serial, u32 time, u32 button, u32 state) {
  (void)pointer, (void)serial, (void)time;
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  if (!w->pointer_inside) return;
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
  ek_wl_apply_cursor(w);
}

// ---------------------------------------------------------------------------
// Seat and registry

static void ek_wl_seat_capabilities(void *data, struct wl_seat *seat, u32 caps) {
  ek_platform_t *p = data;
  ek_wayland_t *w = ek_wl(p);
  bool keyboard = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
  bool pointer = (caps & WL_SEAT_CAPABILITY_POINTER) != 0;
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
  } else if (sp_cstr_equal(interface, "wp_viewporter")) {
    w->viewporter = ek_wl_bind(w, name, &wp_viewporter_interface, version, 1);
  } else if (sp_cstr_equal(interface, "wp_cursor_shape_manager_v1")) {
    w->cursor_shape_manager = ek_wl_bind(w, name, &wp_cursor_shape_manager_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "zwp_relative_pointer_manager_v1")) {
    w->relative_manager = ek_wl_bind(w, name, &zwp_relative_pointer_manager_v1_interface, version, 1);
  } else if (sp_cstr_equal(interface, "zwp_pointer_constraints_v1")) {
    w->constraints = ek_wl_bind(w, name, &zwp_pointer_constraints_v1_interface, version, 1);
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
         "relative pointer {}, pointer constraints {}", sp_fmt_cstr(w->decoration_manager ? "yes" : "no"),
         sp_fmt_cstr(w->fractional_manager ? "yes" : "no"), sp_fmt_cstr(w->viewporter ? "yes" : "no"),
         sp_fmt_cstr(w->cursor_shape_manager ? "yes" : "no"), sp_fmt_cstr(w->relative_manager ? "yes" : "no"),
         sp_fmt_cstr(w->constraints ? "yes" : "no"));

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

  // Decorations: the compositor's, else libdecor's, else none.
  bool decorated = !desc->undecorated;
  if (decorated && !w->decoration_manager) {
    w->lib_decor = ek_platform_library_open("libdecor-0.so.0");
    if (w->lib_decor) {
      bool decor_ok = true;
#define EK_WL_LOAD(ret, name, params) decor_ok = ek_wl_load(w->lib_decor, #name, (void **)&w->name) && decor_ok;
      EK_LIBDECOR_FUNCTIONS(EK_WL_LOAD)
#undef EK_WL_LOAD
      if (decor_ok) w->decor = w->libdecor_new(w->display, &ek_wl_decor_interface);
      if (!w->decor) EK_LOG(EK_LOG_WARN, "wayland", "libdecor did not start: the window has no title bar");
    } else {
      EK_LOG(EK_LOG_WARN, "wayland", "the compositor draws no title bars and libdecor is not installed: the window has none");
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
  w->wl_display_flush(w->display);
  return true;
}

static void ek_wl_close(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (!w) return;
  if (w->display) {
    const ek_wl_calls_t *c = &w->c;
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
      if (w->outputs[i].output) wl_output_destroy(c, w->outputs[i].output);
    }
    if (w->seat) wl_seat_destroy(c, w->seat);
    if (w->constraints) zwp_pointer_constraints_v1_destroy(c, w->constraints);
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
  } else if (full) {
    xdg_toplevel_set_fullscreen(&w->c, w->toplevel, NULL);
  } else {
    xdg_toplevel_unset_fullscreen(&w->c, w->toplevel);
  }
}

static void ek_wl_maximize(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (w->frame) w->libdecor_frame_set_maximized(w->frame);
  else xdg_toplevel_set_maximized(&w->c, w->toplevel);
}

static void ek_wl_minimize(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (w->frame) w->libdecor_frame_set_minimized(w->frame);
  else xdg_toplevel_set_minimized(&w->c, w->toplevel);
}

// Wayland has no request to bring a minimized window back: only the user (or the taskbar) can.
static void ek_wl_restore(ek_platform_t *p) {
  ek_wayland_t *w = ek_wl(p);
  if (!p->window.maximized) return;
  if (w->frame) w->libdecor_frame_unset_maximized(w->frame);
  else xdg_toplevel_unset_maximized(&w->c, w->toplevel);
}

static void ek_wl_set_cursor(ek_platform_t *p, ek_cursor_t cursor) {
  ek_wayland_t *w = ek_wl(p);
  if (cursor == w->cursor) return;
  w->cursor = cursor;
  ek_wl_apply_cursor(w);
}

static void ek_wl_show_cursor(ek_platform_t *p, bool visible) {
  ek_wayland_t *w = ek_wl(p);
  w->cursor_hidden = !visible;
  ek_wl_apply_cursor(w);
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

// Not done yet on Wayland: the clipboard between programs, drops, icons, opacity, focus requests, input methods
// (text-input-v3; keys still type through xkbcommon and its compose tables).
static void ek_wl_clipboard_own(ek_platform_t *p) {
  (void)p;
}

static sp_str_t ek_wl_clipboard_get(ek_platform_t *p, ek_arena_t *arena) {
  (void)arena;
  return p->clipboard_text; // our own copy; other programs' text needs wl_data_device
}

static bool ek_wl_position(ek_platform_t *p, s32 *x, s32 *y) {
  (void)p;
  *x = *y = 0;
  return false; // Wayland never tells a client where its window is
}

static void ek_wl_set_position(ek_platform_t *p, s32 x, s32 y) {
  (void)p, (void)x, (void)y;
}

static void ek_wl_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height) {
  (void)p, (void)rgba, (void)width, (void)height;
}

static void ek_wl_set_opacity(ek_platform_t *p, f32 opacity) {
  (void)p, (void)opacity;
}

static void ek_wl_focus(ek_platform_t *p) {
  (void)p;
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
  (void)x, (void)y, (void)width, (void)height;
  ek_wayland_t *w = ek_wl(p);
  w->text_off = !on;
  if (!on && w->compose) w->xkb_compose_state_reset(w->compose);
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
  ek_wl_dispatch(p, w, 0);
  ek_wl_key_repeat(p, w);
  w->wl_display_flush(w->display);
}

static bool ek_wl_wait(ek_platform_t *p, u64 timeout_ns) {
  ek_wayland_t *w = ek_wl(p);
  if (w->lost) return true;
  if (w->repeat_key && w->repeat_rate > 0 && p->window.focused) { // a held key repeats on time
    u64 now = ek_platform_time_ns();
    timeout_ns = w->repeat_next_ns > now ? EK_MIN(timeout_ns, w->repeat_next_ns - now) : 0;
  }
  u32 before = p->events.count;
  ek_wl_dispatch(p, w, (int)EK_MIN((timeout_ns + 999999u) / 1000000u, (u64)INT_MAX));
  return p->events.count != before || timeout_ns == 0;
}

const ek_linux_wsi_t ek_linux_wayland = {
  .name = "wayland",
  .caps = EK_WINDOW_CAP_UNDECORATED | EK_WINDOW_CAP_TRANSPARENT | EK_WINDOW_CAP_HIDDEN,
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
  .monitors = ek_wl_monitors,
  .window_monitor = ek_wl_window_monitor,
  .wait = ek_wl_wait,
  .key_codepoint = ek_wl_key_codepoint,
  .text_input = ek_wl_text_input,
};
