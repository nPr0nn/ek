// The built-in widgets (ek_ui.h): each makes a few boxes with the theme's
// look, tagged with what they are (kinds, for skins), and returns the signal
// of the one that takes the mouse. Pure, like the core. Unity fragment after
// ek_ui_core.c; text fields are ek_ui_text.c's, popups and menus
// ek_ui_popup.c's, windows, tabs and docks ek_ui_window.c's.

// Controls' height (logical pixels): the theme's, or from the font.
static f32 ek_ui_row_h(ek_ui_t *ui) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  return t->row_height > 0.0f ? t->row_height : ek_floorf(t->font_size * 1.75f + 0.5f);
}

static ek_ui_box_t *ek_ui_parent(ek_ui_t *ui) {
  return ek_ui_at(ui, ui->stack[ui->depth - 1u]);
}

// The flags of something you press: mouse, keyboard and pad, with the theme's effects.
#define EK_UI_PRESSABLE (EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | EK_UI_ACTIVE_EFFECTS)

// A widget's label on its left; in a form, in the form's column (there even when empty).
static void ek_ui_label_left(ek_ui_t *ui, sp_str_t text) {
  u32 group = ui->form_depth ? ui->forms[ui->form_depth - 1u] : 0u;
  if (!text.len && !group) return;
  ek_ui_text_box(ui, (sp_str_t){0}, text, NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP, .same_width = group });
}


void ek_ui_label(ek_ui_t *ui, sp_str_t text) {
  ek_ui_text_box(ui, (sp_str_t){0}, text, NULL, NULL);
}

void ek_ui_labelf(ek_ui_t *ui, const char *fmt, ...) {
  c8 buf[1024];
  va_list args;
  va_start(args, fmt);
  sp_str_r s = sp_fmt_buf_v(buf, sizeof(buf), sp_cstr_as_str(fmt), args);
  va_end(args);
  if (!s.err) ek_ui_label(ui, s.value);
}

void ek_ui_text_weak(ek_ui_t *ui, sp_str_t text) {
  ek_ui_text_box(ui, (sp_str_t){0}, text, &(ek_ui_text_style_t){ .color = ek_ui_theme(ui)->text_weak }, NULL);
}

void ek_ui_text_colored(ek_ui_t *ui, sp_str_t text, ek_color_t color) {
  ek_ui_text_box(ui, (sp_str_t){0}, text, &(ek_ui_text_style_t){ .color = color }, NULL);
}

void ek_ui_heading(ek_ui_t *ui, sp_str_t text) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_text_box(ui, (sp_str_t){0}, text, &(ek_ui_text_style_t){ .size = t->font_size * 1.3f },
                 &(ek_ui_box_desc_t){ .padding = { 0, 0, 4, 2 } });
}

// A button's box: label and icon inside, centred.
static ek_ui_signal_t ek_ui_button_impl(ek_ui_t *ui, sp_str_t key, ek_ui_icon_t icon, sp_str_t label, bool accent) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 h = ek_ui_row_h(ui);
  bool icon_only = icon != EK_UI_ICON_NONE && !label.len;
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = icon_only ? EK_UI_FIXED(h) : EK_UI_FIT(), .height = EK_UI_FIXED(h),
    .padding = EK_UI_PAD_XY(icon_only ? 0.0f : t->padding * 1.25f, 0), .gap = 6,
    .radius = t->radius, .border = accent ? ek_ui_mix(t->accent, t->hover, 0.25f) : t->border, .border_width = t->border_width,
    .background = accent ? t->accent : t->button, .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
    .flags = EK_UI_PRESSABLE, .kind = EK_UI_KIND_BUTTON, .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  ek_color_t fg = accent ? t->accent_text : t->text;
  if (icon != EK_UI_ICON_NONE) {
    f32 is = EK_MIN(h * 0.6f, t->font_size * 1.1f);
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is), .icon = icon, .icon_t = 1, .icon_color = fg, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  if (label.len) {
    ek_ui_text_box(ui, (sp_str_t){0}, label, &(ek_ui_text_style_t){ .color = fg }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  }
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_button(ek_ui_t *ui, sp_str_t label) {
  return ek_ui_button_impl(ui, label, EK_UI_ICON_NONE, ek_ui_display(label), false);
}

ek_ui_signal_t ek_ui_button_accent(ek_ui_t *ui, sp_str_t label) {
  return ek_ui_button_impl(ui, label, EK_UI_ICON_NONE, ek_ui_display(label), true);
}

ek_ui_signal_t ek_ui_button_icon(ek_ui_t *ui, sp_str_t key, ek_ui_icon_t icon, sp_str_t label) {
  return ek_ui_button_impl(ui, key, icon, label, false);
}

// A row that toggles on click: the mark box, then the label.
static ek_ui_box_t *ek_ui_choice_row(ek_ui_t *ui, sp_str_t label, ek_ui_kind_t kind, ek_ui_signal_t *s) {
  ek_ui_box_t *row = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
    .height = EK_UI_FIXED(ek_ui_row_h(ui)), .gap = 7, .align_y = EK_UI_ALIGN_CENTER, .padding = EK_UI_PAD_XY(2, 0),
    .radius = ek_ui_theme(ui)->radius, .flags = EK_UI_CLICKABLE | EK_UI_NAV, .kind = kind, .cursor = EK_CURSOR_HAND });
  *s = ek_ui_signal(ui, row);
  return row;
}

