// Windows: the window, input, cursor and clipboard. One window per process,
// pumped on lane 0 in ek_platform_poll_events.
//
// Known limit: moving or resizing a window runs a modal loop inside
// DefWindowProc, so frames stop while the user drags (the plan's follow-up is a
// window thread of its own).

#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#define EK_WIN32_CLASS L"ek_window"
#define EK_WIN32_MAX_SIDE 32767u
#define EK_WIN32_CLIPBOARD_TIMEOUT_NS 1000000000ull

// Scancode keys: the low byte of the scancode, | 0x100 for E0-prefixed keys.
#define EK_WIN32_SCANCODES 512u

struct ek_win32_window {
  HINSTANCE instance;
  HWND hwnd;
  DWORD style, ex_style; // the windowed style; fullscreen swaps in WS_POPUP
  bool resizable, undecorated;
  u32 min_width, min_height, max_width, max_height; // client pixels; 0: no limit
  u32 dpi;

  bool fullscreen;
  WINDOWPLACEMENT windowed_placement; // to come back from fullscreen

  HCURSOR cursors[EK_CURSOR_COUNT];
  ek_cursor_t cursor;
  bool cursor_hidden;
  bool relative;  // requested
  bool raw;       // relative mode active: raw input registered, cursor clipped and hidden
  bool tracking;  // TrackMouseEvent asked for WM_MOUSELEAVE
  u32 buttons;    // held mouse buttons, for capture
  f32 mouse_x, mouse_y;
  s32 raw_last_x, raw_last_y; // for devices that report absolute motion (remote desktop, VMs)
  bool raw_last_known;

  bool key_held[EK_WIN32_SCANCODES];
  wchar_t high_surrogate;
  bool text_off;  // ek_platform_text_input_stop: no IME, no TEXT events
  HICON icon;     // ours (ek_platform_window_set_icon), destroyed when replaced

  // Windows calls the window procedure synchronously from inside our own
  // requests too (SetWindowPos sends WM_SIZE before it returns), not only
  // while we pump. Events wait here until the next poll hands them over, so
  // none get cleared with the previous frame's.
  ek_event_queue_t pending;
};

// ---------------------------------------------------------------------------
// Keys, by scancode: physical positions, whatever the layout.
static const ek_key_t ek_win32_keys[EK_WIN32_SCANCODES] = {
  [0x001] = EK_KEY_ESCAPE,
  [0x002] = EK_KEY_1, [0x003] = EK_KEY_2, [0x004] = EK_KEY_3, [0x005] = EK_KEY_4, [0x006] = EK_KEY_5,
  [0x007] = EK_KEY_6, [0x008] = EK_KEY_7, [0x009] = EK_KEY_8, [0x00A] = EK_KEY_9, [0x00B] = EK_KEY_0,
  [0x00C] = EK_KEY_MINUS, [0x00D] = EK_KEY_EQUAL, [0x00E] = EK_KEY_BACKSPACE, [0x00F] = EK_KEY_TAB,
  [0x010] = EK_KEY_Q, [0x011] = EK_KEY_W, [0x012] = EK_KEY_E, [0x013] = EK_KEY_R, [0x014] = EK_KEY_T,
  [0x015] = EK_KEY_Y, [0x016] = EK_KEY_U, [0x017] = EK_KEY_I, [0x018] = EK_KEY_O, [0x019] = EK_KEY_P,
  [0x01A] = EK_KEY_LEFT_BRACKET, [0x01B] = EK_KEY_RIGHT_BRACKET, [0x01C] = EK_KEY_ENTER,
  [0x01D] = EK_KEY_LEFT_CTRL,
  [0x01E] = EK_KEY_A, [0x01F] = EK_KEY_S, [0x020] = EK_KEY_D, [0x021] = EK_KEY_F, [0x022] = EK_KEY_G,
  [0x023] = EK_KEY_H, [0x024] = EK_KEY_J, [0x025] = EK_KEY_K, [0x026] = EK_KEY_L,
  [0x027] = EK_KEY_SEMICOLON, [0x028] = EK_KEY_APOSTROPHE, [0x029] = EK_KEY_GRAVE,
  [0x02A] = EK_KEY_LEFT_SHIFT, [0x02B] = EK_KEY_BACKSLASH,
  [0x02C] = EK_KEY_Z, [0x02D] = EK_KEY_X, [0x02E] = EK_KEY_C, [0x02F] = EK_KEY_V, [0x030] = EK_KEY_B,
  [0x031] = EK_KEY_N, [0x032] = EK_KEY_M,
  [0x033] = EK_KEY_COMMA, [0x034] = EK_KEY_PERIOD, [0x035] = EK_KEY_SLASH, [0x036] = EK_KEY_RIGHT_SHIFT,
  [0x037] = EK_KEY_KP_MULTIPLY, [0x038] = EK_KEY_LEFT_ALT, [0x039] = EK_KEY_SPACE, [0x03A] = EK_KEY_CAPS_LOCK,
  [0x03B] = EK_KEY_F1, [0x03C] = EK_KEY_F2, [0x03D] = EK_KEY_F3, [0x03E] = EK_KEY_F4, [0x03F] = EK_KEY_F5,
  [0x040] = EK_KEY_F6, [0x041] = EK_KEY_F7, [0x042] = EK_KEY_F8, [0x043] = EK_KEY_F9, [0x044] = EK_KEY_F10,
  [0x045] = EK_KEY_PAUSE, [0x046] = EK_KEY_SCROLL_LOCK,
  [0x047] = EK_KEY_KP_7, [0x048] = EK_KEY_KP_8, [0x049] = EK_KEY_KP_9, [0x04A] = EK_KEY_KP_SUBTRACT,
  [0x04B] = EK_KEY_KP_4, [0x04C] = EK_KEY_KP_5, [0x04D] = EK_KEY_KP_6, [0x04E] = EK_KEY_KP_ADD,
  [0x04F] = EK_KEY_KP_1, [0x050] = EK_KEY_KP_2, [0x051] = EK_KEY_KP_3, [0x052] = EK_KEY_KP_0,
  [0x053] = EK_KEY_KP_DECIMAL, [0x056] = EK_KEY_NON_US_BACKSLASH, [0x057] = EK_KEY_F11, [0x058] = EK_KEY_F12,
  [0x059] = EK_KEY_KP_EQUAL,
  [0x11C] = EK_KEY_KP_ENTER, [0x11D] = EK_KEY_RIGHT_CTRL, [0x135] = EK_KEY_KP_DIVIDE,
  [0x137] = EK_KEY_PRINT_SCREEN, [0x138] = EK_KEY_RIGHT_ALT, [0x145] = EK_KEY_NUM_LOCK, [0x146] = EK_KEY_PAUSE,
  [0x147] = EK_KEY_HOME, [0x148] = EK_KEY_UP, [0x149] = EK_KEY_PAGE_UP, [0x14B] = EK_KEY_LEFT,
  [0x14D] = EK_KEY_RIGHT, [0x14F] = EK_KEY_END, [0x150] = EK_KEY_DOWN, [0x151] = EK_KEY_PAGE_DOWN,
  [0x152] = EK_KEY_INSERT, [0x153] = EK_KEY_DELETE,
  [0x15B] = EK_KEY_LEFT_SUPER, [0x15C] = EK_KEY_RIGHT_SUPER, [0x15D] = EK_KEY_MENU,
};

