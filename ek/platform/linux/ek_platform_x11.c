// X11 window system. libX11 is loaded at runtime, with libXcursor (themed
// cursors), libXi (raw mouse motion), libXrandr (monitors) and libXfixes
// (input regions) as optional extras. Their headers are
// only used for types; every call goes through the function tables below.

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/Xfixes.h>
#include <limits.h>
#include <locale.h>
#include <poll.h>

// Every function we call. Each table entry takes the real function's type, so
// no signature is copied by hand.
#define EK_X11_FUNCTIONS(X)                                                                         \
  X(XInitThreads) X(XSetErrorHandler) X(XOpenDisplay) X(XCloseDisplay) X(XFlush) X(XFree)           \
  X(XCreateWindow) X(XDestroyWindow) X(XMapWindow) X(XSelectInput) X(XGetWindowAttributes)          \
  X(XResizeWindow) X(XIconifyWindow) X(XSendEvent) X(XQueryExtension)                               \
  X(XStoreName) X(XChangeProperty) X(XGetWindowProperty) X(XSetClassHint) X(XInternAtoms)           \
  X(XSetWMProtocols) X(XSetWMNormalHints) X(XVisualIDFromVisual) X(XkbSetDetectableAutoRepeat)      \
  X(XMaxRequestSize) X(XExtendedMaxRequestSize)                                                     \
  X(XPending) X(XNextEvent) X(XFilterEvent) X(XCheckTypedWindowEvent) X(XGetEventData)              \
  X(XFreeEventData)                                                                                 \
  X(XSetLocaleModifiers) X(XOpenIM) X(XCloseIM) X(XCreateIC) X(XDestroyIC) X(XGetICValues)          \
  X(XSetICFocus) X(XUnsetICFocus) X(Xutf8LookupString)                                              \
  X(XrmInitialize) X(XrmGetStringDatabase) X(XrmGetResource) X(XrmDestroyDatabase)                  \
  X(XDefineCursor) X(XCreateFontCursor) X(XFreeCursor) X(XCreatePixmap) X(XCreatePixmapCursor)      \
  X(XFreePixmap) X(XGrabPointer) X(XUngrabPointer)                                                  \
  X(XSetSelectionOwner) X(XGetSelectionOwner) X(XConvertSelection)                                  \
  X(XInternAtom) X(XMatchVisualInfo) X(XCreateColormap) X(XFreeColormap) X(XQueryPointer)          \
  X(XMoveWindow) X(XTranslateCoordinates) X(XDeleteProperty) X(XGetAtomName) X(XkbKeycodeToKeysym)   \
  X(XkbGetState) X(XSetICValues) X(XVaCreateNestedList) X(XRaiseWindow)
#define EK_XCURSOR_FUNCTIONS(X) X(XcursorLibraryLoadCursor)
#define EK_XI_FUNCTIONS(X) X(XIQueryVersion) X(XISelectEvents)
#define EK_XRANDR_FUNCTIONS(X)                                                                      \
  X(XRRQueryExtension) X(XRRQueryVersion) X(XRRGetMonitors) X(XRRFreeMonitors) X(XRRSelectInput)     \
  X(XRRGetScreenResourcesCurrent) X(XRRFreeScreenResources) X(XRRGetOutputInfo) X(XRRFreeOutputInfo) \
  X(XRRGetCrtcInfo) X(XRRFreeCrtcInfo)
#define EK_XFIXES_FUNCTIONS(X)                                                                      \
  X(XFixesQueryExtension) X(XFixesQueryVersion) X(XFixesCreateRegion) X(XFixesDestroyRegion)        \
  X(XFixesSetWindowShapeRegion)
#define EK_X11_SHAPE_INPUT 2 // ShapeInput (X11/extensions/shape.h)

#define EK_X11_ATOMS(A)                                                                             \
  A(wm_delete_window, "WM_DELETE_WINDOW") A(wm_state, "WM_STATE")                                   \
  A(net_wm_state, "_NET_WM_STATE") A(net_wm_state_fullscreen, "_NET_WM_STATE_FULLSCREEN")           \
  A(net_wm_state_maximized_vert, "_NET_WM_STATE_MAXIMIZED_VERT")                                    \
  A(net_wm_state_maximized_horz, "_NET_WM_STATE_MAXIMIZED_HORZ")                                    \
  A(net_wm_state_hidden, "_NET_WM_STATE_HIDDEN") A(net_active_window, "_NET_ACTIVE_WINDOW")         \
  A(net_wm_state_above, "_NET_WM_STATE_ABOVE") A(motif_wm_hints, "_MOTIF_WM_HINTS")                 \
  A(net_wm_name, "_NET_WM_NAME") A(utf8_string, "UTF8_STRING") A(clipboard, "CLIPBOARD")            \
  A(targets, "TARGETS") A(incr, "INCR") A(ek_selection, "EK_SELECTION")                             \
  A(resource_manager, "RESOURCE_MANAGER") A(net_wm_icon, "_NET_WM_ICON")                             \
  A(net_wm_window_opacity, "_NET_WM_WINDOW_OPACITY") A(net_workarea, "_NET_WORKAREA")                \
  A(net_current_desktop, "_NET_CURRENT_DESKTOP") A(xdnd_aware, "XdndAware") A(xdnd_enter, "XdndEnter") \
  A(xdnd_position, "XdndPosition") A(xdnd_status, "XdndStatus") A(xdnd_leave, "XdndLeave")           \
  A(xdnd_drop, "XdndDrop") A(xdnd_finished, "XdndFinished") A(xdnd_selection, "XdndSelection")       \
  A(xdnd_type_list, "XdndTypeList") A(xdnd_action_copy, "XdndActionCopy") A(uri_list, "text/uri-list") \
  A(ek_drop, "EK_DROP") A(net_wm_moveresize, "_NET_WM_MOVERESIZE")

// The largest size X11 accepts for a window side.
#define EK_X11_MAX_SIDE 32767u
#define EK_X11_SELECTION_TIMEOUT_NS 1000000000ull

struct ek_x11 {
  void *lib;
  void *lib_xcursor; // optional
  void *lib_xi;      // optional
  void *lib_xrandr;  // optional
  void *lib_xfixes;  // optional
#define EK_X11_MEMBER(name) EK_TYPEOF(name) *name;
  EK_X11_FUNCTIONS(EK_X11_MEMBER)
  EK_XCURSOR_FUNCTIONS(EK_X11_MEMBER)
  EK_XI_FUNCTIONS(EK_X11_MEMBER)
  EK_XRANDR_FUNCTIONS(EK_X11_MEMBER)
  EK_XFIXES_FUNCTIONS(EK_X11_MEMBER)
#undef EK_X11_MEMBER
  bool xfixes;       // XFixes 2 on the server: input regions
  bool drag_release; // a move took the left button's release: the next poll makes one

  Display *display;
  int screen;
  Window root;
  Window window;
  VisualID visual_id;
  Colormap colormap; // only for a transparent window's 32-bit visual
  struct {
#define EK_X11_ATOM_MEMBER(member, name) Atom member;
    EK_X11_ATOMS(EK_X11_ATOM_MEMBER)
#undef EK_X11_ATOM_MEMBER
  } atom;
  XIM im;
  XIC ic;
  long event_mask;
  int xi_opcode;     // XInput2's extension opcode; 0 without XInput2
  Time time;         // server time of the latest input event, for selection requests
  u64 max_transfer;  // the largest clipboard text we can hand over in one go
  bool warned_transfer;

  u32 min_width, min_height, max_width, max_height; // pixels; 0: no limit
  bool resizable;
  u32 fixed_width, fixed_height; // a fixed-size window's size, pixels
  bool fullscreen_requested;
  bool placed; // asked for a position: keep it in the size hints
  s32 place_x, place_y;

  Cursor cursors[EK_CURSOR_COUNT]; // loaded on first use
  Cursor blank_cursor;
  ek_cursor_t cursor;
  bool cursor_hidden;
  bool relative; // requested
  bool grabbed;  // pointer grabbed for relative mode
  f32 mouse_x, mouse_y;
  bool mouse_known;

  bool key_held[256]; // by X keycode: a press while held is an auto-repeat
  // Keys the input method filtered, counted when we first saw them, whose copies it hands back later (by X keycode,
  // press and release): how many are on their way, and the newest one's time (a copy keeps its key's time, so a key
  // not newer than that, while copies are due, is one).
  u8 key_copies[256][2];
  Time key_copy_time[256][2];

  // Key labels and text input.
  void *lib_xkbcommon; // optional: keysyms to Unicode for key labels
  u32 (*xkb_keysym_to_utf32)(u32 keysym);
  bool text_off;       // ek_platform_text_input_stop: keys skip the input method, no TEXT events
  int rr_event_base;   // RandR's first event number; -1 without RandR 1.5
  // XDND (drag and drop, version 5): the drag in progress.
  Window drag_source;
  int drag_version;
  bool drag_accept;    // it offers text/uri-list
  f32 drag_x, drag_y;  // where it is, window pixels
  // A drop whose data the source refused: asked again on focus and every
  // EK_X11_DROP_RETRY_NS until EK_X11_DROP_GIVE_UP_NS (see ek_x11_xdnd_data).
  Time drop_time;
  u64 drop_started_ns, drop_retry_ns;
};

// Theme cursor names (CSS first, then the legacy X names themes still ship),
// then the core cursor font as the last resort.
typedef struct {
  const c8 *names[3];
  unsigned int font_shape;
} ek_x11_cursor_info_t;

static const ek_x11_cursor_info_t ek_x11_cursor_info[EK_CURSOR_COUNT] = {
  [EK_CURSOR_ARROW]       = { { "default", "left_ptr" }, XC_left_ptr },
  [EK_CURSOR_TEXT]        = { { "text", "xterm" }, XC_xterm },
  [EK_CURSOR_CROSSHAIR]   = { { "crosshair", "cross" }, XC_crosshair },
  [EK_CURSOR_HAND]        = { { "pointer", "hand2" }, XC_hand2 },
  [EK_CURSOR_RESIZE_EW]   = { { "ew-resize", "sb_h_double_arrow" }, XC_sb_h_double_arrow },
  [EK_CURSOR_RESIZE_NS]   = { { "ns-resize", "sb_v_double_arrow" }, XC_sb_v_double_arrow },
  [EK_CURSOR_RESIZE_NWSE] = { { "nwse-resize", "bd_double_arrow", "size_fdiag" }, XC_sizing },
  [EK_CURSOR_RESIZE_NESW] = { { "nesw-resize", "fd_double_arrow", "size_bdiag" }, XC_sizing },
  [EK_CURSOR_RESIZE_ALL]  = { { "all-scroll", "move", "fleur" }, XC_fleur },
  [EK_CURSOR_NOT_ALLOWED] = { { "not-allowed", "crossed_circle" }, XC_X_cursor },
  [EK_CURSOR_WAIT]        = { { "wait", "watch" }, XC_watch },
};

