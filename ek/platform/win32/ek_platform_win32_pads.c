// Windows gamepads.
//
// - Xbox pads (and everything that speaks XInput) through xinput1_4.dll, four
//   users. Empty users are probed once a second: XInputGetState on an empty
//   one is slow. The guide button comes from the unnamed XInputGetStateEx
//   (ordinal 100) where it exists.
// - Sony pads through raw HID and ek_platform_playstation.c, read with
//   overlapped I/O: XInput doesn't see them at all. HID collections whose
//   path has "IG_" are XInput's own, and skipped.
// - Hotplug: WM_DEVICECHANGE (sent to every top-level window) and a rescan
//   every two seconds as a fallback (no window, or a missed message).
//
// hid.dll's functions are loaded at runtime (the Wine SDK we build against
// has no hidsdi.h); setupapi.dll is linked.
//
// GameInput (the design's first choice) comes later: it isn't on every
// Windows 10 install, nor under Wine.

#include <setupapi.h>
#include <xinput.h>

#define EK_WIN32_PAD_HID 8u
#define EK_WIN32_PAD_SCAN_NS 2000000000ull
#define EK_WIN32_PAD_PROBE_NS 1000000000ull
#define EK_WIN32_XINPUT_USERS 4u
#define EK_WIN32_XINPUT_GUIDE 0x0400u

typedef struct {
  bool open;
  HANDLE h;
  u32 slot;
  u64 identity;
  ek_ps_t ps;
  bool transport_known; // Bluetooth or USB, from the first report
  OVERLAPPED read_ov;
  bool reading;
  u8 in[128];
  OVERLAPPED write_ov;
  bool writing;
  u8 out[EK_PS_REPORT_MAX];
} ek_win32_hid_t;

typedef struct {
  ULONG Size;
  USHORT VendorID, ProductID, VersionNumber;
} ek_hidd_attributes_t; // HIDD_ATTRIBUTES

struct ek_win32_pads {
  ek_pads_t pads;
  // XInput
  HMODULE xinput;
  DWORD(WINAPI *get_state)(DWORD, XINPUT_STATE *);
  DWORD(WINAPI *set_state)(DWORD, XINPUT_VIBRATION *);
  u32 xinput_slot[EK_WIN32_XINPUT_USERS]; // EK_PAD_SLOTS: no pad there
  DWORD xinput_packet[EK_WIN32_XINPUT_USERS];
  u64 xinput_probe_ns;
  // HID
  HMODULE hid;
  void(WINAPI *hid_guid)(GUID *);
  BOOLEAN(WINAPI *hid_attributes)(HANDLE, ek_hidd_attributes_t *);
  BOOLEAN(WINAPI *hid_feature)(HANDLE, void *, ULONG);
  BOOLEAN(WINAPI *hid_product)(HANDLE, void *, ULONG);
  BOOLEAN(WINAPI *hid_serial)(HANDLE, void *, ULONG);
  ek_win32_hid_t dev[EK_WIN32_PAD_HID];
  bool rescan;
  u64 next_scan_ns;
};

// ---------------------------------------------------------------------------
// XInput

static const struct {
  u16 bit;
  ek_pad_button_t button;
} ek_win32_xinput_buttons[] = {
  { XINPUT_GAMEPAD_A, EK_PAD_SOUTH }, { XINPUT_GAMEPAD_B, EK_PAD_EAST }, { XINPUT_GAMEPAD_X, EK_PAD_WEST },
  { XINPUT_GAMEPAD_Y, EK_PAD_NORTH }, { XINPUT_GAMEPAD_BACK, EK_PAD_BACK }, { XINPUT_GAMEPAD_START, EK_PAD_START },
  { EK_WIN32_XINPUT_GUIDE, EK_PAD_GUIDE }, { XINPUT_GAMEPAD_LEFT_THUMB, EK_PAD_LEFT_STICK },
  { XINPUT_GAMEPAD_RIGHT_THUMB, EK_PAD_RIGHT_STICK }, { XINPUT_GAMEPAD_LEFT_SHOULDER, EK_PAD_LEFT_SHOULDER },
  { XINPUT_GAMEPAD_RIGHT_SHOULDER, EK_PAD_RIGHT_SHOULDER }, { XINPUT_GAMEPAD_DPAD_UP, EK_PAD_DPAD_UP },
  { XINPUT_GAMEPAD_DPAD_DOWN, EK_PAD_DPAD_DOWN }, { XINPUT_GAMEPAD_DPAD_LEFT, EK_PAD_DPAD_LEFT },
  { XINPUT_GAMEPAD_DPAD_RIGHT, EK_PAD_DPAD_RIGHT },
};

