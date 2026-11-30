// Linux gamepads.
//
// - Sony pads go through hidraw and ek_platform_playstation.c: buttons,
//   sticks, triggers, motion, touchpad, rumble, lightbar and player lights,
//   which the kernel's own nodes split over three devices (and the motion and
//   touchpad nodes are usually not readable by the logged-in user, the
//   gamepad and hidraw nodes are, via the uaccess rule).
// - Everything else goes through evdev, using the kernel's gamepad codes
//   (BTN_SOUTH ...); rumble through force feedback. Drivers disagree on
//   BTN_NORTH/BTN_WEST: Sony and Nintendo drivers put NORTH on top as the
//   kernel documents, xpad and hid-generic report the Xbox X button there,
//   so the two swap for those until the controller database (roadmap 8).
// - A node of a pad already read through hidraw is skipped.
// - Hotplug: a rescan every half second, plus one on any inotify change in
//   /dev/input or /dev. inotify alone isn't enough: devtmpfs doesn't report
//   new nodes to it (only attribute changes), and the user's access arrives
//   a moment after the node. A scan reads two directories and opens only
//   nodes it hasn't seen: everything checked is cached by name and inode.

#include <dirent.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <linux/hidraw.h>
#include <linux/input.h>

#define EK_LINUX_PAD_DEVICES 16u
#define EK_LINUX_PAD_SCAN_NS 500000000ull
#define EK_LINUX_PAD_SEEN 128u
#define EK_LINUX_PAD_TRIGGER_DOWN 0.12f // digital trigger threshold where a pad has only analog triggers
#define EK_LINUX_PAD_ABS 0x20u          // absinfo kept for ABS_X .. ABS_HAT3Y

typedef struct {
  bool open;
  int fd;
  bool hid; // hidraw + the Sony driver; else evdev
  u32 slot;
  c8 node[32];    // /dev/input/event30, /dev/hidraw10
  c8 parent[256]; // the HID device's sysfs path: the same pad's other nodes share it
  ek_ps_t ps;
  // evdev
  struct input_absinfo abs[EK_LINUX_PAD_ABS];
  bool has_abs[EK_LINUX_PAD_ABS];
  bool swap_north_west;
  bool analog_triggers;
  bool syncing; // after SYN_DROPPED: skip to the next SYN_REPORT, then read the whole state
  int ff_id;    // the uploaded rumble effect, -1 until the first
  bool ff;
} ek_linux_pad_t;

// A node a scan checked and found not to be a pad (or a pad's other node).
typedef struct {
  c8 name[16];
  u64 ino;
} ek_linux_seen_t;

struct ek_linux_pads {
  ek_pads_t pads;
  ek_linux_pad_t dev[EK_LINUX_PAD_DEVICES];
  int notify;       // inotify fd, -1 without
  bool rescan;
  u64 next_scan_ns;
  ek_linux_seen_t seen[EK_LINUX_PAD_SEEN];
  u32 seen_next;    // ring: the oldest entry goes first
};

static bool ek_linux_seen(const ek_linux_pads_t *lp, const c8 *name, u64 ino) {
  for (u32 i = 0; i < EK_LINUX_PAD_SEEN; i++) {
    if (lp->seen[i].ino == ino && sp_cstr_equal(lp->seen[i].name, name)) return true;
  }
  return false;
}

static void ek_linux_remember(ek_linux_pads_t *lp, const c8 *name, u64 ino) {
  u64 len = sp_cstr_len(name);
  if (len >= sizeof(lp->seen[0].name)) return;
  ek_linux_seen_t *s = &lp->seen[lp->seen_next++ % EK_LINUX_PAD_SEEN];
  sp_mem_copy(s->name, name, len + 1);
  s->ino = ino;
}

static bool ek_linux_bit(const u8 *bits, u32 bit) {
  return (bits[bit / 8u] >> (bit % 8u)) & 1u;
}