// Xlib's default handler exits the process on any protocol error.
static int ek_x11_on_error(Display *display, XErrorEvent *ev) {
  (void)display;
  EK_LOG(EK_LOG_ERROR, "x11", "X error {} on request {}.{} for resource {}",
         sp_fmt_uint(ev->error_code), sp_fmt_uint(ev->request_code),
         sp_fmt_uint(ev->minor_code), sp_fmt_uint(ev->resourceid));
  return 0;
}

static ek_key_t ek_x11_key(unsigned int keycode) {
  // X keycodes are evdev codes plus 8 (true for evdev/libinput servers and XWayland).
  return keycode >= 8 ? ek_linux_key_from_evdev(keycode - 8) : EK_KEY_UNKNOWN;
}

static u32 ek_x11_mods(unsigned int state) {
  u32 mods = 0;
  if (state & ShiftMask) mods |= EK_MOD_SHIFT;
  if (state & ControlMask) mods |= EK_MOD_CTRL;
  if (state & Mod1Mask) mods |= EK_MOD_ALT;
  if (state & Mod4Mask) mods |= EK_MOD_SUPER;
  if (state & LockMask) mods |= EK_MOD_CAPS_LOCK;
  if (state & Mod2Mask) mods |= EK_MOD_NUM_LOCK; // the usual Num Lock mapping
  return mods;
}

static u32 ek_x11_scaled(u32 logical, f32 scale) {
  return logical ? (u32)((f32)logical * scale + 0.5f) : 0;
}

// ---------------------------------------------------------------------------
// Content scale. X11 has one DPI for the whole screen: Xft.dpi in the
// resource database, which GTK and Qt read too. Desktops at 96 DPI often leave
// it out. We read the root window property ourselves, because
// XResourceManagerString keeps the copy from when the display opened and so
// never sees a change.
static f32 ek_x11_read_scale(ek_x11_t *x) {
  Atom type = None;
  int format = 0;
  unsigned long count = 0, after = 0;
  unsigned char *data = NULL;
  if (x->XGetWindowProperty(x->display, x->root, x->atom.resource_manager, 0, LONG_MAX, False, XA_STRING,
                            &type, &format, &count, &after, &data) != Success || !data) {
    return 1.0f;
  }

  f32 scale = 1.0f;
  XrmDatabase db = x->XrmGetStringDatabase((const char *)data); // Xlib null-terminates property data
  x->XFree(data);
  if (db) {
    char *res_type = NULL;
    XrmValue value = {0};
    if (x->XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &res_type, &value) && res_type &&
        sp_cstr_equal(res_type, "String") && value.addr) {
      f32 dpi = 0.0f;
      if (sp_parse_f32_ex(sp_str_trim(sp_cstr_as_str(value.addr)), &dpi) && dpi > 0.0f) scale = dpi / 96.0f;
    }
    x->XrmDestroyDatabase(db);
  }
  return scale;
}

// ---------------------------------------------------------------------------
// Window manager requests (EWMH)

static void ek_x11_send_wm_message(ek_x11_t *x, Atom type, long a, long b, long c) {
  XEvent ev = {0};
  ev.xclient.type = ClientMessage;
  ev.xclient.window = x->window;
  ev.xclient.message_type = type;
  ev.xclient.format = 32;
  ev.xclient.data.l[0] = a;
  ev.xclient.data.l[1] = b;
  ev.xclient.data.l[2] = c;
  ev.xclient.data.l[3] = 1; // the request comes from a normal application
  x->XSendEvent(x->display, x->root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
  x->XFlush(x->display);
}

enum { EK_NET_WM_STATE_REMOVE = 0, EK_NET_WM_STATE_ADD = 1 };

static void ek_x11_apply_size_hints(ek_x11_t *x) {
  XSizeHints hints = {0};
  if (x->placed) {
    // USPosition: window managers honour a position the user asked for.
    // StaticGravity: the position is the client area's, not the frame's.
    hints.flags |= PPosition | USPosition | PWinGravity;
    hints.x = x->place_x;
    hints.y = x->place_y;
    hints.win_gravity = StaticGravity;
  }
  // Limits would keep the window manager from covering the monitor.
  if (x->fullscreen_requested) {
    // no size hints
  } else if (!x->resizable) {
    // min = max is how X11 says "fixed size"; tiling window managers float such windows.
    hints.flags |= PMinSize | PMaxSize;
    hints.min_width = hints.max_width = (int)x->fixed_width;
    hints.min_height = hints.max_height = (int)x->fixed_height;
  } else {
    if (x->min_width || x->min_height) {
      hints.flags |= PMinSize;
      hints.min_width = (int)x->min_width;
      hints.min_height = (int)x->min_height;
    }
    if (x->max_width || x->max_height) {
      hints.flags |= PMaxSize;
      hints.max_width = (int)(x->max_width ? x->max_width : EK_X11_MAX_SIDE);
      hints.max_height = (int)(x->max_height ? x->max_height : EK_X11_MAX_SIDE);
    }
  }
  x->XSetWMNormalHints(x->display, x->window, &hints);
  x->XFlush(x->display);
}

// Reads minimized/maximized/fullscreen back from the window manager.
static void ek_x11_read_state(ek_platform_t *p, ek_x11_t *x) {
  bool fullscreen = false, max_vert = false, max_horz = false, hidden = false, iconic = false;
  Atom type = None;
  int format = 0;
  unsigned long count = 0, after = 0;
  unsigned char *data = NULL;

  if (x->XGetWindowProperty(x->display, x->window, x->atom.net_wm_state, 0, 64, False, XA_ATOM,
                            &type, &format, &count, &after, &data) == Success && data) {
    const Atom *atoms = (const Atom *)(void *)data; // format-32 data comes back as longs
    for (unsigned long i = 0; i < count; i++) {
      if (atoms[i] == x->atom.net_wm_state_fullscreen) fullscreen = true;
      if (atoms[i] == x->atom.net_wm_state_maximized_vert) max_vert = true;
      if (atoms[i] == x->atom.net_wm_state_maximized_horz) max_horz = true;
      if (atoms[i] == x->atom.net_wm_state_hidden) hidden = true;
    }
    x->XFree(data);
    data = NULL;
  }
  if (x->XGetWindowProperty(x->display, x->window, x->atom.wm_state, 0, 2, False, x->atom.wm_state,
                            &type, &format, &count, &after, &data) == Success && data) {
    if (count >= 1) iconic = ((const long *)(void *)data)[0] == IconicState;
    x->XFree(data);
  }

  bool minimized = iconic || hidden;
  bool maximized = max_vert && max_horz;
  if (fullscreen != p->window.fullscreen) {
    x->fullscreen_requested = fullscreen; // the window manager may change it on its own
    ek_x11_apply_size_hints(x);
  }
  if (minimized != p->window.minimized || maximized != p->window.maximized || fullscreen != p->window.fullscreen) {
    p->window.minimized = minimized;
    p->window.maximized = maximized;
    p->window.fullscreen = fullscreen;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_WINDOW_STATE_CHANGED });
  }
}

// ---------------------------------------------------------------------------
// Cursor and pointer grab

static Cursor ek_x11_cursor(ek_x11_t *x, ek_cursor_t shape) {
  if (!x->cursors[shape]) {
    const ek_x11_cursor_info_t *info = &ek_x11_cursor_info[shape];
    for (u32 i = 0; i < EK_ARRAY_COUNT(info->names) && info->names[i] && x->XcursorLibraryLoadCursor; i++) {
      x->cursors[shape] = x->XcursorLibraryLoadCursor(x->display, info->names[i]);
      if (x->cursors[shape]) break;
    }
    if (!x->cursors[shape]) x->cursors[shape] = x->XCreateFontCursor(x->display, info->font_shape);
  }
  return x->cursors[shape];
}

static void ek_x11_apply_cursor(ek_x11_t *x) {
  bool hide = x->cursor_hidden || x->grabbed;
  x->XDefineCursor(x->display, x->window, hide ? x->blank_cursor : ek_x11_cursor(x, x->cursor));
  x->XFlush(x->display);
}

static void ek_x11_select_raw_motion(ek_x11_t *x, bool on) {
  if (!x->xi_opcode) return;
  unsigned char mask[XIMaskLen(XI_RawMotion)] = {0};
  if (on) XISetMask(mask, XI_RawMotion);
  XIEventMask event_mask = { .deviceid = XIAllMasterDevices, .mask_len = (int)sizeof(mask), .mask = mask };
  x->XISelectEvents(x->display, x->root, &event_mask, 1);
}

// Relative mode holds a pointer grab only while focused, so the user can
// always leave the window with the keyboard.
static void ek_x11_update_grab(ek_platform_t *p, ek_x11_t *x) {
  bool want = x->relative && p->window.focused;
  if (want == x->grabbed) return;

  if (want) {
    unsigned int mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    int r = x->XGrabPointer(x->display, x->window, True, mask, GrabModeAsync, GrabModeAsync, x->window, None,
                            CurrentTime);
    if (r != GrabSuccess) {
      EK_LOG(EK_LOG_DEBUG, "x11", "pointer grab refused ({}); retrying next frame", sp_fmt_int(r));
      return;
    }
    x->grabbed = true;
  } else {
    x->XUngrabPointer(x->display, CurrentTime);
    x->grabbed = false;
    x->mouse_known = false; // the cursor moved while hidden: no delta across the gap
  }
  ek_x11_select_raw_motion(x, x->grabbed);
  ek_x11_apply_cursor(x);
}

// ---------------------------------------------------------------------------
// Monitors and compositing

typedef struct {
  s32 x, y;
  u32 width, height;
} ek_x11_rect_t;

