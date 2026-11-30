// Gamepad pieces every backend shares: names and labels, and the slot table
// that turns device state into PAD_* events. Backends find devices and read
// them; they report state here, and this decides what changed.

static const c8 *const ek_pad_button_names[EK_PAD_BUTTON_COUNT] = {
#define EK_PAD_BUTTON_NAME(name) #name,
  EK_PAD_BUTTONS(EK_PAD_BUTTON_NAME)
#undef EK_PAD_BUTTON_NAME
};

static const c8 *const ek_pad_axis_names[EK_PAD_AXIS_COUNT] = {
#define EK_PAD_AXIS_NAME(name) #name,
  EK_PAD_AXES(EK_PAD_AXIS_NAME)
#undef EK_PAD_AXIS_NAME
};

static const c8 *const ek_pad_kind_names[EK_PAD_KIND_COUNT] = {
#define EK_PAD_KIND_NAME(name) #name,
  EK_PAD_KINDS(EK_PAD_KIND_NAME)
#undef EK_PAD_KIND_NAME
};

const c8 *ek_pad_button_name(ek_pad_button_t button) {
  return (u32)button < EK_PAD_BUTTON_COUNT ? ek_pad_button_names[button] : "INVALID";
}

const c8 *ek_pad_axis_name(ek_pad_axis_t axis) {
  return (u32)axis < EK_PAD_AXIS_COUNT ? ek_pad_axis_names[axis] : "INVALID";
}

const c8 *ek_pad_kind_name(ek_pad_kind_t kind) {
  return (u32)kind < EK_PAD_KIND_COUNT ? ek_pad_kind_names[kind] : "INVALID";
}

// Printed labels, in EK_PAD_BUTTONS order.
static const c8 *const ek_pad_labels_generic[EK_PAD_BUTTON_COUNT] = {
  "South", "East", "West", "North", "Back", "Guide", "Start", "Left Stick", "Right Stick", "Left Shoulder",
  "Right Shoulder", "Left Trigger", "Right Trigger", "Up", "Down", "Left", "Right", "Touchpad", "Misc",
  "Left Paddle 1", "Right Paddle 1", "Left Paddle 2", "Right Paddle 2", "Touch 1", "Touch 2",
};
static const c8 *const ek_pad_labels_xbox[EK_PAD_BUTTON_COUNT] = {
  "A", "B", "X", "Y", "View", "Xbox", "Menu", "LS", "RS", "LB", "RB", "LT", "RT", "Up", "Down", "Left", "Right",
  "Touchpad", "Share", "P3", "P1", "P4", "P2", "Touch 1", "Touch 2",
};
static const c8 *const ek_pad_labels_ps4[EK_PAD_BUTTON_COUNT] = {
  "Cross", "Circle", "Square", "Triangle", "Share", "PS", "Options", "L3", "R3", "L1", "R1", "L2", "R2", "Up",
  "Down", "Left", "Right", "Touchpad", "Misc", "Left Paddle", "Right Paddle", "Left Fn", "Right Fn", "Touch 1",
  "Touch 2",
};
static const c8 *const ek_pad_labels_ps5[EK_PAD_BUTTON_COUNT] = {
  "Cross", "Circle", "Square", "Triangle", "Create", "PS", "Options", "L3", "R3", "L1", "R1", "L2", "R2", "Up",
  "Down", "Left", "Right", "Touchpad", "Mute", "Left Paddle", "Right Paddle", "Left Fn", "Right Fn", "Touch 1",
  "Touch 2",
};
// Nintendo puts B at the bottom and A on the right.
static const c8 *const ek_pad_labels_switch[EK_PAD_BUTTON_COUNT] = {
  "B", "A", "Y", "X", "-", "Home", "+", "LS", "RS", "L", "R", "ZL", "ZR", "Up", "Down", "Left", "Right",
  "Touchpad", "Capture", "Left Paddle 1", "Right Paddle 1", "Left Paddle 2", "Right Paddle 2", "Touch 1", "Touch 2",
};

const c8 *ek_pad_button_label(ek_pad_kind_t kind, ek_pad_button_t button) {
  if ((u32)button >= EK_PAD_BUTTON_COUNT) return "?";
  switch (kind) {
    case EK_PAD_KIND_XBOX:   return ek_pad_labels_xbox[button];
    case EK_PAD_KIND_PS4:    return ek_pad_labels_ps4[button];
    case EK_PAD_KIND_PS5:    return ek_pad_labels_ps5[button];
    case EK_PAD_KIND_SWITCH: return ek_pad_labels_switch[button];
    default:                 return ek_pad_labels_generic[button];
  }
}

// The kind a USB vendor id suggests, for backends without anything better.
ek_pad_kind_t ek_pad_kind_from_vendor(u16 vendor) {
  switch (vendor) {
    case 0x045E: return EK_PAD_KIND_XBOX;   // Microsoft
    case 0x054C: return EK_PAD_KIND_PS5;    // Sony: refined by product where the backend knows it
    case 0x057E: return EK_PAD_KIND_SWITCH; // Nintendo
    default:     return EK_PAD_KIND_GENERIC;
  }
}

// ---------------------------------------------------------------------------
// Slots


// A stable id for a device from what identifies it (serial, MAC, path).
u64 ek_pads_identity(const void *data, u64 size) {
  const u8 *p = data;
  u64 h = 1469598103934665603ull; // FNV-1a
  for (u64 i = 0; i < size; i++) h = (h ^ p[i]) * 1099511628211ull;
  return h ? h : 1u;
}