static void ek_win32_xinput_poll(ek_win32_pads_t *wp, ek_event_queue_t *q) {
  if (!wp->get_state) return;
  u64 now = ek_platform_time_ns();
  bool probe = now >= wp->xinput_probe_ns;
  if (probe) wp->xinput_probe_ns = now + EK_WIN32_PAD_PROBE_NS;
  for (u32 user = 0; user < EK_WIN32_XINPUT_USERS; user++) {
    u32 slot = wp->xinput_slot[user];
    if (slot == EK_PAD_SLOTS && !probe) continue;
    XINPUT_STATE st = {0};
    if (wp->get_state(user, &st) != ERROR_SUCCESS) {
      if (slot != EK_PAD_SLOTS) {
        ek_pads_detach(&wp->pads, q, slot);
        wp->xinput_slot[user] = EK_PAD_SLOTS;
      }
      continue;
    }
    if (slot == EK_PAD_SLOTS) {
      ek_pad_info_t info = { .kind = EK_PAD_KIND_XBOX, .caps = EK_PAD_CAP_RUMBLE, .vendor = 0x045E };
      sp_fmt_buf(info.name, sizeof(info.name) - 1, "XInput controller {}", sp_fmt_uint(user + 1));
      c8 key[16] = "xinput ";
      key[7] = (c8)('0' + user);
      slot = ek_pads_attach(&wp->pads, q, ek_pads_identity(key, 8), &info);
      wp->xinput_slot[user] = slot;
      wp->xinput_packet[user] = st.dwPacketNumber - 1u; // read it below
      if (slot == EK_PAD_SLOTS) continue;
    }
    if (st.dwPacketNumber == wp->xinput_packet[user]) continue;
    wp->xinput_packet[user] = st.dwPacketNumber;
    const XINPUT_GAMEPAD *g = &st.Gamepad;
    for (u32 i = 0; i < EK_ARRAY_COUNT(ek_win32_xinput_buttons); i++) {
      ek_pads_button(&wp->pads, q, slot, ek_win32_xinput_buttons[i].button, g->wButtons & ek_win32_xinput_buttons[i].bit);
    }
    ek_pads_button(&wp->pads, q, slot, EK_PAD_LEFT_TRIGGER, g->bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD);
    ek_pads_button(&wp->pads, q, slot, EK_PAD_RIGHT_TRIGGER, g->bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD);
    // XInput's y points up; ours down.
    ek_pads_axis(&wp->pads, slot, EK_PAD_AXIS_LEFT_X, EK_MAX((f32)g->sThumbLX / 32767.0f, -1.0f));
    ek_pads_axis(&wp->pads, slot, EK_PAD_AXIS_LEFT_Y, EK_MIN((f32)g->sThumbLY / -32767.0f, 1.0f));
    ek_pads_axis(&wp->pads, slot, EK_PAD_AXIS_RIGHT_X, EK_MAX((f32)g->sThumbRX / 32767.0f, -1.0f));
    ek_pads_axis(&wp->pads, slot, EK_PAD_AXIS_RIGHT_Y, EK_MIN((f32)g->sThumbRY / -32767.0f, 1.0f));
    ek_pads_axis(&wp->pads, slot, EK_PAD_AXIS_LEFT_TRIGGER, (f32)g->bLeftTrigger / 255.0f);
    ek_pads_axis(&wp->pads, slot, EK_PAD_AXIS_RIGHT_TRIGGER, (f32)g->bRightTrigger / 255.0f);
  }
}

// ---------------------------------------------------------------------------
// HID (Sony)