// The monitor the pointer is on, as new windows open where the user is; else
// the primary one, else the first. The whole screen (which can straddle
// monitors) when RandR 1.5 is missing.
static ek_x11_rect_t ek_x11_current_monitor(ek_x11_t *x) {
  ek_x11_rect_t rect = { 0, 0, (u32)DisplayWidth(x->display, x->screen), (u32)DisplayHeight(x->display, x->screen) };
  int event_base = 0, error_base = 0, major = 0, minor = 0;
  if (!x->XRRGetMonitors || !x->XRRQueryExtension(x->display, &event_base, &error_base) ||
      !x->XRRQueryVersion(x->display, &major, &minor) || major < 1 || (major == 1 && minor < 5)) {
    return rect;
  }
  int count = 0;
  XRRMonitorInfo *monitors = x->XRRGetMonitors(x->display, x->root, True, &count);
  if (monitors) {
    Window root_ret = None, child = None;
    int px = 0, py = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    bool have_pointer = x->XQueryPointer(x->display, x->root, &root_ret, &child, &px, &py, &wx, &wy, &mask);
    int pick = 0, under_pointer = -1;
    for (int i = 0; i < count; i++) {
      const XRRMonitorInfo *m = &monitors[i];
      if (m->primary) pick = i;
      if (have_pointer && under_pointer < 0 && px >= m->x && px < m->x + m->width && py >= m->y && py < m->y + m->height) {
        under_pointer = i;
      }
    }
    if (under_pointer >= 0) pick = under_pointer;
    if (count > 0) {
      rect = (ek_x11_rect_t){ monitors[pick].x, monitors[pick].y, (u32)EK_MAX(monitors[pick].width, 0),
                              (u32)EK_MAX(monitors[pick].height, 0) };
    }
    x->XRRFreeMonitors(monitors);
  }
  return rect;
}

// Transparent pixels only show the desktop when a compositing manager runs.
static bool ek_x11_composited(ek_x11_t *x) {
  int opcode = 0, event = 0, error = 0;
  // Under XWayland the Wayland compositor composites every window.
  if (x->XQueryExtension(x->display, "XWAYLAND", &opcode, &event, &error)) return true;
  c8 name[32];
  sp_str_r r = sp_fmt_buf(name, sizeof(name) - 1, "_NET_WM_CM_S{}", sp_fmt_int(x->screen));
  if (r.err) return false;
  name[r.value.len] = '\0';
  return x->XGetSelectionOwner(x->display, x->XInternAtom(x->display, name, False)) != None;
}

// ---------------------------------------------------------------------------
// Open and close

static void ek_x11_set_title(ek_platform_t *p, sp_str_t title) {
  ek_x11_t *x = p->x11;
  ek_temp_t temp = ek_temp_begin(p->arena);
  c8 *cstr = ek_arena_cstr(p->arena, title);
  x->XStoreName(x->display, x->window, cstr); // WM_NAME, for old window managers (Latin-1)
  x->XChangeProperty(x->display, x->window, x->atom.net_wm_name, x->atom.utf8_string, 8, PropModeReplace,
                     (const unsigned char *)cstr, (int)title.len);
  x->XFlush(x->display);
  ek_temp_end(temp);
}

static void *ek_x11_load(void *lib, const c8 *lib_name, const c8 *name, bool *ok) {
  void *sym = ek_platform_library_symbol(lib, name);
  if (!sym) {
    EK_LOG(EK_LOG_WARN, "x11", "{} has no {}", sp_fmt_cstr(lib_name), sp_fmt_cstr(name));
    *ok = false;
  }
  return sym;
}

static bool ek_x11_open(ek_platform_t *p, const ek_window_desc_t *desc) {
  ek_x11_t *x = EK_PUSH(p->arena, ek_x11_t);
  p->x11 = x; // from here on, ek_x11_close cleans up whatever got made

  bool ok = true;
  x->lib = ek_platform_library_open("libX11.so.6");
  if (!x->lib) {
    EK_LOG(EK_LOG_WARN, "x11", "could not load libX11.so.6");
    return false;
  }
#define EK_X11_LOAD(name) x->name = (EK_TYPEOF(name) *)ek_x11_load(x->lib, "libX11.so.6", #name, &ok);
  EK_X11_FUNCTIONS(EK_X11_LOAD)
#undef EK_X11_LOAD
  if (!ok) return false;

  // Optional libraries: whatever fails to load just turns its feature off.
  x->lib_xcursor = ek_platform_library_open("libXcursor.so.1");
  if (x->lib_xcursor) {
#define EK_X11_LOAD(name) x->name = (EK_TYPEOF(name) *)ek_x11_load(x->lib_xcursor, "libXcursor.so.1", #name, &ok);
    EK_XCURSOR_FUNCTIONS(EK_X11_LOAD)
#undef EK_X11_LOAD
  }
  x->lib_xi = ek_platform_library_open("libXi.so.6");
  if (x->lib_xi) {
    bool xi_ok = true;
#define EK_X11_LOAD(name) x->name = (EK_TYPEOF(name) *)ek_x11_load(x->lib_xi, "libXi.so.6", #name, &xi_ok);
    EK_XI_FUNCTIONS(EK_X11_LOAD)
#undef EK_X11_LOAD
    if (!xi_ok) x->XIQueryVersion = NULL;
  }
  x->lib_xrandr = ek_platform_library_open("libXrandr.so.2");
  if (x->lib_xrandr) {
    bool xrandr_ok = true;
#define EK_X11_LOAD(name) x->name = (EK_TYPEOF(name) *)ek_x11_load(x->lib_xrandr, "libXrandr.so.2", #name, &xrandr_ok);
    EK_XRANDR_FUNCTIONS(EK_X11_LOAD)
#undef EK_X11_LOAD
    if (!xrandr_ok) x->XRRGetMonitors = NULL;
  }
  x->lib_xfixes = ek_platform_library_open("libXfixes.so.3");
  if (x->lib_xfixes) {
    bool xfixes_ok = true;
#define EK_X11_LOAD(name) x->name = (EK_TYPEOF(name) *)ek_x11_load(x->lib_xfixes, "libXfixes.so.3", #name, &xfixes_ok);
    EK_XFIXES_FUNCTIONS(EK_X11_LOAD)
#undef EK_X11_LOAD
    if (!xfixes_ok) x->XFixesQueryExtension = NULL;
  }

  // Must be the first Xlib call: the GPU driver and later the lanes use the
  // display connection from other threads.
  x->XInitThreads();
  x->XSetErrorHandler(ek_x11_on_error);
  x->XrmInitialize();

  x->display = x->XOpenDisplay(NULL);
  if (!x->display) {
    EK_LOG(EK_LOG_WARN, "x11", "could not open the X display (is DISPLAY set?)");
    return false;
  }
  x->screen = DefaultScreen(x->display);
  x->root = RootWindow(x->display, x->screen);

  c8 *atom_names[] = {
#define EK_X11_ATOM_NAME(member, name) name,
    EK_X11_ATOMS(EK_X11_ATOM_NAME)
#undef EK_X11_ATOM_NAME
  };
  x->XInternAtoms(x->display, atom_names, (int)EK_ARRAY_COUNT(atom_names), False, (Atom *)&x->atom);

  // Sizes in the desc are logical: scale them to pixels.
  f32 scale = ek_x11_read_scale(x);
  p->window.scale = scale;
  u32 width = EK_CLAMP(ek_x11_scaled(desc->width, scale), 1u, EK_X11_MAX_SIDE);
  u32 height = EK_CLAMP(ek_x11_scaled(desc->height, scale), 1u, EK_X11_MAX_SIDE);
  if (desc->mode == EK_WINDOW_WINDOWED && !desc->maximized && !desc->hidden) { // too big for the monitor: smaller
    ek_x11_rect_t monitor = ek_x11_current_monitor(x);
    if (ek_window_fit_work_area(&width, &height, monitor.width, monitor.height)) {
      EK_LOG(EK_LOG_DEBUG, "x11", "window shrunk to {}x{} to fit its monitor", sp_fmt_uint(width), sp_fmt_uint(height));
    }
  }
  x->min_width = ek_x11_scaled(desc->min_width, scale);
  x->min_height = ek_x11_scaled(desc->min_height, scale);
  x->max_width = ek_x11_scaled(desc->max_width, scale);
  x->max_height = ek_x11_scaled(desc->max_height, scale);
  p->window.width = width;
  p->window.height = height;
  x->resizable = desc->resizable;
  x->fixed_width = width;
  x->fixed_height = height;

  // Placement, in logical desktop units like the sizes.
  if (desc->centered) {
    ek_x11_rect_t monitor = ek_x11_current_monitor(x);
    x->place_x = monitor.x + ((s32)monitor.width - (s32)width) / 2;
    x->place_y = monitor.y + ((s32)monitor.height - (s32)height) / 2;
    x->placed = true;
  } else if (desc->positioned) {
    x->place_x = (s32)((f32)desc->x * scale + (desc->x < 0 ? -0.5f : 0.5f));
    x->place_y = (s32)((f32)desc->y * scale + (desc->y < 0 ? -0.5f : 0.5f));
    x->placed = true;
  } else {
    // Not placed: still create it in the middle of the pointer's monitor, but
    // without position hints. Window managers that place windows still do;
    // those that take the creation position (Hyprland for floating XWayland
    // windows) get a centered window rather than one in the corner at 0,0.
    ek_x11_rect_t monitor = ek_x11_current_monitor(x);
    x->place_x = monitor.x + ((s32)monitor.width - (s32)width) / 2;
    x->place_y = monitor.y + ((s32)monitor.height - (s32)height) / 2;
  }
  EK_LOG(EK_LOG_DEBUG, "x11", "creating the window at {},{}{}", sp_fmt_int(x->place_x), sp_fmt_int(x->place_y),
         sp_fmt_cstr(x->placed ? " (asked for)" : " (window manager decides)"));

  // A transparent window needs a visual with an alpha channel, and then its
  // own colormap and border pixel (they can't come from a parent with another
  // visual).
  Visual *visual = DefaultVisual(x->display, x->screen);
  int depth = DefaultDepth(x->display, x->screen);
  if (desc->transparent) {
    XVisualInfo info = {0};
    if (x->XMatchVisualInfo(x->display, x->screen, 32, TrueColor, &info)) {
      visual = info.visual;
      depth = info.depth;
      x->colormap = x->XCreateColormap(x->display, x->root, visual, AllocNone);
      if (!ek_x11_composited(x)) {
        EK_LOG(EK_LOG_WARN, "x11", "transparent: no compositing manager is running, so transparent pixels show black");
      }
    } else {
      EK_LOG(EK_LOG_WARN, "x11", "transparent: the X server has no 32-bit visual; the window is opaque");
    }
  }
  x->visual_id = x->XVisualIDFromVisual(visual);

  // No background: the server would otherwise paint it on every resize, and
  // it flickers against the swapchain.
  x->event_mask = KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                  EnterWindowMask | LeaveWindowMask | StructureNotifyMask | FocusChangeMask | PropertyChangeMask;
  XSetWindowAttributes attrs = { .event_mask = x->event_mask, .colormap = x->colormap };
  unsigned long attr_mask = CWEventMask | (x->colormap ? CWColormap | CWBorderPixel : 0);
  x->window = x->XCreateWindow(x->display, x->root, x->place_x, x->place_y, width, height, 0, depth, InputOutput,
                               visual, attr_mask, &attrs);
  if (!x->window) {
    EK_LOG(EK_LOG_ERROR, "x11", "could not create the window");
    return false;
  }

  ek_x11_set_title(p, desc->title);
  {
    // WM_CLASS is what window managers and compositors match window rules on.
    ek_temp_t temp = ek_temp_begin(p->arena);
    c8 *title = ek_arena_cstr(p->arena, desc->title);
    XClassHint class_hint = { .res_name = title, .res_class = title };
    x->XSetClassHint(x->display, x->window, &class_hint);
    ek_temp_end(temp);
  }
  x->XSetWMProtocols(x->display, x->window, &x->atom.wm_delete_window, 1);

  // Before mapping, window manager state is a plain property.
  x->fullscreen_requested = desc->mode == EK_WINDOW_FULLSCREEN;
  Atom states[4];
  int state_count = 0;
  if (x->fullscreen_requested) states[state_count++] = x->atom.net_wm_state_fullscreen;
  if (desc->maximized) {
    states[state_count++] = x->atom.net_wm_state_maximized_vert;
    states[state_count++] = x->atom.net_wm_state_maximized_horz;
  }
  if (desc->always_on_top) states[state_count++] = x->atom.net_wm_state_above;
  if (state_count) {
    x->XChangeProperty(x->display, x->window, x->atom.net_wm_state, XA_ATOM, 32, PropModeReplace,
                       (const unsigned char *)states, state_count);
  }
  if (desc->undecorated) {
    // Motif hints are what every window manager reads for "no decorations".
    long hints[5] = { 1L << 1 /* MWM_HINTS_DECORATIONS */, 0, 0 /* decorations: none */, 0, 0 };
    x->XChangeProperty(x->display, x->window, x->atom.motif_wm_hints, x->atom.motif_wm_hints, 32, PropModeReplace,
                       (const unsigned char *)hints, 5);
  }
  ek_x11_apply_size_hints(x);

  // Without this a held key sends release+press pairs instead of repeated presses.
  Bool detectable = False;
  x->XkbSetDetectableAutoRepeat(x->display, True, &detectable);
  if (!detectable) {
    EK_LOG(EK_LOG_WARN, "x11", "no detectable auto-repeat: held keys report as release/press pairs");
  }

  // Text input goes through an input method, which handles layouts, dead keys
  // and IMEs. It needs a UTF-8 LC_CTYPE; only LC_CTYPE changes, so number
  // formatting keeps the C locale.
  const c8 *ctype = setlocale(LC_CTYPE, NULL);
  if (!ctype || sp_cstr_equal(ctype, "C") || sp_cstr_equal(ctype, "POSIX")) setlocale(LC_CTYPE, "");
  x->XSetLocaleModifiers(""); // honours XMODIFIERS (IBus, Fcitx)
  x->im = x->XOpenIM(x->display, NULL, NULL, NULL);
  if (x->im) {
    x->ic = x->XCreateIC(x->im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                         XNClientWindow, x->window, XNFocusWindow, x->window, NULL);
  }
  if (x->ic) {
    // The input method may need events we did not ask for.
    unsigned long filter_events = 0;
    if (!x->XGetICValues(x->ic, XNFilterEvents, &filter_events, NULL)) {
      x->XSelectInput(x->display, x->window, x->event_mask | (long)filter_events);
    }
  } else {
    EK_LOG(EK_LOG_WARN, "x11", "no X input method: text input is off");
  }

  // A DPI change shows up as a new RESOURCE_MANAGER on the root window. The
  // input method may select on the root too, and XSelectInput replaces a
  // client's mask, so add to what is there.
  XWindowAttributes root_attrs = {0};
  x->XGetWindowAttributes(x->display, x->root, &root_attrs);
  x->XSelectInput(x->display, x->root, root_attrs.your_event_mask | PropertyChangeMask);

  // Monitors coming and going: RandR 1.5's screen change events on the root.
  x->rr_event_base = -1;
  int rr_error = 0, rr_major = 0, rr_minor = 0;
  if (x->XRRGetMonitors && x->XRRQueryExtension(x->display, &x->rr_event_base, &rr_error) &&
      x->XRRQueryVersion(x->display, &rr_major, &rr_minor) && (rr_major > 1 || (rr_major == 1 && rr_minor >= 5))) {
    x->XRRSelectInput(x->display, x->root, RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask | RROutputChangeNotifyMask);
  } else {
    x->rr_event_base = -1;
  }
  // Files dropped on the window: XDND, version 5.
  Atom xdnd_version = 5;
  x->XChangeProperty(x->display, x->window, x->atom.xdnd_aware, XA_ATOM, 32, PropModeReplace,
                     (const unsigned char *)&xdnd_version, 1);
  // Keysyms to Unicode for key labels (libxkbcommon's table; without it,
  // Latin-1 and Unicode keysyms still map).
  x->lib_xkbcommon = ek_platform_library_open("libxkbcommon.so.0");
  if (x->lib_xkbcommon) {
    x->xkb_keysym_to_utf32 = (u32 (*)(u32))ek_platform_library_symbol(x->lib_xkbcommon, "xkb_keysym_to_utf32");
  }

  // Relative mouse motion straight from the device: XInput 2.0 raw events.
  int xi_event = 0, xi_error = 0;
  if (x->XIQueryVersion && x->XQueryExtension(x->display, "XInputExtension", &x->xi_opcode, &xi_event, &xi_error)) {
    int major = 2, minor = 0;
    if (x->XIQueryVersion(x->display, &major, &minor) != Success) x->xi_opcode = 0;
  } else {
    x->xi_opcode = 0;
  }
  if (!x->xi_opcode) {
    EK_LOG(EK_LOG_WARN, "x11", "no XInput 2: relative mouse mode reports accelerated pointer motion");
  }

  // Clipboard text has to fit one request: we don't speak the INCR protocol.
  long max_request = x->XExtendedMaxRequestSize(x->display);
  if (!max_request) max_request = x->XMaxRequestSize(x->display);
  x->max_transfer = (u64)max_request * 4 - 256;

  Pixmap blank = x->XCreatePixmap(x->display, x->window, 1, 1, 1);
  XColor black = {0};
  x->blank_cursor = x->XCreatePixmapCursor(x->display, blank, blank, &black, &black, 0, 0);
  x->XFreePixmap(x->display, blank);
  x->cursor = EK_CURSOR_ARROW;
  ek_x11_apply_cursor(x);

  if (!desc->hidden) x->XMapWindow(x->display, x->window);
  x->XFlush(x->display);
  return true;
}