// What a scan made of a node.
typedef enum {
  EK_LINUX_NODE_RETRY,  // look again next scan (no access yet, no free slot, its pad is on hidraw)
  EK_LINUX_NODE_IGNORE, // not a pad: skip it until the node changes
  EK_LINUX_NODE_OPEN,   // a pad, open now
} ek_linux_node_t;

static ek_linux_pad_t *ek_linux_pad_by_slot(ek_linux_pads_t *lp, u32 slot) {
  for (u32 i = 0; i < EK_LINUX_PAD_DEVICES; i++) {
    if (lp->dev[i].open && lp->dev[i].slot == slot) return &lp->dev[i];
  }
  return NULL;
}

static bool ek_linux_pad_node_open(ek_linux_pads_t *lp, const c8 *node) {
  for (u32 i = 0; i < EK_LINUX_PAD_DEVICES; i++) {
    if (lp->dev[i].open && sp_cstr_equal(lp->dev[i].node, node)) return true;
  }
  return false;
}

static bool ek_linux_pad_parent_on_hid(ek_linux_pads_t *lp, const c8 *parent) {
  for (u32 i = 0; i < EK_LINUX_PAD_DEVICES; i++) {
    if (lp->dev[i].open && lp->dev[i].hid && parent[0] && sp_cstr_equal(lp->dev[i].parent, parent)) return true;
  }
  return false;
}

static ek_linux_pad_t *ek_linux_pad_free(ek_linux_pads_t *lp) {
  for (u32 i = 0; i < EK_LINUX_PAD_DEVICES; i++) {
    if (!lp->dev[i].open) return &lp->dev[i];
  }
  return NULL;
}

// Joins a/b into out; false when it doesn't fit.
static bool ek_linux_join(c8 *out, u64 size, const c8 *a, const c8 *b, const c8 *c) {
  sp_str_r r = sp_fmt_buf(out, size - 1, "{}{}{}", sp_fmt_cstr(a), sp_fmt_cstr(b), sp_fmt_cstr(c));
  if (r.err) return false;
  out[r.value.len] = '\0';
  return true;
}

static void ek_linux_realpath(const c8 *path, c8 out[256]) {
  c8 full[EK_LINUX_PATH_MAX];
  out[0] = '\0';
  if (!realpath(path, full)) return;
  u64 n = sp_cstr_len(full);
  if (n < 256) sp_mem_copy(out, full, n + 1);
}

static void ek_linux_pad_close(ek_linux_pads_t *lp, ek_linux_pad_t *d, ek_event_queue_t *q) {
  if (!d->open) return;
  ek_pads_detach(&lp->pads, q, d->slot);
  close(d->fd);
  *d = (ek_linux_pad_t){0};
}

// ---------------------------------------------------------------------------
// hidraw (Sony)

static void ek_linux_hid_send(ek_linux_pad_t *d) {
  u8 out[EK_PS_REPORT_MAX];
  u64 size = ek_ps_output(&d->ps, out);
  if (size && write(d->fd, out, size) != (ssize_t)size) {
    EK_LOG(EK_LOG_DEBUG, "pad", "slot {}: output report failed ({})", sp_fmt_uint(d->slot), sp_fmt_int(errno));
  }
}