// System cursors by their resource IDs (IDC_* in winuser.h; spelled out
// because SDKs disagree on whether IDC_* follow UNICODE).
static const WORD ek_win32_cursor_ids[EK_CURSOR_COUNT] = {
  [EK_CURSOR_ARROW]       = 32512, // IDC_ARROW
  [EK_CURSOR_TEXT]        = 32513, // IDC_IBEAM
  [EK_CURSOR_CROSSHAIR]   = 32515, // IDC_CROSS
  [EK_CURSOR_HAND]        = 32649, // IDC_HAND
  [EK_CURSOR_RESIZE_EW]   = 32644, // IDC_SIZEWE
  [EK_CURSOR_RESIZE_NS]   = 32645, // IDC_SIZENS
  [EK_CURSOR_RESIZE_NWSE] = 32642, // IDC_SIZENWSE
  [EK_CURSOR_RESIZE_NESW] = 32643, // IDC_SIZENESW
  [EK_CURSOR_RESIZE_ALL]  = 32646, // IDC_SIZEALL
  [EK_CURSOR_NOT_ALLOWED] = 32648, // IDC_NO
  [EK_CURSOR_WAIT]        = 32514, // IDC_WAIT
};
#define EK_WIN32_IDI_APPLICATION 32512

static bool ek_win32_down(int vk) {
  return (GetKeyState(vk) & 0x8000) != 0;
}

// Modifiers as Windows sees them while this message is handled.
static u32 ek_win32_mods(void) {
  u32 mods = 0;
  if (ek_win32_down(VK_SHIFT)) mods |= EK_MOD_SHIFT;
  if (ek_win32_down(VK_CONTROL)) mods |= EK_MOD_CTRL;
  if (ek_win32_down(VK_MENU)) mods |= EK_MOD_ALT;
  if (ek_win32_down(VK_LWIN) || ek_win32_down(VK_RWIN)) mods |= EK_MOD_SUPER;
  if (GetKeyState(VK_CAPITAL) & 1) mods |= EK_MOD_CAPS_LOCK;
  if (GetKeyState(VK_NUMLOCK) & 1) mods |= EK_MOD_NUM_LOCK;
  return mods;
}

static u32 ek_win32_scaled(u32 logical, f32 scale) {
  return logical ? (u32)((f32)logical * scale + 0.5f) : 0;
}

// The outer window size for a client size, at the window's DPI.
static SIZE ek_win32_outer_size(DWORD style, DWORD ex_style, u32 width, u32 height, u32 dpi) {
  RECT r = { 0, 0, (LONG)width, (LONG)height };
  AdjustWindowRectExForDpi(&r, style, FALSE, ex_style, dpi);
  return (SIZE){ r.right - r.left, r.bottom - r.top };
}

static void ek_win32_set_state(ek_platform_t *p, bool minimized, bool maximized, bool fullscreen) {
  if (minimized == p->window.minimized && maximized == p->window.maximized && fullscreen == p->window.fullscreen) return;
  p->window.minimized = minimized;
  p->window.maximized = maximized;
  p->window.fullscreen = fullscreen;
  ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_WINDOW_STATE_CHANGED });
}

// ---------------------------------------------------------------------------
// Cursor and relative mode

static void ek_win32_apply_cursor(ek_win32_window_t *w) {
  if (w->cursor_hidden || w->raw) {
    SetCursor(NULL);
    return;
  }
  if (!w->cursors[w->cursor]) w->cursors[w->cursor] = LoadCursorW(NULL, MAKEINTRESOURCEW(ek_win32_cursor_ids[w->cursor]));
  SetCursor(w->cursors[w->cursor]);
}

static bool ek_win32_cursor_in_client(ek_win32_window_t *w) {
  POINT pt;
  if (!GetCursorPos(&pt) || WindowFromPoint(pt) != w->hwnd) return false;
  RECT client;
  GetClientRect(w->hwnd, &client);
  ScreenToClient(w->hwnd, &pt);
  return PtInRect(&client, pt) != 0;
}

static void ek_win32_clip_to_client(ek_win32_window_t *w) {
  RECT r;
  GetClientRect(w->hwnd, &r);
  MapWindowPoints(w->hwnd, NULL, (POINT *)&r, 2);
  ClipCursor(&r);
}

// Relative mode holds only while focused, so the user can always leave the
// window with the keyboard (Alt+Tab).
static void ek_win32_update_relative(ek_platform_t *p, ek_win32_window_t *w) {
  bool want = w->relative && p->window.focused && !p->window.minimized;
  if (want == w->raw) return;

  RAWINPUTDEVICE device = { .usUsagePage = 0x01, .usUsage = 0x02 }; // generic desktop, mouse
  if (want) {
    device.hwndTarget = w->hwnd;
    if (!RegisterRawInputDevices(&device, 1, sizeof(device))) {
      EK_LOG(EK_LOG_WARN, "win32", "could not register for raw mouse input (error {}); relative mode is off",
             sp_fmt_uint(GetLastError()));
      w->relative = false;
      return;
    }
    w->raw = true;
    w->raw_last_known = false;
    ek_win32_clip_to_client(w);
  } else {
    device.dwFlags = RIDEV_REMOVE;
    RegisterRawInputDevices(&device, 1, sizeof(device));
    ClipCursor(NULL);
    w->raw = false;
  }
  if (ek_win32_cursor_in_client(w)) ek_win32_apply_cursor(w);
}

