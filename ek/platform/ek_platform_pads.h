#ifndef EK_PLATFORM_PADS_H
#define EK_PLATFORM_PADS_H

#include "platform/ek_platform.h"

// For platform backends only: the gamepad slot table every backend reports
// into (ek_platform_pads.c), and the Sony HID driver (ek_platform_playstation.c).

typedef struct {
  bool used;     // a device holds the slot now
  u64 identity;  // the device that last held it (kept after it leaves); 0: never used
  ek_pad_info_t info;
  bool buttons[EK_PAD_BUTTON_COUNT]; // as last reported
  f32 axes[EK_PAD_AXIS_COUNT];       // the latest value
  f32 sent[EK_PAD_AXIS_COUNT];       // as last reported
} ek_pad_slot_t;

typedef struct {
  ek_pad_slot_t slots[EK_PAD_SLOTS];
} ek_pads_t;

ek_pad_kind_t ek_pad_kind_from_vendor(u16 vendor);
u64 ek_pads_identity(const void *data, u64 size);
u32 ek_pads_attach(ek_pads_t *pads, ek_event_queue_t *q, u64 identity, const ek_pad_info_t *info);
void ek_pads_button(ek_pads_t *pads, ek_event_queue_t *q, u32 slot, ek_pad_button_t button, bool down);
void ek_pads_axis(ek_pads_t *pads, u32 slot, ek_pad_axis_t axis, f32 value);
void ek_pads_flush(ek_pads_t *pads, ek_event_queue_t *q);
void ek_pads_detach(ek_pads_t *pads, ek_event_queue_t *q, u32 slot);
ek_pad_info_t ek_pads_info(const ek_pads_t *pads, u32 slot);
void ek_pads_hat8(ek_pads_t *pads, ek_event_queue_t *q, u32 slot, u32 hat);

#define EK_PS_VENDOR 0x054Cu
#define EK_PS_REPORT_MAX 80u

typedef struct {
  f32 bias, scale; // value = (raw - bias) * scale, in the axis's units
} ek_ps_cal_t;

typedef struct {
  ek_pad_kind_t kind; // PS4 or PS5
  bool bluetooth;
  ek_ps_cal_t cal[6]; // gyro x y z (rad/s), accel x y z (m/s^2)
  u32 slot;
  // Outputs, sent whenever they change.
  u8 rumble_low, rumble_high; // big (low-frequency) and small motors, 0..255
  u8 r, g, b;
  bool output_dirty;
} ek_ps_t;

ek_pad_kind_t ek_ps_kind(u16 vendor, u16 product);
u32 ek_ps_caps(void);
void ek_ps_init(ek_ps_t *ps, ek_pad_kind_t kind, bool bluetooth, u32 slot);
u8 ek_ps_calibration_id(const ek_ps_t *ps);
void ek_ps_calibrate(ek_ps_t *ps, const u8 *data, u64 len);
void ek_ps_input(ek_ps_t *ps, ek_pads_t *pads, ek_event_queue_t *q, const u8 *data, u64 len);
u64 ek_ps_output(ek_ps_t *ps, u8 out[EK_PS_REPORT_MAX]);
void ek_ps_rumble(ek_ps_t *ps, f32 low, f32 high);
void ek_ps_light(ek_ps_t *ps, u8 r, u8 g, u8 b);
bool ek_ps_is_bluetooth_report(const ek_ps_t *ps, const u8 *data, u64 len);

#endif