// /sys/class/hidraw/<name>/device/uevent has HID_ID=bus:vendor:product,
// HID_NAME and HID_UNIQ.
static ek_linux_node_t ek_linux_hid_open(ek_linux_pads_t *lp, ek_event_queue_t *q, const c8 *name) {
  c8 node[32], path[256], uevent[1024];
  if (!ek_linux_join(node, sizeof(node), "/dev/", name, "")) return EK_LINUX_NODE_IGNORE;
  if (ek_linux_pad_node_open(lp, node)) return EK_LINUX_NODE_OPEN;
  if (!ek_linux_join(path, sizeof(path), "/sys/class/hidraw/", name, "/device/uevent")) return EK_LINUX_NODE_IGNORE;
  int ufd = open(path, O_RDONLY | O_CLOEXEC);
  if (ufd < 0) return EK_LINUX_NODE_RETRY;
  ssize_t n = read(ufd, uevent, sizeof(uevent) - 1);
  close(ufd);
  if (n <= 0) return EK_LINUX_NODE_RETRY;
  uevent[n] = '\0';

  u32 bus = 0, vendor = 0, product = 0;
  sp_str_t hid_name = {0}, uniq = {0};
  sp_str_t text = { .data = uevent, .len = (u32)n };
  u32 start = 0;
  for (u32 i = 0; i <= text.len; i++) {
    if (i < text.len && text.data[i] != '\n') continue;
    sp_str_t line = { .data = text.data + start, .len = i - start };
    start = i + 1;
    if (line.len > 7 && sp_mem_is_equal(line.data, "HID_ID=", 7)) {
      // bus:vendor:product, hex: 0005:0000054C:00000CE6
      u32 field = 0, v[3] = {0};
      for (u32 k = 7; k < line.len && field < 3; k++) {
        c8 c = line.data[k];
        if (c == ':') {
          field++;
          continue;
        }
        u32 d = c >= '0' && c <= '9' ? (u32)(c - '0') : c >= 'A' && c <= 'F' ? (u32)(c - 'A') + 10u
              : c >= 'a' && c <= 'f' ? (u32)(c - 'a') + 10u : 0u;
        v[field] = v[field] << 4 | d;
      }
      bus = v[0];
      vendor = v[1];
      product = v[2];
    } else if (line.len > 9 && sp_mem_is_equal(line.data, "HID_NAME=", 9)) {
      hid_name = (sp_str_t){ .data = line.data + 9, .len = line.len - 9 };
    } else if (line.len > 9 && sp_mem_is_equal(line.data, "HID_UNIQ=", 9)) {
      uniq = (sp_str_t){ .data = line.data + 9, .len = line.len - 9 };
    }
  }
  ek_pad_kind_t kind = ek_ps_kind((u16)vendor, (u16)product);
  if (kind == EK_PAD_KIND_UNKNOWN) return EK_LINUX_NODE_IGNORE;

  ek_linux_pad_t *d = ek_linux_pad_free(lp);
  if (!d) return EK_LINUX_NODE_RETRY;
  int fd = open(node, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    // Not ours to read (no uaccess rule): its evdev node may still be. Look
    // again later, for when access arrives.
    if (errno == EACCES) EK_LOG(EK_LOG_DEBUG, "pad", "{}: no access; trying its evdev node", sp_fmt_cstr(node));
    return EK_LINUX_NODE_RETRY;
  }
  *d = (ek_linux_pad_t){ .open = true, .fd = fd, .hid = true, .ff_id = -1 };
  sp_mem_copy(d->node, node, sizeof(node));
  if (ek_linux_join(path, sizeof(path), "/sys/class/hidraw/", name, "/device")) ek_linux_realpath(path, d->parent);

  ek_pad_info_t info = { .kind = kind, .caps = ek_ps_caps(), .vendor = (u16)vendor, .product = (u16)product };
  u32 len = EK_MIN(hid_name.len, (u32)sizeof(info.name) - 1);
  sp_mem_copy(info.name, hid_name.data, len);
  u64 identity = uniq.len ? ek_pads_identity(uniq.data, uniq.len) : ek_pads_identity(d->parent, sp_cstr_len(d->parent));
  d->slot = ek_pads_attach(&lp->pads, q, identity, &info);
  if (d->slot == EK_PAD_SLOTS) {
    close(fd);
    *d = (ek_linux_pad_t){0};
    return EK_LINUX_NODE_RETRY;
  }
  ek_ps_init(&d->ps, kind, bus == 0x0005, d->slot);
  // Calibration; reading it also switches Bluetooth pads to full reports.
  u8 feature[64] = { ek_ps_calibration_id(&d->ps) };
  int got = ioctl(fd, HIDIOCGFEATURE(sizeof(feature)), feature);
  if (got > 0) ek_ps_calibrate(&d->ps, feature, (u64)got);
  ek_linux_hid_send(d);
  return EK_LINUX_NODE_OPEN;
}