static void ek_x11_close(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  if (!x) return;
  if (x->display) {
    if (x->grabbed) x->XUngrabPointer(x->display, CurrentTime);
    for (u32 i = 0; i < EK_CURSOR_COUNT; i++) {
      if (x->cursors[i]) x->XFreeCursor(x->display, x->cursors[i]);
    }
    if (x->blank_cursor) x->XFreeCursor(x->display, x->blank_cursor);
    if (x->ic) x->XDestroyIC(x->ic);
    if (x->im) x->XCloseIM(x->im);
    if (x->window) x->XDestroyWindow(x->display, x->window);
    if (x->colormap) x->XFreeColormap(x->display, x->colormap);
    x->XCloseDisplay(x->display);
  }
  if (x->lib_xkbcommon) ek_platform_library_close(x->lib_xkbcommon);
  if (x->lib_xrandr) ek_platform_library_close(x->lib_xrandr);
  if (x->lib_xfixes) ek_platform_library_close(x->lib_xfixes);
  if (x->lib_xi) ek_platform_library_close(x->lib_xi);
  if (x->lib_xcursor) ek_platform_library_close(x->lib_xcursor);
  if (x->lib) ek_platform_library_close(x->lib);
  p->x11 = NULL;
}

static ek_native_window_t ek_x11_native_window(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  return (ek_native_window_t){
    .kind = EK_NATIVE_WINDOW_X11,
    .x11 = { .display = x->display, .window = x->window, .visual_id = x->visual_id },
  };
}

static const c8 *ek_x11_describe(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  int opcode = 0, event = 0, error = 0;
  if (!x->XQueryExtension(x->display, "XWAYLAND", &opcode, &event, &error)) return "X server";
  return "XWayland: a Wayland session's X server";
}

// ---------------------------------------------------------------------------
// Window requests

static u32 ek_x11_limit(u32 side, u32 min, u32 max) {
  if (min && side < min) side = min;
  if (max && side > max) side = max;
  return EK_CLAMP(side, 1u, EK_X11_MAX_SIDE);
}

// Our own requests honour the limits on every window manager; the hints cover
// resizes the user drags.
static void ek_x11_set_size(ek_platform_t *p, u32 width, u32 height) {
  ek_x11_t *x = p->x11;
  if (!x->resizable) {
    // A fixed-size window moves its fixed size first, or the window manager refuses.
    x->fixed_width = EK_CLAMP(width, 1u, EK_X11_MAX_SIDE);
    x->fixed_height = EK_CLAMP(height, 1u, EK_X11_MAX_SIDE);
    ek_x11_apply_size_hints(x);
    x->XResizeWindow(x->display, x->window, x->fixed_width, x->fixed_height);
  } else {
    x->XResizeWindow(x->display, x->window, ek_x11_limit(width, x->min_width, x->max_width),
                     ek_x11_limit(height, x->min_height, x->max_height));
  }
  x->XFlush(x->display);
}

static void ek_x11_set_size_limits(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height) {
  ek_x11_t *x = p->x11;
  x->min_width = EK_MIN(min_width, EK_X11_MAX_SIDE);
  x->min_height = EK_MIN(min_height, EK_X11_MAX_SIDE);
  x->max_width = EK_MIN(max_width, EK_X11_MAX_SIDE);
  x->max_height = EK_MIN(max_height, EK_X11_MAX_SIDE);
  if (!x->resizable) {
    EK_LOG(EK_LOG_DEBUG, "x11", "size limits only apply to resizable windows");
    return;
  }
  ek_x11_apply_size_hints(x);

  // Pull a window that is now out of range back in, unless the window manager sized it.
  if (p->window.fullscreen || p->window.maximized) return;
  u32 width = ek_x11_limit(p->window.width, x->min_width, x->max_width);
  u32 height = ek_x11_limit(p->window.height, x->min_height, x->max_height);
  if (width != p->window.width || height != p->window.height) ek_x11_set_size(p, width, height);
}