static void ek_ui_choice_label(ek_ui_t *ui, sp_str_t label) {
  sp_str_t text = ek_ui_display(label);
  if (text.len) ek_ui_text_box(ui, (sp_str_t){0}, text, NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
}

ek_ui_signal_t ek_ui_checkbox(ek_ui_t *ui, sp_str_t label, bool *value) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_signal_t s;
  ek_ui_box_t *row = ek_ui_choice_row(ui, label, EK_UI_KIND_CHECKBOX, &s);
  if (s.clicked && value) {
    *value = !*value;
    s.changed = true;
  }
  f32 on = ek_ui_animate(ui, row, value && *value ? 1.0f : 0.0f);
  f32 box = EK_MIN(16.0f, ek_ui_row_h(ui) - 6.0f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(box), .height = EK_UI_FIXED(box), .radius = t->radius,
    .background = ek_ui_mix(ek_ui_mix(t->field, t->button, row->hot), t->accent, on),
    .border = ek_ui_mix(ek_ui_mix(t->border, t->text_weak, row->hot * 0.5f), t->accent, on), .border_width = t->border_width,
    .icon = EK_UI_ICON_CHECK, .icon_color = t->accent_text, .icon_t = on, .kind = EK_UI_KIND_CHECKBOX });
  ek_ui_box_end(ui);
  ek_ui_choice_label(ui, label);
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_toggle(ek_ui_t *ui, sp_str_t label, bool *value) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_signal_t s;
  ek_ui_box_t *row = ek_ui_choice_row(ui, label, EK_UI_KIND_TOGGLE, &s);
  if (s.clicked && value) {
    *value = !*value;
    s.changed = true;
  }
  f32 on = ek_ui_animate(ui, row, value && *value ? 1.0f : 0.0f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(32), .height = EK_UI_FIXED(18), .radius = 9,
    .background = ek_ui_mix(ek_ui_mix(t->field, t->button, row->hot), t->accent, on),
    .border = ek_ui_mix(t->border, t->accent, on), .border_width = t->border_width, .kind = EK_UI_KIND_TOGGLE });
  // The knob slides from left to right.
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(12), .height = EK_UI_FIXED(12), .radius = 6, .background = ek_ui_mix(t->text_weak, t->accent_text, on),
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_CENTER, .to = EK_UI_LEFT_CENTER, .offset = { 3.0f + on * 14.0f, 0 } },
    .kind = EK_UI_KIND_TOGGLE_KNOB });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_choice_label(ui, label);
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_radio(ek_ui_t *ui, sp_str_t label, u32 *value, u32 option) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_signal_t s;
  ek_ui_box_t *row = ek_ui_choice_row(ui, label, EK_UI_KIND_RADIO, &s);
  if (s.clicked && value && *value != option) {
    *value = option;
    s.changed = true;
  }
  f32 on = ek_ui_animate(ui, row, value && *value == option ? 1.0f : 0.0f);
  f32 box = EK_MIN(16.0f, ek_ui_row_h(ui) - 6.0f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(box), .height = EK_UI_FIXED(box), .radius = box * 0.5f,
    .background = ek_ui_mix(t->field, t->button, row->hot),
    .border = ek_ui_mix(ek_ui_mix(t->border, t->text_weak, row->hot * 0.5f), t->accent, on), .border_width = 1.5f,
    .icon = EK_UI_ICON_DOT, .icon_color = t->accent, .icon_t = on * 0.55f, .kind = EK_UI_KIND_RADIO });
  ek_ui_box_end(ui);
  ek_ui_choice_label(ui, label);
  ek_ui_box_end(ui);
  return s;
}

// A number as text, at most `decimals` after the point.
static sp_str_t ek_ui_number(c8 *buf, u32 cap, f64 v, u32 decimals) {
  sp_str_r num = sp_fmt_buf(buf, cap, "{}", sp_fmt_float(v));
  sp_str_t shown = num.err ? (sp_str_t){0} : num.value;
  for (u32 i = 0; i < shown.len; i++) {
    if (shown.data[i] == '.') shown.len = decimals ? EK_MIN(shown.len, i + 1u + decimals) : i;
  }
  return shown;
}

ek_ui_signal_t ek_ui_slider(ek_ui_t *ui, sp_str_t label, f32 *value, f32 min, f32 max) {
  return ek_ui_slider_pro(ui, label, value, min, max, NULL);
}