static void ek_win32_raw_input(ek_platform_t *p, ek_win32_window_t *w, HRAWINPUT handle) {
  RAWINPUT input;
  UINT size = sizeof(input);
  if (GetRawInputData(handle, RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return;
  if (input.header.dwType != RIM_TYPEMOUSE || !w->raw) return;

  const RAWMOUSE *m = &input.data.mouse;
  f32 dx, dy;
  if (m->usFlags & MOUSE_MOVE_ABSOLUTE) {
    // Absolute devices report 0..65535 across the (virtual) desktop.
    bool virt = (m->usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
    s32 width = GetSystemMetrics(virt ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
    s32 height = GetSystemMetrics(virt ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
    s32 x = (s32)((f32)m->lLastX / 65535.0f * (f32)width);
    s32 y = (s32)((f32)m->lLastY / 65535.0f * (f32)height);
    dx = w->raw_last_known ? (f32)(x - w->raw_last_x) : 0.0f;
    dy = w->raw_last_known ? (f32)(y - w->raw_last_y) : 0.0f;
    w->raw_last_x = x;
    w->raw_last_y = y;
    w->raw_last_known = true;
  } else {
    dx = (f32)m->lLastX;
    dy = (f32)m->lLastY;
  }
  if (dx == 0.0f && dy == 0.0f) return;
  ek_event_push(&p->win->pending, (ek_event_t){
    .type = EK_EVENT_MOUSE_MOVED,
    .mouse = { .x = w->mouse_x, .y = w->mouse_y, .dx = dx, .dy = dy },
  });
}

// ---------------------------------------------------------------------------
// Keys and text

static void ek_win32_key_event(ek_platform_t *p, ek_win32_window_t *w, ek_key_t key, u32 code, bool down,
                               bool repeat) {
  if (down) {
    w->key_held[code] = true;
  } else {
    if (!w->key_held[code]) return; // never saw it go down (pressed before we had focus)
    w->key_held[code] = false;
  }
  if (key == EK_KEY_UNKNOWN) return;

  // The state just before the event: a modifier's own press doesn't carry its
  // bit, its release does.
  u32 mods = ek_win32_mods();
  u32 own = 0;
  switch (key) {
    case EK_KEY_LEFT_SHIFT: case EK_KEY_RIGHT_SHIFT: own = EK_MOD_SHIFT; break;
    case EK_KEY_LEFT_CTRL: case EK_KEY_RIGHT_CTRL:   own = EK_MOD_CTRL; break;
    case EK_KEY_LEFT_ALT: case EK_KEY_RIGHT_ALT:     own = EK_MOD_ALT; break;
    case EK_KEY_LEFT_SUPER: case EK_KEY_RIGHT_SUPER: own = EK_MOD_SUPER; break;
    default: break;
  }
  if (own) {
    u32 other = 0;
    switch (key) {
      case EK_KEY_LEFT_SHIFT:  other = 0x036; break;
      case EK_KEY_RIGHT_SHIFT: other = 0x02A; break;
      case EK_KEY_LEFT_CTRL:   other = 0x11D; break;
      case EK_KEY_RIGHT_CTRL:  other = 0x01D; break;
      case EK_KEY_LEFT_ALT:    other = 0x138; break;
      case EK_KEY_RIGHT_ALT:   other = 0x038; break;
      case EK_KEY_LEFT_SUPER:  other = 0x15C; break;
      default:                 other = 0x15B; break;
    }
    if (down && !repeat && !w->key_held[other]) mods &= ~own;
    if (!down) mods |= own;
  }
  // A lock key's press has already flipped its toggle by now: flip it back.
  if (down && !repeat && key == EK_KEY_CAPS_LOCK) mods ^= EK_MOD_CAPS_LOCK;
  if (down && !repeat && key == EK_KEY_NUM_LOCK) mods ^= EK_MOD_NUM_LOCK;
  ek_event_push(&p->win->pending, (ek_event_t){
    .type = down ? EK_EVENT_KEY_DOWN : EK_EVENT_KEY_UP,
    .key = { .key = key, .mods = mods, .repeat = down && repeat },
  });
}

static void ek_win32_key_message(ek_platform_t *p, ek_win32_window_t *w, UINT msg, WPARAM wp, LPARAM lp) {
  bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
  UINT vk = (UINT)wp;
  u32 code = (u32)((lp >> 16) & 0xFF) | ((lp & (1 << 24)) ? 0x100u : 0u);
  if ((code & 0xFF) == 0) code = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC); // synthetic events carry no scancode
  code &= EK_WIN32_SCANCODES - 1;

  // AltGr arrives as a fake left Ctrl followed by right Alt at the same time:
  // drop the Ctrl.
  if (vk == VK_CONTROL && !(lp & (1 << 24))) {
    MSG next;
    DWORD time = (DWORD)GetMessageTime();
    if (PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE) &&
        (next.message == WM_KEYDOWN || next.message == WM_SYSKEYDOWN || next.message == WM_KEYUP ||
         next.message == WM_SYSKEYUP) &&
        next.wParam == VK_MENU && (next.lParam & (1 << 24)) && next.time == time) {
      return;
    }
  }

  // Keys whose scancode varies (Pause starts with Ctrl's; Wine and some
  // keyboards report others without the E0 prefix): the virtual key says.
  switch (vk) {
    case VK_PAUSE:    code = 0x146; break;
    case VK_SNAPSHOT: code = 0x137; break;
    case VK_NUMLOCK:  code = 0x145; break;
    case VK_APPS:     code = 0x15D; break;
    default: break;
  }
  ek_key_t key = ek_win32_keys[code];
  if (key == EK_KEY_UNKNOWN && down) {
    EK_LOG(EK_LOG_DEBUG, "win32", "unmapped key: scancode 0x{:x}, virtual key 0x{:x}", sp_fmt_uint(code), sp_fmt_uint(vk));
  }
  // Print Screen only sends a release: report a press first.
  if (key == EK_KEY_PRINT_SCREEN) {
    if (!down) {
      ek_win32_key_event(p, w, key, code, true, false);
      ek_win32_key_event(p, w, key, code, false, false);
    }
    return;
  }
  // With both Shifts held, releasing one sends no message: on a Shift release,
  // let go of whichever Shift Windows no longer reports down.
  if (!down && vk == VK_SHIFT) {
    if (w->key_held[0x02A] && !ek_win32_down(VK_LSHIFT)) ek_win32_key_event(p, w, EK_KEY_LEFT_SHIFT, 0x02A, false, false);
    if (w->key_held[0x036] && !ek_win32_down(VK_RSHIFT)) ek_win32_key_event(p, w, EK_KEY_RIGHT_SHIFT, 0x036, false, false);
    return;
  }
  bool repeat = down && (lp & (1 << 30)) != 0 && w->key_held[code];
  ek_win32_key_event(p, w, key, code, down, repeat);
}

static void ek_win32_push_text(ek_platform_t *p, u32 c) {
  if (c < 32 || (c >= 127 && c < 160)) return; // control characters
  if (p->win->text_off) return;
  ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_TEXT, .text.codepoint = c });
}

static void ek_win32_char(ek_platform_t *p, ek_win32_window_t *w, wchar_t unit) {
  if (unit >= 0xD800 && unit <= 0xDBFF) {
    w->high_surrogate = unit;
    return;
  }
  if (unit >= 0xDC00 && unit <= 0xDFFF) {
    if (w->high_surrogate) {
      u32 c = 0x10000u + (((u32)w->high_surrogate - 0xD800u) << 10) + ((u32)unit - 0xDC00u);
      ek_win32_push_text(p, c);
    }
    w->high_surrogate = 0;
    return;
  }
  w->high_surrogate = 0;
  ek_win32_push_text(p, unit);
}

static void ek_win32_release_all(ek_platform_t *p, ek_win32_window_t *w) {
  for (u32 code = 0; code < EK_WIN32_SCANCODES; code++) {
    if (!w->key_held[code]) continue;
    w->key_held[code] = false;
    ek_key_t key = ek_win32_keys[code];
    if (key != EK_KEY_UNKNOWN) ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_KEY_UP, .key.key = key });
  }
}

// ---------------------------------------------------------------------------
// Mouse

static void ek_win32_button(ek_platform_t *p, ek_win32_window_t *w, ek_mouse_button_t button, bool down, LPARAM lp) {
  u32 bit = 1u << button;
  if (down) {
    if (!w->buttons) SetCapture(w->hwnd); // keep getting the release outside the window
    w->buttons |= bit;
  } else {
    w->buttons &= ~bit;
    if (!w->buttons) ReleaseCapture();
  }
  f32 x = w->raw ? w->mouse_x : (f32)GET_X_LPARAM(lp);
  f32 y = w->raw ? w->mouse_y : (f32)GET_Y_LPARAM(lp);
  ek_event_push(&p->win->pending, (ek_event_t){
    .type = down ? EK_EVENT_MOUSE_DOWN : EK_EVENT_MOUSE_UP,
    .mouse = { .x = x, .y = y, .button = button, .mods = ek_win32_mods() },
  });
}

static void ek_win32_mouse_move(ek_platform_t *p, ek_win32_window_t *w, LPARAM lp) {
  f32 x = (f32)GET_X_LPARAM(lp);
  f32 y = (f32)GET_Y_LPARAM(lp);
  if (!w->tracking) {
    TRACKMOUSEEVENT track = { .cbSize = sizeof(track), .dwFlags = TME_LEAVE, .hwndTrack = w->hwnd };
    w->tracking = TrackMouseEvent(&track) != 0;
    p->window.mouse_inside = true;
    w->mouse_x = x;
    w->mouse_y = y;
    ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_MOUSE_ENTERED, .mouse = { .x = x, .y = y } });
    return;
  }
  if (w->raw) return; // raw input carries the motion; the position stays put
  f32 dx = x - w->mouse_x, dy = y - w->mouse_y;
  w->mouse_x = x;
  w->mouse_y = y;
  if (dx == 0.0f && dy == 0.0f) return;
  ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = x, .y = y, .dx = dx, .dy = dy } });
}

// ---------------------------------------------------------------------------
// Window procedure

static void ek_win32_pads_changed(ek_platform_t *p); // ek_platform_win32_pads.c
static void ek_win32_pads_poll(ek_platform_t *p);