static void ek_x11_set_mode(ek_platform_t *p, ek_window_mode_t mode) {
  ek_x11_t *x = p->x11;
  x->fullscreen_requested = mode == EK_WINDOW_FULLSCREEN;
  ek_x11_apply_size_hints(x);
  ek_x11_send_wm_message(x, x->atom.net_wm_state,
                         x->fullscreen_requested ? EK_NET_WM_STATE_ADD : EK_NET_WM_STATE_REMOVE,
                         (long)x->atom.net_wm_state_fullscreen, 0);
}

static void ek_x11_maximize(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  ek_x11_send_wm_message(x, x->atom.net_wm_state, EK_NET_WM_STATE_ADD, (long)x->atom.net_wm_state_maximized_vert,
                         (long)x->atom.net_wm_state_maximized_horz);
}

static void ek_x11_minimize(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  x->XIconifyWindow(x->display, x->window, x->screen);
  x->XFlush(x->display);
}

static void ek_x11_restore(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  if (p->window.minimized) {
    x->XMapWindow(x->display, x->window);
    // Source 1: a normal application asking for its own window.
    ek_x11_send_wm_message(x, x->atom.net_active_window, 1, (long)x->time, 0);
  }
  if (p->window.maximized) {
    ek_x11_send_wm_message(x, x->atom.net_wm_state, EK_NET_WM_STATE_REMOVE,
                           (long)x->atom.net_wm_state_maximized_vert, (long)x->atom.net_wm_state_maximized_horz);
  }
}

static void ek_x11_set_cursor(ek_platform_t *p, ek_cursor_t cursor) {
  p->x11->cursor = cursor;
  ek_x11_apply_cursor(p->x11);
}

static void ek_x11_show_cursor(ek_platform_t *p, bool visible) {
  p->x11->cursor_hidden = !visible;
  ek_x11_apply_cursor(p->x11);
}

static void ek_x11_set_relative_mouse(ek_platform_t *p, bool relative) {
  p->x11->relative = relative;
  ek_x11_update_grab(p, p->x11);
}

// ---------------------------------------------------------------------------
// Clipboard. We own the CLIPBOARD selection while p->clipboard_text holds our
// text, and hand it over when asked.
//
// shortcut: no INCR (text must fit one request, megabytes on any modern
// server) and no clipboard-manager handoff, so the text goes away with the
// process unless a manager already copied it.

static void ek_x11_clipboard_own(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  x->XSetSelectionOwner(x->display, x->atom.clipboard, x->window, x->time);
  if (x->XGetSelectionOwner(x->display, x->atom.clipboard) != x->window) {
    EK_LOG(EK_LOG_WARN, "x11", "could not take the clipboard");
  }
}

static void ek_x11_answer_selection(ek_platform_t *p, ek_x11_t *x, const XSelectionRequestEvent *req) {
  // Requestors from before ICCCM leave the property out.
  Atom property = req->property != None ? req->property : req->target;
  XEvent reply = {0};
  reply.xselection.type = SelectionNotify;
  reply.xselection.requestor = req->requestor;
  reply.xselection.selection = req->selection;
  reply.xselection.target = req->target;
  reply.xselection.property = None; // refused, unless set below
  reply.xselection.time = req->time;

  if (req->selection == x->atom.clipboard && p->clipboard_text.data) {
    if (req->target == x->atom.targets) {
      Atom targets[] = { x->atom.targets, x->atom.utf8_string };
      x->XChangeProperty(x->display, req->requestor, property, XA_ATOM, 32, PropModeReplace,
                         (const unsigned char *)targets, (int)EK_ARRAY_COUNT(targets));
      reply.xselection.property = property;
    } else if (req->target == x->atom.utf8_string) {
      if (p->clipboard_text.len <= x->max_transfer) {
        x->XChangeProperty(x->display, req->requestor, property, x->atom.utf8_string, 8, PropModeReplace,
                           (const unsigned char *)p->clipboard_text.data, (int)p->clipboard_text.len);
        reply.xselection.property = property;
      } else if (!x->warned_transfer) {
        x->warned_transfer = true;
        EK_LOG(EK_LOG_WARN, "x11", "clipboard text of {} bytes is over the {} bytes one transfer can carry",
               sp_fmt_uint(p->clipboard_text.len), sp_fmt_uint(x->max_transfer));
      }
    }
  }
  x->XSendEvent(x->display, req->requestor, False, 0, &reply);
  x->XFlush(x->display);
}

// Waits for the SelectionNotify answering our request, leaving every other
// event queued for the next poll.
static bool ek_x11_wait_selection(ek_x11_t *x, XEvent *ev) {
  u64 deadline = ek_platform_time_ns() + EK_X11_SELECTION_TIMEOUT_NS;
  for (;;) {
    if (x->XCheckTypedWindowEvent(x->display, x->window, SelectionNotify, ev)) return true;
    u64 now = ek_platform_time_ns();
    if (now >= deadline) return false;
    struct pollfd fd = { .fd = ConnectionNumber(x->display), .events = POLLIN };
    poll(&fd, 1, (int)((deadline - now) / 1000000ull) + 1);
  }
}

static sp_str_t ek_x11_clipboard_get(ek_platform_t *p, ek_arena_t *arena) {
  ek_x11_t *x = p->x11;
  Window owner = x->XGetSelectionOwner(x->display, x->atom.clipboard);
  if (owner == x->window) {
    c8 *copy = ek_arena_push(arena, p->clipboard_text.len, 1);
    if (p->clipboard_text.len) sp_mem_copy(copy, p->clipboard_text.data, p->clipboard_text.len);
    return (sp_str_t){ .data = copy, .len = p->clipboard_text.len };
  }
  if (owner == None) return (sp_str_t){0};

  // UTF-8 first; plain STRING (Latin-1) for programs that only offer that.
  Atom targets[] = { x->atom.utf8_string, XA_STRING };
  for (u32 t = 0; t < EK_ARRAY_COUNT(targets); t++) {
    x->XConvertSelection(x->display, x->atom.clipboard, targets[t], x->atom.ek_selection, x->window, x->time);
    XEvent ev;
    if (!ek_x11_wait_selection(x, &ev)) {
      EK_LOG(EK_LOG_WARN, "x11", "the clipboard owner did not answer");
      return (sp_str_t){0};
    }
    if (ev.xselection.property == None) continue;

    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = NULL;
    if (x->XGetWindowProperty(x->display, x->window, x->atom.ek_selection, 0, LONG_MAX, True, AnyPropertyType,
                              &type, &format, &count, &after, &data) != Success || !data) {
      continue;
    }

    sp_str_t text = {0};
    if (type == x->atom.incr) {
      EK_LOG(EK_LOG_WARN, "x11", "clipboard text too large: the owner wants an INCR transfer");
    } else if (format == 8 && type == x->atom.utf8_string) {
      c8 *out = ek_arena_push(arena, count, 1);
      sp_mem_copy(out, data, count);
      text = (sp_str_t){ .data = out, .len = (u32)count };
    } else if (format == 8 && type == XA_STRING) {
      c8 *out = ek_arena_push_array(arena, 2, count, 1); // Latin-1 needs at most 2 bytes per char in UTF-8
      u32 len = 0;
      for (unsigned long i = 0; i < count; i++) {
        u8 c = data[i];
        if (c < 0x80) {
          out[len++] = (c8)c;
        } else {
          out[len++] = (c8)(0xC0 | (c >> 6));
          out[len++] = (c8)(0x80 | (c & 0x3F));
        }
      }
      text = (sp_str_t){ .data = out, .len = len };
    }
    x->XFree(data);
    return text;
  }
  return (sp_str_t){0};
}

// ---------------------------------------------------------------------------
// Events

static void ek_x11_push_text(ek_platform_t *p, ek_x11_t *x, XKeyEvent *key_event) {
  c8 stack_buf[256];
  c8 *buf = stack_buf;
  KeySym keysym;
  Status status;
  ek_temp_t temp = ek_temp_begin(p->arena);

  int n = x->Xutf8LookupString(x->ic, key_event, buf, (int)sizeof(stack_buf), &keysym, &status);
  if (status == XBufferOverflow) { // a long IME commit
    buf = ek_arena_push(p->arena, (u64)n, 1);
    n = x->Xutf8LookupString(x->ic, key_event, buf, n, &keysym, &status);
  }

  if ((status == XLookupChars || status == XLookupBoth) && n > 0) {
    sp_str_t text = { .data = buf, .len = (u32)n };
    sp_str_for_utf8(text, it) {
      u32 c = it.codepoint;
      if (c < 32 || (c >= 127 && c < 160)) continue; // control characters
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_TEXT, .text.codepoint = c });
    }
  }
  ek_temp_end(temp);
}

static void ek_x11_push_button(ek_platform_t *p, ek_event_type_t type, const XButtonEvent *b) {
  ek_mouse_button_t button;
  switch (b->button) {
    case Button1: button = EK_MOUSE_LEFT; break;
    case Button2: button = EK_MOUSE_MIDDLE; break;
    case Button3: button = EK_MOUSE_RIGHT; break;
    case 8:       button = EK_MOUSE_BACK; break;
    case 9:       button = EK_MOUSE_FORWARD; break;
    default:      return;
  }
  ek_event_push(&p->events, (ek_event_t){
    .type = type,
    .mouse = { .x = (f32)b->x, .y = (f32)b->y, .button = button, .mods = ek_x11_mods(b->state) },
  });
}

static void ek_x11_push_wheel(ek_platform_t *p, f32 wx, f32 wy) {
  ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel = { wx, wy } });
}

static void ek_x11_raw_motion(ek_platform_t *p, ek_x11_t *x, XGenericEventCookie *cookie) {
  if (cookie->evtype != XI_RawMotion || !x->grabbed) return;
  const XIRawEvent *raw = cookie->data;
  const double *values = raw->raw_values;
  f32 dx = 0.0f, dy = 0.0f;
  if (XIMaskIsSet(raw->valuators.mask, 0)) dx = (f32)*values++;
  if (XIMaskIsSet(raw->valuators.mask, 1)) dy = (f32)*values++;
  if (dx == 0.0f && dy == 0.0f) return;
  ek_event_push(&p->events, (ek_event_t){
    .type = EK_EVENT_MOUSE_MOVED,
    .mouse = { .x = x->mouse_x, .y = x->mouse_y, .dx = dx, .dy = dy },
  });
}

// ---------------------------------------------------------------------------
// Drag and drop: XDND version 5 (freedesktop.org), files as text/uri-list.