ek_ui_signal_t ek_ui_slider_box(ek_ui_t *ui, ek_ui_box_t *area, f32 *value, f32 min, f32 max, f32 step) {
  ek_ui_signal_t s = ek_ui_signal(ui, area);
  f32 v = *value;
  if ((s.pressed || s.down) && !ui->nav_activate && area->rect.width > 0.0f && max != min) {
    v = min + (max - min) * EK_CLAMP(s.mouse.x / area->rect.width, 0.0f, 1.0f);
  }
  u32 nav = ek_ui_nav_keys(ui, area);
  if (nav & EK_UI_NAV_LEFT) v = EK_MAX(v - step, EK_MIN(min, max));
  if (nav & EK_UI_NAV_RIGHT) v = EK_MIN(v + step, EK_MAX(min, max));
  s.changed = v != *value;
  *value = v;
  return s;
}

ek_ui_signal_t ek_ui_slider_pro(ek_ui_t *ui, sp_str_t label, f32 *value, f32 min, f32 max, ek_ui_value_text_fn *says) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 v = value ? *value : min;
  ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = t->gap, .align_y = EK_UI_ALIGN_CENTER });
  ek_ui_label_left(ui, ek_ui_display(label));
  ek_ui_box_t *area = ek_ui_box_begin(ui, sp_str_lit("##track"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(.min = 32), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .align_y = EK_UI_ALIGN_CENTER,
    .radius = t->radius, .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_NAV_KEEPS_X, .kind = EK_UI_KIND_SLIDER,
    .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_slider_box(ui, area, &v, min, max, (max - min) * ((ui->in.mods & EK_MOD_SHIFT) ? 0.01f : 0.05f));
  if (s.changed && value) *value = v;
  f32 frac = max != min ? EK_CLAMP((v - min) / (max - min), 0.0f, 1.0f) : 0.0f;
  f32 lift = EK_MAX(area->hot, area->active);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(4), .radius = 2, .background = t->field, .border = t->border,
    .border_width = 1, .kind = EK_UI_KIND_SLIDER_TRACK });
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_PERCENT(frac), .height = EK_UI_GROW(), .radius = 2, .background = ek_ui_mix(t->accent, t->hover, lift * 0.15f),
    .kind = EK_UI_KIND_SLIDER_FILL });
  f32 knob = 12.0f + 2.0f * lift;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(knob), .height = EK_UI_FIXED(knob), .radius = knob * 0.5f,
    .background = ek_ui_mix(t->text, t->accent_text, lift), .border = ek_ui_alpha(t->accent, lift), .border_width = 2.0f * lift,
    .shadow = 3, .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_CENTER, .to = EK_UI_RIGHT_CENTER },
    .kind = EK_UI_KIND_SLIDER_KNOB });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  c8 buf[48];
  ek_ui_text_box(ui, (sp_str_t){0}, says ? says(v, buf, sizeof(buf)) : ek_ui_number(buf, sizeof(buf), (f64)v, ek_absf(max - min) >= 50.0f ? 0 : 2),
                 &(ek_ui_text_style_t){ .color = t->text_weak, .align = EK_ALIGN_RIGHT },
                 &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(44), .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  return s;
}

static ek_ui_signal_t ek_ui_edit_widget(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap, bool multi, f32 height); // ek_ui_text.c

// A typed number: [+-]digits[.digits]; false for anything else.
static bool ek_ui_parse_number(sp_str_t s, f64 *out) {
  u32 i = 0;
  while (i < s.len && s.data[i] == ' ') i++;
  f64 sign = 1.0;
  if (i < s.len && (s.data[i] == '-' || s.data[i] == '+')) sign = s.data[i++] == '-' ? -1.0 : 1.0;
  f64 v = 0.0, scale = 0.0;
  u32 digits = 0;
  for (; i < s.len; i++) {
    c8 c = s.data[i];
    if (c >= '0' && c <= '9') {
      if (scale > 0.0) {
        v += (f64)(c - '0') * scale;
        scale *= 0.1;
      } else {
        v = v * 10.0 + (f64)(c - '0');
      }
      digits++;
    } else if ((c == '.' || c == ',') && scale == 0.0) {
      scale = 0.1;
    } else {
      break;
    }
  }
  while (i < s.len && s.data[i] == ' ') i++;
  if (!digits || i != s.len) return false;
  *out = sign * v;
  return true;
}