static void ek_linux_hid_read(ek_linux_pads_t *lp, ek_linux_pad_t *d, ek_event_queue_t *q) {
  u8 buf[128];
  for (;;) {
    ssize_t n = read(d->fd, buf, sizeof(buf));
    if (n > 0) {
      ek_ps_input(&d->ps, &lp->pads, q, buf, (u64)n);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && errno == EAGAIN) break;
    ek_linux_pad_close(lp, d, q); // ENODEV: unplugged, or out of Bluetooth range
    return;
  }
  ek_linux_hid_send(d);
}

// ---------------------------------------------------------------------------
// evdev

static f32 ek_linux_abs_norm(const struct input_absinfo *a, s32 v, bool centered) {
  // Signed ranges (xpad: -32768..32767) have no middle value: each half
  // scales on its own, so 0 is exactly centred.
  if (centered && a->minimum < 0 && a->maximum > 0) {
    return v >= 0 ? (f32)v / (f32)a->maximum : (f32)v / -(f32)a->minimum;
  }
  f32 range = (f32)a->maximum - (f32)a->minimum;
  if (range <= 0.0f) return 0.0f;
  f32 t = ((f32)v - (f32)a->minimum) / range;
  return centered ? t * 2.0f - 1.0f : t;
}

static void ek_linux_evdev_key(ek_linux_pads_t *lp, ek_linux_pad_t *d, ek_event_queue_t *q, u32 code, bool down) {
  ek_pad_button_t b;
  switch (code) {
    case BTN_SOUTH:  b = EK_PAD_SOUTH; break;
    case BTN_EAST:   b = EK_PAD_EAST; break;
    case BTN_NORTH:  b = d->swap_north_west ? EK_PAD_WEST : EK_PAD_NORTH; break;
    case BTN_WEST:   b = d->swap_north_west ? EK_PAD_NORTH : EK_PAD_WEST; break;
    case BTN_TL:     b = EK_PAD_LEFT_SHOULDER; break;
    case BTN_TR:     b = EK_PAD_RIGHT_SHOULDER; break;
    case BTN_TL2:    if (d->analog_triggers) return; b = EK_PAD_LEFT_TRIGGER; break;
    case BTN_TR2:    if (d->analog_triggers) return; b = EK_PAD_RIGHT_TRIGGER; break;
    case BTN_SELECT: b = EK_PAD_BACK; break;
    case BTN_START:  b = EK_PAD_START; break;
    case BTN_MODE:   b = EK_PAD_GUIDE; break;
    case BTN_THUMBL: b = EK_PAD_LEFT_STICK; break;
    case BTN_THUMBR: b = EK_PAD_RIGHT_STICK; break;
    case BTN_DPAD_UP:    b = EK_PAD_DPAD_UP; break;
    case BTN_DPAD_DOWN:  b = EK_PAD_DPAD_DOWN; break;
    case BTN_DPAD_LEFT:  b = EK_PAD_DPAD_LEFT; break;
    case BTN_DPAD_RIGHT: b = EK_PAD_DPAD_RIGHT; break;
    case BTN_TRIGGER_HAPPY1: b = EK_PAD_LEFT_PADDLE1; break; // xpad's Elite paddles
    case BTN_TRIGGER_HAPPY2: b = EK_PAD_RIGHT_PADDLE1; break;
    case BTN_TRIGGER_HAPPY3: b = EK_PAD_LEFT_PADDLE2; break;
    case BTN_TRIGGER_HAPPY4: b = EK_PAD_RIGHT_PADDLE2; break;
    case KEY_RECORD: b = EK_PAD_MISC; break; // Xbox Series share
    case BTN_TOUCH:  b = EK_PAD_TOUCHPAD; break;
    default: return;
  }
  ek_pads_button(&lp->pads, q, d->slot, b, down);
}