static void ek_x11_xdnd_send(ek_x11_t *x, Window to, Atom type, long l1, long l2, long l3, long l4) {
  XEvent ev = {0};
  ev.xclient.type = ClientMessage;
  ev.xclient.window = to;
  ev.xclient.message_type = type;
  ev.xclient.format = 32;
  ev.xclient.data.l[0] = (long)x->window;
  ev.xclient.data.l[1] = l1;
  ev.xclient.data.l[2] = l2;
  ev.xclient.data.l[3] = l3;
  ev.xclient.data.l[4] = l4;
  x->XSendEvent(x->display, to, False, NoEventMask, &ev);
  x->XFlush(x->display);
}

#define EK_X11_DROP_RETRY_NS 100000000ull  // 100 ms
#define EK_X11_DROP_GIVE_UP_NS 5000000000ull // 5 s

static void ek_x11_drop_request(ek_x11_t *x) {
  x->XConvertSelection(x->display, x->atom.xdnd_selection, x->atom.uri_list, x->atom.ek_drop, x->window, x->drop_time);
  x->XFlush(x->display);
}

static void ek_x11_xdnd(ek_platform_t *p, ek_x11_t *x, const XClientMessageEvent *m) {
  (void)p;
  if (m->message_type == x->atom.xdnd_enter) {
    x->drop_started_ns = 0; // a new drag replaces a drop still waiting
    x->drag_source = (Window)m->data.l[0];
    x->drag_version = (int)((unsigned long)m->data.l[1] >> 24);
    x->drag_accept = false;
    if (m->data.l[1] & 1) { // more than three types: the list is a property of the source
      Atom type = None;
      int format = 0;
      unsigned long count = 0, after = 0;
      unsigned char *data = NULL;
      if (x->XGetWindowProperty(x->display, x->drag_source, x->atom.xdnd_type_list, 0, 1024, False, XA_ATOM, &type,
                                &format, &count, &after, &data) == Success && data) {
        const Atom *types = (const Atom *)(void *)data;
        for (unsigned long i = 0; i < count; i++) x->drag_accept = x->drag_accept || types[i] == x->atom.uri_list;
        x->XFree(data);
      }
    } else {
      for (int i = 2; i < 5; i++) x->drag_accept = x->drag_accept || (Atom)m->data.l[i] == x->atom.uri_list;
    }
  } else if (m->message_type == x->atom.xdnd_position) {
    // Where it is, from root coordinates; then whether we take it.
    int rx = (int)((unsigned long)m->data.l[2] >> 16), ry = (int)(m->data.l[2] & 0xFFFF), wx = 0, wy = 0;
    Window child = None;
    x->XTranslateCoordinates(x->display, x->root, x->window, rx, ry, &wx, &wy, &child);
    x->drag_x = (f32)wx;
    x->drag_y = (f32)wy;
    ek_x11_xdnd_send(x, (Window)m->data.l[0], x->atom.xdnd_status, x->drag_accept ? 1 : 0, 0, 0,
                     x->drag_accept ? (long)x->atom.xdnd_action_copy : (long)None);
  } else if (m->message_type == x->atom.xdnd_drop) {
    if (x->drag_accept) {
      x->drop_time = x->drag_version >= 1 ? (Time)m->data.l[2] : CurrentTime;
      x->drop_started_ns = 0;
      ek_x11_drop_request(x);
    } else {
      ek_x11_xdnd_send(x, (Window)m->data.l[0], x->atom.xdnd_finished, 0, (long)None, 0, 0);
      x->drag_source = None;
    }
  } else if (m->message_type == x->atom.xdnd_leave) {
    x->drag_source = None;
  }
}

// The dropped text/uri-list (ek_linux_push_uri_list reads it).
static void ek_x11_xdnd_data(ek_platform_t *p, ek_x11_t *x, const XSelectionEvent *sel) {
  Atom type = None;
  int format = 0;
  unsigned long count = 0, after = 0;
  unsigned char *data = NULL;
  bool ok = false;
  if (sel->property == None && x->drag_source) {
    // Refused. Hyprland's XWayland bridge serves drag data only while an X
    // window has the keyboard, and a drag from a Wayland app leaves it with
    // that app; the data stays available after the drop, so ask again (on
    // focus, which follows the pointer, and every 100 ms) for a few seconds.
    u64 now = ek_platform_time_ns();
    if (!x->drop_started_ns) {
      x->drop_started_ns = now;
      EK_LOG(EK_LOG_DEBUG, "x11", "drop: the source refused the data; asking again until we have focus");
    }
    if (now - x->drop_started_ns < EK_X11_DROP_GIVE_UP_NS) {
      x->drop_retry_ns = now + EK_X11_DROP_RETRY_NS;
      return;
    }
    EK_LOG(EK_LOG_WARN, "x11", "drop: the source never gave the dropped files (on Hyprland: click the window, then drop)");
  }
  x->drop_started_ns = 0;
  if (sel->property != None &&
      x->XGetWindowProperty(x->display, x->window, x->atom.ek_drop, 0, 1 << 20, True, AnyPropertyType, &type, &format,
                            &count, &after, &data) == Success && data) {
    ok = ek_linux_push_uri_list(p, (sp_str_t){ .data = (c8 *)data, .len = (u32)count }, x->drag_x, x->drag_y) > 0;
    x->XFree(data);
  }
  if (x->drag_source) {
    ek_x11_xdnd_send(x, x->drag_source, x->atom.xdnd_finished, ok ? 1 : 0, ok ? (long)x->atom.xdnd_action_copy : (long)None,
                     0, 0);
  }
  x->drag_source = None;
}

// ---------------------------------------------------------------------------
// Position, icon, opacity, focus

static bool ek_x11_position(ek_platform_t *p, s32 *px, s32 *py) {
  ek_x11_t *x = p->x11;
  int wx = 0, wy = 0;
  Window child = None;
  if (!x->XTranslateCoordinates(x->display, x->window, x->root, 0, 0, &wx, &wy, &child)) return false;
  *px = wx;
  *py = wy;
  return true;
}

static void ek_x11_set_position(ek_platform_t *p, s32 px, s32 py) {
  ek_x11_t *x = p->x11;
  x->place_x = px;
  x->place_y = py;
  x->placed = true;
  ek_x11_apply_size_hints(x); // StaticGravity: the client area goes there, not the frame
  x->XMoveWindow(x->display, x->window, px, py);
  x->XFlush(x->display);
}

static void ek_x11_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height) {
  ek_x11_t *x = p->x11;
  if (!rgba) {
    x->XDeleteProperty(x->display, x->window, x->atom.net_wm_icon);
    x->XFlush(x->display);
    return;
  }
  // _NET_WM_ICON: width, height, then ARGB pixels, each a CARDINAL; format 32
  // properties pass a long per item, whatever a long's size.
  u64 n = 2u + (u64)width * height;
  ek_temp_t temp = ek_temp_begin(p->arena);
  unsigned long *data = EK_PUSH_ARRAY(p->arena, unsigned long, n);
  data[0] = width;
  data[1] = height;
  for (u64 i = 0; i < (u64)width * height; i++) {
    const u8 *px = rgba + i * 4u;
    data[2 + i] = (unsigned long)px[3] << 24 | (unsigned long)px[0] << 16 | (unsigned long)px[1] << 8 | px[2];
  }
  x->XChangeProperty(x->display, x->window, x->atom.net_wm_icon, XA_CARDINAL, 32, PropModeReplace,
                     (const unsigned char *)data, (int)n);
  x->XFlush(x->display);
  ek_temp_end(temp);
}

static void ek_x11_set_opacity(ek_platform_t *p, f32 opacity) {
  ek_x11_t *x = p->x11;
  if (opacity >= 1.0f) {
    x->XDeleteProperty(x->display, x->window, x->atom.net_wm_window_opacity);
  } else {
    unsigned long value = (unsigned long)((f64)opacity * 4294967295.0);
    x->XChangeProperty(x->display, x->window, x->atom.net_wm_window_opacity, XA_CARDINAL, 32, PropModeReplace,
                       (const unsigned char *)&value, 1);
    if (!ek_x11_composited(x)) EK_LOG(EK_LOG_WARN, "x11", "opacity: no compositing manager runs; nothing changes");
  }
  x->XFlush(x->display);
}

static void ek_x11_focus(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  x->XRaiseWindow(x->display, x->window);
  ek_x11_send_wm_message(x, x->atom.net_active_window, 1 /* from an application */, (long)x->time, 0);
}