// Drags: the value under the mouse moves with it; keys and the pad step it; a double click types it (Enter or a
// click away applies the number, Escape keeps the old one).
static ek_ui_signal_t ek_ui_drag_impl(ek_ui_t *ui, sp_str_t label, f64 *v, f64 speed, f64 min, f64 max, bool integer) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = t->gap, .align_y = EK_UI_ALIGN_CENTER });
  ek_ui_label_left(ui, ek_ui_display(label));
  ek_ui_key_t type_key = ek_ui_key(ui, sp_str_lit("##type"));
  if (ui->drag_edit.v == type_key.v && ui->drag_edit_frame + 1u < ui->frame_index) ui->drag_edit = (ek_ui_key_t){0}; // stale
  if (ui->drag_edit.v == type_key.v) {
    ui->drag_edit_frame = ui->frame_index;
    if (ui->focus.v == type_key.v || ui->drag_edit_start) {
      if (ui->drag_edit_start) { // the focus a box that wasn't built let go at the last frame's end: given again
        ui->focus = type_key;
        ui->caret_reset = true;
      }
      ek_ui_signal_t ts = ek_ui_edit_widget(ui, sp_str_lit("##type"), ui->drag_text, sizeof(ui->drag_text), false, 0.0f);
      if (ui->drag_edit_start) { // the whole number selected: typing replaces it
        ui->caret = (u32)sp_cstr_len(ui->drag_text);
        ui->anchor = 0;
        ui->drag_edit_start = false;
      }
      ek_ui_box_end(ui);
      return (ek_ui_signal_t){ .focused = true, .hovered = ts.hovered };
    }
    // The field let the keyboard go: Escape cancels, anything else (Enter, a click, Tab) applies.
    ui->drag_edit = (ek_ui_key_t){0};
    f64 typed, before = *v;
    if (!ui->cancel_used && ek_ui_parse_number(sp_cstr_as_str(ui->drag_text), &typed)) {
      *v = integer ? (f64)(s64)(typed < 0.0 ? typed - 0.5 : typed + 0.5) : typed;
      if (min < max) *v = EK_CLAMP(*v, min, max);
    }
    if (*v != before) {
      ek_ui_signal_t applied = { .changed = true };
      c8 buf[48];
      ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_number(buf, sizeof(buf), *v, integer ? 0u : 3u), NULL,
                     &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
      ek_ui_box_end(ui);
      return applied;
    }
  }
  ek_ui_box_t *f = ek_ui_box_begin(ui, sp_str_lit("##drag"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(.min = 32), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .radius = t->radius, .background = t->field,
    .border = t->border, .border_width = t->border_width, .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_NAV_KEEPS_X | EK_UI_HOT_EFFECTS, .kind = EK_UI_KIND_FIELD,
    .cursor = EK_CURSOR_RESIZE_EW });
  ek_ui_signal_t s = ek_ui_signal(ui, f);
  if (s.double_clicked) { // type it: the field opens in the drag's place next frame
    ui->drag_edit = type_key;
    ui->drag_edit_frame = ui->frame_index;
    ui->drag_edit_start = true;
    sp_str_t shown = ek_ui_number(ui->drag_text, sizeof(ui->drag_text) - 1u, *v, integer ? 0u : 3u);
    ui->drag_text[shown.len] = 0;
  }
  f64 before = *v;
  f64 k = (ui->in.mods & EK_MOD_SHIFT) ? 0.1 : 1.0;
  if (s.down && s.drag.x != 0.0f) {
    // Sub-step movement accumulates (integers move once enough has built up).
    f64 d = (f64)(s.drag.x / ui->in.scale) * speed * k + (f64)f->fvalue;
    f64 applied = integer ? (f64)(s64)d : d;
    f->fvalue = (f32)(d - applied);
    *v += applied;
  }
  u32 nav = ek_ui_nav_keys(ui, f);
  f64 step = integer ? 1.0 : speed * 10.0 * k;
  if (nav & EK_UI_NAV_LEFT) *v -= step;
  if (nav & EK_UI_NAV_RIGHT) *v += step;
  if (min < max) *v = EK_CLAMP(*v, min, max);
  if (*v != before) s.changed = true;
  f->desc.border = ek_ui_mix(t->border, t->accent, EK_MAX(f->active, 0.0f));
  c8 buf[48];
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_number(buf, sizeof(buf), *v, integer ? 0u : 3u), NULL,
                 &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_drag_f32(ek_ui_t *ui, sp_str_t label, f32 *value, f32 speed, f32 min, f32 max) {
  f64 v = value ? (f64)*value : 0.0;
  ek_ui_signal_t s = ek_ui_drag_impl(ui, label, &v, (f64)(speed > 0.0f ? speed : 0.01f), (f64)min, (f64)max, false);
  if (value) *value = (f32)v;
  return s;
}

ek_ui_signal_t ek_ui_drag_s32(ek_ui_t *ui, sp_str_t label, s32 *value, f32 speed, s32 min, s32 max) {
  f64 v = value ? (f64)*value : 0.0;
  ek_ui_signal_t s = ek_ui_drag_impl(ui, label, &v, (f64)(speed > 0.0f ? speed : 0.1f), (f64)min, (f64)max, true);
  if (value) *value = (s32)v;
  return s;
}

void ek_ui_progress(ek_ui_t *ui, f32 fraction) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(.min = 60), .height = EK_UI_FIXED(6), .radius = 3, .background = t->field, .border = t->border,
    .border_width = 1, .kind = EK_UI_KIND_PROGRESS });
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_PERCENT(EK_CLAMP(fraction, 0.0f, 1.0f)), .height = EK_UI_GROW(), .radius = 3, .background = t->accent,
    .kind = EK_UI_KIND_PROGRESS_FILL });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
}