static LRESULT CALLBACK ek_win32_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    const CREATESTRUCTW *create = (const CREATESTRUCTW *)lp;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
    return DefWindowProcW(hwnd, msg, wp, lp);
  }
  ek_platform_t *p = (ek_platform_t *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  ek_win32_window_t *w = p ? p->win : NULL;
  if (!w || !w->hwnd) return DefWindowProcW(hwnd, msg, wp, lp);

  switch (msg) {
    case WM_CLOSE:
      ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
      return 0; // the engine decides; ek_platform_window_close destroys it

    case WM_DEVICECHANGE: // something plugged in or out: maybe a pad
      ek_win32_pads_changed(p);
      return TRUE;

    case WM_DISPLAYCHANGE: // a monitor came, went or changed mode
      ek_event_push(&w->pending, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
      break;

    case WM_SETTINGCHANGE:
      if (wp == SPI_SETWORKAREA) ek_event_push(&w->pending, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
      break;

    case WM_DROPFILES: {
      HDROP drop = (HDROP)wp;
      POINT at = {0};
      DragQueryPoint(drop, &at);
      UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, NULL, 0);
      for (UINT i = 0; i < count; i++) {
        UINT len = DragQueryFileW(drop, i, NULL, 0);
        ek_temp_t temp = ek_temp_begin(p->arena);
        wchar_t *wide = ek_arena_push(p->arena, ((u64)len + 1) * sizeof(wchar_t), _Alignof(wchar_t));
        DragQueryFileW(drop, i, wide, len + 1);
        sp_str_t path = ek_win32_utf8(p->arena, wide, (int)len);
        u32 index = ek_event_push_string(&w->pending, path);
        if (index != UINT32_MAX) {
          ek_event_push(&w->pending, (ek_event_t){ .type = EK_EVENT_FILE_DROPPED,
                                                   .drop = { .x = (f32)at.x, .y = (f32)at.y, .path = index } });
        }
        ek_temp_end(temp);
      }
      DragFinish(drop);
      return 0;
    }

    case WM_ERASEBKGND:
      return 1; // the swapchain covers the client area: painting it would flicker

    case WM_SIZE: {
      // Minimizing keeps the size and the maximized flag it had.
      bool minimized = wp == SIZE_MINIMIZED;
      bool maximized = minimized ? p->window.maximized : wp == SIZE_MAXIMIZED;
      if (!minimized) {
        u32 width = LOWORD(lp), height = HIWORD(lp);
        if (width != p->window.width || height != p->window.height) {
          p->window.width = width;
          p->window.height = height;
          ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_WINDOW_RESIZED, .resize = { width, height } });
        }
      }
      ek_win32_set_state(p, minimized, maximized, w->fullscreen);
      if (w->raw) ek_win32_clip_to_client(w);
      ek_win32_update_relative(p, w);
      return 0;
    }

    case WM_MOVE:
      if (w->raw) ek_win32_clip_to_client(w);
      return 0;

    case WM_GETMINMAXINFO: {
      // Limits apply to resizable windows only, and never in fullscreen.
      if (!w->resizable || w->fullscreen) break;
      MINMAXINFO *info = (MINMAXINFO *)lp;
      if (w->min_width || w->min_height) {
        SIZE s = ek_win32_outer_size(w->style, w->ex_style, EK_MAX(w->min_width, 1u), EK_MAX(w->min_height, 1u), w->dpi);
        if (w->min_width) info->ptMinTrackSize.x = s.cx;
        if (w->min_height) info->ptMinTrackSize.y = s.cy;
      }
      if (w->max_width || w->max_height) {
        SIZE s = ek_win32_outer_size(w->style, w->ex_style, w->max_width ? w->max_width : EK_WIN32_MAX_SIDE,
                                     w->max_height ? w->max_height : EK_WIN32_MAX_SIDE, w->dpi);
        if (w->max_width) info->ptMaxTrackSize.x = s.cx;
        if (w->max_height) info->ptMaxTrackSize.y = s.cy;
      }
      return 0;
    }

    case WM_GETDPISCALEDSIZE: {
      // Moving to a monitor with another DPI keeps the client area's pixel
      // size (the platform contract); Windows would scale it.
      RECT client;
      GetClientRect(hwnd, &client);
      DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE), ex = (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE);
      SIZE s = ek_win32_outer_size(style, ex, (u32)client.right, (u32)client.bottom, (u32)wp);
      *(SIZE *)lp = s;
      return TRUE;
    }

    case WM_DPICHANGED: {
      w->dpi = HIWORD(wp);
      const RECT *r = (const RECT *)lp;
      SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      f32 scale = (f32)w->dpi / 96.0f;
      if (scale != p->window.scale) {
        p->window.scale = scale;
        ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = scale });
      }
      return 0;
    }

    case WM_SETFOCUS:
      p->window.focused = true;
      ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_FOCUS_GAINED });
      ek_win32_update_relative(p, w);
      return 0;

    case WM_KILLFOCUS:
      // Releases while unfocused never reach us; let go of everything now.
      ek_win32_release_all(p, w);
      p->window.focused = false;
      ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_FOCUS_LOST });
      ek_win32_update_relative(p, w);
      return 0;

    case WM_SYSCOMMAND:
      // Alt and F10 would open the (absent) window menu and swallow the next key.
      if ((wp & 0xFFF0) == SC_KEYMENU) return 0;
      break;

    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
      ek_win32_key_message(p, w, msg, wp, lp);
      // Alt+F4 still closes the window (DefWindowProc turns it into WM_CLOSE).
      if (msg == WM_SYSKEYDOWN && wp == VK_F4) break;
      return 0;

    case WM_CHAR:
      ek_win32_char(p, w, (wchar_t)wp);
      return 0;

    case WM_UNICHAR:
      if (wp == UNICODE_NOCHAR) return TRUE; // yes, we take UTF-32 characters
      ek_win32_push_text(p, (u32)wp);
      return 0;

    case WM_SYSCHAR:
      return 0; // Alt+letter: no beep, and no text

    case WM_MOUSEMOVE:
      ek_win32_mouse_move(p, w, lp);
      return 0;

    case WM_MOUSELEAVE:
      w->tracking = false;
      p->window.mouse_inside = false;
      ek_event_push(&p->win->pending, (ek_event_t){ .type = EK_EVENT_MOUSE_LEFT, .mouse = { .x = w->mouse_x, .y = w->mouse_y } });
      return 0;

    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
      ek_win32_button(p, w, EK_MOUSE_LEFT, msg == WM_LBUTTONDOWN, lp);
      return 0;
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
      ek_win32_button(p, w, EK_MOUSE_RIGHT, msg == WM_RBUTTONDOWN, lp);
      return 0;
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
      ek_win32_button(p, w, EK_MOUSE_MIDDLE, msg == WM_MBUTTONDOWN, lp);
      return 0;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP:
      ek_win32_button(p, w, GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? EK_MOUSE_BACK : EK_MOUSE_FORWARD,
                      msg == WM_XBUTTONDOWN, lp);
      return TRUE; // as the documentation asks for X buttons

    case WM_CAPTURECHANGED:
      w->buttons = 0; // someone else took the capture: no release will follow
      return 0;

    case WM_MOUSEWHEEL:
      ek_event_push(&p->win->pending, (ek_event_t){
        .type = EK_EVENT_MOUSE_WHEEL, .wheel = { 0.0f, (f32)GET_WHEEL_DELTA_WPARAM(wp) / (f32)WHEEL_DELTA } });
      return 0;
    case WM_MOUSEHWHEEL:
      ek_event_push(&p->win->pending, (ek_event_t){
        .type = EK_EVENT_MOUSE_WHEEL, .wheel = { (f32)GET_WHEEL_DELTA_WPARAM(wp) / (f32)WHEEL_DELTA, 0.0f } });
      return 0;

    case WM_INPUT:
      ek_win32_raw_input(p, w, (HRAWINPUT)lp);
      break; // DefWindowProc cleans up the input

    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        ek_win32_apply_cursor(w);
        return TRUE;
      }
      break;

    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Open and close