static void ek_win32_hid_release(ek_win32_hid_t *d) {
  CancelIo(d->h);
  DWORD n = 0;
  if (d->reading) GetOverlappedResult(d->h, &d->read_ov, &n, TRUE);
  if (d->writing) GetOverlappedResult(d->h, &d->write_ov, &n, TRUE);
  CloseHandle(d->h);
  CloseHandle(d->read_ov.hEvent);
  CloseHandle(d->write_ov.hEvent);
  *d = (ek_win32_hid_t){0};
}

static void ek_win32_hid_close(ek_win32_pads_t *wp, ek_win32_hid_t *d, ek_event_queue_t *q) {
  if (!d->open) return;
  ek_pads_detach(&wp->pads, q, d->slot);
  ek_win32_hid_release(d);
}

static void ek_win32_hid_send(ek_win32_hid_t *d) {
  if (!d->transport_known) return; // the report's shape depends on it
  if (d->writing) {
    DWORD n = 0;
    if (!GetOverlappedResult(d->h, &d->write_ov, &n, FALSE)) {
      if (GetLastError() == ERROR_IO_INCOMPLETE) return; // still going: send the change afterwards
    }
    d->writing = false;
  }
  u64 size = ek_ps_output(&d->ps, d->out);
  if (!size) return;
  if (!WriteFile(d->h, d->out, (DWORD)size, NULL, &d->write_ov) && GetLastError() == ERROR_IO_PENDING) d->writing = true;
}

static bool ek_win32_hid_known(ek_win32_pads_t *wp, u64 identity) {
  for (u32 i = 0; i < EK_WIN32_PAD_HID; i++) {
    if (wp->dev[i].open && wp->dev[i].identity == identity) return true;
  }
  return false;
}

static void ek_win32_hid_open(ek_win32_pads_t *wp, ek_event_queue_t *q, const wchar_t *path) {
  u64 len = (u64)lstrlenW(path);
  for (u64 i = 0; i + 2 < len; i++) { // XInput's own collections
    if ((path[i] == 'I' || path[i] == 'i') && (path[i + 1] == 'G' || path[i + 1] == 'g') && path[i + 2] == '_') return;
  }
  u64 identity = ek_pads_identity(path, len * sizeof(wchar_t));
  if (ek_win32_hid_known(wp, identity)) return;
  ek_win32_hid_t *d = NULL;
  for (u32 i = 0; i < EK_WIN32_PAD_HID && !d; i++) {
    if (!wp->dev[i].open) d = &wp->dev[i];
  }
  if (!d) return;

  HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                         FILE_FLAG_OVERLAPPED, NULL);
  if (h == INVALID_HANDLE_VALUE) return; // keyboards and mice refuse: Windows owns them
  ek_hidd_attributes_t attr = { .Size = sizeof(attr) };
  ek_pad_kind_t kind = wp->hid_attributes(h, &attr) ? ek_ps_kind(attr.VendorID, attr.ProductID) : EK_PAD_KIND_UNKNOWN;
  if (kind == EK_PAD_KIND_UNKNOWN) {
    CloseHandle(h);
    return;
  }

  ek_pad_info_t info = { .kind = kind, .caps = ek_ps_caps(), .vendor = attr.VendorID, .product = attr.ProductID };
  wchar_t text[128] = {0};
  if (wp->hid_product(h, text, sizeof(text) - sizeof(wchar_t))) {
    WideCharToMultiByte(CP_UTF8, 0, text, -1, info.name, (int)sizeof(info.name) - 1, NULL, NULL);
  } else {
    sp_mem_copy(info.name, kind == EK_PAD_KIND_PS5 ? "DualSense" : "DualShock 4", kind == EK_PAD_KIND_PS5 ? 10u : 12u);
  }
  // The serial (the Bluetooth address) follows the pad across ports and pairings.
  wchar_t serial[64] = {0};
  u64 pad_id = wp->hid_serial(h, serial, sizeof(serial) - sizeof(wchar_t)) && serial[0]
                 ? ek_pads_identity(serial, (u64)lstrlenW(serial) * sizeof(wchar_t))
                 : identity;
  u32 slot = ek_pads_attach(&wp->pads, q, pad_id, &info);
  if (slot == EK_PAD_SLOTS) {
    CloseHandle(h);
    return;
  }
  *d = (ek_win32_hid_t){ .open = true, .h = h, .slot = slot, .identity = identity };
  d->read_ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  d->write_ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  ek_ps_init(&d->ps, kind, false, slot);
  // Calibration; reading it also switches Bluetooth pads to full reports.
  // The calibration report's id differs by transport only on the DualShock
  // 4, which then calibrates from the Bluetooth one on its first try.
  u8 feature[64] = { ek_ps_calibration_id(&d->ps) };
  if (wp->hid_feature(h, feature, sizeof(feature))) ek_ps_calibrate(&d->ps, feature, sizeof(feature));
}