void ek_ui_separator(ek_ui_t *ui) {
  bool across = ek_ui_parent(ui)->desc.direction == EK_UI_COLUMN;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = across ? EK_UI_GROW() : EK_UI_FIXED(1), .height = across ? EK_UI_FIXED(1) : EK_UI_FIXED(ek_ui_row_h(ui) * 0.7f),
    .background = ek_ui_theme(ui)->border, .kind = EK_UI_KIND_SEPARATOR });
  ek_ui_box_end(ui);
}

void ek_ui_form_begin(ek_ui_t *ui, sp_str_t key) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = t->gap });
  EK_ASSERT(ui->form_depth < EK_UI_FORMS && "ui forms nested too deep");
  u32 group = (u32)(b->key.v ? b->key.v : ek_ui_hash(0, key)) | 1u;
  if (ui->form_depth < EK_UI_FORMS) ui->forms[ui->form_depth++] = group;
}

void ek_ui_form_end(ek_ui_t *ui) {
  EK_ASSERT(ui->form_depth && "ek_ui_form_end without a begin");
  if (ui->form_depth) ui->form_depth--;
  ek_ui_box_end(ui);
}

void ek_ui_form_row_begin(ek_ui_t *ui, sp_str_t label) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = t->gap, .align_y = EK_UI_ALIGN_CENTER,
                                                          .height = EK_UI_FIT(.min = ek_ui_row_h(ui)) });
  ek_ui_label_left(ui, ek_ui_display(label));
}

void ek_ui_form_row_end(ek_ui_t *ui) {
  ek_ui_box_end(ui);
}

void ek_ui_spacer(ek_ui_t *ui) {
  bool column = ek_ui_parent(ui)->desc.direction == EK_UI_COLUMN;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = column ? EK_UI_FIT() : EK_UI_GROW(), .height = column ? EK_UI_GROW() : EK_UI_FIT() });
  ek_ui_box_end(ui);
}

void ek_ui_space(ek_ui_t *ui, f32 pixels) {
  bool column = ek_ui_parent(ui)->desc.direction == EK_UI_COLUMN;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = column ? EK_UI_FIT() : EK_UI_FIXED(pixels), .height = column ? EK_UI_FIXED(pixels) : EK_UI_FIT() });
  ek_ui_box_end(ui);
}

void ek_ui_tooltip(ek_ui_t *ui, ek_ui_signal_t over, sp_str_t text) {
  ek_ui_key_t key = over.box ? over.box->key : (ek_ui_key_t){0};
  bool shown_by_nav = key.v && key.v == ui->nav.v && ui->nav_visible && (!ui->popup_count || ui->popup_building); // else a window lies over it
  if (!key.v || !(over.hovered || shown_by_nav) || over.down) {
    if (key.v && ui->tip_key.v == key.v) ui->tip_key = (ek_ui_key_t){0};
    return;
  }
  if (ui->tip_key.v != key.v) {
    ui->tip_key = key;
    ui->tip_time = 0.0f;
  }
  ui->tip_time += ui->in.dt;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  if (ui->tip_time < t->tooltip_delay) return;
  f32 k = 1.0f / ui->in.scale;
  // At the mouse, or under the focused box, over it where there is no room for a line below; kept on screen.
  const bool by_nav = shown_by_nav && !over.hovered;
  ek_vec2_t p = by_nav ? (ek_vec2_t){ over.box->rect.x, over.box->rect.y + over.box->rect.height } : ui->in.mouse;
  bool right = p.x > ui->in.size.x * 0.6f, below = by_nav ? p.y + 48.0f * ui->in.scale < ui->in.size.y : p.y < ui->in.size.y * 0.75f;
  if (by_nav && !below) p.y = over.box->rect.y;
  ek_ui_point_t self = right ? (below ? EK_UI_RIGHT_TOP : EK_UI_RIGHT_BOTTOM) : (below ? EK_UI_LEFT_TOP : EK_UI_LEFT_BOTTOM);
  ek_vec2_t at = { p.x * k + (right ? -4.0f : 15.0f), p.y * k + (below ? 15.0f : -8.0f) };
  // One key for every tooltip: moving between widgets keeps it open (no fade again).
  ek_ui_box_begin_key(ui, ek_ui_key_global(sp_str_lit("##ek_tooltip")), sp_str_lit("##tooltip"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIT(.max = 340), .padding = EK_UI_PAD_XY(8, 5), .radius = t->radius,
    .background = t->floating_background, .blur = t->blur, .border = t->floating_border, .border_width = 1, .shadow = 8,
    .kind = EK_UI_KIND_TOOLTIP, .flags = EK_UI_POP_IN,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = self, .to = EK_UI_LEFT_TOP, .offset = at, .z = EK_UI_TIP_Z } });
  ek_ui_text_box(ui, (sp_str_t){0}, text, NULL, NULL);
  ek_ui_box_end(ui);
}