static DWORD ek_win32_style_for(bool resizable, bool undecorated) {
  DWORD style = WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
  if (undecorated) return style | WS_POPUP | WS_MINIMIZEBOX | (resizable ? WS_MAXIMIZEBOX : 0);
  style |= WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  if (resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
  return style;
}

// The monitor the pointer is on: new windows open where the user is.
static HMONITOR ek_win32_pointer_monitor(void) {
  POINT pt = {0};
  GetCursorPos(&pt);
  return MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
}

static void ek_win32_set_title_now(ek_platform_t *p, sp_str_t title) {
  ek_temp_t temp = ek_temp_begin(p->arena);
  SetWindowTextW(p->win->hwnd, ek_win32_wide(p->arena, title));
  ek_temp_end(temp);
}

static void ek_win32_apply_mode(ek_platform_t *p, ek_win32_window_t *w, bool fullscreen);

bool ek_platform_window_open(ek_platform_t *p, const ek_window_desc_t *desc) {
  EK_ASSERT(!p->win);
  // Before any window exists. The manifest says the same; this covers
  // executables run without it.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  ek_win32_window_t *w = EK_PUSH(p->arena, ek_win32_window_t);
  p->win = w;
  w->instance = GetModuleHandleW(NULL);
  w->cursor = EK_CURSOR_ARROW;
  p->window = (ek_window_state_t){ .scale = 1.0f };

  // The program's own icon (resource 1, from the game's build: ek_build_windows_t.icon), else Windows' default.
  HICON icon = LoadIconW(w->instance, MAKEINTRESOURCEW(1));
  if (!icon) icon = LoadIconW(NULL, MAKEINTRESOURCEW(EK_WIN32_IDI_APPLICATION));
  WNDCLASSEXW wc = {
    .cbSize = sizeof(wc),
    .lpfnWndProc = ek_win32_proc,
    .hInstance = w->instance,
    .hIcon = icon,
    .hCursor = NULL, // WM_SETCURSOR picks it
    .lpszClassName = EK_WIN32_CLASS,
  };
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    EK_LOG(EK_LOG_ERROR, "win32", "could not register the window class (error {})", sp_fmt_uint(GetLastError()));
    p->win = NULL;
    return false;
  }

  // Sizes in the desc are logical: scale them by the DPI of the monitor the
  // window opens on.
  HMONITOR monitor = ek_win32_pointer_monitor();
  UINT dpi_x = 96, dpi_y = 96;
  if (GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y) != S_OK) dpi_x = 96;
  w->dpi = dpi_x;
  f32 scale = (f32)w->dpi / 96.0f;
  p->window.scale = scale;
  u32 width = EK_CLAMP(ek_win32_scaled(desc->width, scale), 1u, EK_WIN32_MAX_SIDE);
  u32 height = EK_CLAMP(ek_win32_scaled(desc->height, scale), 1u, EK_WIN32_MAX_SIDE);
  if (desc->mode == EK_WINDOW_WINDOWED && !desc->maximized && !desc->hidden) { // too big for the work area: smaller
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (GetMonitorInfoW(monitor, &info)) {
      ek_window_fit_work_area(&width, &height, (u32)(info.rcWork.right - info.rcWork.left),
                              (u32)(info.rcWork.bottom - info.rcWork.top));
    }
  }
  w->min_width = ek_win32_scaled(desc->min_width, scale);
  w->min_height = ek_win32_scaled(desc->min_height, scale);
  w->max_width = ek_win32_scaled(desc->max_width, scale);
  w->max_height = ek_win32_scaled(desc->max_height, scale);
  w->resizable = desc->resizable;
  w->undecorated = desc->undecorated;
  if (w->resizable) {
    if (w->min_width) width = EK_MAX(width, w->min_width);
    if (w->min_height) height = EK_MAX(height, w->min_height);
    if (w->max_width) width = EK_MIN(width, w->max_width);
    if (w->max_height) height = EK_MIN(height, w->max_height);
  }

  w->style = ek_win32_style_for(w->resizable, w->undecorated);
  w->ex_style = WS_EX_APPWINDOW | (desc->always_on_top ? WS_EX_TOPMOST : 0);
  SIZE outer = ek_win32_outer_size(w->style, w->ex_style, width, height, w->dpi);

  // Placement. Centered: the window's frame in the middle of the pointer
  // monitor's work area (the taskbar excluded). Positioned: the client area's
  // top left at (x, y), in logical units like the sizes.
  s32 x = CW_USEDEFAULT, y = CW_USEDEFAULT;
  if (desc->centered) {
    MONITORINFO info = { .cbSize = sizeof(info) };
    GetMonitorInfoW(monitor, &info);
    x = info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - outer.cx) / 2;
    y = info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - outer.cy) / 2;
  } else if (desc->positioned) {
    RECT frame = { 0, 0, 0, 0 };
    AdjustWindowRectExForDpi(&frame, w->style, FALSE, w->ex_style, w->dpi); // frame.left/top: the border, negative
    x = (s32)((f32)desc->x * scale + (desc->x < 0 ? -0.5f : 0.5f)) + frame.left;
    y = (s32)((f32)desc->y * scale + (desc->y < 0 ? -0.5f : 0.5f)) + frame.top;
  }

  ek_temp_t temp = ek_temp_begin(p->arena);
  w->hwnd = CreateWindowExW(w->ex_style, EK_WIN32_CLASS, ek_win32_wide(p->arena, desc->title), w->style, x, y,
                            outer.cx, outer.cy, NULL, NULL, w->instance, p);
  ek_temp_end(temp);
  if (!w->hwnd) {
    EK_LOG(EK_LOG_ERROR, "win32", "could not create the window (error {})", sp_fmt_uint(GetLastError()));
    p->win = NULL;
    return false;
  }

  // The window may have landed on another monitor than the one we measured.
  u32 actual_dpi = GetDpiForWindow(w->hwnd);
  if (actual_dpi && actual_dpi != w->dpi) {
    w->dpi = actual_dpi;
    p->window.scale = (f32)actual_dpi / 96.0f;
  }

  if (desc->transparent) {
    // DWM blends the window with what is behind it by its alpha channel. The
    // swapchain must also support premultiplied composite alpha (the Vulkan
    // backend warns when the driver doesn't).
    HRGN region = CreateRectRgn(0, 0, -1, -1);
    DWM_BLURBEHIND blur = { .dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION, .fEnable = TRUE, .hRgnBlur = region };
    if (DwmEnableBlurBehindWindow(w->hwnd, &blur) != S_OK) {
      EK_LOG(EK_LOG_WARN, "win32", "transparent: DWM refused blur-behind; the window is opaque");
    }
    DeleteObject(region);
  }

  RECT client;
  GetClientRect(w->hwnd, &client);
  p->window.width = (u32)client.right;
  p->window.height = (u32)client.bottom;

  if (!desc->hidden) {
    ShowWindow(w->hwnd, desc->maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    SetForegroundWindow(w->hwnd);
    p->window.focused = GetForegroundWindow() == w->hwnd;
    p->window.maximized = IsZoomed(w->hwnd) != 0;
    if (desc->mode == EK_WINDOW_FULLSCREEN) ek_win32_apply_mode(p, w, true);
  }
  GetClientRect(w->hwnd, &client);
  p->window.width = (u32)client.right;
  p->window.height = (u32)client.bottom;
  // The events queued while opening describe the state we just read.
  ek_event_queue_clear(&w->pending);
  DragAcceptFiles(w->hwnd, TRUE);

  EK_LOG(EK_LOG_INFO, "platform", "window system: win32 ({}x{} at {} DPI)", sp_fmt_uint(p->window.width),
         sp_fmt_uint(p->window.height), sp_fmt_uint(w->dpi));
  ek_window_warn_unsupported("win32", desc, ek_platform_window_caps(p));
  return true;
}

void ek_platform_window_close(ek_platform_t *p) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  if (w->raw) {
    RAWINPUTDEVICE device = { .usUsagePage = 0x01, .usUsage = 0x02, .dwFlags = RIDEV_REMOVE };
    RegisterRawInputDevices(&device, 1, sizeof(device));
    ClipCursor(NULL);
  }
  if (w->hwnd) {
    HWND hwnd = w->hwnd;
    w->hwnd = NULL; // the procedure ignores messages from here on
    DestroyWindow(hwnd);
  }
  if (w->icon) DestroyIcon(w->icon);
  UnregisterClassW(EK_WIN32_CLASS, w->instance);
  p->win = NULL;
  p->window = (ek_window_state_t){0};
}