static void ek_linux_evdev_abs(ek_linux_pads_t *lp, ek_linux_pad_t *d, ek_event_queue_t *q, u32 code, s32 v) {
  if (code >= EK_LINUX_PAD_ABS || !d->has_abs[code]) return;
  const struct input_absinfo *a = &d->abs[code];
  u32 slot = d->slot;
  switch (code) {
    case ABS_X:  ek_pads_axis(&lp->pads, slot, EK_PAD_AXIS_LEFT_X, ek_linux_abs_norm(a, v, true)); break;
    case ABS_Y:  ek_pads_axis(&lp->pads, slot, EK_PAD_AXIS_LEFT_Y, ek_linux_abs_norm(a, v, true)); break;
    case ABS_RX: ek_pads_axis(&lp->pads, slot, EK_PAD_AXIS_RIGHT_X, ek_linux_abs_norm(a, v, true)); break;
    case ABS_RY: ek_pads_axis(&lp->pads, slot, EK_PAD_AXIS_RIGHT_Y, ek_linux_abs_norm(a, v, true)); break;
    case ABS_Z:
    case ABS_BRAKE: { // left trigger (xpad: Z; Xbox over Bluetooth: BRAKE)
      f32 t = ek_linux_abs_norm(a, v, false);
      ek_pads_axis(&lp->pads, slot, EK_PAD_AXIS_LEFT_TRIGGER, t);
      ek_pads_button(&lp->pads, q, slot, EK_PAD_LEFT_TRIGGER, t > EK_LINUX_PAD_TRIGGER_DOWN);
    } break;
    case ABS_RZ:
    case ABS_GAS: {
      f32 t = ek_linux_abs_norm(a, v, false);
      ek_pads_axis(&lp->pads, slot, EK_PAD_AXIS_RIGHT_TRIGGER, t);
      ek_pads_button(&lp->pads, q, slot, EK_PAD_RIGHT_TRIGGER, t > EK_LINUX_PAD_TRIGGER_DOWN);
    } break;
    case ABS_HAT0X:
      ek_pads_button(&lp->pads, q, slot, EK_PAD_DPAD_LEFT, v < 0);
      ek_pads_button(&lp->pads, q, slot, EK_PAD_DPAD_RIGHT, v > 0);
      break;
    case ABS_HAT0Y:
      ek_pads_button(&lp->pads, q, slot, EK_PAD_DPAD_UP, v < 0);
      ek_pads_button(&lp->pads, q, slot, EK_PAD_DPAD_DOWN, v > 0);
      break;
    default:
      break;
  }
}

// The whole state at once: at open, and after the kernel dropped events.
static void ek_linux_evdev_sync(ek_linux_pads_t *lp, ek_linux_pad_t *d, ek_event_queue_t *q) {
  u8 keys[(KEY_MAX + 8) / 8] = {0};
  if (ioctl(d->fd, EVIOCGKEY(sizeof(keys)), keys) >= 0) {
    for (u32 code = BTN_MISC; code < KEY_MAX; code++) ek_linux_evdev_key(lp, d, q, code, ek_linux_bit(keys, code));
    ek_linux_evdev_key(lp, d, q, KEY_RECORD, ek_linux_bit(keys, KEY_RECORD));
  }
  for (u32 code = 0; code < EK_LINUX_PAD_ABS; code++) {
    if (!d->has_abs[code]) continue;
    struct input_absinfo a;
    if (ioctl(d->fd, EVIOCGABS(code), &a) >= 0) ek_linux_evdev_abs(lp, d, q, code, a.value);
  }
}