static void ek_win32_hid_read(ek_win32_pads_t *wp, ek_win32_hid_t *d, ek_event_queue_t *q) {
  for (u32 reports = 0; reports < 64; reports++) {
    DWORD n = 0;
    if (d->reading) {
      if (!GetOverlappedResult(d->h, &d->read_ov, &n, FALSE)) {
        if (GetLastError() == ERROR_IO_INCOMPLETE) break; // nothing yet
        ek_win32_hid_close(wp, d, q);                     // unplugged, or out of Bluetooth range
        return;
      }
      d->reading = false;
    } else {
      ResetEvent(d->read_ov.hEvent);
      if (!ReadFile(d->h, d->in, sizeof(d->in), NULL, &d->read_ov)) {
        if (GetLastError() == ERROR_IO_PENDING) {
          d->reading = true;
          continue;
        }
        ek_win32_hid_close(wp, d, q);
        return;
      }
      if (!GetOverlappedResult(d->h, &d->read_ov, &n, FALSE)) continue;
    }
    if (!n) continue;
    if (!d->transport_known) {
      d->ps.bluetooth = ek_ps_is_bluetooth_report(&d->ps, d->in, n);
      d->transport_known = true;
    }
    ek_ps_input(&d->ps, &wp->pads, q, d->in, n);
  }
  ek_win32_hid_send(d);
}

static void ek_win32_pads_scan(ek_win32_pads_t *wp, ek_event_queue_t *q) {
  wp->rescan = false;
  wp->next_scan_ns = ek_platform_time_ns() + EK_WIN32_PAD_SCAN_NS;
  if (!wp->hid_guid) return;
  GUID guid;
  wp->hid_guid(&guid);
  HDEVINFO set = SetupDiGetClassDevsW(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (set == INVALID_HANDLE_VALUE) return;
  SP_DEVICE_INTERFACE_DATA iface = { .cbSize = sizeof(iface) };
  for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &iface); i++) {
    _Alignas(8) u8 buf[2048];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)buf;
    detail->cbSize = sizeof(*detail);
    if (SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, sizeof(buf), NULL, NULL)) {
      ek_win32_hid_open(wp, q, detail->DevicePath);
    }
  }
  SetupDiDestroyDeviceInfoList(set);
}

// ---------------------------------------------------------------------------