ek_window_state_t ek_platform_window_state(ek_platform_t *p) {
  return p->window;
}

u32 ek_platform_window_caps(ek_platform_t *p) {
  return p->win ? EK_WINDOW_CAP_POSITION | EK_WINDOW_CAP_UNDECORATED | EK_WINDOW_CAP_TRANSPARENT |
                  EK_WINDOW_CAP_ALWAYS_ON_TOP | EK_WINDOW_CAP_HIDDEN | EK_WINDOW_CAP_OPACITY | EK_WINDOW_CAP_ICON |
                  EK_WINDOW_CAP_DRAG
                : 0;
}

ek_native_window_t ek_platform_native_window(ek_platform_t *p) {
  if (!p->win) return (ek_native_window_t){0};
  return (ek_native_window_t){
    .kind = EK_NATIVE_WINDOW_WIN32,
    .win32 = { .instance = p->win->instance, .hwnd = p->win->hwnd },
  };
}

// ---------------------------------------------------------------------------
// Window requests

void ek_platform_window_set_title(ek_platform_t *p, sp_str_t title) {
  if (p->win) ek_win32_set_title_now(p, title);
}

static u32 ek_win32_limit(u32 side, u32 min, u32 max) {
  if (min && side < min) side = min;
  if (max && side > max) side = max;
  return EK_CLAMP(side, 1u, EK_WIN32_MAX_SIDE);
}

void ek_platform_window_set_size(ek_platform_t *p, u32 width, u32 height) {
  ek_win32_window_t *w = p->win;
  if (!w || w->fullscreen) return;
  if (w->resizable) {
    width = ek_win32_limit(width, w->min_width, w->max_width);
    height = ek_win32_limit(height, w->min_height, w->max_height);
  } else {
    width = EK_CLAMP(width, 1u, EK_WIN32_MAX_SIDE);
    height = EK_CLAMP(height, 1u, EK_WIN32_MAX_SIDE);
  }
  if (IsZoomed(w->hwnd)) ShowWindow(w->hwnd, SW_RESTORE); // a size request ends maximized
  SIZE outer = ek_win32_outer_size(w->style, w->ex_style, width, height, w->dpi);
  SetWindowPos(w->hwnd, NULL, 0, 0, outer.cx, outer.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void ek_platform_window_set_size_limits(ek_platform_t *p, u32 min_width, u32 min_height, u32 max_width, u32 max_height) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  w->min_width = EK_MIN(min_width, EK_WIN32_MAX_SIDE);
  w->min_height = EK_MIN(min_height, EK_WIN32_MAX_SIDE);
  w->max_width = EK_MIN(max_width, EK_WIN32_MAX_SIDE);
  w->max_height = EK_MIN(max_height, EK_WIN32_MAX_SIDE);
  if (!w->resizable) {
    EK_LOG(EK_LOG_DEBUG, "win32", "size limits only apply to resizable windows");
    return;
  }
  // Pull a window that is now out of range back in, unless it fills the screen.
  if (p->window.fullscreen || p->window.maximized) return;
  u32 width = ek_win32_limit(p->window.width, w->min_width, w->max_width);
  u32 height = ek_win32_limit(p->window.height, w->min_height, w->max_height);
  if (width != p->window.width || height != p->window.height) ek_platform_window_set_size(p, width, height);
}

// Borderless fullscreen: a popup covering the monitor the window is on.
static void ek_win32_apply_mode(ek_platform_t *p, ek_win32_window_t *w, bool fullscreen) {
  if (fullscreen == w->fullscreen) return;
  if (fullscreen) {
    w->windowed_placement = (WINDOWPLACEMENT){ .length = sizeof(WINDOWPLACEMENT) };
    GetWindowPlacement(w->hwnd, &w->windowed_placement);
    MONITORINFO info = { .cbSize = sizeof(info) };
    GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST), &info);
    w->fullscreen = true;
    SetWindowLongW(w->hwnd, GWL_STYLE, (LONG)((w->style & ~(DWORD)(WS_OVERLAPPEDWINDOW | WS_POPUP)) | WS_POPUP | WS_VISIBLE));
    SetWindowPos(w->hwnd, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                 info.rcMonitor.bottom - info.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
  } else {
    w->fullscreen = false;
    SetWindowLongW(w->hwnd, GWL_STYLE, (LONG)(w->style | WS_VISIBLE));
    SetWindowPlacement(w->hwnd, &w->windowed_placement);
    SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
  }
  ek_win32_set_state(p, p->window.minimized, IsZoomed(w->hwnd) != 0, w->fullscreen);
}

void ek_platform_window_set_mode(ek_platform_t *p, ek_window_mode_t mode) {
  if (p->win) ek_win32_apply_mode(p, p->win, mode == EK_WINDOW_FULLSCREEN);
}

void ek_platform_window_maximize(ek_platform_t *p) {
  if (p->win && !p->win->fullscreen) ShowWindow(p->win->hwnd, SW_MAXIMIZE);
}

void ek_platform_window_minimize(ek_platform_t *p) {
  if (p->win) ShowWindow(p->win->hwnd, SW_MINIMIZE);
}

void ek_platform_window_restore(ek_platform_t *p) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  // Restoring a minimized window that was maximized brings it back maximized:
  // restore once more to undo that too.
  if (IsIconic(w->hwnd)) ShowWindow(w->hwnd, SW_RESTORE);
  if (IsZoomed(w->hwnd)) ShowWindow(w->hwnd, SW_RESTORE);
}

// ---------------------------------------------------------------------------
// Cursor and mouse

void ek_platform_cursor_set(ek_platform_t *p, ek_cursor_t cursor) {
  EK_ASSERT((u32)cursor < EK_CURSOR_COUNT);
  if (!p->win) return;
  p->win->cursor = cursor;
  if (ek_win32_cursor_in_client(p->win)) ek_win32_apply_cursor(p->win);
}

void ek_platform_cursor_show(ek_platform_t *p, bool visible) {
  if (!p->win) return;
  p->win->cursor_hidden = !visible;
  if (ek_win32_cursor_in_client(p->win)) ek_win32_apply_cursor(p->win);
}

void ek_platform_mouse_set_relative(ek_platform_t *p, bool relative) {
  if (!p->win) return;
  p->win->relative = relative;
  ek_win32_update_relative(p, p->win);
}

// ---------------------------------------------------------------------------
// Clipboard: CF_UNICODETEXT, with Windows line endings (CRLF) on the clipboard
// and '\n' on our side.

// Another program may hold the clipboard open for a moment.
static bool ek_win32_open_clipboard(HWND hwnd) {
  u64 deadline = ek_platform_time_ns() + EK_WIN32_CLIPBOARD_TIMEOUT_NS;
  while (!OpenClipboard(hwnd)) {
    if (ek_platform_time_ns() >= deadline) {
      EK_LOG(EK_LOG_WARN, "win32", "the clipboard stayed busy (another program has it open)");
      return false;
    }
    Sleep(5);
  }
  return true;
}