// Gives the device a slot: the one it had before if that is free, else one no
// device has used, else any free one. EK_PAD_SLOTS when all are taken.
u32 ek_pads_attach(ek_pads_t *pads, ek_event_queue_t *q, u64 identity, const ek_pad_info_t *info) {
  u32 slot = EK_PAD_SLOTS;
  for (u32 i = 0; i < EK_PAD_SLOTS && slot == EK_PAD_SLOTS; i++) {
    if (!pads->slots[i].used && pads->slots[i].identity == identity) slot = i;
  }
  for (u32 i = 0; i < EK_PAD_SLOTS && slot == EK_PAD_SLOTS; i++) {
    if (!pads->slots[i].used && !pads->slots[i].identity) slot = i;
  }
  for (u32 i = 0; i < EK_PAD_SLOTS && slot == EK_PAD_SLOTS; i++) {
    if (!pads->slots[i].used) slot = i;
  }
  if (slot == EK_PAD_SLOTS) {
    EK_LOG(EK_LOG_WARN, "pad", "{}: all {} slots taken; ignoring it", sp_fmt_cstr(info->name), sp_fmt_uint(EK_PAD_SLOTS));
    return slot;
  }
  ek_pad_slot_t *s = &pads->slots[slot];
  *s = (ek_pad_slot_t){ .used = true, .identity = identity, .info = *info };
  s->info.connected = true;
  EK_LOG(EK_LOG_INFO, "pad", "slot {}: {} connected ({})", sp_fmt_uint(slot), sp_fmt_cstr(s->info.name),
         sp_fmt_cstr(ek_pad_kind_name(s->info.kind)));
  ek_event_push(q, (ek_event_t){ .type = EK_EVENT_PAD_CONNECTED,
                                 .pad = { .slot = slot, .kind = s->info.kind, .caps = s->info.caps } });
  return slot;
}

void ek_pads_button(ek_pads_t *pads, ek_event_queue_t *q, u32 slot, ek_pad_button_t button, bool down) {
  if (slot >= EK_PAD_SLOTS || !pads->slots[slot].used || (u32)button >= EK_PAD_BUTTON_COUNT) return;
  ek_pad_slot_t *s = &pads->slots[slot];
  if (s->buttons[button] == down) return;
  s->buttons[button] = down;
  ek_event_push(q, (ek_event_t){ .type = down ? EK_EVENT_PAD_DOWN : EK_EVENT_PAD_UP,
                                 .pad = { .slot = slot, .index = (u32)button } });
}

// Axes report their latest value at the next flush, so a pad that sends
// reports faster than frames costs one event per axis per poll.
void ek_pads_axis(ek_pads_t *pads, u32 slot, ek_pad_axis_t axis, f32 value) {
  if (slot >= EK_PAD_SLOTS || !pads->slots[slot].used || (u32)axis >= EK_PAD_AXIS_COUNT) return;
  pads->slots[slot].axes[axis] = value;
}

void ek_pads_flush(ek_pads_t *pads, ek_event_queue_t *q) {
  for (u32 slot = 0; slot < EK_PAD_SLOTS; slot++) {
    ek_pad_slot_t *s = &pads->slots[slot];
    if (!s->used) continue;
    for (u32 a = 0; a < EK_PAD_AXIS_COUNT; a++) {
      if (s->axes[a] == s->sent[a]) continue;
      s->sent[a] = s->axes[a];
      ek_event_push(q, (ek_event_t){ .type = EK_EVENT_PAD_AXIS, .pad = { .slot = slot, .index = a, .value = s->axes[a] } });
    }
  }
}

// Lets go of held buttons, then reports the pad gone. The slot remembers the
// device, for when it comes back.
void ek_pads_detach(ek_pads_t *pads, ek_event_queue_t *q, u32 slot) {
  if (slot >= EK_PAD_SLOTS || !pads->slots[slot].used) return;
  ek_pad_slot_t *s = &pads->slots[slot];
  for (u32 b = 0; b < EK_PAD_BUTTON_COUNT; b++) ek_pads_button(pads, q, slot, (ek_pad_button_t)b, false);
  EK_LOG(EK_LOG_INFO, "pad", "slot {}: {} disconnected", sp_fmt_uint(slot), sp_fmt_cstr(s->info.name));
  ek_event_push(q, (ek_event_t){ .type = EK_EVENT_PAD_DISCONNECTED, .pad = { .slot = slot } });
  u64 identity = s->identity;
  *s = (ek_pad_slot_t){ .identity = identity };
}

ek_pad_info_t ek_pads_info(const ek_pads_t *pads, u32 slot) {
  return slot < EK_PAD_SLOTS && pads->slots[slot].used ? pads->slots[slot].info : (ek_pad_info_t){0};
}

// The d-pad from a hat value: 0 up, then clockwise in eighths; 8 or more centred.
void ek_pads_hat8(ek_pads_t *pads, ek_event_queue_t *q, u32 slot, u32 hat) {
  bool up = hat == 7 || hat == 0 || hat == 1;
  bool right = hat >= 1 && hat <= 3;
  bool down = hat >= 3 && hat <= 5;
  bool left = hat >= 5 && hat <= 7;
  ek_pads_button(pads, q, slot, EK_PAD_DPAD_UP, up);
  ek_pads_button(pads, q, slot, EK_PAD_DPAD_RIGHT, right);
  ek_pads_button(pads, q, slot, EK_PAD_DPAD_DOWN, down);
  ek_pads_button(pads, q, slot, EK_PAD_DPAD_LEFT, left);
}