// EWMH's _NET_WM_MOVERESIZE: the window manager moves the window until the button comes up. Our implicit grab from
// the press goes first, or the window manager can't take the pointer.
static bool ek_x11_drag(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  Window root_ret, child;
  int rx, ry, wx, wy;
  unsigned int mask;
  if (!x->XQueryPointer(x->display, x->root, &root_ret, &child, &rx, &ry, &wx, &wy, &mask) || !(mask & Button1Mask)) {
    return false;
  }
  x->XUngrabPointer(x->display, CurrentTime);
  XEvent ev = {0};
  ev.xclient.type = ClientMessage;
  ev.xclient.window = x->window;
  ev.xclient.message_type = x->atom.net_wm_moveresize;
  ev.xclient.format = 32;
  ev.xclient.data.l[0] = rx;
  ev.xclient.data.l[1] = ry;
  ev.xclient.data.l[2] = 8; // _NET_WM_MOVERESIZE_MOVE
  ev.xclient.data.l[3] = Button1;
  ev.xclient.data.l[4] = 1; // from a normal application
  x->XSendEvent(x->display, x->root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
  x->XFlush(x->display);
  x->drag_release = true;
  return true;
}

// The input shape (XFixes 2 over the Shape extension); None puts the whole window back.
static void ek_x11_set_input_region(ek_platform_t *p, const ek_window_rect_t *rects, u32 count) {
  ek_x11_t *x = p->x11;
  if (!x->xfixes && x->XFixesQueryExtension) {
    int event_base, error_base, major = 2, minor = 0;
    if (x->XFixesQueryExtension(x->display, &event_base, &error_base) &&
        x->XFixesQueryVersion(x->display, &major, &minor) && major >= 2) {
      x->xfixes = true;
    }
    x->XFixesQueryExtension = NULL; // asked once
  }
  if (!x->xfixes) {
    if (count) EK_LOG(EK_LOG_WARN, "x11", "no XFixes 2 (libXfixes.so.3): the whole window keeps the mouse");
    return;
  }
  if (!count) {
    x->XFixesSetWindowShapeRegion(x->display, x->window, EK_X11_SHAPE_INPUT, 0, 0, None);
    x->XFlush(x->display);
    return;
  }
  XRectangle xr[EK_INPUT_REGION_MAX];
  int n = 0;
  for (u32 i = 0; i < count; i++) {
    if (!rects[i].width || !rects[i].height) continue;
    xr[n++] = (XRectangle){ .x = (short)EK_CLAMP(rects[i].x, -32768, 32767), .y = (short)EK_CLAMP(rects[i].y, -32768, 32767),
                            .width = (unsigned short)EK_MIN(rects[i].width, 65535u),
                            .height = (unsigned short)EK_MIN(rects[i].height, 65535u) };
  }
  XserverRegion region = x->XFixesCreateRegion(x->display, xr, n);
  x->XFixesSetWindowShapeRegion(x->display, x->window, EK_X11_SHAPE_INPUT, 0, 0, region);
  x->XFixesDestroyRegion(x->display, region);
  x->XFlush(x->display);
}

// ---------------------------------------------------------------------------
// Monitors

// The work area of the current desktop (one rectangle for all monitors, as
// EWMH has it); false without one.
static bool ek_x11_workarea(ek_x11_t *x, ek_x11_rect_t *out) {
  Atom type = None;
  int format = 0;
  unsigned long count = 0, after = 0;
  unsigned char *data = NULL;
  long desktop = 0;
  if (x->XGetWindowProperty(x->display, x->root, x->atom.net_current_desktop, 0, 1, False, XA_CARDINAL, &type, &format,
                            &count, &after, &data) == Success && data) {
    if (count == 1) desktop = *(const long *)(void *)data;
    x->XFree(data);
  }
  bool ok = false;
  if (x->XGetWindowProperty(x->display, x->root, x->atom.net_workarea, 0, 1024, False, XA_CARDINAL, &type, &format,
                            &count, &after, &data) == Success && data) {
    const long *v = (const long *)(void *)data;
    if ((unsigned long)(desktop + 1) * 4u <= count) {
      *out = (ek_x11_rect_t){ (s32)v[desktop * 4], (s32)v[desktop * 4 + 1], (u32)v[desktop * 4 + 2], (u32)v[desktop * 4 + 3] };
      ok = out->width && out->height;
    }
    x->XFree(data);
  }
  return ok;
}

// A monitor's refresh rate: its first output's CRTC mode.
static f32 ek_x11_refresh(ek_x11_t *x, XRRScreenResources *res, RROutput output) {
  if (!res) return 0.0f;
  XRROutputInfo *info = x->XRRGetOutputInfo(x->display, res, output);
  if (!info) return 0.0f;
  f32 hz = 0.0f;
  if (info->crtc) {
    XRRCrtcInfo *crtc = x->XRRGetCrtcInfo(x->display, res, info->crtc);
    if (crtc) {
      for (int m = 0; m < res->nmode; m++) {
        const XRRModeInfo *mode = &res->modes[m];
        if (mode->id != crtc->mode || !mode->hTotal || !mode->vTotal) continue;
        f64 v = (f64)mode->vTotal;
        if (mode->modeFlags & RR_DoubleScan) v *= 2.0;
        if (mode->modeFlags & RR_Interlace) v /= 2.0;
        hz = (f32)((f64)mode->dotClock / ((f64)mode->hTotal * v));
      }
      x->XRRFreeCrtcInfo(crtc);
    }
  }
  x->XRRFreeOutputInfo(info);
  return hz;
}

static u32 ek_x11_monitors(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]) {
  ek_x11_t *x = p->x11;
  ek_x11_rect_t work = {0};
  bool have_work = ek_x11_workarea(x, &work);
  u32 n = 0;
  int count = 0;
  XRRMonitorInfo *mons = x->rr_event_base >= 0 ? x->XRRGetMonitors(x->display, x->root, True, &count) : NULL;
  if (mons) {
    XRRScreenResources *res = x->XRRGetScreenResourcesCurrent(x->display, x->root);
    for (int i = 0; i < count && n < EK_MONITOR_MAX; i++) {
      const XRRMonitorInfo *m = &mons[i];
      ek_monitor_t *o = &out[n++];
      *o = (ek_monitor_t){ .x = m->x, .y = m->y, .width = (u32)EK_MAX(m->width, 0), .height = (u32)EK_MAX(m->height, 0),
                           .scale = p->window.scale, .primary = m->primary != 0 };
      c8 *name = m->name ? x->XGetAtomName(x->display, m->name) : NULL;
      if (name) {
        u32 len = 0;
        while (name[len] && len + 1 < sizeof(o->name)) o->name[len] = name[len], len++;
        x->XFree(name);
      }
      if (m->noutput > 0) o->refresh = ek_x11_refresh(x, res, m->outputs[0]);
      // The desktop's work area, cut to this monitor.
      s32 x0 = o->x, y0 = o->y, x1 = o->x + (s32)o->width, y1 = o->y + (s32)o->height;
      if (have_work) {
        x0 = EK_MAX(x0, work.x);
        y0 = EK_MAX(y0, work.y);
        x1 = EK_MIN(x1, work.x + (s32)work.width);
        y1 = EK_MIN(y1, work.y + (s32)work.height);
      }
      if (x1 <= x0 || y1 <= y0) { // the work area misses it: the whole monitor
        x0 = o->x, y0 = o->y, x1 = o->x + (s32)o->width, y1 = o->y + (s32)o->height;
      }
      o->work_x = x0;
      o->work_y = y0;
      o->work_width = (u32)(x1 - x0);
      o->work_height = (u32)(y1 - y0);
    }
    if (res) x->XRRFreeScreenResources(res);
    x->XRRFreeMonitors(mons);
  }
  if (!n) { // no RandR 1.5: the screen as one monitor
    u32 w = (u32)DisplayWidth(x->display, x->screen), h = (u32)DisplayHeight(x->display, x->screen);
    out[n++] = (ek_monitor_t){ .name = "screen", .width = w, .height = h, .work_width = w, .work_height = h,
                               .scale = p->window.scale, .primary = true };
    if (have_work) {
      out[0].work_x = work.x;
      out[0].work_y = work.y;
      out[0].work_width = work.width;
      out[0].work_height = work.height;
    }
  }
  return n;
}

static u32 ek_x11_window_monitor(ek_platform_t *p) {
  ek_monitor_t mons[EK_MONITOR_MAX];
  u32 n = ek_x11_monitors(p, mons);
  s32 wx = 0, wy = 0;
  ek_x11_position(p, &wx, &wy);
  s64 best_area = -1;
  u32 best = 0;
  for (u32 i = 0; i < n; i++) {
    s64 ox = EK_MIN((s64)wx + p->window.width, (s64)mons[i].x + mons[i].width) - EK_MAX((s64)wx, (s64)mons[i].x);
    s64 oy = EK_MIN((s64)wy + p->window.height, (s64)mons[i].y + mons[i].height) - EK_MAX((s64)wy, (s64)mons[i].y);
    s64 area = ox > 0 && oy > 0 ? ox * oy : 0;
    if (area > best_area) {
      best_area = area;
      best = i;
    }
  }
  return best;
}

// ---------------------------------------------------------------------------
// Waiting, key labels, text input

static bool ek_x11_wait(ek_platform_t *p, u64 timeout_ns) {
  ek_x11_t *x = p->x11;
  if (x->XPending(x->display) > 0) return true; // already read off the socket
  if (x->drop_started_ns) timeout_ns = EK_MIN(timeout_ns, EK_X11_DROP_RETRY_NS); // a drop to ask for again
  struct pollfd fd = { .fd = ConnectionNumber(x->display), .events = POLLIN };
  int ms = (int)EK_MIN(timeout_ns / 1000000u, (u64)INT_MAX);
  return poll(&fd, 1, ms) > 0;
}

// dead_grave (0xFE50) to dead_cedilla: the accent each puts on the next letter.
static const u16 ek_x11_dead_keys[] = { '`', 0xB4, '^', '~', 0xAF, 0x2D8, 0x2D9, 0xA8, 0x2DA, 0x2DD, 0x2C7, 0xB8 };

static u32 ek_x11_key_codepoint(ek_platform_t *p, ek_key_t key) {
  ek_x11_t *x = p->x11;
  // Our keys are evdev codes (X keycodes - 8): find the code for key.
  u32 code = 0;
  while (code < 256u && ek_linux_key_from_evdev(code) != key) code++;
  if (code + 8u > 255u) return 0;
  XkbStateRec state = {0};
  x->XkbGetState(x->display, XkbUseCoreKbd, &state);
  KeySym sym = x->XkbKeycodeToKeysym(x->display, (KeyCode)(code + 8u), state.group, 0);
  if (sym == NoSymbol) return 0;
  // Dead keys type nothing alone; label them with their accent.
  if (sym >= 0xFE50 && sym < 0xFE50 + EK_ARRAY_COUNT(ek_x11_dead_keys)) return ek_x11_dead_keys[sym - 0xFE50];
  if (x->xkb_keysym_to_utf32) return x->xkb_keysym_to_utf32((u32)sym);
  if ((sym >= 0x20 && sym <= 0x7E) || (sym >= 0xA0 && sym <= 0xFF)) return (u32)sym; // Latin-1 keysyms are codepoints
  if ((sym & 0xFF000000ul) == 0x01000000ul) return (u32)(sym & 0x00FFFFFFul);   // Unicode keysyms
  return 0;
}

static void ek_x11_text_input(ek_platform_t *p, bool on, s32 rx, s32 ry, u32 width, u32 height) {
  ek_x11_t *x = p->x11;
  (void)width;
  x->text_off = !on;
  if (!x->ic) return;
  if (on && p->window.focused) {
    x->XSetICFocus(x->ic);
    // Where the IME should show its window: below the field (styles that
    // take a spot use it; ours, root-window preedit, may not).
    XPoint spot = { (short)EK_CLAMP(rx, -32768, 32767), (short)EK_CLAMP(ry + (s32)height, -32768, 32767) };
    XVaNestedList list = x->XVaCreateNestedList(0, XNSpotLocation, &spot, NULL);
    if (list) {
      x->XSetICValues(x->ic, XNPreeditAttributes, list, NULL);
      x->XFree(list);
    }
  } else if (!on) {
    x->XUnsetICFocus(x->ic);
  }
}

// A key press or release. state: it changes what is held (and makes an event); text: the input method's text for it.
static void ek_x11_key_event(ek_platform_t *p, ek_x11_t *x, XKeyEvent *ev, bool state, bool text) {
  x->time = ev->time;
  unsigned int kc = ev->keycode & 0xFFu;
  ek_key_t key = ek_x11_key(kc);
  if (ev->type == KeyPress) {
    if (state) {
      bool repeat = x->key_held[kc];
      x->key_held[kc] = true;
      if (key != EK_KEY_UNKNOWN) {
        ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_KEY_DOWN, .key = { .key = key, .mods = ek_x11_mods(ev->state), .repeat = repeat } });
      }
    }
    if (text && x->ic && !x->text_off) ek_x11_push_text(p, x, ev);
  } else if (state && x->key_held[kc]) {
    x->key_held[kc] = false;
    if (key != EK_KEY_UNKNOWN) {
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_KEY_UP, .key = { .key = key, .mods = ek_x11_mods(ev->state) } });
    }
  }
}