static ek_linux_node_t ek_linux_evdev_open(ek_linux_pads_t *lp, ek_event_queue_t *q, const c8 *name) {
  c8 node[32], path[256], parent[256];
  if (!ek_linux_join(node, sizeof(node), "/dev/input/", name, "")) return EK_LINUX_NODE_IGNORE;
  if (ek_linux_pad_node_open(lp, node)) return EK_LINUX_NODE_OPEN;
  // The HID device above the input device (none for virtual devices).
  if (!ek_linux_join(path, sizeof(path), "/sys/class/input/", name, "/device/device")) return EK_LINUX_NODE_IGNORE;
  ek_linux_realpath(path, parent);
  // A pad read through hidraw: not settled, so it is looked at again if the
  // hidraw node goes away first.
  if (ek_linux_pad_parent_on_hid(lp, parent)) return EK_LINUX_NODE_RETRY;

  int fd = open(node, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  bool writable = fd >= 0;
  if (fd < 0) fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return errno == EACCES ? EK_LINUX_NODE_RETRY : EK_LINUX_NODE_IGNORE;
  u8 ev_bits[(EV_MAX + 8) / 8] = {0}, key_bits[(KEY_MAX + 8) / 8] = {0}, abs_bits[(ABS_MAX + 8) / 8] = {0};
  u8 ff_bits[(FF_MAX + 8) / 8] = {0};
  ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits);
  ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits);
  ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits);
  // A gamepad: buttons from the gamepad range and sticks. (Keyboards, mice,
  // touchpads and motion nodes have neither.)
  bool gamepad = ek_linux_bit(ev_bits, EV_KEY) && ek_linux_bit(ev_bits, EV_ABS) && ek_linux_bit(key_bits, BTN_SOUTH) &&
                 ek_linux_bit(abs_bits, ABS_X);
  ek_linux_pad_t *d = gamepad ? ek_linux_pad_free(lp) : NULL;
  if (!d) {
    close(fd);
    return gamepad ? EK_LINUX_NODE_RETRY : EK_LINUX_NODE_IGNORE;
  }
  *d = (ek_linux_pad_t){ .open = true, .fd = fd, .ff_id = -1 };
  sp_mem_copy(d->node, node, sizeof(node));
  sp_mem_copy(d->parent, parent, sizeof(parent));
  for (u32 code = 0; code < EK_LINUX_PAD_ABS; code++) {
    d->has_abs[code] = ek_linux_bit(abs_bits, code) && ioctl(fd, EVIOCGABS(code), &d->abs[code]) >= 0;
  }
  d->analog_triggers = d->has_abs[ABS_Z] || d->has_abs[ABS_RZ] || d->has_abs[ABS_GAS] || d->has_abs[ABS_BRAKE];
  if (writable && ek_linux_bit(ev_bits, EV_FF) && ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ff_bits)), ff_bits) >= 0) {
    d->ff = ek_linux_bit(ff_bits, FF_RUMBLE);
  }

  struct input_id id = {0};
  ioctl(fd, EVIOCGID, &id);
  ek_pad_info_t info = { .vendor = id.vendor, .product = id.product, .caps = d->ff ? EK_PAD_CAP_RUMBLE : 0u };
  if (ioctl(fd, EVIOCGNAME(sizeof(info.name) - 1), info.name) < 0) sp_mem_copy(info.name, "gamepad", 8);
  ek_pad_kind_t sony = ek_ps_kind(id.vendor, id.product);
  info.kind = sony != EK_PAD_KIND_UNKNOWN ? sony : ek_pad_kind_from_vendor(id.vendor);
  d->swap_north_west = id.vendor != EK_PS_VENDOR && id.vendor != 0x057E;

  c8 uniq[64] = {0};
  u64 identity;
  if (ioctl(fd, EVIOCGUNIQ(sizeof(uniq) - 1), uniq) > 0 && uniq[0]) {
    identity = ek_pads_identity(uniq, sp_cstr_len(uniq));
  } else {
    c8 key[96] = {0};
    if (!ek_linux_join(key, sizeof(key), info.name, "@", parent[0] ? parent : node)) {
      key[sizeof(key) - 1u] = '\0';
    }
    identity = ek_pads_identity(key, sp_cstr_len(key));
  }
  d->slot = ek_pads_attach(&lp->pads, q, identity, &info);
  if (d->slot == EK_PAD_SLOTS) {
    close(fd);
    *d = (ek_linux_pad_t){0};
    return EK_LINUX_NODE_RETRY;
  }
  ek_linux_evdev_sync(lp, d, q);
  return EK_LINUX_NODE_OPEN;
}

