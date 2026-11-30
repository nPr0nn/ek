// Sony DualShock 4 and DualSense over raw HID (Linux hidraw, Windows HID):
// everything the pads have, not just what a generic driver exposes. Pure
// report parsing and building; the backends move the bytes.
//
// Report layouts as documented by the Linux hid-playstation driver and SDL's
// HIDAPI drivers (references/SDL, read for the protocol, not copied):
//
//   DualSense  input:  USB 0x01 (64 bytes, state from byte 1); Bluetooth 0x31 (78, state from byte 2),
//                      or 0x01 (10) before the pad switches to full reports
//              output: USB 0x02 (48, effects from byte 1); Bluetooth 0x31 (78, effects from byte 3, CRC)
//              feature 0x05: IMU calibration (41 bytes); reading it switches Bluetooth pads to full reports
//   DualShock 4 input:  USB 0x01 (64, state from byte 1); Bluetooth 0x11 (78, state from byte 3), or 0x01 (10)
//              output: USB 0x05 (32); Bluetooth 0x11 (78, CRC)
//              feature: calibration 0x02 on USB, 0x05 on Bluetooth (37 / 41 bytes)
//
// Bluetooth output reports end in a CRC-32 of a 0xA2 header byte and the report.



// Lightbar colour and player lights (the DualSense's five dots) by slot.
static const u8 ek_ps_player_colors[EK_PAD_SLOTS][3] = {
  { 0, 0, 64 }, { 64, 0, 0 }, { 0, 64, 0 }, { 32, 0, 32 }, { 64, 24, 0 }, { 0, 32, 32 }, { 32, 32, 0 }, { 32, 32, 32 },
};
static const u8 ek_ps_player_lights[EK_PAD_SLOTS] = { 0x04, 0x0A, 0x15, 0x1B, 0x1F, 0x1F, 0x1F, 0x1F };

#define EK_PS_DEG_TO_RAD 0.017453292519943295f
#define EK_PS_GRAVITY 9.80665f

ek_pad_kind_t ek_ps_kind(u16 vendor, u16 product) {
  if (vendor != EK_PS_VENDOR) return EK_PAD_KIND_UNKNOWN;
  switch (product) {
    case 0x05C4: case 0x09CC: case 0x0BA0: return EK_PAD_KIND_PS4; // DualShock 4 v1, v2, wireless adapter
    case 0x0CE6: case 0x0DF2:              return EK_PAD_KIND_PS5; // DualSense, DualSense Edge
    default:                               return EK_PAD_KIND_UNKNOWN;
  }
}

u32 ek_ps_caps(void) {
  return EK_PAD_CAP_RUMBLE | EK_PAD_CAP_LIGHT | EK_PAD_CAP_MOTION | EK_PAD_CAP_TOUCHPAD;
}

// Defaults until (or without) calibration: about 16 counts per degree per
// second on both pads, 8192 counts per g.
void ek_ps_init(ek_ps_t *ps, ek_pad_kind_t kind, bool bluetooth, u32 slot) {
  *ps = (ek_ps_t){ .kind = kind, .bluetooth = bluetooth, .slot = slot };
  for (u32 i = 0; i < 3; i++) ps->cal[i] = (ek_ps_cal_t){ 0.0f, EK_PS_DEG_TO_RAD / 16.0f };
  for (u32 i = 3; i < 6; i++) ps->cal[i] = (ek_ps_cal_t){ 0.0f, EK_PS_GRAVITY / 8192.0f };
  ps->r = ek_ps_player_colors[slot % EK_PAD_SLOTS][0];
  ps->g = ek_ps_player_colors[slot % EK_PAD_SLOTS][1];
  ps->b = ek_ps_player_colors[slot % EK_PAD_SLOTS][2];
  ps->output_dirty = true;
}

// The calibration feature report to ask for, and its size.
u8 ek_ps_calibration_id(const ek_ps_t *ps) {
  return ps->kind == EK_PAD_KIND_PS4 && !ps->bluetooth ? 0x02 : 0x05;
}

static s16 ek_ps_s16(const u8 *p) {
  return (s16)(u16)((u32)p[0] | (u32)p[1] << 8);
}

static f32 ek_ps_absf(f32 v) {
  return v < 0.0f ? -v : v;
}