void ek_platform_clipboard_set(ek_platform_t *p, sp_str_t text) {
  if (!p->win) return;
  if (text.len > EK_WIN32_CLIPBOARD_MAX) {
    EK_LOG(EK_LOG_ERROR, "platform", "clipboard text too large ({} bytes)", sp_fmt_uint(text.len));
    return;
  }
  // '\n' -> "\r\n" (a "\r\n" already there stays as it is).
  ek_arena_clear(p->clipboard);
  c8 *crlf = ek_arena_push(p->clipboard, (u64)text.len * 2, 1);
  u32 len = 0;
  for (u32 i = 0; i < text.len; i++) {
    if (text.data[i] == '\n' && (i == 0 || text.data[i - 1] != '\r')) crlf[len++] = '\r';
    crlf[len++] = text.data[i];
  }
  int units = len ? MultiByteToWideChar(CP_UTF8, 0, crlf, (int)len, NULL, 0) : 0;
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)units + 1) * sizeof(wchar_t));
  if (!mem) return;
  wchar_t *dst = GlobalLock(mem);
  if (units) MultiByteToWideChar(CP_UTF8, 0, crlf, (int)len, dst, units);
  dst[units] = 0;
  GlobalUnlock(mem);
  ek_arena_clear(p->clipboard);

  if (!ek_win32_open_clipboard(p->win->hwnd)) {
    GlobalFree(mem);
    return;
  }
  EmptyClipboard();
  if (!SetClipboardData(CF_UNICODETEXT, mem)) {
    EK_LOG(EK_LOG_WARN, "win32", "could not set the clipboard (error {})", sp_fmt_uint(GetLastError()));
    GlobalFree(mem); // on success the clipboard owns it
  }
  CloseClipboard();
}

sp_str_t ek_platform_clipboard_get(ek_platform_t *p, ek_arena_t *arena) {
  if (!p->win || !IsClipboardFormatAvailable(CF_UNICODETEXT)) return (sp_str_t){0};
  if (!ek_win32_open_clipboard(p->win->hwnd)) return (sp_str_t){0};
  sp_str_t text = {0};
  HANDLE mem = GetClipboardData(CF_UNICODETEXT);
  const wchar_t *src = mem ? GlobalLock(mem) : NULL;
  if (src) {
    // Up to the terminator, but never past the block (a malformed owner).
    SIZE_T cap = GlobalSize(mem) / sizeof(wchar_t);
    SIZE_T units = 0;
    while (units < cap && src[units]) units++;
    if (units > 0 && units <= INT32_MAX) {
      text = ek_win32_utf8(arena, src, (int)units);
      u32 len = 0; // "\r\n" -> '\n', in place
      for (u32 i = 0; i < text.len; i++) {
        if (text.data[i] == '\r' && i + 1 < text.len && text.data[i + 1] == '\n') continue;
        ((c8 *)text.data)[len++] = text.data[i];
      }
      text.len = len;
    }
    GlobalUnlock(mem);
  }
  CloseClipboard();
  return text;
}

// ---------------------------------------------------------------------------
// Events

// ---------------------------------------------------------------------------
// Position, icon, opacity, focus, monitors, waiting, layouts, IME, URLs

bool ek_platform_window_position(ek_platform_t *p, s32 *x, s32 *y) {
  *x = *y = 0;
  if (!p->win) return false;
  POINT origin = { 0, 0 };
  if (!ClientToScreen(p->win->hwnd, &origin)) return false;
  *x = origin.x;
  *y = origin.y;
  return true;
}

void ek_platform_window_set_position(ek_platform_t *p, s32 x, s32 y) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  // The client area goes to (x, y): move the frame by the border in front of it.
  RECT frame;
  POINT origin = { 0, 0 };
  GetWindowRect(w->hwnd, &frame);
  ClientToScreen(w->hwnd, &origin);
  SetWindowPos(w->hwnd, NULL, x - (origin.x - frame.left), y - (origin.y - frame.top), 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void ek_platform_window_set_icon(ek_platform_t *p, const u8 *rgba, u32 width, u32 height) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  HICON icon = NULL;
  if (rgba && width && height) {
    // A 32-bit top-down DIB with straight alpha, and an all-zero mask.
    BITMAPV5HEADER bh = { .bV5Size = sizeof(bh), .bV5Width = (LONG)width, .bV5Height = -(LONG)height, .bV5Planes = 1,
                          .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS, .bV5RedMask = 0x00FF0000,
                          .bV5GreenMask = 0x0000FF00, .bV5BlueMask = 0x000000FF, .bV5AlphaMask = 0xFF000000 };
    void *bits = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *)&bh, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    HBITMAP mask = CreateBitmap((int)width, (int)height, 1, 1, NULL);
    if (color && mask && bits) {
      u8 *dst = bits;
      for (u64 i = 0; i < (u64)width * height; i++) { // RGBA -> BGRA
        dst[i * 4 + 0] = rgba[i * 4 + 2];
        dst[i * 4 + 1] = rgba[i * 4 + 1];
        dst[i * 4 + 2] = rgba[i * 4 + 0];
        dst[i * 4 + 3] = rgba[i * 4 + 3];
      }
      ICONINFO info = { .fIcon = TRUE, .hbmMask = mask, .hbmColor = color };
      icon = CreateIconIndirect(&info);
    }
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    if (!icon) {
      EK_LOG(EK_LOG_WARN, "win32", "set_icon: could not make a {}x{} icon", sp_fmt_uint(width), sp_fmt_uint(height));
      return;
    }
  }
  SendMessageW(w->hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
  SendMessageW(w->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
  if (w->icon) DestroyIcon(w->icon);
  w->icon = icon;
}

void ek_platform_window_set_opacity(ek_platform_t *p, f32 opacity) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  opacity = EK_CLAMP(opacity, 0.0f, 1.0f);
  LONG ex = GetWindowLongW(w->hwnd, GWL_EXSTYLE);
  if (opacity >= 1.0f) {
    SetWindowLongW(w->hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
  } else {
    SetWindowLongW(w->hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
    SetLayeredWindowAttributes(w->hwnd, 0, (BYTE)(opacity * 255.0f + 0.5f), LWA_ALPHA);
  }
}

// The system's move loop, as a title bar starts it: SendMessage returns when the button comes up. The loop takes the
// release, so we make one.
bool ek_platform_window_drag(ek_platform_t *p) {
  ek_win32_window_t *w = p->win;
  if (!w || !(GetKeyState(VK_LBUTTON) & 0x8000)) return false;
  POINT at;
  if (!GetCursorPos(&at)) return false;
  ReleaseCapture();
  SendMessageW(w->hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(at.x, at.y));
  ek_event_push(&w->pending, (ek_event_t){ .type = EK_EVENT_MOUSE_UP,
                                           .mouse = { .x = w->mouse_x, .y = w->mouse_y, .button = EK_MOUSE_LEFT } });
  return true;
}

// Not yet (EK_WINDOW_CAP_INPUT_REGION is missing): a transparent window here composes through DWM, and the click-
// through styles (WS_EX_LAYERED | WS_EX_TRANSPARENT) would take its swapchain's alpha away.
void ek_platform_window_set_input_region(ek_platform_t *p, const ek_window_rect_t *rects, u32 count) {
  (void)p, (void)rects, (void)count;
}

void ek_platform_window_focus(ek_platform_t *p) {
  if (!p->win) return;
  // Windows lets only the foreground process take focus; otherwise the
  // taskbar button flashes.
  BringWindowToTop(p->win->hwnd);
  SetForegroundWindow(p->win->hwnd);
}

typedef struct {
  HMONITOR handles[EK_MONITOR_MAX];
  u32 count;
} ek_win32_monitor_list_t;

static BOOL CALLBACK ek_win32_monitor_found(HMONITOR monitor, HDC dc, LPRECT rect, LPARAM data) {
  (void)dc;
  (void)rect;
  ek_win32_monitor_list_t *list = (ek_win32_monitor_list_t *)data;
  if (list->count < EK_MONITOR_MAX) list->handles[list->count++] = monitor;
  return TRUE;
}

u32 ek_platform_monitors(ek_platform_t *p, ek_monitor_t out[EK_MONITOR_MAX]) {
  (void)p;
  ek_win32_monitor_list_t list = {0};
  EnumDisplayMonitors(NULL, NULL, ek_win32_monitor_found, (LPARAM)&list);
  u32 n = 0;
  for (u32 i = 0; i < list.count; i++) {
    MONITORINFOEXW info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(list.handles[i], (MONITORINFO *)&info)) continue;
    ek_monitor_t *m = &out[n++];
    *m = (ek_monitor_t){
      .x = info.rcMonitor.left, .y = info.rcMonitor.top,
      .width = (u32)(info.rcMonitor.right - info.rcMonitor.left), .height = (u32)(info.rcMonitor.bottom - info.rcMonitor.top),
      .work_x = info.rcWork.left, .work_y = info.rcWork.top,
      .work_width = (u32)(info.rcWork.right - info.rcWork.left), .work_height = (u32)(info.rcWork.bottom - info.rcWork.top),
      .scale = 1.0f, .primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0,
    };
    UINT dpi_x = 96, dpi_y = 96;
    if (GetDpiForMonitor(list.handles[i], MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y) == S_OK) m->scale = (f32)dpi_x / 96.0f;
    DEVMODEW mode = { .dmSize = sizeof(mode) };
    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) {
      m->refresh = (f32)mode.dmDisplayFrequency;
    }
    // The monitor's own name ("DELL U2720Q"), else the adapter output's ("\\.\DISPLAY1").
    DISPLAY_DEVICEW device = { .cb = sizeof(device) };
    const wchar_t *name = EnumDisplayDevicesW(info.szDevice, 0, &device, 0) && device.DeviceString[0] ? device.DeviceString
                                                                                                       : info.szDevice;
    WideCharToMultiByte(CP_UTF8, 0, name, -1, m->name, (int)sizeof(m->name) - 1, NULL, NULL);
  }
  return n;
}