bool ek_ui_collapsing(ek_ui_t *ui, sp_str_t label, bool open_by_default) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *b = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .padding = EK_UI_PAD_XY(6, 0), .gap = 6,
    .radius = t->radius, .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt,
    .flags = EK_UI_PRESSABLE, .kind = EK_UI_KIND_HEADER, .cursor = EK_CURSOR_HAND });
  if (!b->open_set) {
    b->open = open_by_default;
    b->open_set = true;
  }
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  if (s.clicked) b->open = !b->open;
  f32 open = ek_ui_animate(ui, b, b->open ? 1.0f : 0.0f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(10), .height = EK_UI_FIXED(10), .icon = EK_UI_ICON_CHEVRON, .icon_color = t->text_weak, .icon_t = open,
    .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  return b->open;
}

// ---------------------------------------------------------------------------
// Rows, trees, lists

static ek_ui_signal_t ek_ui_row_impl(ek_ui_t *ui, ek_ui_key_t key, sp_str_t name, sp_str_t text, ek_ui_icon_t icon,
                                     bool selected, f32 indent, ek_ui_box_t **out) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *row = ek_ui_box_begin_key(ui, key, name, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .padding = { 6.0f + indent, 6, 0, 0 }, .gap = 6,
    .radius = t->radius, .align_y = EK_UI_ALIGN_CENTER, .background = selected ? t->background_pop : (ek_color_t){0},
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (selected ? EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_ROW });
  ek_ui_signal_t s = ek_ui_signal(ui, row);
  if (icon != EK_UI_ICON_NONE) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .icon = icon, .icon_t = 1, .icon_color = selected ? t->text : t->text_weak,
      .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, text, NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  if (out) *out = row;
  else ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_selectable(ek_ui_t *ui, sp_str_t label, bool selected) {
  return ek_ui_row_impl(ui, ek_ui_key(ui, label), label, ek_ui_display(label), EK_UI_ICON_NONE, selected, 0.0f, NULL);
}

ek_ui_signal_t ek_ui_selectable_icon(ek_ui_t *ui, sp_str_t label, ek_ui_icon_t icon, bool selected) {
  return ek_ui_row_impl(ui, ek_ui_key(ui, label), label, ek_ui_display(label), icon, selected, 0.0f, NULL);
}