// data: the feature report, report id first. Bad calibrations (some clones
// send zeros) keep the defaults.
void ek_ps_calibrate(ek_ps_t *ps, const u8 *data, u64 len) {
  if (len < 35) return;
  f32 bias[3] = { ek_ps_s16(data + 1), ek_ps_s16(data + 3), ek_ps_s16(data + 5) };
  f32 plus[3], minus[3];
  if (ps->kind == EK_PAD_KIND_PS4 && ps->bluetooth) { // all plus values, then all minus values
    for (u32 i = 0; i < 3; i++) {
      plus[i] = ek_ps_s16(data + 7 + 2 * i);
      minus[i] = ek_ps_s16(data + 13 + 2 * i);
    }
  } else { // plus and minus in pairs
    for (u32 i = 0; i < 3; i++) {
      plus[i] = ek_ps_s16(data + 7 + 4 * i);
      minus[i] = ek_ps_s16(data + 9 + 4 * i);
    }
  }
  f32 speed = (f32)ek_ps_s16(data + 19) + (f32)ek_ps_s16(data + 21); // degrees per second, plus + minus
  ek_ps_cal_t cal[6];
  bool ok = true;
  for (u32 i = 0; i < 3; i++) {
    f32 range = ek_ps_absf(plus[i] - bias[i]) + ek_ps_absf(minus[i] - bias[i]);
    f32 counts_per_dps = range > 0.0f && speed > 0.0f ? range / speed : 0.0f;
    ok &= ek_ps_absf(bias[i]) <= 1024.0f && counts_per_dps > 8.0f && counts_per_dps < 32.0f;
    cal[i] = (ek_ps_cal_t){ bias[i], counts_per_dps > 0.0f ? EK_PS_DEG_TO_RAD / counts_per_dps : 0.0f };
  }
  for (u32 i = 0; i < 3; i++) {
    f32 hi = ek_ps_s16(data + 23 + 4 * i), lo = ek_ps_s16(data + 25 + 4 * i);
    f32 range_2g = hi - lo;
    ok &= range_2g > 8192.0f && range_2g < 32768.0f;
    cal[3 + i] = (ek_ps_cal_t){ hi - range_2g * 0.5f, range_2g > 0.0f ? 2.0f * EK_PS_GRAVITY / range_2g : 0.0f };
  }
  if (!ok) {
    EK_LOG(EK_LOG_DEBUG, "pad", "slot {}: implausible motion calibration; using defaults", sp_fmt_uint(ps->slot));
    return;
  }
  EK_MEM_COPY(ps->cal, cal, sizeof(cal));
}

static f32 ek_ps_stick(u8 v) {
  return ((f32)v * 2.0f - 255.0f) / 255.0f;
}

// The state block shared by both pads' full reports, from the sticks on.
// Offsets differ: the DualSense moved buttons after the triggers.
typedef struct {
  u32 buttons, triggers, motion, touch;
} ek_ps_layout_t;

static const ek_ps_layout_t ek_ps_layout_ps4 = { .buttons = 4, .triggers = 7, .motion = 12, .touch = 34 };
static const ek_ps_layout_t ek_ps_layout_ps5 = { .buttons = 7, .triggers = 4, .motion = 15, .touch = 32 };