u32 ek_platform_window_monitor(ek_platform_t *p) {
  if (!p->win) return 0;
  HMONITOR mine = MonitorFromWindow(p->win->hwnd, MONITOR_DEFAULTTONEAREST);
  ek_win32_monitor_list_t list = {0};
  EnumDisplayMonitors(NULL, NULL, ek_win32_monitor_found, (LPARAM)&list);
  for (u32 i = 0; i < list.count; i++) {
    if (list.handles[i] == mine) return i;
  }
  return 0;
}

bool ek_platform_wait_events(ek_platform_t *p, u64 timeout_ns) {
  if (p->win && p->win->pending.count) return true;
  DWORD ms = (DWORD)EK_MIN(timeout_ns / 1000000u, (u64)0x7FFFFFFF);
  return MsgWaitForMultipleObjectsEx(0, NULL, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0;
}

sp_str_t ek_platform_key_label(ek_platform_t *p, ek_key_t key, ek_arena_t *arena) {
  (void)p;
  if ((u32)key >= EK_KEY_COUNT) return sp_str_lit("");
  u32 code = 0;
  while (code < EK_WIN32_SCANCODES && ek_win32_keys[code] != key) code++;
  u32 c = 0;
  if (code < EK_WIN32_SCANCODES) {
    UINT scancode = (code & 0x100u) ? 0xE000u | (code & 0xFFu) : code;
    UINT vk = MapVirtualKeyW(scancode, MAPVK_VSC_TO_VK_EX);
    // The character (upper case for letters); dead keys set the top bit.
    c = vk ? (MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0x7FFFFFFFu) : 0u;
  }
  return ek_platform_key_label_from(key, c, arena);
}

void ek_platform_text_input_start(ek_platform_t *p, s32 x, s32 y, u32 width, u32 height) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  w->text_off = false;
  ImmAssociateContextEx(w->hwnd, NULL, IACE_DEFAULT);
  HIMC imc = ImmGetContext(w->hwnd);
  if (imc) {
    // The composition at the field's start, candidates below it.
    COMPOSITIONFORM comp = { .dwStyle = CFS_POINT, .ptCurrentPos = { x, y } };
    ImmSetCompositionWindow(imc, &comp);
    CANDIDATEFORM cand = { .dwIndex = 0, .dwStyle = CFS_EXCLUDE, .ptCurrentPos = { x, y + (LONG)height },
                           .rcArea = { x, y, x + (LONG)width, y + (LONG)height } };
    ImmSetCandidateWindow(imc, &cand);
    ImmReleaseContext(w->hwnd, imc);
  }
}

void ek_platform_text_input_stop(ek_platform_t *p) {
  ek_win32_window_t *w = p->win;
  if (!w) return;
  w->text_off = true;
  ImmAssociateContextEx(w->hwnd, NULL, 0); // no input method context: keys go straight through
}

bool ek_platform_offer_file(ek_platform_t *p, sp_str_t name, sp_mem_slice_t data) {
  (void)p, (void)name, (void)data;
  return false;
}

bool ek_platform_open_url(ek_platform_t *p, sp_str_t url) {
  if (!ek_platform_url_allowed(url)) {
    EK_LOG(EK_LOG_WARN, "platform", "open_url: refused (only http, https and mailto, percent-encoded): {}",
           sp_fmt_str(url));
    return false;
  }
  ek_temp_t temp = ek_temp_begin(p->arena);
  HINSTANCE r = ShellExecuteW(NULL, L"open", ek_win32_wide(p->arena, url), NULL, NULL, SW_SHOWNORMAL);
  ek_temp_end(temp);
  return (INT_PTR)r > 32; // ShellExecute's success values are above 32
}

bool ek_platform_open_path(ek_platform_t *p, sp_str_t path) {
  if (!p || !path.len) return false;
  ek_temp_t temp = ek_temp_begin(p->arena);
  HINSTANCE r = ShellExecuteW(NULL, L"open", ek_win32_wide(p->arena, path), NULL, NULL, SW_SHOWNORMAL);
  ek_temp_end(temp);
  return (INT_PTR)r > 32;
}

bool ek_platform_open_terminal(ek_platform_t *p, sp_str_t dir) {
  if (!p || !dir.len) return false;
  ek_temp_t temp = ek_temp_begin(p->arena);
  wchar_t *wdir = ek_win32_wide(p->arena, dir);
  HINSTANCE r = ShellExecuteW(NULL, L"open", L"wt.exe", NULL, wdir, SW_SHOWNORMAL);
  if ((INT_PTR)r <= 32) r = ShellExecuteW(NULL, L"open", L"cmd.exe", NULL, wdir, SW_SHOWNORMAL);
  ek_temp_end(temp);
  return (INT_PTR)r > 32;
}

ek_err_t ek_platform_drop_read(ek_platform_t *p, sp_str_t path, ek_arena_t *arena, sp_mem_slice_t *out) {
  return ek_platform_file_read(p, arena, path, out);
}
u64 ek_platform_drop_size(ek_platform_t *p, sp_str_t path) {
  ek_file_info_t info;
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_err_t err = ek_platform_file_info(p, temp.arena, path, &info);
  ek_temp_end(temp);
  return err == EK_OK ? info.size : 0u;
}

void ek_platform_poll_events(ek_platform_t *p) {
  ek_event_queue_clear(&p->events);
  ek_win32_window_t *w = p->win;
  if (!w) {
    ek_win32_pads_poll(p);
    return;
  }
  MSG msg;
  while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
    if (msg.message == WM_QUIT) {
      ek_event_push(&w->pending, (ek_event_t){ .type = EK_EVENT_QUIT_REQUESTED });
      continue;
    }
    TranslateMessage(&msg); // makes WM_CHAR from key messages, through the layout and IME
    DispatchMessageW(&msg);
  }
  // Hand over everything since the last poll, in order (strings move over
  // with the events that name them).
  for (u32 i = 0; i < w->pending.count; i++) {
    ek_event_t ev = w->pending.items[i];
    if (ev.type == EK_EVENT_FILE_DROPPED) {
      ev.drop.path = ev.drop.path < w->pending.string_count
                         ? ek_event_push_string(&p->events, w->pending.strings[ev.drop.path]) : UINT32_MAX;
      if (ev.drop.path == UINT32_MAX) continue;
    }
    ek_event_push(&p->events, ev);
  }
  ek_win32_pads_poll(p);
  u32 dropped = w->pending.dropped + p->events.dropped;
  ek_event_queue_clear(&w->pending);
  if (dropped) EK_LOG(EK_LOG_WARN, "platform", "event queue full: dropped {} events", sp_fmt_uint(dropped));
}