// Tree nodes are rows in one column, indented by depth; their keys follow
// the path of labels (so "Child" under two parents are two boxes).
bool ek_ui_tree_node(ek_ui_t *ui, sp_str_t label, const ek_ui_tree_t *opts) {
  ek_ui_tree_t o = opts ? *opts : (ek_ui_tree_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  // The path's key: the parent node's (kept in the seeds above the stack) mixed with this label.
  ek_ui_key_t seed = ui->tree_depth ? ui->tree_keys[ui->tree_depth - 1u] : ui->seeds[ui->depth - 1u];
  ek_ui_key_t key = { ek_ui_hash(seed.v, label) };
  ek_ui_box_t *row;
  f32 indent = (f32)ui->tree_depth * 14.0f;
  // The arrow first, then icon and label (the row's own builder puts them in).
  ek_ui_box_t *r = ek_ui_box_begin_key(ui, key, label, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .padding = { 4.0f + indent, 6, 0, 0 }, .gap = 5,
    .radius = t->radius, .align_y = EK_UI_ALIGN_CENTER, .background = o.selected ? t->background_pop : (ek_color_t){0},
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (o.selected ? EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_ROW });
  row = r;
  if (!r->open_set) {
    r->open = o.open_by_default;
    r->open_set = true;
  }
  ek_ui_signal_t s = ek_ui_signal(ui, r);
  u32 nav = ek_ui_nav_keys(ui, r);
  if (!o.leaf) {
    bool on_arrow = s.mouse.x < 4.0f * ui->in.scale + (indent + 16.0f) * ui->in.scale;
    if ((s.clicked && (on_arrow || ui->nav_activate)) || s.double_clicked) r->open = !r->open;
    if (nav & EK_UI_NAV_RIGHT) r->open = true;
    if (nav & EK_UI_NAV_LEFT) r->open = false;
  }
  f32 open = ek_ui_animate(ui, r, r->open && !o.leaf ? 1.0f : 0.0f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(10), .height = EK_UI_FIXED(10), .icon = o.leaf ? EK_UI_ICON_NONE : EK_UI_ICON_CHEVRON,
    .icon_color = t->text_weak, .icon_t = open, .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  if (o.icon != EK_UI_ICON_NONE) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .icon = o.icon, .icon_color = t->text_weak, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  ui->tree_last = row;
  bool is_open = r->open && !o.leaf;
  if (is_open) {
    EK_ASSERT(ui->tree_depth < EK_UI_TREE_DEPTH && "ui tree nodes nested too deep");
    if (ui->tree_depth < EK_UI_TREE_DEPTH) ui->tree_keys[ui->tree_depth++] = key; // its children's seed
  }
  return is_open;
}

ek_ui_signal_t ek_ui_tree_signal(ek_ui_t *ui) {
  return ui->tree_last ? ek_ui_signal(ui, ui->tree_last) : (ek_ui_signal_t){0};
}

void ek_ui_tree_pop(ek_ui_t *ui) {
  if (ui->tree_depth) ui->tree_depth--;
}

// ---------------------------------------------------------------------------
// Scrolling regions with scrollbars: thumbs sized from last frame's content.

// Scrollbars over the content (they take no room): a slim thumb at the edge
// that shows while the mouse is over the box or it scrolls and fades about a
// second later, so a screen of panels shows only the bar of the one in use;
// under the mouse it widens and its track shows. Drag the thumb; press the
// track for a page.
static void ek_ui_scrollbar(ek_ui_t *ui, ek_ui_box_t *box, u32 axis) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 view = axis ? box->rect.height : box->rect.width, content = axis ? box->content.y : box->content.x;
  if (box->frames <= 1 || content <= view + 0.5f || view <= 0.0f) {
    box->bar_t = 0.0f;
    return;
  }
  f32 k = 1.0f / ui->in.scale;
  f32 scroll = axis ? box->scroll.y : box->scroll.x, target = axis ? box->scroll_target.y : box->scroll_target.x;
  // Activity: the mouse over the box (or its bar held), or it moving.
  ek_ui_key_t bar_key = ek_ui_key_mix(box->key, axis ? "##vbar" : "##hbar");
  u32 bi = ek_ui_find(ui, bar_key);
  f32 bar_hot = bi ? EK_MAX(ui->boxes[bi].hot, ui->boxes[bi].active) : 0.0f;
  bool active = ek_ui_inside(box->rect, ui->in.mouse) || ek_absf(scroll - target) > 0.5f || bar_hot > 0.01f ||
                ui->active.v == bar_key.v;
  box->bar_idle = active ? 0.0f : box->bar_idle + ui->in.dt;
  f32 want = box->bar_idle < 0.9f ? 1.0f : 0.0f;
  box->bar_t += (want - box->bar_t) * (want > box->bar_t ? ui->rate_fast : ui->rate * 0.25f);
  if (box->bar_t < 0.01f) {
    box->bar_t = 0.0f;
    return;
  }
  f32 track = view * k; // logical
  f32 thumb = EK_MAX(track * view / content, 24.0f);
  f32 range = content - view;
  f32 at = range > 0.0f ? (track - thumb) * scroll / range : 0.0f;
  f32 reach = 12.0f;                       // the strip that takes the mouse
  f32 thick = 6.0f + 4.0f * bar_hot;       // the thumb: slim, wider under the mouse
  ek_ui_box_t *bar = ek_ui_box_begin_key(ui, bar_key, axis ? sp_str_lit("##vbar") : sp_str_lit("##hbar"), &(ek_ui_box_desc_t){
    .width = axis ? EK_UI_FIXED(reach) : EK_UI_PERCENT(1), .height = axis ? EK_UI_PERCENT(1) : EK_UI_FIXED(reach),
    .background = ek_ui_alpha(t->scrollbar, 0.7f * bar_hot * box->bar_t), .radius = reach * 0.5f,
    .flags = box->bar_t > 0.2f ? EK_UI_CLICKABLE : EK_UI_NO_HIT, .kind = EK_UI_KIND_SCROLLBAR,
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = axis ? EK_UI_RIGHT_TOP : EK_UI_LEFT_BOTTOM,
                  .to = axis ? EK_UI_RIGHT_TOP : EK_UI_LEFT_BOTTOM, .z = 1 } });
  ek_ui_signal_t bs = ek_ui_signal(ui, bar);
  if (bs.pressed) { // a page toward the click
    f32 m = (axis ? bs.mouse.y : bs.mouse.x) * k;
    f32 *tg = axis ? &box->scroll_target.y : &box->scroll_target.x;
    *tg += (m < at ? -1.0f : 1.0f) * view * 0.9f;
  }
  f32 inset = reach - thick - 2.0f;
  ek_ui_box_t *th = ek_ui_box_begin(ui, sp_str_lit("##thumb"), &(ek_ui_box_desc_t){
    .width = axis ? EK_UI_FIXED(thick) : EK_UI_FIXED(thumb), .height = axis ? EK_UI_FIXED(thumb) : EK_UI_FIXED(thick),
    .radius = thick * 0.5f, .flags = box->bar_t > 0.2f ? EK_UI_CLICKABLE : EK_UI_NO_HIT, .kind = EK_UI_KIND_SCROLL_THUMB,
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP,
                  .offset = axis ? (ek_vec2_t){ inset, at } : (ek_vec2_t){ at, inset } } });
  ek_ui_signal_t ts = ek_ui_signal(ui, th);
  th->desc.background = ek_ui_alpha(ek_ui_mix(t->scroll_thumb, t->text_weak, EK_MAX(th->hot, th->active) * 0.6f), box->bar_t);
  if (ts.down && track > thumb) {
    f32 d = (axis ? ts.drag.y : ts.drag.x) * k;
    f32 *tg = axis ? &box->scroll_target.y : &box->scroll_target.x;
    f32 *now = axis ? &box->scroll.y : &box->scroll.x;
    *tg += d * range / (track - thumb);
    *now = *tg; // the thumb follows the mouse without easing
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
}