static void ek_ps_state(ek_ps_t *ps, ek_pads_t *pads, ek_event_queue_t *q, const u8 *s, u64 len, ek_ps_layout_t at,
                        bool full) {
  u32 slot = ps->slot;
  if (len < EK_MAX(at.buttons + 3u, at.triggers + 2u)) return;
  ek_pads_axis(pads, slot, EK_PAD_AXIS_LEFT_X, ek_ps_stick(s[0]));
  ek_pads_axis(pads, slot, EK_PAD_AXIS_LEFT_Y, ek_ps_stick(s[1]));
  ek_pads_axis(pads, slot, EK_PAD_AXIS_RIGHT_X, ek_ps_stick(s[2]));
  ek_pads_axis(pads, slot, EK_PAD_AXIS_RIGHT_Y, ek_ps_stick(s[3]));
  ek_pads_axis(pads, slot, EK_PAD_AXIS_LEFT_TRIGGER, (f32)s[at.triggers] / 255.0f);
  ek_pads_axis(pads, slot, EK_PAD_AXIS_RIGHT_TRIGGER, (f32)s[at.triggers + 1] / 255.0f);

  u8 b0 = s[at.buttons], b1 = s[at.buttons + 1], b2 = s[at.buttons + 2];
  ek_pads_hat8(pads, q, slot, b0 & 0x0Fu);
  ek_pads_button(pads, q, slot, EK_PAD_WEST, b0 & 0x10u);
  ek_pads_button(pads, q, slot, EK_PAD_SOUTH, b0 & 0x20u);
  ek_pads_button(pads, q, slot, EK_PAD_EAST, b0 & 0x40u);
  ek_pads_button(pads, q, slot, EK_PAD_NORTH, b0 & 0x80u);
  ek_pads_button(pads, q, slot, EK_PAD_LEFT_SHOULDER, b1 & 0x01u);
  ek_pads_button(pads, q, slot, EK_PAD_RIGHT_SHOULDER, b1 & 0x02u);
  ek_pads_button(pads, q, slot, EK_PAD_LEFT_TRIGGER, b1 & 0x04u);
  ek_pads_button(pads, q, slot, EK_PAD_RIGHT_TRIGGER, b1 & 0x08u);
  ek_pads_button(pads, q, slot, EK_PAD_BACK, b1 & 0x10u);
  ek_pads_button(pads, q, slot, EK_PAD_START, b1 & 0x20u);
  ek_pads_button(pads, q, slot, EK_PAD_LEFT_STICK, b1 & 0x40u);
  ek_pads_button(pads, q, slot, EK_PAD_RIGHT_STICK, b1 & 0x80u);
  ek_pads_button(pads, q, slot, EK_PAD_GUIDE, b2 & 0x01u);
  ek_pads_button(pads, q, slot, EK_PAD_TOUCHPAD, b2 & 0x02u);
  if (ps->kind == EK_PAD_KIND_PS5) {
    ek_pads_button(pads, q, slot, EK_PAD_MISC, b2 & 0x04u);          // mute
    ek_pads_button(pads, q, slot, EK_PAD_LEFT_PADDLE2, b2 & 0x10u);  // Edge: function buttons
    ek_pads_button(pads, q, slot, EK_PAD_RIGHT_PADDLE2, b2 & 0x20u);
    ek_pads_button(pads, q, slot, EK_PAD_LEFT_PADDLE1, b2 & 0x40u);  // Edge: back paddles
    ek_pads_button(pads, q, slot, EK_PAD_RIGHT_PADDLE1, b2 & 0x80u);
  }
  if (!full || len < at.touch + 8u) return;

  for (u32 i = 0; i < 6; i++) {
    f32 raw = ek_ps_s16(s + at.motion + 2 * i);
    ek_pads_axis(pads, slot, (ek_pad_axis_t)(EK_PAD_AXIS_GYRO_X + i), (raw - ps->cal[i].bias) * ps->cal[i].scale);
  }
  // Two fingers: a contact byte (high bit clear while touching), then 12-bit x and y.
  f32 width = 1920.0f, height = ps->kind == EK_PAD_KIND_PS5 ? 1070.0f : 942.0f;
  for (u32 f = 0; f < 2; f++) {
    const u8 *t = s + at.touch + 4 * f;
    bool down = !(t[0] & 0x80u);
    u32 x = (u32)t[1] | ((u32)t[2] & 0x0Fu) << 8;
    u32 y = (u32)t[2] >> 4 | (u32)t[3] << 4;
    ek_pads_button(pads, q, slot, f ? EK_PAD_TOUCH2 : EK_PAD_TOUCH1, down);
    if (down) {
      ek_pads_axis(pads, slot, f ? EK_PAD_AXIS_TOUCH2_X : EK_PAD_AXIS_TOUCH1_X, EK_MIN((f32)x / width, 1.0f));
      ek_pads_axis(pads, slot, f ? EK_PAD_AXIS_TOUCH2_Y : EK_PAD_AXIS_TOUCH1_Y, EK_MIN((f32)y / height, 1.0f));
    }
  }
}