static void ek_x11_handle_event(ek_platform_t *p, ek_x11_t *x, XEvent *ev) {
  switch (ev->type) {
    case ClientMessage:
      if (ev->xclient.message_type != x->atom.xdnd_enter && ev->xclient.message_type != x->atom.xdnd_position &&
          ev->xclient.message_type != x->atom.xdnd_drop && ev->xclient.message_type != x->atom.xdnd_leave) {
        if ((Atom)ev->xclient.data.l[0] == x->atom.wm_delete_window) {
          ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
        }
      } else {
        ek_x11_xdnd(p, x, &ev->xclient);
      }
      break;

    case SelectionNotify:
      if (ev->xselection.selection == x->atom.xdnd_selection) ek_x11_xdnd_data(p, x, &ev->xselection);
      break;

    case ConfigureNotify: {
      u32 w = (u32)EK_MAX(ev->xconfigure.width, 0);
      u32 h = (u32)EK_MAX(ev->xconfigure.height, 0);
      if (w != p->window.width || h != p->window.height) {
        p->window.width = w;
        p->window.height = h;
        ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_WINDOW_RESIZED, .resize = { w, h } });
      }
    } break;

    case MapNotify:
    case UnmapNotify:
      ek_x11_read_state(p, x);
      break;

    case PropertyNotify:
      x->time = ev->xproperty.time;
      if (ev->xproperty.window == x->root && ev->xproperty.atom == x->atom.resource_manager) {
        f32 scale = ek_x11_read_scale(x);
        if (scale != p->window.scale) {
          p->window.scale = scale;
          ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = scale });
        }
      } else if (ev->xproperty.window == x->window &&
                 (ev->xproperty.atom == x->atom.net_wm_state || ev->xproperty.atom == x->atom.wm_state)) {
        ek_x11_read_state(p, x);
      }
      break;

    case FocusIn:
      // Grab notifications (a WM shortcut grabbing the keyboard) are not real focus changes.
      if (ev->xfocus.mode == NotifyGrab || ev->xfocus.mode == NotifyUngrab) break;
      if (x->ic && !x->text_off) x->XSetICFocus(x->ic);
      if (x->drop_started_ns) ek_x11_drop_request(x); // a refused drop may go through now
      p->window.focused = true;
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_FOCUS_GAINED });
      break;

    case FocusOut:
      if (ev->xfocus.mode == NotifyGrab || ev->xfocus.mode == NotifyUngrab) break;
      if (x->ic) x->XUnsetICFocus(x->ic);
      EK_MEM_ZERO(x->key_copies, sizeof(x->key_copies)); // copies due now may never come
      // Releases while unfocused never reach us; let go of everything now.
      for (u32 kc = 0; kc < EK_ARRAY_COUNT(x->key_held); kc++) {
        if (!x->key_held[kc]) continue;
        x->key_held[kc] = false;
        ek_key_t key = ek_x11_key(kc);
        if (key != EK_KEY_UNKNOWN) {
          ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_KEY_UP, .key.key = key });
        }
      }
      p->window.focused = false;
      ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_FOCUS_LOST });
      break;

    case ButtonPress:
      x->time = ev->xbutton.time;
      // X11 reports wheel notches as presses of buttons 4-7.
      switch (ev->xbutton.button) {
        case Button4: ek_x11_push_wheel(p, 0.0f, 1.0f); break;
        case Button5: ek_x11_push_wheel(p, 0.0f, -1.0f); break;
        case 6:       ek_x11_push_wheel(p, -1.0f, 0.0f); break;
        case 7:       ek_x11_push_wheel(p, 1.0f, 0.0f); break;
        default:      ek_x11_push_button(p, EK_EVENT_MOUSE_DOWN, &ev->xbutton); break;
      }
      break;

    case ButtonRelease:
      x->time = ev->xbutton.time;
      ek_x11_push_button(p, EK_EVENT_MOUSE_UP, &ev->xbutton);
      break;

    case MotionNotify: {
      x->time = ev->xmotion.time;
      // In relative mode raw events carry the motion and the position stays put.
      if (x->grabbed && x->xi_opcode) break;
      f32 mx = (f32)ev->xmotion.x;
      f32 my = (f32)ev->xmotion.y;
      f32 dx = x->mouse_known ? mx - x->mouse_x : 0.0f;
      f32 dy = x->mouse_known ? my - x->mouse_y : 0.0f;
      x->mouse_x = mx;
      x->mouse_y = my;
      x->mouse_known = true;
      ek_event_push(&p->events, (ek_event_t){
        .type = EK_EVENT_MOUSE_MOVED,
        .mouse = { .x = mx, .y = my, .dx = dx, .dy = dy },
      });
    } break;

    case EnterNotify:
    case LeaveNotify: {
      // Crossings caused by grabs are not the pointer entering or leaving.
      if (ev->xcrossing.mode != NotifyNormal) break;
      x->time = ev->xcrossing.time;
      bool inside = ev->type == EnterNotify;
      if (inside) {
        x->mouse_x = (f32)ev->xcrossing.x;
        x->mouse_y = (f32)ev->xcrossing.y;
        x->mouse_known = true;
      }
      p->window.mouse_inside = inside;
      ek_event_push(&p->events, (ek_event_t){
        .type = inside ? EK_EVENT_MOUSE_ENTERED : EK_EVENT_MOUSE_LEFT,
        .mouse = { .x = (f32)ev->xcrossing.x, .y = (f32)ev->xcrossing.y },
      });
    } break;

    case SelectionRequest:
      ek_x11_answer_selection(p, x, &ev->xselectionrequest);
      break;

    case SelectionClear:
      if (ev->xselectionclear.selection == x->atom.clipboard) {
        ek_arena_clear(p->clipboard);
        p->clipboard_text = (sp_str_t){0};
      }
      break;

    case GenericEvent:
      if (x->xi_opcode && ev->xcookie.extension == x->xi_opcode && x->XGetEventData(x->display, &ev->xcookie)) {
        ek_x11_raw_motion(p, x, &ev->xcookie);
        x->XFreeEventData(x->display, &ev->xcookie);
      }
      break;

    default:
      if (x->rr_event_base >= 0 && (ev->type == x->rr_event_base + RRScreenChangeNotify ||
                                    ev->type == x->rr_event_base + RRNotify)) {
        ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
      }
      break;
  }
}

static void ek_x11_poll(ek_platform_t *p) {
  ek_x11_t *x = p->x11;
  if (x->drag_release) {
    x->drag_release = false;
    ek_event_push(&p->events, (ek_event_t){ .type = EK_EVENT_MOUSE_UP,
                                            .mouse = { .x = x->mouse_x, .y = x->mouse_y, .button = EK_MOUSE_LEFT } });
  }
  while (x->XPending(x->display) > 0) {
    XEvent ev;
    x->XNextEvent(x->display, &ev);
    // The input method sees every event first and swallows the keystrokes
    // that compose a character; it hands back the result as text later.
    // With text input off, keys skip it (each would be a round trip).
    bool is_key = ev.type == KeyPress || ev.type == KeyRelease;
    unsigned int kc = is_key ? ev.xkey.keycode & 0xFFu : 0u; // some input methods clear it
    bool filtered = !x->text_off && x->XFilterEvent(&ev, None);
    if (!is_key) {
      if (!filtered) ek_x11_handle_event(p, x, &ev);
      continue;
    }
    // A key it filters still counts now: it hands the key back (fcitx and IBus over XIM do) only after a round trip
    // to its process, a frame later or more, and that copy then gives only its text.
    ev.xkey.keycode = kc;
    u32 kind = ev.type == KeyPress ? 0u : 1u;
    if (filtered) {
      if (x->key_copies[kc][kind] < 255u) x->key_copies[kc][kind]++;
      x->key_copy_time[kc][kind] = ev.xkey.time;
      ek_x11_key_event(p, x, &ev.xkey, true, false);
    } else if (x->key_copies[kc][kind] && (long)(ev.xkey.time - x->key_copy_time[kc][kind]) <= 0) {
      x->key_copies[kc][kind]--;
      ek_x11_key_event(p, x, &ev.xkey, false, true);
    } else {
      ek_x11_key_event(p, x, &ev.xkey, true, true);
    }
  }
  if (x->drop_started_ns && x->drop_retry_ns && ek_platform_time_ns() >= x->drop_retry_ns) {
    x->drop_retry_ns = 0; // set again if this one is refused too
    ek_x11_drop_request(x);
  }
  ek_x11_update_grab(p, x); // follows focus, and retries a refused grab
}

const ek_linux_wsi_t ek_linux_x11 = {
  .name = "x11",
  .kind = EK_NATIVE_WINDOW_X11,
  .caps = EK_WINDOW_CAP_POSITION | EK_WINDOW_CAP_UNDECORATED | EK_WINDOW_CAP_TRANSPARENT | EK_WINDOW_CAP_ALWAYS_ON_TOP |
          EK_WINDOW_CAP_HIDDEN | EK_WINDOW_CAP_OPACITY | EK_WINDOW_CAP_ICON | EK_WINDOW_CAP_DRAG |
          EK_WINDOW_CAP_INPUT_REGION,
  .open = ek_x11_open,
  .close = ek_x11_close,
  .poll = ek_x11_poll,
  .native_window = ek_x11_native_window,
  .describe = ek_x11_describe,
  .set_title = ek_x11_set_title,
  .set_size = ek_x11_set_size,
  .set_size_limits = ek_x11_set_size_limits,
  .set_mode = ek_x11_set_mode,
  .maximize = ek_x11_maximize,
  .minimize = ek_x11_minimize,
  .restore = ek_x11_restore,
  .set_cursor = ek_x11_set_cursor,
  .show_cursor = ek_x11_show_cursor,
  .set_relative_mouse = ek_x11_set_relative_mouse,
  .clipboard_own = ek_x11_clipboard_own,
  .clipboard_get = ek_x11_clipboard_get,
  .position = ek_x11_position,
  .set_position = ek_x11_set_position,
  .set_icon = ek_x11_set_icon,
  .set_opacity = ek_x11_set_opacity,
  .focus = ek_x11_focus,
  .drag = ek_x11_drag,
  .set_input_region = ek_x11_set_input_region,
  .monitors = ek_x11_monitors,
  .window_monitor = ek_x11_window_monitor,
  .wait = ek_x11_wait,
  .key_codepoint = ek_x11_key_codepoint,
  .text_input = ek_x11_text_input,
};