// Edge fades: a shadow at an edge with more content beyond it,
// easing in and out, over the content (no room taken, no mouse).
static void ek_ui_scroll_fades(ek_ui_t *ui, ek_ui_box_t *box, u32 axis) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 view = axis ? box->rect.height : box->rect.width, content = axis ? box->content.y : box->content.x;
  f32 scroll = axis ? box->scroll.y : box->scroll.x;
  bool more[2] = { box->frames > 1 && scroll > 0.5f, box->frames > 1 && scroll < content - view - 0.5f };
  f32 k = 1.0f / ui->in.scale;
  f32 depth = EK_CLAMP(view * k * 0.05f, 6.0f, 16.0f);
  for (u32 e = 0; e < 2; e++) {
    box->fade_t[e] += ((more[e] ? 1.0f : 0.0f) - box->fade_t[e]) * ui->rate;
    if (box->fade_t[e] < 0.01f) {
      box->fade_t[e] = 0.0f;
      continue;
    }
    ek_color_t dark = ek_ui_alpha(t->shadow, 0.8f * box->fade_t[e]), clear = ek_ui_alpha(t->shadow, 0.0f);
    // The dark side at the edge: corners top left, top right, bottom right, bottom left.
    bool dark_first = e == 0;
    ek_color_t c0 = dark_first ? dark : clear, c1 = dark_first ? clear : dark;
    ek_ui_box_desc_t d = {
      .width = axis ? EK_UI_PERCENT(1) : EK_UI_FIXED(depth), .height = axis ? EK_UI_FIXED(depth) : EK_UI_PERCENT(1),
      .flags = EK_UI_NO_HIT,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = e == 0 ? EK_UI_LEFT_TOP : (axis ? EK_UI_LEFT_BOTTOM : EK_UI_RIGHT_TOP),
                    .to = e == 0 ? EK_UI_LEFT_TOP : (axis ? EK_UI_LEFT_BOTTOM : EK_UI_RIGHT_TOP), .z = 1 } };
    if (axis) {
      d.corners[0] = d.corners[1] = c0;
      d.corners[2] = d.corners[3] = c1;
    } else {
      d.corners[0] = d.corners[3] = c0;
      d.corners[1] = d.corners[2] = c1;
    }
    ek_ui_box_begin(ui, (sp_str_t){0}, &d);
    ek_ui_box_end(ui);
  }
}

static ek_ui_box_t *ek_ui_scroll_begin_key(ek_ui_t *ui, ek_ui_key_t key, sp_str_t name, const ek_ui_box_desc_t *desc) {
  ek_ui_box_desc_t d = desc ? *desc : (ek_ui_box_desc_t){ .scroll_y = true };
  if (!d.scroll_x && !d.scroll_y) d.scroll_y = true;
  ek_ui_box_t *b = ek_ui_box_begin_key(ui, key, name, &d);
  if (d.scroll_y) ek_ui_scroll_fades(ui, b, 1), ek_ui_scrollbar(ui, b, 1);
  if (d.scroll_x) ek_ui_scroll_fades(ui, b, 0), ek_ui_scrollbar(ui, b, 0);
  return b;
}

ek_ui_box_t *ek_ui_scroll_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_box_desc_t *desc) {
  return ek_ui_scroll_begin_key(ui, ek_ui_key(ui, key), key, desc);
}

void ek_ui_scroll_end(ek_ui_t *ui) {
  ek_ui_box_end(ui);
}

ek_ui_box_t *ek_ui_list_begin(ek_ui_t *ui, sp_str_t key, f32 height) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  return ek_ui_scroll_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = height > 0.0f ? EK_UI_FIXED(height) : EK_UI_FIT(), .direction = EK_UI_COLUMN,
    .padding = EK_UI_PAD(3), .background = t->field, .border = t->border, .border_width = t->border_width,
    .radius = t->radius, .scroll_y = height > 0.0f, .kind = EK_UI_KIND_PANEL });
}

void ek_ui_list_end(ek_ui_t *ui) {
  ek_ui_scroll_end(ui);
}

// ---------------------------------------------------------------------------
// Pictures and marks

ek_ui_signal_t ek_ui_image(ek_ui_t *ui, sp_str_t key, ek_ui_image_t image, ek_vec2_t size, f32 radius) {
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size.x), .height = EK_UI_FIXED(size.y), .radius = radius, .image = image,
    .flags = key.len ? EK_UI_CLICKABLE : 0u, .kind = EK_UI_KIND_IMAGE });
  ek_ui_box_end(ui);
  return ek_ui_signal(ui, b);
}

ek_ui_signal_t ek_ui_icon(ek_ui_t *ui, ek_ui_icon_t icon, f32 size, ek_color_t color) {
  if (!(color.r | color.g | color.b | color.a)) color = ek_ui_theme(ui)->text;
  ek_ui_box_t *b = ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .icon = icon, .icon_color = color, .icon_t = 1.0f,
    .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  return (ek_ui_signal_t){ .box = b };
}