static void ek_linux_evdev_read(ek_linux_pads_t *lp, ek_linux_pad_t *d, ek_event_queue_t *q) {
  struct input_event evs[64];
  for (;;) {
    ssize_t n = read(d->fd, evs, sizeof(evs));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && errno == EAGAIN) return;
    if (n <= 0) {
      ek_linux_pad_close(lp, d, q);
      return;
    }
    for (u64 i = 0; i < (u64)n / sizeof(evs[0]); i++) {
      const struct input_event *ev = &evs[i];
      if (ev->type == EV_SYN && ev->code == SYN_DROPPED) {
        d->syncing = true;
      } else if (d->syncing) {
        if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
          d->syncing = false;
          ek_linux_evdev_sync(lp, d, q);
        }
      } else if (ev->type == EV_KEY && ev->value != 2) { // 2: autorepeat
        ek_linux_evdev_key(lp, d, q, ev->code, ev->value != 0);
      } else if (ev->type == EV_ABS) {
        ek_linux_evdev_abs(lp, d, q, ev->code, ev->value);
      }
    }
  }
}

static void ek_linux_evdev_rumble(ek_linux_pad_t *d, f32 low, f32 high) {
  if (!d->ff) return;
  struct ff_effect fx = {
    .type = FF_RUMBLE,
    .id = (s16)d->ff_id,
    .u.rumble = { .strong_magnitude = (u16)(EK_CLAMP(low, 0.0f, 1.0f) * 65535.0f),
                  .weak_magnitude = (u16)(EK_CLAMP(high, 0.0f, 1.0f) * 65535.0f) },
    .replay = { .length = 0xFFFF }, // the longest the kernel allows (65 s); renewed on every change
  };
  if (ioctl(d->fd, EVIOCSFF, &fx) < 0) {
    EK_LOG(EK_LOG_DEBUG, "pad", "slot {}: rumble upload failed ({})", sp_fmt_uint(d->slot), sp_fmt_int(errno));
    return;
  }
  d->ff_id = fx.id;
  struct input_event play = { .type = EV_FF, .code = (u16)fx.id, .value = (low > 0.0f || high > 0.0f) ? 1 : 0 };
  if (write(d->fd, &play, sizeof(play)) != (ssize_t)sizeof(play)) {
    EK_LOG(EK_LOG_DEBUG, "pad", "slot {}: rumble play failed ({})", sp_fmt_uint(d->slot), sp_fmt_int(errno));
  }
}

// ---------------------------------------------------------------------------
// Scanning and polling

// Opens pads among the nodes not seen before. hidraw first, so a Sony pad's
// evdev node is known to be taken.
static void ek_linux_pads_scan(ek_linux_pads_t *lp, ek_event_queue_t *q) {
  lp->rescan = false;
  lp->next_scan_ns = ek_platform_time_ns() + EK_LINUX_PAD_SCAN_NS;
  const struct {
    const c8 *dir, *prefix;
    bool hid;
  } places[] = { { "/sys/class/hidraw", "hidraw", true }, { "/dev/input", "event", false } };
  for (u32 p = 0; p < EK_ARRAY_COUNT(places); p++) {
    DIR *dir = opendir(places[p].dir);
    if (!dir) continue;
    u64 prefix = sp_cstr_len(places[p].prefix);
    for (struct dirent *ent; (ent = readdir(dir));) {
      if (!sp_mem_is_equal(ent->d_name, places[p].prefix, prefix)) continue;
      if (ek_linux_seen(lp, ent->d_name, ent->d_ino)) continue;
      ek_linux_node_t what = places[p].hid ? ek_linux_hid_open(lp, q, ent->d_name) : ek_linux_evdev_open(lp, q, ent->d_name);
      // Open pads are skipped by path anyway; a pad's node must stay unseen,
      // so it is looked at again once the pad closes.
      if (what == EK_LINUX_NODE_IGNORE) ek_linux_remember(lp, ent->d_name, ent->d_ino);
    }
    closedir(dir);
  }
}

