#ifndef EK_NUMBER_H
#define EK_NUMBER_H

#include "base/ek_base.h"

// Floats as text and back, bit for bit, the same on every platform: recordings (EK_RECORD) and JSON (ek_reflect.h).
// "0.05", "-12", "3e-9", or "bits:7f800000" (16 digits for an f64) for the few that have no short decimal, infinities
// and NaN.
sp_str_t ek_f32_to_text(f32 value, c8 buf[32]);
sp_str_t ek_f64_to_text(f64 value, c8 buf[32]);
bool     ek_f32_from_text(sp_str_t text, f32 *out); // all of text, or false
bool     ek_f64_from_text(sp_str_t text, f64 *out);

#endif