// An input report, report id first.
void ek_ps_input(ek_ps_t *ps, ek_pads_t *pads, ek_event_queue_t *q, const u8 *data, u64 len) {
  if (len < 10) return;
  bool ps5 = ps->kind == EK_PAD_KIND_PS5;
  ek_ps_layout_t full = ps5 ? ek_ps_layout_ps5 : ek_ps_layout_ps4;
  // The 10-byte Bluetooth report both pads send before full reports: the
  // DualShock 4 layout without motion or touch.
  if (data[0] == 0x01 && len < 64) {
    ek_ps_state(ps, pads, q, data + 1, len - 1, ek_ps_layout_ps4, false);
  } else if (data[0] == 0x01) {
    ek_ps_state(ps, pads, q, data + 1, len - 1, full, true);
  } else if (ps5 && data[0] == 0x31) {
    ek_ps_state(ps, pads, q, data + 2, len - 2, full, true);
  } else if (!ps5 && data[0] >= 0x11 && data[0] <= 0x19) {
    ek_ps_state(ps, pads, q, data + 3, len - 3, full, true);
  }
}

// Whether an input report came over Bluetooth, for backends that can't ask
// the transport (Windows).
bool ek_ps_is_bluetooth_report(const ek_ps_t *ps, const u8 *data, u64 len) {
  if (!len) return false;
  if (data[0] == 0x01) return len < 64; // the short report only comes over Bluetooth
  return ps->kind == EK_PAD_KIND_PS5 ? data[0] == 0x31 : data[0] >= 0x11 && data[0] <= 0x19;
}

static void ek_ps_le32(u8 *p, u32 v) {
  for (u32 i = 0; i < 4; i++) p[i] = (u8)(v >> (8 * i));
}

// The effects report for the current outputs; its size (0: nothing to send).
u64 ek_ps_output(ek_ps_t *ps, u8 out[EK_PS_REPORT_MAX]) {
  if (!ps->output_dirty) return 0;
  ps->output_dirty = false;
  EK_MEM_ZERO(out, EK_PS_REPORT_MAX);
  u64 size;
  if (ps->kind == EK_PAD_KIND_PS5) {
    u8 *fx;
    if (ps->bluetooth) {
      out[0] = 0x31;
      out[1] = 0x00; // sequence tag
      out[2] = 0x10; // fixed
      fx = out + 3;
      size = 78;
    } else {
      out[0] = 0x02;
      fx = out + 1;
      size = 48;
    }
    // Rumble emulation on, audio haptics off; motors at half strength, as
    // Xbox pads feel.
    fx[0] = 0x01 | 0x02;
    fx[2] = (u8)(ps->rumble_high >> 1);
    fx[3] = (u8)(ps->rumble_low >> 1);
    fx[1] = 0x04 | 0x10; // lightbar colour, player lights
    fx[43] = ek_ps_player_lights[ps->slot % EK_PAD_SLOTS];
    fx[44] = ps->r;
    fx[45] = ps->g;
    fx[46] = ps->b;
  } else {
    u8 *fx;
    if (ps->bluetooth) {
      out[0] = 0x11;
      out[1] = 0xC0; // HID + CRC
      out[3] = 0x03; // rumble, lightbar
      fx = out + 6;
      size = 78;
    } else {
      out[0] = 0x05;
      out[1] = 0x03;
      fx = out + 4;
      size = 32;
    }
    fx[0] = ps->rumble_high;
    fx[1] = ps->rumble_low;
    fx[2] = ps->r;
    fx[3] = ps->g;
    fx[4] = ps->b;
  }
  if (ps->bluetooth) {
    u8 header = 0xA2;
    u32 crc = ek_crc32(ek_crc32(0, &header, 1), out, size - 4);
    ek_ps_le32(out + size - 4, crc);
  }
  return size;
}

void ek_ps_rumble(ek_ps_t *ps, f32 low, f32 high) {
  u8 l = (u8)(EK_CLAMP(low, 0.0f, 1.0f) * 255.0f + 0.5f), h = (u8)(EK_CLAMP(high, 0.0f, 1.0f) * 255.0f + 0.5f);
  if (l == ps->rumble_low && h == ps->rumble_high) return;
  ps->rumble_low = l;
  ps->rumble_high = h;
  ps->output_dirty = true;
}

void ek_ps_light(ek_ps_t *ps, u8 r, u8 g, u8 b) {
  if (r == ps->r && g == ps->g && b == ps->b) return;
  ps->r = r;
  ps->g = g;
  ps->b = b;
  ps->output_dirty = true;
}