static ek_linux_pads_t *ek_linux_pads(ek_platform_t *p) {
  if (!p->pads) {
    ek_linux_pads_t *lp = EK_PUSH(p->arena, ek_linux_pads_t);
    lp->notify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (lp->notify >= 0) {
      inotify_add_watch(lp->notify, "/dev/input", IN_CREATE | IN_ATTRIB);
      inotify_add_watch(lp->notify, "/dev", IN_CREATE | IN_ATTRIB);
    }
    lp->rescan = true;
    p->pads = lp;
  }
  return p->pads;
}

static void ek_linux_pads_poll(ek_platform_t *p) {
  ek_linux_pads_t *lp = ek_linux_pads(p);
  if (lp->notify >= 0) {
    // Any new or changed node in /dev/input, or a new hidraw node.
    _Alignas(struct inotify_event) c8 buf[4096];
    for (;;) {
      ssize_t n = read(lp->notify, buf, sizeof(buf));
      if (n <= 0) break;
      for (ssize_t at = 0; at < n;) {
        const struct inotify_event *ev = (const struct inotify_event *)(buf + at);
        if (ev->len && (sp_mem_is_equal(ev->name, "event", 5) || sp_mem_is_equal(ev->name, "hidraw", 6))) lp->rescan = true;
        at += (ssize_t)sizeof(*ev) + ev->len;
      }
    }
  }
  if (ek_platform_time_ns() >= lp->next_scan_ns) lp->rescan = true;
  if (lp->rescan) ek_linux_pads_scan(lp, &p->events);
  for (u32 i = 0; i < EK_LINUX_PAD_DEVICES; i++) {
    ek_linux_pad_t *d = &lp->dev[i];
    if (!d->open) continue;
    if (d->hid) ek_linux_hid_read(lp, d, &p->events);
    else ek_linux_evdev_read(lp, d, &p->events);
  }
  ek_pads_flush(&lp->pads, &p->events);
}

static void ek_linux_pads_close(ek_platform_t *p) {
  ek_linux_pads_t *lp = p->pads;
  if (!lp) return;
  for (u32 i = 0; i < EK_LINUX_PAD_DEVICES; i++) {
    ek_linux_pad_t *d = &lp->dev[i];
    if (!d->open) continue;
    if (d->hid) {
      ek_ps_rumble(&d->ps, 0.0f, 0.0f);
      ek_linux_hid_send(d);
    } else {
      ek_linux_evdev_rumble(d, 0.0f, 0.0f);
    }
    close(d->fd);
    *d = (ek_linux_pad_t){0};
  }
  if (lp->notify >= 0) close(lp->notify);
  lp->notify = -1;
}

ek_pad_info_t ek_platform_pad_info(ek_platform_t *p, u32 slot) {
  return p->pads ? ek_pads_info(&p->pads->pads, slot) : (ek_pad_info_t){0};
}

void ek_platform_pad_rumble(ek_platform_t *p, u32 slot, f32 low, f32 high) {
  ek_linux_pad_t *d = p->pads ? ek_linux_pad_by_slot(p->pads, slot) : NULL;
  if (!d) return;
  if (d->hid) {
    ek_ps_rumble(&d->ps, low, high);
    ek_linux_hid_send(d);
  } else {
    ek_linux_evdev_rumble(d, low, high);
  }
}

void ek_platform_pad_light(ek_platform_t *p, u32 slot, u8 r, u8 g, u8 b) {
  ek_linux_pad_t *d = p->pads ? ek_linux_pad_by_slot(p->pads, slot) : NULL;
  if (!d || !d->hid) return;
  ek_ps_light(&d->ps, r, g, b);
  ek_linux_hid_send(d);
}