static ek_win32_pads_t *ek_win32_pads(ek_platform_t *p) {
  if (p->pads) return p->pads;
  ek_win32_pads_t *wp = EK_PUSH(p->arena, ek_win32_pads_t);
  for (u32 i = 0; i < EK_WIN32_XINPUT_USERS; i++) wp->xinput_slot[i] = EK_PAD_SLOTS;
  wp->xinput = LoadLibraryExW(L"xinput1_4.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!wp->xinput) wp->xinput = LoadLibraryExW(L"xinput9_1_0.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (wp->xinput) {
    // XInputGetStateEx (ordinal 100) has the guide button; same signature.
    FARPROC ex = GetProcAddress(wp->xinput, (LPCSTR)(uintptr_t)100);
    FARPROC get = ex ? ex : GetProcAddress(wp->xinput, "XInputGetState");
    FARPROC set = GetProcAddress(wp->xinput, "XInputSetState");
    EK_MEM_COPY(&wp->get_state, &get, sizeof(get));
    EK_MEM_COPY(&wp->set_state, &set, sizeof(set));
  }
  wp->hid = LoadLibraryExW(L"hid.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (wp->hid) {
    FARPROC f[5] = {
      GetProcAddress(wp->hid, "HidD_GetHidGuid"), GetProcAddress(wp->hid, "HidD_GetAttributes"),
      GetProcAddress(wp->hid, "HidD_GetFeature"), GetProcAddress(wp->hid, "HidD_GetProductString"),
      GetProcAddress(wp->hid, "HidD_GetSerialNumberString"),
    };
    if (f[0] && f[1] && f[2] && f[3] && f[4]) {
      EK_MEM_COPY(&wp->hid_guid, &f[0], sizeof(f[0]));
      EK_MEM_COPY(&wp->hid_attributes, &f[1], sizeof(f[1]));
      EK_MEM_COPY(&wp->hid_feature, &f[2], sizeof(f[2]));
      EK_MEM_COPY(&wp->hid_product, &f[3], sizeof(f[3]));
      EK_MEM_COPY(&wp->hid_serial, &f[4], sizeof(f[4]));
    }
  }
  if (!wp->get_state) EK_LOG(EK_LOG_WARN, "pad", "no XInput: Xbox pads won't show up");
  if (!wp->hid_guid) EK_LOG(EK_LOG_WARN, "pad", "no hid.dll: PlayStation pads won't show up");
  wp->rescan = true;
  p->pads = wp;
  return wp;
}

static void ek_win32_pads_changed(ek_platform_t *p) {
  if (p->pads) p->pads->rescan = true;
}

static void ek_win32_pads_poll(ek_platform_t *p) {
  ek_win32_pads_t *wp = ek_win32_pads(p);
  if (ek_platform_time_ns() >= wp->next_scan_ns) wp->rescan = true;
  if (wp->rescan) ek_win32_pads_scan(wp, &p->events);
  ek_win32_xinput_poll(wp, &p->events);
  for (u32 i = 0; i < EK_WIN32_PAD_HID; i++) {
    if (wp->dev[i].open) ek_win32_hid_read(wp, &wp->dev[i], &p->events);
  }
  ek_pads_flush(&wp->pads, &p->events);
}

static void ek_win32_pads_close(ek_platform_t *p) {
  ek_win32_pads_t *wp = p->pads;
  if (!wp) return;
  for (u32 user = 0; user < EK_WIN32_XINPUT_USERS; user++) {
    if (wp->xinput_slot[user] != EK_PAD_SLOTS && wp->set_state) wp->set_state(user, &(XINPUT_VIBRATION){0});
  }
  for (u32 i = 0; i < EK_WIN32_PAD_HID; i++) {
    ek_win32_hid_t *d = &wp->dev[i];
    if (!d->open) continue;
    ek_win32_hid_release(d);
  }
}

ek_pad_info_t ek_platform_pad_info(ek_platform_t *p, u32 slot) {
  return p->pads ? ek_pads_info(&p->pads->pads, slot) : (ek_pad_info_t){0};
}

void ek_platform_pad_rumble(ek_platform_t *p, u32 slot, f32 low, f32 high) {
  ek_win32_pads_t *wp = p->pads;
  if (!wp) return;
  for (u32 user = 0; user < EK_WIN32_XINPUT_USERS; user++) {
    if (wp->xinput_slot[user] != slot || !wp->set_state) continue;
    XINPUT_VIBRATION v = { .wLeftMotorSpeed = (WORD)(EK_CLAMP(low, 0.0f, 1.0f) * 65535.0f),
                           .wRightMotorSpeed = (WORD)(EK_CLAMP(high, 0.0f, 1.0f) * 65535.0f) };
    wp->set_state(user, &v);
    return;
  }
  for (u32 i = 0; i < EK_WIN32_PAD_HID; i++) {
    if (!wp->dev[i].open || wp->dev[i].slot != slot) continue;
    ek_ps_rumble(&wp->dev[i].ps, low, high);
    ek_win32_hid_send(&wp->dev[i]);
  }
}

void ek_platform_pad_light(ek_platform_t *p, u32 slot, u8 r, u8 g, u8 b) {
  ek_win32_pads_t *wp = p->pads;
  if (!wp) return;
  for (u32 i = 0; i < EK_WIN32_PAD_HID; i++) {
    if (!wp->dev[i].open || wp->dev[i].slot != slot) continue;
    ek_ps_light(&wp->dev[i].ps, r, g, b);
    ek_win32_hid_send(&wp->dev[i]);
  }
}
